#include "analysis_models.h" /* 命令行只管理文件、任务和本地模型调用。 */
#include "wav_layout.h" /* 一次核对 RIFF，后续只读取当前窗口。 */

#include <errno.h> /* 文件、任务锁、取消错误使用对应的 errno。 */
#include <fcntl.h> /* 只读开启录音和本地模型。 */
#include <limits.h> /* 限制由目录和文件名组成的路径。 */
#include <stddef.h> /* 计算本机抽象套接字地址的实际长度。 */
#include <stdlib.h> /* 释放输入样本并解析线程数。 */
#include <string.h> /* 匹配明确允许的选项。 */
#include <sys/resource.h> /* 记录 Linux 进程的峰值 RSS。 */
#include <sys/socket.h> /* 使用本机地址防止同一用户启动重叠分析任务。 */
#include <sys/stat.h> /* 验证输入和本地模型均为普通文件。 */
#include <sys/un.h> /* 使用 Linux 抽象 Unix 套接字作为任务锁。 */
#include <time.h> /* 以单调时钟记录推理耗时。 */
#include <unistd.h> /* 操作本地描述符、临时文件及用户名标识。 */

static volatile sig_atomic_t interrupted; /* 处理器只写标志，其他资源由 main 回收。 */

struct audio_source {
    FILE *stream; /* 在整次读取期间持有同一个源文件。 */
    struct stat before; /* 发布前重验输入是否仍是原文件。 */
    long offset; /* 真实数据块可能位于 SD 录音的元数据之后。 */
    uint32_t bytes; /* 全部 PCM 的有效字节数。 */
};

struct model_files {
    char asr[PATH_MAX]; /* SenseVoice INT8 模型完整路径。 */
    char tokens[PATH_MAX]; /* 模型匹配的词表。 */
    char vad[PATH_MAX]; /* Silero 分段模型。 */
    char segment[PATH_MAX]; /* Pyannote 分段模型。 */
    char speaker[PATH_MAX]; /* CAM++ 说话人嵌入模型。 */
};

/* 作用  通知分析循环处理终止请求。
 * 输入  进程收到的信号编号。
 * 输出  设置中断标志，无返回值。 */
static void stop_analysis(int signal_number)
{
    (void)signal_number; /* SIGINT 和 SIGTERM 都请求取消当前任务。 */
    interrupted = 1; /* 保持信号处理器为异步安全的单一赋值。 */
}

/* 作用  显示录后分析命令的用法。
 * 输入  接收帮助文本的文件流 out。
 * 输出  帮助写入 out，无返回值。 */
static void usage(FILE *out)
{
    fprintf(out, "用法：smartglass_analyze INPUT.wav OUTPUT.json --asr-dir DIR --speaker-dir DIR\n"
                 "      [--language auto|zh|en|yue|ja|ko] [--threads 1..4] [--speaker-count 1..8]\n"
                 "每窗最多 %d 秒，长文件可加 --windowed yes 自动分窗。输入为单声道 16 kHz PCM16 WAV。\n",
            ANALYSIS_MAX_SECONDS); /* 明确模型目录和固定输入格式。 */
}

/* 作用  解析分析程序的模型目录和推理选项。
 * 输入  命令行 argc、argv，以及接收配置的地址。
 * 输出  填入两个目录和 options，返回 0，参数无效返回 -1。 */
static int parse_options(int argc, char **argv, const char **asr_dir, const char **speaker_dir,
                         struct analysis_options *options)
{
    const char *name, *value; /* 每轮解析一组显式的选项和值。 */
    char *end; /* 数字解析要检查完整输入。 */
    long number, largest; /* 先使用宽类型核对线程数或已知人数。 */
    int is_threads; /* 区分两个使用十进制整数的选项。 */
    int i; /* 前两项是输入、输出路径。 */

    for (i = 3; i < argc; i += 2) { /* 所有可选参数均使用 `--选项 值`。 */
        name = argv[i]; /* 不把带空格的路径拆成命令。 */
        if (i + 1 >= argc || !argv[i + 1][0]) /* 参数必须提供非空的对应值。 */
            return -1; /* 使用信息由 main 统一打印。 */
        value = argv[i + 1]; /* 选项值由 shell 作为单独参数传入。 */
        if (!strcmp(name, "--asr-dir")) /* 本目录存放 ASR、词表及 VAD。 */
            *asr_dir = value; /* 用显式目录替代公开模型下载。 */
        else if (!strcmp(name, "--speaker-dir")) /* 本目录存放说话人模型。 */
            *speaker_dir = value; /* 使用本地已有的模型文件。 */
        else if (!strcmp(name,"--windowed") && !strcmp(value,"yes")) options->windowed=1; /* 明确允许自动处理长文件。 */
        else if (!strcmp(name, "--language")) { /* 将支持的语言传给 SenseVoice。 */
            if (strcmp(value, "auto") && strcmp(value, "zh") && strcmp(value, "en") &&
                strcmp(value, "yue") && strcmp(value, "ja") && strcmp(value, "ko")) /* 不把未知语言传给运行库。 */
                return -1; /* 让用户先修正参数。 */
            options->language = value; /* 保留实际采用的语言。 */
        } else if (!strcmp(name, "--threads") || !strcmp(name, "--speaker-count")) { /* 两种计数都先按十进制解析，再核对各自范围。 */
            is_threads = !strcmp(name, "--threads"); /* 线程数和人数的上限不同。 */
            largest = is_threads ? 4 : 8; /* 分别限制 CPU 线程和显式聚类人数。 */
            errno = 0; /* 区分正常数值和溢出。 */
            number = strtol(value, &end, 10); /* 按十进制解析完整的选项值。 */
            if (errno || end == value || *end || number < 1 || number > largest) /* 拒绝溢出、尾部垃圾及超出约定的数值。 */
                return -1; /* 保持输入校验的失败原因明确。 */
            if (is_threads) /* 线程数适用于本地推理阶段。 */
                options->threads = (int)number; /* 容量已检查，可安全转换。 */
            else /* 已知人数只影响说话人聚类。 */
                options->speaker_count = (int)number; /* 底层仍按时间覆盖判定是否输出 unknown。 */
        } else { /* 未识别的选项不能被忽略。 */
            return -1; /* 防止手误导致使用了意外的默认值。 */
        }
    }
    return NULL == *asr_dir || NULL == *speaker_dir ? -1 : 0; /* 两套模型目录都必须明确提供。 */
}

/* 作用  校验单个模型文件并建立可用路径。
 * 输入  目录 dir、文件名 name、路径缓冲区 path 与容量。
 * 输出  写入完整路径，成功返回 0，路径或文件检查失败返回 -1。 */
static int check_model(char *path, size_t capacity, const char *dir, const char *name)
{
    int length, fd, ret; /* 保存拼接、文件检查、描述符状态。 */
    struct stat attributes; /* 确认模型是本机普通文件。 */

    length = snprintf(path, capacity, "%s/%s", dir, name); /* 合成模型目录下的固定文件名。 */
    if (0 > length || (size_t)length >= capacity) { /* 不让截断路径意外指向其他文件。 */
        errno = ENAMETOOLONG; /* 便于用户修正路径。 */
        perror("模型路径"); /* 说明失败来自参数而非推理。 */
        return -1; /* 不尝试读取截断的路径。 */
    }
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC); /* 不因参数误指向命名管道而阻塞。 */
    if (0 > fd) { /* 本地部署或权限错误。 */
        perror(path); /* 输出哪一个模型缺失或不可读。 */
        return -1; /* 模型加载前就结束任务。 */
    }
    ret = fstat(fd, &attributes); /* 读取已打开对象的属性。 */
    if (!ret && (!S_ISREG(attributes.st_mode) || 0 >= attributes.st_size)) { /* 拒绝设备文件或未下载完成的空文件。 */
        errno = EINVAL; /* 使用明确的模型路径类型错误。 */
        ret = -1; /* 不交给运行库。 */
    }
    if (ret) /* 模型尚未进入推理流程。 */
        perror(path); /* close 之前报告最早的错误。 */
    close(fd); /* 验证完后让模型运行库自行管理文件。 */
    return ret; /* 已获得的模型路径由调用者保留。 */
}

/* 作用  把分析所需的模型文件逐一对应到配置。
 * 输入  转写和分人目录，以及 files、options 的存储空间。
 * 输出  成功填入路径并返回 0，有模型不可用时返回 -1。 */
static int prepare_models(struct analysis_options *options, struct model_files *files,
                          const char *asr_dir, const char *speaker_dir)
{
    if (check_model(files->asr, sizeof(files->asr), asr_dir, "model.int8.onnx") ||
        check_model(files->tokens, sizeof(files->tokens), asr_dir, "tokens.txt") ||
        check_model(files->vad, sizeof(files->vad), asr_dir, "silero_vad.onnx") ||
        check_model(files->segment, sizeof(files->segment), speaker_dir, "segmentation.int8.onnx") ||
        check_model(files->speaker, sizeof(files->speaker), speaker_dir, "campplus-zh-cn.onnx")) /* 沿用本项目已有模型包的文件名。 */
        return -1; /* 不自动下载或访问网络。 */
    options->sensevoice = files->asr; /* 绑定识别模型。 */
    options->tokens = files->tokens; /* 绑定匹配的词表。 */
    options->vad = files->vad; /* 绑定语音活动检测模型。 */
    options->segmentation = files->segment; /* 绑定说话人时间分段模型。 */
    options->embedding = files->speaker; /* 绑定离线聚类用的模型。 */
    return 0; /* 调用者保证文件路径数组在任务期间存活。 */
}

/* 作用  用本地套接字取得当前用户的分析任务锁。
 * 输入  无参数，按进程的有效用户标识命名。
 * 输出  返回持锁描述符，调用者关闭即解锁，失败返回 -1。 */
static int acquire_job(void)
{
    struct sockaddr_un address = {0}; /* 抽象 Unix 地址在内核中持有，不会留下锁文件。 */
    int fd, length, saved; /* 保存文件描述符、地址长度和 bind 失败原因。 */

    address.sun_family = AF_UNIX; /* 套接字只用来抢占本机名字，不监听外部。 */
    length = snprintf(address.sun_path + 1, sizeof(address.sun_path) - 1, "smartglass-analysis.%lu",
                      (unsigned long)geteuid()); /* 首字节为 NUL，锁名按有效用户区分。 */
    if (0 > length || (size_t)length >= sizeof(address.sun_path) - 1) { /* 拒绝任何截断的锁名。 */
        errno = ENAMETOOLONG; /* 告诉调用者这是资源名错误。 */
        return -1; /* 还没有打开描述符。 */
    }
    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0); /* 无需连接或接受网络数据。 */
    if (0 > fd) /* 描述符不足时不能安全启动模型。 */
        return -1; /* 保留 socket 失败原因。 */
    if (0 > bind(fd, (const struct sockaddr *)&address,
                 (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + length))) { /* 同一用户同时只有一个进程能绑定同名锁。 */
        saved = errno; /* close 不覆盖 bind 的失败原因。 */
        close(fd); /* 归还尚未获得任务锁的描述符。 */
        errno = saved; /* EADDRINUSE 表示已有任务。 */
        return -1; /* 不在后台排队或启动第二个重任务。 */
    }
    return fd; /* 持有直到 main 释放，进程终止后内核自动释放。 */
}

/* 作用  检查输入 WAV，并记录后续分窗读取所需的信息。
 * 输入  文件路径 path、是否允许分窗 windowed、接收结果的 source。
 * 输出  成功返回 0 并留下打开的音频流及范围，失败返回 -1。 */
static int open_audio(const char *path,struct audio_source *source,int windowed)
{
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW); /* 后续一直用同一文件，拒绝目录链接替换。 */
    if (fd<0) return -1; /* 无法读取输入。 */
    source->stream=fdopen(fd,"rb"); /* 输出清理路径接管文件流。 */
    if (!source->stream) { /* 没有流接管文件。 */
        int error=errno; /* 保留错误。 */
        close(fd); /* 回收原描述符。 */
        errno=error; /* 交给调用者报告。 */
        return -1; /* 不继续读取。 */
    }
    if (fstat(fd,&source->before) || !S_ISREG(source->before.st_mode) || wav_layout(source->stream,&source->offset,&source->bytes)) return -1; /* 原件应是封存的标准录音。 */
    if (!windowed && source->bytes>2u*ANALYSIS_RATE*ANALYSIS_MAX_SECONDS) { /* 原命令保持单窗内存上限。 */
        errno=EFBIG; /* 可以使用后台的多窗模式处理。 */
        return -1; /* 不分配大缓冲。 */
    }
    return 0; /* 输入边界已明确。 */
}

/* 作用  逐窗分析同一录音并写出完整时间轴。
 * 输入  JSON 输出流、已打开的音频及模型配置。
 * 输出  写入分段、运行信息和统计，成功返回 0，失败返回 -1。 */
static int write_result(FILE *out,const struct audio_source *source,const struct analysis_options *options)
{
    struct timespec start, end; /* 用单调时钟计算任务耗时。 */
    struct rusage usage_info; /* 本任务进程的峰值驻留内存。 */
    long long elapsed_ms, audio_ms; /* 以毫秒形式保存，不受语言环境的小数点影响。 */
    const char *version; /* 从实际加载的 C 运行库读取版本。 */
    char expected[16] = "null"; /* 自动聚类不提供已知人数。 */
    const char *asr_backend = "cpu"; /* 普通 Sherpa 转写是默认参照。 */
    if (getenv("SMARTGLASS_ASR_CPU_CTC")) /* 整句 CPU 词表可搭配两种编码器。 */
        asr_backend = getenv("SMARTGLASS_ASR_ENCODER") ? "cpu+vip-encoder+cpu-ctc" : "cpu-split-ctc"; /* 准确记录选择的组合。 */
    else if (getenv("SMARTGLASS_ASR_HEAD")) /* 兼容原逐帧硬件词表。 */
        asr_backend = getenv("SMARTGLASS_ASR_ENCODER") ? "cpu+vip-encoder+vip-ctc" : "cpu+vip-ctc"; /* 沿用原结果标签。 */

    if (0 > clock_gettime(CLOCK_MONOTONIC, &start)) /* 失败时不生成无法验证耗时的结果。 */
        return -1; /* 保留时钟错误。 */
    version = analysis_runtime_version(); /* 获取实际使用的模型运行库版本。 */
    uint32_t samples=source->bytes/2; /* 整条音频的真实样本数。 */
    audio_ms=((uint64_t)samples+15)/16; /* 最后一段不足一毫秒向上取整，可完整回听。 */
    if (0 < options->speaker_count) /* 只有显式指定人数才写入数字。 */
        snprintf(expected, sizeof(expected), "%d", options->speaker_count); /* 已在参数检查中限制为 1 到 8。 */
    if (0 > fprintf(out, "{\n  \"schema\": 1,\n  \"audio_ms\": %lld,\n  \"language\": ", audio_ms) ||
        0 > analysis_json_string(out, options->language) || fputs(",\n  \"runtime\": ", out) == EOF ||
        0 > analysis_json_string(out, version ? version : "unknown") ||
        fputs(",\n  \"configured_backends\": {\"speaker\": ",out)==EOF ||
        0 > analysis_json_string(out,getenv("SMARTGLASS_VOICE_HEAD")?"cpu+vip-projection":"cpu") ||
        fputs(", \"asr\": ",out)==EOF ||
        0 > analysis_json_string(out,asr_backend) ||
        fputs("},\n  \"pipeline_sha256\": ",out)==EOF ||
        (getenv("SMARTGLASS_RECIPE")?analysis_json_string(out,getenv("SMARTGLASS_RECIPE")):fputs("null",out)==EOF?-1:0)<0 || /* 标明部署配置，硬件实际运行次数另记。 */
        0 > fprintf(out, ",\n  \"threads\": %d,\n  \"speaker_count_expected\": %s,\n  \"segments\": [",
                    options->threads, expected)) /* 保留运行参数，不写用户路径或声纹向量。 */
        return -1; /* 不继续推理一个已经无法写入的结果。 */
    struct analysis_options window=*options; /* 本窗偏移不会修改调用者状态。 */
    for (uint64_t at=0;at<source->bytes && !interrupted;) { /* 一个窗口释放后再读取下一窗。 */
        uint32_t bytes=(uint32_t)(source->bytes-at); /* 文件最多为 RIFF 的 32 位数据长度。 */
        uint32_t maximum=2u*ANALYSIS_RATE*ANALYSIS_MAX_SECONDS; /* 浮点录音每窗最多约 19 MB。 */
        if (bytes>maximum) bytes=maximum; /* 末窗允许短于五分钟。 */
        float *audio=NULL; /* 本次窗口的实际音频缓冲。 */
        int32_t count=0; /* 已验证本窗样本数。 */
        if (analysis_read_window(source->stream,source->offset+(long)at,bytes,&audio,&count)) return -1; /* 完整读取后才送给模型。 */
        window.offset_ms=(int)(at/32); /* 所有时间都以整条录音开头为零点。 */
        window.window_number=source->bytes>maximum?(int)(at/maximum)+1:0; /* 匿名簇只在本窗内有效。 */
        long before=ftell(out); /* 全静音窗口不会写出任何行。 */
        int rc=analysis_write_segments(out,audio,count,&window,&interrupted); /* 已登记的人物仍共用同一全局编号。 */
        free(audio); /* 后一个窗口不会与本窗同时占用内存。 */
        if (rc<0 || before<0 || ftell(out)<before) return -1; /* 模型或结果写入错误不发布。 */
        if (ftell(out)>before) window.has_previous=1; /* 下一个有文字的窗口需要 JSON 分隔符。 */
        at+=bytes; /* 紧挨上一窗，无遗漏或重复样本。 */
    }
    struct stat after; /* 发布之前拒绝推理期间被修改的原声音频。 */
    if (fstat(fileno(source->stream),&after) || source->before.st_size!=after.st_size || source->before.st_mtim.tv_sec!=after.st_mtim.tv_sec || source->before.st_mtim.tv_nsec!=after.st_mtim.tv_nsec) { /* 核对长度和修改时间。 */
        errno=EBUSY; /* 保留源文件待下次稳定后重试。 */
        return -1; /* 不发布不一致的结果。 */
    }
    if (interrupted) { /* 取消发生在最后一段模型执行期间时仍然有效。 */
        errno = EINTR; /* 不发布该结果。 */
        return -1; /* main 清理未发布文件。 */
    }
    if (0 > clock_gettime(CLOCK_MONOTONIC, &end) || 0 > getrusage(RUSAGE_SELF, &usage_info)) /* 记录 Linux 设备实际提供的指标。 */
        return -1; /* 指标获取失败时保留系统错误。 */
    elapsed_ms = (long long)(end.tv_sec - start.tv_sec) * 1000 + (end.tv_nsec - start.tv_nsec) / 1000000; /* 计算加载和推理阶段的毫秒数。 */
    return 0 > fprintf(out, "\n  ],\n  \"elapsed_ms\": %lld,\n  \"rtf_milli\": %lld,\n  \"peak_rss_kib\": %ld\n}\n",
                       elapsed_ms, elapsed_ms * ANALYSIS_RATE / samples, usage_info.ru_maxrss) ? -1 : 0; /* 用实际样本数计算 RTF，Linux 的 ru_maxrss 单位是 KiB。 */
}

/* 作用  完整写好临时结果后才发布到指定路径。
 * 输入  目标名 output、输入音频及分析配置。
 * 输出  成功生成最终 JSON 并返回 0，失败返回 -1。 */
static int publish_result(const char *output,const struct audio_source *source,
                          const struct analysis_options *options)
{
    char temporary[PATH_MAX]; /* 临时结果留在最终结果所在目录。 */
    int length, fd, ret = -1, saved; /* 记录生成和发布状态。 */
    FILE *file; /* 逐条写出 JSON 结果。 */

    length = snprintf(temporary, sizeof(temporary), "%s.part.XXXXXX", output); /* mkstemp 会分配当前任务独有的临时名。 */
    if (0 > length || (size_t)length >= sizeof(temporary)) { /* 防止临时文件路径被截断。 */
        errno = ENAMETOOLONG; /* 提示选择较短的输出路径。 */
        return -1; /* 尚未触碰输出目录。 */
    }
    fd = mkstemp(temporary); /* 以 0600 权限创建新文件，避免覆盖任何输入。 */
    if (0 > fd) /* 已有或不可写的目录按系统原因报告。 */
        return -1; /* 不开始推理。 */
    file = fdopen(fd, "wb"); /* 成功后由 fclose 归还文件描述符。 */
    if (NULL == file) { /* 转换失败时仍需回收临时文件。 */
        saved = errno; /* 保留真正的失败原因。 */
        close(fd); /* 没有文件流可以关闭。 */
        goto remove_temp; /* 删除本次刚创建的临时文件。 */
    }
    if (0 > write_result(file,source,options) || 0 != fflush(file) || 0 > fsync(fd)) { /* 全部文字完成并同步文件数据后才发布。 */
        saved = errno; /* 保存推理、缓冲写入或磁盘错误。 */
        fclose(file); /* 失败路径同样关闭文件，避免泄漏。 */
        goto remove_temp; /* 半成品不出现在最终结果路径。 */
    }
    if (0 != fclose(file)) { /* 关闭写流失败也不能发布。 */
        saved = errno; /* 保存关闭错误。 */
        goto remove_temp; /* 失败后可按原路径安全重试。 */
    }
    if (interrupted) { /* 在提交结果的前一刻再次检查取消。 */
        saved = EINTR; /* 已有完整文字也不提前展示。 */
        goto remove_temp; /* 清理本次未发布结果。 */
    }
    ret = link(temporary, output); /* 将完整结果原子链接到新路径，已有结果不覆盖。 */
    saved = errno; /* 保留 EEXIST 或目标文件系统错误。 */
remove_temp:
    if (0 > unlink(temporary)) /* 只清理 mkstemp 分配给当前任务的临时副本。 */
        perror(temporary); /* 即便结果已发布也提示异常残留。 */
    errno = saved; /* 向 main 报告最早的文件发布失败。 */
    return ret; /* 仅在新 JSON 文件原子出现后返回成功。 */
}

/* 作用  运行 smartglass_analyze 离线分析入口。
 * 输入  命令行指定的 WAV、JSON 和模型选项。
 * 输出  返回进程退出码，0 成功，2 表示用法错误，其他非零值表示失败。 */
int main(int argc, char **argv)
{
    struct analysis_options options = {.language = "auto", .threads = 1, .speaker_count = -1}; /* 1 GB 板默认单线程，人数保持自动估算。 */
    struct model_files files; /* 保存整个任务中使用的本地模型路径。 */
    struct sigaction stop = {0}; /* 初始化 SIGINT 和 SIGTERM 的处理方式。 */
    struct stat existing; /* 在启动模型前检查输出文件是否已经存在。 */
    const char *asr_dir = NULL, *speaker_dir = NULL; /* 必须由命令行指定模型来源。 */
    struct audio_source source={0}; /* 同一文件支持原生分卷录音和长 SD WAV。 */
    int job_fd, status = EXIT_FAILURE; /* 失败时统一回收任务锁与音频。 */

    if (2 == argc && !strcmp(argv[1], "--help")) { /* 单独帮助不要求部署模型。 */
        usage(stdout); /* 输出完整调用方式。 */
        return EXIT_SUCCESS; /* 不接触任何录音或结果文件。 */
    }
    if (3 > argc || !argv[1][0] || !argv[2][0] || 0 > parse_options(argc, argv, &asr_dir, &speaker_dir, &options)) { /* 参数错误不启动任务。 */
        usage(stderr); /* 告诉用户如何传入录音、输出和两个模型目录。 */
        return 2; /* 与运行中失败区分。 */
    }
    stop.sa_handler = stop_analysis; /* 只设置轻量标志以便各步骤主动结束。 */
    if (0 > sigemptyset(&stop.sa_mask) || 0 > sigaction(SIGINT, &stop, NULL) ||
        0 > sigaction(SIGTERM, &stop, NULL)) { /* 两种停止信号用相同的清理路径。 */
        perror("sigaction"); /* 保留信号配置失败原因。 */
        return EXIT_FAILURE; /* 没有建立资源。 */
    }
    if (0 == lstat(argv[2], &existing)) { /* 路径存在时提早拒绝，避免白做一次推理。 */
        fprintf(stderr, "结果路径已存在：%s\n", argv[2]); /* 用户可选择一个新文件名。 */
        return EXIT_FAILURE; /* 不覆盖录音或以前的结果。 */
    }
    if (ENOENT != errno) { /* 权限错误等情况不属于输出尚未生成。 */
        perror(argv[2]); /* 输出实际文件系统错误。 */
        return EXIT_FAILURE; /* 不启动模型。 */
    }
    job_fd = acquire_job(); /* 限制同一个用户在 1 GB 设备上的同时分析任务。 */
    if (0 > job_fd) { /* 已有任务时立即返回，不抢占其资源。 */
        if (EADDRINUSE == errno) /* 本用户的任务锁正在占用。 */
            fputs("当前用户已有一个语音分析任务。\n", stderr); /* 避免启动第二份模型。 */
        else /* 本机任务锁的其他错误。 */
            perror("语音分析任务锁"); /* 保留系统错误信息。 */
        return EXIT_FAILURE; /* 当前任务未开始。 */
    }
    if (open_audio(argv[1],&source,options.windowed)) { /* 模型加载前校验整份 WAV。 */
        perror(argv[1]); /* 报告格式、长度或读取原因。 */
        goto out; /* 释放可能已加载的 PCM 和任务锁。 */
    }
    if (0 > prepare_models(&options, &files, asr_dir, speaker_dir)) /* 不允许模型文件缺失时生成猜测结果。 */
        goto out; /* 具体缺失路径已在准备阶段打印。 */
    if (0 > publish_result(argv[2], &source, &options)) { /* 只发布完整且尚不存在的新结果。 */
        perror(argv[2]); /* 打印模型、取消或新结果路径的错误。 */
        goto out; /* 清理剩余资源。 */
    }
    printf("离线分析结果：%s\n", argv[2]); /* 输出路径供用户在本机查看。 */
    status = EXIT_SUCCESS; /* 完整结果已经发布。 */
out:
    if (source.stream) fclose(source.stream); /* 成功或中断均释放所选的原始录音。 */
    close(job_fd); /* 退出时释放同一用户的分析任务锁。 */
    return status; /* 用系统程序退出码传递结果。 */
}
