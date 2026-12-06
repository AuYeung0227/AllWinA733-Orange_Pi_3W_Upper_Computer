#include <assert.h> /* 测试失败立即返回错误。 */
#include <fcntl.h> /* 让模拟管道与真实输入一样非阻塞。 */
#include <stdio.h> /* 输出测试通过提示。 */
#include <unistd.h> /* 用管道发送 Linux 触摸事件。 */
#include "screen_touch.h" /* 测试正式代码的读取和坐标转换。 */

/* 作用  用合成输入事件验证点击、拖动过滤和多点选择。
 * 输入  无。
 * 输出  通过返回 0，断言失败终止。 */
int main(void)
{
    const struct input_event first[] = {
        {.type = EV_KEY, .code = BTN_TOUCH, .value = 1}, /* 手指开始按下。 */
        {.type = EV_ABS, .code = ABS_X, .value = 500}, /* 在横轴范围中间。 */
        {.type = EV_ABS, .code = ABS_Y, .value = 700}, /* 在纵轴范围中间。 */
        {.type = EV_SYN, .code = SYN_REPORT} /* 这一组事件已经完整。 */
    }; /* 对照真实 evdev 的单点协议。 */
    const struct input_event move[] = {
        {.type = EV_ABS, .code = ABS_X, .value = 800}, /* 只改变坐标，手指仍在屏上。 */
        {.type = EV_SYN, .code = SYN_REPORT} /* 拖动不能再次点击。 */
    }; /* 不重复发送 BTN_TOUCH。 */
    const struct input_event multi[] = {
        {.type = EV_ABS, .code = ABS_MT_SLOT, .value = 0}, /* 第一根手指。 */
        {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = 21}, /* 创建第一根手指的追踪号。 */
        {.type = EV_ABS, .code = ABS_MT_POSITION_X, .value = 100}, /* 主指位于横轴最小值。 */
        {.type = EV_ABS, .code = ABS_MT_POSITION_Y, .value = 1200}, /* 主指位于纵轴最大值。 */
        {.type = EV_ABS, .code = ABS_MT_SLOT, .value = 1}, /* 增加第二根手指。 */
        {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = 22}, /* 第二根手指独立追踪。 */
        {.type = EV_ABS, .code = ABS_MT_POSITION_X, .value = 800}, /* 第二根手指的 x 不能覆盖主指。 */
        {.type = EV_ABS, .code = ABS_MT_POSITION_Y, .value = 440}, /* 第二根手指的 y 也应被忽略。 */
        {.type = EV_SYN, .code = SYN_REPORT} /* 按实际分组协议一次交付。 */
    }; /* 模拟支持槽号的多点触摸设备。 */
    struct screen_touch touch = {.fd = -1, .x_axis = {.minimum = 100, .maximum = 900},
                                 .y_axis = {.minimum = 200, .maximum = 1200}}; /* 两个坐标轴使用不同的原始范围。 */
    int fds[2], x, y; /* 保存模拟设备句柄和输出坐标。 */

    assert(0 == pipe(fds)); /* 使用真实 Linux 文件描述符模拟输入流。 */
    assert(0 == fcntl(fds[0], F_SETFL, O_NONBLOCK)); /* 没事件时测试可立即返回。 */
    touch.fd = fds[0]; /* 让模块从模拟管道读取。 */
    assert((ssize_t)sizeof(first) == write(fds[1], first, sizeof(first))); /* 写入第一个完整按下事件。 */
    assert(1 == screen_touch_read(&touch, 1024, 600, &x, &y) && 511 == x && 299 == y); /* 验证坐标换算和按下动作。 */
    assert((ssize_t)sizeof(move) == write(fds[1], move, sizeof(move))); /* 模拟手指拖动。 */
    assert(0 == screen_touch_read(&touch, 1024, 600, &x, &y)); /* 移动不能重复触发。 */
    touch.multi = 1; /* 再运行多点协议的读取分支。 */
    assert((ssize_t)sizeof(multi) == write(fds[1], multi, sizeof(multi))); /* 在同一组中送入两个手指。 */
    assert(1 == screen_touch_read(&touch, 1024, 600, &x, &y) && 0 == x && 599 == y); /* 只返回主指的真实位置。 */
    assert(0 == screen_touch_read(&touch, 1024, 600, &x, &y)); /* 没有新手指按下时返回零。 */
    screen_touch_close(&touch); /* 让正式模块关闭读取端。 */
    assert(-1 == touch.fd && 0 == close(fds[1])); /* 验证资源已归还。 */
    puts("PASS: evdev single touch, drag suppression and multi-touch slot selection"); /* 汇报输入层行为。 */
    return 0; /* 所有断言均已通过。 */
}
