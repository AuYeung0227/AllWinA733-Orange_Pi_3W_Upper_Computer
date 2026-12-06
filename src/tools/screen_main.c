#include <stdio.h> /* 输出用法和错误。 */
#include <signal.h> /* 允许用户提前结束 DRM 显示测试。 */
#include <stdlib.h> /* 使用标准进程退出码。 */
#include <string.h> /* 匹配命令行选项。 */
#include "screen_drm.h" /* 查询 KMS 接口和显示模式。 */
#include "screen_fb.h" /* 打开、检查和绘制 FrameBuffer。 */
#include "screen_panel.h" /* 录音列表和无屏预览。 */

static volatile sig_atomic_t stop_requested; /* 信号回调仅设置标记，显示资源由 main 释放。 */

/* 作用  收到退出信号时通知显示循环收尾。
 * 输入  信号编号。
 * 输出  设置进程停止标志，无返回值。 */
static void screen_stop_handler(int number)
{
    (void)number; /* 两种退出信号使用同一条清理路径。 */
    stop_requested = 1; /* 在信号上下文只执行安全的标志赋值。 */
}

/* 作用  打印面板、触摸和显示测试的命令用法。
 * 输入  帮助文字输出流。
 * 输出  写入用法说明，无返回值。 */
static void screen_usage(FILE *out)
{
    fprintf(out, "用法：smartglass_screen --check | --pattern | --panel | --preview=路径\n"); /* 每次执行一种屏幕操作。 */
    fprintf(out, "  --check    查询显示参数，不写入屏幕\n"); /* 无实体接屏时也可检查节点。 */
    fprintf(out, "  --pattern  绘制色条、边框及中心十字\n"); /* 两类显示节点都使用同一种测试图。 */
    fprintf(out, "  --drm=/dev/dri/card0         选择 DRM 查询或临时 HDMI 测试图\n"); /* 协助在没有 FrameBuffer 的镜像测试显示。 */
    fprintf(out, "  --fb=/dev/fb0                用现有显存查询、显示色条或启动中文面板\n"); /* 控制台已配置 HDMI 时无需重新设置显示模式。 */
    fprintf(out, "  --panel                      从 HDMI 打开本地录音列表\n"); /* 复用 DRM/KMS 资源和显示生命周期。 */
    fprintf(out, "  --preview=路径                生成 1024×600 的 PPM 预览图\n"); /* 不接屏也能查看同一画面。 */
    fprintf(out, "  --record-dir=目录 --font=路径  指定录音根目录和中文字体\n"); /* 可传给预览和实际列表。 */
    fprintf(out, "  --touch=设备                 为录音列表指定触摸输入节点\n"); /* 未指定时仍可使用终端键盘。 */
    fprintf(out, "  --eye=地址 --receiver=路径   为面板指定眼镜及已构建的接收程序\n"); /* 用户选择目标后才允许连接。 */
    fprintf(out, "  --pair --capture=on          连接时可显式允许配对或打开采集许可\n"); /* 界面打开本身不连接，不启动录音。 */
    fprintf(out, "  --alsa-device=设备           本地 WAV 播放的 ALSA 输出（默认 default）\n"); /* 可指定实际声卡输出。 */
}

/* 作用  选择预览、设备检查或屏幕交互入口。
 * 输入  命令行参数个数和参数数组。
 * 输出  返回进程退出码，成功为 0，参数或执行失败为非零。 */
int main(int argc, char **argv)
{
    const char *path = NULL; /* 用户可以明确指定 FrameBuffer 节点。 */
    const char *drm_path = NULL; /* 指定 DRM 主节点时使用 KMS 诊断或绘制。 */
    const char *preview = NULL, *root = NULL, *font = NULL, *touch = NULL; /* 列表使用的文件目录、字体和输入设备。 */
    struct screen_fb screen; /* 仅本进程持有屏幕设备与映射。 */
    struct screen_panel *panel = NULL; /* 只有列表和预览模式分配界面资源。 */
    struct screen_panel_options options = {0}; /* 接收、配对、采集与播放参数均由用户选择。 */
    struct sigaction action = {0}; /* DRM 输出需要受控的提前退出路径。 */
    enum { NO_MODE, CHECK, PATTERN, PANEL, PREVIEW } mode = NO_MODE; /* 一次只选择一个动作。 */
    int i, ret; /* 遍历参数并记录界面执行结果。 */

    if (2 == argc && !strcmp(argv[1], "--help")) { /* 单独请求帮助时不访问设备。 */
        screen_usage(stdout); /* 在标准输出显示可用操作。 */
        return EXIT_SUCCESS; /* 正常结束帮助命令。 */
    }
    for (i = 1; i < argc; i++) { /* 检查所有参数，不让未知选项触发写屏。 */
        if (NO_MODE == mode && !strcmp(argv[i], "--check")) /* 查询和绘图不能同时选择。 */
            mode = CHECK; /* 只读取屏幕参数。 */
        else if (NO_MODE == mode && !strcmp(argv[i], "--pattern")) /* 明确选了绘图才打开可写显存。 */
            mode = PATTERN; /* 检查参数后输出测试图。 */
        else if (NO_MODE == mode && !strcmp(argv[i], "--panel")) /* 界面使用 HDMI 和可选触摸。 */
            mode = PANEL; /* 加载已存在的录音记录。 */
        else if (NO_MODE == mode && !strncmp(argv[i], "--preview=", 10) && '\0' != argv[i][10]) { /* 预览要求非空的新文件名。 */
            mode = PREVIEW; /* 不访问 HDMI、蓝牙或输入设备。 */
            preview = argv[i] + 10; /* 字符串引用由 argv 保持有效。 */
        }
        else if (NULL == path && !strncmp(argv[i], "--fb=", 5) && '\0' != argv[i][5]) /* 可选路径必须非空且只声明一次。 */
            path = argv[i] + 5; /* 参数字符串在 main 生命周期内有效。 */
        else if (NULL == drm_path && !strncmp(argv[i], "--drm=", 6) && '\0' != argv[i][6]) /* DRM 路径也必须非空且只声明一次。 */
            drm_path = argv[i] + 6; /* 保留用户指定的节点，不猜测主显示卡编号。 */
        else if (NULL == root && !strncmp(argv[i], "--record-dir=", 13) && '\0' != argv[i][13]) /* 列表仅查看用户选定的录音目录。 */
            root = argv[i] + 13; /* 否则采用接收端的默认归档目录。 */
        else if (NULL == font && !strncmp(argv[i], "--font=", 7) && '\0' != argv[i][7]) /* 可替换为其他包含中文的系统字体。 */
            font = argv[i] + 7; /* 后续由 FreeType 打开该路径。 */
        else if (NULL == touch && !strncmp(argv[i], "--touch=", 8) && '\0' != argv[i][8]) /* 对触摸设备使用显式节点。 */
            touch = argv[i] + 8; /* 保留设备路径供界面初始化。 */
        else if (NULL == options.eye && !strncmp(argv[i], "--eye=", 6) && '\0' != argv[i][6]) /* 接收程序继续核验蓝牙地址格式。 */
            options.eye = argv[i] + 6; /* 不从扫描结果中自动选择目标。 */
        else if (NULL == options.receiver && !strncmp(argv[i], "--receiver=", 11) && '\0' != argv[i][11]) /* 允许使用自定义 BUILD_DIR 下的接收程序。 */
            options.receiver = argv[i] + 11; /* 后续通过 execv 直接执行此路径。 */
        else if (NULL == options.device && !strncmp(argv[i], "--alsa-device=", 14) && '\0' != argv[i][14]) /* 用于本地输出的 ALSA 设备名。 */
            options.device = argv[i] + 14; /* 只有用户点播放后才打开声卡。 */
        else if (!options.pair && !strcmp(argv[i], "--pair")) /* 配对请求必须由用户明确提供。 */
            options.pair = 1; /* 下次按连接时转发。 */
        else if (!options.capture && !strcmp(argv[i], "--capture=on")) /* 明确允许开启眼镜采集许可。 */
            options.capture = 1; /* 开始录音仍需要独立按钮。 */
        else { /* 不执行包含错误或互斥选项的请求。 */
            screen_usage(stderr); /* 输出正确的调用方式。 */
            return EXIT_FAILURE; /* 此时未打开设备。 */
        }
    }
    if (NO_MODE == mode || (NULL != path && NULL != drm_path) ||
        ((NULL != font || NULL != root) && PANEL != mode && PREVIEW != mode) ||
        ((NULL != options.eye || NULL != options.receiver || NULL != options.device || options.pair || options.capture) && PANEL != mode) ||
        ((options.pair || options.capture || NULL != options.receiver) && NULL == options.eye) ||
        (NULL != touch && PANEL != mode) ||
        (PREVIEW == mode && (NULL != path || NULL != drm_path))) { /* 确认设备和界面参数与动作匹配。 */
        screen_usage(stderr); /* 错误组合不会访问显示或文件。 */
        return EXIT_FAILURE; /* 无选项时以错误码退出。 */
    }
    if (PANEL == mode || PREVIEW == mode) { /* 两种动作使用同一个录音列表实现。 */
        if (NULL == root) /* 沿用上位机默认保存位置。 */
            root = "Recordings"; /* 目录不存在时显示空列表。 */
        if (NULL == font) /* 使用目标发行版包提供的中文字体。 */
            font = "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc"; /* 可用 --font 指定其他字体。 */
        if (0 > screen_panel_open(&panel, root, font, touch)) /* 显示之前确认字体和输入可用。 */
            return EXIT_FAILURE; /* 模块内部清理初始化失败的资源。 */
        if (PREVIEW == mode) { /* 只生成图像文件，无需显示设备。 */
            ret = screen_panel_preview(panel, preview); /* 将逻辑画布输出为 PPM。 */
            screen_panel_close(panel); /* 关闭字体和画布。 */
            return 0 == ret ? EXIT_SUCCESS : EXIT_FAILURE; /* 传回预览写入结果。 */
        }
        if (NULL == options.receiver) /* 项目默认接收程序位于 build 目录。 */
            options.receiver = "./build/smartglass_upper"; /* 从项目目录启动时可直接使用。 */
        if (NULL == options.device) /* 默认遵守当前系统的声音配置。 */
            options.device = "default"; /* 可用 --alsa-device 选择实体输出。 */
        screen_panel_set_options(panel, &options); /* 连接或播放要等用户实际操作。 */
        if (NULL == drm_path && NULL == path) /* 未选择现有显存时仍使用默认 DRM 主节点。 */
            drm_path = "/dev/dri/card0"; /* 用户可用 --drm 选择其他节点。 */
    }
    if (NULL != drm_path || PANEL == mode) { /* 两种交互面板都需要在信号到达时恢复屏幕。 */
        if (CHECK == mode) /* 查询模式不会修改屏幕。 */
            return 0 == screen_drm_check(drm_path) ? EXIT_SUCCESS : EXIT_FAILURE; /* 回传 KMS 诊断结果。 */
        action.sa_handler = screen_stop_handler; /* 让 Ctrl+C 和 TERM 都走正常释放。 */
        if (0 > sigemptyset(&action.sa_mask) || 0 > sigaction(SIGINT, &action, NULL) || 0 > sigaction(SIGTERM, &action, NULL)) { /* 在改变屏幕前确认已经安装处理函数。 */
            perror("install screen signal handler"); /* 保留系统调用失败原因。 */
            screen_panel_close(panel); /* 此时可能已有字体和画布。 */
            return EXIT_FAILURE; /* 退出时尚未打开设备。 */
        }
        if (NULL != drm_path) /* 使用独立 DRM 缓冲时由 KMS 接管显示。 */
            ret = screen_drm_run(drm_path, &stop_requested, panel); /* 界面退出后由 DRM 恢复显示状态。 */
        else /* 显式选用已有的系统帧缓冲，不改分辨率和输出路由。 */
            ret = screen_panel_fb(panel, path, &stop_requested); /* 退出时恢复原有的可见画面。 */
        screen_panel_close(panel); /* 显示资源释放后再关闭字体和输入。 */
        return 0 == ret ? EXIT_SUCCESS : EXIT_FAILURE; /* 传递运行和清理结果。 */
    }
    if (NULL == path) /* 未指定路径时尝试首个常见设备节点。 */
        path = "/dev/fb0"; /* 可通过 --fb 选择实际设备。 */
    if (0 > screen_fb_open(&screen, path, PATTERN == mode)) /* 在绘图之前完成参数校验。 */
        return EXIT_FAILURE; /* 缺少设备不影响接收端的程序。 */
    if (PATTERN == mode) /* 只有测试图模式才写入可见显存。 */
        screen_fb_pattern(&screen); /* 输出定位图形供实体显示验收。 */
    return 0 == screen_fb_close(&screen) ? EXIT_SUCCESS : EXIT_FAILURE; /* 释放本进程资源并回传结果。 */
}
