# C 代码导读

从你想追的操作进入代码。比如，屏幕点一条录音时，可以顺着“命中按钮 → 打开 WAV → 创建播放子进程 → 写入 ALSA”读完一次回听。每个函数定义上方写明作用、输入和输出。文件描述符交给谁关闭、成功与失败怎样区分，也写在对应接口旁。

## 目录与入口

| 目录 | 项目中的职责 | 从哪个文件读起 |
| --- | --- | --- |
| `src/tools/` | 用户直接运行的五个入口，负责参数、退出码和资源收尾 | [蓝牙接收](../src/tools/main.c) · [屏幕](../src/tools/screen_main.c) · [登记](../src/tools/enroll_main.c) · [单次分析](../src/tools/analysis_main.c) · [人物库命令](../src/tools/voice_main.c) |
| `src/daemon/` | 扫描待处理的登记和录音，调度后台分析，支持退出与重试 | [后台队列主循环](../src/daemon/hub_main.c) |
| `src/smartglass/` | 跨入口复用的 C 接口和实现，包括包序号、归档、WAV 布局和环境检查 | [协议](../src/smartglass/protocol.c) · [录音与写盘](../src/smartglass/recording.c) · [恢复与归档](../src/smartglass/archive.c) |
| `src/smartglass/screen/` | 页面、录音列表、对话、登记和接收进程控制 | [按钮与绘制](../src/smartglass/screen/screen_panel.c) · [录音列表](../src/smartglass/screen/screen_archive.c) |
| `src/smartglass/voice/`、`analysis/` | 人物库、身份匹配、语音分段、转写及对话输出 | [人物匹配](../src/smartglass/voice/voice_gallery.c) · [模型调用](../src/smartglass/analysis/analysis_models.c) |
| `src/modules/` | 通过动态装载接口打开 VIPLite 推理库 | [NPU 模块装载](../src/modules/voice_npu.c) |
| `spa/include/spa/` | 蓝牙、显示、触摸及回放后端的 C 接口 | [播放接口与描述符约定](../spa/include/spa/screen_playback.h) |
| `spa/plugins/` | 按 Linux 接口和厂商 SDK 存放后端，分别为 bluez5、alsa、drm、fbdev、evdev 和 viplite | [BlueZ](../spa/plugins/bluez5/ble.c) · [ALSA](../spa/plugins/alsa/screen_playback.c) · [VIPLite](../spa/plugins/viplite/vip_backend.c) |
| `src/examples/` | 可以单独编译、只读访问数据的学习示例 | [读取 WAV 的真实数据偏移和时长](../src/examples/wav_info.c) |
| `tools/`、`deploy/` | 开发机导出与拆分模型、板测工具以及用户服务配置 | [模型工具](../tools/) · [部署文件](../deploy/) |
| `test/`、`doc/` | 使用合成数据的回归用例，以及部署、架构和实测记录 | [测试](../test/) · [验证记录](VALIDATION.md) |

`spa` 借用 PipeWire 的设备后端目录组织方式。BlueZ 和 ALSA 后端在构建时链接到程序，VIPLite 由 `src/modules/voice_npu.c` 在运行时装载。项目使用自己的 C 接口，运行依赖仍为原有的 Linux 库。JACK、V4L2 兼容层在本机的蓝牙语音流程中没有相应功能。已有调用者可继续使用 `-Iinclude`，旧头文件会转到对应层的声明。

## 分层带来的取舍

| 和原先几乎全部放在 `src/` 的结构相比 | 对这台板子的实际影响 |
| --- | --- |
| 从问题查代码更直接 | 播放故障先看 ALSA 后端，列表不更新先看屏幕归档模块，两者可以分别复现。 |
| 接口和资源归属更清楚 | 例如打开 WAV 的调用者可在头文件看到描述符由谁接管，修改 UI 不必先通读声卡实现。 |
| 文件更多、路径更深 | 从按钮一路追到声卡要跨三个目录。硬件与业务仍存在协作，例如 BlueZ 接收会调用归档接口，目录分开没有消除这一依赖。 |
| 构建入口需要同步 | Make 与 Meson 共用 [源码清单](../build-aux/sources.mk)。新增源文件要登记路径，新增目标或依赖还要更新相应构建规则和测试。 |

这次迁移只调整已发布 C 程序的文件位置和注释。原来的队列、进程边界、模型和音频格式保持原样，因此本次验收看行为是否一致，性能数字仍以[已发布的同板测量](A733_INFERENCE_PROFILE.md)为准。

## 跟读一次 BLE 接收

1. 在 [接收入口](../src/tools/main.c) 看如何解析参数并准备信号、轮询与退出。
2. 在 [BlueZ 后端](../spa/plugins/bluez5/ble.c) 找到 `AcquireNotify`。控制命令通过 D-Bus 发送，协商成功后取得 Unix 套接字，再从中收音频包。
3. 在 [协议模块](../src/smartglass/protocol.c) 看两字节小端序号、重复包和缺包处理，再到 [录音模块](../src/smartglass/recording.c) 看文件线程如何解码 Opus、写 WAV 并关闭资源。

## 录音列表从哪里读起

1. 从 `src/tools/screen_main.c` 看 `--preview`。它解析参数、准备字体和目录，生成一张图后释放资源。这个入口可以在接屏前练习。
2. 在 `src/smartglass/screen/screen_archive.c` 跟着 `screen_archive_read()` 看如何枚举日期、读取 WAV 头，并用实际文件长度判断录音是否完成。
3. 到 `src/smartglass/screen/screen_panel.c` 看 `panel_draw()` 如何先画矩形再写字。按钮位置和命中区域使用同一张表，修改一次即可影响绘制与触摸。
4. 最后看 `spa/plugins/evdev/screen_touch.c` 中的 `SYN_REPORT`，了解如何把一组 Linux 输入事件变成一次点击，再看 DRM 层如何启用和释放 HDMI。
5. 在 `src/smartglass/screen/screen_receiver.c` 看 `forkpty()` 如何为现有接收程序提供私有终端。面板每轮读取少量消息，用 `waitpid(..., WNOHANG)` 回收已经退出的进程。
6. 在 `spa/plugins/alsa/screen_playback.c` 看 WAV 如何重查文件、分块读取并交给 ALSA。音频帧和 WAV 字节的换算都在单独的播放进程中。
