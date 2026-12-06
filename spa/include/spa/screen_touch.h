#ifndef SCREEN_TOUCH_H
#define SCREEN_TOUCH_H

#include <linux/input.h> /* 保存触摸设备报告的绝对坐标范围。 */

struct screen_touch {
    int fd; /* 非阻塞输入设备描述符。 */
    struct input_absinfo x_axis, y_axis; /* 分别记录 X 和 Y 的最小值与最大值。 */
    int x, y, have_x, have_y; /* 保存同一手指最近的横纵坐标。 */
    int multi, slot, pressed, dropped; /* 记录触摸协议、当前槽、按下脉冲和同步状态。 */
};

int screen_touch_open(struct screen_touch *touch, const char *path); /* 打开指定设备并核对触摸坐标轴。 */
int screen_touch_read(struct screen_touch *touch, unsigned int width, unsigned int height, int *x, int *y); /* 有按下事件返回一，无事件返回零。 */
void screen_touch_close(struct screen_touch *touch); /* 归还触摸设备描述符。 */

#endif
