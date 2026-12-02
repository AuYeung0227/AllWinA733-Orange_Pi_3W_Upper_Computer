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

## 录音列表从哪里读起

1. 从 `src/screen_main.c` 看 `--preview`。它解析参数、准备字体和目录，生成一张图后释放资源。这个入口可以在接屏前练习。
2. 在 `src/screen_archive.c` 跟着 `screen_archive_read()` 看如何枚举日期、读取 WAV 头，并用实际文件长度判断录音是否完成。
3. 到 `src/screen_panel.c` 看 `panel_draw()` 如何先画矩形再写字。按钮位置和命中区域使用同一张表，修改一次即可影响绘制与触摸。
4. 最后看 `src/screen_touch.c` 中的 `SYN_REPORT`，了解如何把一组 Linux 输入事件变成一次点击，再看 DRM 层如何启用和释放 HDMI。
5. 在 `src/screen_receiver.c` 看 `forkpty()` 如何为现有接收程序提供私有终端。面板每轮读取少量消息，用 `waitpid(..., WNOHANG)` 回收已经退出的进程。
6. 在 `src/screen_playback.c` 看 WAV 如何重查文件、分块读取并交给 ALSA。音频帧和 WAV 字节的换算都在单独的播放进程中。
