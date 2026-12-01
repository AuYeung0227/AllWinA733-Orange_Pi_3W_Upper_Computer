#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "env_check.h"

enum {
    ACTION_NONE,
    ACTION_HELP,
    ACTION_VERSION,
    ACTION_CHECK
};

static void print_usage(const char *program)
{
    printf("用法：%s [--help | --version | --check] [--storage-path=目录]\n", program);
    printf("  --help                 显示帮助\n");
    printf("  --version              显示版本\n");
    printf("  --check                只读检查系统、内存、存储和设备入口\n");
    printf("  --storage-path=目录     检查已有目录，默认当前目录，不创建文件\n");
    printf("\n当前为 M0 基础工程，尚未实现蓝牙扫描、连接或录音。\n");
}

int main(int argc, char **argv)
{
    const char prefix[] = "--storage-path=";
    const char *storage_path = ".";
    int action = ACTION_NONE;
    int have_storage_path = 0;
    int next_action;
    int i;
    int ret;

    /* 解析参数，不为 M0 增加后台线程或设备连接。 */
    for (i = 1; i < argc; i++) {
        next_action = ACTION_NONE;
        if (!strcmp(argv[i], "--help"))
            next_action = ACTION_HELP;
        else if (!strcmp(argv[i], "--version"))
            next_action = ACTION_VERSION;
        else if (!strcmp(argv[i], "--check"))
            next_action = ACTION_CHECK;
        else if (!strncmp(argv[i], prefix, sizeof(prefix) - 1)) {
            if (have_storage_path || '\0' == argv[i][sizeof(prefix) - 1]) {
                fprintf(stderr, "storage-path 参数为空或重复\n");
                return 2;
            }
            storage_path = argv[i] + sizeof(prefix) - 1;
            have_storage_path = 1;
            continue;
        } else {
            fprintf(stderr, "不支持的参数：%s；使用 --help 查看帮助\n", argv[i]);
            return 2;
        }

        if (ACTION_NONE != action) {
            fprintf(stderr, "--help、--version 和 --check 每次只能选择一个\n");
            return 2;
        }
        action = next_action;
    }

    if (have_storage_path && ACTION_CHECK != action) {
        fprintf(stderr, "--storage-path 必须与 --check 一起使用\n");
        return 2;
    }

    if (ACTION_NONE == action || ACTION_HELP == action) {
        print_usage(argv[0]);
        return EXIT_SUCCESS;
    }
    if (ACTION_VERSION == action) {
        printf("%s %s\n", APP_NAME, APP_VERSION);
        return EXIT_SUCCESS;
    }

    /* 本阶段是一次性只读检查，完成后退出，不伪造尚未实现的业务循环。 */
    ret = env_check(storage_path);
    if (0 > ret)
        return EXIT_FAILURE;

    return EXIT_SUCCESS;
}
