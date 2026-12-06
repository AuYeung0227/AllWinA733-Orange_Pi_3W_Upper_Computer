#include "wav_layout.h" /* 回放和分析共用同一组格式验证。 */
#include <errno.h> /* 报告格式及读取错误。 */
#include <string.h> /* 区分格式、资料和 PCM 块。 */
#define ANALYSIS_RATE 16000 /* 眼镜与板上模型共用的采样率。 */

/* 作用  解读 RIFF 字段中的小端整数。
 * 输入  字节指针及读取字节数。
 * 输出  返回拼接出的无符号值。 */
static uint32_t little_endian(const unsigned char *bytes, int count)
{
    uint32_t value = 0; /* 联合小端序字节时逐步累积。 */
    int i; /* 从最低有效字节开始读取。 */

    for (i = 0; i < count; i++) /* 这里只读取 16 位或 32 位 WAV 字段。 */
        value |= (uint32_t)bytes[i] << (8 * i); /* 先转换为无符号数再移位。 */
    return value; /* 数值转换不依赖宿主字节序或对齐。 */
}

/* 作用  在 RIFF/WAVE 文件中定位受支持的 PCM 数据块。
 * 输入  可定位的已打开文件流、偏移及字节数输出地址。
 * 输出  成功填入 PCM 起点和长度返回 0，结构、格式或读取有误返回 -1。 */
int wav_layout(FILE *input,long *offset,uint32_t *bytes)
{
    unsigned char header[16]; /* 读取 RIFF、PCM 头及未知块长度。 */
    uint32_t length,data_length=0; /* 块的字节数。 */
    uint64_t container_end,next; /* 以宽整数核对文件界限。 */
    long file_length,start,data_start=0; /* 保留真正 PCM 起点，包括带 JUNK 的 SD 录音。 */
    unsigned chunks=0; /* 限制损坏文件的扫描时间。 */
    int format_seen=0; /* 防止重复格式块。 */
    if (0 != fseek(input, 0, SEEK_END) || 0 > (file_length = ftell(input)) ||
        0 != fseek(input, 0, SEEK_SET)) /* 取得现有文件长度来验证 RIFF 各块。 */
        return -1; /* 保留文件系统返回的错误原因。 */
    if (12 != fread(header, 1, 12, input) || memcmp(header, "RIFF", 4) ||
        memcmp(header + 8, "WAVE", 4)) /* 主头必须声明标准小端 RIFF/WAVE。 */
        goto malformed; /* 截断或其他容器不能交给模型。 */
    container_end = (uint64_t)little_endian(header + 4, 4) + 8; /* RIFF 长度字段不包含最初八字节。 */
    if (container_end != (uint64_t)file_length) /* 声明长度与磁盘长度必须一致。 */
        goto malformed; /* 避免处理未写完或有尾部垃圾的录音。 */

    while (0 <= (start = ftell(input)) && (uint64_t)start < container_end) { /* 循环处理所有 RIFF 子块。 */
        if (++chunks>4096) goto malformed; /* 限制异常文件中的元数据块数。 */
        if (container_end - (uint64_t)start < 8 || 8 != fread(header, 1, 8, input)) /* 每个块至少有名称和长度。 */
            goto malformed; /* 文件尾部不能剩下半个块头。 */
        length = little_endian(header + 4, 4); /* 读取子块的原始有效字节数。 */
        next = (uint64_t)start + 8 + length + (length & 1u); /* RIFF 奇数字节块后有一字节对齐填充。 */
        if (next > container_end) /* 块边界不得越过已验证的文件末尾。 */
            goto malformed; /* 拒绝有损或恶意构造的长度。 */
        if (!memcmp(header, "fmt ", 4)) { /* 检查模型所需的 PCM 格式。 */
            if (format_seen || length < sizeof(header) || sizeof(header) != fread(header, 1, sizeof(header), input) ||
                1 != little_endian(header, 2) || 1 != little_endian(header + 2, 2) ||
                ANALYSIS_RATE != little_endian(header + 4, 4) || 2 * ANALYSIS_RATE != little_endian(header + 8, 4) ||
                2 != little_endian(header + 12, 2) || 16 != little_endian(header + 14, 2)) /* 核对 PCM、单声道、采样率和帧宽。 */
                goto malformed; /* 其他格式由用户先转成项目标准 WAV。 */
            format_seen = 1; /* 记住格式已核对，防止重复 fmt。 */
        } else if (!memcmp(header, "data", 4)) { /* 记录 PCM 位置，等读取完块结构再加载。 */
            if (data_start || !length || (length & 1u)) /* PCM16 必须是完整的两字节样本。 */
                goto malformed; /* 空、重复或奇数字节的 data 块视为错误。 */
            data_start = start + 8; /* 保存 PCM 数据开始的位置。 */
            data_length = length; /* 记录数据块大小以检查内存边界。 */
        }
        if (0 != fseek(input, (long)next, SEEK_SET)) /* 跳过扩展字段、填充或未知的元数据块。 */
            return -1; /* 下个块位置无法定位时停止读取。 */
    }
    if (0 > start) /* 在文件位置查询出错时保留 errno。 */
        return -1; /* 未完成整个文件的结构检查。 */
    if (!format_seen || !data_start) /* 两个必需块都必须出现。 */
        goto malformed; /* 不能从只有头部的文件提取语音。 */
    *offset=data_start; /* 供回放或按窗读取定位。 */
    *bytes=data_length; /* 只计算真正的 PCM，元数据不计入时长。 */
    return 0; /* 调用者可以在保留的描述符上读取声音。 */
malformed:
    if (!ferror(input)) errno=EINVAL; /* 与系统读取故障区分。 */
    return -1; /* 不使用未经验证的范围。 */
}
