#include "voice_embed.h" /* 固定窗口和向量长度。 */
#include "voice_npu.h" /* 选用硬件时将真实末端投影交给 A733。 */
#include "voice_gallery.h" /* 核对基准声纹权重，防止误用另一版模板空间。 */
#include <onnxruntime_c_api.h> /* 使用官方 ONNX Runtime 公共 C API。 */
#include <math.h> /* 检查结果并执行长度归一化。 */
#include <stdio.h> /* 输出运行时的具体错误。 */
#include <stdlib.h> /* 为每个阶段分配一个会话上下文。 */
#include <string.h> /* 填充短语音窗。 */

struct voice_embed {
    const OrtApi *api; /* 与板端运行库协商取得的函数表。 */
    OrtEnv *env; /* ORT 日志及基础环境。 */
    struct voice_npu *npu; /* 仅在配置了经过验证的 B6 分图时使用。 */
    OrtSession *session; /* 已选 B3 或 B6 的模型会话。 */
    OrtMemoryInfo *memory; /* 说明张量位于板上 CPU 内存。 */
    float window[VOICE_WINDOW]; /* 短窗零填充，避免读取边界外的 PCM。 */
};
/* 作用  统一处理 ONNX Runtime 的状态对象。
 * 输入  API 表及一次调用返回的状态指针。
 * 输出  成功返回 0，出错时报告并释放状态对象后返回 -1。 */
static int check(const OrtApi *api,OrtStatus *error)
{
    if (!error) return 0; /* ORT 以空指针表示成功。 */
    fprintf(stderr,"声纹推理：%s\n",api->GetErrorMessage(error)); /* 错误来自运行时。 */
    api->ReleaseStatus(error); /* 每个错误对象只释放一次。 */
    return -1; /* 转换为应用返回码。 */
}
/* 作用  释放声纹推理会话及运行库资源。
 * 输入  声纹编码器指针，可为空。
 * 输出  释放编码器，无返回值。 */
void voice_embed_close(struct voice_embed *e)
{
    if (!e) return; /* 支持初始化中途失败。 */
    voice_npu_close(e->npu); /* 首先卸载可选硬件投影。 */
    if (e->memory) e->api->ReleaseMemoryInfo(e->memory); /* 回收内存描述。 */
    if (e->session) e->api->ReleaseSession(e->session); /* 释放权重与中间缓冲。 */
    if (e->env) e->api->ReleaseEnv(e->env); /* 最后释放运行环境。 */
    free(e); /* 回收固定的音频窗。 */
}
/* 作用  准备声纹编码器及配置的推理后端。
 * 输入  声纹模型路径。
 * 输出  成功返回编码器，由调用者关闭，失败返回 NULL。 */
struct voice_embed *voice_embed_open(const char *path)
{
    struct voice_embed *e=calloc(1,sizeof(*e)); /* 使各个释放分支均有明确状态。 */
    OrtSessionOptions *opt=NULL; /* 创建模型时使用的临时参数。 */
    if (!e) return NULL; /* 板上内存不足。 */
    const char *prefix=getenv("SMARTGLASS_VOICE_PREFIX"),*head=getenv("SMARTGLASS_VOICE_HEAD"); /* 成对配置 CPU 编码器和 NPU 投影。 */
    if (prefix || head) { /* 仅对本次实测的中文 B6 权重启用。 */
        char sha[65]; /* 原始模型定义声纹库的版本。 */
        if (!prefix || !head || voice_digest(path,sha) || strcmp(sha,"91cd2d59955ae172b70bd766b351a81d16a501a8def3c5970078ffed20f6b0a8")) goto fail; /* 不把其他权重的模板混入。 */
        e->npu=voice_npu_open(head,4032,VOICE_DIM); /* 开启真实训练投影。 */
        if (!e->npu) goto fail; /* 指定 NPU 后，失败必须可见。 */
        path=prefix; /* CPU 只计算进入最后投影之前的 4032 维表征。 */
    }
    e->api=OrtGetApiBase()->GetApi(ORT_API_VERSION); /* 校验编译头文件与运行库兼容。 */
    if (!e->api) goto fail; /* 版本不符时不能调用函数表。 */
    if (check(e->api,e->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING,"voiceprint",&e->env)) ||
        check(e->api,e->api->CreateSessionOptions(&opt)) ||
        check(e->api,e->api->SetIntraOpNumThreads(opt,1)) ||
        check(e->api,e->api->SetInterOpNumThreads(opt,1)) ||
        check(e->api,e->api->DisableCpuMemArena(opt)) ||
        check(e->api,e->api->CreateSession(e->env,path,opt,&e->session)) ||
        check(e->api,e->api->CreateCpuMemoryInfo(OrtArenaAllocator,OrtMemTypeDefault,&e->memory))) goto fail; /* 逐项检查，将内存留给收音和界面。 */
    e->api->ReleaseSessionOptions(opt); /* 会话已读取参数。 */
    return e; /* 供本次登记或整段分析使用。 */
fail:
    if (opt) e->api->ReleaseSessionOptions(opt); /* 清理创建到一半的配置。 */
    voice_embed_close(e); /* 释放实际取得的对象。 */
    return NULL; /* 不输出未初始化的向量。 */
}
/* 作用  从一段音频提取声纹向量。
 * 输入  编码器、浮点采样、样本数及向量输出缓冲。
 * 输出  成功写入向量返回 0，推理或输入错误返回 -1。 */
int voice_embed_run(struct voice_embed *e,const float *audio,size_t n,float *out)
{
    const int64_t shape[]={1,VOICE_WINDOW}; /* 导出的输入有批次和时间两维。 */
    const char *inputs[]={"waveform"},*outputs[]={e && e->npu?"/bn/BatchNormalization_output_0":"embedding"}; /* 两条路线的实际输出结点。 */
    OrtValue *in=NULL,*result=NULL; /* 输入和输出分别释放。 */
    OrtTensorTypeAndShapeInfo *info=NULL; /* 读回实际元素数。 */
    float *data=NULL; /* 在输出对象释放之前有效。 */
    size_t count=0; /* 防止模型版本错误造成越界。 */
    double sum=0; /* 用较高精度累计向量范数。 */
    int ret=-1; /* 必须完成所有数值检查才返回成功。 */
    if (!e || !audio || !out || !n || n>VOICE_WINDOW) return -1; /* 明确只接收单个有效窗。 */
    memcpy(e->window,audio,n*sizeof(float)); /* 正常输入是归一化单声道 PCM。 */
    memset(e->window+n,0,(VOICE_WINDOW-n)*sizeof(float)); /* 短句在右侧补静音。 */
    if (check(e->api,e->api->CreateTensorWithDataAsOrtValue(e->memory,e->window,sizeof(e->window),shape,2,
                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&in)) ||
        check(e->api,e->api->Run(e->session,NULL,inputs,(const OrtValue *const *)&in,1,outputs,1,&result)) ||
        check(e->api,e->api->GetTensorTypeAndShape(result,&info)) ||
        check(e->api,e->api->GetTensorShapeElementCount(info,&count)) || count!=(e->npu?4032U:VOICE_DIM) ||
        check(e->api,e->api->GetTensorMutableData(result,(void **)&data))) goto done; /* 核验维数后访问结果。 */
    float projected[VOICE_DIM]; /* 可选的硬件输出，同样需要归一化。 */
    if (e->npu) { /* CPU 编码结果尚未变成最终声纹。 */
        if (voice_npu_run(e->npu,data,projected)) goto done; /* 必须收到本次硬件真实结果。 */
        data=projected; /* 后续归一化使用 NPU 的 192 维输出。 */
        count=VOICE_DIM; /* 不再按编码器宽度访问。 */
    }
    for (size_t i=0;i<count;i++) sum+=(double)data[i]*data[i]; /* 计算平方和。 */
    if (!isfinite(sum) || sum<1e-12) goto done; /* 退化向量不能登记。 */
    for (size_t i=0;i<count;i++) out[i]=(float)(data[i]/sqrt(sum)); /* 余弦比对使用单位向量。 */
    ret=0; /* 完成本次固定窗推理。 */
done:
    if (info) e->api->ReleaseTensorTypeAndShapeInfo(info); /* 先释放形状描述。 */
    if (result) e->api->ReleaseValue(result); /* 回收推理输出。 */
    if (in) e->api->ReleaseValue(in); /* 释放引用本机数组的输入张量。 */
    return ret; /* 调用者不会使用失败结果。 */
}
