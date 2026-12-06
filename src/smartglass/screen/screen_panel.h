#ifndef SCREEN_PANEL_H
#define SCREEN_PANEL_H

#include <signal.h> /* 界面循环响应主程序设置的退出标记。 */
#include <stdint.h> /* 绘制目标使用 32 位 XRGB 像素。 */

struct screen_panel; /* 字体、画布和列表由本模块管理。 */
/* 作用  通过 fbdev 运行交互面板。
 * 输入  面板、帧缓冲设备路径及停止标志。
 * 输出  正常退出返回 0，设备或显示失败返回 -1。 */
int screen_panel_fb(struct screen_panel *panel, const char *path, const volatile sig_atomic_t *stop); /* 在已有的 32 位显存上运行面板。 */

struct screen_panel_options {
    const char *eye, *receiver, *device; /* 固定的目标眼镜、接收程序路径与 ALSA 设备名。 */
    int pair, capture; /* 用户明确给出后才允许配对或开启采集许可。 */
};

/* 作用  创建面板并准备画布、字体、录音列表和输入。
 * 输入  面板输出地址、录音根、字体路径及可选触摸设备。
 * 输出  成功返回 0 并交付面板，由调用者关闭，失败返回 -1。 */
int screen_panel_open(struct screen_panel **result, const char *root, const char *font, const char *touch); /* 初始化界面资源。 */
/* 作用  设置面板所用接收程序、眼镜和播放等配置。
 * 输入  面板及选项结构。
 * 输出  更新面板配置，无返回值。 */
void screen_panel_set_options(struct screen_panel *panel, const struct screen_panel_options *options); /* 设置下一次显式操作要使用的目标。 */
/* 作用  把当前面板导出为可离线检查的 PPM。
 * 输入  面板及输出文件路径。
 * 输出  成功生成预览返回 0，写入或关闭失败返回 -1。 */
int screen_panel_preview(struct screen_panel *panel, const char *path); /* 将当前界面写成 PPM 预览图。 */
/* 作用  把逻辑面板映射到实际显示缓冲区。
 * 输入  面板、目标像素、行跨度及输出宽高。
 * 输出  在目标缓冲区写出页面，无返回值。 */
void screen_panel_paint(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height); /* 按真实步长将界面复制到显示缓冲。 */
/* 作用  处理触摸、键盘和子进程事件并刷新画面。
 * 输入  面板、显示缓冲、行跨度、宽高及停止标志。
 * 输出  正常退出返回 0，事件处理失败返回 -1。 */
int screen_panel_loop(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height, const volatile sig_atomic_t *stop); /* 等待输入并按需重绘。 */
/* 作用  回收面板持有的进程、设备、字体与画布。
 * 输入  面板指针。
 * 输出  释放面板，无返回值。 */
void screen_panel_close(struct screen_panel *panel); /* 逆序释放输入、字体和画布。 */

#endif
