#ifndef DIALOGUE_H
#define DIALOGUE_H
#include "voice_gallery.h" /* 时间轴及本机人物资料。 */
struct dialogue_line {
    struct analysis_span time; /* 此段引用原录音的起止采样点。 */
    int speaker; /* −2 为重叠，−1 为未知，其余是录音内的聚类号。 */
};
/* 作用  结合语音区间和说话人边界切分对话。
 * 输入  speech、turns 两组区间及各自数量，结果数组与数量的接收地址。
 * 输出  成功返回 0，out 和 count 给出分句及数量，数组由调用者释放。失败返回 -1。 */
int dialogue_lines(const struct analysis_span *speech,size_t ns,const struct analysis_turn *turns,size_t nt,
                   struct dialogue_line **out,size_t *count); /* 按 VAD 和说话人变化精确切分。 */
/* 作用  为本段录音中的匿名说话人匹配已登记人物。
 * 输入  浮点录音、分句数组及数量、身份表和中断标志。
 * 输出  更新各簇的 identities，正常处理或跳过比对返回 0，失败返回 -1。 */
int dialogue_people(const float *audio,const struct dialogue_line *lines,size_t count,
                    struct voice_identity identities[ANALYSIS_MAX_SPEAKERS],const volatile sig_atomic_t *stop); /* 独立加载和释放声纹模型。 */
#endif
