# AllWinA733（Orange_Pi_3W_Upper_Computer）

面向 **Orange Pi Zero 3W / Allwinner A733** 的智能眼镜 **Linux 用户态 C 上位机**。

> `main` 分支软件版本：**0.1.0-m1**。已实现 BLE 扫描、指定眼镜连接、基本控制、接收 Opus、自动分目录保存和生成 WAV。x64/ARM64 自动测试通过；**真实眼镜的 MTU、10 分钟收音与无线稳定性仍待板测**，屏幕 UI 尚未实现。

## 语音中枢文档

M4 实屏联调版和后续 M5–M8 文档维护在 `codex/milestone-builds`。可按以下入口核对当前设计。

- [需求规格与 12 项判定方法](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/blob/codex/milestone-builds/docs/VOICE_HUB_REQUIREMENTS.md)
- [技术设计、模型调研与全志工具链验证](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/blob/codex/milestone-builds/docs/VOICE_HUB_TECHNICAL.md)
- [开发路线与板上验收表](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/blob/codex/milestone-builds/docs/VOICE_HUB_ROADMAP.md)
- [给眼镜固件开发者的 BLE 登记交接](https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer/blob/codex/milestone-builds/docs/BLE_ENROLLMENT_HANDOFF.md)

## 部署与开始

先看 **[部署与更新指南](DEPLOYMENT.md)**，详细操作见 [板端说明](docs/BOARD_SETUP.md)。

M0 用户请先安装本阶段新增依赖，再更新、编译：

```bash
sudo apt update
sudo apt install -y build-essential git pkg-config libdbus-1-dev libopus-dev bluez dbus
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git pull --ff-only
make
make check
./build/smartglass_upper --scan
```

扫描出眼镜后，按部署指南填写地址并使用 --manual 联调。连接本身不自动开始录音；运行中输入 start / stop / auto / standby，回车发送，quit 只退出本机。

## 使用的 C 风格

遵循用户安装的 embedded-linux-c-style：

- C＋Makefile，main → 初始化 → 循环处理 → 退出/清理。
- 轻量 .c/.h、小写下划线、4 空格缩进；**新增/修改语句逐句中文注释**，解释参数、单位、失败处理和资源所有权。
- BlueZ D-Bus C API 负责发现、连接和真实 MTU；libopus 负责解码；pthread 负责有界队列和文件所有者。
- 高速通知只复制入队，写盘和解码在后台线程；控制应答异步等待。
- 不使用 Python、PySide6 或 C++ 应用框架。BlueZ/Opus 是需求所需的官方接口扩展，不冒称为教材原例程。

编写约束见 [AGENTS.md](AGENTS.md)，阅读顺序见 [代码导读](docs/CODE_GUIDE.md)。

## 录音数据

第一包到达后建立：

```text
Recordings/YYYY-MM-DD/YYYYMMDD_HHMMSS_00001/
  audio.packets       # 接收时间和完整有效通知
  audio.wav           # 16kHz / mono / PCM16
  metadata.json       # 状态、帧数、边界原因与不完整标记
```

WAV 正式完成前使用 audio.wav.pending。原始包先写入，解码错误保留原始数据和 pending，不能发布伪正常 WAV。缺包、重复、倒序、坏包处分段；当前按 2 秒收包静默推断边界，不能把一个文件当成一句话。

日期使用板子本地时区，文件名时间是否准确取决于板子校时。M1 尚未实现启动恢复或自动重连，恢复与长期部署在 M2 完善。

## 能力边界与进度

| 阶段 | 状态 |
|---|---|
| M0 基础工程和检查 | 已通过用户板端基础检查 |
| M1 蓝牙、控制、收音、WAV | 软件与自动测试完成，真实眼镜验收待执行 |
| M2 恢复、长期运行、开机运行 | 待开发与板测 |
| M3 1024×600 C 屏幕 UI | 待接屏并确认驱动 |
| M4 转写与逐句说话人分析 | 后续评估 |
| M5 可选 BLE 固件扩展 | 后续确定 |

现有眼镜 BLE 只提供音频、编码和基本控制。CPU/VAD/声纹/SD 完整状态、声纹录入删除及历史 SD 文件下载当前未提供。自动模式需要眼镜已有有效模板，首次测试采用手动模式。

收到控制应答不代表眼镜已保存或切换完成。**quit、Ctrl+C、--seconds 到时以及断开蓝牙都不会额外发送 stop，眼镜 SD 可能继续录音。**

## 文档与验证

- [开发计划](DEVELOPMENT_PLAN.md)
- [M1 实现、资源所有权与限制](docs/M1.md)
- [验证记录](docs/VALIDATION.md)
- [来源与依赖核查](docs/PROVENANCE.md)

M0/M1 基础源码独立编写，不复制上游私有历史或教材源码。录音、转写、声纹和凭据不作为源码提交。协议兼容性参考 [原 Smart-Glass](https://github.com/AuYeung0227/Smart-Glass) 的 main / 42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6。
