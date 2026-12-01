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

本节初始状态为待执行；完成后补充实际运行链接和结论。配置存在不代表测试已经通过。

### 尚未完成

- 用户实际香橙派上的 make、make check 和 --check。
- 板载 BlueZ 连接、MTU、音频接收。
- 屏幕、触摸和播放。
- 长时间运行、异常断电及录音恢复。

CLI 只读检查、主机测试与用户提供的系统信息不能代替上述硬件验收。
