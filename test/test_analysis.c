#include "analysis_core.h" /* 测试分析算法本身，不依赖推理运行库或真实录音。 */

#undef NDEBUG /* 无论编译器的默认优化配置如何，测试断言都要执行。 */
#include <assert.h> /* 用明确断言核对合成场景。 */
#include <errno.h> /* 对照格式错误和已知资源边界。 */
#include <stdlib.h> /* 释放测试 WAV 返回的样本。 */
#include <string.h> /* 逐字节核对 JSON 转义和测试命令。 */

/* 作用  以小端顺序填充 WAV 测试字段。
 * 输入  目标字节数组、数值和字段宽度。
 * 输出  写入指定字节，无返回值。 */
static void put_value(unsigned char *bytes, uint32_t number, int width)
{
    int i; /* 每次保存一个小端序字节。 */

    for (i = 0; i < width; i++) /* WAV 整数由独立字节拼接。 */
        bytes[i] = (unsigned char)(number >> (8 * i)); /* 保留当前字节的低位部分。 */
}

/* 作用  为解析器构建正常或故意截断的 WAV。
 * 输入  输出文件、样本数、声道数及截断标志。
 * 输出  向流写入合成文件，无返回值。 */
static void fixture(FILE *out, uint32_t samples, int channels, int truncated)
{
    unsigned char header[54] = {0}; /* 在标准 WAV 中插入奇数长度的 JUNK 块。 */
    unsigned char pcm[] = {0x00, 0x80, 0xff, 0x7f}; /* 两个已知极值样本。 */

    memcpy(header, "RIFF", 4); /* 写入小端 RIFF 标识。 */
    put_value(header + 4, (uint32_t)sizeof(header) - 8 + 2 * samples, 4); /* 容器长度包含新增的块。 */
    memcpy(header + 8, "WAVEfmt ", 8); /* 标记 WAV 格式和 PCM 参数块。 */
    put_value(header + 16, 16, 4); /* 使用 16 字节标准格式块。 */
    put_value(header + 20, 1, 2); /* 格式编码 1 表示 PCM。 */
    put_value(header + 22, (uint32_t)channels, 2); /* 允许构造待拒绝的非单声道测试。 */
    put_value(header + 24, ANALYSIS_RATE, 4); /* 测试固定采样率。 */
    put_value(header + 28, ANALYSIS_RATE * 2, 4); /* 单声道 PCM16 的每秒字节数。 */
    put_value(header + 32, 2, 2); /* 每个样本占两字节。 */
    put_value(header + 34, 16, 2); /* 样本有效位宽为 16 位。 */
    memcpy(header + 36, "JUNK", 4); /* 验证未知块和补齐字节都能被跳过。 */
    put_value(header + 40, 1, 4); /* 一字节数据加一字节补齐。 */
    memcpy(header + 46, "data", 4); /* PCM 块紧跟在填充字节后。 */
    put_value(header + 50, 2 * samples, 4); /* 设置 PCM 数据长度。 */
    assert(sizeof(header) == fwrite(header, 1, sizeof(header), out)); /* 保证样例头完整写出。 */
    if (truncated) { /* 构造比头部声明更短的音频文件。 */
        assert(2 == fwrite(pcm, 1, 2, out)); /* 只写一半的两样本数据。 */
        return; /* 留下可复现的格式错误。 */
    }
    assert(sizeof(pcm) == fwrite(pcm, 1, sizeof(pcm), out)); /* 保证开头两个边界样本存在。 */
    if (samples > 2) { /* 对超长输入或 CLI 样例使用有界文件操作。 */
        assert(!fseek(out, (long)sizeof(header) + (long)(2 * samples - 1), SEEK_SET)); /* 将剩余部分视作静音数据。 */
        assert(0 == fputc(0, out)); /* 确认最终文件长度与头部一致。 */
    }
}

/* 作用  验证受支持的 WAV 与无效文件处理。
 * 输入  无，自建测试输入。
 * 输出  通过断言核对解码结果，无返回值。 */
static void test_wav(void)
{
    FILE *f; /* 每个场景使用独立的临时 WAV。 */
    float *audio; /* 读取成功后由测试释放。 */
    int32_t count; /* 验证真实解码后的样本数量。 */

    f = tmpfile(); /* 合成正常单声道 WAV。 */
    assert(NULL != f); /* 测试不能在临时文件建立失败时继续。 */
    fixture(f, 2, 1, 0); /* 两个 16 位极值样本和一个奇数长度的块。 */
    assert(!analysis_read_wav(f, &audio, &count)); /* 正常 PCM 可以被完整加载。 */
    assert(2 == count && -1.0f == audio[0] && 32767.0f / 32768.0f == audio[1]); /* 验证归一化符号和字节序。 */
    free(audio); /* 释放成功读取的样本。 */
    assert(!fclose(f)); /* 第一份输入不再需要。 */

    f = tmpfile(); /* 构造截断 WAV。 */
    assert(NULL != f); /* 确认临时文件已打开。 */
    fixture(f, 2, 1, 1); /* 实际 PCM 只剩一个样本。 */
    assert(0 > analysis_read_wav(f, &audio, &count) && EINVAL == errno); /* 拒绝头部与实际文件不一致的输入。 */
    assert(NULL == audio && 0 == count); /* 错误时不返回一半的录音。 */
    assert(!fclose(f)); /* 释放截断文件。 */

    f = tmpfile(); /* 构造可能误传的双声道 WAV。 */
    assert(NULL != f); /* 临时文件必须可用。 */
    fixture(f, 2, 2, 0); /* 头部声明双声道。 */
    assert(0 > analysis_read_wav(f, &audio, &count) && EINVAL == errno); /* 当前模型只接受项目标准格式。 */
    assert(!fclose(f)); /* 释放该无效输入。 */

    f = tmpfile(); /* 构造只超过边界一个样本的 WAV。 */
    assert(NULL != f); /* 建立独立输入。 */
    fixture(f, ANALYSIS_MAX_SECONDS * ANALYSIS_RATE + 1, 1, 0); /* 不需要真实的长录音。 */
    assert(0 > analysis_read_wav(f, &audio, &count) && EFBIG == errno); /* 检查分配前就拒绝超量输入。 */
    assert(!fclose(f)); /* 清理长度边界样本。 */
}

/* 作用  检查语音区间的处理和说话人对齐。
 * 输入  无，使用合成区间。
 * 输出  通过断言核对边界和归属，无返回值。 */
static void test_spans(void)
{
    struct analysis_span spans[4] = {0}, target = {0, 10000}; /* 保留 VAD 裁剪及说话人匹配样例。 */
    struct analysis_turn reliable[] = {{{0, 8000}, 2}, {{1000, 7000}, 2}, {{9100, 9500}, 1}}; /* 同一人的重复覆盖只计一次。 */
    struct analysis_turn ambiguous[] = {{{0, 10000}, 2}, {{4000, 6000}, 1}}; /* 明显重叠时不强行贴标签。 */
    struct analysis_turn mixed[] = {{{0, 5100}, 2}, {{5100, 10000}, 1}}; /* 同一句跨多名说话人时留为未知。 */
    struct analysis_turn low[] = {{{0, 5500}, 0}}; /* 单人证据不足也应拒识。 */
    size_t count = 0; /* 数组中已有的语音片段数。 */

    assert(!analysis_append_spans(spans, 4, &count, -100, ANALYSIS_CHUNK_SAMPLES + 100, 200000)); /* 语音跨十秒并有很短的尾部。 */
    assert(2 == count && 0 == spans[0].begin && spans[1].begin == spans[0].end); /* 结果对齐起点且没有重复。 */
    assert(ANALYSIS_MIN_SAMPLES == spans[1].end - spans[1].begin); /* 让较短的末段达到识别门限。 */
    assert(!analysis_append_spans(spans, 4, &count, 159000, 220000, 200000)); /* 重叠且超过原始输入长度。 */
    assert(3 == count && 200000 == spans[2].end && spans[2].begin == spans[1].end); /* 只保留未分析且属于源 WAV 的样本。 */
    assert(0 > analysis_append_spans(spans, 3, &count, 200000, 220000, 220000) && ENOSPC == errno); /* 数组满时明确失败。 */
    assert(2 == analysis_speaker(&target, reliable, 3)); /* 有充分覆盖且次要声音短于 10%。 */
    assert(0 > analysis_speaker(&target, ambiguous, 2)); /* 双人重叠明确返回 unknown。 */
    assert(0 > analysis_speaker(&target, mixed, 2)); /* 原始发言内的切换不会强行选人。 */
    assert(0 > analysis_speaker(&target, low, 1)); /* 有单人候选但不足最小覆盖。 */
    assert(0 > analysis_speaker(&target, NULL, 0)); /* 没有结果时也保持 unknown。 */
}

/* 作用  验证 JSON 字符串的转义。
 * 输入  无，使用内置测试文本。
 * 输出  通过断言核对输出文本，无返回值。 */
static void test_json(void)
{
    const char expected[] = "\"中文\\\"\\\\\\u000a\""; /* 双引号、反斜杠、换行应有正确转义。 */
    char actual[sizeof(expected)] = {0}; /* 保留字符串终止字节供 strcmp 使用。 */
    FILE *out = tmpfile(); /* 不写入应用录音目录。 */

    assert(NULL != out); /* 确认文件可以用于验证。 */
    assert(!analysis_json_string(out, "中文\"\\\n")); /* 输出多字节文字和控制符。 */
    assert(!fseek(out, 0, SEEK_SET)); /* 回到字符串起始。 */
    assert(sizeof(expected) - 1 == fread(actual, 1, sizeof(actual) - 1, out)); /* 复制每个实际字节。 */
    assert(!strcmp(expected, actual) && EOF == fgetc(out)); /* 核对精确内容及文件末尾。 */
    assert(!fclose(out)); /* 归还测试临时文件。 */
}

/* 作用  运行分析核心测试或生成命令行测试用 WAV。
 * 输入  命令行参数，生成模式需要目标路径。
 * 输出  测试通过或生成成功返回 0，断言失败终止。 */
int main(int argc, char **argv)
{
    FILE *out; /* CLI 测试也使用这里构造的无个人数据输入。 */

    if (3 == argc && !strcmp(argv[1], "--fixture")) { /* 为 shell 测试生成短的合成 WAV。 */
        out = fopen(argv[2], "wb"); /* 目标路径位于本次测试临时目录。 */
        assert(NULL != out); /* 错误时立即停止创建样例。 */
        fixture(out, ANALYSIS_RATE, 1, 0); /* 生成一秒中绝大部分为静音的固定音频。 */
        assert(!fclose(out)); /* 确保完整写出后再启动测试进程。 */
        return 0; /* 样例生成完成。 */
    }
    test_wav(); /* 验证文件格式、容量和样本归一化。 */
    test_spans(); /* 验证边界裁剪及未知说话人策略。 */
    test_json(); /* 验证含中文的 JSON 安全转义。 */
    puts("PASS: analysis WAV, spans, speaker alignment, JSON"); /* 汇报纯 C 测试结果。 */
    return 0; /* 所有断言通过。 */
}
