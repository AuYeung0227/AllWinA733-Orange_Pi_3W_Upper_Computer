#include "analysis_core.h" /* 本模块只处理 WAV、时间段、标签和结果格式。 */
#include "wav_layout.h" /* 保存原始数据位置以支持长录音分窗。 */

#include <errno.h> /* 向命令行返回格式错误或资源错误。 */
#include <stdlib.h> /* 管理线性音频缓冲区。 */
#include <string.h> /* 比较 RIFF 块名。 */

/* 作用  读取 WAV 中的小端整数。
 * 输入  bytes 为字段首字节，count 为字节数。
 * 输出  返回拼合后的无符号数。 */
static uint32_t little_endian(const unsigned char *bytes, int count)
{
    uint32_t value = 0; /* 联合小端序字节时逐步累积。 */
    int i; /* 从最低有效字节开始读取。 */

    for (i = 0; i < count; i++) /* 这里只读取 16 位或 32 位 WAV 字段。 */
        value |= (uint32_t)bytes[i] << (8 * i); /* 先转换为无符号数再移位。 */
    return value; /* 数值转换不依赖宿主字节序或对齐。 */
}

/* 作用  把完整录音读成模型使用的浮点采样。
 * 输入  已打开的 WAV 流 input，接收音频和长度的地址。
 * 输出  成功返回 0，audio 交给调用者释放，count 为采样数。失败返回 -1。 */
int analysis_read_wav(FILE *input, float **audio, int32_t *count)
{
    long data_start; /* 真实 PCM 偏移，兼容带有扩展块的 SD WAV。 */
    uint32_t data_length; /* 完整数据区的字节数。 */
    *audio=NULL; /* 出错时调用者不会得到无效缓冲。 */
    *count=0; /* 样本数只有读取成功后才有效。 */
    if (wav_layout(input,&data_start,&data_length)) return -1; /* 先核验整个已封存文件。 */
    if (data_length / 2 > ANALYSIS_RATE * ANALYSIS_MAX_SECONDS) { /* 在分配完整输入之前检查工作量。 */
        errno = EFBIG; /* 长录音需要先按更短的项目片段处理。 */
        return -1; /* 保留与 WAV 损坏不同的原因。 */
    }
    return analysis_read_window(input,data_start,data_length,audio,count); /* 原有短录音入口继续限制单次内存。 */
}

/* 作用  按窗口读取指定的 PCM 数据。
 * 输入  输入流、数据起始字节 data_start 和字节数 data_length。
 * 输出  成功返回 0 并填入 audio、count，音频由调用者释放。失败返回 -1。 */
int analysis_read_window(FILE *input,long data_start,uint32_t data_length,float **audio,int32_t *count)
{
    unsigned char samples[4096]; /* 每次只读取一个小块样本。 */
    uint32_t used,remaining,i; /* 本窗已读取和待转换的字节数。 */
    float *buffer; /* 当前窗口拥有的浮点样本。 */
    if (!data_length || (data_length&1u) || data_length>2u*ANALYSIS_RATE*ANALYSIS_MAX_SECONDS) { /* 每次保留同样的内存上限。 */
        errno=EINVAL; /* 调用者传入了无效窗口。 */
        return -1; /* 不分配越界内存。 */
    }
    if (0 != fseek(input, data_start, SEEK_SET)) /* 回到已确认的 PCM 数据块。 */
        return -1; /* 文件不可读时不继续分配。 */
    buffer = malloc((data_length / 2) * sizeof(*buffer)); /* 只为实际存在的 PCM 样本分配缓冲区。 */
    if (NULL == buffer) /* 运行内存不足时不要开始模型推理。 */
        return -1; /* malloc 提供 ENOMEM。 */
    for (used = 0; used < data_length; used += remaining) { /* 逐块读取 PCM 并转换为模型浮点输入。 */
        remaining = data_length - used; /* 最后读块可能小于缓冲区。 */
        if (remaining > sizeof(samples)) /* 一轮最多使用栈上的固定字节数组。 */
            remaining = sizeof(samples); /* 缓冲区长度是偶数，不切开样本。 */
        if (remaining != fread(samples, 1, remaining, input)) { /* 截断录音不返回部分音频。 */
            free(buffer); /* PCM 尚未移交给调用者。 */
            goto malformed; /* 在模型启动之前终止。 */
        }
        for (i = 0; i < remaining; i += 2) { /* PCM16 的每两个字节是一个样本。 */
            int32_t value = (int32_t)little_endian(samples + i, 2); /* 先以无符号方式读取。 */

            if (value >= 32768) /* 最高位为一时按二进制补码还原负数。 */
                value -= 65536; /* 避免超范围有符号强制转换。 */
            buffer[(used + i) / 2] = value / 32768.0f; /* Sherpa 输入期待 [-1, 1) 浮点样本。 */
        }
    }
    *audio = buffer; /* 整个 WAV 验证成功后移交音频。 */
    *count = (int32_t)(data_length / 2); /* 样本数已被五分钟边界限制。 */
    return 0; /* 可以开始离线推理。 */

malformed:
    if (!ferror(input)) /* 保留真实 I/O 错误的系统原因。 */
        errno = EINVAL; /* 文件内容无效时指定格式错误。 */
    return -1; /* 调用者输出明确的 WAV 读取失败。 */
}

/* 作用  把有效语音区间裁剪并切成可解码的短段。
 * 输入  区间数组、容量、已用数量、起止采样位置和音频上限。
 * 输出  更新 spans 和 count，返回 0，容量不足等错误返回 -1。 */
int analysis_append_spans(struct analysis_span *spans, size_t capacity, size_t *count,
                          int64_t begin, int64_t end, int32_t limit)
{
    int64_t next; /* 使用宽整数对模型返回的区间做限制。 */

    if (0 > begin) /* 模型有时会向前补零。 */
        begin = 0; /* 输出的起点必须属于源音频。 */
    if (*count && begin < spans[*count - 1].end) /* 防止相邻区间重复处理同一批样本。 */
        begin = spans[*count - 1].end; /* 只保留当前语音段未使用的部分。 */
    if (end > limit) /* VAD 刷新补零不得进入实际转写区间。 */
        end = limit; /* 对齐到原始 WAV 末尾。 */
    if (end <= begin) /* 裁剪后为空或顺序错误时先返回。 */
        return 0; /* 避免计算反向区间的样本长度。 */
    while (end - begin >= ANALYSIS_MIN_SAMPLES) { /* 剩余部分不足 250 ms 时不单独识别。 */
        if (*count == capacity) { /* 不让意外模型输出扩展到无限内存。 */
            errno = ENOSPC; /* 报告分析区间缓冲容量不足。 */
            return -1; /* 调用者不得发布截断的结果。 */
        }
        next = begin + ANALYSIS_CHUNK_SAMPLES; /* 单次 ASR 最多使用十秒。 */
        if (next >= end) /* 最后一段可以短于十秒。 */
            next = end; /* 直接使用原始终点。 */
        else if (end - next < ANALYSIS_MIN_SAMPLES) /* 防止最后只剩下会被丢弃的短尾。 */
            next = end - ANALYSIS_MIN_SAMPLES; /* 为最后一段留足最短音频。 */
        spans[*count].begin = (int32_t)begin; /* 起点已被源音频范围限制。 */
        spans[*count].end = (int32_t)next; /* 每段结束位置不包含在该段。 */
        (*count)++; /* 记录补充进数组的区间。 */
        begin = next; /* 下一段从当前终点继续。 */
    }
    return 0; /* 短段可以被忽略，其他有效片段已记录。 */
}

/* 作用  按发言区间覆盖程度给语音段分配匿名说话人。
 * 输入  目标 span、各人发言区间 turns 及其数量。
 * 输出  返回匿名编号，证据不足返回 -1。 */
int analysis_speaker(const struct analysis_span *span, const struct analysis_turn *turns, size_t count)
{
    int32_t covered[ANALYSIS_MAX_SPEAKERS] = {0}; /* 记录每名说话人对识别片段的覆盖。 */
    int32_t seen_end[ANALYSIS_MAX_SPEAKERS] = {0}; /* 同一说话人的重叠区间只计算一次。 */
    int32_t left, right, duration, best = 0, second = 0; /* 样本计数用于比较覆盖比例。 */
    int winner = -1, speaker; /* 说话人是单次录音内的匿名编号。 */
    size_t i; /* 模型已按开始时间排序。 */

    duration = span->end - span->begin; /* 本条转写代表的总样本数。 */
    if (duration < ANALYSIS_MIN_SAMPLES) /* 太短的语音缺乏可靠区分证据。 */
        return -1; /* 留为 unknown。 */
    for (i = 0; i < count; i++) { /* 检查各个说话人和当前语音的时间交集。 */
        if (turns[i].time.begin >= span->end) /* 已排序的后续片段不能相交。 */
            break; /* 无需读取更晚的区间。 */
        speaker = turns[i].speaker; /* 读取模型给出的匿名编号。 */
        if (speaker < 0 || speaker >= ANALYSIS_MAX_SPEAKERS || turns[i].time.end <= span->begin) /* 忽略非法编号和不相交的早期区间。 */
            continue; /* 不让无关模型区间干扰统计。 */
        left = turns[i].time.begin > span->begin ? turns[i].time.begin : span->begin; /* 求交集起点。 */
        right = turns[i].time.end < span->end ? turns[i].time.end : span->end; /* 求交集终点。 */
        if (left < seen_end[speaker]) /* 同一个人重复覆盖的样本不能重复计分。 */
            left = seen_end[speaker]; /* 从该说话人尚未计分的位置继续。 */
        if (left >= right) /* 已经全部覆盖或模型区间非法。 */
            continue; /* 该次交集没有新样本。 */
        covered[speaker] += right - left; /* 保存新的覆盖样本数。 */
        seen_end[speaker] = right; /* 保存去重使用的最后终点。 */
    }
    for (speaker = 0; speaker < ANALYSIS_MAX_SPEAKERS; speaker++) { /* 找出覆盖最多的两名说话人。 */
        if (covered[speaker] > best) { /* 出现更高覆盖时更新排名。 */
            second = best; /* 旧第一名降为第二名。 */
            best = covered[speaker]; /* 保存当前最大覆盖。 */
            winner = speaker; /* 记录匿名编号。 */
        } else if (covered[speaker] > second) { /* 保留并列或覆盖次高的人。 */
            second = covered[speaker]; /* 并列也会触发 unknown。 */
        }
    }
    if ((int64_t)best * 10 < (int64_t)duration * 6 || (int64_t)second * 10 >= duration) /* 只接受覆盖至少 60% 且其他人不足 10% 的单一标签。 */
        return -1; /* 混说、低覆盖或无法确定都输出 unknown。 */
    return winner; /* 标签仅表示当前录音的声源编号。 */
}

/* 作用  把 UTF-8 文本转义为合法的 JSON 字符串。
 * 输入  输出流 out 和待写文本 value。
 * 输出  写入带引号的字符串，成功返回 0，写失败返回 -1。 */
int analysis_json_string(FILE *out, const char *value)
{
    const unsigned char *p = (const unsigned char *)value; /* 逐字节转义 JSON 需要处理的字符。 */

    if (EOF == fputc('"', out)) /* JSON 字符串以双引号开始。 */
        return -1; /* 在写出失败后停止结果发布。 */
    for (; *p; p++) { /* 模型返回 UTF-8，本函数保留多字节文本。 */
        if ('"' == *p || '\\' == *p) { /* 引号和反斜杠必须先写转义符。 */
            if (EOF == fputc('\\', out) || EOF == fputc(*p, out)) /* 两个字节都要成功写出。 */
                return -1; /* 保留文件系统的写入错误。 */
        } else if (*p < 32) { /* 所有控制字符均转成合法的 Unicode 转义。 */
            if (0 > fprintf(out, "\\u%04x", (unsigned int)*p)) /* 只输出十六进制形式。 */
                return -1; /* 不把不完整的字符串视为成功。 */
        } else if (EOF == fputc(*p, out)) { /* 普通可见文本按原字节写入。 */
            return -1; /* 文件失败交给调用者统一处理。 */
        }
    }
    return EOF == fputc('"', out) ? -1 : 0; /* 写完字符串结束符才报告成功。 */
}
