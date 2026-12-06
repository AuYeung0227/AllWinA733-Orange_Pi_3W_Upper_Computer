#ifndef SCREEN_PLAYBACK_H
#define SCREEN_PLAYBACK_H

#include <sys/types.h> /* pid_t 标记异步播放子进程。 */
#include <stdint.h> /* 以字节及毫秒限定播放长度。 */

struct screen_recording; /* WAV 由录音归档模块重新核验。 */

enum screen_playback_state { SCREEN_PLAYBACK_IDLE, SCREEN_PLAYBACK_ACTIVE, SCREEN_PLAYBACK_STOPPING, SCREEN_PLAYBACK_ERROR }; /* 区分播放进程运行、停止等待和失败。 */

struct screen_playback {
    pid_t pid; /* 只标记本面板启动的播放子进程。 */
    enum screen_playback_state state; /* 页面提示和按键根据该状态变化。 */
};

/* 作用  从头播放列表中的整段录音。
 * 输入  播放状态、根目录、选中条目及 ALSA 设备。
 * 输出  接收播放请求返回 0，失败返回 -1。 */
int screen_playback_start(struct screen_playback *playback, const char *root, const struct screen_recording *item, const char *device); /* 按选中的本地 WAV 启动 ALSA 播放。 */
/* 作用  接管已定位的 PCM 描述符并启动分段回听。
 * 输入  播放状态、文件描述符、字节数、设备和起止毫秒，结束值 0 表示播到结尾。
 * 输出  各分支均接管描述符，成功记下子进程并返回 0，失败返回 -1。 */
int screen_playback_fd(struct screen_playback *p,int fd,uint32_t bytes,const char *device,uint32_t begin_ms,uint32_t end_ms); /* 接管已核验文件并异步回听。 */
/* 作用  从选中录音回听指定毫秒区间。
 * 输入  播放状态、根目录、条目、设备及起止时间。
 * 输出  成功启动返回 0，打开或启动失败返回 -1。 */
int screen_playback_range(struct screen_playback *p,const char *root,const struct screen_recording *item,const char *device,uint32_t begin_ms,uint32_t end_ms); /* 只播放指定的毫秒区间。 */
/* 作用  轮询子进程并更新播放结果。
 * 输入  播放状态。
 * 输出  回收进程或更新结束状态返回 1，否则返回 0。 */
int screen_playback_update(struct screen_playback *playback); /* 非阻塞回收已结束的播放进程。 */
/* 作用  请求当前播放子进程退出。
 * 输入  播放状态。
 * 输出  需要停止时发送信号并标记正在停止，无返回值。 */
void screen_playback_stop(struct screen_playback *playback); /* 只停止本地声音，不影响录音。 */
/* 作用  退出面板时停止并回收播放器。
 * 输入  播放状态。
 * 输出  清理子进程及播放状态，无返回值。 */
void screen_playback_close(struct screen_playback *playback); /* 面板退出时回收播放进程。 */

#endif
