# AllWinA733（Orange_Pi_3W_Upper_Computer）

面向 **Orange Pi Zero 3W / Allwinner A733** 的智能眼镜 **Linux 用户态 C 上位机**。

> **当前板测版本为 M8。** 香橙派通过 BLE 接收眼镜音频，在本机做人物比对和普通话转写，触屏支持查看对话和逐句回听。中文 ReDimNet2-B6 和 SenseVoice-Small 都已在 A733 上运行部分训练层。真人双端登记与当前眼镜 SD 故障的验收状态见[板端运行记录](doc/VOICE_HUB_RUN.md)。

从代码入手可以先看[分层目录、阅读顺序与取舍](doc/CODE_GUIDE.md)。屏幕点击后的回听由 [ALSA 播放后端](spa/plugins/alsa/screen_playback.c)执行。

## 下一阶段 · 跟着智能眼镜做端侧长期记忆

**S1 进行中 · [Day 1 推理记录](doc/EDGE_MEMORY_RESULTS.md#day-1)**　Q4_K_M 单次推理正常完成，Prefill 为 49.50 tokens/s，Decode 为 21.54 tokens/s，合计用时 4.376 秒（不含初始化）。下一步复测离线问答和 1 GB 内存余量。S1–S8 预计约 14 个学习日。

**先独立验证 Qwen，再统一适配上位机。** S1–S6 保持原 Linux 上位机程序、服务配置和启动流程不变，在没有收音、ASR 和声纹分析的独立时段测试。Qwen 部署与测试通过后，S7 才把[问答优先、分时运行](doc/EDGE_MEMORY_PLAN.md#qwen-first)接入上位机。问答期间不接收新音频，模型退出后再处理积压。重新录音需主动开始。1 GB 是否够用看[板端实测](doc/EDGE_MEMORY_TESTS.md#t1)。

教学以动手示范为主。每次只走一小步，先解释为什么做、它在录音到问答的哪一环，再演示操作。你读实际输出、独立改一个变量，我们一起判断结果。卡住就先定位原因，通过本阶段验收再继续。

| 学习顺序 | 要亲手验证的问题 |
| --- | --- |
| P0 · [S1–S3 部署、测量与服务](doc/EDGE_MEMORY_PLAN.md#s1) | 1 GB 板能否离线运行 Qwen3-0.6B，哪组参数给录音留得下空间，C 程序怎样收到第一段中文？ |
| P1 · [S4–S5 记忆与关键词检索](doc/EDGE_MEMORY_PLAN.md#s4) | 先用模拟文本，重启后还能否找回证据，没记录时能否明确说不知道？ |
| P2 · [S6–S7 语义检索与眼镜接入](doc/EDGE_MEMORY_PLAN.md#s6) | 换个说法能否找到同一件事，怎样复用已完成的转写，问答结束后能否恢复积压任务并回听原句？ |
| P3 · [S8 CPU/NPU 对照](doc/EDGE_MEMORY_PLAN.md#s8) | 计入模型切换和数据搬运后，新增 NPU 路线是否值得保留？ |

[八阶段教学路线](doc/EDGE_MEMORY_PLAN.md) · [测试用例、异常处理与实验记录表](doc/EDGE_MEMORY_TESTS.md) · [现有 M8 性能基线](doc/A733_INFERENCE_PROFILE.md)

## 语音中枢

新版增加 BLE 声纹登记、板端 B3/B6 人物识别与录后自动中文对话页。部署、各阶段实测数据和现场待验项见[语音中枢运行说明](doc/VOICE_HUB_RUN.md)。

| 查阅内容 | 文档 |
| --- | --- |
| 20 秒双端声纹登记、人物编号、录后逐句对话的需求与判定 | [需求规格](doc/VOICE_HUB_REQUIREMENTS.md) |
| 板上存储与内存、模型选型、CPU 和 A733 NPU 验证 | [技术设计](doc/VOICE_HUB_TECHNICAL.md) |
| M5–M8 开发顺序、板测用例和版本核对 | [开发路线](doc/VOICE_HUB_ROADMAP.md) |
| 两个模型的实际 CPU/NPU 分工、构建、安装与资源实测 | [A733 模型部署](doc/A733_VOICE_NPU.md) |
| 在 Ubuntu 从训练权重开始，练习全志整网量化、B6 声纹投影以及换成自己的模型 | [全志 ACUITY 量化与格式转换实操](doc/B6_ACUITY_TUTORIAL.md) |
| 登记、人物比对和转写分别切回 CPU 的板测方法与耗时 | [分阶段性能对照](doc/A733_INFERENCE_PROFILE.md) |
| 交给眼镜固件开发者的 BLE 接口及交付要求 | [固件交接](doc/BLE_ENROLLMENT_HANDOFF.md) |

## 部署与开始

先看 **[部署与更新指南](DEPLOYMENT.md)**，详细操作见 [板端说明](doc/BOARD_SETUP.md)。

M0 用户请先安装本阶段新增依赖，再更新、编译：

```bash
sudo apt update
sudo apt install -y build-essential git pkg-config libdbus-1-dev libopus-dev bluez dbus libsqlite3-dev
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git pull --ff-only
make
make check
./build/smartglass_upper --scan
```

扫描出眼镜后，按部署指南填写地址并使用 --manual 联调。连接本身不自动开始录音；运行中输入 start / stop / auto / standby，回车发送，quit 只退出本机。

使用 OMI `9d9ed5e` 固件时，先按部署指南核对单一绑定所有者和采集许可。上位机提供 `--pair` 与 `--capture=on|off`，以眼镜确认的授权状态为准。

## 使用的 C 风格

遵循用户安装的 embedded-linux-c-style：

- C＋Makefile，main → 初始化 → 循环处理 → 退出/清理。
- 轻量 .c/.h、小写下划线、4 空格缩进；**新增/修改语句逐句中文注释**，解释参数、单位、失败处理和资源所有权。
- BlueZ D-Bus C API 负责发现、连接和真实 MTU；libopus 负责解码；pthread 负责有界队列和文件所有者。
- 高速通知只复制入队，写盘和解码在后台线程；控制应答异步等待。
- 不使用 Python、PySide6 或 C++ 应用框架。BlueZ/Opus 是需求所需的官方接口扩展，不冒称为教材原例程。

编写约束见 [AGENTS.md](AGENTS.md)，阅读顺序见 [代码导读](doc/CODE_GUIDE.md)。

## 录音数据

第一包到达后建立：

```text
Recordings/YYYY-MM-DD/YYYYMMDD_HHMMSS_00001/
  audio.packets       # 接收时间和完整有效通知
  audio.wav           # 16kHz / mono / PCM16
  metadata.json       # 状态、帧数、边界原因与不完整标记
```

WAV 正式完成前使用 audio.wav.pending。原始包先写入，解码错误保留原始数据和 pending，不能发布伪正常 WAV。缺包、重复、倒序、坏包处分段；当前按 2 秒收包静默推断边界，不能把一个文件当成一句话。

连续接收默认每 30 分钟有效音频换卷。可用 `--segment-seconds` 调整上限。正常换卷在 `metadata.json` 中记录 `segment_limit`，每卷各有 WAV、原始包和元数据。

日期使用板子本地时区，文件名时间取决于板子校时。中断片段可以用 `--recover` 恢复经过检查点验证的 PCM 前缀。可选择启用用户服务，使用既有配对连接接收。 [M2 归档与部署](doc/M2.md)

接收和恢复默认给录音分区保留 256 MiB，可用 `--min-free-mib` 调整。WAV 每小时约 115.2 MB，原始包、日志、恢复副本和模型权重另计。

## 能力边界与进度

| 阶段 | 状态 |
|---|---|
| M0 基础工程和检查 | 已通过用户板端基础检查 |
| M1 蓝牙、控制、收音、WAV | 新眼镜固件已在真机通过加密、开始、停止、撤权，连续收取并分卷保存 |
| M2 恢复、长期运行、开机运行 | 换卷、检查点恢复、空间保护及可选用户服务已实现，真实断电与开机过程待验收 |
| M3 1024×600 C 屏幕 UI | 已在实体屏上验证中文面板、触摸点播以及从 HDMI 屏扬声器听到原有眼镜录音。点播优先使用 48 kHz 双声道。 |
| M4 语音转写与说话人分析 | 板端已跑通本地模型，输出带时间轴的 JSON。识别质量待实际录音验收 |
| M5 双端声纹登记 | 眼镜和香橙派核对 20 秒及 1000 包，真人有效登记待验 |
| M6 板上人物识别 | B3/B6 均已板测，默认采用 B6 中文权重 |
| M7 录后对话 | 自动队列、分人、重叠标记、中文转写与逐句回听已部署 |
| M8 A733 推理 | 当前方案由 NPU 执行声纹投影，CPU 在香橙派上分开执行量化的转写编码器和整句词表。首轮四人录音 55.99 秒、峰值 424.8 MiB。 |

当前交接固件提供实时音频、编码、加密管理、四槽声纹登记与 SD 文件协议。当前眼镜在 SD 列目录阶段返回卡 I/O 超时。实时收音和声纹登记可独立运行。

收到控制应答不代表眼镜已保存或切换完成。**quit、Ctrl+C、--seconds 到时以及断开蓝牙都不会额外发送 stop，眼镜 SD 可能继续录音。**

## 文档与验证

- [开发计划](DEVELOPMENT_PLAN.md)
- [阶段版本和验收记录](doc/MILESTONES.md)
- [香橙派统一验收](doc/ACCEPTANCE.md)
- [离线语音分析](doc/ANALYSIS.md)
- [M1 实现、资源所有权与限制](doc/M1.md)
- [验证记录](doc/VALIDATION.md)
- [来源与依赖核查](doc/PROVENANCE.md)

M0/M1 基础源码独立编写，不复制上游私有历史或教材源码。录音、转写、声纹和凭据不作为源码提交。协议兼容性参考 [原 Smart-Glass](https://github.com/AuYeung0227/Smart-Glass) 的 main / 42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6。

