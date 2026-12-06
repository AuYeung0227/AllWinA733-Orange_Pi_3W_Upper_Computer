#include <fcntl.h> /* 提供打开设备的模式。 */
#include <stdint.h> /* 使用定宽整数计算颜色和显存范围。 */
#include <stdio.h> /* 输出系统调用和参数错误。 */
#include <sys/ioctl.h> /* 查询 FrameBuffer 参数。 */
#include <sys/mman.h> /* 映射和撤销设备显存。 */
#include <unistd.h> /* 关闭设备描述符。 */
#include "screen_fb.h" /* 声明屏幕设备数据及操作。 */

/* 作用  检查帧缓冲像素格式是否可以绘制。
 * 输入  已取得设备参数的帧缓冲结构。
 * 输出  支持返回 1，其余返回 0。 */
static int screen_fb_supported(const struct screen_fb *screen)
{
    const struct fb_var_screeninfo *var = &screen->var; /* 读取驱动返回的可变参数。 */
    const struct fb_bitfield *fields[] = {&var->red, &var->green, &var->blue, &var->transp}; /* 依次检查各颜色位域。 */
    uint64_t right, bottom, row_end; /* 以 64 位容纳偏移与尺寸相加。 */
    uint32_t mask = 0, field_mask; /* 记录各通道占用的像素位。 */
    size_t i; /* 遍历红、绿、蓝和可选透明度。 */

    if (FB_TYPE_PACKED_PIXELS != screen->fix.type || FB_VISUAL_TRUECOLOR != screen->fix.visual ||
        0 != var->nonstd || 0 != var->grayscale || 0 != (var->vmode & FB_VMODE_YWRAP)) /* 要求可直接按行写入标准真彩色。 */
        return 0; /* 交给调用方报告不支持的设备格式。 */
    if (16 != var->bits_per_pixel && 24 != var->bits_per_pixel && 32 != var->bits_per_pixel) /* 像素必须由整字节组成。 */
        return 0; /* 拒绝尚未实现的像素打包。 */
    if (0 == var->xres || 0 == var->yres) /* 可见区域至少需要一行一列。 */
        return 0; /* 避免后续计算末行时下溢。 */
    right = (uint64_t)var->xoffset + var->xres; /* 可见区右侧的第一个像素。 */
    bottom = (uint64_t)var->yoffset + var->yres; /* 可见区下侧的第一行。 */
    row_end = right * (var->bits_per_pixel / 8); /* 可见区域在行内占用的最末字节边界。 */
    if (right > var->xres_virtual || bottom > var->yres_virtual || row_end > screen->fix.line_length) /* 核对虚拟尺寸和每行实际字节数。 */
        return 0; /* 避免越过当前行或虚拟显示页。 */
    if ((bottom - 1) * screen->fix.line_length + row_end > screen->fix.smem_len) /* 检查最后一个可见字节的映射边界。 */
        return 0; /* 显存长度不足时拒绝绘图。 */

    for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) { /* 验证驱动为每个通道给出的位数和位移。 */
        const struct fb_bitfield *field = fields[i]; /* 取出当前通道的参数。 */

        if (3 == i && 0 == field->length) /* 透明度通道可以省略。 */
            continue; /* 没有透明度时像素中相应位保持零。 */
        if (0 == field->length || 16 < field->length || 0 != field->msb_right ||
            (uint64_t)field->offset + field->length > var->bits_per_pixel) /* 确保通道能安全缩放且位域完整。 */
            return 0; /* 不猜测反向位序或越界的色彩布局。 */
        field_mask = ((UINT32_C(1) << field->length) - 1) << field->offset; /* 建立当前通道在像素中的掩码。 */
        if (0 != (mask & field_mask)) /* 检查通道位域是否重叠。 */
            return 0; /* 重叠会破坏颜色，直接拒绝。 */
        mask |= field_mask; /* 把已验证的通道位加入掩码。 */
    }
    return 1; /* 几何、映射范围和颜色布局均可处理。 */
}

/* 作用  打开 fbdev 并按需要映射显存。
 * 输入  待填充的帧缓冲结构、设备路径和绘制标记。
 * 输出  成功填入设备参数和资源并返回 0，失败返回 -1。 */
int screen_fb_open(struct screen_fb *screen, const char *path, int draw)
{
    *screen = (struct screen_fb){.fd = -1, .base = MAP_FAILED}; /* 建立失败时也能清理的初始状态。 */
    screen->fd = open(path, (draw ? O_RDWR : O_RDONLY) | O_CLOEXEC); /* 报告模式只以只读方式打开设备。 */
    if (0 > screen->fd) { /* 显示设备可能不存在或访问受限。 */
        perror(path); /* 保留实际设备路径及 errno。 */
        return -1; /* 此时没有资源需要清理。 */
    }
    if (0 > ioctl(screen->fd, FBIOGET_FSCREENINFO, &screen->fix)) { /* 取得显存大小、行宽与像素类型。 */
        perror("FBIOGET_FSCREENINFO"); /* 报告固定参数的查询错误。 */
        goto out; /* 关闭已经打开的设备。 */
    }
    if (0 > ioctl(screen->fd, FBIOGET_VSCREENINFO, &screen->var)) { /* 取得分辨率、位置与颜色位域。 */
        perror("FBIOGET_VSCREENINFO"); /* 报告可变参数的查询错误。 */
        goto out; /* 关闭已经打开的设备。 */
    }
    printf("FrameBuffer %s: %ux%u, %u bpp, stride=%u, offset=%u,%u, memory=%u\n", path,
           screen->var.xres, screen->var.yres, screen->var.bits_per_pixel, screen->fix.line_length,
           screen->var.xoffset, screen->var.yoffset, screen->fix.smem_len); /* 输出该设备当前实际参数，偏移单位为像素。 */
    printf("像素位域起始位及长度 R=%u/%u G=%u/%u B=%u/%u A=%u/%u，type=%u，visual=%u\n",
           screen->var.red.offset, screen->var.red.length, screen->var.green.offset, screen->var.green.length,
           screen->var.blue.offset, screen->var.blue.length, screen->var.transp.offset, screen->var.transp.length,
           screen->fix.type, screen->fix.visual); /* 输出颜色布局，便于核对通道顺序。 */
    if (!screen_fb_supported(screen)) { /* 映射和绘图前验证报告的显存布局。 */
        fprintf(stderr, "当前 FrameBuffer 参数超出程序支持范围。\n"); /* 让接屏时能根据上面的实测参数定位。 */
        goto out; /* 保持屏幕内容原样并释放设备。 */
    }
    if (draw) { /* 只有请求输出测试图时才映射显存。 */
        screen->base = mmap(NULL, screen->fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, screen->fd, 0); /* 面板需要先读取原画面，退出时再写回。 */
        if (MAP_FAILED == screen->base) { /* 检查显存映射是否成功。 */
            perror("mmap framebuffer"); /* 保留内核拒绝映射的原因。 */
            goto out; /* 设备仍需要关闭。 */
        }
    }
    return 0; /* 所需资源已取得，由调用方成对释放。 */
out:
    screen_fb_close(screen); /* 统一释放已取得的资源。 */
    return -1; /* 退出并保留上面打印的具体诊断。 */
}

/* 作用  按设备位域换算一个颜色分量。
 * 输入  8 位颜色值和位域描述。
 * 输出  返回移至目标位域的像素分量。 */
static uint32_t screen_fb_channel(unsigned int value, const struct fb_bitfield *field)
{
    uint32_t max; /* 保存该通道能表示的最大值。 */

    if (0 == field->length) /* 可选透明度通道长度可能为零。 */
        return 0; /* 没有通道时不使用驱动给出的位移。 */
    max = (UINT32_C(1) << field->length) - 1; /* 颜色位域已限制在 1 至 16 位内。 */
    return ((value * max + 127) / 255) << field->offset; /* 把 8 位颜色四舍五入缩放到目标位域。 */
}

/* 作用  按实际像素格式向显存绘制测试图。
 * 输入  已映射的帧缓冲。
 * 输出  原地写入测试图，无返回值。 */
void screen_fb_pattern(const struct screen_fb *screen)
{
    static const unsigned int rgb[] = {0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000}; /* 按从左到右的顺序显示常用测试色。 */
    const struct fb_var_screeninfo *var = &screen->var; /* 使用打开时已经核验的像素格式。 */
    unsigned int bytes = var->bits_per_pixel / 8; /* 每个像素在显存中占用的字节数。 */
    uint32_t colors[sizeof(rgb) / sizeof(rgb[0])]; /* 将色条颜色预先转换为实际像素格式。 */
    uint32_t pixel, x, y; /* 坐标相对于可见区域。 */
    size_t i, byte; /* 遍历色表及单个像素的字节。 */
    unsigned char *dst; /* 指向当前写入的像素位置。 */

    for (i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) /* 格式固定，每个颜色只转换一次。 */
        colors[i] = screen_fb_channel((rgb[i] >> 16) & 255, &var->red) |
                    screen_fb_channel((rgb[i] >> 8) & 255, &var->green) |
                    screen_fb_channel(rgb[i] & 255, &var->blue) |
                    screen_fb_channel(255, &var->transp); /* 有透明度位域时将测试图设为全不透明。 */
    for (y = 0; y < var->yres; y++) { /* 按显存行距定位每一行。 */
        dst = screen->base + (size_t)(y + var->yoffset) * screen->fix.line_length + (size_t)var->xoffset * bytes; /* 保留虚拟页偏移和行尾填充。 */
        for (x = 0; x < var->xres; x++) { /* 只填充 FrameBuffer 当前可见像素。 */
            i = (uint64_t)x * (sizeof(colors) / sizeof(colors[0])) / var->xres; /* 将像素横坐标映射到色条索引。 */
            if (0 == x || x == var->xres - 1 || 0 == y || y == var->yres - 1) /* 单像素边框用于观察裁切。 */
                i = 0; /* 外框固定使用白色。 */
            else if ((x == var->xres / 2 && y >= var->yres / 4 && y < var->yres - var->yres / 4) ||
                     (y == var->yres / 2 && x >= var->xres / 4 && x < var->xres - var->xres / 4)) /* 在中央绘制定位十字。 */
                i = 7; /* 十字固定使用黑色。 */
            pixel = colors[i]; /* 取已经按通道位域转换的颜色。 */
            for (byte = 0; byte < bytes; byte++) /* 按 AArch64 小端顺序写入，允许非对齐的 24 位像素。 */
                *dst++ = (unsigned char)(pixel >> (byte * 8)); /* 每次只写当前像素的一个字节。 */
        }
    }
}

/* 作用  解除显存映射并关闭帧缓冲设备。
 * 输入  待关闭的帧缓冲结构。
 * 输出  成功返回 0，资源释放失败返回 -1。 */
int screen_fb_close(struct screen_fb *screen)
{
    int ret = 0; /* 记录是否有资源释放失败。 */

    if (MAP_FAILED != screen->base && 0 > munmap(screen->base, screen->fix.smem_len)) { /* 先撤销已经建立的显存映射。 */
        perror("munmap framebuffer"); /* 报告映射释放错误。 */
        ret = -1; /* 仍继续关闭设备描述符。 */
    }
    if (0 <= screen->fd && 0 > close(screen->fd)) { /* 只关闭成功打开的设备。 */
        perror("close framebuffer"); /* 报告关闭设备时出现的错误。 */
        ret = -1; /* 将故障返回给测试程序。 */
    }
    screen->base = MAP_FAILED; /* 清除已释放的映射记录。 */
    screen->fd = -1; /* 清除旧描述符，防止意外重复关闭。 */
    return ret; /* 向调用方传递清理结果。 */
}
