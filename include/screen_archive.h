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

int screen_archive_wav_in(int dir,int recovered,uint32_t *bytes); /* 在已经核验的录音目录中打开标准 WAV。 */
int screen_archive_read(const char *root, struct screen_recording *items, size_t capacity, size_t *count); /* 只读查询最近的已完成录音。 */
int screen_archive_open(const char *root, const struct screen_recording *item, uint32_t *bytes); /* 返回重新核验的 WAV 文件和 PCM 字节数。 */

#endif
