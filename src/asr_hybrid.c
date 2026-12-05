#include "asr_hybrid.h" /* 录后中文识别的板端混合推理。 */
#include "asr_features.h" /* 使用与所选 SenseVoice 权重相同的前处理。 */
#include "voice_npu.h" /* 最后一个真实 CTC 投影由硬件执行。 */
#include "analysis_core.h" /* 复用 JSON 转义实现。 */
#include <onnxruntime_c_api.h> /* INT8 编码器调用本机 ORT。 */
#include <math.h> /* 校验得分与归一化参数。 */
#include <stdlib.h> /* 词表、张量和特征缓冲。 */
#include <string.h> /* 解析透明的元数据和 UTF-8 词表。 */
#define CTC_VOCAB 25055 /* 与已验证 SenseVoice-Small 词表一致。 */
struct asr_hybrid {
    const OrtApi *api; /* ORT 的公共 C 接口。 */
    OrtEnv *env; /* CPU 编码器运行环境。 */
    OrtSession *session; /* 已移除 CTC 投影的 INT8 图。 */
    OrtMemoryInfo *memory; /* 输入张量位于主存。 */
    struct voice_npu *npu; /* FP16 CTC 层运行在真实设备。 */
    struct voice_npu *encoder; /* 可选的最后一个编码块，两层训练矩阵及 ReLU 在 A733 上执行。 */
    float ffn_gain[512],ffn_bias[512],end_gain[512],end_bias[512]; /* 与当前编码权重同源的两组层归一化参数。 */
    struct asr_features *features; /* 连续短句复用前处理。 */
    char *tokens[CTC_VOCAB]; /* 下标与 CTC 类别一一对应。 */
    float mean[560],scale[560]; /* 直接读取权重中的负均值和标准差倒数。 */
    int32_t language,itn; /* 模型提示向量的下标。 */
};
static int check(const OrtApi *api,OrtStatus *status)
{
    if (!status) return 0; /* 空状态表示成功。 */
    fprintf(stderr,"ASR 编码器：%s\n",api->GetErrorMessage(status)); /* 明确区分编码器与加速层错误。 */
    api->ReleaseStatus(status); /* 释放 ORT 错误对象。 */
    return -1; /* 本次推理终止。 */
}
static int read_tokens(struct asr_hybrid *s,const char *path)
{
    FILE *f=fopen(path,"r"); /* 读取与原 M4 使用的同一份词表。 */
    char *line=NULL; /* getline 支持多字节中文标记。 */
    size_t cap=0,count=0; /* 行容量与已加载条目。 */
    if (!f) return -1; /* 无法解释 CTC 类别。 */
    while (getline(&line,&cap,f)>=0) { /* 解析每个符号及其编号。 */
        char *last=strrchr(line,' '),*end=NULL; /* 从最后一个空格区分词与序号。 */
        if (!last) break; /* 拒绝非法词表行。 */
        long id=strtol(last+1,&end,10); /* 核验十进制编号。 */
        if (end==last+1 || (*end && *end!='\n' && *end!='\r') || id<0 || id>=CTC_VOCAB || s->tokens[id]) break; /* 避免覆盖及越界。 */
        *last=0; /* 仅保留符号。 */
        s->tokens[id]=strdup(line); /* 词表在整个识别阶段常驻。 */
        if (!s->tokens[id]) break; /* 内存不足。 */
        count++; /* 记录成功行。 */
    }
    int ok=feof(f) && !ferror(f) && count==CTC_VOCAB; /* 确保最后一行也已解析。 */
    free(line); /* 释放 getline 缓冲。 */
    fclose(f); /* 文件不需长期打开。 */
    return ok?0:-1; /* 拒绝不匹配的词表。 */
}
static int metadata(struct asr_hybrid *s,OrtModelMetadata *meta,OrtAllocator *a,const char *key,float *values,int count)
{
    char *str=NULL,*p,*end=NULL; /* ORT 分配的模型元数据。 */
    int rc=-1; /* 必须恰好取得期望数量。 */
    if (check(s->api,s->api->ModelMetadataLookupCustomMetadataMap(meta,a,key,&str)) || !str) return -1; /* 必需字段无法读取。 */
    p=str; /* 开始解析浮点数。 */
    for (int i=0;i<count;i++) { /* CMVN 为 560 个值，语言和 ITN 为一个。 */
        values[i]=strtof(p,&end); /* 与训练模型一致地使用单精度。 */
        if (end==p || !isfinite(values[i])) goto done; /* 不使用无效元数据。 */
        if (i+1<count && *end!=',') goto done; /* 项之间须以逗号隔开。 */
        p=end+(*end==','); /* 指向下一项。 */
    }
    rc=(*p==0)?0:-1; /* 拒绝维度较大的另一版配置。 */
done:
    a->Free(a,str); /* 用产生字符串的分配器释放。 */
    return rc; /* 上层统一清理。 */
}
void asr_hybrid_close(struct asr_hybrid *s)
{
    if (!s) return; /* 支持初始化失败。 */
    voice_npu_close(s->npu); /* 释放硬件图。 */
    voice_npu_close(s->encoder); /* 回收编码器自己的硬件图。 */
    asr_features_close(s->features); /* 释放 FFT 计划。 */
    for (int i=0;i<CTC_VOCAB;i++) free(s->tokens[i]); /* 释放已读取的所有词。 */
    if (s->memory) s->api->ReleaseMemoryInfo(s->memory); /* 回收输入张量区域描述。 */
    if (s->session) s->api->ReleaseSession(s->session); /* 释放 CPU 编码器权重。 */
    if (s->env) s->api->ReleaseEnv(s->env); /* 最后释放 ORT 环境。 */
    free(s); /* 回收模型结构。 */
}
struct asr_hybrid *asr_hybrid_open(const char *prefix,const char *head,const char *tokens,const char *language)
{
    struct asr_hybrid *s=calloc(1,sizeof(*s)); /* 所有未初始化句柄均可识别。 */
    OrtSessionOptions *opt=NULL; /* 单线程设置限制内存峰值。 */
    OrtModelMetadata *meta=NULL; /* 前处理参数来自模型自身。 */
    OrtAllocator *alloc=NULL; /* 由运行库持有。 */
    float lang=0,itn=0; /* 先读取元数据再转换成离散下标。 */
    char langkey[32]; /* 获取所选语言的对应模型标签。 */
    if (!s) return NULL; /* 内存不足。 */
    s->api=OrtGetApiBase()->GetApi(ORT_API_VERSION); /* 核验编译时接口版本。 */
    if (!s->api || !prefix || !head || !tokens || !language || snprintf(langkey,sizeof(langkey),"lang_%s",language)>=(int)sizeof(langkey)) goto fail; /* 配置要完整。 */
    if (check(s->api,s->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING,"sensevoice", &s->env)) ||
        check(s->api,s->api->CreateSessionOptions(&opt)) || check(s->api,s->api->SetIntraOpNumThreads(opt,1)) ||
        check(s->api,s->api->SetInterOpNumThreads(opt,1)) || check(s->api,s->api->DisableCpuMemArena(opt)) ||
        check(s->api,s->api->CreateSession(s->env,prefix,opt,&s->session)) ||
        check(s->api,s->api->CreateCpuMemoryInfo(OrtArenaAllocator,OrtMemTypeDefault,&s->memory)) ||
        check(s->api,s->api->GetAllocatorWithDefaultOptions(&alloc)) ||
        check(s->api,s->api->SessionGetModelMetadata(s->session,&meta))) goto fail; /* 每个 API 错误均反馈。 */
    if (metadata(s,meta,alloc,"neg_mean",s->mean,560) || metadata(s,meta,alloc,"inv_stddev",s->scale,560) ||
        metadata(s,meta,alloc,langkey,&lang,1) || metadata(s,meta,alloc,"with_itn",&itn,1) || read_tokens(s,tokens)) goto fail; /* 确认词表、语言和前处理匹配。 */
    s->language=(int32_t)lang; /* 普通话权重的中文标签。 */
    s->itn=(int32_t)itn; /* 保持原 CPU 后端的文字规整模式。 */
    const char *encoder=getenv("SMARTGLASS_ASR_ENCODER"); /* 用已安装的实际前馈模型切换截断位置。 */
    if (encoder) { /* 只有与提前截断的前缀匹配才能开启。 */
        if (metadata(s,meta,alloc,"sg_ffn_gain",s->ffn_gain,512) || metadata(s,meta,alloc,"sg_ffn_bias",s->ffn_bias,512) ||
            metadata(s,meta,alloc,"sg_final_gain",s->end_gain,512) || metadata(s,meta,alloc,"sg_final_bias",s->end_bias,512)) goto fail; /* 拒绝缺少模型参数的组合。 */
        s->encoder=voice_npu_open(encoder,512,512); /* 加载最后编码块的两个稠密层。 */
        if (!s->encoder) goto fail; /* 不使用错误编码结果。 */
    }
    s->features=asr_features_open(); /* 创建单句特征前处理。 */
    s->npu=voice_npu_open(head,512,CTC_VOCAB); /* 加载训练得到的 512 到词表的真实投影。 */
    if (!s->features || !s->npu) goto fail; /* 不把硬件失败隐藏为 CPU 推理。 */
    s->api->ReleaseModelMetadata(meta); /* 元数据已复制。 */
    s->api->ReleaseSessionOptions(opt); /* 配置已被会话读取。 */
    return s; /* 混合后端就绪。 */
fail:
    if (meta) s->api->ReleaseModelMetadata(meta); /* 释放局部模型资料。 */
    if (opt) s->api->ReleaseSessionOptions(opt); /* 释放已创建的参数。 */
    asr_hybrid_close(s); /* 逆序回收其他资源。 */
    return NULL; /* 拒绝不完整的混合部署。 */
}

static void normalize(const float input[512],const float gain[512],const float bias[512],float output[512])
{
    double sum=0,variance=0; /* 仅对每个时间步的 512 个通道计算统计量。 */
    for (int i=0;i<512;i++) sum+=input[i]; /* 计算当前时间步的均值。 */
    double mean=sum/512; /* 批次与时间轴互不影响。 */
    for (int i=0;i<512;i++) variance+=(input[i]-mean)*(input[i]-mean); /* 模型采用总体方差。 */
    double inv=1.0/sqrt(variance/512+1e-5); /* 导出工具核验了模型中的 epsilon。 */
    for (int i=0;i<512;i++) output[i]=(float)((input[i]-mean)*inv)*gain[i]+bias[i]; /* 还原训练得到的缩放与偏置。 */
}

static int decode(struct asr_hybrid *s,const float *hidden,size_t frames,FILE *out)
{
    float *scores=malloc(CTC_VOCAB*sizeof(float)); /* 重用一帧词表分数，避免整句巨大输出。 */
    size_t used=0,cap=256; /* UTF-8 最终正文按需增长。 */
    char *text=calloc(cap,1); /* 空语音也可以输出合法空字符串。 */
    int previous=-1,ret=-1; /* CTC 重复折叠与实际执行结果。 */
    if (!scores || !text) goto done; /* 无法装下这一帧。 */
    for (size_t frame=0;frame<frames;frame++) { /* 每个真实编码时间步实际送入 A733。 */
        const float *frame_input=hidden+512*frame; /* 时间步的 CPU 前缀输出。 */
        float normalized[512],feed[512],joined[512]; /* 固定大小的单帧工作区。 */
        if (s->encoder) { /* 仅较早切分的前缀需要最后一个编码块。 */
            normalize(frame_input,s->ffn_gain,s->ffn_bias,normalized); /* 前馈网络使用 pre-norm。 */
            if (voice_npu_run(s->encoder,normalized,feed)) goto done; /* 两个编码层和中间激活实际运行于 NPU。 */
            for (int i=0;i<512;i++) joined[i]=frame_input[i]+feed[i]; /* 恢复残差连接。 */
            normalize(joined,s->end_gain,s->end_bias,normalized); /* 编码器最终层归一化。 */
            frame_input=normalized; /* 把当前编码结果传给 CTC。 */
        }
        if (voice_npu_run(s->npu,frame_input,scores)) goto done; /* 输出层实际返回词表分数。 */
        int best=0; /* 确定该帧分数最高的词。 */
        for (int i=1;i<CTC_VOCAB;i++) if (scores[i]>scores[best]) best=i; /* 贪心解码与 CPU 参照相同。 */
        int repeat=best==previous; /* 先保存重复关系。 */
        previous=best; /* 空白也会结束连续的相同词。 */
        if (repeat || best==0) continue; /* 折叠重复并略过 blank。 */
        const char *word=s->tokens[best]; /* 获取对应的 UTF-8 字词。 */
        if (!strncmp(word,"<|",2) || !strcmp(word,"<s>") || !strcmp(word,"</s>")) continue; /* 将语言、情绪等控制标签排除在正文外。 */
        int space=!strncmp(word,"▁",3); /* SentencePiece 英文词边界。 */
        if (space) word+=3; /* 用实际空格展示，不显示词表前缀。 */
        size_t n=strlen(word); /* 需要追加的 UTF-8 字节数。 */
        if (used+n+2>cap) { /* 动态扩充短句正文。 */
            cap=(used+n+2)*2; /* 保证当前词和结尾都可存下。 */
            char *larger=realloc(text,cap); /* 失败时旧指针仍有效。 */
            if (!larger) goto done; /* 不输出部分句子。 */
            text=larger; /* 使用扩充后的正文。 */
        }
        if (space && used && text[used-1]!=' ') text[used++]=' '; /* 保留英文词间空格。 */
        memcpy(text+used,word,n); /* 追加实际词条。 */
        used+=n; /* 下一词从其后写入。 */
        text[used]=0; /* 保持为有效字符串。 */
    }
    ret=analysis_json_string(out,text); /* 复用 JSON 特殊字符处理。 */
done:
    free(text); /* 段结束后归还正文。 */
    free(scores); /* 释放单帧 logits。 */
    return ret; /* 只有完整执行才成功。 */
}
int asr_hybrid_text(struct asr_hybrid *s,const float *audio,int samples,FILE *out)
{
    float *x=NULL,*hidden=NULL; /* 特征由本函数持有，输出由 ORT 持有。 */
    int frames=0,ret=-1; /* 确认张量、硬件与正文都成功。 */
    OrtValue *input[4]={NULL},*result=NULL; /* 四个标准 SenseVoice 输入。 */
    OrtTensorTypeAndShapeInfo *info=NULL; /* 校验真实编码器输出。 */
    const char *names[]={"x","x_length","language","text_norm"},*outputs[]={s->encoder?"/encoder/tp_encoders.19/Add_output_0":"/encoder/tp_norm/Add_1_output_0"}; /* 与转换前缀使用同一个切点。 */
    if (asr_features_run(s->features,audio,samples,s->mean,s->scale,&x,&frames)) return -1; /* 前处理故障。 */
    int32_t length=frames; /* ONNX 输入要求 32 位帧数。 */
    int64_t shape[]={1,frames,560},one[]={1},dims[3]={0}; /* 录音采用一个批次。 */
    int32_t *values[]={&length,&s->language,&s->itn}; /* 长度和提示采用同一张量类型。 */
    if (check(s->api,s->api->CreateTensorWithDataAsOrtValue(s->memory,x,(size_t)frames*560*sizeof(float),shape,3,ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&input[0]))) goto done; /* 创建特征张量。 */
    for (int i=0;i<3;i++) { /* 逐个建立标量提示。 */
        if (check(s->api,s->api->CreateTensorWithDataAsOrtValue(s->memory,values[i],sizeof(int32_t),one,1,ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32,&input[i+1]))) goto done; /* 失败时按已取得数量释放。 */
    }
    size_t nd=0; /* 必须是批次、时间、隐状态三维。 */
    if (check(s->api,s->api->Run(s->session,NULL,names,(const OrtValue *const *)input,4,outputs,1,&result)) ||
        check(s->api,s->api->GetTensorTypeAndShape(result,&info)) || check(s->api,s->api->GetDimensionsCount(info,&nd)) || nd!=3 ||
        check(s->api,s->api->GetDimensions(info,dims,3)) || dims[0]!=1 || dims[2]!=512 || dims[1]<=0 || dims[1]>frames+8 ||
        check(s->api,s->api->GetTensorMutableData(result,(void **)&hidden))) goto done; /* 排除错误模型或形状。 */
    ret=decode(s,hidden,(size_t)dims[1],out); /* 按已验证的配置执行编码末层及 CTC 输出。 */
done:
    if (info) s->api->ReleaseTensorTypeAndShapeInfo(info); /* 释放输出形状资料。 */
    if (result) s->api->ReleaseValue(result); /* 释放隐状态。 */
    for (int i=0;i<4;i++) if (input[i]) s->api->ReleaseValue(input[i]); /* 归还各个已建立的张量。 */
    free(x); /* 最后释放被输入引用的 PCM 特征。 */
    return ret; /* 上层据此决定是否发布。 */
}
