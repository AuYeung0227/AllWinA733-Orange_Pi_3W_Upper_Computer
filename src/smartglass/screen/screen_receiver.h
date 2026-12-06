#ifndef SCREEN_RECEIVER_H
#define SCREEN_RECEIVER_H

#include <stddef.h> /* 保存伪终端里尚未读完的一行。 */
#include <stdint.h> /* 控制截止时间以单调时钟毫秒保存。 */
#include <sys/types.h> /* pid_t 标识本面板启动的接收进程。 */

enum screen_link_state { SCREEN_LINK_IDLE, SCREEN_LINK_CONNECTING, SCREEN_LINK_READY, SCREEN_LINK_CLOSING, SCREEN_LINK_FAILED }; /* 显示的是上位机连接状态。 */
enum screen_control { SCREEN_CONTROL_NONE, SCREEN_CONTROL_START, SCREEN_CONTROL_STOP }; /* 仅允许用户主动请求开始和停止。 */
enum screen_control_state { SCREEN_CONTROL_IDLE, SCREEN_CONTROL_PENDING, SCREEN_CONTROL_ACK, SCREEN_CONTROL_ERROR }; /* 写入应答和业务结果分别对待。 */

struct screen_receiver {
    pid_t pid; /* 进程退出或回收后为零。 */
    int fd; /* 面板独占伪终端主端。 */
    enum screen_link_state state; /* 本机接收端当前状态。 */
    enum screen_control command; /* 最近一次请求，供界面显示应答对象。 */
    enum screen_control_state control; /* 请求等待、已应答或失败。 */
    int capture_allowed; /* 旧固件为 -1，新固件为零或一。 */
    unsigned long long audio_count; /* 接收端已接受的通知数量。 */
    char line[1024]; /* 有界缓冲，丢弃超长的完整行。 */
    size_t used, written; /* 已收行长度和命令已经发出的字节数。 */
    int discard; /* 当前行过长且需要丢到下一个换行。 */
    int64_t deadline; /* 当前命令或退出等待的单调截止时间。 */
};

/* 作用  启动面板管理的蓝牙接收进程。
 * 输入  接收状态、程序路径、眼镜地址、录音根及配对与采集开关。
 * 输出  成功保存进程和通信端并返回 0，启动失败返回 -1。 */
int screen_receiver_open(struct screen_receiver *receiver, const char *program, const char *address, const char *root, int pair, int capture); /* 使用同一套接收 CLI 启动连接。 */
/* 作用  向已启动接收进程提交录音控制。
 * 输入  接收状态及开始或停止命令。
 * 输出  成功提交返回 0，命令或当前状态不允许时返回 -1。 */
int screen_receiver_request(struct screen_receiver *receiver, enum screen_control command); /* 记录一次显式请求，交给事件循环发送。 */
/* 作用  处理接收事件、超时和进程退出。
 * 输入  接收状态。
 * 输出  返回是否需要刷新面板，内部同步链接和控制状态。 */
int screen_receiver_update(struct screen_receiver *receiver); /* 非阻塞推进输入、输出和进程回收，返回是否需重绘。 */
/* 作用  请求面板发起的连接退出。
 * 输入  接收状态。
 * 输出  通知进程停止并更新断开状态，无返回值。 */
void screen_receiver_disconnect(struct screen_receiver *receiver); /* 请求结束本机接收。 */
/* 作用  关闭接收通道并回收子进程。
 * 输入  接收状态。
 * 输出  清理伪终端与子进程，无返回值。 */
void screen_receiver_close(struct screen_receiver *receiver); /* 在界面退出时回收本机进程。 */

#endif
