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

int screen_playback_start(struct screen_playback *playback, const char *root, const struct screen_recording *item, const char *device); /* 按选中的本地 WAV 启动 ALSA 播放。 */
int screen_playback_fd(struct screen_playback *p,int fd,uint32_t bytes,const char *device,uint32_t begin_ms,uint32_t end_ms); /* 接管已核验文件并异步回听。 */
int screen_playback_range(struct screen_playback *p,const char *root,const struct screen_recording *item,const char *device,uint32_t begin_ms,uint32_t end_ms); /* 只播放指定的毫秒区间。 */
int screen_playback_update(struct screen_playback *playback); /* 非阻塞回收已结束的播放进程。 */
void screen_playback_stop(struct screen_playback *playback); /* 只停止本地声音，不影响录音。 */
void screen_playback_close(struct screen_playback *playback); /* 面板退出时回收播放进程。 */

#endif
