#ifndef VOICE_EMBED_H
#define VOICE_EMBED_H
#include <stddef.h> /* 以样本数传入已解码音频。 */
#define VOICE_DIM 192 /* B3 和 B6 中文权重输出 192 维向量。 */
#define VOICE_WINDOW 51200 /* 导出模型的 3.2 秒 16 kHz 单声道输入。 */
struct voice_embed;
/* 作用  准备声纹编码器及配置的推理后端。
 * 输入  声纹模型路径。
 * 输出  成功返回编码器，由调用者关闭，失败返回 NULL。 */
struct voice_embed *voice_embed_open(const char *model); /* 一个阶段只加载一次选中的声纹模型。 */
/* 作用  从一段音频提取声纹向量。
 * 输入  编码器、浮点采样、样本数及向量输出缓冲。
 * 输出  成功写入向量返回 0，推理或输入错误返回 -1。 */
int voice_embed_run(struct voice_embed *e,const float *audio,size_t n,float *out); /* 计算并归一化一个语音窗。 */
/* 作用  释放声纹推理会话及运行库资源。
 * 输入  声纹编码器指针，可为空。
 * 输出  释放编码器，无返回值。 */
void voice_embed_close(struct voice_embed *e); /* 回收 ORT 会话和临时输入。 */
#endif
