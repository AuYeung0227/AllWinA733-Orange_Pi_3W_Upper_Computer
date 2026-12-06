#ifndef DIALOGUE_H
#define DIALOGUE_H
#include "voice_gallery.h" /* 时间轴及本机人物资料。 */
struct dialogue_line {
    struct analysis_span time; /* 此段引用原录音的起止采样点。 */
    int speaker; /* −2 为重叠，−1 为未知，其余是录音内的聚类号。 */
};
int dialogue_lines(const struct analysis_span *speech,size_t ns,const struct analysis_turn *turns,size_t nt,
                   struct dialogue_line **out,size_t *count); /* 按 VAD 和说话人变化精确切分。 */
int dialogue_people(const float *audio,const struct dialogue_line *lines,size_t count,
                    struct voice_identity identities[ANALYSIS_MAX_SPEAKERS],const volatile sig_atomic_t *stop); /* 独立加载和释放声纹模型。 */
#endif
