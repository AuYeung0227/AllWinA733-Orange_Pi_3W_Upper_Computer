#ifndef ASR_HYBRID_H
#define ASR_HYBRID_H
#include <stdio.h> /* JSON 文本由既有分析程序管理。 */
struct asr_hybrid;
/* 作用  按部署配置建立分图转写会话。
 * 输入  编码前缀、可选硬件词表、文本词表、语言以及后端环境配置。
 * 输出  返回会话句柄，模型或配置无效返回 NULL。 */
struct asr_hybrid *asr_hybrid_open(const char *prefix,const char *head,const char *tokens,const char *language); /* 初始化板端量化编码器、词表和硬件 CTC。 */
/* 作用  完成一句音频的特征提取、编码与转写。
 * 输入  分图会话、浮点音频、采样数和输出流。
 * 输出  写入该句文字，成功返回 0，失败返回 -1。 */
int asr_hybrid_text(struct asr_hybrid *model,const float *audio,int samples,FILE *out); /* 在真实 NPU 上计算 CTC 分数，写入一条 JSON 字符串。 */
/* 作用  释放分图转写的模型、词表及工作区。
 * 输入  待关闭的转写会话 model，可为空。
 * 输出  无返回值，已获得的资源均由此回收。 */
void asr_hybrid_close(struct asr_hybrid *model); /* 回收此阶段全部模型资源。 */
#endif
