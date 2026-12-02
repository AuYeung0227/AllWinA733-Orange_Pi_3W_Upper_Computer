#ifndef SCREEN_PANEL_H
#define SCREEN_PANEL_H

#include <signal.h> /* 界面循环响应主程序设置的退出标记。 */
#include <stdint.h> /* 绘制目标使用 32 位 XRGB 像素。 */

struct screen_panel; /* 字体、画布和列表由本模块管理。 */

int screen_panel_open(struct screen_panel **result, const char *root, const char *font, const char *touch); /* 初始化界面资源。 */
int screen_panel_preview(struct screen_panel *panel, const char *path); /* 将当前界面写成 PPM 预览图。 */
void screen_panel_paint(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height); /* 按真实步长将界面复制到显示缓冲。 */
int screen_panel_loop(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height, const volatile sig_atomic_t *stop); /* 等待输入并按需重绘。 */
void screen_panel_close(struct screen_panel *panel); /* 逆序释放输入、字体和画布。 */

#endif
