#include <dirent.h> /* 枚举录音的日期目录与片段目录。 */
#include <errno.h> /* 区分空目录、权限错误和信号打断。 */
#include <fcntl.h> /* 使用目录句柄按相对路径只读打开。 */
#include <string.h> /* 检查文件头与片段名并移动排序项。 */
#include <sys/stat.h> /* 确认 WAV 是普通文件且长度正确。 */
#include <unistd.h> /* 读取并关闭已打开的文件。 */
#include "screen_archive.h" /* 声明归档读取接口。 */
#include "wav_layout.h" /* SD 录音含扩展 RIFF 块，需要按真实偏移读取。 */
#include <time.h> /* 对 SD 副本按本地入库时间排序。 */

/* 作用  按归档目录的命名模式筛选条目。
 * 输入  待检查的名称和命名模式。
 * 输出  匹配返回 1，其余返回 0。 */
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

/* 作用  读取 WAV 头中的小端字段。
 * 输入  指向连续四字节的指针。
 * 输出  返回换算后的 32 位无符号数。 */
static uint32_t archive_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24); /* WAV 数值按小端解码，与 CPU 对齐方式无关。 */
}

/* 作用  从片段目录打开并验证实时录音。
 * 输入  目录描述符、恢复文件标记和字节数输出地址。
 * 输出  成功返回定位到 PCM 正文的描述符并填写长度，由调用者关闭，失败返回 -1。 */
int screen_archive_wav_in(int dir, int recovered, uint32_t *pcm_bytes)
{
    uint8_t header[44]; /* 本上位机生成的标准 PCM WAV 头。 */
    struct stat info; /* 实际文件大小和类型。 */
    uint32_t bytes; /* PCM 数据块的字节数。 */
    ssize_t size; /* read 的有符号结果。 */
    int fd, error; /* 通过文件描述符读取录音，并保留失败原因。 */

    fd = openat(dir, recovered ? "audio.recovered.wav" : "audio.wav", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC); /* 只看已发布文件，跳过临时文件和链接。 */
    if (0 > fd) /* 没有正式 WAV 时该片段可能仍在接收。 */
        return -1; /* 不影响已经完成的其他片段。 */
    if (0 > fstat(fd, &info)) /* 读取文件类型和长度失败。 */
        goto out; /* 关闭已经打开的描述符。 */
    if (!S_ISREG(info.st_mode)) /* 不从设备、管道或目录读取音频。 */
        goto invalid; /* 将错误格式与普通打开错误区分。 */
    do { /* 被信号打断可以从相同位置重读文件头。 */
        size = pread(fd, header, sizeof(header), 0); /* 不遍历音频正文。 */
    } while (0 > size && EINTR == errno); /* 其余错误不重试。 */
    if (0 > size) /* 保留读取失败的实际 errno。 */
        goto out; /* 关闭不能继续使用的文件。 */
    if ((ssize_t)sizeof(header) != size || memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVEfmt ", 8) ||
        memcmp(header + 36, "data", 4) || 16 != archive_u32(header + 16) ||
        0x00010001 != archive_u32(header + 20) || 16000 != archive_u32(header + 24) ||
        32000 != archive_u32(header + 28) || 0x00100002 != archive_u32(header + 32)) /* 只识别本程序的 16kHz 单声道 PCM16。 */
        goto invalid; /* 未知格式或截断文件不显示为可用录音。 */
    bytes = archive_u32(header + 40); /* 读取 WAV 声明的实际音频字节数。 */
    if (0 == bytes || 0 != bytes % 640 || (uint64_t)bytes + 36 != archive_u32(header + 4) ||
        (uint64_t)info.st_size != (uint64_t)bytes + sizeof(header)) /* 样本必须由完整的 20 毫秒帧组成。 */
        goto invalid; /* 头部与实际文件不一致时跳过。 */
    if (lseek(fd,44,SEEK_SET)<0) goto out; /* 普通归档的回放起点固定为数据块正文。 */
    *pcm_bytes = bytes; /* 上层可以按此值计算时长或播放数据。 */
    return fd; /* 调用者取得已核验的 WAV 文件描述符。 */
invalid:
    errno = EINVAL; /* 文件存在但没有符合本项目的 WAV 结构。 */
out:
    error = errno; /* 关闭文件前保存具体错误。 */
    close(fd); /* 出错的文件不交给调用方。 */
    errno = error; /* 保留失败的真正原因。 */
    return -1; /* 目录遍历可以跳过这一条。 */
}

/* 作用  按时间从新到旧插入一条录音。
 * 输入  列表、容量、现有条数地址和候选条目。
 * 输出  原地更新列表与条数，满时只保留较新的条目。 */
static void archive_insert(struct screen_recording *items, size_t capacity, size_t *count, const struct screen_recording *item)
{
    size_t at = 0; /* 在按时间降序排列的数组中寻找插入位置。 */

    while (at < *count && 0 < strcmp(items[at].order, item->order)) /* 录音名以日期时间开头，字符串顺序就是时间顺序。 */
        at++; /* 保留更新的录音在前面。 */
    if (at == capacity) /* 已有足够多的更新录音。 */
        return; /* 忽略这条较旧记录。 */
    if (*count < capacity) /* 数组仍有空间时先增加元素数量。 */
        (*count)++; /* 满数组会舍弃最后一条最旧记录。 */
    memmove(items + at + 1, items + at, (*count - at - 1) * sizeof(*items)); /* 区间重叠，使用 memmove 保持顺序。 */
    items[at] = *item; /* 只复制片段名和时长，不持有文件句柄。 */
}

/* 作用  收集某一天目录中的有效录音。
 * 输入  根目录描述符、日期目录名、目标数组、容量和条数地址。
 * 输出  将片段并入列表，成功返回 0，遍历失败返回 -1。 */
static int archive_date(int root, const char *name, struct screen_recording *items, size_t capacity, size_t *count)
{
    struct screen_recording item = {0}; /* 重用一条候选录音记录。 */
    struct dirent *entry; /* 当前日期目录中的片段。 */
    DIR *date; /* 目录流接管打开的目录描述符。 */
    uint32_t bytes; /* 上位机固定 PCM 格式的数据字节数。 */
    int fd, clip, wav, error; /* 目录、文件描述符与 readdir 的实际错误码。 */

    fd = openat(root, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 限定在已选录音根目录。 */
    if (0 > fd) /* 其他应用可能并发移动目录。 */
        return 0; /* 本轮跳过不能读取的日期。 */
    date = fdopendir(fd); /* 建成目录流后由 closedir 释放 fd。 */
    if (NULL == date) { /* 目录流没有接管描述符。 */
        close(fd); /* 回收已经打开的目录。 */
        return -1; /* 返回目录查询失败。 */
    }
    memcpy(item.day, name, sizeof(item.day)); /* 日期长度和终止符已经由调用方核验。 */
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
        item.recovered = 0; /* 默认优先原始完成 WAV。 */
        wav = screen_archive_wav_in(clip, item.recovered, &bytes); /* 沿用播放时同一份 WAV 头校验。 */
        if (0 > wav && ENOENT == errno) { /* 只在找不到正常 WAV 时查看另存的恢复结果。 */
            item.recovered = 1; /* 界面必须标出这只是已验证的前缀。 */
            wav = screen_archive_wav_in(clip, item.recovered, &bytes); /* 对恢复 WAV 执行完全相同的检查。 */
        }
        if (0 <= wav) { /* 只列出已完成且当前可播放的录音。 */
            close(wav); /* 枚举阶段不持有列表中文件的描述符。 */
            item.duration_ms = bytes / 32; /* 16kHz 单声道 16bit 相当于每毫秒 32 字节。 */
            memcpy(item.name,entry->d_name,22); /* 固定 21 字节的实时片段名加结束符。 */
            memcpy(item.order,entry->d_name,22); /* 保留实时片段原有的时间顺序。 */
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

/* 作用  检查 SD 补传文件名是否符合固件约定。
 * 输入  目录项名称。
 * 输出  符合字符、长度和扩展名规则返回 1，其余返回 0。 */
static int sd_name(const char *name)
{
    size_t size=strlen(name); /* 固件只发布有限长度的 ASCII 文件名。 */
    if (size<5 || size>43 || strcmp(name+size-4,".wav")) return 0; /* 部分文件和目录项不进入列表。 */
    return strspn(name,"abcdefghijklmnopqrstuvwxyz0123456789_")==size-4; /* 仅允许固件文件基名。 */
}

/* 作用  打开 SD 补传文件并定位真实音频数据块。
 * 输入  目录描述符、文件名、数据长度及文件属性输出地址。
 * 输出  成功填写属性与长度并返回调用者负责关闭的描述符，失败返回 -1。 */
static int sd_open(int dir,const char *name,uint32_t *bytes,struct stat *info)
{
    long start=0; /* 实际 PCM 起点可能在 512 字节边界。 */
    int fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC); /* 不跟随 SD 目录中的软链接。 */
    if (fd<0) return -1; /* 路径已发生变化。 */
    FILE *f=fdopen(fd,"rb"); /* 用同一个文件检查结构和类型。 */
    if (!f) { close(fd); return -1; } /* 未接管的描述符要归还。 */
    int result=-1; /* 只有完整 WAV 才可回听。 */
    if (!fstat(fd,info) && S_ISREG(info->st_mode) && !wav_layout(f,&start,bytes)) result=dup(fd); /* 播放持有独立描述符。 */
    fclose(f); /* 先关闭解析流，再重置共享的读位置。 */
    if (result>=0 && (fcntl(result,F_SETFD,FD_CLOEXEC)<0 || lseek(result,start,SEEK_SET)<0)) { /* 必须定位到真正的音频。 */
        close(result); /* 当前位置不可用。 */
        return -1; /* 不把元数据送进扬声器。 */
    }
    return result; /* 当前读位置为样本零。 */
}

/* 作用  将补传目录中的录音加入屏幕列表。
 * 输入  根目录描述符、列表、容量和条数地址。
 * 输出  更新列表，目录缺失或成功返回 0，访问错误返回 -1。 */
static int archive_sd(int root,struct screen_recording *items,size_t capacity,size_t *count)
{
    int fd=openat(root,"SD",O_RDONLY|O_NOFOLLOW|O_DIRECTORY|O_CLOEXEC); /* 目录在首次补传后建立。 */
    if (fd<0) return errno==ENOENT?0:-1; /* 缺少 SD 副本时继续列本地录音。 */
    DIR *dir=fdopendir(fd); /* 归目录流管理。 */
    if (!dir) { close(fd); return -1; } /* 打开目录失败。 */
    int rc=0; /* 遍历中如有目录错误需要反馈。 */
    for (;;) { /* 只保留最近的有限条资料。 */
        errno=0; /* 区分正常末尾和系统故障。 */
        struct dirent *entry=readdir(dir); /* 每次读一个本地文件名。 */
        if (!entry) { rc=errno?-1:0; break; } /* 到达目录末尾。 */
        if (!sd_name(entry->d_name)) continue; /* 跳过断点文件及无关资料。 */
        struct stat st; /* 时间来自已经打开的普通文件。 */
        uint32_t bytes=0; /* 只计算 PCM 区。 */
        int wav=sd_open(fd,entry->d_name,&bytes,&st); /* RIFF 扩展块及长度都需通过检查。 */
        if (wav<0) continue; /* 半成品不公开。 */
        close(wav); /* 选择播放时再打开。 */
        struct screen_recording item={0}; /* 当前 SD 副本。 */
        struct tm t; /* 以本系统时间构造排序键。 */
        if (!localtime_r(&st.st_mtime,&t) || !strftime(item.order,sizeof(item.order),"%Y%m%d_%H%M%S_00000",&t)) continue; /* 日期不可表示。 */
        strcpy(item.day,"SD"); /* 区分资料来自卡内补传。 */
        memcpy(item.name,entry->d_name,strlen(entry->d_name)+1); /* 名称长度已验证。 */
        item.duration_ms=(uint32_t)(((uint64_t)bytes+31)/32); /* 允许最后不足一毫秒。 */
        archive_insert(items,capacity,count,&item); /* 与实时录音共用触摸列表。 */
    }
    closedir(dir); /* 同时释放 fd。 */
    return rc; /* 返回本轮读取结果。 */
}

/* 作用  读取实时归档和 SD 补传录音供面板浏览。
 * 输入  录音根路径、输出数组、容量和条数地址。
 * 输出  填写按时间排序的条目和数量，成功或根目录尚未创建返回 0，错误返回 -1。 */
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
    if (!error && archive_sd(dirfd(days),items,capacity,count)) error=errno; /* 把已经完成的 SD WAV 一起显示。 */
    if (0 > closedir(days) && 0 == error) /* 关闭时检查系统返回值。 */
        error = errno; /* 没有更早错误时记录本次故障。 */
    if (0 != error) { /* 刷新异常时把系统错误交给调用者。 */
        errno = error; /* 恢复保存的错误码。 */
        return -1; /* 界面可标注列表可能不完整。 */
    }
    return 0; /* 最近录音按时间降序保存在数组中。 */
}

/* 作用  按列表条目重新打开并检查选中的录音。
 * 输入  录音根、条目、PCM 字节数输出地址。
 * 输出  成功返回可读的 PCM 描述符并填写字节数，由调用者关闭，失败返回 -1。 */
int screen_archive_open(const char *root, const struct screen_recording *item, uint32_t *bytes)
{
    int root_fd, day_fd, clip_fd, wav_fd = -1, error; /* 逐级获得目录句柄，保留首次失败原因。 */

    if (!strcmp(item->day,"SD") && sd_name(item->name)) { /* 对卡上的逻辑 WAV 重验实际数据块位置。 */
        struct stat info; /* 只播放仍是普通文件的条目。 */
        root_fd=open(root,O_RDONLY|O_DIRECTORY|O_CLOEXEC); /* 仅访问这个录音根。 */
        if (root_fd<0) return -1; /* 整个录音目录不可访问。 */
        day_fd=openat(root_fd,"SD",O_RDONLY|O_NOFOLLOW|O_DIRECTORY|O_CLOEXEC); /* 防止目录被替换为链接。 */
        close(root_fd); /* 子目录句柄已经独立。 */
        if (day_fd<0) return -1; /* 已移除 SD 目录。 */
        wav_fd=sd_open(day_fd,item->name,bytes,&info); /* 兼容带有备注和时间戳的 JUNK 块。 */
        close(day_fd); /* 只将 WAV 交给调用者。 */
        return wav_fd; /* 与实时归档共享正常播放入口。 */
    }
    if (!archive_matches(item->day, "####-##-##") || !archive_matches(item->name, "########_######_#####")) { /* 仅接受本项目的归档名称。 */
        errno = EINVAL; /* 名称无效时不读取目录。 */
        return -1; /* 拒绝异常路径。 */
    }
    root_fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* 录音根目录由用户在命令行选择。 */
    if (0 > root_fd) /* 根目录缺少时返回实际错误。 */
        return -1; /* 未取得需要关闭的资源。 */
    day_fd = openat(root_fd, item->day, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 日期目录不能是符号链接。 */
    if (0 <= day_fd) { /* 目录可能在界面刷新前被移走。 */
        clip_fd = openat(day_fd, item->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 仅使用已保存片段所在目录。 */
        if (0 <= clip_fd) { /* 片段依旧存在时打开当前 WAV。 */
            wav_fd = screen_archive_wav_in(clip_fd, item->recovered, bytes); /* 使用列表选中的同一个已发布文件类型。 */
            error = errno; /* 关闭目录不能覆盖打开失败的原因。 */
            close(clip_fd); /* 已打开的 WAV 不再依赖该目录句柄。 */
            errno = error; /* 交给调用方显示实际错误。 */
        }
        error = errno; /* 保存片段目录或 WAV 的失败原因。 */
        close(day_fd); /* 释放日期目录。 */
        errno = error; /* 保留之前的 errno。 */
    }
    error = errno; /* 保存目录遍历的最终状态。 */
    close(root_fd); /* 归档根目录也无需保留。 */
    errno = error; /* 关闭错误时仍以本次打开失败为准。 */
    return wav_fd; /* 播放进程只持有回放所需文件。 */
}
