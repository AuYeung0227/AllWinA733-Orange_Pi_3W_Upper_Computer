# 部署与更新指南

当前 M8 版可直接从 `main` 更新。首次搭建请先按本文安装接收和图形界面，再按[语音后台运行说明](doc/VOICE_HUB_RUN.md)安装模型，最后按[A733 混合推理部署](doc/A733_VOICE_NPU.md)启用 NPU。每阶段的固定分支见[版本表](doc/MILESTONES.md)。

目标：Orange Pi Zero 3W，Armbian / Ubuntu / Debian，板端编译 C。

**以下命令在 MobaXterm 连接板子后的 SSH 终端执行。** M1 不需要屏幕；真实收音时需要眼镜开机并能被蓝牙发现。

## 1. 首次部署

```bash
sudo apt update
sudo apt install -y git build-essential pkg-config libdbus-1-dev libopus-dev bluez dbus libsqlite3-dev
cd ~
git clone https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer.git
cd AllWinA733-Orange_Pi_3W_Upper_Computer
make
make check
./build/smartglass_upper --version
./build/smartglass_upper --scan
```

安装软件包用 sudo；编译与运行先使用普通用户。任一步失败先处理，再继续下一步。

## 2. 已有 M0：更新到 M1

M1 新增 C 开发库，不能只 pull 而不安装依赖：

```bash
sudo apt update
sudo apt install -y pkg-config libdbus-1-dev libopus-dev bluez dbus libsqlite3-dev
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git status --short
git pull --ff-only
make
make check
./build/smartglass_upper --scan
```

以后仍按 git pull --ff-only → make → make check → 运行的顺序。若有自己的源码修改先提交或备份，不强制覆盖。

### 分层版本的构建

板上原有的 `git pull --ff-only`、`make`、`make screen` 和服务路径可继续使用。输出仍在 `build/`。初学者可以从一个只读示例练习读取 WAV 头。

```bash
make examples
./build/wav_info /实际路径/录音.wav
```

如果想用 Meson 浏览目标或运行测试，可单独选择以下入口。带屏幕的构建先按第 6 节安装图形、声音及字体依赖。

```bash
sudo apt install meson ninja-build
meson setup build/meson --buildtype=release -Db_ndebug=false -Dscreen=enabled -Dexamples=true
meson compile -C build/meson -j2
meson test -C build/meson --num-processes 2 --print-errorlogs
./build/meson/smartglass_upper --version
```

纯接收与登记可用 `-Dscreen=disabled -Dtests=false`。启用三个分析入口时，先按[分析部署说明](doc/ANALYSIS.md)准备依赖，通过 `-Dsherpa_dir=/绝对路径` 与 `-Dort_include_dir=/包含onnxruntime_c_api.h的目录` 指定 SDK。单独构建 VIPLite 库可设置 `-Dvip_dir=/包含inc和厂商库的目录`。用 `meson configure build/meson` 查看当前选项。已有服务依照原配置运行 `build/` 内的程序，Meson 产物在独立的 `build/meson/` 内。

## 3. 连接并测试录音

扫描默认十秒，会显示候选名称及地址，可能含缓存。先退出 Windows 上位机、nRF Connect 等占用同一眼镜的客户端。

**把下面引号中的文字替换成扫描到的眼镜地址，再运行：**

```bash
GLASS_ADDRESS='替换为扫描到的眼镜地址'
./build/smartglass_upper --connect="$GLASS_ADDRESS" --manual --record-dir=Recordings
```

程序应显示 codec=21 和实际 MTU>=166；不固定为 517。

1. 讲话约十秒。
2. 在同一个终端输入 stop 并回车。
3. 等控制应答，并等待无新包约两秒，出现片段保存信息。
4. 输入 quit 回车退出本机接收。
5. 在 MobaXterm 左侧 SFTP 中查看项目的 Recordings 日期目录。

不加 --manual 时只连接和订阅，不主动发送 start。自动模式需眼镜已录好声纹模板。Ctrl+C/quit/时限结束仅关闭本机，不保证停止眼镜录音。

### OMI 加密固件

`9d9ed5e` 固件要求 BLE 配对和加密握手。眼镜只保留一个绑定所有者。其他客户端断开后，如果眼镜仍绑定那台设备，需要由原客户端解除眼镜绑定，才能把所有权转给香橙派。切换前确保原客户端已结束录音和文件同步。

先运行 `--scan` 并将 `GLASS_ADDRESS` 设为扫描地址。首次在香橙派建立绑定时使用 `--pair`。已有绑定可省略该参数。BlueZ 若报告需要 Agent，在另一个终端启动 `bluetoothctl`，运行 `agent NoInputNoOutput` 和 `default-agent`，保留该终端再重新请求配对。

```bash
./build/smartglass_upper --connect="$GLASS_ADDRESS" --pair --capture=on --manual --record-dir=Recordings
```

省略 `--capture` 时程序读取眼镜的许可状态。`--capture=on` 显式开启眼镜的采集许可，之后 `--manual` 才请求开始手动录音。退出前先输入 `stop`，等录音片段保存，再输入 `quit`。

要撤回眼镜的采集许可，退出当前接收程序后执行：

```bash
./build/smartglass_upper --connect="$GLASS_ADDRESS" --capture=off
```

看到许可关闭以及阶段 3，表示眼镜已确认撤回。旧版固件沿用前面的普通连接命令。

## 4. 常用参数和命令

| 内容 | 作用 |
|---|---|
| --check | 保留 M0 只读环境检查 |
| --scan --seconds=10 | 限时扫描，不自动选设备 |
| --connect=地址 | 连接指定眼镜，等待音频 |
| --manual | 音频就绪后明确请求一次手动开始 |
| --record-dir=目录 | 指定保存根目录 |
| --adapter=hci0 | 指定控制器 |
| --seconds=30 | 本地连接接收三十秒后退出，不发送 stop |
| --segment-seconds=1800 | 每卷最多包含 30 分钟有效音频。换卷后继续接收 |
| --min-free-mib=256 | 接收和恢复时给录音分区保留的 MiB，可指定正整数 |
| --recover --record-dir=目录 | 停止接收后校验并另存已提交的中断音频前缀 |
| 运行中输入 start / stop / auto / standby | 发送对应控制请求 |
| 运行中输入 quit | 本机收尾并退出 |

git clone 是首次下载；git pull 只更新源码；make 编译；make check 测试。pull 不会编译、安装依赖或重启服务。

需要中断恢复或开机后台接收时参见 [M2 归档与部署](doc/M2.md)。

## 5. 常见问题

| 现象 | 处理 |
|---|---|
| dbus-1/opus 找不到或头文件缺失 | 安装 pkg-config libdbus-1-dev libopus-dev |
| GitHub TLS 连接中断 | 重试 git -c http.version=HTTP/1.1 pull --ff-only，网络恢复后再编译 |
| not a git repository | 先 cd 进入 clone 的项目目录 |
| 控制器不可用 / NotReady | 查看 bluetoothctl show、systemctl status bluetooth，必要时手动 bluetoothctl power on |
| 设备已连接或通知被占用 | 先退出其他连接眼镜的软件 |
| 实际 MTU 小于 166 | 保留完整错误，检查固件和 BlueZ 链路；程序不会伪造 MTU |
| AcquireNotify 不支持 | 回传 bluetoothctl --version 和程序错误，继续按真实板端兼容性处理 |
| 已连接但没有音频 | 检查是否用了 --manual；自动模式还需要有效声纹模板 |
| NotAuthorized / AccessDenied | 保留错误并检查当前用户与 BlueZ 服务权限，不把它当成无线缺包 |
| Exec format error | 在板端重新编译 Linux ARM64 程序 |
| audio.wav.pending / status=error | 说明尚未正常完成，保留原始数据，不手动改名伪装成功 |

## 6. 检查显示接口

显示工具单独构建。先接好 HDMI 和触摸屏的 USB 数据线，再运行查询命令。

```bash
sudo apt install -y libdrm-dev libfreetype-dev libasound2-dev fonts-wqy-zenhei libjson-c-dev
make all screen
make check-screen
./build/smartglass_screen --check --drm=/dev/dri/card0
```

`HDMI-A-1` 应报告 `connected`。确认模式列表是否包含 `1024x600`。若使用另一镜像或板卡，先通过 `ls /sys/class/drm` 确认 HDMI 连接器所属的卡，再填写路径。

DRM 检测到已接的 HDMI 后，可在空闲输出上运行 `./build/smartglass_screen --pattern --drm=/dev/dri/card0`。程序优先使用屏幕报告的 1024×600 模式，显示色条八秒后释放输出，也可按 Ctrl+C 提前结束。已经被桌面或其他程序占用的 HDMI 会提示错误。

有 `/dev/fb0` 的系统也可以执行 `./build/smartglass_screen --check --fb=/dev/fb0`。需要显示测试图时改用 `--pattern`，程序会覆盖 FrameBuffer 当前可见区域。

**Zero 3W 实屏启动。** 使用本次实测的分支和系统软件包时，在项目目录运行下面的命令。Armbian 控制台已经点亮 HDMI 时，可直接使用已有的 32 位 XRGB8888 或 ARGB8888 显存。先关闭正在绘图的其他程序。

```bash
git fetch origin
git switch codex/milestone-builds
git pull --ff-only
make -j2 all screen
ls -l /dev/input/by-id/
```

从上面的列表找出触摸节点。实测 OpenWare Multi-Touch-V5000 使用以 `-event-if00` 结尾的链接。把实际路径和本机扫描出的眼镜地址分别填入下面两处引号中。这个命令允许采集，按「开始录音」才会开始。

```bash
TOUCH='填入触摸设备的完整路径'
GLASS_ADDRESS='填入眼镜的蓝牙地址'
./build/smartglass_screen --panel --fb=/dev/fb0 --touch="$TOUCH" \
  --eye="$GLASS_ADDRESS" --pair --capture=on --record-dir=Recordings \
  --alsa-device=plughw:0,0
```

本板的 `plughw:0,0` 通向 HDMI。屏幕自带喇叭时，把屏上的 `SPK` 音量调至中等，然后点一条录音。面板在播放时将原有 16 kHz 单声道 WAV 转成 48 kHz 双声道；录音时长和磁盘上的文件保持原样。换用外接声卡时，由 `aplay -l` 查出设备再指定输出。正常退出面板会恢复进入前的可见画面。

要单独试听 HDMI 链路，结束当前回放，在板上运行 `speaker-test -D plughw:0,0 -c 2 -r 48000 -t wav -l 1`。听到左右声道提示后，再点列表中一条有人声的录音。

### 录音列表和离屏预览

`Recordings` 是接收程序的默认录音目录。列表按文件名显示最近 64 条录音，每页五条。正常的 `audio.wav` 优先显示。只有 `audio.recovered.wav` 时，标记「恢复片段」，表示已验证的音频前缀。还在接收的文件、格式错误的 WAV 和链接会跳过。

```bash
./build/smartglass_screen --preview=recordings-preview.ppm --record-dir=Recordings
./build/smartglass_screen --panel --drm=/dev/dri/card0 --record-dir=Recordings
```

预览输出为 1024×600 的 PPM 文件。再次预览请使用新的输出文件名。实际显示时，终端输入 `p`、`n`、`r`、`q` 后回车，分别翻到上一页、下一页、刷新或退出。点选一条完整录音即可播放。没有触摸时输入 `1` 到 `5` 选择当前页的录音，输入 `x` 停止本地播放。均需按回车。如果默认 ALSA 输出不能使用，通过 `--alsa-device=设备名` 选择系统已配置的 PCM 输出。

如果识别出 USB 触摸节点，在 `--panel` 命令中加上 `--touch=/dev/input/eventN`，其中 `eventN` 换成系统报告的节点。当前按屏幕横向正常方向处理单指输入。

### 在屏幕上控制眼镜录音

先用接收程序的 `--scan` 找到眼镜地址，把地址填到 `GLASS_ADDRESS`，再启动面板。

```bash
./build/smartglass_screen --panel --eye="$GLASS_ADDRESS" --record-dir=Recordings
```

- 点击「连接」或输入 `b` 并回车。等界面显示「蓝牙接收已就绪」，再用「开始录音」或 `a` 发出开始请求。用「停止录音」或 `s` 发出停止请求。
- OMI 固件若还需要首次配对或开启采集许可，可分别给面板增加 `--pair`、`--capture=on`。按「连接」时才会把明确提供的选项转给接收端。开启许可后，开始录音仍需另按「开始录音」。采集许可关闭时，开始按钮不可用。
- 设备应答只表示写入得到确认。等待归档产生 `audio.wav` 后可点「刷新」。按「断开」或退出面板只结束本机接收。需要停止眼镜录音时先按「停止录音」。同一眼镜由界面、命令行或开机服务中的一个接收端使用。
- 面板默认启动 `./build/smartglass_upper`，需要其中的 `--events` 接口。从项目目录以外启动或指定了 `BUILD_DIR` 时，用 `--receiver=路径` 指向同一版本的接收程序。

声纹登记、模型与后台队列的部署见[语音中枢运行说明](doc/VOICE_HUB_RUN.md)。

## 7. 换到其他 C 项目时

通用流程：**安装项目依赖 → clone/pull → 构建 → 测试 → 运行。**

替换仓库、目录、依赖、构建命令及程序路径。make check 和 --scan/--check 是本项目约定，其他项目以自己的 README 为准。

更多：[板端说明](doc/BOARD_SETUP.md) · [M1 说明](doc/M1.md) · [验证记录](doc/VALIDATION.md)。
