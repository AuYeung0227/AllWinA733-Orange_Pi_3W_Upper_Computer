#ifndef SCREEN_ARCHIVE_H
#define SCREEN_ARCHIVE_H

#include <stddef.h> /* size_t 用于记录数组容量。 */
#include <stdint.h> /* WAV 长度和时长使用固定宽度整数。 */

struct screen_recording {
    char day[11]; /* 日期目录为 YYYY-MM-DD，供播放时重新定位。 */
    char name[44]; /* 实时片段名或固件允许的 39 字节基名加 .wav。 */
    char order[22]; /* 两类来源按时间排序，日期显示独立于文件名。 */
    uint32_t duration_ms; /* 已发布 WAV 的时长，单位毫秒。 */
    int recovered; /* 恢复文件只含验证过的采集前缀。 */
};

/* 作用  从片段目录打开并验证实时录音。
 * 输入  目录描述符、恢复文件标记和字节数输出地址。
 * 输出  成功返回定位到 PCM 正文的描述符并填写长度，由调用者关闭，失败返回 -1。 */
int screen_archive_wav_in(int dir,int recovered,uint32_t *bytes); /* 在已经核验的录音目录中打开标准 WAV。 */
/* 作用  读取实时归档和 SD 补传录音供面板浏览。
 * 输入  录音根路径、输出数组、容量和条数地址。
 * 输出  填写按时间排序的条目和数量，成功或根目录尚未创建返回 0，错误返回 -1。 */
int screen_archive_read(const char *root, struct screen_recording *items, size_t capacity, size_t *count); /* 只读查询最近的已完成录音。 */
/* 作用  按列表条目重新打开并检查选中的录音。
 * 输入  录音根、条目、PCM 字节数输出地址。
 * 输出  成功返回可读的 PCM 描述符并填写字节数，由调用者关闭，失败返回 -1。 */
int screen_archive_open(const char *root, const struct screen_recording *item, uint32_t *bytes); /* 返回重新核验的 WAV 文件和 PCM 字节数。 */

#endif
