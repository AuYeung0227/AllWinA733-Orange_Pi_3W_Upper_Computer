#include <assert.h> /* 对显存和设备参数行为做精确断言。 */
#include <stdarg.h> /* 模拟系统 ioctl 的第三个参数。 */
#include <stdio.h> /* 输出测试结果。 */
#include <stdlib.h> /* 提供 mkstemp 创建临时文件。 */
#include <string.h> /* 比较和初始化测试数据。 */
#include <unistd.h> /* 按偏移读写临时显存。 */
#include "screen_fb.h" /* 调用正式屏幕代码。 */

static struct fb_fix_screeninfo fix; /* 模拟驱动返回的固定参数。 */
static struct fb_var_screeninfo var; /* 模拟驱动返回的可变参数。 */

/* 作用  向帧缓冲用例提供模拟设备参数。
 * 输入  描述符、ioctl 请求和结果地址。
 * 输出  填写对应的屏幕参数，支持的查询返回 0。 */
int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list args; /* 读取正式代码传给模拟驱动的指针。 */

    assert(0 <= fd); /* 查询必须使用已打开的文件描述符。 */
    va_start(args, request); /* 从最后一个固定参数后取输出指针。 */
    if (FBIOGET_FSCREENINFO == request) /* 模拟固定参数查询。 */
        *va_arg(args, struct fb_fix_screeninfo *) = fix; /* 返回预设的步长和显存。 */
    else { /* 测试只支持正式程序实际使用的两个查询。 */
        assert(FBIOGET_VSCREENINFO == request); /* 禁止软件意外设置屏幕参数。 */
        *va_arg(args, struct fb_var_screeninfo *) = var; /* 返回预设的可见区和像素布局。 */
    }
    va_end(args); /* 完成本次变参访问。 */
    return 0; /* 模拟正常读取屏幕参数。 */
}

/* 作用  验证指定像素格式的测试图和显存边界。
 * 输入  测试设备路径、文件描述符和每像素字节数。
 * 输出  通过断言检查模拟显存，无返回值。 */
static void check_pattern(const char *path, int fd, unsigned int bytes)
{
    static const unsigned char red[3][4] = {{0, 248}, {0, 0, 255}, {0, 0, 255, 255}}; /* RGB565、BGR888 和 BGRA8888 的红色字节。 */
    unsigned char buf[1024]; /* 足够容纳测试中的虚拟屏幕及填充。 */
    struct screen_fb screen; /* 每次用新格式打开测试设备。 */
    size_t red_offset, line_end; /* 保存红像素和行尾填充的字节位置。 */

    fix = (struct fb_fix_screeninfo){.type = FB_TYPE_PACKED_PIXELS, .visual = FB_VISUAL_TRUECOLOR}; /* 使用可绘制的真彩色模式。 */
    fix.line_length = 20 * bytes + 3; /* 在虚拟像素外再加入 3 字节行末填充。 */
    fix.smem_len = fix.line_length * 10; /* 保存 10 行虚拟显存。 */
    var = (struct fb_var_screeninfo){.xres = 16, .yres = 8, .xres_virtual = 20, .yres_virtual = 10, .xoffset = 1, .yoffset = 1}; /* 可见区偏移一行一列。 */
    var.bits_per_pixel = bytes * 8; /* 分别测试 16、24 和 32 位像素。 */
    var.red = (struct fb_bitfield){.offset = 2 == bytes ? 11 : 16, .length = 2 == bytes ? 5 : 8}; /* 在不同格式中选择红色起始位。 */
    var.green = (struct fb_bitfield){.offset = 2 == bytes ? 5 : 8, .length = 2 == bytes ? 6 : 8}; /* RGB565 的绿通道多一位。 */
    var.blue.length = 2 == bytes ? 5 : 8; /* 蓝色位于最低有效位。 */
    if (4 == bytes) /* 只有 32 位案例带透明度通道。 */
        var.transp = (struct fb_bitfield){.offset = 24, .length = 8}; /* 全不透明时应写入 255。 */

    memset(buf, 0x5a, sizeof(buf)); /* 用可识别的填充值检测绘图区外写入。 */
    assert((ssize_t)sizeof(buf) == pwrite(fd, buf, sizeof(buf), 0)); /* 初始化模拟显存。 */
    assert(0 == screen_fb_open(&screen, path, 0)); /* 查询模式可以成功读取相同格式。 */
    assert(0 == screen_fb_close(&screen)); /* 关闭仅查询的设备。 */
    assert(1 == pread(fd, buf, 1, fix.line_length + bytes) && 0x5a == buf[0]); /* 查询不会覆盖可见区域。 */
    assert(0 == screen_fb_open(&screen, path, 1)); /* 通过正式路径映射测试文件。 */
    screen_fb_pattern(&screen); /* 执行正式色条绘制。 */
    assert(0 == screen_fb_close(&screen)); /* 退出映射后从同一个文件核对输出。 */
    assert((ssize_t)sizeof(buf) == pread(fd, buf, sizeof(buf), 0)); /* 读取绘制后的整块模拟显存。 */
    red_offset = 2 * fix.line_length + 12 * bytes; /* 对应可见坐标 (11, 1) 的红色色条。 */
    line_end = fix.line_length + fix.line_length - 1; /* 取第一可见行最后一个填充字节。 */
    assert(0 == memcmp(buf + red_offset, red[bytes - 2], bytes)); /* 检查通道顺序与透明度。 */
    assert(0x5a == buf[0] && 0x5a == buf[fix.line_length] && 0x5a == buf[line_end]); /* 虚拟行列和行尾填充保持原样。 */
    assert(0x5a == buf[9 * fix.line_length]); /* 可见区域下面的虚拟行保持原样。 */

    fix.smem_len = fix.line_length; /* 模拟宣告的显存放不下最后一行。 */
    assert(0 > screen_fb_open(&screen, path, 1) && -1 == screen.fd); /* 拒绝映射且回收描述符。 */
    fix.smem_len = fix.line_length * 10; /* 恢复长度以独立测试颜色位域。 */
    var.red = var.blue; /* 模拟驱动报告的通道位域重叠。 */
    assert(0 > screen_fb_open(&screen, path, 1) && -1 == screen.fd); /* 拒绝无效位域。 */
}

/* 作用  在临时设备文件上运行帧缓冲回归。
 * 输入  无。
 * 输出  通过返回 0，断言失败终止。 */
int main(void)
{
    char path[] = "/tmp/smartglass-screen-XXXXXX"; /* 用唯一文件模拟 FrameBuffer 显存。 */
    int fd; /* 测试持有一份描述符供数据核对。 */
    unsigned int bytes; /* 遍历每像素 2、3、4 字节。 */

    fd = mkstemp(path); /* 创建仅当前用户可访问的测试数据文件。 */
    assert(0 <= fd); /* 临时文件创建失败时立即退出测试。 */
    for (bytes = 2; bytes <= 4; bytes++) /* 覆盖板端程序支持的位深。 */
        check_pattern(path, fd, bytes); /* 分别核对只读、绘制和错误回退。 */
    assert(0 == close(fd)); /* 释放用于核对的描述符。 */
    assert(0 == unlink(path)); /* 移除本次测试文件。 */
    puts("PASS: framebuffer formats, visible bounds and read-only checks"); /* 给板测和 CI 统一输出。 */
    return 0; /* 所有检查通过。 */
}
