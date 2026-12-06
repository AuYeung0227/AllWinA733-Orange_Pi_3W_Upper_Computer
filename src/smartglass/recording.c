#include <errno.h> /* 文件错误和 EINTR。 */
#include <fcntl.h> /* open/pwrite 的标志。 */
#include <limits.h> /* PATH_MAX 限制路径容量。 */
#include <pthread.h> /* 有界队列的互斥、条件变量和写入线程。 */
#include <stdint.h> /* WAV 字段和时间戳类型。 */
#include <stdio.h> /* 输出诊断与格式化元数据。 */
#include <stdlib.h> /* 分配和释放单个录音上下文。 */
#include <string.h> /* 字符串与队列数据复制。 */
#include <sys/stat.h> /* mkdir/stat 检查目录。 */
#include <time.h> /* 单调时钟与本地日期。 */
#include <unistd.h> /* 文件读写和关闭。 */
#include <opus/opus.h> /* 将每段连续 Opus 解码为 PCM16。 */
#include "archive.h" /* 与恢复程序共用写入、WAV 格式、检查点及空间检查。 */
#include "protocol.h" /* 通知格式和帧参数。 */
#include "recording.h" /* 模块公开接口。 */

#define RECORD_QUEUE 512 /* 最多约 10.24 秒通知；满时停止并明确报错。 */
#define SILENCE_MS 2000 /* 无包两秒仅推断传输边界，不代表一句话结束。 */

struct received_packet {
    uint8_t data[AUDIO_PACKET_MAX]; /* 保存通知副本，不共享接收缓冲区指针。 */
    size_t size; /* 副本的实际字节数。 */
    int64_t mono_ms; /* 接收单调时间，用于边界判断。 */
    int64_t real_ms; /* 接收日历时间，用于目录命名。 */
};

struct recording {
    pthread_t thread; /* 独占录音文件的线程。 */
    pthread_mutex_t mutex; /* 只保护队列和线程间状态，不持锁做文件 I/O。 */
    pthread_cond_t cond; /* 新包、退出或超时唤醒写入线程。 */
    struct received_packet queue[RECORD_QUEUE]; /* 固定容量，禁止无界增长。 */
    size_t head, count; /* 队列读下标和已有包数。 */
    int stopping, failed; /* 由 mutex 保护的终止和故障状态。 */
    char final_reason[48]; /* 主线程传入的内部结束原因，不保存用户文本。 */
    int final_incomplete; /* 连接异常等需要标记不完整。 */
    char root[PATH_MAX]; /* 用户选择的录音根目录。 */
    char clip[PATH_MAX]; /* 当前独立片段目录。 */
    int root_fd, lock_fd; /* 主线程打开根目录并持锁直到写入线程退出。 */
    int clip_fd; /* 写入线程用本片段目录提交检查点。 */
    int raw_fd, wav_fd; /* 仅写入线程使用，-1 表示未打开。 */
    OpusDecoder *decoder; /* 每个连续片段使用独立的解码状态。 */
    uint32_t frames; /* 已成功写入的 20ms 音频帧数。 */
    uint32_t pcm_crc; /* 对完整写入的 PCM 按帧累计 CRC32。 */
    uint32_t segment_frames; /* 每个 WAV 允许的有效帧数上限。 */
    uint32_t min_free_mib; /* 启动时设置，写入线程按同样的 MiB 保留量检查。 */
    uint16_t previous, first, last; /* 全连接包号和当前片段包号范围。 */
    int have_previous, incomplete, next_incomplete; /* 连续性与跨分段警示。 */
    int64_t started_ms, last_mono, checkpoint_ms; /* 当前片段接收时间和落盘节拍。 */
};

/* 作用  为收包或归档取得毫秒时间戳。
 * 输入  realtime 指定日历时钟或单调时钟。
 * 输出  返回毫秒数，读时钟失败返回 -1。 */
int64_t recording_clock_ms(int realtime)
{
    struct timespec ts = {0}; /* 接收系统时钟返回值。 */

    if (0 > clock_gettime(realtime ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts)) /* 按用途选择时钟。 */
        return -1; /* 调用者不能把失败当作有效时间零。 */
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; /* 纳秒转换为毫秒。 */
}

/* 作用  对本次录音写入应用保留空间设置。
 * 输入  录音状态、目标描述符和额外字节数。
 * 输出  允许写入返回 0，空间检查失败返回 -1。 */
static int recording_check_space(const struct recording *r, int fd, uint64_t extra_bytes)
{
    if (0 == archive_check_space(fd, r->min_free_mib, extra_bytes)) /* 会话内沿用同一个最低保留量。 */
        return 0; /* 不在正常接收时输出重复的容量消息。 */
    if (ENOSPC == errno) { /* 日志中同时给出当前使用的阈值。 */
        fprintf(stderr, "录音必须保留至少 %u MiB。请检查录音分区的剩余空间或索引节点。\n", r->min_free_mib); /* 便于小存储机器定位停止原因。 */
        errno = ENOSPC; /* 诊断输出后保留空间不足错误。 */
    }
    return -1; /* 空间不足或预检查失败均不继续写。 */
}

/* 作用  逐级建立录音目录。
 * 输入  所需目录路径 path。
 * 输出  目录就绪返回 0，失败返回 -1。 */
static int make_directories(const char *path)
{
    char buf[PATH_MAX] = {0}; /* 用于逐级构造目录。 */
    struct stat st = {0}; /* 判断已经存在的路径是否为目录。 */
    size_t i, len; /* 字符位置和根目录长度。 */
    char saved; /* 临时保存路径分隔字符。 */

    len = strlen(path); /* 先验证长度再复制。 */
    if (0 == len || sizeof(buf) <= len) { /* 不允许空路径或截断。 */
        errno = ENAMETOOLONG; /* 向上层报告路径无效。 */
        return -1; /* 不对错误路径进行写入。 */
    }
    memcpy(buf, path, len + 1); /* 连同 NUL 复制已验证的路径。 */
    for (i = 1; i <= len; i++) { /* 从第二个字符开始，保留绝对路径根斜杠。 */
        if ('/' != buf[i] && '\0' != buf[i]) /* 仅在完整目录边界操作。 */
            continue; /* 其他字符不需要创建目录。 */
        saved = buf[i]; /* 保存分隔符以便恢复完整路径。 */
        buf[i] = '\0'; /* 暂时得到一个父目录。 */
        if (0 > mkdir(buf, 0700)) { /* 录音目录默认仅当前用户可访问。 */
            if (EEXIST != errno || 0 > stat(buf, &st) || !S_ISDIR(st.st_mode)) /* 已存在文件不能当成目录。 */
                return -1; /* 报错后不继续创建子目录。 */
        }
        buf[i] = saved; /* 恢复分隔符再处理下一层。 */
    }
    return 0; /* 根目录及必要父目录均可用。 */
}

/* 作用  用实际帧数更新当前 WAV 的文件头。
 * 输入  持有当前文件描述符和帧数的录音器 r。
 * 输出  写头成功返回 0，失败返回 -1。 */
static int wav_header(struct recording *r)
{
    uint8_t header[ARCHIVE_WAV_HEADER_SIZE]; /* 与恢复程序使用同一种 PCM WAV 格式。 */
    size_t done = 0; /* pwrite 已写入的头部字节数。 */
    ssize_t ret; /* 头部更新同样可能被信号打断或短写。 */

    archive_wav_header(header, r->frames); /* 根据已经完整写入的帧数构建头部。 */
    while (done < sizeof(header)) { /* 保证头部全部更新。 */
        ret = pwrite(r->wav_fd, header + done, sizeof(header) - done, (off_t)done); /* 不改变数据写入偏移。 */
        if (0 > ret && EINTR == errno) /* 仅对被打断的系统调用重试。 */
            continue; /* 从原偏移继续。 */
        if (0 >= ret) /* 失败或没有进展都视为文件未完成。 */
            return -1; /* 不将该文件发布为 ready。 */
        done += (size_t)ret; /* 只累计真正完成的字节。 */
    }
    return 0; /* 当前长度已写入头部。 */
}

/* 作用  同步已写入的音频和原始包并提交检查点。
 * 输入  当前录音状态 r。
 * 输出  成功返回 0，任一步持久化失败返回 -1。 */
static int sync_checkpoint(struct recording *r)
{
    if (0 > wav_header(r) || 0 > fsync(r->raw_fd) || 0 > fsync(r->wav_fd)) /* 检查点提交之前，先同步原始包和 PCM。 */
        return -1; /* 数据同步失败时保留上一个检查点。 */
    if (0 < r->frames && 0 > archive_checkpoint(r->clip_fd, r->frames, (uint32_t)~r->pcm_crc)) /* 检查点只包含完整帧。 */
        return -1; /* 在临时文件或目录同步失败时报告错误。 */
    return 0; /* 这个片段的当前数据已经提交。 */
}

/* 作用  同步日期目录和根目录的目录项。
 * 输入  录音状态及所涉目录路径 path。
 * 输出  同步成功返回 0，失败返回 -1。 */
static int sync_day(const struct recording *r, const char *path)
{
    int fd, ret, error; /* 日期目录描述符与同步结果。 */

    fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* 取得新片段所在的日期目录。 */
    if (0 > fd) /* 无法同步目录就不能确认片段的位置。 */
        return -1; /* 保留打开失败的原因。 */
    ret = fsync(fd); /* 让日期目录引用的新片段落盘。 */
    error = errno; /* 保留同步失败的系统错误。 */
    if (0 > close(fd) && 0 == ret) /* 检查日期目录的关闭结果。 */
        return -1; /* 同步成功也要报告实际关闭故障。 */
    errno = error; /* close 之后仍能报告 fsync 失败原因。 */
    return 0 > ret ? -1 : fsync(r->root_fd); /* 同步录音根目录引用的日期目录。 */
}

/* 作用  记录本段录音的状态、统计和结束原因。
 * 输入  录音状态、状态字符串 status 及原因 reason。
 * 输出  写出片段元数据，成功返回 0，失败返回 -1。 */
static int metadata(struct recording *r, const char *status, const char *reason)
{
    char path[PATH_MAX], target[PATH_MAX], text[1024]; /* 固定容量路径与受控字段的 JSON。 */
    int fd = -1, length, ret = -1; /* 跟踪已取得资源与失败状态。 */

    if ((int)sizeof(path) <= snprintf(path, sizeof(path), "%s/metadata.json.tmp", r->clip)) /* 不允许路径截断。 */
        return -1; /* 当前片段不能完成元数据写入。 */
    if ((int)sizeof(target) <= snprintf(target, sizeof(target), "%s/metadata.json", r->clip)) /* 生成发布路径。 */
        return -1; /* 不覆盖其他目录。 */
    length = snprintf(text, sizeof(text), "{\n  \"schema\": 1,\n  \"status\": \"%s\",\n  \"reason\": \"%s\",\n  \"started_ms\": %lld,\n  \"sample_rate\": 16000,\n  \"channels\": 1,\n  \"sample_width\": 2,\n  \"frames\": %u,\n  \"duration_ms\": %llu,\n  \"first_sequence\": %u,\n  \"last_sequence\": %u,\n  \"incomplete\": %s,\n  \"integrity\": \"received_packets_only\"\n}\n",
                      status, reason, (long long)r->started_ms, r->frames,
                      (unsigned long long)r->frames * 20, r->first, r->last, r->incomplete ? "true" : "false"); /* 只写内部枚举字符串，不插入用户路径或设备地址。 */
    if (0 > length || sizeof(text) <= (size_t)length) /* 检查格式化结果没有被截断。 */
        return -1; /* 不发布不完整 JSON。 */
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); /* 元数据临时文件仅对当前用户开放。 */
    if (0 > fd) /* 文件无法创建时保留错误状态。 */
        return -1; /* 不进行后续 rename。 */
    if (0 > archive_write_all(fd, text, (size_t)length) || 0 > fsync(fd)) /* 完整写出并要求同步。 */
        goto out; /* 失败时关闭已经打开的文件。 */
    if (0 > close(fd)) { /* 关闭失败不能视为完成。 */
        fd = -1; /* close 后不再重复关闭同一描述符。 */
        return -1; /* 保留临时文件供诊断。 */
    }
    fd = -1; /* 明确资源已经释放。 */
    if (0 > rename(path, target)) /* 同目录原子替换元数据。 */
        goto out; /* 原有有效元数据仍保留。 */
    ret = 0; /* 标记本次元数据操作完成。 */
out:
    if (0 <= fd) /* 只有实际取得的描述符才需要释放。 */
        close(fd); /* 错误路径释放临时文件句柄。 */
    return ret; /* 上层决定是否停止当前录音。 */
}

/* 作用  结束当前片段并提交已经取得的音频和元数据。
 * 输入  录音状态、结束原因及是否不完整标志。
 * 输出  封存或无打开片段返回 0，收尾失败返回 -1。 */
static int seal_clip(struct recording *r, const char *reason, int incomplete)
{
    char source[PATH_MAX], target[PATH_MAX]; /* WAV 临时路径和正式路径。 */
    int ret = 0; /* 汇总当前片段收尾结果。 */

    if (0 > r->raw_fd) /* 没有开始的片段不产生空文件。 */
        return 0; /* 可以继续等待首包或退出。 */
    r->incomplete |= incomplete; /* 任何不完整证据都必须保留。 */
    if (0 > sync_checkpoint(r)) /* 完成前保留最后一个已验证检查点。 */
        ret = -1; /* 同步失败时不发布正常 WAV。 */
    if (0 > close(r->raw_fd)) /* 原始数据句柄由此线程负责关闭。 */
        ret = -1; /* 保留短写/关闭异常。 */
    if (0 > close(r->wav_fd)) /* PCM 文件同样必须成功关闭。 */
        ret = -1; /* 失败时保留 pending 文件。 */
    r->raw_fd = r->wav_fd = -1; /* 关闭后立即清除有效句柄标记。 */
    opus_decoder_destroy(r->decoder); /* 片段结束释放其解码状态。 */
    r->decoder = NULL; /* 防止退出时二次释放。 */
    if ((int)sizeof(source) <= snprintf(source, sizeof(source), "%s/audio.wav.pending", r->clip) ||
        (int)sizeof(target) <= snprintf(target, sizeof(target), "%s/audio.wav", r->clip)) /* 检查两个目标路径。 */
        ret = -1; /* 路径错误时不执行 rename。 */
    if (0 == ret && 0 > rename(source, target)) /* 完成后才发布为正式 WAV。 */
        ret = -1; /* 保留源文件并报告错误。 */
    if (0 > metadata(r, 0 == ret ? "ready" : "error", reason)) /* 最后发布最终状态。 */
        ret = -1; /* 元数据失败也不是完整完成。 */
    if (0 > fsync(r->clip_fd)) /* 同步 WAV 和元数据的目录项。 */
        ret = -1; /* 明确报告归档未能确认落盘。 */
    if (0 > close(r->clip_fd)) /* 片段文件已经收尾，目录描述符可以释放。 */
        ret = -1; /* 关闭失败也保留错误。 */
    r->clip_fd = -1; /* 为下一片段清除前一个目录描述符。 */
    printf("录音片段：%s；帧数=%u；结束=%s；不完整=%d\n", r->clip, r->frames, reason, r->incomplete); /* 便于 SSH 调试。 */
    return ret; /* 磁盘错误由线程传递给接收端。 */
}

/* 作用  为一段新录音选择目录并打开归档文件。
 * 输入  录音状态、首个接收包及其序号。
 * 输出  成功初始化片段返回 0，建目录或打开文件失败返回负值。 */
static int open_clip(struct recording *r, const struct received_packet *packet, uint16_t sequence)
{
    struct tm local = {0}; /* 保存第一包接收时刻的本地日期。 */
    time_t seconds = (time_t)(packet->real_ms / 1000); /* 毫秒转换为日历秒。 */
    char date[16], stamp[32], parent[PATH_MAX], path[PATH_MAX]; /* 固定容量日期和文件路径。 */
    int index, error, length, result = -1; /* 默认系统错误，Opus 初始化错误单独区分。 */

    if (NULL == localtime_r(&seconds, &local)) /* 不把无效时间解释成真实日期。 */
        return -1; /* 停止本次片段创建。 */
    if (0 == strftime(date, sizeof(date), "%Y-%m-%d", &local) ||
        0 == strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local)) /* 生成日期和秒级前缀。 */
        return -1; /* 日期无法格式化时明确失败。 */
    length = snprintf(parent, sizeof(parent), "%s/%s", r->root, date); /* 生成按天归档目录。 */
    if (0 > length || sizeof(parent) <= (size_t)length || 0 > make_directories(parent)) /* 不允许路径截断或目录失败。 */
        return -1; /* 交给后台故障处理。 */
    for (index = 1; index <= 99999; index++) { /* 同秒目录用独立编号避免覆盖。 */
        length = snprintf(r->clip, sizeof(r->clip), "%s/%s_%05d", parent, stamp, index); /* 片段名仅由本地时间和编号组成。 */
        if (0 > length || sizeof(r->clip) <= (size_t)length) /* 检查目录名容量。 */
            return -1; /* 不使用截断目录。 */
        if (0 == mkdir(r->clip, 0700)) /* 原子创建独占片段目录。 */
            break; /* 新目录可以安全写入文件。 */
        if (EEXIST != errno) /* 只有已存在时才尝试下一个编号。 */
            return -1; /* 真实存储故障不能靠重试掩盖。 */
    }
    if (99999 < index) /* 编号已经耗尽。 */
        return -1; /* 不覆盖旧录音。 */
    r->clip_fd = open(r->clip, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 把检查点限制在当前新建目录中。 */
    if (0 > r->clip_fd || 0 > recording_check_space(r, r->clip_fd, ARCHIVE_WAV_HEADER_SIZE) ||
        0 > sync_day(r, parent)) /* 检查实际片段分区及新 WAV 头所需空间，再同步父目录。 */
        goto fail; /* 当前片段没有开始落盘时也统一释放描述符。 */
    r->frames = 0; /* 新片段样本计数从零开始。 */
    r->pcm_crc = ARCHIVE_CRC_INIT; /* 新片段的 PCM 校验独立累计。 */
    r->first = r->last = sequence; /* 记录当前片段的起始包号。 */
    r->started_ms = packet->real_ms; /* 采用第一包接收日历时间。 */
    r->incomplete = r->next_incomplete; /* 保留上一处边界异常的警示。 */
    r->next_incomplete = 0; /* 警示只转交给当前新片段。 */
    r->checkpoint_ms = packet->mono_ms; /* 开始一秒落盘检查点计时。 */
    r->decoder = opus_decoder_create(AUDIO_RATE, 1, &error); /* 每段独立建立单声道解码器。 */
    if (NULL == r->decoder || OPUS_OK != error) { /* 库错误不能使用 errno 解读。 */
        fprintf(stderr, "opus_decoder_create: %s\n", opus_strerror(error)); /* 直接输出库返回的错误。 */
        result = -2; /* 使用内部标记，避免上层误用 perror。 */
        goto fail; /* 回收已创建的片段资源。 */
    }
    length = snprintf(path, sizeof(path), "%s/audio.packets", r->clip); /* 生成原始包路径并取得所需长度。 */
    if (0 > length || sizeof(path) <= (size_t)length) /* 不使用被截断的文件名。 */
        goto fail; /* 防止打开被截断的路径。 */
    r->raw_fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* 原始包禁止覆盖。 */
    if (0 > r->raw_fd) /* 创建失败时不假装正在录音。 */
        goto fail; /* 释放解码器。 */
    length = snprintf(path, sizeof(path), "%s/audio.wav.pending", r->clip); /* 正式完成前使用 pending 后缀。 */
    if (0 > length || sizeof(path) <= (size_t)length) /* 最长文件名也要独立检查。 */
        goto fail; /* 不对截断路径进行写入。 */
    r->wav_fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* 读写权限用于 pwrite 修正 WAV 头。 */
    if (0 > r->wav_fd || 0 > wav_header(r) || ARCHIVE_WAV_HEADER_SIZE != lseek(r->wav_fd, ARCHIVE_WAV_HEADER_SIZE, SEEK_SET)) /* 预留 WAV 头，从 PCM 数据位置开始写。 */
        goto fail; /* 不将半初始化文件发布。 */
    if (0 > metadata(r, "receiving", "first_packet")) /* 尽早记录已创建片段。 */
        goto fail; /* 元数据失败也需要停止。 */
    return 0; /* 当前片段已经准备好写入。 */
fail:
    if (0 <= r->raw_fd) /* 原始文件可能已经创建。 */
        close(r->raw_fd); /* 释放实际取得的资源。 */
    if (0 <= r->wav_fd) /* WAV 可能也已创建。 */
        close(r->wav_fd); /* 保留 pending 文件，不伪装完成。 */
    r->raw_fd = r->wav_fd = -1; /* 防止后续重复关闭。 */
    if (0 <= r->clip_fd) /* 可能已经取得片段目录描述符。 */
        close(r->clip_fd); /* 异常片段仍留在磁盘。 */
    r->clip_fd = -1; /* 避免后台错误分支重复关闭。 */
    if (NULL != r->decoder) /* 仅释放成功取得的库对象。 */
        opus_decoder_destroy(r->decoder); /* 失败时回收解码资源。 */
    r->decoder = NULL; /* 清除悬空指针。 */
    return result; /* 将系统和库错误分类交给线程处理。 */
}

/* 作用  校验序号、解码一帧并按需要换卷。
 * 输入  写盘线程的录音状态和完整接收包。
 * 输出  正常处理或按规则跳过返回 0，归档或解码失败返回负值。 */
static int process_packet(struct recording *r, const struct received_packet *packet)
{
    uint16_t sequence; /* 当前完整通知中的包号。 */
    unsigned int missing = 0; /* 向前缺口的实际包数。 */
    enum sequence_result step; /* 连续性判断结果。 */
    opus_int16 pcm[AUDIO_SAMPLES]; /* 固定大小的 20ms 解码缓冲区。 */
    uint8_t bytes[AUDIO_SAMPLES * 2]; /* 显式生成小端 PCM16 数据。 */
    char line[512]; /* 单行原始包时间戳与十六进制副本。 */
    int length, samples, ret, checkpoint_due; /* 文本长度、样本数、错误返回值及本帧是否需要提交。 */
    size_t i; /* 逐字节/样本转换下标。 */

    if (0 > protocol_audio(packet->data, packet->size, &sequence)) { /* 先检查通知结构和时长。 */
        fprintf(stderr, "坏包：已在此处分段并拒绝该通知\n"); /* 不将坏包解码成伪正常音频。 */
        r->next_incomplete = 1; /* 下一有效片段保留边界异常警示。 */
        return seal_clip(r, "invalid_packet", 1); /* 当前连续前缀可以独立保存。 */
    }
    if (0 <= r->raw_fd && SILENCE_MS <= packet->mono_ms - r->last_mono) /* 队列中的接收时间也参与边界检查。 */
        if (0 > seal_clip(r, "receive_gap", 0)) /* 网络静默不是精确语音边界。 */
            return -1; /* 文件收尾失败需要停止。 */
    if (r->have_previous) { /* 首包没有前序包可比较。 */
        step = protocol_sequence(r->previous, sequence, &missing); /* 处理回绕、缺包和倒序。 */
        if (SEQUENCE_NEXT != step) { /* 任何包序异常都不跨边界拼接。 */
            fprintf(stderr, "包序异常：缺包=%u，类型=%d\n", missing, step); /* 记录可观察的异常。 */
            r->next_incomplete = 1; /* 新连续前缀也带有边界警示。 */
            if (0 > seal_clip(r, "sequence_error", 1)) /* 先完成此前收到的连续数据。 */
                return -1; /* 存储错误向上返回。 */
            if (SEQUENCE_GAP != step) /* 重复或旧包没有新的有效音频。 */
                return 0; /* 不更新前序包号，等待新的前进包。 */
        }
    }
    if (0 <= r->raw_fd && r->segment_frames <= r->frames) /* 包序仍连续，但旧卷已经到达时长上限。 */
        if (0 > seal_clip(r, "segment_limit", 0)) /* 正常换卷不是丢包或接收中断。 */
            return -1; /* 换片失败时停止。 */
    if (0 > r->raw_fd) { /* 第一包才创建日期与片段目录。 */
        ret = open_clip(r, packet, sequence); /* 保留初始化错误的分类。 */
        if (0 > ret) /* 初始化失败不能使用半成品文件。 */
            return ret; /* 将 Opus 错误与系统错误分别传递。 */
    }
    length = snprintf(line, sizeof(line), "%lld %lld ", (long long)packet->real_ms, (long long)packet->mono_ms); /* 保存两种接收时钟。 */
    for (i = 0; i < packet->size; i++) /* 当前协议最大 163 字节，缓冲区容量已覆盖。 */
        length += snprintf(line + length, sizeof(line) - (size_t)length, "%02x", packet->data[i]); /* 原样保留整个通知。 */
    line[length++] = '\n'; /* 每条通知使用单独一行。 */
    checkpoint_due = 0 == r->frames || 1000 <= packet->mono_ms - r->checkpoint_ms; /* 沿用首帧和约每秒一次的检查节拍。 */
    if (checkpoint_due && 0 > recording_check_space(r, r->clip_fd, (uint64_t)length + sizeof(bytes))) /* 写下一批之前考虑即将增加的原始记录和 PCM。 */
        return -1; /* 低于阈值或查空间失败时保留上一次已提交的数据。 */
    if (0 > archive_write_all(r->raw_fd, line, (size_t)length)) /* 原始包必须先于转换数据写入。 */
        return -1; /* 磁盘失败时保留未完成文件。 */
    samples = opus_decode(r->decoder, packet->data + 3, (opus_int32)(packet->size - 3), pcm, AUDIO_SAMPLES, 0); /* 只解码收到的包，不启用补帧。 */
    if (AUDIO_SAMPLES != samples) { /* 深层损坏和长度变化都不能发布为正常 WAV。 */
        fprintf(stderr, "Opus 解码失败或样本数不符：%s\n", 0 > samples ? opus_strerror(samples) : "sample count"); /* 使用 Opus 自己的错误接口。 */
        return -2; /* 原始包和 pending 文件保留，且不误用 errno。 */
    }
    for (i = 0; i < AUDIO_SAMPLES; i++) { /* WAV 固定使用小端 PCM16。 */
        bytes[i * 2] = (uint8_t)(uint16_t)pcm[i]; /* 写入低八位。 */
        bytes[i * 2 + 1] = (uint8_t)((uint16_t)pcm[i] >> 8); /* 写入高八位。 */
    }
    if (0 > archive_write_all(r->wav_fd, bytes, sizeof(bytes))) /* 全帧写出后才增加帧数。 */
        return -1; /* 短写错误不能当作完整帧。 */
    r->pcm_crc = archive_crc32(r->pcm_crc, bytes, sizeof(bytes)); /* 只把完整写出的 PCM 帧纳入检查点。 */
    r->frames++; /* 累计已成功写入的帧数。 */
    r->last = r->previous = sequence; /* 更新当前片段与连接的水位。 */
    r->have_previous = 1; /* 后续通知可以进行包序检查。 */
    r->last_mono = packet->mono_ms; /* 使用接收时间，不使用写盘耗时判断边界。 */
    if (checkpoint_due) { /* 写完此前已通过空间检查的一帧后提交检查点。 */
        if (0 > sync_checkpoint(r) || 0 > metadata(r, "receiving", "checkpoint")) /* 同步数据并更新状态。 */
            return -1; /* 失败立即反馈，不能宣称最多只丢一秒。 */
        r->checkpoint_ms = packet->mono_ms; /* 成功后推进检查点。 */
    }
    return 0; /* 当前完整帧保存成功。 */
}

/* 作用  从有界队列取包，独占解码器和归档文件。
 * 输入  指向录音器状态的线程参数 arg。
 * 输出  更新失败状态及归档文件，线程结果供 recording_stop 回收。 */
static void *writer_thread(void *arg)
{
    struct recording *r = arg; /* 线程独占文件和解码状态。 */
    struct received_packet packet; /* 出队后独立持有当前通知副本。 */
    struct timespec deadline = {0}; /* 条件变量使用单调绝对时间。 */
    int ret, stopping, have_packet, local_failed; /* 同步错误和本轮状态快照。 */

    for (;;) { /* 持续消费有界队列，直到关闭并排空。 */
        ret = pthread_mutex_lock(&r->mutex); /* 仅锁队列和退出标志。 */
        if (ret) { /* pthread 错误使用返回码，不使用 errno。 */
            fprintf(stderr, "pthread_mutex_lock: %s\n", strerror(ret)); /* 报告同步故障。 */
            return r; /* 非空线程结果让 join 能够识别失败。 */
        }
        while (0 == r->count && !r->stopping) { /* 条件变量唤醒后必须重新检查条件。 */
            if (0 > clock_gettime(CLOCK_MONOTONIC, &deadline)) { /* 获取单调等待基准并检查结果。 */
                perror("clock_gettime error"); /* 不能用旧时间进行无界快速超时。 */
                r->failed = r->stopping = 1; /* 在锁内发布失败。 */
                break; /* 释放锁后进入失败清理。 */
            }
            deadline.tv_nsec += 100000000; /* 最长等待 100ms，以便检查收包静默。 */
            if (1000000000 <= deadline.tv_nsec) { /* 修正纳秒进位。 */
                deadline.tv_sec++; /* 增加一秒。 */
                deadline.tv_nsec -= 1000000000; /* 纳秒部分保持有效范围。 */
            }
            ret = pthread_cond_timedwait(&r->cond, &r->mutex, &deadline); /* 等待新数据或边界检查时刻。 */
            if (ETIMEDOUT == ret) /* 超时允许在不持锁状态检查文件边界。 */
                break; /* 离开等待循环。 */
            if (ret) { /* 真实同步错误进入可观察的失败状态。 */
                fprintf(stderr, "pthread_cond_timedwait: %s\n", strerror(ret)); /* 使用返回码说明原因。 */
                r->failed = r->stopping = 1; /* 队列持锁期间发布故障。 */
                break; /* 退出等待。 */
            }
        }
        have_packet = 0 < r->count; /* 在锁内取得队列状态快照。 */
        stopping = r->stopping; /* 在锁内取得终止状态。 */
        local_failed = r->failed; /* 保存故障快照，解锁后不能直接读取共享标志。 */
        if (have_packet) { /* 队列仍有数据时优先排空。 */
            packet = r->queue[r->head]; /* 复制当前队首通知。 */
            r->head = (r->head + 1) % RECORD_QUEUE; /* 环形推进读下标。 */
            r->count--; /* 减少共享队列计数。 */
        }
        pthread_mutex_unlock(&r->mutex); /* 文件处理前必须释放队列锁。 */
        if (local_failed) /* 等待或时钟失败不能发布正常收尾文件。 */
            goto fail; /* 保留错误状态与 pending 数据。 */
        if (have_packet) { /* 当前只处理自己已经复制出的包。 */
            ret = process_packet(r, &packet); /* 接收分层错误，文件和库各用自己的错误来源。 */
            if (-1 == ret) /* 普通系统调用失败才用 errno。 */
                perror("recording file I/O error"); /* 输出例如 ENOSPC、权限或同步错误。 */
            if (0 > ret) /* 实际磁盘或解码错误停止后台。 */
                goto fail; /* 标记错误并保留原始文件。 */
        } else if (stopping) { /* 关闭请求且队列排空后才能收尾。 */
            if (0 > seal_clip(r, r->final_reason, r->final_incomplete)) /* 最终原因由关闭方在锁内设置。 */
                goto fail; /* 收尾错误不能报告成功。 */
            return NULL; /* 文件处理线程正常退出。 */
        } else if (0 <= r->raw_fd && SILENCE_MS <= recording_clock_ms(0) - r->last_mono) { /* 只在队列空时推断静默边界。 */
            if (0 > seal_clip(r, "receive_silence", 0)) /* 同步并关闭当前收到的前缀。 */
                goto fail; /* 磁盘错误需要停止接收。 */
        }
    }
fail:
    fprintf(stderr, "录音后台发生文件或解码错误，未完成数据保留为 pending。\n"); /* 不用 errno 冒充 Opus 错误。 */
    if (0 <= r->raw_fd) { /* 尚未发布的文件只关闭，不改名成成功 WAV。 */
        r->incomplete = 1; /* 失败数据不得被描述为完整。 */
        metadata(r, "error", "storage_or_decode_error"); /* 尽力保留错误元数据，磁盘故障可能使此步也失败。 */
        close(r->raw_fd); /* 释放原始数据句柄。 */
        if (0 <= r->wav_fd) /* WAV 可能已经完成部分写入。 */
            close(r->wav_fd); /* 保留 pending 内容供后续恢复。 */
        r->raw_fd = r->wav_fd = -1; /* 防止外部清理重复关闭。 */
    }
    if (0 <= r->clip_fd) /* 中途失败时仍可能持有片段目录。 */
        close(r->clip_fd); /* 归还描述符，保留检查点和数据文件。 */
    r->clip_fd = -1; /* 后续清理不使用旧目录描述符。 */
    if (NULL != r->decoder) /* 解码器也必须释放。 */
        opus_decoder_destroy(r->decoder); /* 失败时回收库状态。 */
    r->decoder = NULL; /* 清除已释放对象。 */
    pthread_mutex_lock(&r->mutex); /* 发布故障状态需要同步。 */
    r->failed = 1; /* 接收主循环将看到失败并退出。 */
    pthread_mutex_unlock(&r->mutex); /* 不把锁留给主循环。 */
    return NULL; /* 等待主线程 join 回收。 */
}

/* 作用  建立接收队列并启动后台归档线程。
 * 输入  录音器输出地址、根目录、每段帧数和最低剩余 MiB。
 * 输出  成功返回 0 并交出 result，初始化失败返回 -1。 */
int recording_start(struct recording **result, const char *root, uint32_t segment_frames, uint32_t min_free_mib)
{
    struct recording *r = NULL; /* 失败前不向调用者暴露半初始化状态。 */
    pthread_condattr_t attr; /* 为条件变量选择单调时钟。 */
    int ret; /* pthread 返回的错误码。 */

    *result = NULL; /* 确保失败时调用者没有无效指针。 */
    if (0 == segment_frames || ARCHIVE_WAV_MAX_FRAMES < segment_frames) { /* 在进入线程前核对 RIFF 长度可表示。 */
        fprintf(stderr, "录音片段帧数上限超出 WAV 支持范围。\n"); /* 报告具体配置错误。 */
        return -1; /* 不创建目录或启动文件线程。 */
    }
    if (PATH_MAX - 96 <= strlen(root)) { /* 为日期、片段编号和文件名保留空间。 */
        errno = ENAMETOOLONG; /* 解释失败原因。 */
        perror("recording root path error"); /* 系统类型错误在发生处输出。 */
        return -1; /* 不截断用户目录。 */
    }
    if (0 > make_directories(root)) { /* 此时只建立根目录，片段等待第一包。 */
        perror("create recording root error"); /* 目录错误使用真实 errno。 */
        return -1; /* 目录不可用时不开始接收。 */
    }
    r = calloc(1, sizeof(*r)); /* 一次分配固定容量队列和状态。 */
    if (NULL == r) { /* 检查分配结果。 */
        perror("calloc recording error"); /* 分配失败使用系统错误来源。 */
        return -1; /* 不建立没有队列的线程。 */
    }
    strcpy(r->root, root); /* 长度已经在前面验证。 */
    r->segment_frames = segment_frames; /* 线程启动后只读取此配置。 */
    r->min_free_mib = min_free_mib; /* 所有片段沿用同一最低空间阈值。 */
    r->lock_fd = r->clip_fd = r->raw_fd = r->wav_fd = -1; /* 用负数表示尚未取得的资源。 */
    r->root_fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* 固定本次会话访问的根目录。 */
    if (0 > r->root_fd || 0 > recording_check_space(r, r->root_fd, 0)) { /* 开始订阅前确认录音分区满足配置的余量。 */
        perror("检查录音根目录与可用空间"); /* 明确报告打开失败或 ENOSPC。 */
        goto err_files; /* 此时还没有线程或同步对象。 */
    }
    r->lock_fd = archive_lock(r->root_fd, 0); /* 共享锁阻止恢复程序进入正在使用的归档。 */
    if (0 > r->lock_fd) { /* 恢复占用时不挂起后台初始化。 */
        perror("取得录音归档锁"); /* 提示等待恢复结束或检查目录权限。 */
        goto err_files; /* 已经打开的根目录需要释放。 */
    }
    ret = pthread_mutex_init(&r->mutex, NULL); /* 初始化短临界区互斥锁。 */
    if (ret) /* 检查原生线程接口返回值。 */
        goto err_alloc; /* 只释放已分配状态。 */
    ret = pthread_condattr_init(&attr); /* 初始化条件变量属性。 */
    if (ret) /* 属性失败时不能继续。 */
        goto err_mutex; /* 回收已初始化互斥锁。 */
    ret = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC); /* 边界判断不受校时影响。 */
    if (0 == ret) /* 只有属性有效才创建条件变量。 */
        ret = pthread_cond_init(&r->cond, &attr); /* 使用单调时钟的等待条件。 */
    pthread_condattr_destroy(&attr); /* 属性对象无论后续是否成功都可销毁。 */
    if (ret) /* 创建失败进入已取得资源对应的清理路径。 */
        goto err_mutex; /* 不销毁未成功初始化的条件变量。 */
    ret = pthread_create(&r->thread, NULL, writer_thread, r); /* 启动唯一文件所有者。 */
    if (ret) /* 无线程时不能声称接收已准备。 */
        goto err_cond; /* 回收条件变量。 */
    *result = r; /* 所有资源可用后再交付上下文。 */
    return 0; /* 后台接收队列已就绪。 */
err_cond:
    pthread_cond_destroy(&r->cond); /* 回收已创建条件变量。 */
err_mutex:
    pthread_mutex_destroy(&r->mutex); /* 回收已创建互斥锁。 */
err_alloc:
    fprintf(stderr, "recording pthread init: %s\n", strerror(ret)); /* pthread 错误来自 ret。 */
err_files:
    if (0 <= r->lock_fd) /* 只关闭已取得的锁描述符。 */
        close(r->lock_fd); /* 不再占用归档。 */
    if (0 <= r->root_fd) /* 根目录可能因打开失败而无效。 */
        close(r->root_fd); /* 释放实际获得的根目录。 */
    free(r); /* 回收固定容量状态。 */
    return -1; /* 向连接逻辑报告失败。 */
}

/* 作用  在接收线程将一条通知复制进写盘队列。
 * 输入  录音器、通知及字节数、单调及日历毫秒戳。
 * 输出  入队或按队列策略处理返回 0，不能继续接收返回 -1。 */
int recording_post(struct recording *r, const uint8_t *data, size_t size, int64_t mono_ms, int64_t real_ms)
{
    struct received_packet *packet; /* 指向锁内准备填充的队列槽位。 */
    int ret; /* 原生同步接口的返回码。 */

    if (AUDIO_PACKET_MAX < size || 0 > mono_ms || 0 > real_ms) /* 不复制超长或无有效时间的输入。 */
        return -1; /* 由接收方明确停止并报告。 */
    ret = pthread_mutex_lock(&r->mutex); /* 队列临界区不执行磁盘操作。 */
    if (ret) /* 同步失败时不能继续写共享状态。 */
        return -1; /* 交给主循环终止。 */
    if (r->failed || r->stopping || RECORD_QUEUE == r->count) { /* 后台错误、关闭或满队列均不默默丢包。 */
        pthread_mutex_unlock(&r->mutex); /* 错误分支同样释放锁。 */
        return -1; /* 上层以不完整原因关闭连接。 */
    }
    packet = &r->queue[(r->head + r->count) % RECORD_QUEUE]; /* 获取下一可用槽。 */
    memcpy(packet->data, data, size); /* 复制数据，不保存外部缓冲区指针。 */
    packet->size = size; /* 保存实际通知长度。 */
    packet->mono_ms = mono_ms; /* 保存单调接收时间。 */
    packet->real_ms = real_ms; /* 保存日历接收时间。 */
    r->count++; /* 完整复制后再发布新增包数。 */
    pthread_cond_signal(&r->cond); /* 通知消费者有新数据。 */
    pthread_mutex_unlock(&r->mutex); /* 尽快释放短临界区。 */
    return 0; /* 此通知已经由队列持有。 */
}

/* 作用  查询写盘线程是否已经失败。
 * 输入  受互斥保护的录音器状态。
 * 输出  失败返回非零，可继续时返回 0。 */
int recording_failed(struct recording *r)
{
    int failed, ret; /* 保存故障快照和同步返回码。 */

    ret = pthread_mutex_lock(&r->mutex); /* 不能无同步读取后台变量。 */
    if (ret) /* 同步自身失败也不能报告后台健康。 */
        return 1; /* 接收端应停止。 */
    failed = r->failed; /* 取得受保护的状态。 */
    pthread_mutex_unlock(&r->mutex); /* 读完立即释放。 */
    return failed; /* 返回当前后台是否失败。 */
}

/* 作用  停止入队、等待归档线程收尾并释放录音器。
 * 输入  录音器、结束原因和片段是否不完整。
 * 输出  成功返回 0，后台或收尾失败返回 -1。 */
int recording_stop(struct recording *r, const char *reason, int incomplete)
{
    int failed, ret; /* 保存线程结果和最终状态。 */
    void *thread_result = NULL; /* 接收线程的不可恢复同步错误标记。 */

    ret = pthread_mutex_lock(&r->mutex); /* 在锁内发布关闭原因与标志。 */
    if (ret) { /* 同步失败时不能访问可能仍在使用的共享状态。 */
        fprintf(stderr, "recording_stop mutex: %s\n", strerror(ret)); /* 使用 pthread 返回码。 */
        return -1; /* 不释放仍可能被线程访问的内存。 */
    }
    snprintf(r->final_reason, sizeof(r->final_reason), "%s", reason); /* 原因为调用点固定的内部字符串。 */
    r->final_incomplete = incomplete; /* 将连接异常等信息交给文件所有者。 */
    r->stopping = 1; /* 不再接受新通知。 */
    pthread_cond_signal(&r->cond); /* 唤醒消费者排空队列。 */
    pthread_mutex_unlock(&r->mutex); /* join 前必须释放锁。 */
    ret = pthread_join(r->thread, &thread_result); /* 等待唯一文件所有者并取得失败标记。 */
    if (ret) { /* 无法确认线程已退出时不能释放其状态。 */
        fprintf(stderr, "pthread_join: %s\n", strerror(ret)); /* 打印返回码对应的错误。 */
        return -1; /* 避免使用后释放。 */
    }
    failed = r->failed || NULL != thread_result; /* join 后可安全读取故障并合并线程返回结果。 */
    pthread_cond_destroy(&r->cond); /* 回收等待条件。 */
    pthread_mutex_destroy(&r->mutex); /* 回收互斥锁。 */
    close(r->lock_fd); /* 线程已停止，恢复程序可以取得独占锁。 */
    close(r->root_fd); /* 最后释放归档根目录描述符。 */
    free(r); /* 回收队列和上下文。 */
    return failed ? -1 : 0; /* 后台失败不能被正常关闭掩盖。 */
}
