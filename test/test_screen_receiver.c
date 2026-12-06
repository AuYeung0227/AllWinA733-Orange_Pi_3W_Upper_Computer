#include <assert.h> /* 用断言校验伪终端实际收发。 */
#include <stdio.h> /* 假接收端输出状态行并读取控件命令。 */
#include <string.h> /* 检查用户参数是否原样传递。 */
#include <time.h> /* 有界等待异步子进程写入应答。 */
#include "screen_receiver.h" /* 与正式屏幕使用相同的状态实现。 */

/* 作用  模拟面板启动的接收进程并处理文本控制命令。
 * 输入  伪终端命令行参数。
 * 输出  向面板发送接收事件，正常结束返回 0。 */
static int fake_receiver(int argc, char **argv)
{
    char input[32]; /* 假后台只接收屏幕发出的固定短命令。 */

    assert(4 == argc || 6 == argc); /* 只接受用户显式传入的可选配对与采集授权。 */
    assert(!strcmp(argv[1], "--connect=02:00:00:00:00:01")); /* 测试专用的本地管理地址。 */
    assert(!strcmp(argv[2], "--record-dir=fixtures with spaces")); /* 目录必须作为单个参数传递。 */
    assert(!strcmp(argv[3], "--events")); /* 面板依赖固定机器输出。 */
    if (6 == argc) { /* 第二次启动明确打开录音许可。 */
        assert(!strcmp(argv[4], "--pair") && !strcmp(argv[5], "--capture=on")); /* 用户给出的两个许可都原样转发。 */
        fputs("@SG READY 1\n", stdout); /* 允许按开始按钮。 */
    } else { /* 第一次不传递任何许可。 */
        fputs("@SG READY 0\n", stdout); /* 开始按钮应保持不可用。 */
    }
    fflush(stdout); /* 让父进程能在读输入前得到就绪状态。 */
    while (NULL != fgets(input, sizeof(input), stdin)) { /* 只检查真实来自私有终端的控制命令。 */
        if (!strcmp(input, "start\n")) { /* 需要完整换行才是合法控制。 */
            assert(6 == argc); /* 未授权的会话不能发送开始。 */
            fputs("@SG RESULT 31 ERROR\n@SG RESULT 30 OK\n@SG AUDIO 42\n", stdout); /* 错对象的应答必须被忽略。 */
        } else { /* 开始以外只有一个明确的停止操作。 */
            assert(!strcmp(input, "stop\n")); /* 拒绝自动配对、额外控制或截断命令。 */
            fputs("@SG RESULT 31 ERROR\n", stdout); /* 屏幕必须显示实际失败。 */
        }
        fflush(stdout); /* 刷新本轮控制应答。 */
    }
    return 0; /* 私有输入终端关闭时退出。 */
}

/* 作用  在测试时等待面板显示指定连接状态。
 * 输入  接收控制结构及预期连接状态。
 * 输出  通过断言核对状态，无返回值。 */
static void wait_link(struct screen_receiver *receiver, enum screen_link_state state)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000}; /* 每次短睡避免 CPU 空转。 */
    unsigned int tries; /* 最长等待约三秒。 */

    for (tries = 0; tries < 300 && state != receiver->state; tries++) { /* 轮询真实进程直到状态出现。 */
        screen_receiver_update(receiver); /* 运行面板原来的非阻塞逻辑。 */
        nanosleep(&delay, NULL); /* 让子进程获得执行机会。 */
    }
    assert(state == receiver->state); /* 未看到期望状态意味着适配失败。 */
}

/* 作用  等待测试接收进程确认录音控制状态。
 * 输入  接收控制结构及预期控制状态。
 * 输出  通过断言核对命令回执，无返回值。 */
static void wait_control(struct screen_receiver *receiver, enum screen_control_state state)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 10000000}; /* 为测试后台留短暂的响应时间。 */
    unsigned int tries; /* 应答测试同样使用固定期限。 */

    for (tries = 0; tries < 300 && (state != receiver->control || (SCREEN_CONTROL_ACK == state && 0 == receiver->audio_count)); tries++) { /* 应答与后续音频状态可以分别发到终端。 */
        screen_receiver_update(receiver); /* 推进状态机和回收。 */
        nanosleep(&delay, NULL); /* 不阻塞实际界面事件。 */
    }
    assert(state == receiver->control); /* 要求真正的机器应答改变界面状态。 */
}

/* 作用  通过隔离 BlueZ 驱动真实接收程序。
 * 输入  接收程序路径和临时录音根。
 * 输出  核验伪终端及控制事件，通过返回 0。 */
static int test_live_receiver(const char *program, const char *root)
{
    struct screen_receiver receiver = {.fd = -1}; /* 为真实接收二进制创建私有终端。 */

    assert(0 == screen_receiver_open(&receiver, program, "02:00:00:00:00:01", root, 0, 0)); /* 仅连接隔离的测试设备。 */
    wait_link(&receiver, SCREEN_LINK_READY); /* 等待订阅结果通过真实 CLI 输出。 */
    assert(-1 == receiver.capture_allowed); /* 模拟旧设备通过正常上位机路径报告许可状态。 */
    assert(0 == screen_receiver_request(&receiver, SCREEN_CONTROL_START)); /* 从面板模块发出开始。 */
    wait_control(&receiver, SCREEN_CONTROL_ACK); /* 真实上位机收到模拟 BlueZ 应答后更新状态。 */
    assert(1 == receiver.audio_count); /* 首包通过真实录音队列后送回状态。 */
    assert(0 == screen_receiver_request(&receiver, SCREEN_CONTROL_STOP)); /* 从同一面板模块明确停止。 */
    wait_control(&receiver, SCREEN_CONTROL_ACK); /* 核对停止应答也经完整路径返回。 */
    screen_receiver_disconnect(&receiver); /* 由接收进程保存仍在队列里的文件。 */
    wait_link(&receiver, SCREEN_LINK_IDLE); /* 等待进程完成收尾。 */
    return 0; /* 外层测试继续检查实际保存的 WAV。 */
}

/* 作用  选择单元测试、模拟子进程或隔离总线联测。
 * 输入  命令行参数个数和参数数组。
 * 输出  返回所选回归入口的退出码。 */
int main(int argc, char **argv)
{
    struct screen_receiver receiver = {.fd = -1}; /* 假接收端使用本测试程序本身。 */
    const char *eye = "02:00:00:00:00:01", *root = "fixtures with spaces"; /* 完全合成的连接和目录参数。 */

    if (4 == argc && !strcmp(argv[1], "--through-bluez")) /* 联合测试使用真实接收端和隔离 BlueZ。 */
        return test_live_receiver(argv[2], argv[3]); /* 同样经过伪终端与面板控制接口。 */
    if (1 < argc) /* 由 forkpty 启动的参数进入测试专用后台。 */
        return fake_receiver(argc, argv); /* 不访问系统蓝牙设备。 */
    assert(0 == screen_receiver_open(&receiver, argv[0], eye, root, 0, 0)); /* 打开没有主动授权的会话。 */
    assert(0 > screen_receiver_request(&receiver, SCREEN_CONTROL_START)); /* 等待就绪前不发送开始。 */
    wait_link(&receiver, SCREEN_LINK_READY); /* 读取允许连接但未授权的真实状态。 */
    assert(0 == receiver.capture_allowed && 0 > screen_receiver_request(&receiver, SCREEN_CONTROL_START)); /* 未授权时必须拒绝开始。 */
    assert(0 == screen_receiver_request(&receiver, SCREEN_CONTROL_STOP)); /* 保持可以明确安全停止。 */
    wait_control(&receiver, SCREEN_CONTROL_ERROR); /* 不把后台故障当成停止成功。 */
    screen_receiver_disconnect(&receiver); /* 只要求本机接收退出。 */
    wait_link(&receiver, SCREEN_LINK_IDLE); /* 子进程必须实际被回收。 */
    assert(0 == screen_receiver_open(&receiver, argv[0], eye, root, 1, 1)); /* 新会话明确允许配对和采集。 */
    wait_link(&receiver, SCREEN_LINK_READY); /* 只根据真实 READY 改状态。 */
    assert(1 == receiver.capture_allowed && 0 == screen_receiver_request(&receiver, SCREEN_CONTROL_START)); /* 一次用户操作对应一次开始。 */
    assert(0 > screen_receiver_request(&receiver, SCREEN_CONTROL_STOP)); /* 在途控制期间拒绝第二条请求。 */
    wait_control(&receiver, SCREEN_CONTROL_ACK); /* 自己的正确写入应答才能通过。 */
    assert(SCREEN_CONTROL_START == receiver.command && 42 == receiver.audio_count); /* 收包计数和应答都来自机器状态。 */
    screen_receiver_close(&receiver); /* 回收进程及私有终端。 */
    assert(0 == receiver.pid && -1 == receiver.fd); /* 不留下任何后台连接句柄。 */
    puts("PASS: panel PTY receiver, explicit permissions, readiness, control and cleanup"); /* 提供 CI 可读的总结。 */
    return 0; /* 所有测试完成。 */
}
