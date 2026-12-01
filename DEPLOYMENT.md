# 部署与更新指南

适用：Orange Pi Zero 3W，Armbian / Ubuntu / Debian，板端编译 C 程序。

**所有命令都在 MobaXterm 连接板子后的 SSH 终端运行。** M0 只检查环境，不要求接屏幕或眼镜，也不会开始录音。

## 1. 首次部署

```bash
# 安装 Git、GCC 和 Make
sudo apt update
sudo apt install -y git build-essential

# 下载源码到用户目录
cd ~
git clone https://github.com/AuYeung0227/AllWinA733-Orange_Pi_3W_Upper_Computer.git
cd AllWinA733-Orange_Pi_3W_Upper_Computer

# 编译、测试、运行环境检查
make
make check
./build/smartglass_upper --check
```

任一步报错，先处理该错误再继续。只有安装软件包需要 sudo，编译和运行使用普通用户。

## 2. 后续更新

已经下载过仓库后，不用再次 clone：

```bash
cd ~/AllWinA733-Orange_Pi_3W_Upper_Computer
git status --short
git pull --ff-only
make
make check
./build/smartglass_upper --check
```

若 git status 显示自己修改过的文件，先保留修改再更新；不要强制覆盖。克隆到其他位置时，调整 cd 路径。

## 3. 每一步做什么

| 命令 | 作用 |
|---|---|
| git clone | 首次下载仓库及版本历史 |
| git pull --ff-only | 更新当前仓库源码；不能快进时停止 |
| make | 把 C 源码编译成板子能运行的程序 |
| make check | 执行本项目的命令行行为测试 |
| ./build/smartglass_upper --check | 运行 M0 只读环境检查 |
| ./build/smartglass_upper --version | 查看当前可执行程序版本 |

**pull 不会自动编译、安装依赖或启动程序。** 当前版本运行后直接退出，尚无需要停止或重启的后台服务。

## 4. 如何判断结果

- make 没有错误，并生成 build/smartglass_upper。
- make check 最后显示 PASS。
- --check 输出系统、内存、存储和设备入口信息。
- 环境检查的退出码：0 为基础查询完成，1 为系统/存储查询失败，2 为参数错误。
- HCI 或 D-Bus 入口存在，不等于眼镜连接、MTU 或音频接收已验证。

M0 尚未实现 BLE 收音、WAV 生成和屏幕交互；后续功能加入时，本指南同步更新。

## 5. 常见问题

| 现象 | 处理 |
|---|---|
| git / make / cc 找不到 | 确认执行过 git build-essential 安装命令 |
| not a git repository | 先 cd 进入 clone 得到的项目目录 |
| pull 提示本地修改或不能快进 | 先提交或备份自己的修改，保留提示再处理 |
| 编译失败 | 保留第一条编译错误，先处理再继续 |
| Exec format error | 确认程序为 Linux ARM64；在板端重新编译，不直接运行 Windows 或 x86 程序 |
| --check 提示存储路径不存在 | 指定已有目录，或在项目目录使用默认检查 |

## 6. 换到其他 C 项目时

通用流程：

**安装该项目依赖 → clone / pull → 构建 → 测试 → 运行。**

替换仓库地址、项目目录、依赖包、构建命令和程序路径。make check、build/smartglass_upper 和 --check 是本项目约定，其他项目以各自 README 为准。

更多细节：[M0 板端操作说明](docs/BOARD_SETUP.md) · [验证记录](docs/VALIDATION.md) · [开发计划](DEVELOPMENT_PLAN.md)。
