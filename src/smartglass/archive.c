#include <dirent.h> /* 枚举录音日期和片段目录。 */
#include <errno.h> /* 文件调用失败时保留具体系统错误。 */
#include <fcntl.h> /* 使用目录描述符打开同目录文件。 */
#include <stdio.h> /* 格式化临时文件名并输出恢复结果。 */
#include <string.h> /* 检查固定文件标识和生成 WAV 头。 */
#include <sys/file.h> /* flock 协调录音与恢复。 */
#include <sys/stat.h> /* 检查普通文件与实际长度。 */
#include <sys/statvfs.h> /* 读取普通用户可用磁盘空间。 */
#include <unistd.h> /* 提供读写、同步及关闭描述符。 */
#include "archive.h" /* 归档程序和接收程序共用的文件规则。 */

#define BYTES_PER_MIB UINT64_C(1048576) /* MiB 使用 1024 × 1024 字节。 */
#define CHECKPOINT_NAME "audio.checkpoint" /* 已落盘的连续 PCM 前缀记录。 */
#define CHECKPOINT_TEMP "audio.checkpoint.tmp" /* 本片段的检查点暂存文件。 */
#define RECOVERED_NAME "audio.recovered.wav" /* 单独标识恢复结果，避免与正常录音混淆。 */

/* 作用  为录音或恢复取得目录锁。
 * 输入  根目录描述符 root_fd 和是否独占的标志。
 * 输出  返回锁描述符，关闭后释放锁，失败返回 -1。 */
int archive_lock(int root_fd, int exclusive)
{
    struct stat st; /* 锁文件应为普通文件。 */
    int fd, error; /* 文件描述符和清理前保留的失败原因。 */

    fd = openat(root_fd, ".smartglass.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600); /* 固定用同一个文件协调同一录音根目录。 */
    if (0 > fd) /* 符号链接、权限错误等均拒绝。 */
        return -1; /* 将真实系统错误交给调用方。 */
    if (0 > fstat(fd, &st)) /* 确认取得的文件属性。 */
        goto fail; /* 属性未知时不尝试获取锁。 */
    if (!S_ISREG(st.st_mode)) { /* 避免锁定设备或管道。 */
        errno = EINVAL; /* 让用户能定位非普通锁文件。 */
        goto fail; /* 收回锁文件描述符。 */
    }
    if (0 > flock(fd, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB)) /* 恢复需独占，录音会话之间可共享。 */
        goto fail; /* 已经有冲突时立即告诉调用方。 */
    return fd; /* 锁随描述符保持，无需删除锁文件。 */
fail:
    error = errno; /* 清理时保留产生失败的系统错误。 */
    close(fd); /* 此处没有需要继续持有的锁。 */
    errno = error; /* 恢复原始错误码。 */
    return -1; /* 本次没有取得所需锁。 */
}

/* 作用  确认本次归档写入后仍保留要求的空间。
 * 输入  目标文件描述符、最低剩余 MiB、预计追加的字节数。
 * 输出  空间足够返回 0，空间不足或查询失败返回 -1。 */
int archive_check_space(int fd, uint32_t min_free_mib, uint64_t extra_bytes)
{
    struct statvfs st; /* 通过实际写入目录确定文件系统。 */
    uint64_t reserve = BYTES_PER_MIB * min_free_mib; /* 32 位 MiB 扩展到 64 位字节后不会溢出。 */
    uint64_t reserve_blocks, write_blocks; /* 将保留量和新文件需求分别换成分配块数。 */

    if (0 == min_free_mib) { /* 该参数始终表示正数保留量。 */
        errno = EINVAL; /* 拒绝调用者无意取消磁盘保护。 */
        return -1; /* 在空间查询之前结束。 */
    }
    if (0 > fstatvfs(fd, &st)) /* 统计失败时不能确认可用空间。 */
        return -1; /* 保留系统报告的错误。 */
    if (0 == st.f_frsize) { /* 防止使用无效的分配单位。 */
        errno = EOVERFLOW; /* 文件系统参数超范围。 */
        return -1; /* 不用错误值放行。 */
    }
    reserve_blocks = reserve / st.f_frsize + (0 != reserve % st.f_frsize); /* 剩余量按实际分配单位向上取整。 */
    write_blocks = extra_bytes / st.f_frsize + (0 != extra_bytes % st.f_frsize); /* 新文件末尾的部分块也会消耗完整一块。 */
    if ((uint64_t)st.f_bavail < reserve_blocks || (uint64_t)st.f_bavail - reserve_blocks < write_blocks ||
        (0 != st.f_files && 0 == st.f_favail)) { /* 先确认能减去保留量，再检查预计写入与索引节点。 */
        errno = ENOSPC; /* 空间不足时不删除旧录音。 */
        return -1; /* 上层停止新的磁盘写入。 */
    }
    return 0; /* 预检查通过，后续仍须处理实际写入错误。 */
}

/* 作用  处理短写和中断，完整写出一段数据。
 * 输入  目标 fd、缓冲 data 及字节数 size。
 * 输出  全部写完返回 0，写入失败返回 -1。 */
int archive_write_all(int fd, const void *data, size_t size)
{
    const uint8_t *bytes = data; /* 从尚未写出的第一个字节继续。 */
    ssize_t count; /* write 可能写入部分字节或被打断。 */

    while (0 < size) { /* 直到保存整块数据或发生故障。 */
        count = write(fd, bytes, size); /* 不假设单次写入就能完成请求。 */
        if (0 > count && EINTR == errno) /* 信号打断时从原进度继续。 */
            continue; /* 不把中断当成磁盘故障。 */
        if (0 >= count) { /* 无法推进时避免无限循环。 */
            if (0 == count) /* 零字节写入未提供 errno。 */
                errno = EIO; /* 明确报告写入无进展。 */
            return -1; /* 调用方负责保留或清理半成品。 */
        }
        bytes += count; /* 只跳过本次实际写出的字节。 */
        size -= (size_t)count; /* 更新还需要写出的总量。 */
    }
    return 0; /* 本次请求的全部字节均已写出。 */
}

/* 作用  从文件完整读取固定长度的数据。
 * 输入  源 fd、接收缓冲 data 和所需字节数 size。
 * 输出  填满缓冲返回 0，提前结束或读取失败返回 -1。 */
static int read_all(int fd, void *data, size_t size)
{
    uint8_t *bytes = data; /* 文件中已验证的连续字节从此处填入。 */
    ssize_t count; /* 保存实际读取数量。 */

    while (0 < size) { /* 短读时继续，直到目标缓冲填满。 */
        count = read(fd, bytes, size); /* 终止符不属于磁盘数据。 */
        if (0 > count && EINTR == errno) /* 信号打断不改变已读进度。 */
            continue; /* 重试剩余字节。 */
        if (0 >= count) { /* 在读取固定字节数前到达文件末尾。 */
            if (0 == count) /* EOF 不设置系统错误。 */
                errno = EIO; /* 明确标记已提交长度与实际数据不一致。 */
            return -1; /* 使用者不可发布不完整恢复文件。 */
        }
        bytes += count; /* 下轮从未填入的位置开始。 */
        size -= (size_t)count; /* 扣除本次实际读取的字节数。 */
    }
    return 0; /* 正好读取要求的字节数。 */
}

/* 作用  把整数编码成检查点或 WAV 使用的小端字段。
 * 输入  可写的四字节位置 bytes 及整数 value。
 * 输出  就地写入四个字节，无返回值。 */
static void put_u32(uint8_t *bytes, uint32_t value)
{
    unsigned int i; /* 四个小端字节的下标。 */

    for (i = 0; i < 4; i++) /* 先写最低八位，避免依赖 CPU 的大小端。 */
        bytes[i] = (uint8_t)(value >> (8 * i)); /* 逐字节写入。 */
}

/* 作用  解析归档中的四字节小端字段。
 * 输入  字段起始位置 bytes。
 * 输出  返回解码后的 32 位无符号数。 */
static uint32_t get_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24); /* 从四个小端字节恢复整数。 */
}

/* 作用  生成与当前解码帧数相符的 PCM WAV 头。
 * 输入  44 字节输出缓冲 header，以及 20 毫秒音频帧数 frames。
 * 输出  就地写入文件头，无返回值。 */
void archive_wav_header(uint8_t *header, uint32_t frames)
{
    uint32_t bytes = frames * ARCHIVE_PCM_FRAME_BYTES; /* 已验证的 PCM 字节数。 */

    memset(header, 0, ARCHIVE_WAV_HEADER_SIZE); /* 未单独设置的高位均为零。 */
    memcpy(header, "RIFF", 4); /* RIFF 容器标识。 */
    put_u32(header + 4, bytes + 36); /* RIFF 长度不含文件的最前面八字节。 */
    memcpy(header + 8, "WAVEfmt ", 8); /* 写入 WAV 类型和格式块标识。 */
    put_u32(header + 16, 16); /* 标准 PCM 格式块占 16 字节。 */
    header[20] = 1; /* 编码格式为 PCM。 */
    header[22] = 1; /* 录音只含一个声道。 */
    put_u32(header + 24, AUDIO_RATE); /* 每秒的采样数为 16 kHz。 */
    put_u32(header + 28, AUDIO_RATE * 2U); /* 单声道 PCM16 每秒的字节数。 */
    header[32] = 2; /* 一个样本块占两个字节。 */
    header[34] = 16; /* 每个样本为 16 位。 */
    memcpy(header + 36, "data", 4); /* 标识后续的 PCM 数据块。 */
    put_u32(header + 40, bytes); /* 播放器据此读取有效长度。 */
}

/* 作用  增量计算已提交 PCM 数据的 CRC32。
 * 输入  上一次的累计值 crc、新数据 data 及字节数 size。
 * 输出  返回可用于下一次更新的累计校验值。 */
uint32_t archive_crc32(uint32_t crc, const void *data, size_t size)
{
    const uint8_t *bytes = data; /* 校验对象为实际写入 WAV 的小端字节。 */
    unsigned int bit; /* 每字节更新八次反射多项式。 */

    while (0 < size) { /* 支持按帧或按读缓冲多次累计。 */
        crc ^= *bytes++; /* 先将当前字节并入累计值。 */
        for (bit = 0; bit < 8; bit++) /* 用 CRC32 的标准反射多项式更新每个位。 */
            crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xedb88320) : 0U); /* 最低位为一时再异或多项式。 */
        size--; /* 当前一个字节已经计入校验。 */
    }
    return crc; /* 保留未取反形式，供下一批字节继续计算。 */
}

/* 作用  持久化可恢复的 PCM 帧数及校验值。
 * 输入  片段目录描述符、已提交的帧数和累计 CRC。
 * 输出  成功提交检查点返回 0，写入或同步失败返回 -1。 */
int archive_checkpoint(int clip_fd, uint32_t frames, uint32_t crc)
{
    uint8_t entry[12] = {'S', 'G', 'C', '1'}; /* 固定版本、帧数和对应 PCM CRC32。 */
    int fd, ret, error; /* 暂存文件、读写结果及保留的系统错误。 */

    put_u32(entry + 4, frames); /* 恢复只读取这一帧数范围以内的数据。 */
    put_u32(entry + 8, crc); /* 存放已取反的最终校验值。 */
    fd = openat(clip_fd, CHECKPOINT_TEMP, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* 暂存文件禁止覆盖。 */
    if (0 > fd) /* 创建失败时仍保留之前的有效检查点。 */
        return -1; /* 调用方停止写入。 */
    ret = archive_write_all(fd, entry, sizeof(entry)); /* 写入整个固定长度的记录。 */
    if (0 == ret) /* 只有写全后才等待暂存文件同步。 */
        ret = fsync(fd); /* 提交前先让记录内容落盘。 */
    error = errno; /* close 可能修改当前错误码。 */
    if (0 > close(fd) && 0 == ret) { /* 关闭失败也不能发布新检查点。 */
        ret = -1; /* 继续清理本次暂存文件。 */
        error = errno; /* 保存关闭失败的原因。 */
    }
    if (0 == ret) { /* 内容齐全才原子替换旧检查点。 */
        ret = renameat(clip_fd, CHECKPOINT_TEMP, clip_fd, CHECKPOINT_NAME); /* 始终只暴露整条记录。 */
        error = errno; /* 保留替换失败原因。 */
    }
    if (0 > ret) { /* 本次暂存文件尚未变成检查点。 */
        unlinkat(clip_fd, CHECKPOINT_TEMP, 0); /* 仅移除本次确实创建的文件。 */
        errno = error; /* 清理后重新报告导致失败的调用。 */
        return -1; /* 保留上一份已提交检查点。 */
    }
    return fsync(clip_fd); /* 同步当前片段目录中的文件名变更。 */
}

/* 作用  安全打开片段目录中的普通文件。
 * 输入  目录描述符 clip_fd、相对文件名、属性缓冲 st。
 * 输出  成功填入 st 并返回描述符，调用者负责关闭，失败返回 -1。 */
static int open_regular(int clip_fd, const char *name, struct stat *st)
{
    int fd, error; /* 记录打开的文件与失败原因。 */

    fd = openat(clip_fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); /* 拒绝链接，管道也不能让恢复过程卡住。 */
    if (0 > fd) /* 不存在时由调用方按文件用途判断。 */
        return -1; /* 保留 openat 的系统错误。 */
    if (0 > fstat(fd, st)) { /* 通过实际描述符检查对象。 */
        error = errno; /* 保存属性读取失败原因。 */
    } else if (S_ISREG(st->st_mode)) { /* 数据与检查点必须是普通文件。 */
        return fd; /* 调用方获得普通文件描述符。 */
    } else { /* 设备文件等不参与恢复。 */
        error = EINVAL; /* 让恢复日志区分异常格式与文件不存在。 */
    }
    close(fd); /* 释放无法使用的描述符。 */
    errno = error; /* 继续报告原始失败原因。 */
    return -1; /* 没有可供恢复的普通文件。 */
}

/* 作用  读取并校验已提交的恢复记录。
 * 输入  片段目录描述符及接收帧数、CRC 的地址。
 * 输出  读到有效记录返回 1，不存在返回 0，损坏或读取失败返回 -1。 */
static int read_checkpoint(int clip_fd, uint32_t *frames, uint32_t *crc)
{
    struct stat st; /* 检查点必须匹配当前版本的固定长度。 */
    uint8_t entry[12]; /* 包含标识、帧数和 CRC32。 */
    int fd, ret, error; /* 读取状态与保存的 errno。 */

    fd = open_regular(clip_fd, CHECKPOINT_NAME, &st); /* 只打开已经提交的检查点。 */
    if (0 > fd) /* 老版本或未到检查点的片段没有此文件。 */
        return ENOENT == errno ? 0 : -1; /* 缺少检查点表示暂不恢复。 */
    ret = (off_t)sizeof(entry) == st.st_size ? read_all(fd, entry, sizeof(entry)) : -1; /* 读取固定版本的数据结构。 */
    error = (off_t)sizeof(entry) == st.st_size ? errno : EINVAL; /* 长度不符时报告无效记录。 */
    if (0 > close(fd) && 0 == ret) { /* 关闭失败也明确向上层报告。 */
        ret = -1; /* 不继续使用无法完整校验的文件。 */
        error = errno; /* 保存关闭失败原因。 */
    }
    if (0 > ret) { /* 文件内容不可用。 */
        errno = error; /* 恢复实际错误码。 */
        return -1; /* 保留源片段不动。 */
    }
    *frames = get_u32(entry + 4); /* 解析记录覆盖的音频帧数。 */
    *crc = get_u32(entry + 8); /* 读取已提交的完整校验值。 */
    if (memcmp(entry, "SGC1", 4) || 0 == *frames || ARCHIVE_WAV_MAX_FRAMES < *frames) { /* 检查标识、非空和 RIFF 上限。 */
        errno = EINVAL; /* 损坏的检查点不能作为恢复依据。 */
        return -1; /* 不发布不能验证的音频。 */
    }
    return 1; /* 可以按该检查点读取 PCM。 */
}

/* 作用  判断片段是否已经存在可用的 WAV 输出。
 * 输入  片段目录描述符 clip_fd。
 * 输出  存在返回 1，不存在返回 0，检查失败返回 -1。 */
static int has_wav(int clip_fd)
{
    struct stat st; /* 只检查名字，即便已有对象不是普通文件也不覆盖。 */

    if (0 == fstatat(clip_fd, "audio.wav", &st, AT_SYMLINK_NOFOLLOW)) /* 有正常录音时不另行恢复。 */
        return 1; /* 保留现有文件。 */
    if (ENOENT != errno) /* 无法确定目标状态时停止。 */
        return -1; /* 不冒险写入。 */
    if (0 == fstatat(clip_fd, RECOVERED_NAME, &st, AT_SYMLINK_NOFOLLOW)) /* 同一片段可重复扫描。 */
        return 1; /* 上次恢复过就跳过。 */
    return ENOENT == errno ? 0 : -1; /* 两个目标都不存在时才允许恢复。 */
}

/* 作用  用通过检查点校验的 PCM 前缀发布恢复副本。
 * 输入  片段目录、已定位的源 fd、帧数、预期 CRC 和空间下限。
 * 输出  成功生成恢复 WAV 返回 0，校验或 I/O 失败返回 -1。 */
static int recover_pcm(int clip_fd, int src, uint32_t frames, uint32_t expected_crc, uint32_t min_free_mib)
{
    uint8_t bytes[8192], header[ARCHIVE_WAV_HEADER_SIZE]; /* 使用固定缓冲分批复制，内存与录音长短无关。 */
    uint64_t remaining = (uint64_t)frames * ARCHIVE_PCM_FRAME_BYTES; /* 最多复制检查点覆盖的范围。 */
    uint32_t crc = ARCHIVE_CRC_INIT; /* 与录音时使用同一个 CRC32 初值。 */
    char temp[96]; /* 临时文件名只使用进程号和尝试序号。 */
    size_t count; /* 当前批次读取和写入的字节数。 */
    unsigned int attempt; /* 有旧暂存文件时最多搜索 32 个名字。 */
    int dst, error, ret = -1; /* 记录输出描述符、错误和最终结果。 */

    if (0 > archive_check_space(clip_fd, min_free_mib, remaining + sizeof(header))) /* 将完整恢复副本与最低保留量一并检查。 */
        return -1; /* 保留源文件等待释放空间。 */
    for (attempt = 0; attempt < 32; attempt++) { /* 避免上次异常退出或进程号重复导致无法重试。 */
        snprintf(temp, sizeof(temp), ".audio.recover-%ld-%u.tmp", (long)getpid(), attempt); /* 路径固定在该片段内。 */
        dst = openat(clip_fd, temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* 非独占创建可能覆盖其他文件。 */
        if (0 <= dst) /* 已给本次恢复取得独有的暂存文件。 */
            break; /* 从这里开始才能按名字清理。 */
        if (EEXIST != errno) /* 空间或权限错误不能靠换名字解决。 */
            return -1; /* 保留实际系统原因。 */
    }
    if (32 == attempt) /* 不做无界重试。 */
        return -1; /* 保留最后一次创建文件的失败原因。 */
    archive_wav_header(header, frames); /* 重新生成头部，忽略中断时可能被重写一半的原头。 */
    if (0 > archive_write_all(dst, header, sizeof(header))) /* 先将新文件头写入暂存文件。 */
        goto out; /* 失败时不公开最终文件。 */
    while (0 < remaining) { /* 校验并复制已提交的连续 PCM。 */
        count = remaining < sizeof(bytes) ? (size_t)remaining : sizeof(bytes); /* 最后一批按实际剩余长度读取。 */
        if (0 > read_all(src, bytes, count) || 0 > archive_write_all(dst, bytes, count)) /* 读取或写入出错均终止恢复。 */
            goto out; /* 不用残缺文件覆盖正常结果。 */
        crc = archive_crc32(crc, bytes, count); /* 对实际复制的字节更新校验。 */
        remaining -= count; /* 下一轮只处理剩余已提交字节。 */
    }
    if ((uint32_t)~crc != expected_crc) { /* 不接受与落盘检查点不一致的内容。 */
        errno = EIO; /* 告知日志文件完整性检查失败。 */
        goto out; /* 删除本次临时结果并保留源材料。 */
    }
    if (0 > fsync(dst)) /* 公开文件之前保证内容先同步。 */
        goto out; /* 不发布无法同步的文件。 */
    if (0 > close(dst)) { /* 完成最后一次可能失败的文件操作。 */
        dst = -1; /* Linux 上 close 后描述符不能再使用。 */
        goto out; /* 原文件和检查点仍保留。 */
    }
    dst = -1; /* 公布前已释放文件描述符。 */
    if (0 > linkat(clip_fd, temp, clip_fd, RECOVERED_NAME, 0)) /* 从同目录原子发布，目标存在时拒绝。 */
        goto out; /* 保留之前的恢复结果或其他用户文件。 */
    ret = 0; /* 仅完整、已校验的文件得到正式恢复名称。 */
out:
    error = errno; /* 清理时保留校验或系统调用的错误。 */
    if (0 <= dst) /* 数据写入环节可能尚未关闭输出文件。 */
        close(dst); /* 不继续保留该次失败的输出句柄。 */
    if (0 > unlinkat(clip_fd, temp, 0) && 0 == ret) { /* 无论成功失败均移除本次程序创建的临时路径。 */
        ret = -1; /* 发布后清理失败需要明确告知。 */
        error = errno; /* 保留移除失败原因。 */
    }
    if (0 == ret && 0 > fsync(clip_fd)) { /* 同步发布文件的目录项变更。 */
        ret = -1; /* 文件仍可完整读取，落盘未能确认。 */
        error = errno; /* 将真实同步失败交给调用方。 */
    }
    errno = error; /* 返回给恢复日志使用。 */
    return ret; /* 只将完整的恢复文件当成成功结果。 */
}

/* 作用  判断并恢复单个中断录音片段。
 * 输入  片段目录、接收帧数的地址及空间下限。
 * 输出  新恢复返回 1，跳过返回 0，失败返回 -1。 */
static int recover_clip(int clip_fd, uint32_t *frames, uint32_t min_free_mib)
{
    struct stat st; /* 实际文件长度与类型用于校验边界。 */
    uint32_t crc; /* 由已提交记录读出的 PCM CRC32。 */
    int state, src, raw, error, ret = -1; /* 由本函数持有源文件。 */

    state = has_wav(clip_fd); /* 已有输出时无需进一步改动。 */
    if (0 != state) /* 跳过已有结果，无法检查时保留失败。 */
        return 0 < state ? 0 : -1; /* 不复写源路径或已存在的 WAV。 */
    state = read_checkpoint(clip_fd, frames, &crc); /* 读取归档程序确实提交的帧数和校验。 */
    if (1 != state) /* 没有新版本检查点时保持原样。 */
        return state; /* 文件损坏时向上层报告错误。 */
    raw = open_regular(clip_fd, "audio.packets", &st); /* 原始通知是同批同步的数据，恢复后继续留档。 */
    if (0 > raw) /* 检查点存在却无法读取对应的原始记录。 */
        return -1; /* 不恢复缺失源文件的片段。 */
    if (0 > close(raw)) /* 本次只检查其存在和长度，不读取或修改包。 */
        return -1; /* 归还描述符时保留系统错误。 */
    if (0 == st.st_size) { /* 非空检查点必须对应非空包文件。 */
        errno = EIO; /* 不接受明显不一致的源目录。 */
        return -1; /* 保留原始数据供排查。 */
    }
    src = open_regular(clip_fd, "audio.wav.pending", &st); /* 只读检查中断的 WAV。 */
    if (0 > src) /* 源文件不存在或不是普通文件。 */
        return -1; /* 它是本次校验和恢复的必要输入。 */
    if ((uint64_t)st.st_size < ARCHIVE_WAV_HEADER_SIZE + (uint64_t)*frames * ARCHIVE_PCM_FRAME_BYTES) { /* 允许多出未提交尾部，不能缺少检查点覆盖的数据。 */
        errno = EIO; /* 明确提示持久化长度检查失败。 */
    } else if (ARCHIVE_WAV_HEADER_SIZE == lseek(src, ARCHIVE_WAV_HEADER_SIZE, SEEK_SET)) { /* 原头可能部分更新，只使用已提交的 PCM。 */
        ret = recover_pcm(clip_fd, src, *frames, crc, min_free_mib); /* 确认空间后原子发布经过校验的新副本。 */
    }
    error = errno; /* 关闭源文件前保留之前的错误。 */
    if (0 > close(src) && 0 == ret) /* 对源文件关闭异常也明确报错。 */
        return -1; /* 完整副本仍可保留。 */
    errno = error; /* 恢复复制或长度校验的 errno。 */
    return 0 == ret ? 1 : -1; /* 区分恢复成功与跳过片段。 */
}

/* 作用  核对日期或片段名是否符合数字模板。
 * 输入  候选名 name 和以 # 表示数字的 pattern。
 * 输出  匹配返回 1，否则返回 0。 */
static int name_matches(const char *name, const char *pattern)
{
    size_t i; /* 按工程自己的日期和片段命名规则扫描。 */

    for (i = 0; '\0' != pattern[i] && '\0' != name[i]; i++) { /* 不读过实际文件名结尾。 */
        if ('#' == pattern[i]) { /* 井号代表一位十进制数字。 */
            if ('0' > name[i] || '9' < name[i]) /* 按 ASCII 处理稳定的文件名格式。 */
                return 0; /* 不是程序生成的目录名。 */
        } else if (pattern[i] != name[i]) { /* 横线和下划线的位置固定。 */
            return 0; /* 跳过不匹配的名字。 */
        }
    }
    return '\0' == pattern[i] && '\0' == name[i]; /* 整个名称都要匹配。 */
}

/* 作用  遍历一天内的片段并累计恢复数量。
 * 输入  根目录描述符、日期名、累计数地址以及空间下限。
 * 输出  更新 recovered，完成或跳过返回 0，出错返回 -1。 */
static int recover_day(int root_fd, const char *day, unsigned int *recovered, uint32_t min_free_mib)
{
    DIR *dir; /* 仅枚举该日期下的片段。 */
    struct dirent *entry; /* readdir 返回的当前名称。 */
    uint32_t frames; /* 记录每次恢复的 PCM 前缀长度。 */
    int fd, clip, state, ret = 0; /* 保留该日期里出现的任一失败。 */

    fd = openat(root_fd, day, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 跳过名字类似日期的链接和普通文件。 */
    if (0 > fd) /* 日期目录可能被其他程序移动。 */
        return ELOOP == errno || ENOTDIR == errno || ENOENT == errno ? 0 : -1; /* 权限和 I/O 错误向上层报告。 */
    dir = fdopendir(fd); /* 成功后由目录流持有 fd。 */
    if (NULL == dir) { /* 初始化失败仍需关闭目录描述符。 */
        close(fd); /* 释放尚未由目录流持有的资源。 */
        return -1; /* 不能枚举这个日期。 */
    }
    for (;;) { /* 按目录顺序检查所有候选片段。 */
        errno = 0; /* 区分目录结束和枚举错误。 */
        entry = readdir(dir); /* 取得本轮片段名称。 */
        if (NULL == entry) { /* 已到末尾或目录读出错。 */
            if (0 != errno) /* 真实系统故障不能当作正常结束。 */
                ret = -1; /* 汇总时报告失败。 */
            break; /* 不再访问已结束的目录流。 */
        }
        if (!name_matches(entry->d_name, "########_######_#####")) /* 不遍历任意目录或临时文件。 */
            continue; /* 检查下一项。 */
        clip = openat(fd, entry->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* 不跟随录音树中的符号链接。 */
        if (0 > clip) { /* 片段可能已不在该日期目录下。 */
            if (ELOOP != errno && ENOTDIR != errno && ENOENT != errno) { /* 区分无效项与真实访问错误。 */
                fprintf(stderr, "打开片段失败 %s/%s：%s\n", day, entry->d_name, strerror(errno)); /* 标记失败的相对目录。 */
                ret = -1; /* 继续处理其他候选文件。 */
            }
            continue; /* 不在无法获得的目录里写任何数据。 */
        }
        state = recover_clip(clip, &frames, min_free_mib); /* 用同一个最低空间设置处理各个片段。 */
        if (0 > state) { /* 保留错误原因与路径，便于用户找到原录音。 */
            int error = errno; /* 诊断输出可能修改 errno，先保存恢复失败原因。 */

            if (ENOSPC == error) /* 空间不足时说明本次使用的保留量。 */
                fprintf(stderr, "恢复必须保留至少 %u MiB，并为另存的 WAV 留出空间。\n", min_free_mib); /* 可据此核对实际录音分区。 */
            fprintf(stderr, "恢复失败 %s/%s：%s\n", day, entry->d_name, strerror(error)); /* 不输出录音或包内容。 */
            ret = -1; /* 最终不能将整个恢复请求报告为成功。 */
        } else if (0 < state) { /* 已经发布经过校验的恢复 WAV。 */
            printf("已恢复 %s/%s/%s，%u 帧（中断前缀）。\n", day, entry->d_name, RECOVERED_NAME, frames); /* 明确提示音频不完整。 */
            (*recovered)++; /* 只统计本次新发布的结果。 */
        }
        close(clip); /* 无论单个片段结果如何都及时释放描述符。 */
    }
    if (0 > closedir(dir)) /* 目录流同时释放日期目录描述符。 */
        ret = -1; /* 保留枚举或关闭失败的结果。 */
    return ret; /* 该日期内可能恢复了部分录音。 */
}

/* 作用  持独占锁扫描录音根并恢复中断片段。
 * 输入  录音根路径 root 和最低剩余空间 MiB。
 * 输出  正常结束返回 0，恢复或目录访问失败返回 -1。 */
int archive_recover(const char *root, uint32_t min_free_mib)
{
    DIR *dir; /* 枚举录音根目录。 */
    struct dirent *entry; /* 当前日期名称。 */
    unsigned int recovered = 0; /* 汇总本次新发布的片段。 */
    int fd, lock, ret = 0; /* 根目录、独占锁和扫描状态。 */

    fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* 不因恢复创建录音目录。 */
    if (0 > fd) { /* 首次运行时缺少录音目录是正常情况。 */
        if (ENOENT == errno) /* 未曾录音，自然无需恢复。 */
            return 0; /* 后续接收会按需创建目录。 */
        perror("打开录音根目录"); /* 其他失败需要用户确认路径和权限。 */
        return -1; /* 不修改无法确定的目录。 */
    }
    lock = archive_lock(fd, 1); /* 接收进程仍在使用目录时立即拒绝操作。 */
    if (0 > lock) { /* 也可能是权限或文件系统不支持锁。 */
        perror("取得独占恢复锁"); /* 告知用户可关闭相关接收程序后重试。 */
        close(fd); /* 释放已打开的根目录。 */
        return -1; /* 不检查或改动仍在录制的文件。 */
    }
    dir = fdopendir(fd); /* 目录流在成功时接管 fd。 */
    if (NULL == dir) { /* 无法枚举时按逆序释放资源。 */
        perror("枚举录音目录"); /* 保留系统报错的原因。 */
        close(lock); /* 不再需要阻止接收进程。 */
        close(fd); /* fdopendir 失败时目录描述符仍属于本函数。 */
        return -1; /* 本次未进行任何恢复。 */
    }
    for (;;) { /* 只扫描程序通常使用的两层归档路径。 */
        errno = 0; /* 重置错误以区分目录结束。 */
        entry = readdir(dir); /* 取得日期目录名称。 */
        if (NULL == entry) { /* readdir 可能返回正常结束或磁盘错误。 */
            if (0 != errno) { /* 报告真实目录访问故障。 */
                perror("读取录音目录"); /* 保留系统诊断信息。 */
                ret = -1; /* 不能报告完整扫描成功。 */
            }
            break; /* 已没有可以继续扫描的条目。 */
        }
        if (name_matches(entry->d_name, "####-##-##") &&
            0 > recover_day(fd, entry->d_name, &recovered, min_free_mib)) { /* 日期匹配后按同一设置检查各片段。 */
            fprintf(stderr, "日期目录未能全部恢复：%s。\n", entry->d_name); /* 即使无法进入目录也指明位置。 */
            ret = -1; /* 记录失败，仍检查其他日期。 */
        }
    }
    if (0 > closedir(dir)) /* 先结束目录访问，再允许新的接收进程。 */
        ret = -1; /* 保留关闭目录失败。 */
    close(lock); /* 放弃独占锁，锁文件继续供接收进程复用。 */
    printf("本次恢复了 %u 个录音前缀。\n", recovered); /* 用户可区分首次恢复与重复扫描。 */
    return ret; /* 任一校验或磁盘错误都给出非零退出。 */
}
