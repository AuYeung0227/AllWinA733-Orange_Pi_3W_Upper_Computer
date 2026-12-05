#ifndef ENROLL_CAPTURE_H
#define ENROLL_CAPTURE_H
#include <pthread.h> /* 收音线程与管理命令互不阻塞。 */
#include <stdatomic.h> /* 主线程只写结束标志。 */
#include <stdint.h> /* 匹配固件的包号及帧数。 */
#include <opus/opus.h> /* 一个登记会话一个解码器。 */

struct enroll_capture {
    pthread_t thread; /* 创建成功后由调用者等待结束。 */
    atomic_int stopping; /* 终态后要求收完队列尾部再退出。 */
    int socket, file, bad; /* 音频通知 FD、临时 WAV、完整性标志。 */
    OpusDecoder *decoder; /* 解码器仅由收音线程访问。 */
    uint32_t frames; /* 已连续解码并写盘的帧数。 */
    uint16_t first, last; /* 实际看到的音频序号，允许回绕。 */
};
int enroll_capture_start(struct enroll_capture *c, int dir, int socket, uint32_t min_free_mib); /* 创建临时 WAV 后开始等待通知。 */
int enroll_capture_stop(struct enroll_capture *c, int dir); /* 封存样本及收包计数供断线重查。 */
int enroll_capture_publish(int dir, const uint8_t *snapshot); /* 只有同段回执与实际数据相符才发布 WAV。 */
uint32_t enroll_word(const uint8_t *p); /* 安全读取未对齐的小端 32 位字段。 */
void enroll_put(uint8_t *p, uint32_t n); /* 按字节构造新请求。 */
#endif
