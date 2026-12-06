#include <errno.h> /* 区分非阻塞读写、中断和伪终端关闭。 */
#include <fcntl.h> /* 让伪终端主端保持非阻塞且不传给 exec。 */
#include <limits.h> /* 录音路径参数的最大容量。 */
#include <pty.h> /* 为接收程序提供私有交互终端。 */
#include <signal.h> /* 仅给本面板创建的接收进程发送信号。 */
#include <stdio.h> /* 参数格式化和终端诊断。 */
#include <stdlib.h> /* 解析已收音频包数。 */
#include <string.h> /* 匹配接收端公开的机器状态行。 */
#include <sys/wait.h> /* 回收已经退出的子进程。 */
#include <time.h> /* 使用单调时间计算等待上限。 */
#include <unistd.h> /* read、write、execv 和 close。 */
#include "screen_receiver.h" /* 声明这组界面与接收端共享的状态。 */

/* 作用  读取接收控制超时使用的时钟。
 * 输入  无。
 * 输出  返回单调时间毫秒数，失败返回 -1。 */
static int64_t receiver_clock_ms(void)
{
    struct timespec now; /* 记录不会随系统校时跳变的时间。 */

    if (0 > clock_gettime(CLOCK_MONOTONIC, &now)) /* 极端错误时交给上层收尾。 */
        return -1; /* 无法再依靠单调时间控制等待。 */
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000; /* 将秒和纳秒一起转换成毫秒。 */
}

/* 作用  关闭面板持有的接收进程通信端。
 * 输入  接收状态。
 * 输出  关闭描述符并标记已关闭，无返回值。 */
static void receiver_fd_close(struct screen_receiver *receiver)
{
    if (0 <= receiver->fd) /* 避免重复关闭已经回收的主端。 */
        close(receiver->fd); /* 关闭本应用独占的伪终端主端。 */
    receiver->fd = -1; /* 事件循环后续不再使用此描述符。 */
}

/* 作用  将手动录音操作编码为接收进程的命令行。
 * 输入  开始或停止操作枚举。
 * 输出  返回带换行的静态命令串。 */
static const char *receiver_command(enum screen_control command)
{
    return SCREEN_CONTROL_START == command ? "start\n" : "stop\n"; /* 调用者已校验只允许两种控制。 */
}

/* 作用  把一行接收进程事件翻译为面板状态。
 * 输入  接收状态及完整事件行。
 * 输出  识别并处理事件返回 1，其余返回 0。 */
static int receiver_line(struct screen_receiver *receiver, const char *line)
{
    char *end; /* 保存实际解析到的数字末尾。 */
    unsigned long long count; /* 接收端报告的已接收包数。 */
    char result[24]; /* 根据唯一在途控制组装应答前缀。 */
    size_t length; /* 供应答状态比较使用。 */

    if (0 == strncmp(line, "@SG READY ", 10) && SCREEN_LINK_CONNECTING == receiver->state) { /* 握手结束才允许录音控制。 */
        if (!strcmp(line + 10, "-1")) /* 旧固件没有许可字段。 */
            receiver->capture_allowed = -1; /* 保留旧版显式开始方式。 */
        else if (!strcmp(line + 10, "0")) /* 新固件报告采集许可关闭。 */
            receiver->capture_allowed = 0; /* 界面禁用开始。 */
        else if (!strcmp(line + 10, "1")) /* 新固件确认已允许采集。 */
            receiver->capture_allowed = 1; /* 仍需用户按下开始才会发送。 */
        else /* 不猜测未知值的含义。 */
            return 0; /* 保留原连接状态。 */
        receiver->state = SCREEN_LINK_READY; /* 本地连接与音频接收已就绪。 */
        return 1; /* 界面应更新按钮状态。 */
    }
    if (SCREEN_CONTROL_PENDING == receiver->control && 0 == strncmp(line, "@SG RESULT ", 11)) { /* 只接受唯一在途控制的应答。 */
        snprintf(result, sizeof(result), "@SG RESULT %s ", SCREEN_CONTROL_START == receiver->command ? "30" : "31"); /* 以既有协议字节识别对象。 */
        length = strlen(result); /* 成功或失败文本紧随前缀。 */
        if (strncmp(line, result, length)) /* 不把其他控制的消息配给当前请求。 */
            return 0; /* 本次状态保持不变。 */
        if (!strcmp(line + length, "OK")) /* 固件 ACK 不是实际录音状态。 */
            receiver->control = SCREEN_CONTROL_ACK; /* 屏幕只显示写入已应答。 */
        else if (!strcmp(line + length, "ERROR")) /* 控制失败也不自动重发。 */
            receiver->control = SCREEN_CONTROL_ERROR; /* 留待用户确认后操作。 */
        else /* 拒绝不受支持的应答文本。 */
            return 0; /* 继续等待合法回应。 */
        return 1; /* 更新写入结果。 */
    }
    if (SCREEN_LINK_READY == receiver->state && 0 == strncmp(line, "@SG AUDIO ", 10)) { /* 只统计当前已就绪连接。 */
        if ('0' > line[10] || '9' < line[10]) /* 计数不接受负值和空白。 */
            return 0; /* 忽略不完整消息。 */
        errno = 0; /* 使数值范围错误可以被明确检查。 */
        count = strtoull(line + 10, &end, 10); /* 转换已投递的通知个数。 */
        if (0 != errno || '\0' != *end || count <= receiver->audio_count) /* 既有计数必须保持递增。 */
            return 0; /* 不用重复或不合法消息覆盖当前数值。 */
        receiver->audio_count = count; /* 更新当前会话的接收数据。 */
        return 1; /* 显示新的实际投递计数。 */
    }
    if (strncmp(line, "@SG ", 4) && '\0' != *line) /* 人类日志继续留给 SSH 终端排错。 */
        fprintf(stderr, "%s\n", line); /* 上屏只使用有明确定义的状态行。 */
    return 0; /* 其他日志不会改变界面。 */
}

/* 作用  从伪终端收取事件并保留未结束的一行。
 * 输入  接收状态及其中的伪终端。
 * 输出  更新事件缓冲及状态，返回是否有变化。 */
static int receiver_read(struct screen_receiver *receiver)
{
    char buf[512]; /* 用固定读块接收子进程输出。 */
    ssize_t count, i; /* 记录读取字节数和处理位置。 */
    unsigned int reads; /* 限制每轮日志处理时间。 */
    int changed = 0; /* 至少一条状态行变化才重绘。 */

    for (reads = 0; reads < 8; reads++) { /* 处理有限数据后回到界面事件循环。 */
        count = read(receiver->fd, buf, sizeof(buf)); /* 非阻塞描述符不会等待下一条消息。 */
        if (0 > count && (EAGAIN == errno || EWOULDBLOCK == errno || EINTR == errno)) /* 暂无数据时保留半行。 */
            break; /* 下轮 poll 再处理剩余数据。 */
        if (0 >= count) { /* 从端关闭在 Linux 上也可能返回 EIO。 */
            receiver_fd_close(receiver); /* 避免 HUP 后界面不断被唤醒。 */
            break; /* 进程退出状态由 waitpid 处理。 */
        }
        for (i = 0; i < count; i++) { /* 逐字符还原多次 read 之间的一整行。 */
            if ('\n' == buf[i]) { /* PTY 的 CRLF 在这里完整结束。 */
                receiver->line[receiver->used] = '\0'; /* 所有状态行都由 NUL 结尾。 */
                if (!receiver->discard) /* 超长行不能截断成状态指令。 */
                    changed |= receiver_line(receiver, receiver->line); /* 应用一条完整状态。 */
                receiver->used = 0; /* 开始下一行。 */
                receiver->discard = 0; /* 清除上一行的溢出标志。 */
            } else if ('\r' != buf[i] && !receiver->discard) { /* 忽略 PTY 输出的回车。 */
                if (receiver->used + 1 < sizeof(receiver->line)) /* 为 NUL 保留空间。 */
                    receiver->line[receiver->used++] = buf[i]; /* 只追加缓冲区容量内的字节。 */
                else /* 已经达到整行长度限制。 */
                    receiver->discard = 1; /* 等到下一个换行再恢复解析。 */
            }
        }
    }
    return changed; /* 告知界面是否需要重绘。 */
}

/* 作用  启动面板管理的蓝牙接收进程。
 * 输入  接收状态、程序路径、眼镜地址、录音根及配对与采集开关。
 * 输出  成功保存进程和通信端并返回 0，启动失败返回 -1。 */
int screen_receiver_open(struct screen_receiver *receiver, const char *program, const char *address, const char *root, int pair, int capture)
{
    char connect[28], record_dir[PATH_MAX + 13]; /* 后端预期选项使用等号连接。 */
    char *args[8]; /* 可选参数最多两个，最后以 NULL 结束。 */
    int count = 0, length, master, flags; /* 组装实际参数和检查描述符属性。 */
    struct termios term; /* 只修改新建的伪终端。 */
    pid_t pid; /* 保存独立的接收子进程。 */

    if (0 < receiver->pid || NULL == address) { /* 连接必须由用户指定眼镜。 */
        errno = EINVAL; /* 不启动新的进程覆盖原连接。 */
        return -1; /* 面板输入状态保持原样。 */
    }
    length = snprintf(connect, sizeof(connect), "--connect=%s", address); /* 后端继续验证蓝牙地址格式。 */
    if (0 > length || (size_t)length >= sizeof(connect)) { /* 防止截断地址后连接到其他设备。 */
        errno = EINVAL; /* 让调用者能定位参数错误。 */
        return -1; /* 此时尚未创建伪终端。 */
    }
    length = snprintf(record_dir, sizeof(record_dir), "--record-dir=%s", root); /* 将录音交给已有归档路径。 */
    if (0 > length || (size_t)length >= sizeof(record_dir)) { /* 不截断用户的路径。 */
        errno = ENAMETOOLONG; /* 返回明确的系统错误。 */
        return -1; /* 不改变原有目录。 */
    }
    args[count++] = (char *)program; /* execv 不经过 shell。 */
    args[count++] = connect; /* 眼镜地址只作为单独的参数。 */
    args[count++] = record_dir; /* 空格等字符仍属于同一个目录参数。 */
    args[count++] = "--events"; /* 只输出可由面板解析的扩展状态行。 */
    if (pair) /* 仅转发用户在面板启动时明确给出的配对许可。 */
        args[count++] = "--pair"; /* 首次连接时由原有 BlueZ 流程处理。 */
    if (capture) /* 采集许可也需要用户明确选择。 */
        args[count++] = "--capture=on"; /* 允许采集后仍不会自动发送开始。 */
    args[count] = NULL; /* 关闭 argv 列表。 */
    pid = forkpty(&master, NULL, NULL, NULL); /* 提供原接收程序需要的交互式标准输入。 */
    if (0 > pid) /* 申请终端或进程失败时没有子任务。 */
        return -1; /* forkpty 已提供实际 errno。 */
    if (0 == pid) { /* 子进程已将伪终端从端接到标准流。 */
        if (0 == tcgetattr(STDIN_FILENO, &term)) { /* 读取新终端的当前属性。 */
            term.c_lflag &= (tcflag_t)~(ECHO | ECHONL); /* 输入命令不必再次回送到日志。 */
            if (0 > tcsetattr(STDIN_FILENO, TCSANOW, &term)) /* 保持接收程序所需的正常换行语义。 */
                perror("tcsetattr"); /* 回显配置失败仍可以运行。 */
        }
        execv(program, args); /* 执行统一的后台接收程序。 */
        perror(program); /* 只有 execv 失败才到这里。 */
        _exit(127); /* 不运行父进程的释放路径。 */
    }
    *receiver = (struct screen_receiver){.pid = pid, .fd = master, .state = SCREEN_LINK_CONNECTING, .capture_allowed = -1}; /* 父进程从连接中状态开始。 */
    flags = fcntl(master, F_GETFL); /* 读取主端原有的状态标记。 */
    if (0 > flags || 0 > fcntl(master, F_SETFL, flags | O_NONBLOCK) || 0 > fcntl(master, F_SETFD, FD_CLOEXEC)) { /* 保证界面不能被伪终端长时间卡住。 */
        int error = errno; /* 回收子进程前保留具体配置错误。 */

        receiver_fd_close(receiver); /* 关闭可能仍处于阻塞模式的主端。 */
        screen_receiver_close(receiver); /* 释放刚创建的独立接收子进程。 */
        errno = error; /* 让界面报告原始故障。 */
        return -1; /* 没有留下半初始化连接。 */
    }
    return 0; /* 主循环可以用 poll 等待状态行。 */
}

/* 作用  向已启动接收进程提交录音控制。
 * 输入  接收状态及开始或停止命令。
 * 输出  成功提交返回 0，命令或当前状态不允许时返回 -1。 */
int screen_receiver_request(struct screen_receiver *receiver, enum screen_control command)
{
    int64_t now; /* 为单个待应答请求限定等待时间。 */

    if (SCREEN_LINK_READY != receiver->state || 0 > receiver->fd || SCREEN_CONTROL_PENDING == receiver->control ||
        (SCREEN_CONTROL_START != command && SCREEN_CONTROL_STOP != command) ||
        (SCREEN_CONTROL_START == command && 0 == receiver->capture_allowed)) { /* 严格禁止未授权或并发的控制。 */
        errno = EINVAL; /* 此时没有写入任何命令。 */
        return -1; /* 调用方保留原状态。 */
    }
    now = receiver_clock_ms(); /* 使用同一条时钟设置控制期限。 */
    if (0 > now) /* 不能判断期限时保持未请求状态。 */
        return -1; /* 不留下无期限的等待请求。 */
    receiver->command = command; /* 仅保存用户刚刚选择的一条控制。 */
    receiver->control = SCREEN_CONTROL_PENDING; /* 等待实际写入结果。 */
    receiver->written = 0; /* 从命令开头发送。 */
    receiver->deadline = now + 15000; /* 允许原有后台等待约 10 秒 D-Bus 应答。 */
    return 0; /* 下轮事件处理会尝试发送。 */
}

/* 作用  处理接收事件、超时和进程退出。
 * 输入  接收状态。
 * 输出  返回是否需要刷新面板，内部同步链接和控制状态。 */
int screen_receiver_update(struct screen_receiver *receiver)
{
    const char *command; /* 在途命令的固定文本。 */
    int status, changed = 0; /* 子进程状态与重绘标记。 */
    ssize_t count; /* 实际已写的命令字节数。 */
    int64_t now; /* 本轮的单调时间采样。 */
    pid_t ret; /* 非阻塞回收的结果。 */

    if (0 >= receiver->pid) /* 无当前进程时没有输入和输出。 */
        return 0; /* 保留断开或失败状态。 */
    if (0 <= receiver->fd) /* 管道可用时先读控制应答。 */
        changed = receiver_read(receiver); /* 保留已经到达的最后一条完整状态。 */
    ret = waitpid(receiver->pid, &status, WNOHANG); /* 绝不因等待后台退出阻塞界面。 */
    if (0 < ret || (0 > ret && ECHILD == errno)) { /* 子进程已经退出或已不归此进程所有。 */
        receiver->state = SCREEN_LINK_CLOSING == receiver->state ? SCREEN_LINK_IDLE : SCREEN_LINK_FAILED; /* 主动断开和意外退出分别显示。 */
        receiver->pid = 0; /* 以后不能再向这个 PID 发信号。 */
        receiver->control = SCREEN_CONTROL_IDLE; /* 退出后没有可等待的录音请求。 */
        receiver_fd_close(receiver); /* 后续连接会重新创建私有终端。 */
        return 1; /* 无论是否有最后一行日志都要更新界面。 */
    }
    now = receiver_clock_ms(); /* 同一次采样判断发送和关闭的截止时间。 */
    if (SCREEN_LINK_CLOSING == receiver->state && (0 > now || now >= receiver->deadline)) { /* 后台无法按时退出时只强制结束自己的进程。 */
        kill(receiver->pid, SIGKILL); /* 已写数据由 M2 的归档恢复流程检查。 */
        receiver->deadline = 0 > now ? INT64_MAX : now + 1000; /* 下一轮仍然非阻塞地回收进程。 */
        return changed; /* 退出未确认前保持关闭中状态。 */
    }
    if (SCREEN_CONTROL_PENDING != receiver->control || SCREEN_LINK_READY != receiver->state) /* 没有在途命令时无需写入。 */
        return changed; /* 继续处理其他界面事件。 */
    if (0 > receiver->fd || 0 > now || now >= receiver->deadline) { /* 失去终端或等待超时都不假装成功。 */
        receiver->control = SCREEN_CONTROL_ERROR; /* 不自动重发具有副作用的命令。 */
        screen_receiver_disconnect(receiver); /* 换会话前不能将迟到的应答或残缺命令用于其他请求。 */
        return 1; /* 提示当前请求结果未知。 */
    }
    command = receiver_command(receiver->command); /* 固定命令由用户按钮决定。 */
    if ('\0' == command[receiver->written]) /* 已发完整命令时只等待应答。 */
        return changed; /* 不能为加快反馈而重复写入。 */
    count = write(receiver->fd, command + receiver->written, strlen(command) - receiver->written); /* 非阻塞地写剩余命令。 */
    if (0 < count) /* read 端可能分多次才收齐。 */
        receiver->written += (size_t)count; /* 下一轮只写还未送出的后缀。 */
    else if (0 > count && EAGAIN != errno && EWOULDBLOCK != errno && EINTR != errno) { /* 真实 I/O 故障不重试。 */
        receiver->control = SCREEN_CONTROL_ERROR; /* 将故障与正常控制应答区分开。 */
        screen_receiver_disconnect(receiver); /* 不继续使用可能有残缺命令的终端。 */
        return 1; /* 更新界面错误状态。 */
    }
    return changed; /* 发出部分内容本身不代表固件已应答。 */
}

/* 作用  请求面板发起的连接退出。
 * 输入  接收状态。
 * 输出  通知进程停止并更新断开状态，无返回值。 */
void screen_receiver_disconnect(struct screen_receiver *receiver)
{
    int64_t now; /* 界面保留有限的接收端收尾时间。 */

    if (0 >= receiver->pid || SCREEN_LINK_CLOSING == receiver->state) /* 重复点击不会多次发送信号。 */
        return; /* 已关闭或在关闭中。 */
    kill(receiver->pid, SIGTERM); /* 通过原接收程序的退出路径保存已有音频。 */
    now = receiver_clock_ms(); /* 用单调时间计算最大等待。 */
    receiver->deadline = 0 > now ? 0 : now + 3000; /* 给写入线程时间收尾。 */
    receiver->state = SCREEN_LINK_CLOSING; /* 只退出本机接收，眼镜状态依旧未知。 */
}

/* 作用  关闭接收通道并回收子进程。
 * 输入  接收状态。
 * 输出  清理伪终端与子进程，无返回值。 */
void screen_receiver_close(struct screen_receiver *receiver)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 25000000}; /* 短休眠避免忙等退出。 */
    unsigned int tries; /* 防止真实故障让主程序无限等待。 */
    pid_t ret; /* 最后一次 waitpid 的结果。 */

    screen_receiver_disconnect(receiver); /* 给后台机会在正常信号处理后退出。 */
    for (tries = 0; tries < 120 && 0 < receiver->pid; tries++) { /* 总等待约三秒。 */
        screen_receiver_update(receiver); /* 仍排空日志并非阻塞回收。 */
        if (0 < receiver->pid) /* 本轮仍未回收到退出状态。 */
            nanosleep(&delay, NULL); /* 避免消耗 CPU。 */
    }
    if (0 < receiver->pid) { /* 非正常后台需要强制回收。 */
        kill(receiver->pid, SIGKILL); /* 只结束面板自己的直接子进程。 */
        do { /* 被信号打断时继续取得子进程的退出结果。 */
            ret = waitpid(receiver->pid, NULL, 0); /* 最终释放进程表条目。 */
        } while (0 > ret && EINTR == errno); /* 其余错误不持续重试。 */
        receiver->pid = 0; /* 清除回收后的 PID。 */
    }
    receiver_fd_close(receiver); /* 释放任何仍持有的终端描述符。 */
}
