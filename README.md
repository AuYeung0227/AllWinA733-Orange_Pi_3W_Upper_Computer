# AllWinA733（Orange_Pi_3W_Upper_Computer）

面向 **Orange Pi Zero 3W / Allwinner A733** 的智能眼镜 **嵌入式 Linux 用户态 C 上位机**。

通过 BLE 蓝牙接收眼镜音频并发送控制请求，自动创建录音目录与生成 WAV；随后接入 1024×600 屏幕，并为语音转文字、逐句说话人分析预留接口。

> 当前版本：**0.0.1-m0**。已提供可编译的 C 基础工程、帮助/版本命令和只读环境检查。尚未实现蓝牙扫描、连接、收音与屏幕 UI，尚未完成真实板端验收。

## 开发语言与风格

按用户明确指定的 `embedded-linux-c-style` 技能组织代码，采用正点原子 I.MX6U 教材蒸馏的 Linux/POSIX 过程式 C 风格。

- 主体与 UI 使用 C，以轻量 `.c/.h` 模块组织，不采用 Python、PySide6 或 C++ 框架。
- 入口采用 `main → 初始化/配置 → 循环处理 → 退出/清理`。
- 函数与变量小写下划线，4 空格缩进，中文注释；按接口处理返回值与释放资源。
- 使用原生文件 I/O、pthread 和 poll；避免通用设备对象、线程池、回调总线与跨平台封装。
- BLE 使用 BlueZ D-Bus C 接口；解码使用 libopus；播放按需使用 ALSA。
- 显示优先 FrameBuffer＋FreeType，触摸使用 Linux input_event；必须先验证板端驱动。
- 蓝牙与 Opus 不属于该技能已有教材章节，按对应官方 C API 实现并记录必要依赖。

编写要求见 [AGENTS.md](AGENTS.md)，完整开发路线与验收见 [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md)。

## 开发阶段

| 阶段 | 目标 | 当前状态 |
|---|---|---|
| M0 | 环境与协议梳理、许可核查、C 基础工程和只读检查 | 代码已实现，板端验收待执行 |
| M1 | C 命令行接收：扫描、连接、控制、保存和生成 WAV | 待开发与板测 |
| M2 | 自动归档、异常恢复与开机运行 | 待开发与板测 |
| M3 | 1024×600 C 图形界面、录音列表和播放 | 待显示驱动确认 |
| M4 | 语音切分、转写与说话人分析 | 后续性能评估 |
| M5 | 可选：眼镜 BLE 状态和声纹管理协议扩展 | 后续确定范围 |

## 目标环境与开发方式

- Orange Pi Zero 3W / A733，标称 1GB RAM。
- Armbian 26.11.0-trunk.127 resolute / Ubuntu 26.04，aarch64。
- 内核 6.6.98-vendor-sun60iw2，glibc 2.43。
- 用户报告根分区约 15GB、采样时可用约 7.1GB；实际资源以运行时检查为准。
- 蓝牙控制器已开启并报告 central 角色，实际连接和吞吐尚待测试。
- 屏幕目标 1024×600，暂未连接。

Windows 编写 C 源码 → MobaXterm SSH/SFTP 或板端 Git 更新 → 香橙派安装 GCC、Make 与必要开发库 → 在板端编译 → 运行 ARM64 可执行程序。前期不要求 Ubuntu 虚拟机或交叉编译。

`git pull` 只更新源码；之后需要执行构建并启动程序。M0 仅需要 GCC/Make 和系统 C 库，不需要 Python、libdbus 或 libopus；蓝牙和解码依赖在 M1 再加入。

## 在香橙派上开始

以下命令在 **MobaXterm 连接板子后的 SSH 终端**运行。

首次准备：

```bash
sudo apt update
sudo apt install -y git build-essential
git clone https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer.git
cd AllWinA733-Orange_Pi_3W_Upper_Computer
make
make check
./build/smartglass_upper --check
```

已经下载过项目后：

```bash
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git pull --ff-only
make
make check
./build/smartglass_upper --check
```

clone 到其他位置时请相应调整 cd 路径。上一条命令失败时先处理错误，再继续后续步骤；自己修改过的源码先提交或备份，不用强制覆盖来解决 pull 冲突。

`--check` 默认检查当前目录，也支持 `--check --storage-path=/已有目录`。退出码 0 只表示基础查询完成，1 表示系统/存储查询失败，2 表示参数错误；不表示 BLE 或录音通过。检查程序不创建录音目录，也不扫描或连接眼镜。

详见 [板端操作说明](docs/BOARD_SETUP.md)、[M0 实现说明](docs/M0.md)、[验证记录](docs/VALIDATION.md)和[来源核查](docs/PROVENANCE.md)。

## 首版能力边界

- 日常连接使用 BLE，不依赖 USB 状态通道。
- 支持手动开始、停止、恢复自动和通讯待机的控制请求。
- 接收的是实时 Opus 音频包，由 C 程序保存原始包并解码生成 WAV。
- 原 Python 上位机仅作为协议、文件行为和交互参考。
- 当前 BLE 没有完整 CPU、VAD、声纹匹配和 SD 状态，也没有声纹模板管理或历史文件下载。
- 自动声纹触发依赖眼镜已有有效模板，首次联调使用手动录音。
- 没有精确片段起止标记时按收包间隔推断边界，不把接收片段当作一句话。

## 来源与数据

M0 基础源码独立编写，不复制原上位机或教材源码。已核查上游根目录未见项目级 LICENSE；不将子依赖许可视为整个项目许可，源码复用暂不准入。后续复用前另行核查，不导入私有历史、凭据或录音。公开测试优先使用合成音频。

## 参考

- [原 Smart-Glass 项目](https://github.com/AuYeung0227/Smart-Glass)：协议分析基线为 main / `42c9080a8c4ccf6db3defdbb4e4b4b8f4c5b37b6`。
- [Armbian Zero 3W](https://armbian.com/boards/orangepizero3w)
- [BlueZ GATT API](https://bluez.readthedocs.io/en/latest/gatt-api/)
- [D-Bus C API](https://dbus.freedesktop.org/doc/api/html/index.html)
- [Opus C API](https://opus-codec.org/docs/opus_api-1.5/group__opus__decoder.html)
- [Linux FrameBuffer API](https://docs.kernel.org/fb/api.html)
