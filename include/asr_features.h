#ifndef ASR_FEATURES_H
#define ASR_FEATURES_H
struct asr_features;
struct asr_features *asr_features_open(void); /* 预计算 16 kHz、80 滤波器的窗和频率权重。 */
int asr_features_run(struct asr_features *f,const float *audio,int n,const float *mean,const float *scale,float **out,int *frames); /* 生成和原模型一致的 7×80 叠帧。 */
void asr_features_close(struct asr_features *f); /* 释放 FFT 计算计划。 */
#endif
