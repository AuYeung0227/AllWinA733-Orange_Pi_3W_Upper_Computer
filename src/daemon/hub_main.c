#define _GNU_SOURCE /* nftw 可跳过整个私有目录。 */
#include "voice_gallery.h" /* 共用模型散列、声纹库和 SQLite 错误处理。 */
#include <errno.h> /* 判断文件消失、磁盘满和信号。 */
#include <fcntl.h> /* 锁文件在执行子程序时自动关闭。 */
#include <ftw.h> /* 按目录枚举，可处理超过界面容量的旧录音。 */
#include <openssl/evp.h> /* 用一组模型和处理版本标识每份结果。 */
#include <signal.h> /* 服务退出时让子进程正常收尾。 */
#include <stdlib.h> /* 环境变量、路径和空间阈值。 */
#include <string.h> /* 只识别已经封存的录音文件。 */
#include <sys/file.h> /* 同一录音根只允许一个后台。 */
#include <sys/statvfs.h> /* 在运行大模型前检查可用空间。 */
#include <sys/wait.h> /* 回收独立模型进程。 */
#include <unistd.h> /* 访问文件及派生模型进程。 */

static struct voice_store store; /* nftw 回调与主循环在同一进程串行运行。 */
static char root_path[PATH_MAX],program[PATH_MAX],voice_tag[65]; /* 根目录标准化，文件键保持稳定。 */
static char pipeline_tag[65]; /* 任务键覆盖声音、文字、分人与实际选择的硬件图。 */
static volatile sig_atomic_t stopping; /* 信号处理函数只修改退出标志。 */
/* 作用  要求后台结束循环并收回子进程。
 * 输入  进程收到的信号 sig。
 * 输出  更新停止标志，无返回值。 */
static void stop_service(int sig)
{
    (void)sig; /* 两个停止信号采用相同的关闭顺序。 */
    stopping=1; /* 主循环负责清理和等待子进程。 */
}

/* 作用  用模型和后端配置标识当前分析版本。
 * 输入  转写模型目录、VAD、分人和嵌入模型路径，以及已有配置。
 * 输出  保存版本摘要并设置 SMARTGLASS_RECIPE，成功返回 0，失败返回 -1。 */
static int pipeline_digest(const char *asr,const char *vad,const char *seg,const char *emb)
{
    char ctc[PATH_MAX],tokens[PATH_MAX],hash[65]; /* 保存转写权重、词表路径及顺序散列。 */
    const char *switches[]={"SMARTGLASS_VOICE_PREFIX","SMARTGLASS_VOICE_HEAD","SMARTGLASS_ASR_PREFIX","SMARTGLASS_ASR_HEAD","SMARTGLASS_ASR_ENCODER"}; /* 路径改变但内容不变不会重复分析。 */
    if (snprintf(ctc,sizeof(ctc),"%s/model.int8.onnx",asr)>=(int)sizeof(ctc) || snprintf(tokens,sizeof(tokens),"%s/tokens.txt",asr)>=(int)sizeof(tokens)) return -1; /* 拒绝截短的模型路径。 */
    const char *files[]={ctc,tokens,vad,seg,emb,NULL,NULL,NULL,NULL,NULL}; /* 固定顺序区分每份模型的任务。 */
    unsigned char digest[EVP_MAX_MD_SIZE]; /* 接收 SHA-256 的二进制结果。 */
    unsigned int size=0; /* 校验摘要长度。 */
    EVP_MD_CTX *ctx=EVP_MD_CTX_new(); /* 创建只处理短摘要的上下文。 */
    const char version[]="voice-hub-dialogue-v2"; /* 算法改变时升级，旧对话可留作核对。 */
    int rc=-1; /* 失败时不接受缺少配置的缓存。 */
    if (!ctx || EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)!=1 || EVP_DigestUpdate(ctx,version,sizeof(version))!=1 || EVP_DigestUpdate(ctx,voice_tag,65)!=1) goto done; /* 纳入完整声纹权重。 */
    for (size_t i=0;i<sizeof(switches)/sizeof(switches[0]);i++) files[5+i]=getenv(switches[i]); /* 硬件加速可分项启用。 */
    for (size_t i=0;i<sizeof(files)/sizeof(files[0]);i++) { /* 每次只流式读取一个文件。 */
        strcpy(hash,"cpu"); /* 未启用的硬件层也占自己的固定位置。 */
        if (files[i] && voice_digest(files[i],hash)) goto done; /* 配置指向缺失模型时不能使用旧结果。 */
        if (EVP_DigestUpdate(ctx,hash,strlen(hash)+1)!=1) goto done; /* 收录终止字符以区分每项。 */
    }
    const char *cpu_ctc = getenv("SMARTGLASS_ASR_CPU_CTC"); /* 新词表只影响显式选用它的任务。 */
    if (cpu_ctc && (voice_digest(cpu_ctc, hash) ||
        EVP_DigestUpdate(ctx, hash, strlen(hash) + 1) != 1)) goto done; /* 保留原配置任务键，新模型单独归档。 */
    if (EVP_DigestFinal_ex(ctx,digest,&size)!=1 || size!=32) goto done; /* 只接受完整摘要。 */
    for (unsigned int i=0;i<size;i++) snprintf(pipeline_tag+2*i,3,"%02x",digest[i]); /* 保存为可移植的十六进制任务键。 */
    rc=setenv("SMARTGLASS_RECIPE",pipeline_tag,1); /* 发布的对话会记录同一个配置指纹。 */
done:
    EVP_MD_CTX_free(ctx); /* 文件散列完成后立即释放。 */
    return rc; /* 调用者决定能否启动本轮后台。 */
}

/* 作用  在遍历录音树时登记已封存的音频并排队。
 * 输入  nftw 给出的文件路径、属性、条目类型和遍历位置。
 * 输出  更新来源及任务表，返回继续、跳过子树或停止的遍历指令。 */
static int record_file(const char *full,const struct stat *st,int type,struct FTW *where)
{
    const char *name=full+where->base,*rel=full+strlen(root_path); /* 保留相对路径供 UI 和重启后定位。 */
    sqlite3_stmt *q=NULL; /* 只对首次或发生变更的文件做内容散列。 */
    char sha[65]; /* 同一字节内容的不同来源可共享结果。 */
    if (stopping) return FTW_STOP; /* 收到结束信号就停止本轮枚举。 */
    if (type==FTW_D && where->level && name[0]=='.') return FTW_SKIP_SUBTREE; /* 跳过私有模板、临时目录和索引。 */
    if (type!=FTW_F || !S_ISREG(st->st_mode)) return FTW_CONTINUE; /* 软链接和设备文件不进入队列。 */
    while (*rel=='/') rel++; /* 用一致的相对路径生成界面索引。 */
    int sd=!strncmp(rel,"SD/",3) && strlen(name)>4 && !strcmp(name+strlen(name)-4,".wav"); /* 接收经 CRC 封存的 SD 副本。 */
    if ((!sd && (where->level!=3 || strcmp(name,"audio.wav"))) || st->st_size<=44) return FTW_CONTINUE; /* 部分录音和恢复前缀不自动分析。 */
    sqlite3_int64 stamp=(sqlite3_int64)st->st_mtim.tv_sec*1000000000+st->st_mtim.tv_nsec; /* 纳秒修改时间避免反复散列。 */
    if (voice_prepare(store.db,&q,"SELECT sha FROM sources WHERE path=? AND bytes=? AND stamp=? AND inode=? AND dev=?")) return FTW_STOP; /* 先查已验证来源。 */
    sqlite3_bind_text(q,1,rel,-1,SQLITE_TRANSIENT); /* 不用文件名拼接 SQL。 */
    sqlite3_bind_int64(q,2,st->st_size); /* 区分重新导入的版本。 */
    sqlite3_bind_int64(q,3,stamp); /* 文件内容更新需再校验。 */
    sqlite3_bind_int64(q,4,st->st_ino); /* 替换文件名同样需要重验。 */
    sqlite3_bind_int64(q,5,st->st_dev); /* 区分挂载盘。 */
    int step=sqlite3_step(q); /* 读取之前的散列。 */
    if (step==SQLITE_ROW) snprintf(sha,sizeof(sha),"%s",sqlite3_column_text(q,0)); /* 命中稳定来源。 */
    sqlite3_finalize(q); /* 后续散列阶段不持有查询。 */
    if (step!=SQLITE_ROW && step!=SQLITE_DONE) return FTW_STOP; /* 数据库读取错误。 */
    if (step!=SQLITE_ROW) { /* 只散列完整的新文件。 */
        if (voice_digest(full,sha)) return FTW_CONTINUE; /* 下次扫描再读取暂时不可访问的来源。 */
        if (voice_prepare(store.db,&q,"INSERT INTO sources(path,bytes,stamp,inode,dev,sha) VALUES(?,?,?,?,?,?) ON CONFLICT(path) DO UPDATE SET bytes=excluded.bytes,stamp=excluded.stamp,inode=excluded.inode,dev=excluded.dev,sha=excluded.sha")) return FTW_STOP; /* 原子更新该来源。 */
        sqlite3_bind_text(q,1,rel,-1,SQLITE_TRANSIENT); /* 相对文件名。 */
        sqlite3_bind_int64(q,2,st->st_size); /* 原文件长度。 */
        sqlite3_bind_int64(q,3,stamp); /* 内容修改时刻。 */
        sqlite3_bind_int64(q,4,st->st_ino); /* inode 号。 */
        sqlite3_bind_int64(q,5,st->st_dev); /* 所属文件系统。 */
        sqlite3_bind_text(q,6,sha,-1,SQLITE_TRANSIENT); /* 录音内容标识。 */
        if (voice_done(q)) return FTW_STOP; /* 不发布部分索引。 */
    }
    if (voice_prepare(store.db,&q,"INSERT OR IGNORE INTO jobs(sha,model) VALUES(?,?)")) return FTW_STOP; /* 唯一约束承受扫描重试。 */
    sqlite3_bind_text(q,1,sha,-1,SQLITE_TRANSIENT); /* 相同内容仅分析一次。 */
    sqlite3_bind_text(q,2,pipeline_tag,-1,SQLITE_TRANSIENT); /* 模型与后端改变时保留不同版本。 */
    return voice_done(q)?FTW_STOP:FTW_CONTINUE; /* 其余录音继续入队。 */
}

/* 作用  启动一个模型子程序并等待其退出。
 * 输入  以 NULL 结尾的程序路径和参数数组 args。
 * 输出  正常退出返回子进程状态，启动、等待失败或异常退出返回 -1。 */
static int child_run(char *const args[])
{
    pid_t pid=fork(); /* 模型退出即释放所有工作内存。 */
    int status; /* 保存子进程真正的退出状态。 */
    if (pid<0) return -1; /* 资源不足留待重试。 */
    if (!pid) { /* 独立运行项目自带的分析或登记程序。 */
        execv(args[0],args); /* 路径已按本程序所在目录构造。 */
        _exit(127); /* 找不到对应程序时退出。 */
    }
    for (;;) { /* 即使服务收到停止请求也要回收子进程。 */
        if (stopping) kill(pid,SIGTERM); /* 正常请求取消，模型程序不发布半个 JSON。 */
        if (waitpid(pid,&status,0)>=0) break; /* 已回收任务。 */
        if (errno!=EINTR) return -1; /* 真正的等待故障。 */
    }
    return WIFEXITED(status)?WEXITSTATUS(status):-1; /* 保留崩溃及配置错误。 */
}

/* 作用  更新后台任务状态及下次可执行时间。
 * 输入  任务编号、目标状态和延迟秒数。
 * 输出  更新数据库，成功返回 0，失败返回 -1。 */
static int set_state(sqlite3_int64 id,const char *state,int delay)
{
    sqlite3_stmt *q=NULL; /* 所有更新仅指向当前工作。 */
    if (voice_prepare(store.db,&q,"UPDATE jobs SET state=?,eligible=unixepoch()+?,tries=tries+CASE WHEN ?='running' THEN 1 ELSE 0 END WHERE id=?")) return -1; /* 写入后可重启恢复。 */
    sqlite3_bind_text(q,1,state,-1,SQLITE_TRANSIENT); /* 保存可显示的状态。 */
    sqlite3_bind_int(q,2,delay); /* 失败时稍后重试。 */
    sqlite3_bind_text(q,3,state,-1,SQLITE_TRANSIENT); /* 仅实际开始时计一次。 */
    sqlite3_bind_int64(q,4,id); /* 不更改其他录音。 */
    return voice_done(q); /* 检查提交。 */
}

/* 作用  取出当前模型版本下一个到期任务并运行。
 * 输入  转写模型目录和分人模型目录。
 * 输出  处理成功返回 1，无待办或停止返回 0，失败返回 -1。 */
static int next_job(const char *asr,const char *speakers)
{
    sqlite3_stmt *q=NULL; /* 同一根目录已由 flock 排他保护。 */
    char input[PATH_MAX],output[PATH_MAX+42],exe[PATH_MAX+24],expected[65]; /* 临时命令参数与输入标识。 */
    sqlite3_int64 id; /* 项目内部的结果编号。 */
    int rc,tries; /* 重试上限及运行结果。 */
    if (voice_prepare(store.db,&q,"SELECT j.id,s.path,j.tries,j.sha FROM jobs j JOIN sources s ON s.sha=j.sha WHERE j.model=? AND j.state IN ('queued','retry') AND j.eligible<=unixepoch() ORDER BY j.id,s.path LIMIT 1")) return -1; /* 保证恢复时按登记顺序继续。 */
    sqlite3_bind_text(q,1,pipeline_tag,-1,SQLITE_TRANSIENT); /* 只处理当前这组分析模型。 */
    rc=sqlite3_step(q); /* 读取待处理任务。 */
    if (rc!=SQLITE_ROW) { /* 空队列或数据库错误。 */
        sqlite3_finalize(q); /* 释放读锁。 */
        return rc==SQLITE_DONE?0:-1; /* 零表示本轮已经排空。 */
    }
    id=sqlite3_column_int64(q,0); /* 保存任务唯一号。 */
    rc=snprintf(input,sizeof(input),"%s/%s",root_path,sqlite3_column_text(q,1)); /* 指向一个已验证的本地来源。 */
    tries=sqlite3_column_int(q,2); /* 连续三次失败后需要手动重试。 */
    snprintf(expected,sizeof(expected),"%s",sqlite3_column_text(q,3)); /* 检查运行期间文件未被替换。 */
    sqlite3_finalize(q); /* 慢推理不锁数据库。 */
    if (rc<0 || rc>=(int)sizeof(input)) return -1; /* 拒绝路径截断。 */
    snprintf(output,sizeof(output),"%s/job-%lld.json",store.dir,(long long)id); /* 输出在私有目录内原子发布。 */
    snprintf(exe,sizeof(exe),"%s/smartglass_analyze",program); /* 无需 PATH 或 shell。 */
    if (set_state(id,"running",0)) return -1; /* 先持久化运行中状态。 */
    char *args[]={exe,input,output,"--asr-dir",(char *)asr,"--speaker-dir",(char *)speakers,"--language","zh","--windowed","yes",NULL}; /* 默认普通话，离线单进程。 */
    struct stat result; /* 上一次在发布 JSON 后断电时可直接采用。 */
    rc=lstat(output,&result)==0 && S_ISREG(result.st_mode) && result.st_size>2 ? 0 : child_run(args); /* 已原子发布的本机结果不重复推理。 */
    char verified[65]; /* 核验正在分析的文件仍代表同一任务。 */
    if (!rc && (voice_digest(input,verified) || strcmp(verified,expected))) { /* 源在分析期间被替换。 */
        unlink(output); /* 仅删除本次任务创建的无效结果。 */
        rc=-1; /* 待重新扫描。 */
    }
    const char *state=stopping?"queued":!rc?"done":tries>=2?"failed":"retry"; /* 明确退出、成功与失败重试。 */
    if (set_state(id,state,rc && !stopping?30:0)) return -1; /* 先保存可恢复结果。 */
    return stopping?0:rc?-1:1; /* 单次运行也可以报告错误。 */
}

/* 作用  运行 smartglass_hub 的归档扫描与离线分析队列。
 * 输入  命令行指定的操作、录音根和模型路径。
 * 输出  返回进程退出码，并按操作更新本地队列和分析结果。 */
int main(int argc,char **argv)
{
    struct sigaction action={0}; /* 让阻塞等待可由停止信号打断。 */
    char lock_path[PATH_MAX+20],voice_exe[PATH_MAX+24],vad[PATH_MAX],seg[PATH_MAX],emb[PATH_MAX]; /* 模型目录和互斥文件。 */
    int lock=-1,ret=1,once; /* 程序持有一个库和一个锁。 */
    if (argc!=6 || (strcmp(argv[1],"watch") && strcmp(argv[1],"once") && strcmp(argv[1],"retry"))) { /* 拒绝不完整配置。 */
        fputs("用法：smartglass_hub watch|once|retry 录音根 ASR目录 分人目录 声纹模型\n",stderr); /* 服务和人工排查共用入口。 */
        return 2; /* 参数无效。 */
    }
    once=strcmp(argv[1],"watch")!=0; /* 一次运行用于部署验收。 */
    umask(0077); /* 结果和索引均属本地用户。 */
    if (voice_store_open(&store,argv[2])) return 1; /* 首次建立私有录音库。 */
    if (!realpath(argv[2],root_path) || voice_digest(argv[5],voice_tag)) goto done; /* 标准化根路径并锁定模型版本。 */
    ssize_t len=readlink("/proc/self/exe",program,sizeof(program)-1); /* 根据本程序定位同版工具。 */
    if (len<0 || len>=(ssize_t)sizeof(program)-1) goto done; /* 路径超长不能运行。 */
    program[len]=0; /* 以字符串形式使用路径。 */
    char *slash=strrchr(program,'/'); /* 截取安装目录。 */
    if (!slash) goto done; /* 程序路径无效。 */
    *slash=0; /* 程序目录内有两个兄弟工具。 */
    snprintf(voice_exe,sizeof(voice_exe),"%s/smartglass_voice",program); /* 处理新登记样本。 */
    if (snprintf(vad,sizeof(vad),"%s/silero_vad.onnx",argv[3])>=(int)sizeof(vad) ||
        snprintf(seg,sizeof(seg),"%s/segmentation.int8.onnx",argv[4])>=(int)sizeof(seg) ||
        snprintf(emb,sizeof(emb),"%s/campplus-zh-cn.onnx",argv[4])>=(int)sizeof(emb)) goto done; /* 每个模型路径都要完整。 */
    if (pipeline_digest(argv[3],vad,seg,emb)) goto done; /* 启动时核验全套模型一次。 */
    snprintf(lock_path,sizeof(lock_path),"%s/worker.lock",store.dir); /* 内核随进程退出释放锁。 */
    lock=open(lock_path,O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600); /* 不跟随其他文件。 */
    if (lock<0 || flock(lock,LOCK_EX|LOCK_NB)) { /* 服务已经运行时拒绝第二个后台。 */
        perror("语音后台锁"); /* 可区分重启和手工重复启动。 */
        goto done; /* 不干扰正在推理的进程。 */
    }
    if (voice_sql(store.db,"CREATE TABLE IF NOT EXISTS sources(path TEXT PRIMARY KEY,bytes INTEGER,stamp INTEGER,inode INTEGER,dev INTEGER,sha TEXT NOT NULL);CREATE INDEX IF NOT EXISTS source_hash ON sources(sha);CREATE TABLE IF NOT EXISTS jobs(id INTEGER PRIMARY KEY,sha TEXT NOT NULL,model TEXT NOT NULL,state TEXT NOT NULL DEFAULT 'queued',tries INTEGER NOT NULL DEFAULT 0,eligible INTEGER NOT NULL DEFAULT 0,UNIQUE(sha,model));UPDATE jobs SET state='queued' WHERE state='running'")) goto done; /* 崩溃后重排未结束任务。 */
    if (!strcmp(argv[1],"retry") && voice_sql(store.db,"UPDATE jobs SET state='queued',tries=0,eligible=0 WHERE state IN ('failed','retry')")) goto done; /* 手动恢复已修复的模型或文件。 */
    if (setenv("SMARTGLASS_RECORD_DIR",root_path,1) || setenv("SMARTGLASS_SPEAKER_MODEL",argv[5],1)) goto done; /* 对话输出能使用同一人物库。 */
    action.sa_handler=stop_service; /* 只设置退出标志。 */
    sigemptyset(&action.sa_mask); /* 不额外屏蔽其他信号。 */
    sigaction(SIGTERM,&action,NULL); /* 支持 systemd 正常关闭。 */
    sigaction(SIGINT,&action,NULL); /* 支持终端 Ctrl+C 收尾。 */
    char *extract[]={voice_exe,"extract",root_path,argv[5],vad,seg,emb,NULL}; /* 原生 C 新登记提取程序。 */
    ret=0; /* 后续按本轮实际状态修改。 */
    do { /* 扫描已封存录音，新文件在下一轮自动进入分析。 */
        if (nftw(root_path,record_file,10,FTW_PHYS|FTW_ACTIONRETVAL) && !stopping) ret=1; /* 不跟随录音树中的软链接。 */
        struct statvfs fs; /* 空间紧张时只入队，等待人工清空。 */
        if (!stopping && !statvfs(root_path,&fs) && (uint64_t)fs.f_bavail*fs.f_frsize>=1073741824u) { /* 为系统和采集保留 1 GiB。 */
            sqlite3_stmt *pending=NULL; /* 没有待提取样本时避免反复加载模型。 */
            if (!voice_prepare(store.db,&pending,"SELECT 1 FROM enrollment e WHERE e.state IN ('sample','active') AND NOT EXISTS(SELECT 1 FROM voices v WHERE v.enroll=e.id AND v.model=?) AND NOT EXISTS(SELECT 1 FROM rejected r WHERE r.enroll=e.id AND r.model=?) LIMIT 1")) {
                sqlite3_bind_text(pending,1,voice_tag,-1,SQLITE_TRANSIENT); /* 检查同权重模板。 */
                sqlite3_bind_text(pending,2,voice_tag,-1,SQLITE_TRANSIENT); /* 质量拒绝不重复运行。 */
                int needed=sqlite3_step(pending)==SQLITE_ROW; /* 只读一个匹配。 */
                sqlite3_finalize(pending); /* 运行模型前归还读锁。 */
                if (needed && child_run(extract)) ret=1; /* 保留提取错误，常规录音仍可处理。 */
            }
            int rc; /* 每次选取一个任务。 */
            do { rc=next_job(argv[3],argv[4]); } while (rc>0 && once && !stopping); /* 一次验收可排空队列，常驻服务兼顾登记。 */
            if (rc<0) ret=1; /* 错误写入任务状态。 */
        } else if (!stopping && once) ret=1; /* 一次执行报告空间不足。 */
        if (!once && !stopping) sleep(4); /* 空闲时降低系统负载。 */
    } while (!once && !stopping); /* 收到停止请求便退出。 */
done:
    if (lock>=0) close(lock); /* 释放本机排他运行资格。 */
    voice_store_close(&store); /* 回收数据库。 */
    return ret; /* 返回值可用于部署检查。 */
}
