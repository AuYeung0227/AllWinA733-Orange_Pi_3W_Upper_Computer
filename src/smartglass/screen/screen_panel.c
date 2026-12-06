#include <errno.h> /* 处理系统调用失败与中断。 */
#include <locale.h> /* 使用 UTF-8 解释界面文本。 */
#include <limits.h> /* 限制人物编号。 */
#include "screen_enroll.h" /* 后台登记独占蓝牙通知。 */
#include "screen_dialogue.h" /* 对话详情、后台状态和逐句回听。 */
#include <poll.h> /* 同时等候触摸与终端输入。 */
#include <stdio.h> /* 为预览文件写入行数据，并格式化时长。 */
#include <stdlib.h> /* 分配以及释放固定大小的界面缓冲。 */
#include <sys/file.h> /* 防止两个面板同时覆盖同一块显存。 */
#include <string.h> /* 支持读取文本字节长度。 */
#include <unistd.h> /* 读取终端字符。 */
#include <wchar.h> /* 将 UTF-8 文本转成 FreeType 需要的字符编号。 */
#include <ft2build.h> /* FreeType 的公共入口。 */
#include FT_FREETYPE_H /* 声明字形及字库操作。 */
#include "screen_archive.h" /* 只读枚举已完成的 WAV。 */
#include "screen_fb.h" /* 复用驱动参数校验与显存映射。 */
#include "screen_panel.h" /* 声明界面入口。 */
#include "screen_playback.h" /* 播放归档 WAV 不占用界面循环。 */
#include "screen_receiver.h" /* 实时接收继续使用原 C 后台。 */
#include "screen_touch.h" /* 读取 Linux 原生触摸事件。 */

#define PANEL_WIDTH 1024 /* 逻辑画布宽度，单位像素。 */
#define PANEL_HEIGHT 600 /* 逻辑画布高度，单位像素。 */
#define PANEL_PAGE 5U /* 每页最多显示五条，保留触摸空间。 */
#define PANEL_CAPACITY 64U /* 限制在内存中保留的最近录音。 */
#define PANEL_ROW_TOP 130 /* 录音列表第一行的逻辑纵坐标。 */
#define PANEL_ROW_STEP 70 /* 相邻录音行的纵向间距。 */
#define PANEL_ROW_HEIGHT 60 /* 每行的可点击高度，单位像素。 */

enum panel_action {
    PANEL_NONE, PANEL_PREV, PANEL_NEXT, PANEL_REFRESH, PANEL_PLAY_STOP, PANEL_LINK, PANEL_START, PANEL_STOP, PANEL_QUIT,
    PANEL_ENROLL, PANEL_BACK, PANEL_SLOT1, PANEL_SLOT2, PANEL_SLOT3, PANEL_SLOT4, PANEL_PERSON_DOWN, PANEL_PERSON_UP, PANEL_REPLACE, PANEL_ENROLL_GO, PANEL_ENROLL_LISTEN, /* 登记页动作。 */
    PANEL_PLAY_FIRST, PANEL_PLAY_LAST = PANEL_PLAY_FIRST + PANEL_PAGE - 1,
    PANEL_DETAIL_FIRST,PANEL_DETAIL_LAST=PANEL_DETAIL_FIRST+PANEL_PAGE-1 /* 每个列表条目可查看识别进度。 */
}; /* 触摸和键盘使用同一组操作值。 */

struct panel_button {
    int x, y, width, height; /* 统一用逻辑像素表示位置和点击范围。 */
    const char *label; /* 按钮显示的中文名称。 */
    enum panel_action action; /* 触发时使用相同的操作值。 */
};

static const struct panel_button buttons[] = {
    {40, 512, 104, 58, "上一页", PANEL_PREV}, /* 查看更新的录音。 */
    {156, 512, 104, 58, "下一页", PANEL_NEXT}, /* 查看较旧的录音。 */
    {272, 512, 104, 58, "刷新", PANEL_REFRESH}, /* 重读录音根目录。 */
    {388, 512, 112, 58, "停播放", PANEL_PLAY_STOP}, /* 只停止本地扬声器。 */
    {512, 512, 104, 58, "连接", PANEL_LINK}, /* 接收已经运行时可断开本机。 */
    {628, 512, 112, 58, "开始录音", PANEL_START}, /* 用户明确向眼镜发出开始请求。 */
    {752, 512, 112, 58, "停止录音", PANEL_STOP}, /* 结束眼镜录音请求与本地退出互相独立。 */
    {876, 512, 108, 58, "退出", PANEL_QUIT} /* 退出界面并释放显示资源。 */
};

struct screen_panel {
    FT_Library library; /* 字库句柄只在主线程使用。 */
    FT_Face face; /* 当前选择的中文字体。 */
    struct screen_touch touch; /* 没有指定设备时仍可在终端操作。 */
    struct screen_receiver receiver; /* 面板独自拥有的实时接收子进程。 */
    struct screen_playback playback; /* 按用户选中的 WAV 单独播放。 */
    struct screen_enroll enroll; /* 后台任务、槽位及人物选择。 */
    int enrollment_page,draw_second; /* 登记页面和倒计时刷新。 */
    struct screen_dialogue dialogue; /* 只保存当前录音的文字和时间。 */
    struct screen_recording selected; /* 索引刷新不改变已打开的录音。 */
    int detail_page; /* 打开对话详情时单独处理触摸。 */
    int64_t last_check; /* 限制查询后台状态的频率。 */
    struct screen_panel_options options; /* 只转发用户传入的眼镜和许可。 */
    const char *root; /* 引用 main 的录音目录参数。 */
    struct screen_recording items[PANEL_CAPACITY]; /* 记录最新的已完成录音。 */
    size_t first, count; /* 当前页起点及缓存条目数。 */
    int archive_error; /* 目录读取失败时显示提示。 */
    uint32_t pixels[PANEL_WIDTH * PANEL_HEIGHT]; /* 在内存完成绘图后再复制到屏幕。 */
};

/* 作用  重新读取屏幕上的录音列表。
 * 输入  面板状态。
 * 输出  更新列表、分页及状态提示，无返回值。 */
static void panel_refresh(struct screen_panel *panel)
{
    panel->archive_error = 0 > screen_archive_read(panel->root, panel->items, PANEL_CAPACITY, &panel->count); /* 重新扫描已完成录音。 */
    if (panel->archive_error) /* 归档访问失败时保留系统原因。 */
        perror(panel->root); /* 在终端输出实际错误。 */
    if (panel->first >= panel->count) /* 文件可能被移动，保证页首仍有效。 */
        panel->first = panel->count ? (panel->count - 1) / PANEL_PAGE * PANEL_PAGE : 0; /* 有数据时最多回到最后一页。 */
}

/* 作用  在逻辑画布的可见范围内填充矩形。
 * 输入  面板、左上角、宽高及颜色。
 * 输出  修改目标区域的像素，无返回值。 */
static void panel_rect(struct screen_panel *panel, int x, int y, int width, int height, uint32_t color)
{
    int row, column; /* 逐行填充布局中给出的矩形。 */

    for (row = y; row < y + height; row++) /* 所有布局常量位于逻辑画布内。 */
        for (column = x; column < x + width; column++) /* 每个像素覆盖当前卡片的底色。 */
            panel->pixels[row * PANEL_WIDTH + column] = color; /* 色值按 XRGB8888 记录。 */
}

/* 作用  按字形覆盖率混合文字和背景颜色。
 * 输入  前景色、背景色及透明度。
 * 输出  返回混合后的像素颜色。 */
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

/* 作用  用 FreeType 把文字绘制到面板。
 * 输入  面板、起点、基线、字号、颜色及 UTF-8 文本。
 * 输出  修改画布上的字形像素，无返回值。 */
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

/* 作用  根据当前页面和运行状态判断操作是否可用。
 * 输入  面板状态和待判断的操作。
 * 输出  可执行返回非零，否则返回 0。 */
static int panel_enabled(const struct screen_panel *panel, enum panel_action action)
{
    if (panel->detail_page) { /* 详情翻页与播放独立于录音列表。 */
        if (action==PANEL_PREV) return panel->dialogue.first>0; /* 第一页不再后退。 */
        if (action==PANEL_NEXT) return panel->dialogue.first+PANEL_PAGE<panel->dialogue.count; /* 最后一页不越界。 */
        if (action>=PANEL_PLAY_FIRST && action<=PANEL_PLAY_LAST) return !panel->playback.pid && panel->dialogue.first+(size_t)(action-PANEL_PLAY_FIRST)<panel->dialogue.count; /* 只允许可见句。 */
        if (action==PANEL_START) return !panel->playback.pid; /* 该页的开始键播放整段。 */
        return action==PANEL_BACK || action==PANEL_PLAY_STOP || action==PANEL_REFRESH; /* 阻止快捷键在后台触发录音。 */
    }
    if (action>=PANEL_DETAIL_FIRST && action<=PANEL_DETAIL_LAST) return panel->first+(size_t)(action-PANEL_DETAIL_FIRST)<panel->count; /* 只打开存在的条目。 */
    if (PANEL_PREV == action) /* 第一页前面没有更近的录音。 */
        return 0 < panel->first; /* 页面按钮只在可翻页时可用。 */
    if (PANEL_NEXT == action) /* 检查下一页是否还有数据。 */
        return panel->first + PANEL_PAGE < panel->count; /* 最后一页禁用下一页。 */
    if (PANEL_PLAY_STOP == action) /* 播放任务可能已结束或在回收。 */
        return SCREEN_PLAYBACK_ACTIVE == panel->playback.state; /* 活跃时才发送本地停止。 */
    if (PANEL_LINK == action) /* 只有用户明确提供目标眼镜才支持连接。 */
        return NULL != panel->options.eye && SCREEN_LINK_CLOSING != panel->receiver.state; /* 回收期间不重复发起。 */
    if (PANEL_START == action || PANEL_STOP == action) { /* 开始和停止在会话准备后才可发送。 */
        if (SCREEN_LINK_READY != panel->receiver.state || 0 > panel->receiver.fd || SCREEN_CONTROL_PENDING == panel->receiver.control) /* 等待唯一在途命令的应答。 */
            return 0; /* 避免并发改变设备状态。 */
        return PANEL_STOP == action || 0 != panel->receiver.capture_allowed; /* 停止不需要开启采集，开始需要许可。 */
    }
    if (PANEL_PLAY_FIRST <= action && PANEL_PLAY_LAST >= action) /* 只有可见有效行才能启动回放。 */
        return 0 == panel->playback.pid && panel->first + (size_t)(action - PANEL_PLAY_FIRST) < panel->count; /* 暂不叠加多个播放器。 */
    return 1; /* 刷新和退出始终可用。 */
}

/* 作用  在面板上绘制录音、连接和播放等状态。
 * 输入  面板状态。
 * 输出  在画布上更新状态区域，无返回值。 */
static void panel_draw_status(struct screen_panel *panel)
{
    char text[96]; /* 拼接短状态与实际接收计数。 */
    const char *link = "蓝牙未连接", *control = ""; /* 准备好之前不显示录音已启动。 */
    const char *playback = "", *request; /* 分别表示本地声音和眼镜控制请求。 */

    if (NULL == panel->options.eye) /* 没有指定眼镜时仅本地使用。 */
        link = "未指定眼镜"; /* 禁止擅自选择附近的设备。 */
    else if (SCREEN_LINK_CONNECTING == panel->receiver.state) /* 后台正在发现、配对或握手。 */
        link = "蓝牙连接中"; /* 不把启动进程当成连接成功。 */
    else if (SCREEN_LINK_READY == panel->receiver.state) /* 后台确认接收就绪。 */
        link = "蓝牙接收已就绪"; /* 就绪只表示本机可以接收。 */
    else if (SCREEN_LINK_CLOSING == panel->receiver.state) /* 还在等待已有数据保存。 */
        link = "正在断开本机接收"; /* 眼镜可能仍独立工作。 */
    else if (SCREEN_LINK_FAILED == panel->receiver.state) /* 握手失败或会话意外结束。 */
        link = "蓝牙退出，查终端"; /* 真实失败原因保留在 SSH 终端。 */
    if (SCREEN_PLAYBACK_ACTIVE == panel->playback.state) /* 声卡打开与播放在子进程中完成。 */
        playback = "播放任务运行中"; /* 与收到眼镜声音区分。 */
    else if (SCREEN_PLAYBACK_STOPPING == panel->playback.state) /* 正在回收被停止的子进程。 */
        playback = "正在停止播放"; /* 还不能启动另一条录音。 */
    else if (SCREEN_PLAYBACK_ERROR == panel->playback.state) /* WAV 或声卡发生已报告错误。 */
        playback = "播放失败，查终端"; /* 提示到标准错误读取具体原因。 */
    panel_text(panel, 318, 68, 19, 0x98a9b7, playback); /* 本地播放提示单独占用一列。 */
    panel_text(panel, 594, 65, 21, 0x63dec4, link); /* 右侧显示实际连接状态。 */
    if (0 < panel->receiver.audio_count && SCREEN_LINK_READY == panel->receiver.state) { /* 只显示当前连接已经接受的接收通知。 */
        snprintf(text, sizeof(text), "%llu 包", panel->receiver.audio_count); /* 不从包数断言录音已完成。 */
        panel_text(panel, 875, 66, 17, 0x98a9b7, text); /* 接收数量靠墙显示。 */
    }
    request = SCREEN_CONTROL_START == panel->receiver.command ? "开始" : "停止"; /* 状态总是关联用户刚发出的请求。 */
    if (SCREEN_CONTROL_PENDING == panel->receiver.control) { /* 控制输入已排队或等待写入结果。 */
        snprintf(text, sizeof(text), "%s请求等待应答", request); /* 不提前显示录音状态。 */
        control = text; /* 下方统一绘制结果。 */
    } else if (SCREEN_CONTROL_ACK == panel->receiver.control) { /* 已收到写入响应，但设备业务状态未知。 */
        snprintf(text, sizeof(text), "%s写入已应答，设备状态未知", request); /* 应答和设备动作不混用。 */
        control = text; /* 提醒用户看实际音频和归档。 */
    } else if (SCREEN_CONTROL_ERROR == panel->receiver.control) { /* 失败或超时不自动重试。 */
        control = "请求未获确认"; /* 不假定错误后设备已停止。 */
    } else if (SCREEN_LINK_READY == panel->receiver.state && 0 == panel->receiver.capture_allowed) { /* 现代 OMI 固件关闭采集许可。 */
        control = "眼镜采集许可关闭"; /* 禁用开始，等用户明确决定授权。 */
    }
    panel_text(panel, 594, 97, 17, 0x98a9b7, control); /* 控制消息与连接状态分别显示。 */
}

/* 作用  绘制登记页按钮及选中状态。
 * 输入  面板、坐标、宽度、标签及选中标志。
 * 输出  写入按钮像素，无返回值。 */
static void enroll_button(struct screen_panel *p,int x,int y,int w,const char *label,int selected)
{
    panel_rect(p,x,y,w,58,selected?0x28665a:0x233741); /* 高亮当前选项。 */
    panel_text(p,x+12,y+37,21,0xedf4f7,label); /* 命中范围与文字位置相合。 */
}
/* 作用  绘制声纹登记页面。
 * 输入  当前面板及其登记状态。
 * 输出  更新登记页画布，无返回值。 */
static void draw_enrollment(struct screen_panel *p)
{
    char text[128]; /* 拼接编号和倒计时。 */
    struct screen_enroll *e=&p->enroll; /* 当前登记过程。 */
    panel_rect(p,0,0,PANEL_WIDTH,PANEL_HEIGHT,0x101820); /* 清除上次画布。 */
    panel_text(p,40,62,32,0xedf4f7,"声纹登记"); /* 显示用途。 */
    panel_text(p,40,114,21,0xaac1c6,"选择眼镜槽位"); /* 区分人物编号和眼镜槽。 */
    for (int i=1;i<=4;i++) { /* 与设备的四个槽位一一对应。 */
        snprintf(text,sizeof(text),"槽位 %d",i); /* 显示从一开始的槽号。 */
        enroll_button(p,40+(i-1)*180,135,160,text,e->slot==i); /* 当前选择高亮。 */
    }
    if (e->person) snprintf(text,sizeof(text),"复录人物 %04d",e->person); /* 已有人物保留编号。 */
    else strcpy(text,"新建人物"); /* 首次录入自动分配编号。 */
    panel_text(p,40,249,24,0xedf4f7,text); /* 显示本机人物。 */
    enroll_button(p,320,205,100,"上一个",0); /* 选择上一编号。 */
    enroll_button(p,435,205,100,"下一个",0); /* 选择下一编号。 */
    enroll_button(p,40,282,270,e->replace?"允许替换已占用槽位":"保护已占用槽位",e->replace); /* 明确是否替换。 */
    panel_text(p,40,397,23,0x65ddc5,e->status[0]?e->status:"准备好后请单人对眼镜说话 20 秒"); /* 报告准备和结果。 */
    if (e->started) { /* 眼镜确认后才开始显示倒计时。 */
        int left=20-(int)((screen_mono_ms()-e->start_ms)/1000); /* 按单调时钟计时。 */
        snprintf(text,sizeof(text),"采集中，剩余 %d 秒",left>0?left:0); /* 不显示负秒。 */
        panel_text(p,40,441,26,0xedf4f7,text); /* 显示设备采集进度。 */
    }
    enroll_button(p,40,510,195,"返回录音列表",0); /* 保留正在进行的任务。 */
    enroll_button(p,260,510,240,p->playback.pid?"停止回听":"回听登记样本",0); /* 回听当前登记或已保存的槽位。 */
    enroll_button(p,526,510,236,e->pending||e->pid?"登记进行中":"开始 20 秒登记",1); /* 单次显式开始。 */
}

/* 作用  绘制人物、时间和逐句文字。
 * 输入  含对话记录及页码的面板。
 * 输出  更新对话详情画布，无返回值。 */
static void draw_dialogue(struct screen_panel *p)
{
    char label[180]; /* 格式化本页时间和人物。 */
    panel_rect(p,0,0,PANEL_WIDTH,PANEL_HEIGHT,0x101820); /* 清除之前的列表。 */
    panel_text(p,40,60,32,0xedf4f7,"对话记录"); /* 显示当前功能。 */
    panel_text(p,42,103,20,0x93ecda,p->dialogue.status); /* 显示识别进度或操作方式。 */
    for (size_t k=0;k<PANEL_PAGE && p->dialogue.first+k<p->dialogue.count;k++) { /* 每页五个可触摸的文字区间。 */
        const struct screen_line *r=&p->dialogue.rows[p->dialogue.first+k]; /* 当前显示的句子。 */
        int y=PANEL_ROW_TOP+(int)k*PANEL_ROW_STEP; /* 与触摸区域统一。 */
        panel_rect(p,40,y,944,PANEL_ROW_HEIGHT,0x182630); /* 一句一个回听区域。 */
        snprintf(label,sizeof(label),"%02u:%02u · %s",r->start_ms/60000,r->start_ms/1000%60,r->who); /* 显示原音起点与人物。 */
        panel_text(p,57,y+22,17,0x63dec4,label); /* 让人物和正文视觉可分。 */
        panel_text(p,57,y+51,22,0xedf4f7,r->text[0]?r->text:"（无可辨文字）"); /* 已按中文边界折行。 */
    }
    enroll_button(p,40,510,150,"返回列表",0); /* 返回当前录音页。 */
    enroll_button(p,217,510,130,"上一页",0); /* 查看先前句子。 */
    enroll_button(p,372,510,130,"下一页",0); /* 查看更多句子。 */
    enroll_button(p,548,510,150,"整段播放",0); /* 保留原音回听。 */
    enroll_button(p,730,510,150,"停止播放",0); /* 仅停止本地输出。 */
}

/* 作用  根据当前页面绘制完整逻辑画布。
 * 输入  面板及其中的列表、登记或对话状态。
 * 输出  更新画布，无返回值。 */
static void panel_draw(struct screen_panel *panel)
{
    char text[96]; /* 保存已格式化的页号、日期和时长文本。 */
    const struct screen_recording *item; /* 当前需要显示的录音行。 */
    const struct panel_button *button; /* 本轮绘制的按钮。 */
    const char *label; /* 连接按钮随当前接收进程改变名称。 */
    size_t i; /* 遍历当前页和底部操作。 */
    int y, enabled; /* 当前行位置和按钮可用状态。 */

    if (panel->detail_page) { /* 打开录音后显示时间和人物。 */
        draw_dialogue(panel); /* 单独渲染对话详情。 */
        return; /* 不叠加录音首页。 */
    }
    if (panel->enrollment_page) { /* 登记页面单独渲染。 */
        draw_enrollment(panel); /* 显示人物和槽位。 */
        return; /* 不叠加归档列表。 */
    }
    panel_rect(panel, 0, 0, PANEL_WIDTH, PANEL_HEIGHT, 0x101820); /* 清空画布并设置背景。 */
    panel_rect(panel, 40, 38, 5, 40, 0x63dec4); /* 用细色线标记标题区域。 */
    panel_text(panel, 59, 68, 32, 0xedf4f7, "录音记录"); /* 显示当前界面名称。 */
    panel_draw_status(panel); /* 蓝牙接收、控制应答和本地播放分开显示。 */
    panel_rect(panel,318,79,152,37,0x24463f); /* 常驻登记入口。 */
    panel_text(panel,332,105,19,0x93ecda,"声纹登记"); /* 不依赖已有录音。 */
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
        y = PANEL_ROW_TOP + (int)i * PANEL_ROW_STEP; /* 相邻两项之间保留 10 像素间距。 */
        panel_rect(panel, 40, y, 944, PANEL_ROW_HEIGHT, 0x182630); /* 卡片同时是回放触摸区域。 */
        if (!strcmp(item->day,"SD")) snprintf(text,sizeof(text),"SD  %.43s",item->name); /* 直接显示眼镜中的原文件名。 */
        else snprintf(text, sizeof(text), "%.4s-%.2s-%.2s   %.2s:%.2s:%.2s   #%s", item->name, item->name + 4,
                 item->name + 6, item->name + 9, item->name + 11, item->name + 13, item->name + 16); /* 拆分固定格式日期、时间和编号。 */
        panel_text(panel, 62, y + 39, 24, 0xedf4f7, text); /* 将录音的日期和时间放在左边。 */
        if (item->recovered) /* 恢复 WAV 只有可验证的连续前缀。 */
            panel_text(panel, 589, y + 38, 20, 0xffb681, "恢复片段"); /* 不将恢复结果当成完整会话。 */
        snprintf(text, sizeof(text), "%u:%02u.%02u", item->duration_ms / 60000U,
                 (item->duration_ms / 1000U) % 60U, (item->duration_ms / 10U) % 100U); /* 显示分钟、秒和百分之一秒。 */
        panel_text(panel, 764, y + 38, 24, 0x63dec4, text); /* 在右边显示音频的实际时长。 */
        panel_text(panel, 907, y + 38, 20, 0x98a9b7, "播放"); /* 告知用户可点这一行播放。 */
    }
    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) { /* 复用同一个按钮表处理绘制与点击。 */
        button = &buttons[i]; /* 读取当前按钮的区域和标题。 */
        enabled = panel_enabled(panel, button->action); /* 判断当前页是否能使用这个操作。 */
        label = PANEL_LINK == button->action && 0 < panel->receiver.pid ? "断开" : button->label; /* 已启动后台时同一按键可断开。 */
        panel_rect(panel, button->x, button->y, button->width, button->height, enabled ? 0x24463f : 0x202a34); /* 灰色对应不可用操作。 */
        panel_text(panel, button->x + 12, button->y + 37, 21, enabled ? 0xedf4f7 : 0x778794, label); /* 按钮保持清晰的文字标签。 */
    }
}

/* 作用  将逻辑画布上的点击位置转换为操作。
 * 输入  面板、点击横纵坐标。
 * 输出  返回命中的操作枚举，空白处返回 PANEL_NONE。 */
static enum panel_action panel_click(const struct screen_panel *panel,int x, int y)
{
    size_t i; /* 在固定按钮表里寻找命中项。 */
    const struct panel_button *b; /* 当前比较的按钮。 */
    if (panel->enrollment_page) { /* 页面所见位置决定触摸动作。 */
        if (y>=135 && y<193 && x>=40 && x<740 && (x-40)%180<160) return (enum panel_action)(PANEL_SLOT1+(x-40)/180); /* 选择眼镜槽位。 */
        if (y>=205 && y<263 && x>=320 && x<420) return PANEL_PERSON_DOWN; /* 减小人物编号。 */
        if (y>=205 && y<263 && x>=435 && x<535) return PANEL_PERSON_UP; /* 增大人物编号。 */
        if (y>=282 && y<340 && x>=40 && x<310) return PANEL_REPLACE; /* 明确切换覆盖许可。 */
        if (y>=510 && y<568 && x>=40 && x<235) return PANEL_BACK; /* 返回归档。 */
        if (y>=510 && y<568 && x>=260 && x<500) return PANEL_ENROLL_LISTEN; /* 手动回听或停止。 */
        if (y>=510 && y<568 && x>=526 && x<762) return PANEL_ENROLL_GO; /* 开始同段登记。 */
        return PANEL_NONE; /* 忽略页面外触点。 */
    }
    if (panel->detail_page) { /* 详情中的同一行对应其音频片段。 */
        if (y>=510 && y<568 && x>=40 && x<190) return PANEL_BACK; /* 返回列表。 */
        if (y>=510 && y<568 && x>=217 && x<347) return PANEL_PREV; /* 向前翻句。 */
        if (y>=510 && y<568 && x>=372 && x<502) return PANEL_NEXT; /* 向后翻句。 */
        if (y>=510 && y<568 && x>=548 && x<698) return PANEL_START; /* 在详情中播放整段。 */
        if (y>=510 && y<568 && x>=730 && x<880) return PANEL_PLAY_STOP; /* 停止本地声音。 */
        if (x>=40 && x<984 && y>=PANEL_ROW_TOP && y<PANEL_ROW_TOP+5*PANEL_ROW_STEP && (y-PANEL_ROW_TOP)%PANEL_ROW_STEP<PANEL_ROW_HEIGHT) return (enum panel_action)(PANEL_PLAY_FIRST+(y-PANEL_ROW_TOP)/PANEL_ROW_STEP); /* 定位可回听句子。 */
        return PANEL_NONE; /* 空白处不操作。 */
    }
    if (y>=79 && y<116 && x>=318 && x<470) return PANEL_ENROLL; /* 进入登记页。 */

    for (i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) { /* 点击范围直接沿用绘图坐标。 */
        b = &buttons[i]; /* 读取按钮矩形。 */
        if (x >= b->x && x < b->x + b->width && y >= b->y && y < b->y + b->height) /* 点击必须处在按钮内部。 */
            return b->action; /* 交给主循环决定操作是否可用。 */
    }
    if (40 <= x && 984 > x && PANEL_ROW_TOP <= y && PANEL_ROW_TOP + (int)PANEL_PAGE * PANEL_ROW_STEP > y &&
        (y - PANEL_ROW_TOP) % PANEL_ROW_STEP < PANEL_ROW_HEIGHT) /* 点击有效录音区域才尝试本地播放。 */
        return (enum panel_action)((x>=865?PANEL_PLAY_FIRST:PANEL_DETAIL_FIRST) + (y - PANEL_ROW_TOP) / PANEL_ROW_STEP); /* 空白行仍由 panel_enabled 拒绝。 */
    return PANEL_NONE; /* 空白位置不会改变页面。 */
}

/* 作用  将键盘字符映射为面板操作。
 * 输入  单个输入字符。
 * 输出  返回对应操作，无映射时返回 PANEL_NONE。 */
static enum panel_action panel_key(char key)
{
    if ('1' <= key && '5' >= key) /* 数字键对应当前页可见的五条 WAV。 */
        return (enum panel_action)(PANEL_PLAY_FIRST + key - '1'); /* 选择一条完成录音。 */
    switch (key) { /* 终端操作与触摸调用同一套界面动作。 */
    case 'd': return PANEL_DETAIL_FIRST; /* 从当前页打开第一条对话，便于无触摸调试。 */
    case 'e': return PANEL_ENROLL; /* 打开登记页。 */
    case 'h': return PANEL_BACK; /* 返回列表。 */
    case 'g': return PANEL_ENROLL_GO; /* 确认当前登记。 */
    case 'p': return PANEL_PREV; /* p 表示上一页。 */
    case 'n': return PANEL_NEXT; /* n 表示下一页。 */
    case 'r': return PANEL_REFRESH; /* r 表示刷新文件夹。 */
    case 'x': return PANEL_PLAY_STOP; /* x 只停止本地播放。 */
    case 'b': return PANEL_LINK; /* b 连接或断开本机蓝牙接收。 */
    case 'a': return PANEL_START; /* a 明确发送开始录音。 */
    case 's': return PANEL_STOP; /* s 明确发送停止录音。 */
    case 'q': return PANEL_QUIT; /* q 表示退出。 */
    default: return PANEL_NONE; /* 忽略终端回车等其他字符。 */
    }
}

/* 作用  创建面板并准备画布、字体、录音列表和输入。
 * 输入  面板输出地址、录音根、字体路径及可选触摸设备。
 * 输出  成功返回 0 并交付面板，由调用者关闭，失败返回 -1。 */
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
    panel->receiver.fd = -1; /* 没有启动接收时不能关闭标准输入。 */
    panel->root = root; /* 保留录音目录参数。 */
    panel->options.receiver = "./build/smartglass_upper"; /* 默认使用项目正常构建的接收程序。 */
    panel->options.device = "default"; /* ALSA 按系统默认配置选择本地输出。 */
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

/* 作用  设置面板所用接收程序、眼镜和播放等配置。
 * 输入  面板及选项结构。
 * 输出  更新面板配置，无返回值。 */
void screen_panel_set_options(struct screen_panel *panel, const struct screen_panel_options *options)
{
    panel->options = *options; /* main 中的参数与面板生命周期一致。 */
}

/* 作用  回收面板持有的进程、设备、字体与画布。
 * 输入  面板指针。
 * 输出  释放面板，无返回值。 */
void screen_panel_close(struct screen_panel *panel)
{
    if (NULL == panel) /* 未创建时无需释放。 */
        return; /* 支持主程序集中清理。 */
    screen_enroll_close(&panel->enroll); /* 请求登记子进程收尾。 */
    screen_dialogue_close(&panel->dialogue); /* 退出面板时归还文字。 */
    screen_playback_close(&panel->playback); /* 归还声卡与本地播放进程。 */
    screen_receiver_close(&panel->receiver); /* 结束本机接收并让已有归档收尾。 */
    screen_touch_close(&panel->touch); /* 先关闭输入。 */
    if (NULL != panel->face) /* 失败时可能没有取得字体。 */
        FT_Done_Face(panel->face); /* 字体必须在库之前释放。 */
    if (NULL != panel->library) /* 库初始化可能失败。 */
        FT_Done_FreeType(panel->library); /* 归还 FreeType 资源。 */
    free(panel); /* 最后释放画布所在的内存。 */
}

/* 作用  把逻辑面板映射到实际显示缓冲区。
 * 输入  面板、目标像素、行跨度及输出宽高。
 * 输出  在目标缓冲区写出页面，无返回值。 */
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
            row[x] = 0xff000000U | panel->pixels[sy * PANEL_WIDTH + sx]; /* ARGB 显存使用不透明像素，XRGB 忽略最高字节。 */
        }
    }
}

/* 作用  把当前面板导出为可离线检查的 PPM。
 * 输入  面板及输出文件路径。
 * 输出  成功生成预览返回 0，写入或关闭失败返回 -1。 */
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

/* 作用  执行当前页面允许的操作。
 * 输入  面板及用户操作枚举。
 * 输出  更新页面或启动相应接收、登记、播放流程，无返回值。 */
static void panel_apply(struct screen_panel *panel, enum panel_action action)
{
    size_t item; /* 本页被用户选中的录音位置。 */

    if (panel->detail_page) { /* 对话页只处理本地浏览和回听。 */
        if (action==PANEL_BACK) { /* 退出后释放结果文字。 */
            panel->detail_page=0; /* 恢复录音列表。 */
            screen_dialogue_close(&panel->dialogue); /* 无需保留详情副本。 */
        } else if (action==PANEL_PREV) panel->dialogue.first-=PANEL_PAGE; /* 可用性检查已限制页号。 */
        else if (action==PANEL_NEXT) panel->dialogue.first+=PANEL_PAGE; /* 前进到下一页。 */
        else if (action==PANEL_REFRESH) screen_dialogue_load(&panel->dialogue,panel->root,&panel->selected); /* 手动重读状态。 */
        else if (action==PANEL_PLAY_STOP) screen_playback_stop(&panel->playback); /* 不改变眼镜采集。 */
        else if (action==PANEL_START) screen_playback_start(&panel->playback,panel->root,&panel->selected,panel->options.device); /* 读取原录音。 */
        else if (action>=PANEL_PLAY_FIRST && action<=PANEL_PLAY_LAST) { /* 用户触摸了某一句。 */
            const struct screen_line *row=&panel->dialogue.rows[panel->dialogue.first+(size_t)(action-PANEL_PLAY_FIRST)]; /* 对应真实采样区间。 */
            if (screen_playback_range(&panel->playback,panel->root,&panel->selected,panel->options.device,row->start_ms,row->end_ms)) panel->playback.state=SCREEN_PLAYBACK_ERROR; /* 反馈打开或播放失败。 */
        }
        return; /* 防止同一动作再次落入录音页处理。 */
    }
    if (action>=PANEL_DETAIL_FIRST && action<=PANEL_DETAIL_LAST) { /* 列表左侧打开录音文字。 */
        panel->selected=panel->items[panel->first+(size_t)(action-PANEL_DETAIL_FIRST)]; /* 固定当前录音。 */
        screen_dialogue_load(&panel->dialogue,panel->root,&panel->selected); /* 读取已有结果或任务状态。 */
        panel->detail_page=1; /* 切换页面。 */
        return; /* 保持已启动的录音后台运行。 */
    }
    switch (action) { /* 前面已检查按钮和录音行是否可用。 */
    case PANEL_ENROLL:
        panel->enrollment_page=1; /* 切换登记视图。 */
        if (!panel->enroll.slot) panel->enroll.slot=1; /* 首次选第一槽。 */
        return; /* 尚未改变眼镜。 */
    case PANEL_BACK:
        panel->enrollment_page=0; /* 回到原录音列表。 */
        return; /* 保留已经开始的后台任务。 */
    case PANEL_SLOT1: case PANEL_SLOT2: case PANEL_SLOT3: case PANEL_SLOT4:
        if (!panel->enroll.pid && !panel->enroll.pending) panel->enroll.slot=action-PANEL_SLOT1+1; /* 收音期间冻结选择。 */
        return; /* 等待显式开始。 */
    case PANEL_PERSON_DOWN: case PANEL_PERSON_UP:
        if (!panel->enroll.pid && !panel->enroll.pending && ((action==PANEL_PERSON_UP && panel->enroll.person<INT_MAX) || (action==PANEL_PERSON_DOWN && panel->enroll.person>0)))
            panel->enroll.person+=action==PANEL_PERSON_UP?1:-1; /* 人物零表示新建，其余编号复录。 */
        return; /* 仅改变选择。 */
    case PANEL_REPLACE:
        if (!panel->enroll.pid && !panel->enroll.pending) panel->enroll.replace=!panel->enroll.replace; /* 只有明确选中才可覆盖。 */
        return; /* 等待操作者发起。 */
    case PANEL_ENROLL_LISTEN: { /* 只在用户明确点击时开始本机播放。 */
        if (panel->playback.pid) { /* 再点一次即可停止。 */
            screen_playback_stop(&panel->playback); /* 不影响普通音频接收。 */
            return; /* 等子进程回收。 */
        }
        if (panel->enroll.pid || panel->enroll.pending) return; /* 采集时不回放，避免串入登记片段。 */
        uint32_t bytes=0; /* 获取正式样本的实际长度。 */
        int fd=screen_enroll_wav(panel->root,panel->options.eye,panel->enroll.slot,panel->enroll.person,panel->enroll.request,&bytes); /* 核对人物与本次选择。 */
        if (fd<0) snprintf(panel->enroll.status,sizeof(panel->enroll.status),"此选择还没有可回听的登记样本"); /* 明确空槽和未完成录音。 */
        else if (screen_playback_fd(&panel->playback,fd,bytes,panel->options.device,0,0)) panel->playback.state=SCREEN_PLAYBACK_ERROR; /* 复用现有的声卡选择。 */
        return; /* 后台更新播放状态。 */
    }
    case PANEL_ENROLL_GO:
        if (!panel->enrollment_page || panel->enroll.pid || panel->enroll.pending) return; /* 防止连点。 */
        if (!panel->options.eye || !panel->options.capture) { /* 检查面板配置的眼镜及采集许可。 */
            snprintf(panel->enroll.status,sizeof(panel->enroll.status),"请先配置目标眼镜和采集许可"); /* 告知缺少的前提。 */
            return; /* 不建立连接。 */
        }
        screen_playback_stop(&panel->playback); /* 登记启动前停止样本回放。 */
        panel->enroll.pending=1; /* 等普通收音释放通知。 */
        panel->enroll.reconnect=panel->receiver.pid>0; /* 登记后恢复原先连接。 */
        if (panel->receiver.pid>0) screen_receiver_disconnect(&panel->receiver); /* 先封存普通录音。 */
        return; /* 蓝牙工作不阻塞屏幕。 */
    case PANEL_PREV:
        panel->first -= PANEL_PAGE; /* 上一页起点已校验，减法不会下溢。 */
        return; /* 等待调用方统一重绘。 */
    case PANEL_NEXT:
        panel->first += PANEL_PAGE; /* 移动到下一页第一条录音。 */
        return; /* 等待调用方统一重绘。 */
    case PANEL_REFRESH:
        panel_refresh(panel); /* 现在可以看到最近发布的完整 WAV。 */
        return; /* 不打断正在播放的已打开文件。 */
    case PANEL_LINK:
        if (0 < panel->receiver.pid) { /* 用户明确选择断开已有接收会话。 */
            fprintf(stderr, "断开只退出本机接收，眼镜可能继续录音。\n"); /* 显示原接收程序的状态边界。 */
            screen_receiver_disconnect(&panel->receiver); /* 让接收后台先收尾文件。 */
        } else if (0 > screen_receiver_open(&panel->receiver, panel->options.receiver, panel->options.eye,
                                             panel->root, panel->options.pair, panel->options.capture)) { /* 只在明确点击时开始连接。 */
            perror("启动眼镜接收"); /* 输出实际参数、进程或终端错误。 */
            panel->receiver.state = SCREEN_LINK_FAILED; /* 屏幕提示连接没有开始。 */
        }
        return; /* 后续非阻塞处理连接进度。 */
    case PANEL_START:
    case PANEL_STOP:
        if (0 > screen_receiver_request(&panel->receiver, PANEL_START == action ? SCREEN_CONTROL_START : SCREEN_CONTROL_STOP)) /* 只提交用户刚选择的控制。 */
            perror("提交眼镜控制"); /* 不把本机拒绝误认为设备应答。 */
        return; /* 实际应答由接收进程通过状态行报告。 */
    case PANEL_PLAY_STOP:
        screen_playback_stop(&panel->playback); /* 本地声音与实时接收各有独立进程。 */
        return; /* 非阻塞等待播放器退出。 */
    default:
        if (PANEL_PLAY_FIRST <= action && PANEL_PLAY_LAST >= action) { /* 点选当前页中真实可见的一行。 */
            item = panel->first + (size_t)(action - PANEL_PLAY_FIRST); /* 用相同索引检索归档文件。 */
            if (0 > screen_playback_start(&panel->playback, panel->root, &panel->items[item], panel->options.device)) { /* WAV 打开和格式检查成功才启动。 */
                perror("启动录音播放"); /* 文件错误和 fork 错误使用系统 errno。 */
                panel->playback.state = SCREEN_PLAYBACK_ERROR; /* 到终端查看具体错误。 */
            }
        }
        return; /* 无效操作已在前面过滤。 */
    }
}

/* 作用  处理触摸、键盘和子进程事件并刷新画面。
 * 输入  面板、显示缓冲、行跨度、宽高及停止标志。
 * 输出  正常退出返回 0，事件处理失败返回 -1。 */
int screen_panel_loop(struct screen_panel *panel, uint32_t *pixels, uint32_t pitch, unsigned int width, unsigned int height, const volatile sig_atomic_t *stop)
{
    struct pollfd fds[3] = {{.fd = -1, .events = POLLIN}, {.fd = -1, .events = POLLIN},
                           {.fd = -1, .events = POLLIN}}; /* 同时处理触摸、键盘和接收端状态。 */
    enum panel_action action; /* 保存一次输入事件转换成的操作。 */
    pid_t receiver_pid; /* 用接收子进程的退出事件触发归档刷新。 */
    int ret, x, y, changed; /* poll 结果、触摸位置与重绘标记。 */
    char key; /* 每次读一个终端控制字符。 */
    ssize_t count; /* 判断终端读取是否成功。 */

    fds[0].fd = panel->touch.fd; /* 未指定触摸时 poll 自动忽略负数描述符。 */
    if (isatty(STDIN_FILENO)) /* 普通终端可用键盘交互。 */
        fds[1].fd = STDIN_FILENO; /* 不把管道数据误当成按键。 */
    puts("输入 p/n 翻页、r 刷新、1-5 播放、x 停播放、b 连接或断开、a/s 开始或停止录音、q 退出，再按回车。"); /* 告知无触摸时的键盘操作。 */
    fflush(stdout); /* SSH 终端立即显示操作说明。 */
    while (!*stop) { /* 主线程等待输入，界面只在状态变化时重绘。 */
        fds[2].fd = panel->receiver.fd; /* 后台连接或退出可以改变当前描述符。 */
        ret = poll(fds, 3, 100); /* 有界等待，定期回收没有终端数据的播放进程。 */
        if (0 > ret && EINTR == errno) /* 信号到达后重新检查退出状态。 */
            continue; /* 不将用户退出当作设备错误。 */
        if (0 > ret) { /* 非信号中断的等待失败。 */
            perror("poll screen panel"); /* 显示系统错误。 */
            return -1; /* 上层恢复 HDMI 并回收资源。 */
        }
        receiver_pid = panel->receiver.pid; /* 在非阻塞回收之前记录进程是否运行。 */
        changed = screen_receiver_update(&panel->receiver); /* 读状态、推进发送并处理超时。 */
        changed |= screen_playback_update(&panel->playback); /* 不需要等待正在播放的子进程。 */
        changed |= screen_enroll_update(&panel->enroll); /* 取得登记进度及终态。 */
        if (panel->enroll.pending && !panel->receiver.pid) { /* 普通收音已退出。 */
            panel->enroll.pending=0; /* 对同一点击只启动一次。 */
            if (screen_enroll_launch(&panel->enroll,panel->root,panel->options.eye))
                snprintf(panel->enroll.status,sizeof(panel->enroll.status),"登记程序启动失败"); /* 提示检查安装。 */
            changed=1; /* 刷新页面。 */
        }
        if (panel->enroll.reconnect && !panel->enroll.pending && !panel->enroll.pid && !panel->receiver.pid) { /* 恢复登记前的普通接收。 */
            panel->enroll.reconnect=0; /* 每次完成只尝试一次。 */
            if (screen_receiver_open(&panel->receiver,panel->options.receiver,panel->options.eye,panel->root,panel->options.pair,panel->options.capture))
                panel->receiver.state=SCREEN_LINK_FAILED; /* 显示真实重连结果。 */
            changed=1; /* 更新连接信息。 */
        }
        if (screen_mono_ms()-panel->last_check>=2000) { /* 状态变化最多两秒出现在屏幕上。 */
            panel->last_check=screen_mono_ms(); /* 下次查询的起点。 */
            if (panel->detail_page && !panel->dialogue.count) { /* 有已完成文字时不打断翻页。 */
                screen_dialogue_load(&panel->dialogue,panel->root,&panel->selected); /* 自动刷新排队、运行和结束状态。 */
                changed=1; /* 重绘当前详情。 */
            }
            if (panel->enrollment_page && !panel->enroll.pid && panel->enroll.request>0 && screen_enroll_state(panel->root,panel->enroll.request,panel->enroll.status,sizeof(panel->enroll.status))) changed=1; /* 显示模板实际建好或重录原因。 */
        }
        if (panel->enroll.started && panel->draw_second!=(int)(screen_mono_ms()/1000)) { /* 每秒绘制一次倒计时。 */
            panel->draw_second=(int)(screen_mono_ms()/1000); /* 记录本秒已显示。 */
            changed=1; /* 保持正常触摸响应。 */
        }
        if (0 < receiver_pid && 0 == panel->receiver.pid) { /* 接收端退出后已经封存可用音频。 */
            panel_refresh(panel); /* 重新读取完整 WAV，而不是相信断开时一定保存了文件。 */
            changed = 1; /* 列表或连接显示需要更新。 */
        }
        action = PANEL_NONE; /* 每次循环只处理当前输入。 */
        if (0 != (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) { /* 拔掉 USB 或权限异常时停用触摸。 */
            fds[0].fd = -1; /* 保留已可用的终端控制。 */
            fprintf(stderr, "触摸设备已断开。\n"); /* 接屏联调时可看到输入状态。 */
        } else if (0 != (fds[0].revents & POLLIN)) { /* 已有新触摸事件可读。 */
            ret = screen_touch_read(&panel->touch, PANEL_WIDTH, PANEL_HEIGHT, &x, &y); /* 直接映射到绘制使用的逻辑画布。 */
            if (0 < ret) /* 只有新的按下动作才参与命中检测。 */
                action = panel_click(panel,x, y); /* 把像素坐标转换成同一套按钮动作。 */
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
        if (PANEL_NONE != action && panel_enabled(panel, action)) { /* 只执行当前真正可用的按键或录音行。 */
            panel_apply(panel, action); /* 界面线程提交操作，不等待声卡或蓝牙完成。 */
            changed = 1; /* 实际动作改变了按钮或阅读位置。 */
        }
        if (changed) /* 仅用户操作或进程状态变化需要重绘。 */
            screen_panel_paint(panel, pixels, pitch, width, height); /* 重新使用同一张画布复制到显示缓冲。 */
    }
    return 0; /* 用户正常退出或收到结束信号。 */
}

/* 作用  通过 fbdev 运行交互面板。
 * 输入  面板、帧缓冲设备路径及停止标志。
 * 输出  正常退出返回 0，设备或显示失败返回 -1。 */
int screen_panel_fb(struct screen_panel *panel, const char *path, const volatile sig_atomic_t *stop)
{
    struct screen_fb fb; /* 保存内核报告的格式和可见页。 */
    unsigned char *visible, *saved; /* 指向可见区左上角及原画面的备份。 */
    size_t row_bytes, y; /* 每行只处理可见宽度，保留填充和其他虚拟页。 */
    int ret = -1; /* 初始化失败时向调用者报告。 */

    if (0 > screen_fb_open(&fb, path, 1)) /* 设备模块先核对几何边界再映射。 */
        return -1; /* 打开失败时设备模块已经清理。 */
    if (0 > flock(fb.fd, LOCK_EX | LOCK_NB)) { /* 只在没有其他协作面板时取得输出权。 */
        perror("flock framebuffer"); /* 提示设备正在使用或驱动错误。 */
        goto out; /* 保留已有画面。 */
    }
    if (32 != fb.var.bits_per_pixel || 0 != fb.fix.line_length % 4 ||
        16 != fb.var.red.offset || 8 != fb.var.green.offset || 0 != fb.var.blue.offset ||
        8 != fb.var.red.length || 8 != fb.var.green.length || 8 != fb.var.blue.length ||
        (0 != fb.var.transp.length && (24 != fb.var.transp.offset || 8 != fb.var.transp.length))) { /* 面板按整字输出 XRGB8888 或 ARGB8888。 */
        fprintf(stderr, "显存面板需要 32 位 XRGB8888 或 ARGB8888。\n"); /* 提供格式不匹配的诊断。 */
        goto out; /* 不向未知布局写入像素。 */
    }
    row_bytes = (size_t)fb.var.xres * 4; /* 计算一行实际需要备份的字节数。 */
    visible = fb.base + (size_t)fb.var.yoffset * fb.fix.line_length + (size_t)fb.var.xoffset * 4; /* 定位当前显示页。 */
    saved = malloc(row_bytes * fb.var.yres); /* 总大小已经过设备模块显存边界校验。 */
    if (NULL == saved) { /* 无法备份时保留当前画面。 */
        perror("malloc framebuffer backup"); /* 报告内存不足。 */
        goto out; /* 此时没有改写显存。 */
    }
    for (y = 0; y < fb.var.yres; y++) /* 分行跳过显存行尾填充。 */
        memcpy(saved + y * row_bytes, visible + y * fb.fix.line_length, row_bytes); /* 保存退出时要恢复的像素。 */
    screen_panel_paint(panel, (uint32_t *)visible, fb.fix.line_length, fb.var.xres, fb.var.yres); /* 首次进入先显示完整界面。 */
    ret = screen_panel_loop(panel, (uint32_t *)visible, fb.fix.line_length, fb.var.xres, fb.var.yres, stop); /* 和 DRM 面板共享交互逻辑。 */
    for (y = 0; y < fb.var.yres; y++) /* 正常退出或信号退出均逐行还原。 */
        memcpy(visible + y * fb.fix.line_length, saved + y * row_bytes, row_bytes); /* 只恢复本次绘制的可见区域。 */
    free(saved); /* 释放原屏幕画面的备份。 */
out:
    if (0 > screen_fb_close(&fb)) /* 撤销映射并随描述符关闭释放锁。 */
        ret = -1; /* 清理异常同样返回给启动程序。 */
    return ret; /* 返回界面或设备操作的最终结果。 */
}
