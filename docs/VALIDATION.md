# 验证记录

## M3 显示接口诊断（2026-12-02）

- 实际 Orange Pi Zero 3W 使用 `6.6.98-vendor-sun60iw2` 内核，原生 GCC 以 `-Werror` 构建并运行诊断工具。
- 只读查询 `/dev/dri/card0` 返回两个显示控制器，驱动报告支持软件绘制缓冲，`HDMI-A-1` 当时未接屏，报告 `disconnected`，模式数为 0。渲染节点查询返回错误，缺少 `/dev/fb0` 时报告设备不存在。
- 同一块板上的模拟显存测试覆盖 RGB565、BGR888、BGRA8888、虚拟页偏移、行填充、只读查询和非法参数拒绝。
- HDMI 测试图通过板端 ARM64 `-Werror` 构建和 `make check-screen`。在 `HDMI-A-1` 断开时，`--pattern --drm=/dev/dri/card0` 报告没有可用的 HDMI 并返回错误，未设置显示模式。
- 中文录音列表以 ARM64 `-Werror` 构建。`make check check-screen` 通过，验证 1024×600 PPM、六条合成 WAV 与空目录、损坏与临时音频跳过、重复预览不覆盖，以及模拟触摸事件坐标。
- 1024×600 实体显示、真实触摸坐标和录音操作待接屏统一联调。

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
- src/main.c 与 src/env_check.c 编译并链接成功，未出现编译警告。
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
