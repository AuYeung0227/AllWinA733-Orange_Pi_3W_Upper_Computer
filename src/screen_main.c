#include <stdio.h> /* 输出用法和错误。 */
#include <signal.h> /* 允许用户提前结束 DRM 显示测试。 */
#include <stdlib.h> /* 使用标准进程退出码。 */
#include <string.h> /* 匹配命令行选项。 */
#include "screen_drm.h" /* 查询 KMS 接口和显示模式。 */
#include "screen_fb.h" /* 打开、检查和绘制 FrameBuffer。 */

static volatile sig_atomic_t stop_requested; /* 信号回调仅设置标记，显示资源由 main 释放。 */

static void screen_stop_handler(int number)
{
    (void)number; /* 两种退出信号使用同一条清理路径。 */
    stop_requested = 1; /* 在信号上下文只执行安全的标志赋值。 */
}

static void screen_usage(FILE *out)
{
    fprintf(out, "用法：smartglass_screen --check | --pattern [--fb=/dev/fb0]\n"); /* 显示两个互斥操作及可选的设备节点。 */
    fprintf(out, "  --check    查询显示参数，不写入屏幕\n"); /* 无实体接屏时也可检查节点。 */
    fprintf(out, "  --pattern  绘制色条、边框及中心十字\n"); /* 两类显示节点都使用同一种测试图。 */
    fprintf(out, "  --drm=/dev/dri/card0         选择 DRM 查询或临时 HDMI 测试图\n"); /* 协助在没有 FrameBuffer 的镜像测试显示。 */
}

int main(int argc, char **argv)
{
    const char *path = NULL; /* 用户可以明确指定 FrameBuffer 节点。 */
    const char *drm_path = NULL; /* 指定 DRM 主节点时使用 KMS 诊断或绘制。 */
    struct screen_fb screen; /* 仅本进程持有屏幕设备与映射。 */
    struct sigaction action = {0}; /* DRM 输出需要受控的提前退出路径。 */
    int i, mode = -1; /* 操作初始未选择，零为查询，一为测试图。 */

    if (2 == argc && !strcmp(argv[1], "--help")) { /* 单独请求帮助时不访问设备。 */
        screen_usage(stdout); /* 在标准输出显示可用操作。 */
        return EXIT_SUCCESS; /* 正常结束帮助命令。 */
    }
    for (i = 1; i < argc; i++) { /* 检查所有参数，不让未知选项触发写屏。 */
        if (0 > mode && !strcmp(argv[i], "--check")) /* 查询和绘图不能同时选择。 */
            mode = 0; /* 只读取屏幕参数。 */
        else if (0 > mode && !strcmp(argv[i], "--pattern")) /* 明确选了绘图才打开可写显存。 */
            mode = 1; /* 检查参数后输出测试图。 */
        else if (NULL == path && !strncmp(argv[i], "--fb=", 5) && '\0' != argv[i][5]) /* 可选路径必须非空且只声明一次。 */
            path = argv[i] + 5; /* 参数字符串在 main 生命周期内有效。 */
        else if (NULL == drm_path && !strncmp(argv[i], "--drm=", 6) && '\0' != argv[i][6]) /* DRM 路径也必须非空且只声明一次。 */
            drm_path = argv[i] + 6; /* 保留用户指定的节点，不猜测主显示卡编号。 */
        else { /* 不执行包含错误或互斥选项的请求。 */
            screen_usage(stderr); /* 输出正确的调用方式。 */
            return EXIT_FAILURE; /* 此时未打开设备。 */
        }
    }
    if (0 > mode) { /* 默认不会探测或绘制显示设备。 */
        screen_usage(stderr); /* 要求用户选择具体功能。 */
        return EXIT_FAILURE; /* 无选项时以错误码退出。 */
    }
    if (NULL != drm_path) { /* 指定 DRM 时只访问 DRM 主节点。 */
        if (NULL != path) { /* DRM 与 FrameBuffer 节点只能选一个。 */
            screen_usage(stderr); /* 给出允许的组合。 */
            return EXIT_FAILURE; /* 不以不明配置操作显示设备。 */
        }
        if (!mode) /* 查询模式不会修改屏幕。 */
            return 0 == screen_drm_check(drm_path) ? EXIT_SUCCESS : EXIT_FAILURE; /* 回传 KMS 诊断结果。 */
        action.sa_handler = screen_stop_handler; /* 让 Ctrl+C 和 TERM 都走正常释放。 */
        if (0 > sigemptyset(&action.sa_mask) || 0 > sigaction(SIGINT, &action, NULL) || 0 > sigaction(SIGTERM, &action, NULL)) { /* 在改变屏幕前确认已经安装处理函数。 */
            perror("install screen signal handler"); /* 保留系统调用失败原因。 */
            return EXIT_FAILURE; /* 退出时尚未打开设备。 */
        }
        return 0 == screen_drm_pattern(drm_path, &stop_requested) ? EXIT_SUCCESS : EXIT_FAILURE; /* 等待测试结束并恢复空闲输出。 */
    }
    if (NULL == path) /* 未指定路径时尝试首个常见设备节点。 */
        path = "/dev/fb0"; /* 可通过 --fb 选择实际设备。 */
    if (0 > screen_fb_open(&screen, path, mode)) /* 在绘图之前完成参数校验。 */
        return EXIT_FAILURE; /* 缺少设备不影响接收端的程序。 */
    if (mode) /* 只有测试图模式才写入可见显存。 */
        screen_fb_pattern(&screen); /* 输出定位图形供实体显示验收。 */
    return 0 == screen_fb_close(&screen) ? EXIT_SUCCESS : EXIT_FAILURE; /* 释放本进程资源并回传结果。 */
}
