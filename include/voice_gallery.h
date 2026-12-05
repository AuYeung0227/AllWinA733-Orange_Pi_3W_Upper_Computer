#ifndef VOICE_GALLERY_H
#define VOICE_GALLERY_H
#include "voice_embed.h" /* 每个模型的单位向量长度。 */
#include "voice_store.h" /* 数据库连接由调用者管理。 */
#include "analysis_models.h" /* 共用原始波形上的语音区间。 */
struct voice_identity {
    int person; /* 零表示证据不足。 */
    float score; /* 最近人物的余弦，仅供本地复核。 */
    char name[100]; /* 在生成结果时保存显示名快照。 */
};
int voice_digest(const char *path,char hex[65]); /* 以权重的 SHA-256 隔离不同模型。 */
int voice_gallery_extract(struct voice_store *s,const char *model,const char *tag,const struct analysis_options *options); /* 处理下一条已经完整核验的登记样本。 */
int voice_gallery_match(struct voice_store *s,const char *tag,const float vector[VOICE_DIM],struct voice_identity *out); /* 对不同人物作第一第二名比较。 */
int voice_average(float sum[VOICE_DIM]); /* 将累积向量转换为单位模板。 */
#endif
