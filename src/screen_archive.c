#include <dirent.h> /* 枚举录音的日期目录与片段目录。 */
#include <errno.h> /* 区分空目录、权限错误和信号打断。 */
#include <fcntl.h> /* 使用目录句柄按相对路径只读打开。 */
#include <string.h> /* 检查文件头与片段名并移动排序项。 */
#include <sys/stat.h> /* 确认 WAV 是普通文件且长度正确。 */
#include <unistd.h> /* 读取并关闭已打开的文件。 */
#include "screen_archive.h" /* 声明归档读取接口。 */

static int archive_matches(const char *name, const char *pattern)
{
    size_t i; /* 分别比较每个固定字符和数字位置。 */

    if (strlen(name) != strlen(pattern)) /* 固定长度避免给屏幕传入意外的目录名。 */
        return 0; /* 只处理本程序生成的命名格式。 */
    for (i = 0; '\0' != pattern[i]; i++) { /* 模板中的 # 代表一位 ASCII 数字。 */
        if ('#' == pattern[i]) { /* 日期、时间和编号是十进制。 */
            if ('0' > name[i] || '9' < name[i]) /* 排除空白和其他字符。 */
                return 0; /* 当前目录不属于识别范围。 */
        } else if (pattern[i] != name[i]) { /* 连字符及下划线必须匹配。 */
            return 0; /* 跳过非录音目录。 */
        }
    }
    return 1; /* 目录名可以安全用于固定布局和排序。 */
}

static uint32_t archive_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24); /* WAV 数值按小端解码，与 CPU 对齐方式无关。 */
}

static int archive_duration(int dir, uint32_t *milliseconds)
{
    uint8_t header[44]; /* 本上位机生成的标准 PCM WAV 头。 */
    struct stat info; /* 实际文件大小和类型。 */
    uint32_t bytes; /* PCM 数据块的字节数。 */
    ssize_t size; /* read 的有符号结果。 */
    int ret = 0, fd; /* 一表示已完成零表示不纳入列表。 */

    fd = openat(dir, "audio.wav", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC); /* 只看已发布文件，跳过临时文件和链接。 */
    if (0 > fd) /* 没有正式 WAV 时该片段可能仍在接收。 */
        return 0; /* 不影响已经完成的其他片段。 */
    if (0 > fstat(fd, &info) || !S_ISREG(info.st_mode)) /* 不从设备、管道或目录读取音频。 */
        goto out; /* 关闭已经打开的描述符。 */
    do { /* 被信号打断可以从相同位置重读文件头。 */
        size = pread(fd, header, sizeof(header), 0); /* 不遍历音频正文。 */
    } while (0 > size && EINTR == errno); /* 其余错误不重试。 */
    if ((ssize_t)sizeof(header) != size || memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVEfmt ", 8) ||
        memcmp(header + 36, "data", 4) || 16 != archive_u32(header + 16) ||
        0x00010001 != archive_u32(header + 20) || 16000 != archive_u32(header + 24) ||
        32000 != archive_u32(header + 28) || 0x00100002 != archive_u32(header + 32)) /* 只识别本程序的 16kHz 单声道 PCM16。 */
        goto out; /* 未知格式或截断文件不显示为可用录音。 */
    bytes = archive_u32(header + 40); /* 读取 WAV 声明的实际音频字节数。 */
    if (0 == bytes || 0 != bytes % 640 || (uint64_t)bytes + 36 != archive_u32(header + 4) ||
        (uint64_t)info.st_size != (uint64_t)bytes + sizeof(header)) /* 样本必须由完整的 20 毫秒帧组成。 */
        goto out; /* 头部与实际文件不一致时跳过。 */
    *milliseconds = bytes / 32; /* 32 千字节每秒，相当于每毫秒 32 字节。 */
    ret = 1; /* 当前录音可以加入列表。 */
out:
    close(fd); /* 读取结束，归档中的文件内容保持原样。 */
    return ret; /* 把可用状态交给日期目录遍历。 */
}

static void archive_insert(struct screen_recording *items, size_t capacity, size_t *count, const struct screen_recording *item)
{
    size_t at = 0; /* 在按时间降序排列的数组中寻找插入位置。 */

    while (at < *count && 0 < strcmp(items[at].name, item->name)) /* 录音名以日期时间开头，字符串顺序就是时间顺序。 */
        at++; /* 保留更新的录音在前面。 */
    if (at == capacity) /* 已有足够多的更新录音。 */
        return; /* 忽略这条较旧记录。 */
    if (*count < capacity) /* 数组仍有空间时先增加元素数量。 */
        (*count)++; /* 满数组会舍弃最后一条最旧记录。 */
    memmove(items + at + 1, items + at, (*count - at - 1) * sizeof(*items)); /* 区间重叠，使用 memmove 保持顺序。 */
    items[at] = *item; /* 只复制片段名和时长，不持有文件句柄。 */
}

static int archive_date(int root, const char *name, struct screen_recording *items, size_t capacity, size_t *count)
{
    struct screen_recording item = {0}; /* 重用一条候选录音记录。 */
    struct dirent *entry; /* 当前日期目录中的片段。 */
    DIR *date; /* 目录流接管打开的目录描述符。 */
    int fd, clip, error; /* 目录描述符与 readdir 的实际错误码。 */

    fd = openat(root, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 限定在已选录音根目录。 */
    if (0 > fd) /* 其他应用可能并发移动目录。 */
        return 0; /* 本轮跳过不能读取的日期。 */
    date = fdopendir(fd); /* 建成目录流后由 closedir 释放 fd。 */
    if (NULL == date) { /* 目录流没有接管描述符。 */
        close(fd); /* 回收已经打开的目录。 */
        return -1; /* 返回目录查询失败。 */
    }
    for (;;) { /* 读到目录末尾或真实系统错误时结束。 */
        errno = 0; /* 让空返回可以明确区分目录末尾与出错。 */
        entry = readdir(date); /* 目录项的指针只用到下一次调用前。 */
        if (NULL == entry) /* 到达末尾或者发生错误。 */
            break; /* 在下方保留 errno。 */
        if (!archive_matches(entry->d_name, "########_######_#####")) /* 只检查本应用的片段目录。 */
            continue; /* 跳过无关文件。 */
        clip = openat(fd, entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 防止访问录音树以外的文件。 */
        if (0 > clip) /* 片段已经移动或无法访问。 */
            continue; /* 其他条目仍可显示。 */
        if (archive_duration(clip, &item.duration_ms)) { /* 只有 WAV 已发布且头部完整才加入。 */
            memcpy(item.name, entry->d_name, sizeof(item.name)); /* 名称和终止符长度已校验。 */
            archive_insert(items, capacity, count, &item); /* 保存最近的有限条目。 */
        }
        close(clip); /* 当前片段的读取结束。 */
    }
    error = errno; /* 关闭目录可能改变 errno，先记下遍历结果。 */
    if (0 > closedir(date)) /* 检查归还目录描述符的结果。 */
        return -1; /* 保留系统报告的失败。 */
    if (0 != error) { /* readdir 真正发生了故障。 */
        errno = error; /* 将具体原因留给界面入口打印。 */
        return -1; /* 不把异常和正常末尾混为一谈。 */
    }
    return 0; /* 该日期查询完成。 */
}

int screen_archive_read(const char *root, struct screen_recording *items, size_t capacity, size_t *count)
{
    DIR *days; /* 根目录流。 */
    struct dirent *entry; /* 每轮的日期目录项。 */
    int error = 0; /* 记下第一次发生的遍历错误。 */

    *count = 0; /* 每次刷新走完整扫描，不叠加旧的结果。 */
    days = opendir(root); /* 用户指定的归档根目录只读访问。 */
    if (NULL == days) /* 尚未开始录音时目录可以不存在。 */
        return ENOENT == errno ? 0 : -1; /* 缺少目录等同于空，其他错误保留。 */
    for (;;) { /* 逐个扫描日期目录。 */
        errno = 0; /* 清除上一次操作留下的错误码。 */
        entry = readdir(days); /* 取得日期字符串。 */
        if (NULL == entry) { /* 正常读完或发生系统错误。 */
            if (0 == error) /* 若更早有错误则优先保留。 */
                error = errno; /* 零表示正常到达末尾。 */
            break; /* 结束根目录遍历。 */
        }
        if (archive_matches(entry->d_name, "####-##-##") && 0 > archive_date(dirfd(days), entry->d_name, items, capacity, count) && 0 == error) /* 仅打开符合录音日期格式的目录。 */
            error = errno; /* 其他日期仍可继续扫描。 */
    }
    if (0 > closedir(days) && 0 == error) /* 关闭时检查系统返回值。 */
        error = errno; /* 没有更早错误时记录本次故障。 */
    if (0 != error) { /* 刷新异常时把系统错误交给调用者。 */
        errno = error; /* 恢复保存的错误码。 */
        return -1; /* 界面可标注列表可能不完整。 */
    }
    return 0; /* 最近录音按时间降序保存在数组中。 */
}
