#ifndef BLE_H
#define BLE_H

#include <dbus/dbus.h> /* BlueZ 的用户态 C 总线接口。 */
#include <signal.h> /* sig_atomic_t 用于信号退出标志。 */
#include <stdint.h> /* 控制字节与 MTU 的固定宽度。 */

struct ble_link {
    DBusConnection *bus; /* 仅主线程访问的私有总线连接。 */
    char adapter[96]; /* 用户指定 HCI 对应的 BlueZ 对象路径。 */
    char device[256]; /* 精确目标设备的对象路径。 */
    char audio[512], codec[512], control[512], sync[512]; /* 已核验的音频特征和可选 OMI 加密特征。 */
    int notify_fd; /* AcquireNotify 返回的通知 socket，由本上下文关闭。 */
    int capture_allowed; /* OMI 确认的采集许可，旧固件不报告时为负值。 */
    unsigned int mtu; /* 实际返回的协商 MTU，不是预设值。 */
    DBusPendingCall *pending_control; /* 控制应答异步等待，避免阻塞音频读取。 */
    uint8_t pending_value; /* 当前异步应答对应的命令字节。 */
    int discovering, owns_connection; /* 只回收本进程建立的发现/连接。 */
};

/* 作用  打开系统总线并核对目标蓝牙控制器。
 * 输入  待初始化的 link 及适配器名 adapter。
 * 输出  成功填入 link 并返回 0，失败返回 -1。 */
int ble_open(struct ble_link *link, const char *adapter); /* 打开总线并检查控制器已开启。 */
/* 作用  限时发现并列出兼容的眼镜。
 * 输入  连接、最长扫描秒数、停止标志。
 * 输出  打印候选设备，成功返回 0，总线或发现操作失败返回 -1。 */
int ble_scan(struct ble_link *link, unsigned int seconds, const volatile sig_atomic_t *stop); /* 限时发现兼容眼镜。 */
/* 作用  建立指定眼镜连接并按请求准备采集或撤权。
 * 输入  连接、设备地址、配对与采集选项、停止标志。
 * 输出  成功返回 0，失败返回 -1，订阅成功时 link 持有通知通道。 */
int ble_connect(struct ble_link *link, const char *address, int pair, int capture,
                const volatile sig_atomic_t *stop); /* 发现服务、按需握手并取得音频 FD。 */
/* 作用  异步发出一个眼镜控制字节。
 * 输入  已连接的 link 和命令字节 command。
 * 输出  成功挂起待确认请求返回 0，不能发送返回 -1。 */
int ble_control(struct ble_link *link, uint8_t command); /* 有响应写入单个控制字节。 */
/* 作用  轮询前一次异步控制写入的结果。
 * 输入  保存待处理请求的 link。
 * 输出  应答成功返回 1，尚无结果返回 0，应答失败返回 -1。 */
int ble_control_result(struct ble_link *link); /* 返回一表示应答成功，零表示尚无应答，负值表示失败。 */
/* 作用  在管理特征上写请求并读取相同序号的应答。
 * 输入  连接、请求及长度、负载缓冲及容量、长度输出地址。
 * 输出  有效回复返回固件状态并填入 payload、length，通讯失败返回 -1。 */
int ble_manage(struct ble_link *link, const uint8_t *request, int bytes, uint8_t *payload, int capacity, int *length); /* 在加密管理特征上按请求号收取完整响应。 */
/* 作用  释放本程序持有的发现、通知、连接和总线资源。
 * 输入  蓝牙会话 link。
 * 输出  无返回值，已取得的资源由此回收。 */
void ble_close(struct ble_link *link); /* 按已取得资源释放 FD、连接和总线。 */

#endif
