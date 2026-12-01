# 验证记录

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

### 尚未完成

- 用户实际香橙派上的 make、make check 和 --check。
- 板载 BlueZ 连接、MTU、音频接收。
- 屏幕、触摸和播放。
- 长时间运行、异常断电及录音恢复。

CLI 只读检查、主机测试与用户提供的系统信息不能代替上述硬件验收。
