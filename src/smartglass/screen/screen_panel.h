#ifndef SCREEN_PANEL_H
#define SCREEN_PANEL_H

#include <signal.h> /* 界面循环响应主程序设置的退出标记。 */
#include <stdint.h> /* 绘制目标使用 32 位 XRGB 像素。 */

struct screen_panel; /* 字体、画布和列表由本模块管理。 */
int screen_panel_fb(struct screen_panel *panel, const char *path, const volatile sig_atomic_t *stop); /* 在已有的 32 位显存上运行面板。 */

struct screen_panel_options {
    const char *eye, *receiver, *device; /* 固定的目标眼镜、接收程序路径与 ALSA 设备名。 */
    int pair, capture; /* 用户明确给出后才允许配对或开启采集许可。 */
};

int screen_panel_open(struct screen_panel **result, const char *root, const char *font, const char *touch); /* 初始化界面资源。 */
void screen_panel_set_options(struct screen_panel *panel, const struct screen_panel_options *options); /* 设置下一次显式操作要使用的目标。 */
int screen_panel_preview(struct screen_panel *panel, const char *path); /* 将当前界面写成 PPM 预览图。 */
void screen_panel_paint(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height); /* 按真实步长将界面复制到显示缓冲。 */
int screen_panel_loop(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height, const volatile sig_atomic_t *stop); /* 等待输入并按需重绘。 */
void screen_panel_close(struct screen_panel *panel); /* 逆序释放输入、字体和画布。 */

#endif
