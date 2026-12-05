#ifndef ANALYSIS_MODELS_H
#define ANALYSIS_MODELS_H

#include "analysis_core.h" /* 模型使用同一组输入采样率和片段边界。 */
#include <signal.h> /* Ctrl+C 通过简单标志通知分析步骤。 */

struct analysis_options {
    const char *sensevoice; /* 本地 SenseVoice INT8 模型。 */
    const char *tokens; /* SenseVoice 对应的词表。 */
    const char *vad; /* 确定语音边界的 Silero 模型。 */
    const char *segmentation; /* 确定各说话人时间段的 Pyannote 模型。 */
    const char *embedding; /* 用于同一录音内聚类的 CAM++ 模型。 */
    const char *language; /* 传给 SenseVoice 的语言参数。 */
    int threads; /* CPU 推理线程数量。 */
    int speaker_count; /* 正数表示已知人数，-1 表示自动聚类。 */
    int windowed,window_number,offset_ms,has_previous; /* 后台将长 WAV 分窗读取，输出用整条录音上的时间。 */
};

int analysis_write_segments(FILE *out, const float *audio, int32_t samples,
                            const struct analysis_options *options,
                            const volatile sig_atomic_t *interrupted); /* 依次运行语音模型，写出 JSON 数组正文。 */
const char *analysis_runtime_version(void); /* 读取当前实际加载的模型运行库版本。 */
int analysis_find_speech(const struct analysis_options *options,const float *audio,int32_t n,
                         struct analysis_span *spans,size_t *count,const volatile sig_atomic_t *stop); /* 取得有效语音时间段。 */
int analysis_find_turns(const struct analysis_options *options,const float *audio,int32_t n,
                        struct analysis_turn *turns,size_t *count,const volatile sig_atomic_t *stop); /* 拒绝多人登记并标注普通录音。 */

#endif
