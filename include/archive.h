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

int archive_lock(int root_fd, int exclusive); /* 返回独立锁描述符，关闭时归还共享或独占锁。 */
int archive_check_space(int fd, uint32_t min_free_mib, uint64_t extra_bytes); /* 检查最低保留空间和预计多写入的字节。 */
int archive_write_all(int fd, const void *data, size_t size); /* 处理 EINTR 与短写，部分写入时仍返回失败。 */
void archive_wav_header(uint8_t *header, uint32_t frames); /* 调用者提供 44 字节缓冲和已校验的帧数。 */
uint32_t archive_crc32(uint32_t crc, const void *data, size_t size); /* 增量累计，最终保存或比较时取反。 */
int archive_checkpoint(int clip_fd, uint32_t frames, uint32_t crc); /* 两个数据文件同步后，提交可恢复的检查点。 */
int archive_recover(const char *root, uint32_t min_free_mib); /* 在保留指定空间的前提下恢复已校验的 WAV 前缀。 */

#endif
