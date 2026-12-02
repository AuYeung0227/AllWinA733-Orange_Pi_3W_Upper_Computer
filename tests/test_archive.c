#ifdef NDEBUG
#undef NDEBUG /* 测试始终执行断言中的检查和故障注入。 */
#endif
#include <assert.h> /* 用断言验证实际文件与退出状态。 */
#include <fcntl.h> /* 使用只读和读写文件描述符。 */
#include <signal.h> /* 仅终止本测试启动的子进程。 */
#include <stdio.h> /* 格式化临时路径和报告通过状态。 */
#include <string.h> /* 核对录音字节以及 WAV 头。 */
#include <sys/stat.h> /* 检查恢复文件和源文件的大小。 */
#include <sys/statvfs.h> /* 注入可用空间不足。 */
#include <sys/wait.h> /* 等待合成录音子进程结束。 */
#include <time.h> /* 生成与写入线程一致的测试日期。 */
#include <unistd.h> /* 打开并检查录音文件。 */
#include <opus/opus.h> /* 编码测试静音数据。 */
#include "archive.h" /* 被测恢复入口与归档辅助函数。 */
#include "recording.h" /* 使用实际录音线程生成中断样本。 */

static int low_space; /* 标记本进程是否模拟无可用磁盘块。 */

int __real_fstatvfs(int fd, struct statvfs *st); /* 链接器使用真实 libc 接口查询当前测试分区。 */

int __wrap_fstatvfs(int fd, struct statvfs *st)
{
    int ret = __real_fstatvfs(fd, st); /* 保留真实文件系统单位和其他属性。 */

    if (0 == ret && low_space) /* 只修改明确注入故障的调用。 */
        st->f_bavail = 0; /* 模拟普通用户不能再分配数据块。 */
    return ret; /* 不占用实际磁盘空间。 */
}

static void write_until_interrupted(const char *root, int stop_fd, int64_t real)
{
    struct recording *recording = NULL; /* 使用正式的接收队列和文件线程。 */
    OpusEncoder *encoder; /* 仅编码合成 PCM。 */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* 单帧人工静音。 */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}; /* 音频通知含三字节前缀。 */
    int64_t mono = recording_clock_ms(0); /* 用单调时钟保持连续帧在同一段内。 */
    int error, length, i; /* 编码结果与通知帧下标。 */
    char stop; /* 父进程失败或结束时读管道会返回。 */

    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* 生成和录音入口匹配的编码。 */
    assert(NULL != encoder && OPUS_OK == error); /* 编码器创建成功后才产生样本。 */
    length = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* 正好生成 20 ms 的 Opus。 */
    assert(0 < length); /* 编码失败不能代替写入线程测试。 */
    opus_encoder_destroy(encoder); /* 同一测试包体随后重复用来构造连续序列。 */
    assert(0 == recording_start(&recording, root, 100)); /* 整个测试只需建立一个片段。 */
    for (i = 0; i < 3; i++) { /* 首帧提交后另写两帧未提交的尾部。 */
        packet[0] = (uint8_t)i; /* 产生递增的低位序列号。 */
        assert(0 == recording_post(recording, packet, (size_t)length + 3, mono + i * 20, real)); /* 投递各帧至实际文件线程。 */
    }
    if (0 > read(stop_fd, &stop, 1)) /* 等待父进程模拟中断，读取错误也给出明确退出状态。 */
        _exit(1); /* 子进程不能把异常报告为完成。 */
    _exit(0); /* 已取得的数据由主测试检查。 */
}

static void clip_path(char *result, size_t capacity, const char *root, const char *file, int64_t now)
{
    struct tm local; /* 文件名和接收端一样按板子本地时间命名。 */
    time_t seconds = (time_t)(now / 1000); /* 毫秒转换成时间格式接口使用的秒。 */
    char name[48]; /* 预留完整的日期目录和片段路径。 */
    int length; /* 明确检查测试路径是否截断。 */

    assert(NULL != localtime_r(&seconds, &local)); /* 取得本地时间。 */
    assert(0 < strftime(name, sizeof(name), "%Y-%m-%d/%Y%m%d_%H%M%S_00001", &local)); /* 每次测试使用全新的录音根目录。 */
    length = snprintf(result, capacity, "%s/%s/%s", root, name, file); /* 拼接片段里的文件名称。 */
    assert(0 < length && (size_t)length < capacity); /* 路径完整时才访问文件。 */
}

int main(int argc, char **argv)
{
    char pending[4096], checkpoint[4096], recovered[4096]; /* 仅访问测试使用的片段。 */
    struct recording *recording = NULL; /* 验证模拟空间不足时不会启动文件线程。 */
    struct timespec delay = {.tv_nsec = 10000000}; /* 每十毫秒查看一次写入进展。 */
    uint8_t original[ARCHIVE_PCM_FRAME_BYTES * 3], result[ARCHIVE_PCM_FRAME_BYTES]; /* 对比真实提交与未提交的 PCM。 */
    uint8_t header[ARCHIVE_WAV_HEADER_SIZE], expected[ARCHIVE_WAV_HEADER_SIZE], altered; /* 核对最后的 WAV 头及被故意破坏的字节。 */
    struct stat before, after; /* 验证重复恢复不会替换已发布的结果。 */
    int hold[2], i, state, fd; /* 子进程等待通道、状态和文件句柄。 */
    int64_t now = recording_clock_ms(1); /* 用同一日期时钟构造实际片段路径。 */
    pid_t writer; /* 只对本测试启动的写入进程发信号。 */

    assert(2 == argc && 0 < now); /* 使用测试脚本提供的临时根目录。 */
    assert((uint32_t)~archive_crc32(ARCHIVE_CRC_INIT, "123456789", 9) == UINT32_C(0xcbf43926)); /* 用标准向量验证校验算法。 */
    low_space = 1; /* 在真正写入前注入空间不足。 */
    assert(0 > recording_start(&recording, argv[1], 100) && NULL == recording); /* 启动防护不产生片段。 */
    low_space = 0; /* 后续录音在正常可用空间下进行。 */
    assert(0 == pipe(hold)); /* 父进程若退出，子进程不会无限等待。 */
    writer = fork(); /* 模拟可被中断的独立录音进程。 */
    assert(0 <= writer); /* 创建失败时不发任何进程信号。 */
    if (0 == writer) { /* 子进程实际执行录音工作。 */
        assert(0 == close(hold[1])); /* 仅保留读端。 */
        write_until_interrupted(argv[1], hold[0], now); /* 提交首帧并保存额外尾部数据。 */
    }
    assert(0 == close(hold[0])); /* 父进程只持有写端，避免读端泄漏。 */
    clip_path(pending, sizeof(pending), argv[1], "audio.wav.pending", now); /* 获取中断的原路径。 */
    clip_path(checkpoint, sizeof(checkpoint), argv[1], "audio.checkpoint", now); /* 获取已经提交的检查点路径。 */
    clip_path(recovered, sizeof(recovered), argv[1], "audio.recovered.wav", now); /* 获取恢复后才会创建的新路径。 */
    for (i = 0; i < 500; i++) { /* 给慢测试机最多五秒等待写入。 */
        if (0 == access(checkpoint, F_OK) && 0 == stat(pending, &before) &&
            (off_t)(sizeof(header) + sizeof(original)) == before.st_size) /* 同时看检查点与全部三帧数据。 */
            break; /* 第一帧已确认同步，另外两帧仍未提交。 */
        nanosleep(&delay, NULL); /* 等待写入线程推进。 */
    }
    assert(i < 500 && 0 > archive_recover(argv[1])); /* 活跃录音持锁时禁止恢复。 */
    assert(0 > access(recovered, F_OK)); /* 不触碰仍在使用的片段。 */
    assert(0 == kill(writer, SIGKILL)); /* 仅终止本测试子进程，模拟无正常结束。 */
    assert(writer == waitpid(writer, &state, 0) && WIFSIGNALED(state) && SIGKILL == WTERMSIG(state)); /* 确认真正发生进程中断。 */
    assert(0 == close(hold[1])); /* 回收测试等待通道。 */
    fd = open(pending, O_RDWR | O_CLOEXEC); /* 只对测试创建的源文件注入故障。 */
    assert(0 <= fd); /* 源文件在写入中断后仍保留。 */
    assert((ssize_t)sizeof(original) == pread(fd, original, sizeof(original), sizeof(header))); /* 记住全部源 PCM 的实际内容。 */
    altered = (uint8_t)(original[0] ^ 1U); /* 只改变一个已提交字节。 */
    assert(1 == pwrite(fd, &altered, 1, sizeof(header))); /* 模拟存储损坏。 */
    assert(0 > archive_recover(argv[1]) && 0 > access(recovered, F_OK)); /* 校验失败不能公开输出。 */
    assert(1 == pwrite(fd, original, 1, sizeof(header)) && 0 == close(fd)); /* 恢复测试合成数据，测试正常路径。 */
    low_space = 1; /* 已提交的前缀不应因为磁盘满而修改源文件。 */
    assert(0 > archive_recover(argv[1]) && 0 > access(recovered, F_OK)); /* 无空间时明确失败并保留源文件。 */
    low_space = 0; /* 恢复正常磁盘状态。 */
    assert(0 == archive_recover(argv[1])); /* 重新读取检查点并发布经过校验的数据。 */
    assert(0 == stat(pending, &after) && before.st_size == after.st_size); /* 原 pending 没有被缩短或移走。 */
    fd = open(recovered, O_RDONLY | O_CLOEXEC); /* 检查最终普通 WAV 的内容。 */
    assert(0 <= fd && 0 == fstat(fd, &before)); /* 读出已发布文件的大小和 inode。 */
    assert((off_t)(sizeof(header) + sizeof(result)) == before.st_size); /* 只恢复第一帧，没有未提交尾部。 */
    assert((ssize_t)sizeof(header) == read(fd, header, sizeof(header))); /* 读取实际新文件头。 */
    archive_wav_header(expected, 1); /* 用正式 PCM 格式核对一帧大小。 */
    assert(0 == memcmp(header, expected, sizeof(header))); /* 确认新的 WAV 头可播放。 */
    assert((ssize_t)sizeof(result) == read(fd, result, sizeof(result)) && 0 == memcmp(original, result, sizeof(result))); /* 恢复内容与原首帧一致。 */
    assert(0 == close(fd)); /* 完成验证后释放 WAV 句柄。 */
    assert(0 == archive_recover(argv[1]) && 0 == stat(recovered, &after) && before.st_ino == after.st_ino); /* 重复运行不替换先前恢复结果。 */
    puts("PASS: durable recovery, CRC error, active archive lock and low-space safeguards"); /* 汇报关键保障均已执行。 */
    return 0; /* 全部归档测试通过。 */
}
