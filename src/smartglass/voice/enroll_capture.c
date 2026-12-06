#include "enroll_capture.h" /* 固件登记使用独立、不播放声音的接收线程。 */
#include "archive.h" /* 复用严格短写、磁盘预算和 WAV 头。 */
#include <errno.h> /* 读取 socket 出错的原因。 */
#include <fcntl.h> /* 只在已打开的登记目录内访问文件。 */
#include <poll.h> /* 通知到达时立即解码。 */
#include <stdio.h> /* 保存本机计数。 */
#include <string.h> /* 新登记的所有计数从零开始。 */
#include <sys/socket.h> /* 逐包接收并检查截断。 */
#include <sys/stat.h> /* 验证完整 WAV 的实际长度。 */
#include <unistd.h> /* 同步、关闭和原子发布。 */

/* 作用  读取登记协议中可能未对齐的 32 位字段。
 * 输入  指向四个小端字节的 p。
 * 输出  返回解码后的无符号值。 */
uint32_t enroll_word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; /* 不能假设固件字段对齐。 */
}
/* 作用  构造登记请求中的 32 位字段。
 * 输入  可写的四字节缓冲 p 及数值 n。
 * 输出  按小端顺序写入 p，无返回值。 */
void enroll_put(uint8_t *p, uint32_t n)
{
    for (unsigned i=0;i<4;i++) /* 小端顺序固定，与 CPU 对齐无关。 */
        p[i]=(uint8_t)(n>>(8*i)); /* 取出相应字节。 */
}
/* 作用  在登记线程中接收、核序并解码音频。
 * 输入  指向本次 enroll_capture 状态的 arg。
 * 输出  把 PCM 写入临时文件，更新帧数或错误标志，线程返回 NULL。 */
static void *listen_audio(void *arg)
{
    struct enroll_capture *c=arg; /* 只有本线程修改帧计数。 */
    struct pollfd fd={.fd=c->socket,.events=POLLIN}; /* 监听既有 AcquireNotify 文件。 */
    uint8_t packet[AUDIO_PACKET_MAX]; /* 一条完整通知。 */
    opus_int16 pcm[AUDIO_SAMPLES]; /* 目标板为小端，输出单声道 PCM16。 */
    uint16_t seq; /* 本包的固件序号。 */
    ssize_t n; /* 读取字节数。 */
    for (;;) { /* 持续收包直到命令线程要求收尾。 */
        int ready=poll(&fd,1,100); /* 终态后保留一次空闲等待来排尽尾包。 */
        if (ready<0 && errno==EINTR) /* 系统信号不会破坏包序。 */
            continue; /* 重新等待。 */
        if (ready<0 || (fd.revents&(POLLERR|POLLNVAL)) || ((fd.revents&POLLHUP) && !(fd.revents&POLLIN))) { /* 连接丢失单独报告。 */
            c->bad=1; /* 不允许自动启用不完整样本。 */
            break; /* 已无可用通知。 */
        }
        if (!ready) { /* 当前没有包。 */
            if (atomic_load(&c->stopping)) /* 主线程已取得终态或已超时。 */
                break; /* 结束本会话。 */
            continue; /* 仍在等待第一包或下一包。 */
        }
        n=recv(c->socket,packet,sizeof(packet),MSG_TRUNC|MSG_DONTWAIT); /* 保留包边界并检测过长数据。 */
        if (n<0 && (errno==EINTR || errno==EAGAIN)) /* 就绪状态可能已变化。 */
            continue; /* 等下一次事件。 */
        if (n<=0 || n>(ssize_t)sizeof(packet) || protocol_audio(packet,(size_t)n,&seq)) { /* 校验 Opus、分片号和采样长度。 */
            c->bad=1; /* 中间损坏不能静默补零。 */
            break; /* 等主线程保存错误状态。 */
        }
        if (c->frames && (uint16_t)(c->last+1)!=seq) /* 回绕序号仍必须严格连续。 */
            c->bad=1; /* 拒绝重复包或丢包样本。 */
        if (c->frames>=1100 || opus_decode(c->decoder,packet+3,(opus_int32)(n-3),pcm,AUDIO_SAMPLES,0)!=AUDIO_SAMPLES ||
            archive_write_all(c->file,pcm,sizeof(pcm))) { /* 最大容量留出少量固件结束余量。 */
            c->bad=1; /* 保留可解释的失败状态。 */
            break; /* 避免继续写满磁盘。 */
        }
        if (!c->frames) /* 记录实际第一包，不假设从零开始。 */
            c->first=seq; /* 对照终态的 first_packet。 */
        c->last=seq; /* 保存回绕后的最后一包。 */
        c->frames++; /* 仅对已成功解码写盘的帧计数。 */
    }
    return NULL; /* 等待主线程关闭文件和解码器。 */
}

/* 作用  创建登记临时 WAV 并启动收音线程。
 * 输入  采集状态、会话目录描述符、通知套接字和最低剩余 MiB。
 * 输出  启动成功返回 0，准备文件、解码器或线程失败返回 -1。 */
int enroll_capture_start(struct enroll_capture *c,int dir,int socket,uint32_t min_free_mib)
{
    uint8_t header[ARCHIVE_WAV_HEADER_SIZE]; /* 建立零帧临时 WAV。 */
    int e; /* Opus 或线程初始化返回值。 */
    memset(c,0,sizeof(*c)); /* 清除旧会话内容。 */
    atomic_init(&c->stopping,0); /* 线程启动前初始化结束标志。 */
    c->socket=socket; /* socket 所有权仍属于 BLE 连接。 */
    if (archive_check_space(dir,min_free_mib,704044)) /* 为本次登记和系统预留空间。 */
        return -1; /* 未准备好不能确认眼镜开始。 */
    c->file=openat(dir,"audio.part",O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600); /* 保留本次独有的临时文件。 */
    if (c->file<0) /* 同一目录不能重复覆盖。 */
        return -1; /* 报告文件创建失败。 */
    c->decoder=opus_decoder_create(AUDIO_RATE,1,&e); /* 创建与发送端一致的单声道解码器。 */
    archive_wav_header(header,0); /* 写入标准 WAV 骨架。 */
    if (c->decoder && !archive_write_all(c->file,header,sizeof(header)) && !fsync(c->file) && !fsync(dir)) { /* 确认磁盘已准备。 */
        e=pthread_create(&c->thread,NULL,listen_audio,c); /* 在确认命令之前启动收包。 */
        if (!e) /* 回调会一直监听至收尾。 */
            return 0; /* 此时才允许发出确认。 */
        errno=e; /* pthread 返回码独立于 errno。 */
    }
    if (c->decoder) /* 初始化失败也须回收已创建的库对象。 */
        opus_decoder_destroy(c->decoder); /* 此时线程尚未启动。 */
    close(c->file); /* 关闭准备失败的临时文件。 */
    unlinkat(dir,"audio.part",0); /* 只清理此请求自己的文件。 */
    return -1; /* 保持错误可见。 */
}

/* 作用  结束登记线程，为后续核验保留 WAV 和收包信息。
 * 输入  本次采集状态 c 和会话目录描述符 dir。
 * 输出  收尾完整返回 0，收包或归档有误返回 -1。 */
int enroll_capture_stop(struct enroll_capture *c,int dir)
{
    uint8_t header[ARCHIVE_WAV_HEADER_SIZE]; /* 用实际帧数回填。 */
    uint8_t receipt[12]={0}; /* 本地尾包、首包和采集有效性。 */
    int fd; /* 写本机证明的文件。 */
    atomic_store(&c->stopping,1); /* 等待线程读完已经到达的包。 */
    pthread_join(c->thread,NULL); /* 之后主线程可以读取计数。 */
    archive_wav_header(header,c->frames); /* 仅发布真实写入的长度。 */
    if (lseek(c->file,0,SEEK_SET)<0 || archive_write_all(c->file,header,sizeof(header)) || fsync(c->file)) /* 保存尾部之前先同步音频。 */
        c->bad=1; /* 写盘失败使样本无法使用。 */
    if (close(c->file)) /* 检查延迟的写入错误。 */
        c->bad=1; /* 不让损坏文件通过审核。 */
    opus_decoder_destroy(c->decoder); /* 无线程继续持有解码器。 */
    enroll_put(receipt,c->frames); /* 真实帧数。 */
    enroll_put(receipt+4,(uint32_t)c->first|((uint32_t)c->last<<16)); /* 两个小端包号。 */
    enroll_put(receipt+8,(uint32_t)c->bad); /* 任何完整性问题都会持久保存。 */
    fd=openat(dir,"received.bin",O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600); /* 与固件回执分开存储。 */
    if (fd<0) /* 无法记录本机证据。 */
        return -1; /* 不启用模板。 */
    int ret=archive_write_all(fd,receipt,sizeof(receipt)) || fsync(fd); /* 先确保计数持久化。 */
    if (close(fd) || fsync(dir)) /* 还需持久化目录项。 */
        ret=-1; /* 报告归档失败。 */
    return ret || c->bad ? -1 : 0; /* 由上层结合设备终态判定。 */
}

/* 作用  把设备回执与本机帧数、序号核对后发布登记样本。
 * 输入  会话目录描述符和设备终态快照。
 * 输出  完整发布 WAV 返回 0，核验或文件操作失败返回 -1。 */
int enroll_capture_publish(int dir,const uint8_t *s)
{
    uint8_t r[12]; /* 重新读取本机实际收包凭据。 */
    uint32_t n=enroll_word(s+44); /* 固件已提交的包数。 */
    uint16_t first=(uint16_t)(s[42]|(uint16_t)s[43]<<8); /* 固件标记的首包。 */
    struct stat st; /* 核对文件名与最终实际长度。 */
    int fd=openat(dir,"received.bin",O_RDONLY|O_NOFOLLOW|O_CLOEXEC); /* 断线恢复沿用相同的检查。 */
    if (fd<0) /* 没有足够证据。 */
        return -1; /* 保持未启用。 */
    ssize_t got=read(fd,r,sizeof(r)); /* 固定长度的小型收据。 */
    close(fd); /* 此后只用本地副本。 */
    uint32_t elapsed=enroll_word(s+26)-enroll_word(s+22); /* 支持设备毫秒时钟自然回绕。 */
    if (elapsed<19500 || elapsed>20500 || n<970 || n>1030) return -1; /* 短录和部分会话不能冒充 20 秒模板。 */
    if (got!=sizeof(r) || s[0]!=1 || s[1]!=4 || s[3]!=1 || s[20] || s[21] || enroll_word(s+34) ||
        !n || n>1100 || n!=enroll_word(s+30) || n!=enroll_word(r) || enroll_word(r+8) ||
        (uint16_t)enroll_word(r+4)!=first || (uint16_t)(enroll_word(r+4)>>16)!=(uint16_t)(first+n-1)) /* 双方回执和完整包序必须完全一致。 */
        return -1; /* 不把部分音频当作完整登记。 */
    if (fstatat(dir,"audio.part",&st,AT_SYMLINK_NOFOLLOW)) { /* 若刚发布后掉电，检查之前的最终文件。 */
        if (errno!=ENOENT || fstatat(dir,"audio.wav",&st,AT_SYMLINK_NOFOLLOW)) /* 两个名字都没有时不能恢复。 */
            return -1; /* 要求重新核验。 */
    }
    if (!S_ISREG(st.st_mode) || (uint64_t)st.st_size!=44+(uint64_t)n*640) /* WAV 字节数也必须匹配。 */
        return -1; /* 防止磁盘残缺或路径异常。 */
    if (renameat(dir,"audio.part",dir,"audio.wav") && errno!=ENOENT) /* 成功后才使用稳定的归档名称。 */
        return -1; /* 保留工作文件便于查验。 */
    return fsync(dir); /* 目录项已稳定才通知人物库。 */
}
