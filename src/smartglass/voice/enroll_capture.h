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
/* 作用  创建登记临时 WAV 并启动收音线程。
 * 输入  采集状态、会话目录描述符、通知套接字和最低剩余 MiB。
 * 输出  启动成功返回 0，准备文件、解码器或线程失败返回 -1。 */
int enroll_capture_start(struct enroll_capture *c, int dir, int socket, uint32_t min_free_mib); /* 创建临时 WAV 后开始等待通知。 */
/* 作用  结束登记线程，为后续核验保留 WAV 和收包信息。
 * 输入  本次采集状态 c 和会话目录描述符 dir。
 * 输出  收尾完整返回 0，收包或归档有误返回 -1。 */
int enroll_capture_stop(struct enroll_capture *c, int dir); /* 封存样本及收包计数供断线重查。 */
/* 作用  把设备回执与本机帧数、序号核对后发布登记样本。
 * 输入  会话目录描述符和设备终态快照。
 * 输出  完整发布 WAV 返回 0，核验或文件操作失败返回 -1。 */
int enroll_capture_publish(int dir, const uint8_t *snapshot); /* 只有同段回执与实际数据相符才发布 WAV。 */
/* 作用  读取登记协议中可能未对齐的 32 位字段。
 * 输入  指向四个小端字节的 p。
 * 输出  返回解码后的无符号值。 */
uint32_t enroll_word(const uint8_t *p); /* 安全读取未对齐的小端 32 位字段。 */
/* 作用  构造登记请求中的 32 位字段。
 * 输入  可写的四字节缓冲 p 及数值 n。
 * 输出  按小端顺序写入 p，无返回值。 */
void enroll_put(uint8_t *p, uint32_t n); /* 按字节构造新请求。 */
#endif
