#include "analysis_models.h" /* 独立语音分析程序调用的本地模型接口。 */
#include "dialogue.h" /* 将说话人边界与人物模板接到原始时间轴。 */
#include "asr_hybrid.h" /* 可选 A733 CTC 加速后端。 */
#include <stdlib.h> /* 回收对话分段数组。 */

#include <errno.h> /* 区分取消、模型输出无效和文件写入失败。 */
#include <math.h> /* 检查模型时间戳是否为有限数。 */
#include <string.h> /* 补零和复制最后一帧的真实样本。 */
#include <time.h> /* 用单调时钟分开测量分段、认人和转写。 */
#include <sherpa-onnx/c-api/c-api.h> /* 使用 Sherpa ONNX 的公开 C API。 */

#define VAD_WINDOW 512 /* Silero 在 16 kHz 下每 32 ms 检查一次语音。 */

/* 作用  记录一个推理阶段经过的毫秒数。
 * 输入  上一阶段的时钟标记 previous 及阶段名 phase。
 * 输出  更新标记并按需写诊断信息，无返回值。 */
static void profile_phase(struct timespec *previous, const char *phase)
{
    struct timespec now; /* 本阶段已经完成，读取实际经过的时间。 */
    if (!previous || clock_gettime(CLOCK_MONOTONIC, &now)) /* 日常运行不读时钟，诊断失败也不影响分析。 */
        return; /* 只跳过本条诊断。 */
    double ms = (now.tv_sec - previous->tv_sec) * 1000.0 +
                (now.tv_nsec - previous->tv_nsec) / 1000000.0; /* 跨秒也统一换算成毫秒。 */
    *previous = now; /* 下一阶段从同一个边界开始。 */
    fprintf(stderr, "profile phase=%s ms=%.3f\n", phase, ms); /* 仅记录阶段名和用时。 */
}

/* 作用  标明实际参与分析的 Sherpa 运行库版本。
 * 输入  无参数。
 * 输出  返回运行库持有的版本字符串。 */
const char *analysis_runtime_version(void)
{
    return SherpaOnnxGetVersionStr(); /* 记录实际推理程序的运行库版本。 */
}

/* 作用  取出 VAD 队列中已就绪的语音区间。
 * 输入  检测器、区间缓冲 spans、已有数量和源音频采样数。
 * 输出  更新 spans 与 count，成功返回 0，无法取段或容量不足返回 -1。 */
static int take_vad(const SherpaOnnxVoiceActivityDetector *vad, struct analysis_span *spans,
                    size_t *count, int32_t samples)
{
    const SherpaOnnxSpeechSegment *segment; /* Sherpa 返回的短期语音片段对象。 */
    int ret; /* 保留数组容量等错误。 */

    while (!SherpaOnnxVoiceActivityDetectorEmpty(vad)) { /* 逐个读出当前可用的离线分段。 */
        segment = SherpaOnnxVoiceActivityDetectorFront(vad); /* 得到按源录音定位的第一个区间。 */
        if (NULL == segment) { /* 缓冲区已有段而 API 没有返回对象。 */
            errno = EIO; /* 将模型返回失败和正常无语音区分。 */
            return -1; /* 终止本次分析。 */
        }
        ret = analysis_append_spans(spans, ANALYSIS_MAX_SPANS, count, segment->start,
                                    (int64_t)segment->start + segment->n, samples); /* 仅使用源音频时间轴，避免把补零写进结果。 */
        SherpaOnnxDestroySpeechSegment(segment); /* Front 对象需要由调用者释放。 */
        SherpaOnnxVoiceActivityDetectorPop(vad); /* 移除已处理队首。 */
        if (ret) /* 不把过量的队列截断为成功。 */
            return -1; /* 上层会放弃本次 JSON 发布。 */
    }
    return 0; /* 当前队列已读完。 */
}

/* 作用  用 Silero 查找录音中的有效语音。
 * 输入  模型选项、浮点音频、采样数和中断标志。
 * 输出  填入 spans、count，成功返回 0，模型失败或中断返回 -1。 */
int analysis_find_speech(const struct analysis_options *options, const float *audio, int32_t samples,
                       struct analysis_span *spans, size_t *count, const volatile sig_atomic_t *interrupted)
{
    SherpaOnnxVadModelConfig config = {0}; /* 从空配置开始明确设置 Silero 参数。 */
    const SherpaOnnxVoiceActivityDetector *vad; /* 当前阶段独占的模型。 */
    float tail[VAD_WINDOW] = {0}; /* 最后一窗不足 512 样本时进行填充。 */
    const float *window; /* 指向源数据或末尾填充窗口。 */
    int32_t offset, remaining; /* 保存当前窗口的样本范围。 */
    int ret = -1; /* 在完成分段和刷新前保留失败状态。 */

    config.sample_rate = ANALYSIS_RATE; /* 模型和输入录音使用同一采样率。 */
    config.num_threads = 1; /* 短窗语音检测只使用一个 CPU 线程。 */
    config.provider = "cpu"; /* 运行库使用本机 CPU 计算。 */
    config.silero_vad.model = options->vad; /* 加载用户已有的本地模型。 */
    config.silero_vad.threshold = 0.5f; /* 使用现有离线原型的语音概率门限。 */
    config.silero_vad.min_silence_duration = 0.4f; /* 秒，允许短暂停顿。 */
    config.silero_vad.min_speech_duration = 0.25f; /* 秒，忽略过短的事件。 */
    config.silero_vad.max_speech_duration = 8.0f; /* 秒，超过后提高分段灵敏度。 */
    config.silero_vad.window_size = VAD_WINDOW; /* 每次提交一个完整的检测窗口。 */
    vad = SherpaOnnxCreateVoiceActivityDetector(&config, 60.0f); /* 设置 60 秒循环缓冲并逐窗排空结果。 */
    if (NULL == vad) { /* 模型不可加载属于推理错误。 */
        errno = EIO; /* 由上层说明语音分段失败。 */
        return -1; /* 没有已获取的模型可以释放。 */
    }
    for (offset = 0; offset < samples && !*interrupted; offset += VAD_WINDOW) { /* 按原 WAV 样本顺序处理。 */
        remaining = samples - offset; /* 读取末尾剩余的实际样本数。 */
        window = audio + offset; /* 完整窗口直接引用应用的音频。 */
        if (remaining < VAD_WINDOW) { /* Silero 要求固定窗口尺寸。 */
            memcpy(tail, window, (size_t)remaining * sizeof(*tail)); /* 先复制有效 PCM。 */
            window = tail; /* 剩余位置沿用零初始化的静音。 */
        }
        SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad, window, VAD_WINDOW); /* 输入一个分析窗。 */
        if (0 > take_vad(vad, spans, count, samples)) /* 随时释放已检测到的模型队列项。 */
            goto out; /* 先关闭 VAD 再向外报错。 */
    }
    if (*interrupted) { /* Ctrl+C 或服务停止请求取消任务。 */
        errno = EINTR; /* 即使已有部分语音也禁止发布。 */
        goto out; /* 释放当前小模型。 */
    }
    SherpaOnnxVoiceActivityDetectorFlush(vad); /* 收取录音结束时仍未闭合的语音。 */
    ret = take_vad(vad, spans, count, samples); /* 将剩余语音裁剪到真实录音范围。 */
out:
    SherpaOnnxDestroyVoiceActivityDetector(vad); /* 进入下一阶段前先销毁当前模型。 */
    return ret; /* 由上层处理失败或无语音。 */
}

/* 作用  将模型的秒时间戳换算成有界采样位置。
 * 输入  秒数 seconds 和允许的末端采样位置 last。
 * 输出  返回落在 0 到 last 范围内的采样位置。 */
static int32_t sample_at(float seconds, int32_t last)
{
    double position = (double)seconds * ANALYSIS_RATE; /* 说话人模型以秒提供时间戳。 */

    if (position <= 0) /* 模型可能在输入起点前补偿。 */
        return 0; /* 输出不越过原始录音起点。 */
    if (position >= last) /* 对齐到源录音已验证的上限。 */
        return last; /* 限制模型推断产生的超界时间。 */
    return (int32_t)(position + 0.5); /* 舍入为最接近的实际样本。 */
}

/* 作用  取得按时间定位的说话人发言区间。
 * 输入  模型配置、音频、采样数和中断标志。
 * 输出  填入 turns、count，成功返回 0，失败或中断返回 -1。 */
int analysis_find_turns(const struct analysis_options *options, const float *audio, int32_t samples,
                      struct analysis_turn *turns, size_t *count, const volatile sig_atomic_t *interrupted)
{
    SherpaOnnxOfflineSpeakerDiarizationConfig config = {0}; /* Pyannote 分段和 CAM++ 聚类属于同一阶段。 */
    const SherpaOnnxOfflineSpeakerDiarization *model; /* 生命周期不跨到转写阶段。 */
    const SherpaOnnxOfflineSpeakerDiarizationResult *result = NULL; /* 处理成功后返回的结果。 */
    const SherpaOnnxOfflineSpeakerDiarizationSegment *segments = NULL; /* 结果的独立排序副本。 */
    int32_t i, length; /* 模型提供带符号的区间数。 */
    int ret = -1; /* 发生异常时不继续使用部分标签。 */

    config.segmentation.pyannote.model = options->segmentation; /* 读取本地分段模型。 */
    config.segmentation.num_threads = options->threads; /* 与整次任务的线程选择保持一致。 */
    config.segmentation.provider = "cpu"; /* 在无额外硬件加速时可运行。 */
    config.embedding.model = options->embedding; /* 使用本地 CAM++ 提取聚类特征。 */
    config.embedding.num_threads = options->threads; /* 每个任务最多分配用户指定的工作线程。 */
    config.embedding.provider = "cpu"; /* 本机运行，使用用户提供的本地模型。 */
    config.clustering.num_clusters = options->speaker_count; /* 显式人数会固定聚类数，未指定时自动估算。 */
    config.clustering.threshold = 0.5f; /* 使用现有原型的距离门限作为初始设置。 */
    config.min_duration_on = 0.3f; /* 秒，忽略过短的模型说话人区间。 */
    config.min_duration_off = 0.5f; /* 秒，同一说话人附近的短停顿可以合并。 */
    model = SherpaOnnxCreateOfflineSpeakerDiarization(&config); /* 建立本阶段的模型会话。 */
    if (NULL == model) { /* 模型文件可访问但无法初始化。 */
        errno = EIO; /* 给上层一个可打印的错误原因。 */
        return -1; /* 没有模型资源可以释放。 */
    }
    if (ANALYSIS_RATE != SherpaOnnxOfflineSpeakerDiarizationGetSampleRate(model)) { /* 两个模型必须支持项目录音采样率。 */
        errno = EINVAL; /* 拒绝以错误的采样率解释时间轴。 */
        goto out; /* 归还已建立的模型。 */
    }
    if (*interrupted) { /* 取消时不进入耗时推理。 */
        errno = EINTR; /* 停止整个分析任务。 */
        goto out; /* 关闭当前模型。 */
    }
    result = SherpaOnnxOfflineSpeakerDiarizationProcess(model, audio, samples); /* 对同一 WAV 做完整时间轴聚类。 */
    if (*interrupted || NULL == result) { /* 模型返回后再处理延迟到达的取消请求。 */
        errno = *interrupted ? EINTR : EIO; /* 区分用户取消和推理失败。 */
        goto out; /* 不发布无法确认的标签。 */
    }
    length = SherpaOnnxOfflineSpeakerDiarizationResultGetNumSegments(result); /* 查询可用区间数量。 */
    if (0 > length || length > ANALYSIS_MAX_TURNS) { /* 输出容量由本地程序显式限制。 */
        errno = EOVERFLOW; /* 模型给出超出容量的结果。 */
        goto out; /* 不悄悄截断时间轴。 */
    }
    if (length) { /* 模型无可识别说话人时保留空列表。 */
        segments = SherpaOnnxOfflineSpeakerDiarizationResultSortByStartTime(result); /* 让后续覆盖统计按时间合并。 */
        if (NULL == segments) { /* 非空结果需要有实际的区间数组。 */
            errno = EIO; /* 明确报告运行库异常。 */
            goto out; /* 此时已获取的结果仍要释放。 */
        }
    }
    for (i = 0; i < length; i++) { /* 复制可在不同模型阶段间使用的轻量字段。 */
        if (!isfinite(segments[i].start) || !isfinite(segments[i].end) ||
            segments[i].speaker < 0 || segments[i].speaker >= ANALYSIS_MAX_SPEAKERS) { /* 保护后续编号访问和时间换算。 */
            errno = EINVAL; /* 模型输出超出本程序认识的格式。 */
            goto out; /* 保留已捕获的错误。 */
        }
        turns[i].time.begin = sample_at(segments[i].start, samples); /* 转为原始样本起点。 */
        turns[i].time.end = sample_at(segments[i].end, samples); /* 转为原始样本终点。 */
        turns[i].speaker = segments[i].speaker; /* 保留本录音内匿名编号。 */
    }
    *count = (size_t)length; /* 只有全部区间有效后才移交数量。 */
    ret = 0; /* 后续仅需这些时间段，不必保留内存中的说话人模型。 */
out:
    if (NULL != segments) /* Sort 返回的数组独立于原始结果对象。 */
        SherpaOnnxOfflineSpeakerDiarizationDestroySegment(segments); /* 先归还排序副本。 */
    if (NULL != result) /* 推理成功过时归还原始模型结果。 */
        SherpaOnnxOfflineSpeakerDiarizationDestroyResult(result); /* 错误路径也释放模型数据。 */
    SherpaOnnxDestroyOfflineSpeakerDiarization(model); /* 先清理说话人模型再加载 SenseVoice。 */
    return ret; /* 下一阶段使用已经复制的时间轴。 */
}

/* 作用  用完整 CPU 识别器解码一个语音片段。
 * 输入  输出流、识别器、音频及片段的采样范围。
 * 输出  向流写入 JSON 字符串，成功返回 0，失败返回 -1。 */
static int write_text(FILE *out, const SherpaOnnxOfflineRecognizer *recognizer, const float *audio,
                      const struct analysis_span *span)
{
    const SherpaOnnxOfflineStream *stream; /* 当前十秒以内语音的识别流。 */
    const SherpaOnnxOfflineRecognizerResult *result; /* 模型返回的转写文本。 */
    int ret = -1; /* 只有完整写出字符串才算成功。 */

    stream = SherpaOnnxCreateOfflineStream(recognizer); /* 每段语音单独创建识别上下文。 */
    if (NULL == stream) { /* 识别流无法分配。 */
        errno = EIO; /* 上层能报告模型运行异常。 */
        return -1; /* 无需释放空指针。 */
    }
    SherpaOnnxAcceptWaveformOffline(stream, ANALYSIS_RATE, audio + span->begin, span->end - span->begin); /* 只给 ASR 选定的语音样本。 */
    SherpaOnnxDecodeOfflineStream(recognizer, stream); /* 在 CPU 上执行一次离线识别。 */
    result = SherpaOnnxGetOfflineStreamResult(stream); /* 读取本段可写出的文字。 */
    if (NULL == result || NULL == result->text) /* 正常空文字会由运行库返回空字符串。 */
        errno = EIO; /* 缺少结果是推理异常。 */
    else /* 字符串由识别结果持有，释放前先安全写出。 */
        ret = analysis_json_string(out, result->text); /* UTF-8 保留，JSON 特殊字符转义。 */
    if (NULL != result) /* 读取成功过时释放独立结果资源。 */
        SherpaOnnxDestroyOfflineRecognizerResult(result); /* 不保留文本内存到下一段。 */
    SherpaOnnxDestroyOfflineStream(stream); /* 每段结束归还识别流。 */
    return ret; /* 上层决定是否保持结果文件为未发布状态。 */
}

/* 作用  给各句写入时间、身份、重叠标志和识别文字。
 * 输入  输出流、推理配置、音频、分句数组、身份表及中断标志。
 * 输出  写入各段 JSON，成功返回 0，失败或中断返回 -1。 */
static int write_transcript(FILE *out, const struct analysis_options *options, const float *audio,
                            const struct dialogue_line *lines, size_t span_count,
                            const struct voice_identity ids[ANALYSIS_MAX_SPEAKERS],
                            const volatile sig_atomic_t *interrupted)
{
    SherpaOnnxOfflineRecognizerConfig config = {0}; /* 用可审查的参数构造离线识别器。 */
    const SherpaOnnxOfflineRecognizer *recognizer=NULL; /* 完整 CPU 路线的离线识别器。 */
    struct asr_hybrid *hybrid=NULL; /* 分图路线按配置加载编码前缀、可选 NPU 编码块和词表。 */
    const char *prefix=getenv("SMARTGLASS_ASR_PREFIX"),*head=getenv("SMARTGLASS_ASR_HEAD"); /* 编码前缀与可选硬件词表。 */
    const char *cpu_head = getenv("SMARTGLASS_ASR_CPU_CTC"); /* 整句运行的量化 CPU 词表。 */
    const struct analysis_span *span; /* 指向本条语音区间。 */
    int speaker, ret = -1; /* 保存匿名编号及写入结果。 */
    char label[32]; /* 保存 JSON 中的 speaker_N 或 unknown。 */
    size_t i; /* 逐段识别，不用并行流。 */

    config.feat_config.sample_rate = ANALYSIS_RATE; /* SenseVoice 使用 16 kHz 音频。 */
    config.feat_config.feature_dim = 80; /* 模型对应的特征维度。 */
    config.model_config.provider = "cpu"; /* 依赖稳定的 CPU 路径。 */
    config.model_config.num_threads = options->threads; /* 默认一线程，允许用户按实测调整。 */
    config.model_config.tokens = options->tokens; /* 词表与 INT8 模型应来自同一包。 */
    config.model_config.model_type = "sense_voice"; /* 明确使用 SenseVoice 后端。 */
    config.model_config.sense_voice.model = options->sensevoice; /* 使用用户已有的本地模型路径。 */
    config.model_config.sense_voice.language = options->language; /* 支持 auto 或明确支持的语言。 */
    config.model_config.sense_voice.use_itn = 1; /* 输出模型支持的文字规整形式。 */
    config.decoding_method = "greedy_search"; /* 使用单路解码来控制资源。 */
    if (prefix || head || cpu_head || getenv("SMARTGLASS_ASR_ENCODER"))
        hybrid = asr_hybrid_open(prefix, head, options->tokens, options->language); /* 显式配置交给分图入口核验，只准使用一个词表。 */
    else recognizer=SherpaOnnxCreateOfflineRecognizer(&config); /* 保留完整 CPU 参照。 */
    if (!hybrid && !recognizer) { /* 配置或初始化失败不能报告成功。 */
        errno = EIO; /* 报告 SenseVoice 初始化失败。 */
        return -1; /* 结束任务。 */
    }
    for (i = 0; i < span_count; i++) { /* 按原始录音顺序写出时间和文字。 */
        if (*interrupted) { /* 单次推理返回后可停止处理下一段。 */
            errno = EINTR; /* 让主程序不发布部分结果。 */
            goto out; /* 停止读取模型但先释放资源。 */
        }
        span = &lines[i].time; /* 直接使用已按说话人边界切开的同一段音频。 */
        speaker=lines[i].speaker; /* −2 表示同一时刻检测到多个不同声源。 */
        const struct voice_identity *hit=speaker>=0?&ids[speaker]:NULL; /* 重叠不能归属到某个实名。 */
        if (speaker<0) snprintf(label,sizeof(label),"%s",speaker==-2?"overlap":"unknown"); /* 保留显式状态。 */
        else if (options->window_number) snprintf(label,sizeof(label),"w%d_speaker_%d",options->window_number,speaker); /* 各窗匿名编号分开，人物编号保持一致。 */
        else snprintf(label,sizeof(label),"speaker_%d",speaker); /* 每段录音内仍可区分未登记声源。 */
        if (fprintf(out,"%s\n    {\"start_ms\": %d, \"end_ms\": %d, \"speaker\": \"%s\", \"overlap\": %s, \"person_id\": %d, \"display_name\": ",
                    (i || options->has_previous)?",":"",options->offset_ms+span->begin/16,options->offset_ms+(span->end+15)/16,label,speaker==-2?"true":"false",hit?hit->person:0)<0 ||
            analysis_json_string(out,hit?hit->name:"") || fputs(", \"text\": ",out)==EOF) goto out; /* 显示名需要 JSON 转义。 */
        if (span->end-span->begin<ANALYSIS_MIN_SAMPLES) { /* 极短边界不足以稳定转写。 */
            if (analysis_json_string(out,"")) goto out; /* 保留可回听的原时间段。 */
        } else if (hybrid ? asr_hybrid_text(hybrid,audio+span->begin,span->end-span->begin,out) : write_text(out,recognizer,audio,span)) goto out; /* 单句使用已选择的实际后端。 */
        if (fputc('}',out)==EOF) goto out; /* 写盘失败不可发布。 */
    }
    ret = 0; /* 每条可用的语音均写入临时结果。 */
out:
    if (recognizer) SherpaOnnxDestroyOfflineRecognizer(recognizer); /* 回收完整 CPU 识别器。 */
    asr_hybrid_close(hybrid); /* 回收混合路线的硬件及 CPU 段。 */
    return ret; /* 不直接决定文件是否可发布。 */
}

/* 作用  串起一个录音窗口的检测、分人、认人和转写。
 * 输入  输出流、音频、采样数、模型配置和中断标志。
 * 输出  向流追加本窗的分段记录，成功返回 0，失败返回 -1。 */
int analysis_write_segments(FILE *out, const float *audio, int32_t samples,
                            const struct analysis_options *options, const volatile sig_atomic_t *interrupted)
{
    struct analysis_span spans[ANALYSIS_MAX_SPANS]; /* 每条最多十秒的待转写区间。 */
    struct analysis_turn turns[ANALYSIS_MAX_TURNS]; /* 只保留可用于时间对齐的字段。 */
    size_t span_count = 0, turn_count = 0; /* 无可用语音时输出空数组。 */
    struct timespec start; /* 每个音频窗口都有独立的计时边界。 */
    struct timespec *mark = NULL; /* 默认关闭诊断。 */
    const char *profile = getenv("SMARTGLASS_PROFILE"); /* 使用本次进程的设置。 */
    if (profile && !strcmp(profile, "1") && !clock_gettime(CLOCK_MONOTONIC, &start)) /* 只在明确开启时计时。 */
        mark = &start; /* 本窗口四个阶段共用同一时钟。 */

    if (0 > analysis_find_speech(options, audio, samples, spans, &span_count, interrupted)) { /* 第一步只启动小型语音检测模型。 */
        perror("Silero 语音分段"); /* 明确提示失败阶段。 */
        return -1; /* 上层清理临时文件。 */
    }
    profile_phase(mark, "vad"); /* 包含语音检测模型的加载、执行和释放。 */
    if (!span_count) /* 静音录音可以给出成功的空结果。 */
        return 0; /* 静音无需启动两个重模型。 */
    if (0 > analysis_find_turns(options, audio, samples, turns, &turn_count, interrupted)) { /* 第二步利用模型区分同一 WAV 中的声源。 */
        perror("Pyannote/CAM++ 说话人分段"); /* 报告具体模型阶段及系统原因。 */
        return -1; /* 不把失败当作说话人未知。 */
    }
    struct dialogue_line *lines=NULL; /* 来自 VAD 与真实说话人交界的短句。 */
    struct voice_identity ids[ANALYSIS_MAX_SPEAKERS]={0}; /* 默认为未知人物。 */
    size_t line_count=0; /* 仅发布有效区间。 */
    if (dialogue_lines(spans,span_count,turns,turn_count,&lines,&line_count)) return -1; /* 对齐时间边界。 */
    profile_phase(mark, "diarization"); /* 包含分人、重叠判定和时间边界整理。 */
    int err=dialogue_people(audio,lines,line_count,ids,interrupted); /* 先释放声纹推理内存。 */
    profile_phase(mark, "identity"); /* 包含 B6 提取及人物库比对。 */
    if (!err) { /* 身份提取成功后才运行并计时转写。 */
        err = write_transcript(out, options, audio, lines, line_count, ids, interrupted); /* 逐句生成中文和时间轴。 */
        profile_phase(mark, "asr"); /* 包括加载识别模型、逐句转写和释放模型。 */
    }
    free(lines); /* 两个阶段都结束后释放时间轴。 */
    if (err) { /* 仅完整执行才可发布。 */
        perror("SenseVoice 转写"); /* 区分转写失败与前两段模型错误。 */
        return -1; /* 不发布缺失条目的 JSON。 */
    }
    return 0; /* 全部模型阶段结束，允许应用保存结果。 */
}
