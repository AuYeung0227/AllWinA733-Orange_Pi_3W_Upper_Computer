#ifndef ASR_FEATURES_H
#define ASR_FEATURES_H
struct asr_features;
/* 作用  准备可在多句间复用的音频特征提取器。
 * 输入  无参数。
 * 输出  返回包含滤波器和 FFT 计划的句柄，失败返回 NULL。 */
struct asr_features *asr_features_open(void); /* 预计算 16 kHz、80 滤波器的窗和频率权重。 */
/* 作用  将一个语音片段转成 SenseVoice 编码器特征。
 * 输入  提取器、浮点样本及个数、模型均值和缩放系数。
 * 输出  成功返回 0，out 为需释放的特征矩阵，frames 为帧数。失败返回 -1。 */
int asr_features_run(struct asr_features *f,const float *audio,int n,const float *mean,const float *scale,float **out,int *frames); /* 生成和原模型一致的 7×80 叠帧。 */
/* 作用  释放特征计算的 FFT 计划和工作内存。
 * 输入  提取器句柄 f，可为空。
 * 输出  无返回值，释放后不再使用句柄。 */
void asr_features_close(struct asr_features *f); /* 释放 FFT 计算计划。 */
#endif
