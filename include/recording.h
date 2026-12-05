#ifndef RECORDING_H
#define RECORDING_H

#include <stddef.h> /* size_t 表示复制的数据量。 */
#include <stdint.h> /* 时间戳与通知使用固定位宽类型。 */

struct recording; /* 状态只由 recording.c 定义，文件由写入线程独占。 */

#define RECORDING_DEFAULT_SEGMENT_SECONDS 1800U /* 默认每 30 分钟有效音频换卷。 */

int64_t recording_clock_ms(int realtime); /* realtime=0 为单调时钟，1 为日历时钟。 */
int recording_start(struct recording **result, const char *root, uint32_t segment_frames,
                    uint32_t min_free_mib); /* 设置每段帧数和最小剩余空间，再启动文件线程。 */
int recording_post(struct recording *recording, const uint8_t *data, size_t size, int64_t mono_ms, int64_t real_ms); /* 只复制完整通知。 */
int recording_failed(struct recording *recording); /* 在互斥保护下查询后台失败状态。 */
int recording_stop(struct recording *recording, const char *reason, int incomplete); /* 停止接收后排空队列并回收资源。 */

#endif
