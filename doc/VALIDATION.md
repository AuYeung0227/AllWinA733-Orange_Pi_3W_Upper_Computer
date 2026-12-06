# 验证记录

## M8 源码分层回归（2026-12-06）

在同一台 Orange Pi Zero 3W、同一套 GCC 和运行库上分别解包基准 `86046db` 与分层版本。两个工作目录各自全量构建。测试保留了正式录音、声纹数据库和正在运行的面板。

| 检查 | 板上结果 |
| --- | --- |
| 源码与接口 | 对基准的 274 个 C 函数定义、104 处声明补充说明。去掉新增说明后逐文件还原原有 C 源码和头文件。11 个 Python 函数和 8 个 Shell 函数也已补注，脚本逻辑逐文件核对。另有 1 个新的只读 WAV 示例入口。 |
| 既有 Make 工作流 | 两版均以 `-O2 -Werror` 编译，通过 `make check check-screen check-analysis`，每版各输出 14 条 PASS 记录，覆盖 37 个 CLI 用例、隔离 BlueZ、Opus/WAV、登记、断写恢复、低空间、伪终端、触摸、静音回听和分析命令。 |
| 二进制对照 | 接收、登记、屏幕、分析、人物库、后台队列 6 个可执行程序及 `libsmartglass_vip.so` 的 ELF `.text` 段逐字节相同，对外定义的符号名称及类型逐项相同。 |
| 屏幕 | 新版只读查询确认板上 `HDMI-A-1` 已连接，首选模式为 1024×600、60 Hz。两版空列表的 PPM 逐字节相同，SHA-256 均为 `41f308c6999bad3bad1c6d463dfea3163459311fd8fedd3ac85e58a4504feda7`。回放使用 ALSA `null`，触摸使用合成事件。 |
| Meson 与示例 | 使用板端已有的模型与 VIPLite SDK 构建全部 6 个入口及共享库，14/14 项 Meson 回归通过。另行编译仅接收和登记的配置。Make 和 Meson 均验证 WAV 示例对一秒有效文件、损坏文件及缺少参数的处理。 |

本轮复用了隔离的 BlueZ 和模型测试替身。真眼镜采集、屏幕扬声器试听及模型准确率实测见下面的既有记录。本次没有重新采集人员语音，也没有运行一轮新的模型测速。


## Orange Pi Zero 3W 接眼镜与触摸屏（2026-12-05）

- 更换射频天线后，本轮扫描收到约 −74 至 −73 dBm 的眼镜广播。首次配对调用超时，先连接后读到 BlueZ 的 Paired、Bonded 和 ServicesResolved 均为 yes。安全控制写入及状态回读成功。正式接收程序订阅音频后报告实际 ATT MTU 517。
- 中文面板启动正式接收程序，允许采集、开始及停止均获应答。收到连续 490 帧，保存 9.80 秒的 16 kHz 单声道 PCM16 WAV，共 313,644 字节。用带额外尾部的数据副本测试恢复，恢复后的 WAV 与原件逐字节一致。再次恢复新增零个文件。
- 停录后确认撤销采集授权。通过独立的板端协议验证工具读取眼镜 SD 目录，文件数由 8 增至 9。下载本轮新增的 314,752 字节 WAV，核对 640 个分块的偏移和 CRC、首部 CRC 及 WAV 参数。第二次同步跳过同名同大小文件。图形面板尚无 SD 补传入口。
- HDMI 实际模式为 1024×600，中文面板通过 ARGB8888 的 `/dev/fb0` 绘制。插入触摸 USB 线后，面板成功打开 OpenWare Multi-Touch-V5000 的触摸接口。旧版点播时 ALSA 报告 RUNNING，实际输出却为 16 kHz 单声道，HDMI 驱动日志报告无法为该采样率计算音频时钟。屏幕声明的 PCM 采样率为 32、44.1 和 48 kHz。
- 修正点播时的采样率及声道后，使用同一条原有的 4.86 秒眼镜录音实测。现场重新插接 HDMI 后曾出现黑屏，重新应用原 1024×600 模式后画面恢复。用户轻点录音，板端测得实际输出为 48 kHz、双声道，HDMI 报告时钟锁定。现场先听到了原录音，随后听到了左右声道提示，两份已有 WAV 的 SHA-256 在测试前后一致。
- 新增 ALSA 文件输出回归测试，逐字节核对双声道数据、时长以及相邻数据块之间的插值。另用只接受单声道的设备验证能按原 WAV 格式播放。两条路径均通过。
- 用板端离线模型分析这次 9.80 秒眼镜录音，未检测到语音段。另用 5.592 秒公开普通话样本，得到一个带时间范围、转写和匿名说话人标签的段，耗时 11.974 秒，峰值内存约 492 MiB。真实多人对话和说话人区分质量待验。
- 在 ARM64 香橙派重新构建并运行接收、显示、分析三组测试入口，回放修复后的普通构建及 ASan/UBSan 构建各通过 14 组。长时间持续采集、真实断电恢复及重启自启仍需分别验收。

## 真机联调与累计复测（2026-12-02）

- Windows 蓝牙验证程序与眼镜完成配对、安全连接和录音控制，ATT MTU 为 517。两轮分别收到 244 和 252 个连续、有效的音频包。第二轮保存了 5.04 秒的 16 kHz 单声道 PCM16 WAV。眼镜端 SD 容量和目录查询均返回 `0x107`，SD 功能待验收。Windows 验证结束后已释放蓝牙连接。
- 香橙派板载 `hci0` 的原始扫描收到了设备出厂服务的 BLE 广播。板端 BlueZ 直接配对返回 `Authentication Timeout`。香橙派和眼镜相距不到 10 cm 时曾测到 −102 dBm。两端在同一轮未连接对照扫描中，香橙派读到 −100、−99 dBm，Windows 的 6 次读数在 −79 至 −78 dBm。用户确认香橙派和眼镜均未接外置天线。配对超时的原因仍待确认，香橙派直接连接眼镜并接收真实音频仍待验收。
- 香橙派原生 ARM64 上复跑 `make -j2 check check-screen check-analysis`。普通构建和 ASan/UBSan 构建各通过 14 组，含 37 项 CLI 用例。M0 环境检查和 systemd 用户服务配置检查通过。板端生成了 1024×600 离屏界面，系统枚举到 HDMI 音频设备。HDMI 接口检测为未连接，实体显示、触摸和出声待验收。
- 使用板端 Sherpa ONNX 1.12.23 和默认单线程离线分析上述 Windows 录音，5.04 秒样本输出 0 个语音段，耗时 225 ms，峰值 RSS 为 28,688 KiB。公开普通话样本长 5.592 秒，输出 1 个带时间戳和匿名说话人标签的转写段，耗时 9,257 ms，峰值 RSS 为 614,588 KiB，RTF 为 1.655。两份 JSON 均通过格式、时间范围和文件权限检查。真实眼镜语音的识别质量待验收。

后续按 [统一验收](ACCEPTANCE.md) 记录香橙派蓝牙收音、长时间运行和实体屏幕结果。

## M4 累计版本（2026-12-02）

- Orange Pi Zero 3W 原生 ARM64 GCC 构建通过。对同一份累计源码运行 `make -j2 check check-screen check-analysis`，分别使用 `-Werror` 普通构建和 ASan/UBSan 构建，两轮均通过。核对了板上实际构建使用的 50 份源码、测试和构建文件。
- 累计测试包含 37 项接收 CLI、WAV 和换卷、模拟中断恢复与空间保护、隔离 BlueZ 及 OMI 授权、FrameBuffer 与触摸输入模拟、PTY 接收控制、ALSA `null` 回放，以及合成音频和模拟模型的分析流程。
- 累计构建的 `smartglass_analyze` 另外链接官方 Sherpa ONNX 1.12.23 AArch64 运行库，以默认一线程分析 5,592 ms 的公开普通话短句，输出 1 段。模型分段、加载及推理耗时 9,081 ms，RTF 为 1.623，进程峰值 RSS 为 619,192 KiB。
- 静音、公开四人录音的自动估算和指定四人对照见 [离线分析说明](ANALYSIS.md)。识别质量、录音与分析并行，以及实际外设留到 [统一验收](ACCEPTANCE.md)。

## M3 显示与交互（2026-12-02）

- 香橙派上 `make check check-screen` 的 ARM64 `-Werror` 构建通过，含存储修订的 37 项 CLI。ASan/UBSan 复跑也通过。
- 实际 Orange Pi Zero 3W 可以读取 `/dev/dri/card0` 的显示缓冲能力及 HDMI 连接状态。未接屏时，色条模式保留原状态并退出。
- 屏幕测试覆盖 FrameBuffer 三种像素格式、1024×600 中文录音列表、模拟触摸和离屏预览。
- 面板控制模块经过私有终端调用正式接收程序，隔离 BlueZ 对开始和停止返回应答，检查实际写成的 1964 字节 WAV。验证了两层使用同一种状态格式。
- 界面接收端与 ALSA 的测试分别使用私有终端、隔离 BlueZ 和 ALSA `null` 输出。实体屏、真实眼镜、触摸及扬声器留到统一验收。

## M2 归档版本（2026-12-02）

- 在香橙派上以 ARM64 GCC `-Werror` 执行 `make check`，29 项 CLI 和全部模拟用例通过。ASan/UBSan 重跑也通过。
- 隔离 BlueZ 连续发送 130 个 20ms Opus 包，设置一秒换卷后产生 50、50、30 帧三个 WAV。前两卷记录正常换卷，模拟断开只影响末卷。
- 归档测试在临时目录写入三个合成帧后中断录音子进程，验证只恢复已提交的首帧，并验证 CRC 损坏、活跃锁、重复恢复和低空间。
- 最低空间可配置用例覆盖参数拒绝、根目录预检查的分配块边界、录制过程中总量跌破余量，以及恢复前需要保留量与可写块同时满足。所有容量变化由测试注入，不会填充板子磁盘。
- 将服务文件中的二进制路径指向板端测试目录后，`systemd-analyze --user verify` 检查通过。服务实际启用与开机运行待验收。
- 真实眼镜持续录音一小时、实际 SD 卡断电后的恢复和用户服务开机启动仍待验收。

## M1 状态接口与兼容版本（2026-12-02）

- 在 Orange Pi Zero 3W 上以 ARM64 GCC `-Werror` 执行 `make check`，23 项 CLI、WAV/分段、隔离 BlueZ 和 OMI 许可用例通过。
- 同一块板的 AddressSanitizer 与 UndefinedBehaviorSanitizer 重跑也通过。状态行覆盖旧固件、OMI 已允许采集、控制成功和控制错误。
- 真实眼镜连接、实际 MTU 和持续录音留到统一验收。阶段分支与使用方式见 [阶段版本和验收记录](MILESTONES.md)。

## OMI 加密协议适配（2026-12-02）

- 在 Orange Pi Zero 3W 上用 GCC ARM64 `-Werror` 编译，20 项 CLI、协议/WAV/分段和旧版隔离 BlueZ 测试通过。
- OMI 隔离 BlueZ 测试覆盖首次主动配对、未配对失败、读取关闭许可、加密握手、显式开启后生成 WAV，以及不依赖本地存储的许可撤回。
- 连接真实 OMI 后仍需验证已有绑定或首次配对、加密特征、实际 MTU、收包完整性和真实录音。

## 0.1.0-m1（2026-12-01）

### 软件自动测试：通过

源码基线：102dcf9a383ae57f49c5db0417cf7721e866905e。  
[GitHub Actions 运行记录](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/actions/runs/46674025634)。

main 发布基线：58386bb3c8f7dd7a4bf819c158a8eddf7378ba62。其 [main 分支 Actions](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/actions/runs/46674416684) 也已全部通过；本次记录补录仅改文档。

linux-x64、linux-arm64 均为 success；每种架构分别运行普通构建和 ASan/UBSan：

- 17 项 CLI：合法入口、参数冲突、非法地址/时限、已有路径只读、缺失/普通文件路径。
- 合成 Opus：包号回绕、缺口、重复、倒序、坏包分段；确认 3 个 WAV 合计仅保存 5 个真正的新帧。
- 实际 WAV 头、采样率、声道、位深和文件长度检查。
- 9 个隔离 BlueZ 场景：扫描、正常连接/FD/MTU/控制/WAV、130 包后 HUP 排空、错误 codec、小 MTU、不支持 AcquireNotify、错误对象字典、控制被拒绝、深层损坏 Opus。
- 损坏 Opus 必须保留 audio.packets、audio.wav.pending 和 error 元数据，不发布正常 WAV。
- 控制应答失败不会被进程正常关闭掩盖。

CI 使用 Ubuntu 24.04 x64 和 ARM64 原生 runner，不是 Orange Pi 硬件。测试总线是 dbus-run-session 创建的隔离会话，测试子进程将其地址用于模拟系统总线，不连接真实 BlueZ。

### 已观察的 CI 包版本

安装日志在两种架构显示：

| 包 | 版本 |
|---|---|
| libdbus-1-dev | 1.14.10-4ubuntu4.1 |
| libopus-dev / libopus0 | 1.4-1build1 |

这些是该次 CI 的版本，不是要求用户将 Ubuntu 26.04 降级为相同版本。目标板使用自己的发行版包，并在实际联调记录版本。

### 尚待真实眼镜及故障验收

- A733 厂商内核/板载蓝牙上的扫描、连接、codec、实际 MTU 和 AcquireNotify。
- 手动录音十分钟、自动模式和真实无线断开后重新运行。
- 实际慢卡、满盘、队列饱和、长时间资源变化。
- M2 的启动恢复、校时可信度和长期部署。
- 屏幕、触摸、播放及语音模型。

自动测试不宣称无线零丢失、准确率、实时率或断电恢复已经通过。后续此次文档更新不改变已测试源码。

---

## 0.0.1-m0（2026-12-01）

### 本地已执行

- 使用官方发布并验证 SHA-256 的 Zig 0.17.1 C 工具链，交叉编译 Linux aarch64。
- 编译参数包含 C11、-O2、-Wall、-Wextra、-Wpedantic、-Werror、-Wformat=2 和 -Wshadow。
- src/tools/main.c 与 src/smartglass/env_check.c 编译并链接成功，未出现编译警告。
- 交叉编译不等于已在目标板运行。

### 自动化验证

已提供 .github/workflows/c-checks.yml：

1. Ubuntu 24.04 原生构建和 CLI 行为测试。
2. AddressSanitizer/UndefinedBehaviorSanitizer 构建和同一组行为测试。
3. GCC ARM64 交叉编译及 QEMU 用户态 CLI 测试。

实际结果：**全部通过**。

- 源码基线：d2f541fdd15f028d1d8c62a80c777d17da337a96。
- [GitHub Actions 运行记录](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/actions/runs/46653708483)：linux-host、linux-aarch64 均为 success。
- 原生 Linux、ASan/UBSan、ARM64 QEMU 各运行同一组 11 个 CLI 用例，覆盖只读行为与错误路径。
- 后续此次文档补录不改变已测试的 C 源码、Makefile、测试或工作流。
- QEMU 是用户态仿真，不代表真实香橙派外设或目标内核行为已经通过验收。

### 用户提供的真实板端结果

记录日期：2026-12-01。证据为用户在聊天中提供的终端截图，未向公开仓库上传原始截图或终端日志，未由开发环境直接登录板子复测。

截图可确认：

- 板端 make 使用 C11 与项目警告参数编译并链接成功，未显示编译错误。
- make check 显示 PASS: 11 CLI cases, read-only checks and failure paths。
- 程序报告 smartglass_upper 0.0.1-m0，运行于 aarch64 / 6.6.98-vendor-sun60iw2 / glibc 2.43，设备树报告 Orange Pi Zero 3W。
- --check 基础查询完成，存储访问/挂载预检查可用，发现一个 HCI 入口及系统 D-Bus socket。
- 截图未包含 Git 提交号，不将板端版本号等同于已独立核验具体提交。
- Memory free 是空闲页数，程序已注明不等于 MemAvailable，不能仅凭这一数值判断内存不足。

本次只确认 M0 的构建、CLI 行为与只读基础查询。HCI 入口和 socket 存在不能证明 BlueZ GATT、眼镜连接、真实 MTU 或收音已通过。

### 尚未完成
- 板载 BlueZ 连接、MTU、音频接收。
- 屏幕、触摸和播放。
- 长时间运行、异常断电及录音恢复。

本次 M0 只读检查、主机测试与用户提供的系统信息不能代替上述后续硬件验收。
