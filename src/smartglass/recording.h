#ifndef RECORDING_H
#define RECORDING_H

#include <stddef.h> /* size_t 表示复制的数据量。 */
#include <stdint.h> /* 时间戳与通知使用固定位宽类型。 */

struct recording; /* 状态只由 recording.c 定义，文件由写入线程独占。 */

#define RECORDING_DEFAULT_SEGMENT_SECONDS 1800U /* 默认每 30 分钟有效音频换卷。 */

/* 作用  为收包或归档取得毫秒时间戳。
 * 输入  realtime 指定日历时钟或单调时钟。
 * 输出  返回毫秒数，读时钟失败返回 -1。 */
int64_t recording_clock_ms(int realtime); /* realtime=0 为单调时钟，1 为日历时钟。 */
/* 作用  建立接收队列并启动后台归档线程。
 * 输入  录音器输出地址、根目录、每段帧数和最低剩余 MiB。
 * 输出  成功返回 0 并交出 result，初始化失败返回 -1。 */
int recording_start(struct recording **result, const char *root, uint32_t segment_frames,
                    uint32_t min_free_mib); /* 设置每段帧数和最小剩余空间，再启动文件线程。 */
/* 作用  在接收线程将一条通知复制进写盘队列。
 * 输入  录音器、通知及字节数、单调及日历毫秒戳。
 * 输出  入队或按队列策略处理返回 0，不能继续接收返回 -1。 */
int recording_post(struct recording *recording, const uint8_t *data, size_t size, int64_t mono_ms, int64_t real_ms); /* 只复制完整通知。 */
/* 作用  查询写盘线程是否已经失败。
 * 输入  受互斥保护的录音器状态。
 * 输出  失败返回非零，可继续时返回 0。 */
int recording_failed(struct recording *recording); /* 在互斥保护下查询后台失败状态。 */
/* 作用  停止入队、等待归档线程收尾并释放录音器。
 * 输入  录音器、结束原因和片段是否不完整。
 * 输出  成功返回 0，后台或收尾失败返回 -1。 */
int recording_stop(struct recording *recording, const char *reason, int incomplete); /* 停止接收后排空队列并回收资源。 */

#endif
