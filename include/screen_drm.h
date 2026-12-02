#ifndef SMARTGLASS_SCREEN_DRM_H
#define SMARTGLASS_SCREEN_DRM_H

#include <signal.h> /* 测试图收到退出信号后需要恢复输出。 */

int screen_drm_check(const char *path); /* 查询 DRM/KMS 连接器和当前模式。 */
int screen_drm_pattern(const char *path, const volatile sig_atomic_t *stop); /* 临时在空闲 HDMI 上显示测试图。 */

#endif
