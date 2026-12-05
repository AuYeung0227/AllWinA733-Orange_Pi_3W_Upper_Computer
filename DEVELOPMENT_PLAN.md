# 开发计划：AllWinA733（Orange_Pi_3W_Upper_Computer）

最初建档于 2026-12-01，下一阶段需求于 2026-12-05 确认。M4 已有实屏联调版，已完成项目见[板端验证记录](docs/VALIDATION.md)。M5–M8 的需求、选型和逐项验收见[语音中枢开发路线](docs/VOICE_HUB_ROADMAP.md)。

2026-12-05 的上位机已实现 M5–M8 软件。香橙派完成 BLE 真机收包、静音拒绝、分卷、人物库小样本、触屏界面和 CPU/NPU 对照。当前尚需真人成功登记、多人标注与扬声器听感验收，眼镜端 SD 列目录超时另待复验。[最新部署与板测](docs/A733_VOICE_NPU.md)

## 1. 已确定的开发方向

M8 的性能复验采用同一条四人录音，对照七种计算组合。首轮选定声纹投影用 NPU、转写分图用 CPU 的方案。七组用时、峰值内存及切换步骤见[首轮性能对照](docs/A733_INFERENCE_PROFILE.md)。

用户指定采用已安装的 `embedded-linux-c-style` 技能，以正点原子 I.MX6U 教材蒸馏的嵌入式 Linux 用户态 C 风格编写程序。

**主体、通信、存储和 UI 均使用 C；不以 Python/PySide6 作为实现方案。** 原 desktop-app 的 Python 程序只作协议、行为和交互参考。后续算法优先评估 C/C++ 库的 C 接口或独立可执行后端；不擅自引入 Python 运行依赖。

目标保持不变：

1. 无屏幕完成 BLE 连接、控制、音频接收与 WAV 生成。
2. 自动建立录音目录，完善完整性、恢复和部署。
3. 接入 1024×600 屏幕，使用 C 实现本地交互。
4. 后续增加语音切分、转写及逐句说话人分析。
5. 如需完整纯蓝牙管理，再单独扩展眼镜固件。

## 2. 编码结构与习惯

以 [AGENTS.md](AGENTS.md) 作为本仓库后续编写约束。采用：

- `main → 初始化/配置 → 循环处理 → 退出/清理`。
- 小写下划线函数/变量，4 空格缩进；函数左花括号另起一行。
- 按职责划分少量 `.c/.h`，内部 helper 使用 `static`，不用设备对象体系。
- 按用户追加要求，为每条新增/修改 C 语句提供中文注释，解释步骤、参数、数据单位、判断依据和资源动作。
- 原生 `open/read/write/ioctl/mmap/close`，普通文件按实际需要使用 `FILE *`。
- `pthread` 处理必要的并发，`poll` 处理就绪等待，避免空转和休眠轮询。
- 同步状态明确使用 mutex/cond；条件变量等待在 while 中重检条件，不用未同步全局变量传数据。
- 常量在左判断按模块习惯使用，不机械替换所有表达式。
- 系统调用按 errno 报错，pthread 按返回码报错，ALSA 按 snd_strerror 报错。
- 多资源函数允许分级 goto，按实际取得资源的逆序释放。
- 不引入无需求的通用框架、线程池、跨平台层或 FreeRTOS 命名和任务规则。
- 补齐短读写、EINTR、错误分支和生命周期；不复制教材示例中的遗漏。

技能不包含 BlueZ BLE 和 Opus 编码的教材实现。这里按现有需求增加必要的 libdbus-1 和 libopus，依据官方 C API 编写，不冒称属于教材原例程。显示 FreeType、播放 ALSA 和触摸 input_event 使用技能已有模块习惯。

### 2.1 计划的目录

```text
AllWinA733-Orange_Pi_3W_Upper_Computer/
  Makefile
  README.md
  DEVELOPMENT_PLAN.md
  AGENTS.md
  include/
    app.h
    ble.h
    protocol.h
    recording.h
    opus_decode.h
    wav.h
    lcd.h
    touch.h
    playback.h
  src/
    main.c
    ble.c
    protocol.c
    recording.c
    opus_decode.c
    wav.c
    lcd.c
    touch.c
    playback.c
  tests/
  docs/
  build/
```

上表为远期模块规划。M1 已实现 main.c、env_check.c、ble.c、protocol.c、recording.c 及对应头文件、Makefile 和测试。为保持轻量，libopus 解码与 WAV helper 暂内聚于文件所有者 recording.c，不建立只转发调用的额外层。lcd/touch/playback 在 M3 增加。

## 3. 硬件与系统基线

| 项目 | 用户提供的结果 |
|---|---|
| 板卡 | Orange Pi Zero 3W / Allwinner A733 |
| 内存 | 标称 1GB，系统可见约 825MiB，采样时可用约 630MiB |
| 系统 | Armbian 26.11.0-trunk.127 / Ubuntu 26.04 Resolute |
| 镜像 | Armbian_26.11.0-trunk.127_Orangepizero3w_resolute_vendor_6.6.98_minimal.img |
| 架构 / 内核 | aarch64 / 6.6.98-vendor-sun60iw2 |
| glibc | 2.43 |
| 根分区 | 约 15GB，采样时剩余约 7.1GB |
| 蓝牙 | 控制器已开启，支持 central 角色 |
| 屏幕 | 目标 1024×600，尚未连接 |

原先的 Python 3.14.4 是系统观测项，不是本项目依赖。内存与磁盘是一次采样，不代表程序运行后的消耗。最初口述 8GB 卡已按实际根分区结果修正。

按阶段补充：屏幕型号/接口/触摸、眼镜实际固件和声纹模板、实际 BlueZ 版本/协商 MTU、音频输出设备、录音规模及后续语音需求。M1 不要求先接屏幕。

## 4. 首版通信范围

基线为 Smart-Glass main / `42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6`，实际眼镜需联调核对。

- 正常音频是自定义 BLE GATT Notify，不是 A2DP 音频。
- 通知由 16 位小端包号、当前为 0 的分片编号及一个 20ms 单声道 Opus 负载组成。
- 编码特征要求为 21（0x15）；实际 ATT MTU 至少为 166。
- 固件编码输入为 16kHz、16bit、单声道，目标 32kbps 可变码率。
- 控制字节为 0x30 开始、0x31 停止、0x34 自动、0x35 通讯待机。
- 0x33 只作兼容，不作开始入口；不提供未支持的 0x32。
- 写入有响应不代表眼镜已完成保存、排空或进入待机。
- 当前无精确片段起止标记，纯 BLE 按接收静默推断边界。
- BLE 重连不补传眼镜断线期间的 SD 录音。

| 功能 | 首版 |
|---|---|
| 实时接收音频、保存、生成 WAV | 实现 |
| 基本录音控制请求 | 实现 |
| 本地录音、完整性和接收统计 | 实现 |
| 本地录音列表、播放与图形控制 | M3 |
| 眼镜 CPU / VAD / 声纹 / SD 完整状态 | 当前 BLE 协议不提供 |
| 眼镜声纹录入与删除 | 当前仅 USB，不在首版 BLE 范围 |
| 眼镜 SD 历史文件下载 | 未实现，不在首版范围 |
| 语音转写与说话人分析 | M4 独立离线分析 |

首次联调使用手动录音。自动模式需要眼镜已有有效声纹模板；没有模板时，可用现有 USB 工具先录入一次，或待 M5 扩展 BLE 管理。

## 5. 模块职责与数据流程

```mermaid
flowchart LR
    G[眼镜] -->|BLE Opus| B[ble.c / BlueZ D-Bus]
    B --> Q[有界包缓冲]
    Q --> R[recording.c 原始包与片段]
    R --> D[opus_decode.c / libopus]
    D --> W[wav.c / WAV 与元数据]
    U[C 界面] -->|控制请求| B
    B -->|BLE 单字节控制| G
    W --> U
    W -. 后续 .-> A[独立语音处理后端]
    A -. 结果 .-> U
```

- main.c：解析参数、配置资源、启动必要线程，处理正常退出并回收。
- ble.c：BlueZ 设备发现、连接、服务/特征校验、音频订阅、控制请求和连接生命周期。
- protocol.c：解析包结构和包号回绕，识别缺口/重复/倒序。
- recording.c：独占录音文件和片段状态，管理目录、检查点、元数据及恢复。
- opus_decode.c：按片段顺序解码，保持同一片段的解码状态，失败保留原始数据。
- wav.c：明确编码 RIFF/PCM 字段、记录样本数量、修正长度并完成文件；不依赖 C 结构体填充恰好匹配文件格式。
- lcd.c / touch.c：M3 的显示和输入；playback.c 按 ALSA 路线实现播放。

M1 当前采用主线程处理蓝牙/异步控制，唯一后台线程完成文件写入与逐包解码；512 项有界队列用 mutex/cond 同步，不持锁进行写盘或解码。不增加线程池或通用事件总线。资源所有权见 docs/M1.md。

接收处理只做有界复制和投递，不在高频通知路径写盘、解码或推理。队列满要报告不完整，不无限分配内存。无屏幕模式必须可独立编译运行。

## 6. BLE C 实现路线

使用系统 BlueZ，通过 libdbus-1 的 C API 访问 Adapter、Device 和 GATT 特征接口。

- 设备扫描与连接依赖 BlueZ，不能把原 Python/Bleak 私有 MTU 获取代码直接搬到 C。
- 根据板端 BlueZ 能力选择可验证的 MTU 获取流程，核对远端特征属性以及 AcquireNotify 的 fd/MTU 返回流程。
- 获取 MTU 与订阅方式统一设计，避免 StartNotify 与 AcquireNotify 争用通知所有权。
- 不能把仅服务端可用的选项当成客户端协商结果。
- 不硬编码虚假 MTU，不跳过编码、包长和包号校验。
- 客户端回调或 fd 读取按官方 API 检查返回值，明确释放 D-Bus 消息、连接及取得的 fd。
- 当前不自动重连；重新运行连接时重新校验服务，跨连接录音分开保存。
- 重连不自动重放 start/stop/auto/standby 等有副作用的命令。
- 自动连接只针对明确选定设备，不在多个同名眼镜间任意选择。
- 不将“连接成功”显示成“正在录音”。

D-Bus 错误按其错误结构处理，不能统一使用 perror(errno)。必要协议回调允许存在，但不为此建立通用回调框架。

## 7. 录音、Opus 和 WAV

默认目标目录结构：

```text
Recordings/
  YYYY-MM-DD/
    YYYYMMDD_HHMMSS_001/
      audio.packets
      audio.wav
      metadata.json
      transcript.json    # 后续可选
      speakers.json      # 后续可选
```

首版用 libopus C API 将保留的 Opus 包直接解码为 PCM 并写 WAV，替代 Python/FFmpeg 转换链。原始包始终保留；标准 Ogg .opus 容器作为后续可选导出功能，不把裸 Opus 包误命名为标准 .opus 文件。

- 第一包到达即创建目录，不等待 USB 日志或人工保存。
- 文件名取香橙派第一包接收时刻，记录时区、校时状态与时间来源。
- 用后缀防止同秒及重启覆盖，不将设备开机时长当作真实日期。
- 元数据包含包序范围、接收时间、帧数、时长、边界依据、转换状态与异常。
- 初始按连续 2 秒无新包结束接收片段，阈值集中配置并联调。
- 静默阈值是传输边界，不是逐句边界；网络停顿可能导致额外分段。
- 缺包处分段标记，拒绝重复/倒序包；不补静音、PLC 或 FEC 伪装为完整音频。
- 不跨连接拼接，不承诺与眼镜 SD 文件逐个对应。
- 每段独立初始化解码器，段内连续解码，核对 20ms 对应的样本数量。
- 输出 WAV 为 16kHz、单声道、PCM16；先写临时文件，格式和长度校验后再发布可用状态。
- 系统 I/O、Opus 返回值与文件格式错误分别处理。
- 检查点初始目标为每秒一次；不能宣称突然断电最多只损失 1 秒。
- 恢复只能使用已落盘且可验证的连续前缀，保留失败源文件和恢复标记。
- 流式解码使用 receiving、ready、error。M2 可以在用户服务启动前恢复已校验的 PCM 前缀，输出 `audio.recovered.wav` 并留存全部源文件。
- 磁盘不足明确报告并停止新增本地写入，不自动删除旧录音，不将本地保存失败当成眼镜停止。
- WAV 数据约 115.2 MB/小时，原始包、日志、恢复副本和模型权重另计。小容量分区默认保留 256 MiB，可按实际可用空间调整 `--min-free-mib`。
- M2 已设置长期录音的换卷阈值。默认按每卷 30 分钟有效音频计，允许通过 `--segment-seconds` 配置。

## 8. 屏幕、触摸与播放

### 8.1 显示路线

按技能优先采用 FrameBuffer，读取实际参数后通过 ioctl/mmap 绘制；中文字体使用 FreeType，界面按页组织，只重绘发生变化的区域。

- 不假设存在 /dev/fb0，也不硬编码 RGB565、stride 或显存大小。
- 查询分辨率、bits_per_pixel、line_length、颜色位域与可映射范围。
- 对偏移、像素和绘制范围做边界检查，映射失败或参数不支持明确报错。
- 若系统仅有 DRM/KMS 或厂商显示接口，先确认可行路径，再记录必要适配，不能将它冒称为 FrameBuffer 教材示例。
- Armbian 板卡配置的桌面限制不等于当前构建必然不能显示，最终由屏幕和驱动实测决定。
- 首版不默认引入 Qt、GTK、LVGL 或新的图形框架；不以复用原 UI 为由引入 Python/C++。

### 8.2 输入与界面

触摸优先读取 Linux input_event，按实际设备能力处理单点/多点、坐标范围和 SYN_REPORT，按屏幕方向映射，不硬编码 event 编号。输入设备尚未确定时先保留命令行控制。

| 页面 | 内容 |
|---|---|
| 连接与控制 | 扫描、选择目标、连接和录音控制请求 |
| 录音记录 | 接收进度、转换状态、时长、完整性和详情 |
| 设置与诊断 | 保存目录、磁盘余量、连接策略和日志 |
| 语音分析 | M4 独立程序输出时间段、文本和说话人 JSON |

原 UI 作为操作语义参考，C 界面重新实现，不承诺像素级复刻。目标为 1024×600、主要操作可触达，触摸按钮尺寸在接屏后确认。

“命令已提交”与“眼镜已完成”分开；没有 BLE 来源的 CPU/VAD/声纹/SD 保持未知或不展示。无包只表示等待音频，不自动解释为眼镜待机。

播放使用 ALSA C 接口。面板读取归档的 16 kHz 单声道 WAV，逐块插值为 48 kHz 并复制到左右声道，适配实测 HDMI 屏。输出设备拒绝此格式时尝试原始格式。播放进程处理短写、欠载和关闭，独立于蓝牙接收。

M3 先通过 `--scan` 取得地址，再用面板的 `--eye` 指定连接目标。面板使用私有伪终端启动现有 C 接收程序，沿用 `start`、`stop` 和接收端的权限处理。固定的 `--events` 状态用于显示握手、写入应答与已接收通知。选择完整 WAV 后，独立播放进程负责 ALSA，面板继续处理触摸和接收状态。

## 9. 开发与构建方式

默认工作流：

1. Windows 编辑 C 源码。
2. MobaXterm SFTP 上传，或香橙派通过 Git 更新。
3. 香橙派安装 GCC、Make、pkg-config 与当前阶段必要开发库。
4. 在板端 make 编译，产生 ARM64 可执行文件后运行。
5. 后台稳定后再接屏幕做 M3 验收。

计划使用轻量 Makefile，区分纯后台目标和启用屏幕/播放的目标；基础编译打开 -Wall/-Wextra 等检查。必要依赖是 libdbus-1 和 libopus，FreeType/ALSA 随 M3 引入。不要求 Python 虚拟环境，不使用 PyInstaller。

git pull 只更新源码，不会自动编译、安装依赖或重启。每次升级需完成构建和必要验证后受控重启，保留原录音。

前期不要求 Ubuntu 虚拟机，也不要求 Windows 上交叉编译。后续需要工具链时再提供 ARM64 交叉编译配置，不能把 x86_64 虚拟机上通过等同于板测通过。

M1 已提供 Makefile，运行依赖为 libdbus-1/libopus，--check 仍只读查询。升级时安装 pkg-config、libdbus-1-dev、libopus-dev 和 BlueZ/dbus 软件包，再 pull、make、make check。操作见 DEPLOYMENT.md，逐句注释与代码阅读顺序见 docs/CODE_GUIDE.md。

## 10. 后续语音处理

WAV 完成 → 持久化待处理记录 → 语音切分 → 转写/说话人分析 → 结果文件 → UI。

- 先录完一段再处理，测清资源和质量后再评估实时显示。
- 本项目业务和交互仍使用 C；模型后端优先选提供 C API 的库，或受控启动的独立程序。
- 模型引擎内部可能使用 C++，这不要求用户用 C++ 编写本项目；其依赖、许可和资源消耗另行核查。
- 不默认加入 Python、云上传或多模型并发。
- 记录 RTF（处理耗时/音频时长）、峰值内存、温度及对收音的影响。
- 区分已登记人员识别、说话人验证、陌生人聚类/分离。
- 逐句标签需要时间对齐；多人交替和重叠说话单独评估。
- 眼镜声纹授权不等同于逐句说话人标签，不能还原未录到的音频。
- 保留本机或用户后续明确选择的其他后端接口；不擅自引入额外语言或服务。
- 1GB 能否达到实时与准确率目标必须实测；NPU/GPU 可用性取决于模型、驱动与工具链。

## 11. 里程碑与验收

M5 起的实现、板测数据与未验项目在[语音中枢运行说明](docs/VOICE_HUB_RUN.md)和[验收表](docs/VOICE_HUB_ROADMAP.md)逐项记录。

下列勾选项按实际证据更新；未勾选项仍为计划门槛，不表示已经通过板测。

### M0：规划

- [x] 核对用户提供的板型和环境。
- [x] 明确纯 BLE 能力与状态边界。
- [x] 按用户技能改为嵌入式 Linux 用户态 C 路线。
- [x] 在 README、开发计划和 AGENTS 中记录语言与风格。
- [x] 完成 M0 范围来源核查：基础源码独立编写，上游根目录未见项目级 LICENSE，源码复用暂不准入，详见 docs/PROVENANCE.md。
- [x] 提供 C 基础入口、只读环境检查、Makefile 和 CLI 行为测试。
- [x] 完成严格警告下的 Linux ARM64 交叉编译。
- [x] 原生 Linux CLI、ASan/UBSan 与 ARM64 QEMU 行为测试全部通过，见 docs/VALIDATION.md。
- [x] 用户提供真实香橙派终端截图：编译成功、make check 的 11 项 CLI 用例通过、--check 完成；详见 docs/VALIDATION.md，BLE/屏幕不在此次验收范围。

M0 是可交付基础工程，不包含扫描、连接、录音或屏幕功能。CI 与硬件证据分别记录于 docs/VALIDATION.md。

### M1：C 无屏幕接收

已交付 Makefile、C 命令行入口、BlueZ 通信、包检查、原始包保存、libopus 解码和 WAV。真实眼镜验收未完成。

- [x] 新增/修改语句逐句中文注释，约束写入 AGENTS.md。
- [x] x64 与 ARM64 原生构建、17 项 CLI、协议/WAV 分段和 9 个隔离 BlueZ 场景通过。
- [x] 两种架构上的 ASan/UBSan 通过，实际源码基线与证据见 docs/VALIDATION.md。
- [x] 适配 OMI 加密固件的握手与显式采集许可，目标板上的隔离 BlueZ 测试通过。

- [ ] 实际板子编译通过，扫描并连接眼镜，验证 codec 与实际 MTU >= 166。
- [ ] 手动录音 10 分钟，停止后得到可播放、格式及样本数匹配实际接收帧的 WAV。
- [ ] 有有效模板时验证自动模式。
- [ ] 测试断线、回绕、重复/倒序/缺包、损坏包和有界队列溢出。
- [ ] 无屏幕、无 USB 状态通道时仍可独立运行。
- [ ] 记录实际完整性，不将没有包号缺口当作全链路零丢失证明。

### M2：归档与部署

- [x] 长录按帧数换卷，板端模拟 130 帧连续接收，验证 50、50、30 帧分卷和断线标记。
- [ ] 持续收音 1 小时，记录内存、CPU、温度、空间增长及转换积压。
- [x] 增加中断前缀恢复和校验，测试用临时目录模拟进程中断。
- [x] 增加低空间防护和故障注入测试，不填满系统盘。
- [x] 提供可选用户服务，预先恢复并有限重试连接。
- [ ] 重启不覆盖旧录音、不重放录音命令。
- [ ] 日志轮转、长录音换卷和资源释放验证通过。

### M3：C 图形界面

- [x] 板端 ARM64 编译通过。当前镜像可读 DRM/KMS 的 HDMI 连接状态和模式，未接屏时显示 `disconnected`。FrameBuffer 绘图通过板上模拟显存测试。
- [x] 中文录音列表和 1024×600 预览通过板端编译及自动测试。已覆盖 WAV 筛选、空列表、模拟单点触摸和多点设备第一槽输入。
- [x] 面板连接、开始/停止录音控制及 ALSA 播放入口已实现，配对与采集授权均需显式选择。
- [ ] 实际显示节点、映射、像素格式和 1024×600 输出验证通过。
- [ ] 触摸或其他实际输入设备可完成主要操作。
- [ ] 中文显示、列表和日志刷新不会阻塞接收。
- [ ] ALSA 播放与接收并行验证。
- [ ] 不误报无法取得的眼镜状态。
- [ ] 显示模块初始化失败时仍保留可用的无屏幕入口。

### M4：语音处理原型

- [x] 独立 C 程序在目标板完成静音、普通话和四人公开样例推理。测得耗时和 RSS，见分析说明。
- [x] 可选模型单独放置，基础编译和模拟测试无需部署权重。
- [ ] 明确语言、人数、指标、允许延迟和离线要求。
- [ ] 测试短句、长句、噪声、未知说话人和重叠说话。
- [ ] 报告 RTF、峰值内存及对收音的影响。
- [ ] 确认 C 调用边界和依赖许可，未达目标时不发布性能承诺。

### M5–M8 语音中枢

M5 用 BLE 实现 20 秒同段登记与归档。M6 建立香橙派人物声纹库。M7 实现录音自动排队和逐句对话。M8 分别验证声纹和转写在 A733 NPU 上的实际执行与精度。眼镜固件由独立开发者实现，上位机负责触屏、接收、归档和分析。详见[需求规格](docs/VOICE_HUB_REQUIREMENTS.md)、[技术设计](docs/VOICE_HUB_TECHNICAL.md)、[分阶段路线与用例](docs/VOICE_HUB_ROADMAP.md)及[眼镜固件交接](docs/BLE_ENROLLMENT_HANDOFF.md)。

## 12. 来源、公开范围与验证

- 初始公开内容为新编写文档；不导入上游私有历史或未经许可源码。
- 后续复用记录来源、版本、修改范围和依赖许可，不擅自添加覆盖上游代码的许可证。
- 不提交录音、转写、声纹向量、设备地址、凭据、个人目录和原始诊断日志。
- 测试优先使用合成音频及匿名协议样例。
- 文档修改检查链接、术语和状态一致性；C 实现后运行实际构建及必要行为测试。
- 编译警告、短读写、线程错误码、库错误码、句柄和映射的退出路径均需检查。
- 主机测试、用户系统信息和实际板端验收分开记录；创建仓库不代表已部署或烧录。
- 技能是编码习惯来源，BlueZ/Opus 等新增接口引用官方文档，不编造教材出处。

## 13. 参考

- [Smart-Glass](https://github.com/AuYeung0227/Smart-Glass)，协议分析基线 main / 42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6。
- [Armbian Zero 3W](https://armbian.com/boards/orangepizero3w)
- [Armbian 板卡配置](https://github.com/armbian/build/blob/main/config/boards/orangepizero3w.conf)
- [BlueZ GATT API](https://bluez.readthedocs.io/en/latest/gatt-api/)
- [D-Bus C API](https://dbus.freedesktop.org/doc/api/html/index.html)
- [Opus Decoder C API](https://opus-codec.org/docs/opus_api-1.5/group__opus__decoder.html)
- [Linux FrameBuffer API](https://docs.kernel.org/fb/api.html)
- [Linux Input 文档](https://docs.kernel.org/input/)
- [FreeType](https://freetype.org/freetype2/docs/)
- [ALSA C API](https://www.alsa-project.org/alsa-doc/alsa-lib/)

