#ifndef SMARTGLASS_SCREEN_DRM_H
#define SMARTGLASS_SCREEN_DRM_H

#include <signal.h> /* 测试图收到退出信号后需要恢复输出。 */

struct screen_panel; /* 仅在界面模式下提供已初始化的录音面板。 */

/* 作用  枚举 DRM 输出并报告连接与显示模式。
 * 输入  DRM 设备路径。
 * 输出  打印设备信息，成功返回 0，失败返回 -1。 */
int screen_drm_check(const char *path); /* 查询 DRM/KMS 连接器和当前模式。 */
/* 作用  配置 DRM 输出、显示面板或测试图并在退出时恢复。
 * 输入  设备路径、停止标志及可选面板。
 * 输出  成功返回 0，设置、显示或恢复失败返回 -1。 */
int screen_drm_run(const char *path, const volatile sig_atomic_t *stop, struct screen_panel *panel); /* 对同一显示设备运行测试图或录音列表。 */

#endif
