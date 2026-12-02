#ifndef SCREEN_ARCHIVE_H
#define SCREEN_ARCHIVE_H

#include <stddef.h> /* size_t 用于记录数组容量。 */
#include <stdint.h> /* WAV 长度和时长使用固定宽度整数。 */

struct screen_recording {
    char name[22]; /* 片段名为 YYYYMMDD_HHMMSS_00001，最后一位存放结束符。 */
    uint32_t duration_ms; /* 已发布 WAV 的时长，单位毫秒。 */
};

int screen_archive_read(const char *root, struct screen_recording *items, size_t capacity, size_t *count); /* 只读查询最近的已完成录音。 */

#endif
