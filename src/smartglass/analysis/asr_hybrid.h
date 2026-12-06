#ifndef ASR_HYBRID_H
#define ASR_HYBRID_H
#include <stdio.h> /* JSON 文本由既有分析程序管理。 */
struct asr_hybrid;
struct asr_hybrid *asr_hybrid_open(const char *prefix,const char *head,const char *tokens,const char *language); /* 初始化板端量化编码器、词表和硬件 CTC。 */
int asr_hybrid_text(struct asr_hybrid *model,const float *audio,int samples,FILE *out); /* 在真实 NPU 上计算 CTC 分数，写入一条 JSON 字符串。 */
void asr_hybrid_close(struct asr_hybrid *model); /* 回收此阶段全部模型资源。 */
#endif
