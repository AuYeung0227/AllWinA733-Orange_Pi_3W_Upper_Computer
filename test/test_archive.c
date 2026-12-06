#ifdef NDEBUG
#undef NDEBUG /* 测试始终执行断言中的检查和故障注入。 */
#endif
#include <assert.h> /* 用断言验证实际文件与退出状态。 */
#include <errno.h> /* 核对容量检查实际报告的错误码。 */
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

#define TEST_BLOCK_BYTES 4096UL /* 注入容量时采用固定的文件系统分配单位。 */
#define TEST_BLOCKS_PER_MIB 256UL /* 一 MiB 包含 256 个 4 KiB 块。 */

static int mock_space; /* 仅在指定时段用虚拟容量替代真实剩余量。 */
static fsblkcnt_t mock_free_blocks; /* 合成的普通用户可用块数。 */
static unsigned int drop_after; /* 归零后从下一次查询开始降低容量。 */

/* 作用  让测试包装函数调用系统原有的空间查询。
 * 输入  打开的描述符和文件系统信息输出地址。
 * 输出  成功填写统计值返回 0，失败返回 -1。 */
int __real_fstatvfs(int fd, struct statvfs *st); /* 链接器使用真实 libc 接口查询当前测试分区。 */

/* 作用  按用例模拟剩余空间下降。
 * 输入  归档描述符和文件系统信息输出地址。
 * 输出  返回底层查询状态，模拟开启时改写可用块数。 */
int __wrap_fstatvfs(int fd, struct statvfs *st)
{
    int ret = __real_fstatvfs(fd, st); /* 保留真实文件系统单位和其他属性。 */

    if (0 == ret && mock_space) { /* 只修改明确使用合成容量的调用。 */
        st->f_frsize = TEST_BLOCK_BYTES; /* 固定分配单位，方便验证精确边界。 */
        st->f_bavail = mock_free_blocks; /* 模拟当前查询看到的可用块数。 */
        st->f_files = st->f_favail = 1; /* 排除文件索引节点数量对容量用例的干扰。 */
        if (0 < drop_after && 0 == --drop_after) /* 仍让当前检查使用原值。 */
            mock_free_blocks -= TEST_BLOCKS_PER_MIB; /* 在下次周期检查前模拟空间被其他进程占用。 */
    }
    return ret; /* 不占用实际磁盘空间。 */
}

/* 作用  生成归档测试使用的 Opus 帧。
 * 输入  测试包输出缓冲区。
 * 输出  写入包并返回编码字节数。 */
static int encode_packet(uint8_t *packet)
{
    OpusEncoder *encoder; /* 仅编码合成 PCM。 */
    opus_int16 pcm[AUDIO_SAMPLES] = {0}; /* 单帧人工静音。 */
    int error, length; /* 编码器状态与包体长度。 */

    encoder = opus_encoder_create(AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &error); /* 生成和录音入口匹配的编码。 */
    assert(NULL != encoder && OPUS_OK == error); /* 编码器创建成功后才产生样本。 */
    length = opus_encode(encoder, pcm, AUDIO_SAMPLES, packet + 3, AUDIO_PACKET_MAX - 3); /* 正好生成 20 ms 的 Opus。 */
    assert(0 < length); /* 编码失败不能代替写入线程测试。 */
    opus_encoder_destroy(encoder); /* 同一测试包体随后重复用来构造连续序列。 */
    return length; /* 调用者另行填入序列号和三个包头字节。 */
}

/* 作用  模拟采集中途退出供恢复测试。
 * 输入  录音根、同步描述符和实时时间值。
 * 输出  在临时目录写入未正常收尾的归档并通知测试父进程。 */
static void write_until_interrupted(const char *root, int stop_fd, int64_t real)
{
    struct recording *recording = NULL; /* 使用正式的接收队列和文件线程。 */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}; /* 音频通知含三字节前缀。 */
    int64_t mono = recording_clock_ms(0); /* 用单调时钟保持连续帧在同一段内。 */
    int length = encode_packet(packet), i; /* 只用一个包体模拟多个连续通知。 */
    char stop; /* 父进程失败或结束时读管道会返回。 */

    assert(0 == recording_start(&recording, root, 100, 1)); /* 临时测试不要求本机分区有默认 256 MiB 余量。 */
    for (i = 0; i < 3; i++) { /* 首帧提交后另写两帧未提交的尾部。 */
        packet[0] = (uint8_t)i; /* 产生递增的低位序列号。 */
        assert(0 == recording_post(recording, packet, (size_t)length + 3, mono + i * 20, real)); /* 投递各帧至实际文件线程。 */
    }
    if (0 > read(stop_fd, &stop, 1)) /* 等待父进程模拟中断，读取错误也给出明确退出状态。 */
        _exit(1); /* 子进程不能把异常报告为完成。 */
    _exit(0); /* 已取得的数据由主测试检查。 */
}

/* 作用  构造测试时间对应的归档文件名。
 * 输入  输出缓冲区和容量、根目录、文件名与时间。
 * 输出  写入可用于检查的路径，无返回值。 */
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

/* 作用  验证录音写入期间再次检查剩余空间。
 * 输入  临时录音根和测试时间。
 * 输出  用断言核查低空间时的写入与收尾，无返回值。 */
static void verify_periodic_reserve(const char *root, int64_t now)
{
    struct recording *recording = NULL; /* 使用实际文件线程测试运行中的容量检查。 */
    uint8_t packet[AUDIO_PACKET_MAX] = {0}; /* 以合法的合成 Opus 作为输入。 */
    char path[4096], pending[4096]; /* 一个独立归档目录与预期未完成文件。 */
    struct stat st; /* 通过实际 PCM 文件大小判断第二帧是否已写入。 */
    int64_t mono = recording_clock_ms(0); /* 确保第二帧触发下一次周期检查。 */
    int length, size = encode_packet(packet); /* 保存要传递的路径长度和有效包体大小。 */

    length = snprintf(path, sizeof(path), "%s/capacity-periodic", root); /* 与中断恢复用例的日期目录隔离。 */
    assert(0 < length && (size_t)length < sizeof(path)); /* 测试目录名不能截断。 */
    mock_space = 1; /* 不占用真实存储即可模拟容量变化。 */
    mock_free_blocks = 2 * TEST_BLOCKS_PER_MIB + 1; /* 初始满足 2 MiB 余量和一块写入空间。 */
    drop_after = 3; /* 通过根目录、片段和第一帧检查后再降低容量。 */
    assert(0 == recording_start(&recording, path, 100, 2)); /* 启动时真实保留量计算可通过。 */
    assert(0 == recording_post(recording, packet, (size_t)size + 3, mono, now)); /* 首帧先写入并提交检查点。 */
    packet[0] = 1; /* 第二帧的序号与第一帧连续。 */
    assert(0 == recording_post(recording, packet, (size_t)size + 3, mono + 1000, now)); /* 等效于到达下一次周期检查。 */
    assert(0 > recording_stop(recording, "test_end", 1)); /* 空间跌破门槛时必须返回失败。 */
    assert(0 == drop_after); /* 确认已经经过预定的检查点。 */
    clip_path(pending, sizeof(pending), path, "audio.wav.pending", now); /* 核对异常保留的原始 WAV。 */
    assert(0 == stat(pending, &st) &&
           (off_t)(ARCHIVE_WAV_HEADER_SIZE + ARCHIVE_PCM_FRAME_BYTES) == st.st_size); /* 在第二帧写盘前停止，留下第一帧。 */
    assert(0 == archive_recover(path, 1)); /* 以更小且明确的 1 MiB 门槛可以恢复已同步首帧。 */
    mock_space = 0; /* 恢复真实容量统计，供后续用例使用。 */
}

/* 作用  检查断电恢复、校验错误、归档锁和低空间处理。
 * 输入  命令行指定的临时根目录。
 * 输出  通过返回 0，断言失败终止。 */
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
    mock_space = 1; /* 在真正写入前注入有明确边界的固定余量。 */
    mock_free_blocks = TEST_BLOCKS_PER_MIB; /* 注入普通用户恰好可用一 MiB。 */
    assert(0 > recording_start(&recording, argv[1], 100, 2) && NULL == recording); /* 启动检查采用指定的两 MiB。 */
    fd = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* 容量边界测试使用实际临时目录描述符。 */
    assert(0 <= fd && 0 == archive_check_space(fd, 1, 0)); /* 等于保留量时可通过只读容量检查。 */
    assert(0 > archive_check_space(fd, 1, 1) && ENOSPC == errno); /* 需要额外写一个字节也至少要再有一块。 */
    assert(0 == close(fd)); /* 回收容量测试的目录描述符。 */
    verify_periodic_reserve(argv[1], now); /* 独立验证录音执行过程的余量下降。 */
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
    assert(i < 500 && 0 > archive_recover(argv[1], 1)); /* 活跃录音持锁时禁止恢复。 */
    assert(0 > access(recovered, F_OK)); /* 不触碰仍在使用的片段。 */
    assert(0 == kill(writer, SIGKILL)); /* 仅终止本测试子进程，模拟无正常结束。 */
    assert(writer == waitpid(writer, &state, 0) && WIFSIGNALED(state) && SIGKILL == WTERMSIG(state)); /* 确认真正发生进程中断。 */
    assert(0 == close(hold[1])); /* 回收测试等待通道。 */
    fd = open(pending, O_RDWR | O_CLOEXEC); /* 只对测试创建的源文件注入故障。 */
    assert(0 <= fd); /* 源文件在写入中断后仍保留。 */
    assert((ssize_t)sizeof(original) == pread(fd, original, sizeof(original), sizeof(header))); /* 记住全部源 PCM 的实际内容。 */
    altered = (uint8_t)(original[0] ^ 1U); /* 只改变一个已提交字节。 */
    assert(1 == pwrite(fd, &altered, 1, sizeof(header))); /* 模拟存储损坏。 */
    assert(0 > archive_recover(argv[1], 1) && 0 > access(recovered, F_OK)); /* 校验失败不能公开输出。 */
    assert(1 == pwrite(fd, original, 1, sizeof(header)) && 0 == close(fd)); /* 恢复测试合成数据，测试正常路径。 */
    mock_space = 1; /* 已提交的前缀不应因为磁盘满而修改源文件。 */
    mock_free_blocks = TEST_BLOCKS_PER_MIB; /* 恰好有指定保留量，没有恢复副本可用的块。 */
    assert(0 > archive_recover(argv[1], 1) && 0 > access(recovered, F_OK)); /* 恢复也要为新 WAV 预留容量。 */
    mock_free_blocks++; /* 添加一块空间，足以保存一帧恢复 WAV。 */
    assert(0 == archive_recover(argv[1], 1)); /* 重新读取检查点并发布经过校验的数据。 */
    mock_space = 0; /* 后续查验使用真实容量，没有占满系统盘。 */
    assert(0 == stat(pending, &after) && before.st_size == after.st_size); /* 原 pending 没有被缩短或移走。 */
    fd = open(recovered, O_RDONLY | O_CLOEXEC); /* 检查最终普通 WAV 的内容。 */
    assert(0 <= fd && 0 == fstat(fd, &before)); /* 读出已发布文件的大小和 inode。 */
    assert((off_t)(sizeof(header) + sizeof(result)) == before.st_size); /* 只恢复第一帧，没有未提交尾部。 */
    assert((ssize_t)sizeof(header) == read(fd, header, sizeof(header))); /* 读取实际新文件头。 */
    archive_wav_header(expected, 1); /* 用正式 PCM 格式核对一帧大小。 */
    assert(0 == memcmp(header, expected, sizeof(header))); /* 确认新的 WAV 头可播放。 */
    assert((ssize_t)sizeof(result) == read(fd, result, sizeof(result)) && 0 == memcmp(original, result, sizeof(result))); /* 恢复内容与原首帧一致。 */
    assert(0 == close(fd)); /* 完成验证后释放 WAV 句柄。 */
    assert(0 == archive_recover(argv[1], 1) && 0 == stat(recovered, &after) && before.st_ino == after.st_ino); /* 重复运行不替换先前恢复结果。 */
    puts("PASS: durable recovery, CRC error, active archive lock and low-space safeguards"); /* 汇报关键保障均已执行。 */
    return 0; /* 全部归档测试通过。 */
}
