#ifndef SCREEN_DIALOGUE_H
#define SCREEN_DIALOGUE_H
#include "screen_archive.h" /* 选择的归档 WAV。 */
struct screen_line {
    uint32_t start_ms,end_ms; /* 单句回听的有效边界。 */
    char who[112],text[192]; /* 一行最多显示 38 个 UTF-8 字符。 */
};
struct screen_dialogue {
    struct screen_line *rows; /* 仅在详情页保存轻量显示条目。 */
    size_t count,first; /* 已换行的行数和当前页。 */
    char status[128]; /* 队列、静音或错误反馈。 */
};
void screen_dialogue_close(struct screen_dialogue *d); /* 退出页面释放文本。 */
int screen_dialogue_load(struct screen_dialogue *d,const char *root,const struct screen_recording *item); /* 从私有索引查询已封存结果。 */
int screen_enroll_wav(const char *root,const char *device,int slot,int person,long long request,uint32_t *bytes); /* 回听当前设备和槽位的登记原音。 */
int screen_enroll_state(const char *root,long long request,char *text,size_t capacity); /* 查询该登记的最终模板状态。 */
#endif
