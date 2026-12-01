#ifndef BLE_H
#define BLE_H

#include <dbus/dbus.h> /* BlueZ 的用户态 C 总线接口。 */
#include <signal.h> /* sig_atomic_t 用于信号退出标志。 */
#include <stdint.h> /* 控制字节与 MTU 的固定宽度。 */

struct ble_link {
    DBusConnection *bus; /* 仅主线程访问的私有总线连接。 */
    char adapter[96]; /* 用户指定 HCI 对应的 BlueZ 对象路径。 */
    char device[256]; /* 精确目标设备的对象路径。 */
    char audio[512], codec[512], control[512]; /* 已核验目标服务内的三个特征。 */
    int notify_fd; /* AcquireNotify 返回的通知 socket，由本上下文关闭。 */
    unsigned int mtu; /* 实际返回的协商 MTU，不是预设值。 */
    DBusPendingCall *pending_control; /* 控制应答异步等待，避免阻塞音频读取。 */
    int discovering, owns_connection; /* 只回收本进程建立的发现/连接。 */
};

int ble_open(struct ble_link *link, const char *adapter); /* 打开总线并检查控制器已开启。 */
int ble_scan(struct ble_link *link, unsigned int seconds, const volatile sig_atomic_t *stop); /* 限时发现兼容眼镜。 */
int ble_connect(struct ble_link *link, const char *address, const volatile sig_atomic_t *stop); /* 发现服务并取得音频 FD。 */
int ble_control(struct ble_link *link, uint8_t command); /* 有响应写入单个控制字节。 */
int ble_control_result(struct ble_link *link); /* 主循环检查已完成应答，不阻塞等待。 */
void ble_close(struct ble_link *link); /* 按已取得资源释放 FD、连接和总线。 */

#endif
