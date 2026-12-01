# 香橙派操作说明（M0）

## 1. 操作位置

在 Windows 用 MobaXterm 通过 SSH 登录香橙派，以下命令均在板子的 Linux 终端运行。不要在 Windows 本地终端直接运行 Linux 程序。

M0 不要求连接屏幕或眼镜，不需要 USB 状态线。程序只进行只读查询。

## 2. 首次下载与构建

```bash
sudo apt update
sudo apt install -y git build-essential
git clone https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer.git
cd AllWinA733-Orange_Pi_3W_Upper_Computer
make
make check
./build/smartglass_upper --version
./build/smartglass_upper --check
```

只有安装软件包需要 sudo；编译和运行 M0 使用普通用户。

Makefile 生成 build/smartglass_upper。在板上编译会生成适配板子的 ARM64 Linux 程序；从别的架构复制来的二进制不能直接代替板端构建。

## 3. 后续更新

先进入实际 clone 的目录。若使用上面的默认位置：

```bash
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git status --short
git pull --ff-only
make
make check
./build/smartglass_upper --check
```

- git pull 只同步源码，不编译、不安装依赖、不启动程序。
- 某一步失败时先处理错误，不继续假装已更新成功。
- 有本地修改时先提交或备份；不要通过 reset --hard 覆盖自己修改。
- 后续有长时间录音服务时，再补充停止、升级、验证和启动流程；M0 为一次运行后退出的程序。

## 4. M0 命令

```bash
./build/smartglass_upper --help
./build/smartglass_upper --version
./build/smartglass_upper --check
./build/smartglass_upper --check --storage-path=/home/user
```

最后一条的路径只是示例，请换成你已有的目录。程序不自动创建路径、不试写文件。

| 退出码 | 含义 |
|---|---|
| 0 | 帮助/版本成功，或系统与存储基础查询完成 |
| 1 | 系统或存储必需查询失败，例如目录不存在、路径不是目录或访问预检查失败 |
| 2 | 参数错误，例如未知参数、多个操作或空目录参数 |

缺少设备树、HCI 或 D-Bus 入口会在输出中明确报告，并不一定导致退出码 1，因为开发主机可以没有这些设备。发现 HCI 只代表存在入口，不代表蓝牙已开启、BlueZ 可用或眼镜已连接。

## 5. 当前应回传什么结果

运行 make、make check 和 --check 后，可将编译错误或检查输出发回用于确认环境。该程序不打印蓝牙地址、不读取录音、不上传诊断信息。

目前仍待实际验证：目标板构建、BlueZ 服务、眼镜连接、真实 MTU、持续收音、屏幕和触摸。不要将 M0 输出视为这些功能已经完成。

## 6. 源文件导航

- src/main.c：参数解析、帮助、版本与检查入口。
- src/env_check.c：uname/sysinfo、目录和文件系统、HCI 与系统总线入口查询。
- include/：公开声明与版本常量。
- Makefile：构建与测试入口。
- tests/test_cli.sh：参数和错误路径测试。

M0 没有 Python 运行依赖。M1 才加入 libdbus-1/libopus；屏幕和播放依赖在对应阶段再安装。
