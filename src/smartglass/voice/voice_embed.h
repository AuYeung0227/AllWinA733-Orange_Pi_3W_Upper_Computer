#ifndef VOICE_EMBED_H
#define VOICE_EMBED_H
#include <stddef.h> /* 以样本数传入已解码音频。 */
#define VOICE_DIM 192 /* B3 和 B6 中文权重输出 192 维向量。 */
#define VOICE_WINDOW 51200 /* 导出模型的 3.2 秒 16 kHz 单声道输入。 */
struct voice_embed;
struct voice_embed *voice_embed_open(const char *model); /* 一个阶段只加载一次选中的声纹模型。 */
int voice_embed_run(struct voice_embed *e,const float *audio,size_t n,float *out); /* 计算并归一化一个语音窗。 */
void voice_embed_close(struct voice_embed *e); /* 回收 ORT 会话和临时输入。 */
#endif
