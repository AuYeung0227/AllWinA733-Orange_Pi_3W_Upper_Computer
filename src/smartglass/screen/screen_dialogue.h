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
/* 作用  释放已载入的对话页。
 * 输入  要关闭的对话结构。
 * 输出  释放行数据并清空状态，无返回值。 */
void screen_dialogue_close(struct screen_dialogue *d); /* 退出页面释放文本。 */
/* 作用  为当前录音加载对话详情。
 * 输入  对话结构、录音根和所选条目。
 * 输出  在结构中填入页面状态或对话行，成功返回 0，错误返回 -1。 */
int screen_dialogue_load(struct screen_dialogue *d,const char *root,const struct screen_recording *item); /* 从私有索引查询已封存结果。 */
/* 作用  查找指定眼镜槽位及登记请求的可回听样本。
 * 输入  录音根、设备、槽位、人物编号、请求号及长度输出地址。
 * 输出  成功返回已定位的 WAV 描述符并填写字节数，由调用者关闭，失败返回 -1。 */
int screen_enroll_wav(const char *root,const char *device,int slot,int person,long long request,uint32_t *bytes); /* 回听当前设备和槽位的登记原音。 */
/* 作用  查询登记请求的屏幕状态文字。
 * 输入  录音根、请求号、文字缓冲区及容量。
 * 输出  找到可显示状态时写入文字并返回 1，否则返回 0。 */
int screen_enroll_state(const char *root,long long request,char *text,size_t capacity); /* 查询该登记的最终模板状态。 */
#endif
