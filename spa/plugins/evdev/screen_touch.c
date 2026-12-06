#include <errno.h> /* 区分非阻塞空读、信号打断和真实错误。 */
#include <fcntl.h> /* 以只读、非阻塞方式打开 evdev 节点。 */
#include <stdint.h> /* 归一化绝对坐标时使用宽整数。 */
#include <sys/ioctl.h> /* 读取并核对触摸坐标轴的范围。 */
#include <unistd.h> /* 读取结构体事件并关闭设备。 */
#include "screen_touch.h" /* 声明触摸读取接口。 */

/* 作用  读取输入轴可用的原始坐标范围。
 * 输入  evdev 描述符、轴编号及轴信息输出地址。
 * 输出  成功获得非空范围返回 1，否则返回 0。 */
static int touch_range(int fd, unsigned int code, struct input_absinfo *axis)
{
    return 0 == ioctl(fd, EVIOCGABS(code), axis) && axis->maximum > axis->minimum; /* 只有真实坐标轴且范围非零才可映射。 */
}

/* 作用  打开触摸设备并确定适用的坐标轴。
 * 输入  待初始化的触摸结构及设备路径。
 * 输出  成功保存设备和校准范围返回 0，失败返回 -1。 */
int screen_touch_open(struct screen_touch *touch, const char *path)
{
    struct input_absinfo slot = {0}; /* 多点协议使用槽号区分手指。 */

    *touch = (struct screen_touch){.fd = -1}; /* 即使初始化失败也能安全清理。 */
    touch->fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC); /* 仅读取输入，不修改设备状态。 */
    if (0 > touch->fd) /* 节点错误或权限不足。 */
        return -1; /* 保留 open 的错误码。 */
    touch->multi = 0 == ioctl(touch->fd, EVIOCGABS(ABS_MT_SLOT), &slot) &&
                   touch_range(touch->fd, ABS_MT_POSITION_X, &touch->x_axis) &&
                   touch_range(touch->fd, ABS_MT_POSITION_Y, &touch->y_axis); /* 优先使用具备槽号的多点协议。 */
    if (!touch->multi && (!touch_range(touch->fd, ABS_X, &touch->x_axis) ||
                          !touch_range(touch->fd, ABS_Y, &touch->y_axis))) { /* 单点设备也须同时提供两个有效轴。 */
        screen_touch_close(touch); /* 不保留已确定不兼容的描述符。 */
        errno = ENOTSUP; /* 用明确错误表示设备缺少支持的触摸坐标。 */
        return -1; /* 调用方可改用键盘。 */
    }
    touch->slot = slot.value; /* 多点模式开始时使用实际的当前槽位。 */
    return 0; /* 触摸设备已经准备好。 */
}

/* 作用  将原始触摸坐标映射为显示像素。
 * 输入  轴值、轴范围及目标边长。
 * 输出  返回映射后的像素坐标。 */
static int touch_scale(int value, const struct input_absinfo *axis, unsigned int size)
{
    if (value < axis->minimum) /* 超出设备报告的范围时约束到左边或上边。 */
        value = axis->minimum; /* 防止换算出负像素。 */
    if (value > axis->maximum) /* 另一侧同样限制在最后一个像素内。 */
        value = axis->maximum; /* 避免点击落到画布外。 */
    return (int)(((int64_t)value - axis->minimum) * (size - 1) / ((int64_t)axis->maximum - axis->minimum)); /* 将设备绝对坐标线性映射到界面像素。 */
}

/* 作用  把一组 evdev 事件转换为一次触摸点击。
 * 输入  触摸状态、目标宽高及横纵坐标输出地址。
 * 输出  得到点击返回 1 并填写坐标，尚无点击返回 0，读取失败返回 -1。 */
int screen_touch_read(struct screen_touch *touch, unsigned int width, unsigned int height, int *x, int *y)
{
    struct input_event event; /* 每次读取一个完整的 Linux 输入事件。 */
    struct input_absinfo slot; /* 丢同步后重新取得当前多点槽位。 */
    unsigned int i; /* 对一轮的读取数量设上限，避免独占主循环。 */
    ssize_t size; /* 记录完整读取、暂时无数据或真实故障。 */

    for (i = 0; i < 64; i++) { /* 一指的正常事件批次远少于此上限。 */
        size = read(touch->fd, &event, sizeof(event)); /* 不依赖固定的 /dev/input/event 编号。 */
        if (0 > size && (EAGAIN == errno || EINTR == errno)) /* 设备暂时无事件或信号打断。 */
            return 0; /* 等下轮 poll 再判断。 */
        if ((ssize_t)sizeof(event) != size) { /* 设备移除或出现不完整事件。 */
            if (0 <= size) /* EOF 和短读不附带可靠的 errno。 */
                errno = ENODEV; /* 告知上层该输入不可再用。 */
            return -1; /* 避免继续使用不完整的数据。 */
        }
        if (EV_SYN == event.type && SYN_DROPPED == event.code) { /* 内核提示有一些输入事件丢失。 */
            touch->dropped = 1; /* 丢弃当前不连续的整组事件。 */
            touch->have_x = touch->have_y = touch->pressed = 0; /* 不使用丢同步前的坐标和动作。 */
            continue; /* 等到下一组同步边界。 */
        }
        if (EV_SYN == event.type && SYN_REPORT == event.code) { /* 一组相关的坐标和按键事件已结束。 */
            if (touch->dropped) { /* 在同步边界重新开始读输入。 */
                touch->dropped = 0; /* 后续事件重新生效。 */
                if (touch->multi && 0 == ioctl(touch->fd, EVIOCGABS(ABS_MT_SLOT), &slot)) /* 确认当前手指槽位。 */
                    touch->slot = slot.value; /* 旧槽位可能已经在丢包期间变化。 */
                continue; /* 本组不生成点击。 */
            }
            if (touch->pressed && touch->have_x && touch->have_y) { /* 只在按下一刻且坐标齐全时生成动作。 */
                touch->pressed = 0; /* 手指按住和拖动不会重复触发按钮。 */
                *x = touch_scale(touch->x, &touch->x_axis, width); /* 横坐标转换为界面像素。 */
                *y = touch_scale(touch->y, &touch->y_axis, height); /* 纵坐标转换为界面像素。 */
                return 1; /* 返回一次新的触摸按下。 */
            }
            continue; /* 本组没有可用点击。 */
        }
        if (touch->dropped) /* 丢同步后的中间事件不可信。 */
            continue; /* 等待内核报告下一帧边界。 */
        if (!touch->multi && EV_KEY == event.type && BTN_TOUCH == event.code) /* 单点协议用按键事件表示按下与抬起。 */
            touch->pressed = 1 == event.value; /* 抬手不会再生成动作。 */
        if (EV_ABS != event.type) /* 坐标和多点信息都属于 ABS 类型。 */
            continue; /* 忽略与触摸坐标无关的事件。 */
        if (touch->multi && ABS_MT_SLOT == event.code) /* 先更新当前事件属于哪个槽位。 */
            touch->slot = event.value; /* 界面只处理槽零的一根手指。 */
        if (touch->multi && 0 != touch->slot) /* 其余手指的坐标不能覆盖主指。 */
            continue; /* 跳过当前多点事件。 */
        if (touch->multi && ABS_MT_TRACKING_ID == event.code) /* 新追踪号表示按下，负值表示抬起。 */
            touch->pressed = 0 <= event.value; /* 只让主指的按下生成动作。 */
        if ((touch->multi ? ABS_MT_POSITION_X : ABS_X) == event.code) { /* 读取对应协议的横坐标。 */
            touch->x = event.value; /* 保留原始设备单位。 */
            touch->have_x = 1; /* 横轴数据已经可用于同步帧。 */
        } else if ((touch->multi ? ABS_MT_POSITION_Y : ABS_Y) == event.code) { /* 读取同一手指的纵坐标。 */
            touch->y = event.value; /* 保留原始设备单位。 */
            touch->have_y = 1; /* 纵轴数据已经可用于同步帧。 */
        }
    }
    return 0; /* 达到本轮读取上限，主循环还可以处理终端和退出。 */
}

/* 作用  释放面板持有的触摸输入设备。
 * 输入  触摸状态。
 * 输出  关闭相应描述符，无返回值。 */
void screen_touch_close(struct screen_touch *touch)
{
    if (0 <= touch->fd) /* 未成功打开时没有资源需要处理。 */
        close(touch->fd); /* 归还输入设备。 */
    touch->fd = -1; /* 阻止重复关闭。 */
}
