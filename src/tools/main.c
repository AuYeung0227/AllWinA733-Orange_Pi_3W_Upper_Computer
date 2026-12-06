#include <errno.h> /* 数字解析、poll 和 recv 的错误来源。 */
#include <poll.h> /* 等待音频 socket 和终端输入。 */
#include <signal.h> /* Ctrl+C/SIGTERM 仅设置退出标志。 */
#include <stdio.h> /* 命令行输出。 */
#include <stdlib.h> /* strtoul 和进程退出码。 */
#include <string.h> /* 简单参数与控制文本匹配。 */
#include <sys/socket.h> /* 按通知数据包接收音频。 */
#include <unistd.h> /* 终端读取和 FD 关闭。 */
#include "app.h" /* 当前版本常量。 */
#include "archive.h" /* 启动离线归档恢复。 */
#include "ble.h" /* BlueZ 通信。 */
#include "env_check.h" /* 保留 M0 只读检查。 */
#include "protocol.h" /* 地址和控制校验。 */
#include "recording.h" /* 有界队列与文件所有者。 */

static volatile sig_atomic_t stop_requested; /* 仅在信号处理函数和主线程之间传递退出事件。 */

/* 作用  通知接收主循环开始退出。
 * 输入  收到的信号编号。
 * 输出  设置停止标志，无返回值。 */
static void stop_handler(int signal_number)
{
    (void)signal_number; /* 此处理函数不区分退出信号来源。 */
    stop_requested = 1; /* 只执行异步信号安全的标志赋值。 */
}

/* 作用  显示 smartglass_upper 的命令和选项。
 * 输入  可执行程序的显示名称 program。
 * 输出  打印用法，无返回值。 */
static void print_usage(const char *program)
{
    printf("用法：%s --help | --version | --check | --scan | --connect=地址 | --recover\n", program); /* 每次只选择一个操作。 */
    printf("  --check [--storage-path=目录]   M0 只读环境检查\n"); /* 兼容之前的部署流程。 */
    printf("  --scan [--seconds=10]          限时扫描兼容眼镜\n"); /* 扫描只展示候选，不自动连接。 */
    printf("  --connect=地址 [--manual]      连接并接收，manual 明确请求手动录音\n"); /* 默认只订阅，不启动录音。 */
    printf("  --pair                        在指定 OMI 眼镜尚未配对时请求配对\n"); /* 蓝牙配对独立于录音。 */
    printf("  --capture=on|off              显式更改 OMI 的采集许可，省略时仅查询\n"); /* 不因连接自动开启采集。 */
    printf("  --record-dir=Recordings        接收文件保存根目录\n"); /* 根目录可配置，不写死用户路径。 */
    printf("  --recover [--record-dir=目录]  离线恢复已提交的音频前缀\n"); /* 恢复不会访问蓝牙或修改原始文件。 */
    printf("  --min-free-mib=%u            接收或恢复时至少保留的空间，单位 MiB\n", ARCHIVE_DEFAULT_MIN_FREE_MIB); /* 默认给录音分区留出系统操作余量。 */
    printf("  --segment-seconds=%u         每个录音片段的有效音频秒数上限\n", RECORDING_DEFAULT_SEGMENT_SECONDS); /* 显示长期收音的换卷阈值。 */
    printf("  --seconds=秒                  连接时限，0 表示等 Ctrl+C\n"); /* 到时只结束本机接收。 */
    printf("  --adapter=hci0                指定蓝牙控制器\n"); /* 多控制器时由用户明确选择。 */
    printf("  --events                      为本地界面输出 ASCII 接收状态\n"); /* 只增加输出，不额外发送蓝牙命令。 */
    printf("连接后输入 start/stop/auto/standby，回车发送；quit 只退出本机接收。\n"); /* 不把退出本机当成眼镜停止。 */
    printf("M1 软件尚需真实眼镜验证 MTU、持续录音与无线稳定性。\n"); /* 自动化测试不能代替无线验收。 */
}

/* 作用  校验并解析限时选项的秒数。
 * 输入  文本 text 和接收秒数的地址。
 * 输出  有效返回 0 并填写 seconds，无效返回 -1。 */
static int parse_seconds(const char *text, unsigned int *seconds)
{
    char *end = NULL; /* 指向解析后尚未消耗的字符。 */
    unsigned long value; /* 先使用足够大的临时类型。 */

    if ('0' > text[0] || '9' < text[0]) /* 拒绝负号、空字符串和任意文本。 */
        return -1; /* 不将无效值解释为零。 */
    errno = 0; /* strtoul 的错误检测需要先清除 errno。 */
    value = strtoul(text, &end, 10); /* 按十进制解析秒数。 */
    if (0 != errno || '\0' != *end || 86400 < value) /* 最多一天，且不接受尾随垃圾。 */
        return -1; /* 拒绝截断和溢出。 */
    *seconds = (unsigned int)value; /* 范围验证后再转换。 */
    return 0; /* 数值可以作为时间配置。 */
}

/* 作用  校验并解析录音空间下限。
 * 输入  文本 text 和接收 MiB 数值的地址。
 * 输出  有效返回 0 并填写 mib，无效返回 -1。 */
static int parse_min_free_mib(const char *text, uint32_t *mib)
{
    char *end = NULL; /* 用于确认数字后没有多余字符。 */
    unsigned long long value; /* 先读到宽类型，再校验配置的存储范围。 */

    if ('0' > text[0] || '9' < text[0]) /* 不接受空值、符号和空白前缀。 */
        return -1; /* 参数错误不能被解释成可用阈值。 */
    errno = 0; /* strtoull 通过 errno 报告溢出。 */
    value = strtoull(text, &end, 10); /* 只按十进制读取 MiB 整数。 */
    if (0 != errno || '\0' != *end || 0 == value || UINT32_MAX < value) /* 明确拒绝关闭保护、超范围和尾随文本。 */
        return -1; /* 保持原阈值及参数错误退出码。 */
    *mib = (uint32_t)value; /* 确认能够缩窄到 32 位后再保存。 */
    return 0; /* 该阈值可用于本次接收或恢复。 */
}

/* 作用  输出供面板读取的控制应答事件。
 * 输入  控制字节 value 及应答是否成功 ok。
 * 输出  写出对应事件，无返回值。 */
static void print_control_event(uint8_t value, int ok)
{
    printf("@SG RESULT %02x %s\n", (unsigned int)value, ok ? "OK" : "ERROR"); /* 让界面将应答与对应命令关联。 */
    fflush(stdout); /* 界面用管道读取时也立即收到状态。 */
}

/* 作用  轮询蓝牙通知、录音队列和手动控制输入。
 * 输入  BLE 会话、录音器、最长秒数、手动控制及事件输出开关。
 * 输出  持续送包并处理应答，正常结束返回 0，接收或归档出错返回 -1。 */
static int receive_loop(struct ble_link *link, struct recording *recording, unsigned int seconds, int manual, int events)
{
    struct pollfd fds[2] = {{0}}; /* 分别等待通知和可选的交互终端。 */
    uint8_t packet[AUDIO_PACKET_MAX + 1]; /* 多一字节识别超长通知。 */
    char input[128], command[64] = {0}; /* 限制终端输入容量。 */
    size_t used = 0, i; /* 当前控制行长度和读取下标。 */
    int discard = 0, terminal = isatty(STDIN_FILENO); /* 超长行丢弃，非终端不接收交互指令。 */
    int ret, round, drained, failed = 0; /* poll 结果、本轮限额和最终失败状态。 */
    ssize_t size; /* recv/read 的有符号返回值。 */
    uint8_t value; /* 经过校验的控制字节。 */
    int64_t started = recording_clock_ms(0); /* 本地接收时限基准。 */
    unsigned long long received = 0; /* 主线程独占接收计数，不与文件线程直接共享。 */
    const char *reason = "receiver_exit"; /* 本机主动结束默认不是完整眼镜会话证明。 */

    if (events) { /* 只在已经取得音频链路后通知界面。 */
        printf("@SG READY %d\n", link->capture_allowed); /* -1 表示旧固件，零和一表示已读取的采集许可。 */
        fflush(stdout); /* 让界面立即显示当前状态。 */
    }
    if (manual && 0 > ble_control(link, 0x30)) { /* 只有明确指定 manual 才请求手动开始。 */
        if (events) /* 提交失败也要让等待状态的调用方得到结果。 */
            print_control_event(0x30, 0); /* 没有在途控制命令。 */
        recording_stop(recording, "control_submit_failed", 1); /* 无法提交时仍回收后台资源。 */
        return -1; /* 提交失败不能因正常释放资源而报告成功。 */
    }
    printf("正在等待音频；退出本机不会自动停止眼镜录音。\n"); /* 提醒操作语义。 */
    while (!stop_requested) { /* Ctrl+C 或 SIGTERM 通过标志结束接收。 */
        if (0 < seconds && (int64_t)seconds * 1000 <= recording_clock_ms(0) - started) { /* 检查用户指定的本地时限。 */
            reason = "receiver_time_limit"; /* 记录由本机时间截断。 */
            break; /* 不额外向眼镜发送停止。 */
        }
        if (recording_failed(recording)) { /* 读写线程之间通过同步接口取得故障。 */
            reason = "recording_failed"; /* 保留故障原因。 */
            failed = 1; /* 接收端也必须报告失败。 */
            break; /* 不继续收取无法保存的数据。 */
        }
        if (!dbus_connection_read_write_dispatch(link->bus, 0)) { /* 非阻塞推进总线发送和控制应答。 */
            reason = "dbus_disconnected"; /* 系统总线失效不是正常结束。 */
            failed = 1; /* 记录连接异常。 */
            break; /* 进入统一收尾。 */
        }
        ret = ble_control_result(link); /* 非阻塞检查已经完成的控制。 */
        if (events && 0 != ret) /* 只有已完成的调用才产生应答事件。 */
            print_control_event(link->pending_value, 0 < ret); /* 应答只代表蓝牙写入结果。 */
        if (0 > ret) /* 失败记录到退出码，不发送重复命令。 */
            failed = 1; /* 保持接收，但进程最终不能把失败命令报告成全部成功。 */
        fds[0].fd = link->notify_fd; /* 音频通知所有权已经由 AcquireNotify 取得。 */
        fds[0].events = POLLIN; /* HUP/ERR 由 poll 自动返回。 */
        fds[1].fd = terminal ? STDIN_FILENO : -1; /* 后台运行时不轮询输入。 */
        fds[1].events = POLLIN; /* 交互终端按行提供控制。 */
        ret = poll(fds, 2, 100); /* 有界 I/O 等待，及时处理信号和控制应答。 */
        if (0 > ret) { /* 真实系统错误与信号中断分开。 */
            if (EINTR == errno) /* 信号只要求回到循环判断退出。 */
                continue; /* 不把它当成连接故障。 */
            perror("poll error"); /* 普通系统调用用 errno。 */
            reason = "poll_error"; /* 明确元数据中的结束原因。 */
            failed = 1; /* 标记本地异常。 */
            break; /* 不在故障中空转。 */
        }
        if (fds[0].revents & POLLNVAL) { /* 无效 FD 无法通过读取排空。 */
            reason = "invalid_notify_fd"; /* 记录本地描述符异常。 */
            failed = 1; /* 不在立即返回的 poll 上空转。 */
            break; /* 交给统一资源清理。 */
        }
        drained = 0; /* 本轮尚未证明 socket 已读空。 */
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) { /* 断线时也先读取已经到达的完整通知。 */
            for (round = 0; round < 64; round++) { /* 限制单轮处理量，避免饿死控制与退出检查。 */
                size = recv(link->notify_fd, packet, sizeof(packet), MSG_DONTWAIT | MSG_TRUNC); /* 保留每条 SOCK_SEQPACKET 边界。 */
                if (0 > size && (EAGAIN == errno || EWOULDBLOCK == errno)) { /* 当前队列已读空。 */
                    drained = 1; /* HUP 可以在读空后处理。 */
                    break; /* 返回其他事件处理。 */
                }
                if (0 > size && EINTR == errno) /* 当前 recv 被信号打断。 */
                    continue; /* 不跳过尚未读取的数据。 */
                if (0 >= size || AUDIO_PACKET_MAX < size) { /* 断线、真实错误或超长通知都不能按合法包保存。 */
                    reason = 0 == size ? "ble_disconnected" : "notify_read_error"; /* 保留实际接收故障。 */
                    failed = 1; /* 当前接收片段可能被提前截断。 */
                    goto out; /* 已排入队列的数据仍由线程收尾。 */
                }
                if (0 > recording_post(recording, packet, (size_t)size, recording_clock_ms(0), recording_clock_ms(1))) { /* 只复制入有界队列。 */
                    reason = "queue_or_writer_failure"; /* 满队列和后台失败都明确终止。 */
                    failed = 1; /* 不静默丢帧后追赶。 */
                    goto out; /* 后台保留已接收的有效前缀。 */
                }
                received++; /* 只统计已经成功投递的通知。 */
                if (events && (1 == received || 0 == received % 50)) { /* 第一包立即显示，其余按 50 包汇报。 */
                    printf("@SG AUDIO %llu\n", received); /* 表示收到并排队的包数，不代表已经全部保存。 */
                    fflush(stdout); /* 界面不必等到缓冲区写满。 */
                }
                if (0 == received % 50) /* 每约一秒输出一次，避免逐包刷屏。 */
                    printf("已投递音频通知：%llu\n", received); /* 这不是全链路完整性保证。 */
            }
        }
        if (drained && (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL))) { /* 完整通知读完后再报告链路关闭。 */
            reason = "ble_disconnected"; /* 不把无线断开等同于眼镜停止。 */
            failed = 1; /* 给当前片段增加不完整证据。 */
            break; /* 不跨重连拼接音频。 */
        }
        if (terminal && (fds[1].revents & (POLLIN | POLLHUP))) { /* 只读取本地交互输入。 */
            size = read(STDIN_FILENO, input, sizeof(input)); /* 用原生 read 避免 stdio 预读导致 poll 丢事件。 */
            if (0 >= size) { /* EOF 后关闭交互入口，接收仍可继续。 */
                terminal = 0; /* 不在 EOF 上反复唤醒。 */
                continue; /* 由时限或信号决定退出。 */
            }
            for (i = 0; i < (size_t)size; i++) { /* 一个 read 可能含多条控制行。 */
                if ('\n' == input[i]) { /* 回车才形成完整控制文本。 */
                    command[used] = '\0'; /* 加上 C 字符串结束符。 */
                    if (discard) /* 超长行不能截断成有效命令。 */
                        fprintf(stderr, "控制行过长，整行未发送。\n"); /* 明确告诉用户该行被拒绝。 */
                    else if (!strcmp(command, "quit")) /* quit 只结束本机接收。 */
                        goto out; /* 不隐式发送 stop。 */
                    else if (0 == protocol_control(command, &value)) { /* 仅识别四个明确操作。 */
                        ret = ble_control(link, value); /* 异步请求，后续 poll 继续接收音频。 */
                        if (events && 0 > ret) /* 已有其他在途请求等情况视为本次提交失败。 */
                            print_control_event(value, 0); /* 解除界面对本次控制的等待。 */
                    } else if (0 < used) /* 空行不显示无意义错误。 */
                        fprintf(stderr, "请输入 start、stop、auto、standby 或 quit。\n"); /* 不执行任意文本。 */
                    used = 0; /* 下一行重新累积。 */
                    discard = 0; /* 清除本行溢出状态。 */
                } else if ('\r' != input[i]) { /* 兼容终端的 CRLF。 */
                    if (used + 1 < sizeof(command) && !discard) /* 为 NUL 预留一字节。 */
                        command[used++] = input[i]; /* 只保存容量范围内字符。 */
                    else /* 容量不足时拒绝整个控制行。 */
                        discard = 1; /* 不继续增长索引。 */
                }
            }
        }
    }
out:
    close(link->notify_fd); /* 先停止取得新通知，避免文件收尾时仍有生产者。 */
    link->notify_fd = -1; /* ble_close 不应再次关闭同一 FD。 */
    if (0 > recording_stop(recording, reason, 1)) /* 立即发布退出原因，再排空队列，避免被晚到的静默误标正常。 */
        failed = 1; /* 后台失败不能因正常退出而消失。 */
    return failed ? -1 : 0; /* 仅表示本机接收过程是否遇到异常。 */
}

/* 作用  选择环境检查、扫描、恢复或实时接收操作。
 * 输入  命令行参数 argc、argv。
 * 输出  返回进程退出码，0 成功，1 运行失败，2 参数错误。 */
int main(int argc, char **argv)
{
    const char *storage = ".", *root = "Recordings", *adapter = "hci0", *address = NULL; /* 用户可覆盖的路径与控制器。 */
    enum { NONE, HELP, VERSION, CHECK, SCAN, CONNECT, RECOVER } action = NONE; /* 每次只执行一种顶层操作。 */
    int options = 0, manual = 0, i, next, ret = -1; /* 参数出现位图和最终结果。 */
    int pair = 0, capture = -1, events = 0; /* 配对和事件须显式开启，负值表示只读取许可。 */
    unsigned int seconds = 0; /* 连接默认无时限，扫描默认另行设置为十秒。 */
    unsigned int segment_seconds = RECORDING_DEFAULT_SEGMENT_SECONDS; /* 片段时长按收到的有效音频累计。 */
    uint32_t min_free_mib = ARCHIVE_DEFAULT_MIN_FREE_MIB; /* 录音分区默认预留 256 MiB。 */
    struct ble_link link = {0}; /* 当前主线程独占的蓝牙资源。 */
    struct recording *recording = NULL; /* 文件线程创建成功后才非空。 */
    struct sigaction signal_action = {0}, old_int = {0}, old_term = {0}; /* 保存并恢复原信号处理。 */

    link.notify_fd = -1; /* 失败路径也不能关闭默认值为零的标准输入。 */
    for (i = 1; i < argc; i++) { /* 保持简单 argc/argv 过程式解析。 */
        next = NONE; /* 本轮默认不是新的顶层操作。 */
        if (!strcmp(argv[i], "--help")) /* 显示参数帮助。 */
            next = HELP; /* 先完成整组参数检查再执行。 */
        else if (!strcmp(argv[i], "--version")) /* 显示程序版本。 */
            next = VERSION; /* 不触碰蓝牙。 */
        else if (!strcmp(argv[i], "--check")) /* 保留原 M0 检查入口。 */
            next = CHECK; /* 检查不创建录音目录。 */
        else if (!strcmp(argv[i], "--scan")) /* 显式请求限时扫描。 */
            next = SCAN; /* 不自动挑选设备。 */
        else if (!strcmp(argv[i], "--recover")) /* 单独扫描已落盘的录音检查点。 */
            next = RECOVER; /* 在连接蓝牙之前处理此离线操作。 */
        else if (!strncmp(argv[i], "--connect=", 10)) { /* 精确指定要连接的地址。 */
            next = CONNECT; /* 连接入口不等于开始录音。 */
            address = argv[i] + 10; /* 引用参数文本，不动态分配。 */
        } else if (!strncmp(argv[i], "--storage-path=", 15) && !(options & 1) && argv[i][15]) { /* M0 路径只允许出现一次且不能为空。 */
            storage = argv[i] + 15; /* 保存已有目录路径。 */
            options |= 1; /* 记录参数已出现。 */
        } else if (!strncmp(argv[i], "--record-dir=", 13) && !(options & 2) && argv[i][13]) { /* 录音根目录不能为空或重复。 */
            root = argv[i] + 13; /* 后台初始化时再建立根目录。 */
            options |= 2; /* 标记录音目录参数。 */
        } else if (!strncmp(argv[i], "--adapter=", 10) && !(options & 4) && argv[i][10]) { /* 控制器只允许指定一次。 */
            adapter = argv[i] + 10; /* 后续进一步检查 hci 格式。 */
            options |= 4; /* 标记控制器参数。 */
        } else if (!strncmp(argv[i], "--seconds=", 10) && !(options & 8) && 0 == parse_seconds(argv[i] + 10, &seconds)) { /* 秒数必须完整且有限。 */
            options |= 8; /* 区分默认零和显式零。 */
        } else if (!strcmp(argv[i], "--manual") && !manual) { /* 显式授权连接后发出一次 start。 */
            manual = 1; /* 不在重连或失败后隐式重发。 */
        } else if (!strcmp(argv[i], "--pair") && !pair) { /* 仅在明确请求时调用 BlueZ 配对。 */
            pair = 1; /* 已配对的设备会复用原有密钥。 */
        } else if (0 > capture && !strcmp(argv[i], "--capture=on")) { /* 采集权限只接受两个确定的值。 */
            capture = 1; /* 请求眼镜允许采集。 */
        } else if (0 > capture && !strcmp(argv[i], "--capture=off")) { /* 关停请求与开启互斥。 */
            capture = 0; /* 请求眼镜撤回采集许可。 */
        } else if (!strcmp(argv[i], "--events") && !events) { /* 每次命令只声明一次状态输出。 */
            events = 1; /* 启用给本地界面解析的状态行。 */
        } else if (!strncmp(argv[i], "--segment-seconds=", 18) && !(options & 16) &&
                   0 == parse_seconds(argv[i] + 18, &segment_seconds) && 0 < segment_seconds) { /* 上限必须是非零的有效秒数。 */
            options |= 16; /* 同一命令不重复设置。 */
        } else if (!strncmp(argv[i], "--min-free-mib=", 15) && !(options & 32) &&
                   0 == parse_min_free_mib(argv[i] + 15, &min_free_mib)) { /* 只接受一次有效的最低空间设置。 */
            options |= 32; /* 标记显式保留量，供操作组合校验。 */
        } else { /* 未知、空值或重复选项均在副作用发生前拒绝。 */
            fprintf(stderr, "参数无效或重复：%s；请查看 --help\n", argv[i]); /* 显示具体输入位置。 */
            return 2; /* 保持参数错误退出码。 */
        }
        if (NONE != next) { /* 本轮遇到顶层动作。 */
            if (NONE != action) { /* 不允许同时检查、扫描或连接。 */
                fprintf(stderr, "每次只能选择一个操作。\n"); /* 明确冲突。 */
                return 2; /* 不执行任何设备操作。 */
            }
            action = next; /* 保存唯一动作。 */
        }
    }
    if (((options & 1) && CHECK != action) || ((options & 16 || manual) && CONNECT != action) ||
        ((options & 34) && CONNECT != action && RECOVER != action) ||
        ((options & 12) && SCAN != action && CONNECT != action) ||
        ((pair || 0 <= capture) && CONNECT != action) || (manual && 0 == capture) ||
        (events && (CONNECT != action || 0 == capture)) ||
        (CONNECT == action && !protocol_address_valid(address))) { /* 检查选项与动作的组合。 */
        fprintf(stderr, "选项与操作不匹配，或连接地址格式错误。\n"); /* 不访问错误设备路径。 */
        return 2; /* 参数错误保持无副作用。 */
    }
    if (NONE == action || HELP == action) { /* 无参数默认给出帮助。 */
        print_usage(argv[0]); /* 不自动启动任何业务。 */
        return 0; /* 帮助成功。 */
    }
    if (VERSION == action) { /* 版本查询不依赖 BlueZ。 */
        printf("%s %s\n", APP_NAME, APP_VERSION); /* 输出可核对的软件版本。 */
        return 0; /* 查询成功。 */
    }
    if (CHECK == action) /* 只读基础检查仍不初始化 BLE。 */
        return 0 > env_check(storage) ? 1 : 0; /* 保持 M0 的失败语义。 */
    if (RECOVER == action) /* 本地恢复无需连接系统总线。 */
        return 0 > archive_recover(root, min_free_mib) ? 1 : 0; /* 使用指定余量，退出状态供启动服务检查。 */
    if (SCAN == action && !(options & 8)) /* 扫描未指定时限。 */
        seconds = 10; /* 使用明确的十秒默认值。 */
    if (SCAN == action && 0 == seconds) /* 不允许无限发现占用资源。 */
        return 2; /* 用户应给出非零扫描时长。 */
    signal_action.sa_handler = stop_handler; /* 信号处理函数只设置 sig_atomic_t。 */
    sigemptyset(&signal_action.sa_mask); /* 不额外阻塞其他信号。 */
    if (0 > sigaction(SIGINT, &signal_action, &old_int)) /* 保存原 Ctrl+C 行为。 */
        return 1; /* 初始化失败不继续连接。 */
    if (0 > sigaction(SIGTERM, &signal_action, &old_term)) { /* 同时支持受控终止。 */
        sigaction(SIGINT, &old_int, NULL); /* 回退已经更改的处理函数。 */
        return 1; /* 不能完整初始化时退出。 */
    }
    if (0 > ble_open(&link, adapter)) /* 先核对系统总线与控制器。 */
        goto out; /* 清理半初始化连接。 */
    if (SCAN == action) { /* 扫描不创建存储线程和目录。 */
        ret = ble_scan(&link, seconds, &stop_requested); /* 执行限时发现。 */
        goto out; /* 展示完结果后结束。 */
    }
    if (0 != capture && 0 > recording_start(&recording, root, segment_seconds * (AUDIO_RATE / AUDIO_SAMPLES),
                                            min_free_mib)) { /* 接收才创建目录并检查最低空间。 */
        fprintf(stderr, "录音后台初始化失败，请查看此前的目录、内存或 pthread 错误。\n"); /* 不把线程返回码误解释成 errno。 */
        goto out; /* 不在没有消费者时订阅。 */
    }
    if (0 > ble_connect(&link, address, pair, capture, &stop_requested)) /* 核验目标服务后按需完成配对与加密握手。 */
        goto out; /* 后台尚未收到包，不创建空片段。 */
    if (0 == capture) { /* 关闭许可后无需等待音频。 */
        ret = 0; /* 此时已经核对眼镜的关闭应答。 */
        goto out; /* 直接清理连接和空录音队列。 */
    }
    if (manual && 0 == link.capture_allowed) { /* OMI 关闭采集时不发送录音控制。 */
        fprintf(stderr, "眼镜当前关闭采集。如需开始录音，请明确加上 --capture=on。\n"); /* 保持授权和录音两项操作可见。 */
        goto out; /* 本次没有录音请求。 */
    }
    ret = receive_loop(&link, recording, seconds, manual, events); /* 主线程只负责接收和控制。 */
    recording = NULL; /* receive_loop 已排空、join 并释放后台状态。 */
out:
    if (0 <= link.notify_fd) { /* 初始化失败可能已经取得通知资源。 */
        close(link.notify_fd); /* 先停止生产通知。 */
        link.notify_fd = -1; /* 防止双重关闭。 */
    }
    if (NULL != recording) /* 接收循环未运行时也要回收后台。 */
        recording_stop(recording, "connection_setup_failed", 1); /* 不产生正常结束的假象。 */
    ble_close(&link); /* 清理自己的发现、连接、待处理控制和总线。 */
    sigaction(SIGTERM, &old_term, NULL); /* 恢复进入本程序前的处理方式。 */
    sigaction(SIGINT, &old_int, NULL); /* 回收程序级信号设置。 */
    return 0 > ret ? 1 : 0; /* 将内部失败转换成标准进程退出码。 */
}
