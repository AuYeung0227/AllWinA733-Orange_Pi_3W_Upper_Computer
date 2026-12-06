#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stddef.h> /* size_t 表示读写字节数。 */
#include <stdint.h> /* 校验值、帧数和文件大小有固定宽度。 */
#include "protocol.h" /* WAV 与通知共用采样率和每帧样本数。 */

#define ARCHIVE_WAV_HEADER_SIZE 44U /* PCM16 WAV 使用固定长度的标准文件头。 */
#define ARCHIVE_PCM_FRAME_BYTES (AUDIO_SAMPLES * 2U) /* 单声道的一帧含 320 个双字节样本。 */
#define ARCHIVE_WAV_MAX_FRAMES ((UINT32_MAX - 36U) / ARCHIVE_PCM_FRAME_BYTES) /* RIFF 长度字段还包含 36 字节头部。 */
#define ARCHIVE_CRC_INIT UINT32_MAX /* CRC32 累计初值，全零长度时取反得到零。 */
#define ARCHIVE_DEFAULT_MIN_FREE_MIB 256U /* 共享分区默认给系统和其他应用保留 256 MiB。 */

/* 作用  为录音或恢复取得目录锁。
 * 输入  根目录描述符 root_fd 和是否独占的标志。
 * 输出  返回锁描述符，关闭后释放锁，失败返回 -1。 */
int archive_lock(int root_fd, int exclusive); /* 返回独立锁描述符，关闭时归还共享或独占锁。 */
/* 作用  确认本次归档写入后仍保留要求的空间。
 * 输入  目标文件描述符、最低剩余 MiB、预计追加的字节数。
 * 输出  空间足够返回 0，空间不足或查询失败返回 -1。 */
int archive_check_space(int fd, uint32_t min_free_mib, uint64_t extra_bytes); /* 检查最低保留空间和预计多写入的字节。 */
/* 作用  处理短写和中断，完整写出一段数据。
 * 输入  目标 fd、缓冲 data 及字节数 size。
 * 输出  全部写完返回 0，写入失败返回 -1。 */
int archive_write_all(int fd, const void *data, size_t size); /* 处理 EINTR 与短写，部分写入时仍返回失败。 */
/* 作用  生成与当前解码帧数相符的 PCM WAV 头。
 * 输入  44 字节输出缓冲 header，以及 20 毫秒音频帧数 frames。
 * 输出  就地写入文件头，无返回值。 */
void archive_wav_header(uint8_t *header, uint32_t frames); /* 调用者提供 44 字节缓冲和已校验的帧数。 */
/* 作用  增量计算已提交 PCM 数据的 CRC32。
 * 输入  上一次的累计值 crc、新数据 data 及字节数 size。
 * 输出  返回可用于下一次更新的累计校验值。 */
uint32_t archive_crc32(uint32_t crc, const void *data, size_t size); /* 增量累计，最终保存或比较时取反。 */
/* 作用  持久化可恢复的 PCM 帧数及校验值。
 * 输入  片段目录描述符、已提交的帧数和累计 CRC。
 * 输出  成功提交检查点返回 0，写入或同步失败返回 -1。 */
int archive_checkpoint(int clip_fd, uint32_t frames, uint32_t crc); /* 两个数据文件同步后，提交可恢复的检查点。 */
/* 作用  持独占锁扫描录音根并恢复中断片段。
 * 输入  录音根路径 root 和最低剩余空间 MiB。
 * 输出  正常结束返回 0，恢复或目录访问失败返回 -1。 */
int archive_recover(const char *root, uint32_t min_free_mib); /* 在保留指定空间的前提下恢复已校验的 WAV 前缀。 */

#endif
