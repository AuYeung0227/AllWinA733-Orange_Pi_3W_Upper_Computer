#include "ble.h" /* 复用配对、加密和实际 MTU 检查。 */
#include "enroll_capture.h" /* 独立线程收取同段音频。 */
#include "voice_store.h" /* 本机请求与人物库。 */
#include "recording.h" /* 单调时钟用于倒计时。 */
#include "protocol.h" /* 核验指定眼镜地址。 */
#include <errno.h> /* 输出系统调用原因。 */
#include <fcntl.h> /* 打开本次登记的私有目录。 */
#include <signal.h> /* 停止时尝试取消本会话。 */
#include <stdio.h> /* 输出可诊断的实际进度。 */
#include <stdlib.h> /* 解析人物编号。 */
#include <string.h> /* 核验命令与复制快照。 */
#include <sys/file.h> /* 避免两次触摸发起并发登记。 */
#include <sys/random.h> /* 为每次主机请求生成标识。 */
#include <time.h> /* 低频轮询设备终态。 */
#include <unistd.h> /* 关闭目录和会话锁。 */

static volatile sig_atomic_t stopped; /* 信号处理只更新一个标志。 */
/* 作用  通知登记流程准备取消或收尾。
 * 输入  收到的信号编号 sig。
 * 输出  设置停止标志，无返回值。 */
static void on_stop(int sig)
{
    (void)sig; /* 任一退出信号都采用同样的收尾方式。 */
    stopped=1; /* 让正常控制流按会话取消。 */
}

/* 作用  给一次登记管理请求编号并核对回复长度。
 * 输入  连接、递增序号、可写请求及长度、应答缓冲和期望长度。
 * 输出  更新请求号并填入回复，成功返回 0，失败返回 -1。 */
static int exchange(struct ble_link *b,uint16_t *seq,uint8_t *q,int n,uint8_t *out,int want)
{
    int count=0; /* 用实际回包长度排除不兼容固件。 */
    if (!++*seq) /* 请求零号保留，回绕时跳过。 */
        ++*seq; /* 保证现行协议的非零请求号。 */
    q[1]=(uint8_t)*seq; /* 写请求序号的低八位。 */
    q[2]=(uint8_t)(*seq>>8); /* 高八位遵守小端序。 */
    int rc=ble_manage(b,q,n,out,want,&count); /* 完成一次有响应写和对应回读。 */
    if (rc || count!=want) { /* 固件拒绝、超时与长度异常均不能启动下一步。 */
        fprintf(stderr,"登记命令 %02x 响应 %d，负载 %d/%d\n",q[0],rc,count,want); /* 报告原始状态以便联调。 */
        return -1; /* 交由调用者保存不确定状态。 */
    }
    return 0; /* 负载可按当前协议版本解释。 */
}
/* 作用  核对设备快照是否属于当前登记会话。
 * 输入  快照、启动号、会话号、主机请求号和槽号。
 * 输出  归属和状态都有效返回 1，否则返回 0。 */
static int snapshot_ok(const uint8_t *s,uint32_t boot,uint32_t session,uint32_t host,int slot)
{
    return s[0]==1 && s[2]==slot && enroll_word(s+4)==boot && enroll_word(s+8)==session &&
           enroll_word(s+12)==host && s[1]>=1 && s[1]<=4; /* 核验设备、主机请求和槽位的归属。 */
}
/* 作用  保存断线后找回登记会话所需的标识。
 * 输入  人物库、登记记录键及启动号、会话号、主机请求号。
 * 输出  提交到数据库返回 0，失败返回 -1。 */
static int remember(struct voice_store *s,sqlite3_int64 key,uint32_t boot,uint32_t session,uint32_t host)
{
    sqlite3_stmt *q=NULL; /* 将恢复所需信息与请求一起存放。 */
    if (voice_prepare(s->db,&q,"UPDATE enrollment SET boot=?,sess=?,host=? WHERE id=?")) /* 确认 READY 之前写盘。 */
        return -1; /* 继续执行将无法恢复。 */
    sqlite3_bind_int64(q,1,boot); /* 拒绝使用重启之前的旧回执。 */
    sqlite3_bind_int64(q,2,session); /* 记录设备实际分配的会话。 */
    sqlite3_bind_int64(q,3,host); /* 记录主机的幂等标识。 */
    sqlite3_bind_int64(q,4,key); /* 只关联本次请求。 */
    return voice_done(q); /* 写入结果必须确认。 */
}
/* 作用  处理眼镜登记终态并核验本地样本。
 * 输入  人物库、登记键、会话目录描述符及终态快照。
 * 输出  更新回执与样本状态，取得完整有效样本返回 0，否则返回 -1。 */
static int finish(struct voice_store *s,sqlite3_int64 key,int dir,const uint8_t *snap)
{
    int result=(int16_t)((uint16_t)snap[20]|(uint16_t)snap[21]<<8); /* 固件业务码有符号。 */
    int saved=result==0 || result==-6; /* 两种情况都可能改变眼镜原槽位。 */
    int good=!result && !enroll_capture_publish(dir,snap); /* WAV、包序和眼镜结果共同决定。 */
    if (result==-4) /* 有效语音不足是设备的明确业务判定。 */
        puts("@ENROLL SPEECH_SHORT"); /* 面板提示单人重新说满二十秒。 */
    if (voice_enroll_receipt(s,key,enroll_word(snap+4),enroll_word(snap+8),result,saved,good)) /* 同时更新槽位和样本状态。 */
        return -1; /* 本机仍需恢复。 */
    if (!saved && result<0 && unlinkat(dir,"audio.part",0) && errno!=ENOENT) perror("清理已拒绝的登记片段"); /* 终态落库后只清理这个请求的临时音频，保留包数回执。 */
    printf("登记请求 %lld，眼镜结果 %d，设备帧数 %u，本机样本 %s\n",(long long)key,result,
           enroll_word(snap+30),good?"完整，等待提取":"未启用"); /* 采集完成不能代替声纹提取成功。 */
    return good ? 0 : -1; /* 供面板区分完整样本和重录。 */
}
/* 作用  重新查询设备终态以补全中断的登记。
 * 输入  人物库、BLE 会话、设备标识和管理序号地址。
 * 输出  按回执恢复本机记录，成功返回 0，失败返回 -1。 */
static int recover(struct voice_store *s,struct ble_link *b,const char *device,uint16_t *seq)
{
    sqlite3_stmt *row=NULL; /* 查找此设备最后一次可核对的请求。 */
    uint8_t q[11]={0x13}, snap[50]; /* STATUS 不会再发起写槽。 */
    sqlite3_int64 key; /* 本机登记编号。 */
    uint32_t boot,id,host; /* 持久化的双端会话标记。 */
    int dir,slot,ret=-1; /* 所有文件操作限制在登记目录。 */
    if (voice_prepare(s->db,&row,"SELECT id,boot,sess,host,slot,dir FROM enrollment WHERE device=? AND state IN ('pending','uncertain') AND sess>0 ORDER BY id DESC LIMIT 1")) /* 只核对可定位的会话。 */
        return -1; /* 数据库不可用。 */
    sqlite3_bind_text(row,1,device,-1,SQLITE_TRANSIENT); /* 不跨眼镜核对。 */
    if (sqlite3_step(row)!=SQLITE_ROW) { /* 无可恢复会话。 */
        sqlite3_finalize(row); /* 释放数据库读锁。 */
        return -1; /* 界面提示重新登记。 */
    }
    key=sqlite3_column_int64(row,0); /* 本地唯一编号。 */
    boot=(uint32_t)sqlite3_column_int64(row,1); /* 核对启动代号。 */
    id=(uint32_t)sqlite3_column_int64(row,2); /* 指定设备会话。 */
    host=(uint32_t)sqlite3_column_int64(row,3); /* 核对主机标记。 */
    slot=sqlite3_column_int(row,4); /* 确认目标槽位。 */
    dir=open((const char *)sqlite3_column_text(row,5),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC); /* 使用当初的证据。 */
    sqlite3_finalize(row); /* 网络等待期间不持有读语句。 */
    if (dir<0) /* 目录缺失则不能复用样本。 */
        return -1; /* 明确失败。 */
    enroll_put(q+3,boot); /* 指定同一次启动。 */
    enroll_put(q+7,id); /* 指定同一会话。 */
    if (!exchange(b,seq,q,sizeof(q),snap,sizeof(snap)) && snapshot_ok(snap,boot,id,host,slot) && snap[1]==4) /* 仅使用最终快照。 */
        ret=finish(s,key,dir,snap); /* 重走同一套验证。 */
    close(dir); /* 回收目录。 */
    return ret; /* 失败保留待核验状态。 */
}
/* 作用  协调一次录入、覆盖或取消的双端登记。
 * 输入  人物库、BLE 连接、设备标识、槽号、人物编号、覆盖和取消选项。
 * 输出  按会话更新本机记录及样本，成功返回 0，失败返回 -1。 */
static int enroll(struct voice_store *s,struct ble_link *b,const char *device,int slot,int person,int replace,int cancel_only)
{
    uint8_t q[17]={0x10},caps[18],snap[50]; /* 当前协议的完整固定长度负载。 */
    uint16_t seq=30; /* 避开连接初始化的管理请求号。 */
    uint32_t boot,id=0,host; /* 设备启动、会话和主机请求。 */
    sqlite3_int64 key=0; /* 准备成功后才存在登记条目。 */
    char path[PATH_MAX]; /* 本地私有登记目录。 */
    int dir=-1,started=0,confirmed=0,ret=-1,terminal=0; /* 控制资源与不确定状态。 */
    struct enroll_capture capture; /* 独立的收包上下文。 */
    struct timespec delay={.tv_nsec=200000000L}; /* 进度刷新间隔。 */
    int64_t deadline; /* 设备计时异常时限制本机资源占用。 */
    if (slot==-1) /* 调用者请求仅恢复上一次回执。 */
        return recover(s,b,device,&seq); /* 不创建新登记。 */
    if (exchange(b,&seq,q,3,caps,sizeof(caps)) || caps[0]!=1 || !caps[1] || caps[2]!=1 ||
        caps[3]!=4 || (caps[4]|((unsigned)caps[5]<<8))!=20000) { /* 拒绝把旧固件的普通录音当作声纹登记。 */
        fputs("眼镜尚未提供兼容的 BLE 声纹登记协议。\n",stderr); /* 提示更新固件。 */
        return -1; /* 不发送替换或开始操作。 */
    }
    printf("登记协议 v1，4 槽，20 秒，槽位状态已知=%u，占用掩码=%02x\n",caps[17],caps[16]); /* 只报告能力和占用情况。 */
    if (!slot) /* 单独查询能力用于板上安全检查。 */
        return 0; /* 不启动麦克风。 */
    if (!caps[17] || (!replace && (caps[16]&(1u<<(slot-1))))) { /* 默认保护已经使用的槽位。 */
        fputs("槽位未知或已占用，请明确选择替换。\n",stderr); /* 让操作者知道原因。 */
        return -1; /* 不改变槽位。 */
    }
    if (getrandom(&host,sizeof(host),0)!=(ssize_t)sizeof(host) || !host) /* 随机非零标识区分重试和新请求。 */
        return -1; /* 无法构造幂等请求。 */
    if (voice_enroll_begin(s,device,slot,person,path,sizeof(path),&key)) /* 先保存本地会话。 */
        return -1; /* 磁盘失败不向眼镜确认。 */
    printf("@ENROLL SESSION %lld\n",(long long)key); /* 面板后续能追踪本会话的提取。 */
    fflush(stdout); /* 即使 stdout 连着管道也立即送出编号。 */
    dir=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC); /* 所有样本通过目录描述符写入。 */
    if (dir<0) /* 无法使用刚建立的目录。 */
        goto out; /* 标记本地准备失败。 */
    boot=enroll_word(caps+8); /* 设备此次启动的标识。 */
    q[0]=0x11; /* PREPARE 只预约。 */
    enroll_put(q+3,boot); /* 阻止设备重启后用旧能力信息。 */
    enroll_put(q+7,enroll_word(caps+12)); /* 对照上一个会话，阻止重复覆盖。 */
    enroll_put(q+11,host); /* 关联主机请求。 */
    q[15]=(uint8_t)slot; /* 明确目标槽位。 */
    q[16]=(uint8_t)replace; /* 只有明确允许才覆盖。 */
    if (exchange(b,&seq,q,17,snap,50)) /* 固件可能因忙或未授权拒绝。 */
        goto out; /* 尚未确认写槽。 */
    id=enroll_word(snap+8); /* 接受设备分配的新会话号。 */
    if (!id || !snapshot_ok(snap,boot,id,host,slot) || snap[1]!=1 || remember(s,key,boot,id,host)) /* 先验证并持久化准备回执。 */
        goto out; /* 准备超时会自动释放，尚未启动。 */
    q[0]=0x14; /* 以下出错时可用同一请求体取消准备。 */
    enroll_put(q+7,id); /* 后续命令使用会话号。 */
    if (cancel_only==2) { /* 让固件自己结束未确认的预约。 */
        struct timespec expiry={.tv_sec=2,.tv_nsec=300000000L}; /* 超过 v1 的两秒预约期。 */
        nanosleep(&expiry,NULL); /* 等待期间不启动麦克风。 */
        q[0]=0x13; /* 读取同一预约的终态。 */
        if (!exchange(b,&seq,q,11,snap,50) && snapshot_ok(snap,boot,id,host,slot) && snap[1]==4 && (int16_t)(snap[20]|snap[21]<<8)==-11) { /* 确认设备明确返回超时。 */
            terminal=1; /* 保留真实业务码。 */
            ret=0; /* 此诊断用例预期超时。 */
        }
        goto out; /* 不发送唤醒命令。 */
    }
    if (cancel_only) { /* 验证控制链而不采一段实际声音。 */
        if (!exchange(b,&seq,q,11,snap,50) && snapshot_ok(snap,boot,id,host,slot) && snap[1]==4 && snap[20]==2 && !snap[21])
            ret=0; /* 已核验准备后取消时的终态。 */
        goto out; /* 本次验证不登记样本。 */
    }
    const char *reserve=getenv("SMARTGLASS_MIN_FREE_MIB"); /* 登记和后台可配置实际存储预留。 */
    char *reserve_end=NULL; /* 完整解析十进制值。 */
    unsigned long minimum=reserve?strtoul(reserve,&reserve_end,10):1024; /* 默认预留 1 GiB。 */
    if (!minimum || minimum>UINT32_MAX || (reserve && (!*reserve || *reserve_end)) || enroll_capture_start(&capture,dir,b->notify_fd,(uint32_t)minimum)) { /* 确认前检查归档空间。 */
        exchange(b,&seq,q,11,snap,50); /* 尽力释放本次预约。 */
        goto out; /* 保留本机准备失败记录。 */
    }
    started=1; /* 收尾时需等待线程。 */
    q[0]=0x12; /* CONFIRM 同时开启设备两端的 20 秒采集。 */
    confirmed=1; /* 写应答丢失也可能已经启动。 */
    if (exchange(b,&seq,q,11,snap,50) || !snapshot_ok(snap,boot,id,host,slot)) /* 后续重查同一会话。 */
        goto out; /* 不假定设备一定没有保存。 */
    puts("@ENROLL CAPTURING"); /* 面板在眼镜确认后才开始倒计时。 */
    fflush(stdout); /* 通过非阻塞管道及时送达。 */
    deadline=recording_clock_ms(0)+30000; /* 留出设备写入和发送尾包的余量。 */
    do { /* 收包线程运行期间，主线程仅查询本次状态。 */
        q[0]=stopped ? 0x14 : 0x13; /* 被取消时针对本会话中止。 */
        if (exchange(b,&seq,q,11,snap,50) || !snapshot_ok(snap,boot,id,host,slot)) /* 拒绝跨会话或无效状态。 */
            break; /* 无确证结果时保留待核对标记。 */
        if (snap[1]==4) { /* 设备声明本次处理结束。 */
            terminal=1; /* 将在收尽尾包后验证。 */
            break; /* 不再投递管理操作。 */
        }
        nanosleep(&delay,NULL); /* 低频查询不挤占通知链路。 */
    } while (recording_clock_ms(0)<deadline); /* 无终态时不给出成功结果。 */
out:
    if (started) /* 确认命令失败也要持久化已收包信息。 */
        enroll_capture_stop(&capture,dir); /* 样本是否合格由 finish 再核对。 */
    if (terminal && cancel_only==2) /* 超时诊断已确认零音频，单独核验数据库提交。 */
        ret=voice_enroll_receipt(s,key,boot,id,-11,0,0); /* 业务超时是预期，写盘失败仍返回失败。 */
    else if (terminal) /* 有对应设备终态才核验样本。 */
        ret=finish(s,key,dir,snap); /* 真实登记或有证据的拒绝。 */
    else if (key) /* 未到达有证据的终态。 */
        voice_enroll_receipt(s,key,id ? enroll_word(caps+8) : 0,id,ret==0 ? 2 : -100,confirmed ? -1 : 0,0); /* 保存不确定性并保护旧槽映射。 */
    if (dir>=0) /* 目录描述符成功打开才关闭。 */
        close(dir); /* 完成本机归档。 */
    return ret; /* 交由面板显示结果。 */
}

/* 作用  运行 smartglass_enroll 登记命令。
 * 输入  命令行中的设备、目录、人物、槽位和操作选项。
 * 输出  返回进程状态，0 成功，2 表示参数错误，其他非零值表示失败。 */
int main(int argc,char **argv)
{
    struct voice_store store; /* 该进程持有的数据库连接。 */
    struct ble_link link; /* 该进程独享管理和音频订阅。 */
    int slot,person=0,replace=0,cancel=0,ret=1,lock; /* 命令参数和资源返回结果。 */
    char path[PATH_MAX+sizeof("/radio.lock")], *end; /* 检查参数结尾及锁路径。 */
    if (argc<4 || !protocol_address_valid(argv[2])) { /* 只允许明确的设备与操作。 */
        fputs("用法：smartglass_enroll 录音目录 眼镜地址 probe|recover|1..4 [人物编号] [--replace] [--prepare-abort]\n",stderr); /* 列出无副作用的检查入口。 */
        return 2; /* 参数错误。 */
    }
    slot=!strcmp(argv[3],"recover") ? -1 : !strcmp(argv[3],"probe") ? 0 : (strlen(argv[3])==1 && argv[3][0]>='1' && argv[3][0]<='4' ? argv[3][0]-'0' : -2); /* 区分操作和槽号。 */
    if (slot==-2) /* 未定义的操作禁止提交。 */
        return 2; /* 便于脚本检查。 */
    for (int i=4;i<argc;i++) { /* 显式解析可选的替换和复录选择。 */
        if (!strcmp(argv[i],"--replace")) /* 操作者允许覆盖此槽。 */
            replace=1; /* 其余槽位不受影响。 */
        else if (!strcmp(argv[i],"--prepare-timeout")) /* 实测预约超时。 */
            cancel=2; /* 只查询同一预约的终态。 */
        else if (!strcmp(argv[i],"--prepare-abort")) /* 无声音的准备和取消测试。 */
            cancel=1; /* 只验证状态机。 */
        else { /* 已有人物编号必须是完整非负十进制数。 */
            long n=strtol(argv[i],&end,10); /* 检查所有输入字符。 */
            if (argv[i]==end || *end || n<0 || n>INT_MAX) /* 拒绝溢出或附加字符。 */
                return 2; /* 不执行设备操作。 */
            person=(int)n; /* 将经验证的编号带入数据库。 */
        }
    }
    if (voice_store_open(&store,argv[1])) /* 创建或重用本地人物库。 */
        return 1; /* 无法归档时不连接眼镜。 */
    snprintf(path,sizeof(path),"%s/radio.lock",store.dir); /* 同一录音根的两个登记互斥。 */
    lock=open(path,O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600); /* 操作结束由内核释放文件锁。 */
    if (lock<0 || flock(lock,LOCK_EX|LOCK_NB)) /* 不抢占别的登记。 */
        goto out; /* 保留原会话。 */
    signal(SIGINT,on_stop); /* 用控制流处理中断。 */
    signal(SIGTERM,on_stop); /* 服务关闭时尽力收尾。 */
    if (ble_open(&link,"hci0")) /* 使用已部署的板端默认控制器。 */
        goto out; /* 未获得连接。 */
    if (!stopped) /* 重新发现可改善旧 BlueZ 缓存而导致的连接中止。 */
        (void)ble_scan(&link,3,&stopped); /* 只扫描，不会开始录音。 */
    if (!ble_connect(&link,argv[2],0,-1,&stopped)) { /* 建立加密订阅并读取原许可。 */
        uint16_t request=10; /* 与登记业务的请求号分开。 */
        uint8_t grant[4]={0x0b,0,0,1}, policy[2]; /* 设置许可并核对回执。 */
        int temporary=slot>0 && !link.capture_allowed; /* 仅恢复本进程临时改变的许可。 */
        if (!temporary || (!exchange(&link,&request,grant,4,policy,2) && policy[0]==1)) /* 确认允许后才启动登记。 */
            ret=enroll(&store,&link,argv[2],slot,person,replace,cancel) ? 1 : 0; /* 收集本次终态。 */
        if (temporary) { /* 写应答丢失时也尝试恢复。 */
            grant[3]=0; /* 撤销本次临时采集授权。 */
            if (exchange(&link,&request,grant,4,policy,2) || policy[0]!=0) ret=1; /* 未确认撤销必须报告。 */
            else puts("登记结束，已核对撤销本次采集许可。"); /* 有真实回执才显示。 */
        }
    }
    ble_close(&link); /* 只回收本次拥有的连接和订阅。 */
out:
    if (lock>=0) /* 初始打开可能失败。 */
        close(lock); /* 释放登记锁。 */
    voice_store_close(&store); /* 释放索引连接。 */
    return ret; /* 返回真实联调结果。 */
}
