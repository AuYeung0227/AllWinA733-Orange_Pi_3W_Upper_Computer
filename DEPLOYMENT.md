# 部署与更新指南

目标：Orange Pi Zero 3W，Armbian / Ubuntu / Debian，板端编译 C。

**以下命令在 MobaXterm 连接板子后的 SSH 终端执行。** M1 不需要屏幕；真实收音时需要眼镜开机并能被蓝牙发现。

## 1. 首次部署

```bash
sudo apt update
sudo apt install -y git build-essential pkg-config libdbus-1-dev libopus-dev bluez dbus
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
sudo apt install -y pkg-config libdbus-1-dev libopus-dev bluez dbus
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git status --short
git pull --ff-only
make
make check
./build/smartglass_upper --scan
```

以后仍按 git pull --ff-only → make → make check → 运行的顺序。若有自己的源码修改先提交或备份，不强制覆盖。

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
| 运行中输入 start / stop / auto / standby | 发送对应控制请求 |
| 运行中输入 quit | 本机收尾并退出 |

git clone 是首次下载；git pull 只更新源码；make 编译；make check 测试。pull 不会编译、安装依赖或重启服务。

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
sudo apt install -y libdrm-dev libfreetype-dev fonts-wqy-zenhei
make screen
make check-screen
./build/smartglass_screen --check --drm=/dev/dri/card0
```

`HDMI-A-1` 应报告 `connected`。确认模式列表是否包含 `1024x600`。若使用另一镜像或板卡，先通过 `ls /sys/class/drm` 确认 HDMI 连接器所属的卡，再填写路径。

DRM 检测到已接的 HDMI 后，可在空闲输出上运行 `./build/smartglass_screen --pattern --drm=/dev/dri/card0`。程序优先使用屏幕报告的 1024×600 模式，显示色条八秒后释放输出，也可按 Ctrl+C 提前结束。已经被桌面或其他程序占用的 HDMI 会提示错误。

有 `/dev/fb0` 的系统也可以执行 `./build/smartglass_screen --check --fb=/dev/fb0`。需要显示测试图时改用 `--pattern`，程序会覆盖 FrameBuffer 当前可见区域。

### 录音列表和离屏预览

`Recordings` 是接收程序的默认录音目录。列表按文件名显示最近 64 条完整 WAV，每页五条。还在接收的文件、格式错误的 WAV 和链接会跳过。

```bash
./build/smartglass_screen --preview=recordings-preview.ppm --record-dir=Recordings
./build/smartglass_screen --panel --drm=/dev/dri/card0 --record-dir=Recordings
```

预览输出为 1024×600 的 PPM 文件。再次预览请使用新的输出文件名。实际显示时，终端输入 `p`、`n`、`r`、`q` 后回车，分别翻到上一页、下一页、刷新或退出。

如果识别出 USB 触摸节点，在 `--panel` 命令中加上 `--touch=/dev/input/eventN`，其中 `eventN` 换成系统报告的节点。当前按屏幕横向正常方向处理单指输入。

## 7. 换到其他 C 项目时

通用流程：**安装项目依赖 → clone/pull → 构建 → 测试 → 运行。**

替换仓库、目录、依赖、构建命令及程序路径。make check 和 --scan/--check 是本项目约定，其他项目以自己的 README 为准。

更多：[板端说明](docs/BOARD_SETUP.md) · [M1 说明](docs/M1.md) · [验证记录](docs/VALIDATION.md)。
