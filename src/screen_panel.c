#include <errno.h> /* 处理系统调用失败与中断。 */
#include <locale.h> /* 使用 UTF-8 解释界面文本。 */
#include <poll.h> /* 同时等候触摸与终端输入。 */
#include <stdio.h> /* 为预览文件写入行数据，并格式化时长。 */
#include <stdlib.h> /* 分配以及释放固定大小的界面缓冲。 */
#include <string.h> /* 支持读取文本字节长度。 */
#include <unistd.h> /* 读取终端字符。 */
#include <wchar.h> /* 将 UTF-8 文本转成 FreeType 需要的字符编号。 */
#include <ft2build.h> /* FreeType 的公共入口。 */
#include FT_FREETYPE_H /* 声明字形及字库操作。 */
#include "screen_archive.h" /* 只读枚举已完成的 WAV。 */
#include "screen_panel.h" /* 声明界面入口。 */
#include "screen_touch.h" /* 读取 Linux 原生触摸事件。 */

#define PANEL_WIDTH 1024 /* 逻辑画布宽度，单位像素。 */
#define PANEL_HEIGHT 600 /* 逻辑画布高度，单位像素。 */
#define PANEL_PAGE 5U /* 每页最多显示五条，保留触摸空间。 */
#define PANEL_CAPACITY 64U /* 限制在内存中保留的最近录音。 */

enum panel_action { PANEL_NONE, PANEL_PREV, PANEL_NEXT, PANEL_REFRESH, PANEL_QUIT }; /* 输入和按钮都只产生这些操作。 */

struct panel_button {
    int x, y, width, height; /* 统一用逻辑像素表示位置和点击范围。 */
    const char *label; /* 按钮显示的中文名称。 */
    enum panel_action action; /* 触发时使用相同的操作值。 */
};

static const struct panel_button buttons[] = {
    {40, 512, 172, 58, "上一页", PANEL_PREV}, /* 查看更新的录音。 */
    {228, 512, 172, 58, "下一页", PANEL_NEXT}, /* 查看较旧的录音。 */
    {416, 512, 172, 58, "刷新", PANEL_REFRESH}, /* 重读录音根目录。 */
    {812, 512, 172, 58, "退出", PANEL_QUIT} /* 退出界面并释放显示资源。 */
};

struct screen_panel {
    FT_Library library; /* 字库句柄只在主线程使用。 */
    FT_Face face; /* 当前选择的中文字体。 */
    struct screen_touch touch; /* 没有指定设备时仍可在终端操作。 */
    const char *root; /* 引用 main 的录音目录参数。 */
    struct screen_recording items[PANEL_CAPACITY]; /* 记录最新的已完成录音。 */
    size_t first, count; /* 当前页起点及缓存条目数。 */
    int archive_error; /* 目录读取失败时显示提示。 */
    uint32_t pixels[PANEL_WIDTH * PANEL_HEIGHT]; /* 在内存完成绘图后再复制到屏幕。 */
};

static void panel_refresh(struct screen_panel *panel)
{
    panel->archive_error = 0 > screen_archive_read(panel->root, panel->items, PANEL_CAPACITY, &panel->count); /* 重新扫描已完成录音。 */
    if (panel->archive_error) /* 归档访问失败时保留系统原因。 */
        perror(panel->root); /* 在终端输出实际错误。 */
    if (panel->first >= panel->count) /* 文件可能被移动，保证页首仍有效。 */
        panel->first = panel->count ? (panel->count - 1) / PANEL_PAGE * PANEL_PAGE : 0; /* 有数据时最多回到最后一页。 */
}

static void panel_rect(struct screen_panel *panel, int x, int y, int width, int height, uint32_t color)
{
    int row, column; /* 逐行填充布局中给出的矩形。 */

    for (row = y; row < y + height; row++) /* 所有布局常量位于逻辑画布内。 */
        for (column = x; column < x + width; column++) /* 每个像素覆盖当前卡片的底色。 */
            panel->pixels[row * PANEL_WIDTH + column] = color; /* 色值按 XRGB8888 记录。 */
}

static uint32_t panel_blend(uint32_t foreground, uint32_t background, unsigned int alpha)
{
    uint32_t color = 0; /* 合成红、绿、蓝三个颜色通道。 */
    unsigned int shift, front, back; /* 保存各 8 位颜色通道的值。 */

    for (shift = 0; shift <= 16; shift += 8) { /* 从蓝色开始，依次合成绿色和红色。 */
        front = (foreground >> shift) & 255U; /* 取出字形颜色。 */
        back = (background >> shift) & 255U; /* 取出当前背景色。 */
        color |= ((front * alpha + back * (255U - alpha)) / 255U) << shift; /* 根据字形覆盖率混合像素。 */
    }
    return color; /* 返回完整的 XRGB 像素。 */
}

static void panel_text(struct screen_panel *panel, int x, int baseline, unsigned int size, uint32_t color, const char *text)
{
    mbstate_t state = {0}; /* 各段独立的 UTF-8 解码状态。 */
    size_t remaining = strlen(text), consumed; /* 防止字符解码越过文本末尾。 */
    wchar_t character; /* FreeType 需要转换后的 Unicode 编号。 */
    FT_GlyphSlot glyph; /* 字形指针由字体对象管理。 */
    unsigned int row, column, alpha; /* 当前字形灰度图的坐标和覆盖率。 */
    int dest_x, dest_y; /* 字形像素在整张画布中的坐标。 */
    uint32_t *pixel; /* 指向实际要混色的像素。 */

    if (0 != FT_Set_Pixel_Sizes(panel->face, 0, size)) /* 相同字体按照各区域设定像素大小。 */
        return; /* 不能设置字体大小时保持已有画面。 */
    while (0 < remaining && x < PANEL_WIDTH) { /* 弃掉超出一行宽度的尾部字符。 */
        consumed = mbrtowc(&character, text, remaining, &state); /* 将一个 UTF-8 字符转换为编号。 */
        if (0 == consumed || consumed > remaining) /* 非法或未结束的输入不进入字体库。 */
            break; /* 保留已绘制的文本。 */
        text += consumed; /* 略过已确认的字符。 */
        remaining -= consumed; /* 计算剩余的字节数。 */
        if (0 != FT_Load_Char(panel->face, (FT_ULong)character, FT_LOAD_RENDER)) /* 通过 FreeType 加载并光栅化。 */
            continue; /* 单个字形失败不破坏整张界面。 */
        glyph = panel->face->glyph; /* 当前字形在下次加载前有效。 */
        if (FT_PIXEL_MODE_GRAY == glyph->bitmap.pixel_mode && 0 < glyph->bitmap.pitch && 256 == glyph->bitmap.num_grays) { /* 适配常用灰度字体。 */
            for (row = 0; row < glyph->bitmap.rows; row++) { /* 从上到下绘制字形。 */
                dest_y = baseline - glyph->bitmap_top + (int)row; /* 使用基线固定一行里各字的位置。 */
                if (0 > dest_y || PANEL_HEIGHT <= dest_y) /* 顶部和底部均裁到画布。 */
                    continue; /* 跳过整行越界的字形像素。 */
                for (column = 0; column < glyph->bitmap.width; column++) { /* 按字库步长读取每个灰度像素。 */
                    dest_x = x + glyph->bitmap_left + (int)column; /* 根据字体的左边距调整显示位置。 */
                    if (0 > dest_x || PANEL_WIDTH <= dest_x) /* 裁除超出屏幕两侧的像素。 */
                        continue; /* 不访问画布之外。 */
                    alpha = glyph->bitmap.buffer[(size_t)row * (size_t)glyph->bitmap.pitch + column]; /* 读取零到 255 的覆盖率。 */
                    if (0 == alpha) /* 透明处保持原底色。 */
                        continue; /* 不做无用的混色。 */
                    pixel = &panel->pixels[dest_y * PANEL_WIDTH + dest_x]; /* 找到当前像素。 */
                    *pixel = panel_blend(color, *pixel, alpha); /* 写回抗锯齿后的结果。 */
                }
            }
        }
        x += (int)(glyph->advance.x / 64); /* FreeType 的步进单位是 1/64 像素。 */
    }
}

static int panel_enabled(const struct screen_panel *panel, enum panel_action action)
{
    if (PANEL_PREV == action) /* 第一页前面没有更近的录音。 */
        return 0 < panel->first; /* 页面按钮只在可翻页时可用。 */
    if (PANEL_NEXT == action) /* 检查下一页是否还有数据。 */
        return panel->first + PANEL_PAGE < panel->count; /* 最后一页禁用下一页。 */
    return 1; /* 刷新和退出始终可用。 */
}

static void panel_draw(struct screen_panel *panel)
{
    char text[96]; /* 保存已格式化的页号、日期和时长文本。 */
    const struct screen_recording *item; /* 当前需要显示的录音行。 */
    const struct panel_button *button; /* 本轮绘制的按钮。 */
    size_t i; /* 遍历当前页和底部操作。 */
    int y, enabled; /* 当前行位置和按钮可用状态。 */

    panel_rect(panel, 0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x101820); /* 清空画布并设置背景。 */
    panel_rect(panel, 40, 38, 5, 40, 0x63dec4); /* 用细色线标记标题区域。 */
    panel_text(panel, 59, 68, 32, 0xedf4f7, "录音记录"); /* 显示当前界面名称。 */
    if (panel->archive_error) { /* 目录读取异常时直观提示。 */
        panel_text(panel, 59, 103, 18, 0xffb681, "部分录音目录无法读取"); /* 可在终端查看具体错误。 */
    } else if (0 < panel->count) { /* 有录音时显示当前页和总页数。 */
        snprintf(text, sizeof(text), "第 %zu / %zu 页", panel->first / PANEL_PAGE + 1, (panel->count - 1) / PANEL_PAGE + 1); /* 页数从一开始。 */
        panel_text(panel, 59, 103, 18, 0x98a9b7, text); /* 将页号放在标题下。 */
    }
    if (0 == panel->count) { /* 空归档也能正常使用界面。 */
        panel_rect(panel, 40, 130, 944, 344, 0x182630); /* 给列表留出稳定的显示区域。 */
        panel_text(panel, 70, 185, 25, 0xedf4f7, "暂无已完成的录音"); /* 告知用户当前没有可查文件。 */
    }
    for (i = 0; i < PANEL_PAGE && panel->first + i < panel->count; i++) { /* 逐行绘制本页的最新录音。 */
        item = &panel->items[panel->first + i]; /* 从已排序的列表选择本行记录。 */
        y = 130 + (int)i * 70; /* 相邻两项之间保留 10 像素间距。 */
        panel_rect(panel, 40, y, 944, 60, 0x182630); /* 背景卡片与页面底色分开。 */
        snprintf(text, sizeof(text), "%.4s-%.2s-%.2s   %.2s:%.2s:%.2s   #%s", item->name, item->name + 4,
                 item->name + 6, item->name + 9, item->name + 11, item->name + 13, item->name + 16); /* 拆分固定格式日期、时间和编号。 */
        panel_text(panel, 62, y + 39, 24, 0xedf4f7, text); /* 将录音的日期和时间放在左边。 */
        snprintf(text, sizeof(text), "%u:%02u.%02u", item->duration_ms / 60000U,
                 (item->duration_ms / 1000U) % 60U, (item->duration_ms / 10U) % 100U); /* 显示分钟、秒和百分之一秒。 */
        panel_text(panel, 824, y + 38, 24, 0x63dec4, text); /* 用亮色在右边显示音频时长。 */
    }
    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) { /* 复用同一个按钮表处理绘制与点击。 */
        button = &buttons[i]; /* 读取当前按钮的区域和标题。 */
        enabled = panel_enabled(panel, button->action); /* 判断当前页是否能使用这个操作。 */
        panel_rect(panel, button->x, button->y, button->width, button->height, enabled ? 0x24463f : 0x202a34); /* 灰色对应不可用操作。 */
        panel_text(panel, button->x + 19, button->y + 37, 23, enabled ? 0xedf4f7 : 0x778794, button->label); /* 按钮保持清晰的文字标签。 */
    }
}

static enum panel_action panel_click(int x, int y)
{
    size_t i; /* 在固定按钮表里寻找命中项。 */
    const struct panel_button *b; /* 当前比较的按钮。 */

    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) { /* 点击范围直接沿用绘图坐标。 */
        b = &buttons[i]; /* 读取按钮矩形。 */
        if (x >= b->x && x < b->x + b->width && y >= b->y && y < b->y + b->height) /* 点击必须处在按钮内部。 */
            return b->action; /* 交给主循环决定操作是否可用。 */
    }
    return PANEL_NONE; /* 空白位置不会改变页面。 */
}

static enum panel_action panel_key(char key)
{
    switch (key) { /* 终端操作与触摸调用同一套界面动作。 */
    case 'p': return PANEL_PREV; /* p 表示上一页。 */
    case 'n': return PANEL_NEXT; /* n 表示下一页。 */
    case 'r': return PANEL_REFRESH; /* r 表示刷新文件夹。 */
    case 'q': return PANEL_QUIT; /* q 表示退出。 */
    default: return PANEL_NONE; /* 忽略终端回车等其他字符。 */
    }
}

int screen_panel_open(struct screen_panel **result, const char *root, const char *font, const char *touch)
{
    struct screen_panel *panel; /* 初始化完成后才把指针交给 main。 */
    FT_Error error; /* FreeType 返回自己的库错误码。 */

    *result = NULL; /* 失败时不暴露半初始化状态。 */
    if (NULL == setlocale(LC_CTYPE, "C.UTF-8")) { /* 中文界面固定以 UTF-8 解码。 */
        fprintf(stderr, "系统没有 C.UTF-8 字符环境。\n"); /* 避免将字节错误解释为字符。 */
        return -1; /* 调用方可先检查系统语言环境。 */
    }
    panel = calloc(1, sizeof(*panel)); /* 一次分配固定画布和界面状态。 */
    if (NULL == panel) { /* 保留分配失败原因。 */
        perror("calloc screen panel"); /* 使用系统调用的错误。 */
        return -1; /* 没有已取得的资源。 */
    }
    panel->touch.fd = -1; /* 标记触摸设备还没有打开。 */
    panel->root = root; /* 保留录音目录参数。 */
    error = FT_Init_FreeType(&panel->library); /* 先初始化 FreeType 库。 */
    if (0 == error) /* 库初始化成功才打开字体文件。 */
        error = FT_New_Face(panel->library, font, 0, &panel->face); /* TTC 使用第一个字体。 */
    if (0 == error) /* 中文文字需要 Unicode 编码表。 */
        error = FT_Select_Charmap(panel->face, FT_ENCODING_UNICODE); /* 让加载字形按 Unicode 码位查找。 */
    if (0 != error || 0 == FT_Get_Char_Index(panel->face, 0x5f55)) { /* 检查字体至少包含标题所需的「录」。 */
        fprintf(stderr, "无法加载可用的中文字体 %s，FreeType 错误码 %d。\n", font, error); /* 报告字体路径与库错误。 */
        goto fail; /* 释放已经取得的字体对象。 */
    }
    if (NULL != touch && 0 > screen_touch_open(&panel->touch, touch)) { /* 只有明确指定设备才打开触摸。 */
        perror(touch); /* 提示输入节点或权限问题。 */
        goto fail; /* 不进入没有预期输入的界面。 */
    }
    panel_refresh(panel); /* 启动时加载一次已完成录音。 */
    *result = panel; /* 将完整状态交由调用者管理。 */
    return 0; /* 界面可在 HDMI 或离屏缓冲上绘制。 */
fail:
    screen_panel_close(panel); /* 回收已初始化资源。 */
    return -1; /* 界面未启动。 */
}

void screen_panel_close(struct screen_panel *panel)
{
    if (NULL == panel) /* 未创建时无需释放。 */
        return; /* 支持主程序集中清理。 */
    screen_touch_close(&panel->touch); /* 先关闭输入。 */
    if (NULL != panel->face) /* 失败时可能没有取得字体。 */
        FT_Done_Face(panel->face); /* 字体必须在库之前释放。 */
    if (NULL != panel->library) /* 库初始化可能失败。 */
        FT_Done_FreeType(panel->library); /* 归还 FreeType 资源。 */
    free(panel); /* 最后释放画布所在的内存。 */
}

void screen_panel_paint(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height)
{
    unsigned int x, y, sx, sy; /* 对应物理像素和逻辑像素。 */
    uint32_t *row; /* 每行实际起点由 DRM 步长决定。 */

    panel_draw(panel); /* 先在固定尺寸的逻辑画布上完成绘制。 */
    for (y = 0; y < height; y++) { /* 按当前 HDMI 模式缩放到实际纵向分辨率。 */
        row = pixels + (size_t)y * (pitch / sizeof(*row)); /* 显存行尾填充保持不变。 */
        sy = (unsigned int)((uint64_t)y * PANEL_HEIGHT / height); /* 使用最近邻坐标取样。 */
        for (x = 0; x < width; x++) { /* 只复制可见像素。 */
            sx = (unsigned int)((uint64_t)x * PANEL_WIDTH / width); /* 将物理横坐标映射到逻辑画布。 */
            row[x] = panel->pixels[sy * PANEL_WIDTH + sx]; /* 复制一个 XRGB 像素。 */
        }
    }
}

int screen_panel_preview(struct screen_panel *panel, const char *path)
{
    FILE *out; /* 预览文件使用带缓冲的标准 C 文件接口。 */
    uint8_t row[PANEL_WIDTH * 3]; /* PPM 每个像素依次写红、绿、蓝三字节。 */
    uint32_t color; /* 当前逻辑画布的 XRGB 像素。 */
    int x, y, ret = -1; /* 遍历整张预览图并判断写入状态。 */

    panel_draw(panel); /* 预览与实体屏使用相同的界面绘制函数。 */
    out = fopen(path, "wbx"); /* 创建新文件，避免覆盖用户已有文件。 */
    if (NULL == out) { /* 文件存在或无法写入时给出具体原因。 */
        perror(path); /* 输出实际的预览文件位置。 */
        return -1; /* 此时没有需要释放的文件。 */
    }
    if (0 > fprintf(out, "P6\n%d %d\n255\n", PANEL_WIDTH, PANEL_HEIGHT)) /* 写入标准 PPM 文件头。 */
        goto close_file; /* 文件头失败时仍关闭已经打开的文件。 */
    for (y = 0; y < PANEL_HEIGHT; y++) { /* 从第一行依次输出 RGB 数据。 */
        for (x = 0; x < PANEL_WIDTH; x++) { /* 将一个逻辑像素拆成三个颜色通道。 */
            color = panel->pixels[y * PANEL_WIDTH + x]; /* 取得本行中当前像素。 */
            row[x * 3] = (uint8_t)(color >> 16); /* 红色位于第 16 至 23 位。 */
            row[x * 3 + 1] = (uint8_t)(color >> 8); /* 绿色位于第 8 至 15 位。 */
            row[x * 3 + 2] = (uint8_t)color; /* 蓝色位于最低的 8 位。 */
        }
        if (sizeof(row) != fwrite(row, 1, sizeof(row), out)) /* 检查整行有没有完整写出。 */
            goto close_file; /* 保留不完整输出，并通过返回码提示。 */
    }
    ret = 0; /* 所有行都交给了标准 I/O。 */
close_file:
    if (0 > fclose(out)) /* 关闭时仍可能发生缓冲区写入错误。 */
        ret = -1; /* 不能报告成功输出。 */
    if (0 > ret) /* 在出现写入失败时输出可定位提示。 */
        fprintf(stderr, "预览图没有写完整：%s\n", path); /* 让用户能识别留下的未完成文件。 */
    else /* 图像完整生成后汇报当前测试数据量。 */
        printf("预览图 %dx%d，已完成录音 %zu 条。\n", PANEL_WIDTH, PANEL_HEIGHT, panel->count); /* 便于无屏幕验证界面输入。 */
    return ret; /* 由命令行转换为进程退出码。 */
}

int screen_panel_loop(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height, const volatile sig_atomic_t *stop)
{
    struct pollfd fds[2] = {{.fd = -1, .events = POLLIN}, {.fd = -1, .events = POLLIN}}; /* 同时处理触摸和终端。 */
    enum panel_action action; /* 保存一次输入事件转换成的操作。 */
    int ret, x, y; /* poll 结果和逻辑触摸位置。 */
    char key; /* 每次读一个终端控制字符。 */
    ssize_t count; /* 判断终端读取是否成功。 */

    fds[0].fd = panel->touch.fd; /* 未指定触摸时 poll 自动忽略负数描述符。 */
    if (isatty(STDIN_FILENO)) /* 普通终端可用键盘交互。 */
        fds[1].fd = STDIN_FILENO; /* 不把管道数据误当成按键。 */
    puts("录音列表已启动。终端输入 p / n / r / q 后回车可翻页、刷新或退出。"); /* 告知无触摸时的备用操作。 */
    fflush(stdout); /* SSH 终端立即显示操作说明。 */
    while (!*stop) { /* 主线程等待输入，界面只在状态变化时重绘。 */
        ret = poll(fds, 2, 250); /* 保留有限等待，及时响应退出信号。 */
        if (0 > ret && EINTR == errno) /* 信号到达后重新检查退出状态。 */
            continue; /* 不将用户退出当作设备错误。 */
        if (0 > ret) { /* 非信号中断的等待失败。 */
            perror("poll screen panel"); /* 显示系统错误。 */
            return -1; /* 上层恢复 HDMI 并回收资源。 */
        }
        if (0 == ret) /* 没有事件时画面保持原状态。 */
            continue; /* 继续等待下一次输入。 */
        action = PANEL_NONE; /* 每次循环只处理当前输入。 */
        if (0 != (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) { /* 拔掉 USB 或权限异常时停用触摸。 */
            fds[0].fd = -1; /* 保留已可用的终端控制。 */
            fprintf(stderr, "触摸设备已断开。\n"); /* 接屏联调时可看到输入状态。 */
        } else if (0 != (fds[0].revents & POLLIN)) { /* 已有新触摸事件可读。 */
            ret = screen_touch_read(&panel->touch, PANEL_WIDTH, PANEL_HEIGHT, &x, &y); /* 直接映射到绘制使用的逻辑画布。 */
            if (0 < ret) /* 只有新的按下动作才参与命中检测。 */
                action = panel_click(x, y); /* 把像素坐标转换成同一套按钮动作。 */
            else if (0 > ret) { /* 输入节点返回读错误。 */
                perror("read touch event"); /* 输出实际原因。 */
                fds[0].fd = -1; /* 防止同一故障重复触发。 */
            }
        }
        if (PANEL_NONE == action && 0 != (fds[1].revents & POLLIN)) { /* 触摸无动作时再处理终端。 */
            count = read(fds[1].fd, &key, 1); /* 当前终端仍保持正常的回车输入方式。 */
            if (1 == count) /* 确认读到了一个命令字符。 */
                action = panel_key(key); /* 转成统一操作。 */
            else if (0 == count || EINTR != errno) /* 终端结束或有实际读错误。 */
                fds[1].fd = -1; /* 停止监听已失效的终端。 */
        } else if (0 != (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL))) { /* SSH 退出等情况不再等待终端。 */
            fds[1].fd = -1; /* 实体触摸仍可继续使用。 */
        }
        if (PANEL_QUIT == action) /* 两种输入都可主动结束界面。 */
            break; /* 调用者统一恢复 HDMI 输出状态。 */
        if (PANEL_NONE == action || !panel_enabled(panel, action)) /* 空白触点和禁用按钮不会重绘。 */
            continue; /* 回到事件等待。 */
        if (PANEL_PREV == action) /* 向更新的录音翻页。 */
            panel->first -= PANEL_PAGE; /* 可用性已确认，不会下溢。 */
        else if (PANEL_NEXT == action) /* 向较旧的录音翻页。 */
            panel->first += PANEL_PAGE; /* 更新本页第一条。 */
        else /* 刷新时重新读磁盘中的目录。 */
            panel_refresh(panel); /* 数据若减少则自动回到可用页。 */
        screen_panel_paint(panel, pixels, pitch, width, height); /* 仅当有效操作改变界面时重画。 */
    }
    return 0; /* 用户正常退出或收到结束信号。 */
}
