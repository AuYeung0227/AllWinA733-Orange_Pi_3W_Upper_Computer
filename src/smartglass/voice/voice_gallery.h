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
/* 作用  计算模型文件的 SHA-256 版本标识。
 * 输入  模型路径及至少 65 字节的输出数组。
 * 输出  成功写入十六进制摘要并返回 0，失败返回 -1。 */
int voice_digest(const char *path,char hex[65]); /* 以权重的 SHA-256 隔离不同模型。 */
/* 作用  处理一条待建模登记并把结果写入人物库。
 * 输入  声纹库、模型路径、版本标识及分析选项。
 * 输出  处理一条合格或质量拒绝记录返回 1，空闲返回 0，执行失败返回 -1。 */
int voice_gallery_extract(struct voice_store *s,const char *model,const char *tag,const struct analysis_options *options); /* 处理下一条已经完整核验的登记样本。 */
/* 作用  在当前模型版本的有效模板中匹配人物。
 * 输入  声纹库、模型标识、待比对向量和身份输出结构。
 * 输出  成功填写判定和分数并返回 0，访问失败返回 -1。 */
int voice_gallery_match(struct voice_store *s,const char *tag,const float vector[VOICE_DIM],struct voice_identity *out); /* 对不同人物作第一第二名比较。 */
/* 作用  将累积声纹向量归一化。
 * 输入  待原地处理的固定维度向量。
 * 输出  成功写回单位向量返回 0，无法归一化返回 -1。 */
int voice_average(float sum[VOICE_DIM]); /* 将累积向量转换为单位模板。 */
#endif
