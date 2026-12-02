#ifndef SMARTGLASS_SCREEN_DRM_H
#define SMARTGLASS_SCREEN_DRM_H

#include <signal.h> /* 测试图收到退出信号后需要恢复输出。 */

struct screen_panel; /* 仅在界面模式下提供已初始化的录音面板。 */

int screen_drm_check(const char *path); /* 查询 DRM/KMS 连接器和当前模式。 */
int screen_drm_run(const char *path, const volatile sig_atomic_t *stop, struct screen_panel *panel); /* 对同一显示设备运行测试图或录音列表。 */

#endif
