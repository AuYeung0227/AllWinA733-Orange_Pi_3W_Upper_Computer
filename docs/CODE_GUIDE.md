# C 代码导读

先读 main.c，再按调用追到 ble.c、protocol.c 和 recording.c。每条新增/修改语句旁的中文注释解释用途、参数、单位和错误处理。

| 位置 | 先理解什么 |
|---|---|
| src/main.c | argc/argv、唯一顶层操作、sigaction、poll、正常和错误退出 |
| src/ble.c | D-Bus 消息的引用/释放、BlueZ 对象路径、异步控制与真实 FD |
| src/protocol.c | 小端包号、20ms/320 样本、回绕、缺包和重复拒绝 |
| src/recording.c | pthread 队列、文件所有权、write/pwrite、Opus 和 WAV |
| src/env_check.c | M0 的系统、目录和设备入口查询 |
| tests/ | 如何用合成数据验证实际行为 |

D-Bus C 调用是新的学习内容：通过标准总线请求系统 BlueZ 扫描和连接，不等于直接 open 一个“蓝牙音频文件”。AcquireNotify 成功后才得到可由 poll/recv 读取的 Unix socket。

不要先背完整 ble.c。先运行 --help 和 --scan，再按“创建请求 → 写入参数 → 取得应答 → 释放消息”的路径阅读；最后看文件线程如何独占和关闭自己的资源。

编码习惯来自用户的 embedded-linux-c-style；BlueZ 和 Opus 的接口语义以官方文档为准，不能把它们说成教材已经提供的例程。
