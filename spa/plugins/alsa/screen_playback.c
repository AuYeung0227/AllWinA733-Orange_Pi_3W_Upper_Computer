#define _DEFAULT_SOURCE /* closefrom 用于释放播放进程不持有的显示与终端。 */

#include <alsa/asoundlib.h> /* 使用 ALSA PCM 播放本地音频。 */
#include <endian.h> /* WAV 中的 PCM16 数据始终按小端次序保存。 */
#include <errno.h> /* 区分文件读错误、信号中断与立即返回。 */
#include <signal.h> /* 独立终止本地播放。 */
#include <stdio.h> /* 根据 ALSA 返回码输出故障。 */
#include <sys/prctl.h> /* 面板意外退出时也停止子进程。 */
#include <sys/wait.h> /* 非阻塞回收播放进程。 */
#include <time.h> /* 给正常退出留少量时间。 */
#include <unistd.h> /* 文件读取、进程创建和释放。 */
#include "screen_archive.h" /* 复用已完成 WAV 的格式检查。 */
#include "screen_playback.h" /* 面板异步播放接口。 */

/* 作用  将 16 kHz 单声道 PCM 插值为 48 kHz 双声道。
 * 输入  输入采样、采样数、跨块衔接的前一样本及输出缓冲。
 * 输出  每个输入样本写出三帧立体声，更新前一样本，无返回值。 */
static void playback_stereo_48k(const uint16_t *input, size_t count, int *previous, int16_t *output)
{
    size_t i; /* 输入中的一个采样点就是一帧 16 kHz 单声道。 */
    int sample, phase; /* 用较宽的整数计算相邻采样点之差。 */
    int16_t value; /* 保存即将同时送到左右声道的一个采样值。 */

    for (i = 0; i < count; i++) { /* 逐个展开输入采样点，跨块沿用上一点。 */
        sample = (int16_t)le16toh(input[i]); /* 恢复 WAV 内有正负号的 16 位声音幅值。 */
        for (phase = 1; phase <= 3; phase++) { /* 48 kHz 的同一段时间正好容纳三帧。 */
            value = (int16_t)(*previous + (sample - *previous) * phase / 3); /* 线性插值，最后一帧恰好等于当前点。 */
            *output++ = value; /* 左声道播放这一个采样值。 */
            *output++ = value; /* 右声道同步播放同一值。 */
        }
        *previous = sample; /* 下一帧从当前值开始衔接。 */
    }
}

/* 作用  在播放子进程中把一段 WAV 正文写入 ALSA。
 * 输入  已打开文件、PCM 字节数、设备名和正文起始偏移。
 * 输出  正常播放并排空返回 0，读取或设备失败返回 -1。 */
static int playback_wav(int fd, uint32_t remaining, const char *device,off_t start)
{
    snd_pcm_t *pcm = NULL; /* 播放进程独占声卡句柄。 */
    uint16_t input[320]; /* 一次读取 20 毫秒的 16 kHz 单声道归档。 */
    int16_t stereo[320 * 3 * 2]; /* 同一块转换后为 960 帧，每帧含左右两个采样。 */
    const uint8_t *data; /* 指向本轮真正送给 ALSA 的字节。 */
    const uint32_t bytes = remaining; /* 第一块用第一个样本初始化插值起点。 */
    size_t wanted, needed, count_frames, frame_bytes, done; /* 文件按字节读取，声卡按输出帧写入。 */
    snd_pcm_sframes_t frames; /* 写成功时返回本次接收的输出帧数。 */
    ssize_t count; /* 文件实际读取结果。 */
    int previous = 0, use_stereo; /* 记住上一采样以及最终选用的播放格式。 */
    int ret, result = -1; /* ALSA 状态与面向进程退出的结果。 */

    if (start != lseek(fd,start,SEEK_SET)) { /* 定位整段或选中句子的首个 PCM 样本。 */
        perror("WAV PCM offset"); /* 系统调用错误由 errno 提供。 */
        return -1; /* 不从未知偏移开始播放。 */
    }
    ret = snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0); /* 只在独立进程执行可能耗时的打开操作。 */
    if (0 > ret) { /* ALSA 返回错误码，与 errno 无关。 */
        fprintf(stderr, "打开音频设备失败 %s: %s\n", device, snd_strerror(ret)); /* 输出真实 ALSA 错误。 */
        return -1; /* 此时没有需要关闭的 PCM。 */
    }
    ret = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 100000); /* 优先使用在目标 HDMI 屏实测过的 48 kHz 双声道。 */
    use_stereo = (0 == ret); /* 只有配置成功才写扩展后的双声道缓冲。 */
    if (!use_stereo) /* 有些原始 PCM 设备只支持档案本身的采样格式。 */
        ret = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 1, 16000, 1, 100000); /* 兼容仍需 16 kHz 单声道的输出设备。 */
    if (0 > ret) { /* 两种格式都无法使用时向界面报告播放失败。 */
        fprintf(stderr, "配置 PCM 失败: %s\n", snd_strerror(ret)); /* 保留格式和设备错误。 */
        goto out; /* 关闭已经打开的声音设备。 */
    }
    while (0 < remaining) { /* WAV 头确定了需要读取的数据上界。 */
        wanted = remaining > sizeof(input) ? sizeof(input) : remaining; /* 末块也以 WAV 声明的剩余字节为上界。 */
        needed = wanted; /* 本轮所有请求的数据都还未读取。 */
        while (0 < needed) { /* 补齐普通文件可能发生的短读。 */
            if (needed > wanted || needed > sizeof(input)) { /* 确保本次短读的剩余长度仍在输入缓冲中。 */
                errno = EIO; /* 不允许使用超出块大小的读请求。 */
                perror("WAV PCM read length"); /* 输出缓冲范围异常。 */
                goto out; /* 退出并关闭音频设备。 */
            }
            count = read(fd, (uint8_t *)input + (wanted - needed), needed); /* 文件偏移按字节计算，短读后继续补齐。 */
            if (0 > count && EINTR == errno) /* 信号可打断普通文件 I/O。 */
                continue; /* 保持现有数据，继续读剩余字节。 */
            if (0 >= count || (size_t)count > needed) { /* 提前结束或异常长度都不能用来播放。 */
                if (0 <= count) /* EOF 和异常的正数不是系统返回的错误码。 */
                    errno = EIO; /* 报告无法读足预期的 PCM 字节。 */
                perror("读取 WAV 音频"); /* 打印文件 I/O 的真实失败。 */
                goto out; /* 不用错误数据填充扬声器。 */
            }
            needed -= (size_t)count; /* 确认不下溢后扣掉实际读入的字节。 */
        }
        count_frames = wanted / sizeof(input[0]); /* 计算本轮从 WAV 读到的单声道帧数。 */
        data = (const uint8_t *)input; /* 单声道设备直接接收文件中的小端字节。 */
        frame_bytes = sizeof(input[0]); /* 原始单声道帧只含一个 16 位采样。 */
        if (use_stereo) { /* 只在选择了双声道输出时转换。 */
            if (remaining == bytes) /* 第一块还没有可用的前一个采样值。 */
                previous = (int16_t)le16toh(input[0]); /* 播放从真实首样本平稳开始。 */
            playback_stereo_48k(input, count_frames, &previous, stereo); /* 把当前块展开，保留插值状态到下一块。 */
            data = (const uint8_t *)stereo; /* 使用本机字节序的 S16 缓冲。 */
            count_frames *= 3; /* 输出帧数增为三倍，播放时长与录音相同。 */
            frame_bytes = 2 * sizeof(stereo[0]); /* 一帧双声道包含两个 16 位采样。 */
        }
        done = 0; /* 从第一帧开始向声卡提交。 */
        while (done < count_frames) { /* 短写只重送尚未提交的输出帧。 */
            frames = snd_pcm_writei(pcm, data + done * frame_bytes, count_frames - done); /* 按真实帧宽换算缓冲内的字节地址。 */
            if (0 < frames) { /* 音频设备接受了一部分数据。 */
                done += (size_t)frames; /* 以输出帧为单位推进，单声道和双声道共用。 */
                continue; /* 继续写其余数据。 */
            }
            if (0 == frames || -EAGAIN == frames) /* 防止临时无可用空间时忙等。 */
                ret = snd_pcm_wait(pcm, 500); /* 只让独立播放进程等待设备。 */
            else /* 欠载或挂起时按 ALSA 文档复位。 */
                ret = snd_pcm_recover(pcm, (int)frames, 1); /* 已播放数据不会在此重发。 */
            if (0 > ret) { /* 设备拔掉或真正无法恢复时结束本次播放。 */
                fprintf(stderr, "输出 PCM 失败: %s\n", snd_strerror(ret)); /* 错误留在启动终端。 */
                goto out; /* 资源收尾与正常路径一致。 */
            }
        }
        remaining -= (uint32_t)wanted; /* 本轮数据已经全部交给 ALSA。 */
    }
    ret = snd_pcm_drain(pcm); /* 让文件结尾已经排队的声音正常播放。 */
    if (0 > ret) /* 驱动也可能在最后等待时断开。 */
        fprintf(stderr, "结束 PCM 播放失败: %s\n", snd_strerror(ret)); /* 不静默当成成功。 */
    else /* PCM 排队声已播放完。 */
        result = 0; /* 告知面板正常结束。 */
out:
    ret = snd_pcm_close(pcm); /* 打开成功时始终归还声卡句柄。 */
    if (0 > ret) { /* 关闭时仍记录设备异常。 */
        fprintf(stderr, "关闭 PCM 失败: %s\n", snd_strerror(ret)); /* 保留 ALSA 的结果。 */
        result = -1; /* 让面板显示失败。 */
    }
    return result; /* 父进程用退出码更新提示。 */
}

/* 作用  接管已定位的 PCM 描述符并启动分段回听。
 * 输入  播放状态、文件描述符、字节数、设备和起止毫秒，结束值 0 表示播到结尾。
 * 输出  各分支均接管描述符，成功记下子进程并返回 0，失败返回 -1。 */
int screen_playback_fd(struct screen_playback *playback,int fd,uint32_t bytes,const char *device,uint32_t begin_ms,uint32_t end_ms)
{
    struct sigaction action = {0}; /* 子进程恢复 SIGTERM 的默认终止行为。 */
    sigset_t signals, old; /* 在 fork 前阻塞 SIGTERM，消除启动瞬间停止的丢信号窗口。 */

    pid_t parent, pid; /* 识别本面板和本次新建的播放进程。 */
    int error,ret; /* 当前函数接管已打开文件，父子进程各自关闭。 */

    if (0 < playback->pid) { /* 只有一个本地播放进程可以运行。 */
        close(fd); /* 忙时也须释放调用者交来的文件。 */
        errno = EBUSY; /* 等待正在播放或正在停止的任务。 */
        return -1; /* 不叠加声音。 */
    }

    off_t pcm_start=lseek(fd,0,SEEK_CUR); /* 归档读取器已定位于该 WAV 的真实 PCM 正文。 */
    if (pcm_start<0) { close(fd); return -1; } /* 不对不可定位的输入播放。 */
    if (end_ms) { /* 用户在对话页选择单句。 */
        if (begin_ms>=end_ms || (uint64_t)begin_ms*32>=bytes || (uint64_t)(end_ms-1)*32>=bytes) { /* 最后一毫秒可只包含部分样本。 */
            close(fd); /* 不向声卡提交越界内容。 */
            errno=EINVAL; /* 用统一错误反馈无效的时间范围。 */
            return -1; /* 保留原录音。 */
        }
        uint64_t stop=(uint64_t)end_ms*32; /* 防止毫秒值乘法溢出。 */
        bytes=(uint32_t)((stop<bytes?stop:bytes)-(uint64_t)begin_ms*32); /* 最后一窗恰好停在文件末尾。 */
    }
    sigemptyset(&signals); /* 初始化本次需要阻塞的信号集合。 */
    sigaddset(&signals, SIGTERM); /* 只阻塞明确的停止信号。 */
    if (0 > sigprocmask(SIG_BLOCK, &signals, &old)) { /* 确保子进程在配置前不会吞掉停止请求。 */
        error = errno; /* 清理前保留实际原因。 */
        close(fd); /* 这次未启动播放器。 */
        errno = error; /* 返回系统错误。 */
        return -1; /* 不留未使用的 WAV 描述符。 */
    }
    parent = getpid(); /* 检查父进程在子进程准备期间是否已退出。 */
    pid = fork(); /* 声卡可能阻塞的操作在独立进程中执行。 */
    error = errno; /* 保存 fork 失败的真实错误。 */
    if (0 == pid) { /* 子进程只保留已核验的 WAV。 */
        action.sa_handler = SIG_DFL; /* 不沿用面板的退出标记。 */
        sigemptyset(&action.sa_mask); /* 正常退出不需要额外屏蔽信号。 */
        if (0 > sigaction(SIGTERM, &action, NULL) || 0 > prctl(PR_SET_PDEATHSIG, SIGTERM) || parent != getppid()) /* 父进程异常退出也能停止音频。 */
            _exit(1); /* 不留下孤立的播放任务。 */
        sigdelset(&old, SIGTERM); /* 无论调用现场如何，都允许播放进程被面板终止。 */
        if (0 > sigprocmask(SIG_SETMASK, &old, NULL)) /* 完成子进程信号初始化。 */
            _exit(1); /* 不启动不可控的声音输出。 */
        if (3 != fd) { /* 固定 WAV 描述符，便于关闭其余非标准描述符。 */
            if (0 > dup2(fd, 3)) /* 移动 WAV 到固定位置。 */
                _exit(1); /* 失败时由内核释放继承的描述符。 */
            close(fd); /* 旧位置只在移动前有效。 */
        }
        closefrom(4); /* 释放子进程继承的 DRM、evdev、字体和接收终端。 */
        ret = playback_wav(3,bytes,device,pcm_start+(off_t)begin_ms*32); /* 在本进程读取并播放有限正文。 */
        close(3); /* 结束后释放 WAV 文件。 */
        _exit(0 == ret ? 0 : 1); /* 不刷新父进程复制过来的输出缓冲。 */
    }
    sigprocmask(SIG_SETMASK, &old, NULL); /* 恢复面板原有的信号掩码。 */
    close(fd); /* 父进程不需要继续持有录音文件。 */
    if (0 > pid) { /* fork 失败时没有播放子进程。 */
        errno = error; /* 恢复实际系统故障。 */
        return -1; /* 保留原来的面板状态。 */
    }
    playback->pid = pid; /* 父进程只负责等待和取消。 */
    playback->state = SCREEN_PLAYBACK_ACTIVE; /* 正在启动或播放，由退出状态报告后续结果。 */
    return 0; /* 立即返回并继续触摸及接收事件处理。 */
}

/* 作用  从选中录音回听指定毫秒区间。
 * 输入  播放状态、根目录、条目、设备及起止时间。
 * 输出  成功启动返回 0，打开或启动失败返回 -1。 */
int screen_playback_range(struct screen_playback *playback,const char *root,const struct screen_recording *item,const char *device,uint32_t begin_ms,uint32_t end_ms)
{
    uint32_t bytes=0; /* 保存归档模块核验过的 PCM 长度。 */
    int fd=screen_archive_open(root,item,&bytes); /* 重新核对刚才在列表中看到的完整文件。 */
    if (fd<0) return -1; /* 文件已移动或损坏。 */
    return screen_playback_fd(playback,fd,bytes,device,begin_ms,end_ms); /* 播放器接管并关闭文件。 */
}

/* 作用  从头播放列表中的整段录音。
 * 输入  播放状态、根目录、选中条目及 ALSA 设备。
 * 输出  接收播放请求返回 0，失败返回 -1。 */
int screen_playback_start(struct screen_playback *p,const char *root,const struct screen_recording *item,const char *device)
{
    return screen_playback_range(p,root,item,device,0,0); /* 列表原有按钮继续播放整段。 */
}

/* 作用  轮询子进程并更新播放结果。
 * 输入  播放状态。
 * 输出  回收进程或更新结束状态返回 1，否则返回 0。 */
int screen_playback_update(struct screen_playback *playback)
{
    int status; /* 子进程退出码。 */
    pid_t ret; /* 是否已经可以回收。 */

    if (0 >= playback->pid) /* 无播放任务时不调用 waitpid。 */
        return 0; /* 现有界面无需改变。 */
    ret = waitpid(playback->pid, &status, WNOHANG); /* 不等待仍正在播的任务。 */
    if (0 == ret || (0 > ret && EINTR == errno)) /* 任务还活着或被信号打断。 */
        return 0; /* 下一轮再查询。 */
    if (SCREEN_PLAYBACK_STOPPING == playback->state || (0 < ret && WIFEXITED(status) && 0 == WEXITSTATUS(status))) /* 用户停止和播放完整都恢复空闲。 */
        playback->state = SCREEN_PLAYBACK_IDLE; /* 可以选择下一段录音。 */
    else /* 其余结束状态表示设备或文件发生错误。 */
        playback->state = SCREEN_PLAYBACK_ERROR; /* 由面板提示到终端查看原因。 */
    playback->pid = 0; /* 退出后不再发信号给旧 PID。 */
    return 1; /* 告知面板需要重绘。 */
}

/* 作用  请求当前播放子进程退出。
 * 输入  播放状态。
 * 输出  需要停止时发送信号并标记正在停止，无返回值。 */
void screen_playback_stop(struct screen_playback *playback)
{
    if (0 < playback->pid && SCREEN_PLAYBACK_STOPPING != playback->state) { /* 只向当前播放子进程发一次退出通知。 */
        kill(playback->pid, SIGTERM); /* 播放退出后内核会归还 PCM 描述符。 */
        playback->state = SCREEN_PLAYBACK_STOPPING; /* 先禁用新的播放直到已回收。 */
    }
}

/* 作用  退出面板时停止并回收播放器。
 * 输入  播放状态。
 * 输出  清理子进程及播放状态，无返回值。 */
void screen_playback_close(struct screen_playback *playback)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 25000000}; /* 短休眠避免退出时忙等。 */
    unsigned int tries; /* 允许有限时间等待子进程退出。 */
    pid_t ret; /* 最终回收子进程的结果。 */

    screen_playback_stop(playback); /* 面板退出也停止本地播放。 */
    for (tries = 0; tries < 12 && 0 < playback->pid; tries++) { /* 等待约三百毫秒。 */
        screen_playback_update(playback); /* 回收已经结束的直接子进程。 */
        if (0 < playback->pid) /* 仍在退出中才稍等。 */
            nanosleep(&delay, NULL); /* 避免对运行中的子进程频繁询问。 */
    }
    if (0 < playback->pid) { /* 极端情况下退出不应留下播放进程。 */
        kill(playback->pid, SIGKILL); /* 只强制结束自己刚启动的播放任务。 */
        do { /* 被信号打断时继续回收。 */
            ret = waitpid(playback->pid, NULL, 0); /* 释放进程表记录。 */
        } while (0 > ret && EINTR == errno); /* 其他错误不能通过等待解决。 */
        playback->pid = 0; /* 后续调用不再使用该 PID。 */
    }
}
