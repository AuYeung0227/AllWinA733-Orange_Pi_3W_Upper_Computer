#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif

#include "app.h"
#include "env_check.h"

#define BOARD_MODEL_PATH "/proc/device-tree/model"
#define BLUETOOTH_CLASS_PATH "/sys/class/bluetooth"
#define SYSTEM_BUS_PATH "/run/dbus/system_bus_socket"
#define MIB_BYTES (1024ULL * 1024ULL)

/* 作用  从设备树读取并显示当前开发板型号。
 * 输入  无参数，读取系统提供的型号文件。
 * 输出  将型号或读取情况输出到终端，无返回值。 */
static void show_board_model(void)
{
    char buf[256] = {0};
    size_t used = 0;
    size_t i;
    ssize_t ret;
    int fd;

    fd = open(BOARD_MODEL_PATH, O_RDONLY | O_CLOEXEC);
    if (0 > fd) {
        printf("Board model: unavailable (%s)\n", strerror(errno));
        return;
    }

    /* 设备树属性可能以 NUL 结尾，读取时同时处理短读和 EINTR。 */
    while (used < sizeof(buf) - 1) {
        ret = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (0 > ret) {
            if (EINTR == errno)
                continue;
            perror("read board model error");
            goto out;
        }
        if (0 == ret)
            break;
        used += (size_t)ret;
    }

    for (i = 0; i < used; i++) {
        if ('\0' == buf[i] || '\n' == buf[i] || '\r' == buf[i]) {
            buf[i] = '\0';
            break;
        }
    }
    printf("Board model: %s%s\n", '\0' == buf[0] ? "empty" : buf,
           used == sizeof(buf) - 1 ? " (buffer limit reached)" : "");

out:
    if (0 > close(fd))
        perror("close board model error");
}

/* 作用  识别形如 hci0 的蓝牙控制器条目名。
 * 输入  待检查的目录项名称 name。
 * 输出  符合命名规则返回 1，否则返回 0。 */
static int is_hci_name(const char *name)
{
    size_t i;

    if (0 != strncmp(name, "hci", 3) || '\0' == name[3])
        return 0;

    for (i = 3; '\0' != name[i]; i++) {
        if (name[i] < '0' || name[i] > '9')
            return 0;
    }
    return 1;
}

/* 作用  枚举系统暴露的蓝牙 HCI 条目。
 * 输入  无参数，查看系统蓝牙设备目录。
 * 输出  打印设备条目和可见情况，无返回值。 */
static void show_bluetooth_entries(void)
{
    struct dirent *entry = NULL;
    struct stat file_stat = {0};
    DIR *dir = NULL;
    unsigned int count = 0;

    /* 仅枚举 HCI 名称，不读取设备地址，也不建立任何蓝牙连接。 */
    dir = opendir(BLUETOOTH_CLASS_PATH);
    if (NULL == dir) {
        printf("Bluetooth HCI: unavailable (%s)\n", strerror(errno));
    } else {
        for (;;) {
            errno = 0;
            entry = readdir(dir);
            if (NULL == entry) {
                if (0 != errno)
                    perror("readdir bluetooth error");
                break;
            }
            if (is_hci_name(entry->d_name)) {
                printf("Bluetooth HCI entry: %s\n", entry->d_name);
                count++;
            }
        }
        printf("Bluetooth HCI count: %u (presence only)\n", count);
        if (0 > closedir(dir))
            perror("closedir bluetooth error");
    }

    if (0 > stat(SYSTEM_BUS_PATH, &file_stat)) {
        printf("D-Bus socket: unavailable (%s)\n", strerror(errno));
    } else if (S_ISSOCK(file_stat.st_mode)) {
        printf("D-Bus socket: present (service not queried)\n");
    } else {
        printf("D-Bus socket: path exists but is not a socket\n");
    }
}

/* 作用  查询录音目标所在文件系统的容量和写入条件。
 * 输入  要检查的目录路径 path。
 * 输出  打印空间和预检查信息，可完成检查返回 0，错误返回 -1。 */
static int show_storage(const char *path)
{
    struct stat file_stat = {0};
    struct statvfs fs_info = {0};
    unsigned long long unit;
    unsigned long long total;
    unsigned long long available;
    int ret = 0;

    if (0 > stat(path, &file_stat)) {
        perror("stat storage path error");
        return -1;
    }
    if (!S_ISDIR(file_stat.st_mode)) {
        fprintf(stderr, "存储检查路径不是目录：%s\n", path);
        return -1;
    }
    if (0 > statvfs(path, &fs_info)) {
        perror("statvfs error");
        return -1;
    }

    unit = 0 != fs_info.f_frsize ? fs_info.f_frsize : fs_info.f_bsize;
    total = (unsigned long long)fs_info.f_blocks * unit;
    available = (unsigned long long)fs_info.f_bavail * unit;
    printf("Storage path: %s\n", path);
    printf("Storage total: %llu MiB\n", total / MIB_BYTES);
    printf("Storage available: %llu MiB\n", available / MIB_BYTES);

    /* 权限与挂载标志只能作预检查，本阶段不通过写文件来测试。 */
    if (0 > access(path, W_OK | X_OK)) {
        perror("access storage path error");
        ret = -1;
    }
    if (0 != (fs_info.f_flag & ST_RDONLY)) {
        fprintf(stderr, "存储检查路径所在文件系统为只读\n");
        ret = -1;
    }
    printf("Storage precheck: %s (no write attempted)\n",
           0 == ret ? "writable by access/mount flags" : "unavailable");
    return ret;
}

/* 作用  执行接收端的只读环境检查。
 * 输入  用于空间检查的存储路径 storage_path。
 * 输出  显示板型、系统、存储及蓝牙信息，正常返回 0，错误返回 -1。 */
int env_check(const char *storage_path)
{
    struct utsname system_info = {0};
    struct sysinfo memory_info = {0};
    unsigned long long total;
    unsigned long long free_bytes;
    int failed = 0;

    printf("%s %s\n", APP_NAME, APP_VERSION);
    printf("M0：只读环境检查；不扫描、不连接、不控制眼镜，不创建录音文件。\n");

    if (0 > uname(&system_info)) {
        perror("uname error");
        failed = 1;
    } else {
        printf("System: %s\n", system_info.sysname);
        printf("Kernel: %s\n", system_info.release);
        printf("Architecture: %s\n", system_info.machine);
        if (strcmp(system_info.machine, "aarch64"))
            printf("提示：当前不是 aarch64 目标环境，主机结果不能代替板端验收。\n");
    }

#ifdef __GLIBC__
    printf("libc: glibc %s\n", gnu_get_libc_version());
#else
    printf("libc: non-glibc or unidentified\n");
#endif
    show_board_model();

    if (0 > sysinfo(&memory_info)) {
        perror("sysinfo error");
        failed = 1;
    } else {
        total = (unsigned long long)memory_info.totalram * memory_info.mem_unit;
        free_bytes = (unsigned long long)memory_info.freeram * memory_info.mem_unit;
        printf("Memory total: %llu MiB\n", total / MIB_BYTES);
        printf("Memory free: %llu MiB (not MemAvailable)\n", free_bytes / MIB_BYTES);
    }

    if (0 > show_storage(storage_path))
        failed = 1;
    show_bluetooth_entries();

    printf("尚待验证：BlueZ 服务、眼镜连接、实际 MTU、持续收音与屏幕。\n");
    if (failed) {
        fprintf(stderr, "M0 基础查询有失败项，请按具体错误处理。\n");
        return -1;
    }

    printf("M0 基础信息查询完成，不代表蓝牙或录音功能验收通过。\n");
    return 0;
}
