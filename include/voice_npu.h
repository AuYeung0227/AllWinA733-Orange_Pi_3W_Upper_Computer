#ifndef VOICE_NPU_H
#define VOICE_NPU_H
#include <stddef.h> /* 浮点输入和输出的元素数。 */
struct voice_npu;
struct voice_npu *voice_npu_open(const char *nb,size_t input,size_t output); /* 动态加载已经过板测的 VIPLite 后端。 */
int voice_npu_run(struct voice_npu *n,const float *in,float *out); /* 实际执行一次 NPU 网络。 */
void voice_npu_close(struct voice_npu *n); /* 释放模型和共享库。 */
#endif
