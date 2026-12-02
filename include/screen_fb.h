#ifndef SMARTGLASS_SCREEN_FB_H
#define SMARTGLASS_SCREEN_FB_H

#include <linux/fb.h> /* 使用 Linux 原生屏幕参数。 */

struct screen_fb {
    int fd; /* 持有该 FrameBuffer 设备的文件描述符。 */
    unsigned char *base; /* 仅绘图模式持有显存映射。 */
    struct fb_fix_screeninfo fix; /* 保存每行字节数和显存长度。 */
    struct fb_var_screeninfo var; /* 保存分辨率、偏移及颜色位域。 */
};

int screen_fb_open(struct screen_fb *screen, const char *path, int draw); /* 查询参数，按需要映射显存。 */
void screen_fb_pattern(const struct screen_fb *screen); /* 在可见区域绘制色条和定位标记。 */
int screen_fb_close(struct screen_fb *screen); /* 先撤销映射，再关闭设备。 */

#endif
