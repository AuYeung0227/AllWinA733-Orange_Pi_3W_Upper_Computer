#ifndef SCREEN_TOUCH_H
#define SCREEN_TOUCH_H

#include <linux/input.h> /* 保存触摸设备报告的绝对坐标范围。 */

struct screen_touch {
    int fd; /* 非阻塞输入设备描述符。 */
    struct input_absinfo x_axis, y_axis; /* 分别记录 X 和 Y 的最小值与最大值。 */
    int x, y, have_x, have_y; /* 保存同一手指最近的横纵坐标。 */
    int multi, slot, pressed, dropped; /* 记录触摸协议、当前槽、按下脉冲和同步状态。 */
};

/* 作用  打开触摸设备并确定适用的坐标轴。
 * 输入  待初始化的触摸结构及设备路径。
 * 输出  成功保存设备和校准范围返回 0，失败返回 -1。 */
int screen_touch_open(struct screen_touch *touch, const char *path); /* 打开指定设备并核对触摸坐标轴。 */
/* 作用  把一组 evdev 事件转换为一次触摸点击。
 * 输入  触摸状态、目标宽高及横纵坐标输出地址。
 * 输出  得到点击返回 1 并填写坐标，尚无点击返回 0，读取失败返回 -1。 */
int screen_touch_read(struct screen_touch *touch, unsigned int width, unsigned int height, int *x, int *y); /* 有按下事件返回一，无事件返回零。 */
/* 作用  释放面板持有的触摸输入设备。
 * 输入  触摸状态。
 * 输出  关闭相应描述符，无返回值。 */
void screen_touch_close(struct screen_touch *touch); /* 归还触摸设备描述符。 */

#endif
