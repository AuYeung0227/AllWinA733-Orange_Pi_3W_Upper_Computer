#ifndef VOICE_NPU_H
#define VOICE_NPU_H
#include <stddef.h> /* 浮点输入和输出的元素数。 */
struct voice_npu;
/* 作用  装载 VIPLite 插件并通过其接口打开模型。
 * 输入  NBG 路径及输入输出元素数。
 * 输出  成功返回模块句柄，由调用者关闭，失败返回 NULL。 */
struct voice_npu *voice_npu_open(const char *nb,size_t input,size_t output); /* 动态加载已经过板测的 VIPLite 后端。 */
/* 作用  通过已绑定的插件执行一次推理。
 * 输入  模块句柄、输入和输出数组。
 * 输出  返回后端运行状态，无有效句柄或缓冲返回 -1。 */
int voice_npu_run(struct voice_npu *n,const float *in,float *out); /* 实际执行一次 NPU 网络。 */
/* 作用  释放动态加载的 NPU 后端与模型实例。
 * 输入  NPU 实例，可为空。
 * 输出  关闭实例及动态库，无返回值。 */
void voice_npu_close(struct voice_npu *n); /* 释放模型和共享库。 */
#endif
