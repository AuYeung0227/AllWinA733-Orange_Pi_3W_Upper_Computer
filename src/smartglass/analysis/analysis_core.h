#ifndef ANALYSIS_CORE_H
#define ANALYSIS_CORE_H

#include <stddef.h> /* 数组长度使用 size_t。 */
#include <stdint.h> /* 样本位置使用定宽整数。 */
#include <stdio.h> /* 读取 WAV 和写出 JSON 共用标准文件流。 */

#define ANALYSIS_RATE 16000 /* 录音和模型都使用 16 kHz。 */
#define ANALYSIS_MAX_SECONDS 300 /* 首版每个任务最多处理五分钟录音。 */
#define ANALYSIS_MIN_SAMPLES (ANALYSIS_RATE / 4) /* 单个语音片段最短 250 ms。 */
#define ANALYSIS_CHUNK_SAMPLES (10 * ANALYSIS_RATE) /* 一次解码不超过十秒。 */
#define ANALYSIS_MAX_SPANS (ANALYSIS_MAX_SECONDS * 4) /* 用最短片段推导语音数组容量。 */
#define ANALYSIS_MAX_TURNS 4096 /* 限制说话人时间段数组的内存。 */
#define ANALYSIS_MAX_SPEAKERS 64 /* 首版限制单次录音的匿名说话人编号。 */

struct analysis_span {
    int32_t begin; /* 包含起点在内的原始样本位置。 */
    int32_t end; /* 不包含终点在内的原始样本位置。 */
};

struct analysis_turn {
    struct analysis_span time; /* 说话人模型给出的时间范围。 */
    int speaker; /* 单次录音内的匿名说话人编号。 */
};

/* 作用  按窗口读取指定的 PCM 数据。
 * 输入  输入流、数据起始字节 offset 和字节数 bytes。
 * 输出  成功返回 0 并填入 audio、count，音频由调用者释放。失败返回 -1。 */
int analysis_read_window(FILE *file,long offset,uint32_t bytes,float **audio,int32_t *count); /* 仅读取已校验录音的一个有限窗口。 */
/* 作用  把完整录音读成模型使用的浮点采样。
 * 输入  已打开的 WAV 流 input，接收音频和长度的地址。
 * 输出  成功返回 0，audio 交给调用者释放，count 为采样数。失败返回 -1。 */
int analysis_read_wav(FILE *input, float **audio, int32_t *count); /* 严格读取 WAV，成功时调用者释放音频。 */
/* 作用  把有效语音区间裁剪并切成可解码的短段。
 * 输入  区间数组、容量、已用数量、起止采样位置和音频上限。
 * 输出  更新 spans 和 count，返回 0，容量不足等错误返回 -1。 */
int analysis_append_spans(struct analysis_span *spans, size_t capacity, size_t *count,
                          int64_t begin, int64_t end, int32_t limit); /* 裁剪模型区间并按解码长度分段。 */
/* 作用  按发言区间覆盖程度给语音段分配匿名说话人。
 * 输入  目标 span、各人发言区间 turns 及其数量。
 * 输出  返回匿名编号，证据不足返回 -1。 */
int analysis_speaker(const struct analysis_span *span, const struct analysis_turn *turns, size_t count); /* 给单条转写匹配匿名编号，证据不足返回 -1。 */
/* 作用  把 UTF-8 文本转义为合法的 JSON 字符串。
 * 输入  输出流 out 和待写文本 value。
 * 输出  写入带引号的字符串，成功返回 0，写失败返回 -1。 */
int analysis_json_string(FILE *out, const char *value); /* 将 UTF-8 文本写为一个 JSON 字符串。 */

#endif
