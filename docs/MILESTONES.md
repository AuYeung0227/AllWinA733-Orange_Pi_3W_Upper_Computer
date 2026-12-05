# 阶段版本和验收记录

每个已保存的 M 阶段使用独立版本分支。后面的版本保留前一阶段的功能。开发和修复在其他分支上继续，已保存版本保留对应的 Git 提交，方便复现。

| 阶段 | 版本 | 已验证内容 |
|---|---|---|
| M0 | `versions/v0.0.1-m0` | ARM64 环境检查和命令行，真实香橙派终端验证 |
| M1 | `versions/v0.1.0-m1` | OMI 加密和采集许可、蓝牙模拟收包、控制应答、Opus 解码、WAV 保存、界面状态行 |
| M2 | `versions/v0.2.0-m2` | 连续换卷、模拟中断恢复、低空间、活跃录音保护和可选启动配置 |
| M2 存储修订 | `versions/v0.2.1-m2` | 可设置剩余空间阈值，默认保留 256 MiB |
| M3 | `versions/v0.3.0-m3` | 中文界面、触摸输入模拟、接收控制和 ALSA 播放 |
| M4 | `versions/v0.4.0-m4` | 独立离线分析、带时间轴的 JSON、Linux 模型运行和完整软件联合测试 |
| M5 | `versions/v0.5.0-m5` | BLE 双端登记、1000 包静音实测、准备取消、WAV 完整性保护 |
| M6 | `versions/v0.6.0-m6` | 中文 B3/B6 开放集板测、单人提取及静音和多人质量拒绝 |
| M7 | `versions/v0.7.0-m7` | 录后持久队列、逐句对话和按时间回听；听感待现场验收 |
| M8 | `versions/v0.8.0-m8` | B6 声纹投影、SenseVoice 编码末层与 CTC 真机执行、自动队列、长 WAV 分窗和触屏回听 |

M1 在 Orange Pi Zero 3W 上运行 `make check`，并使用 AddressSanitizer 和 UndefinedBehaviorSanitizer 再跑一次。测试使用隔离的 BlueZ 服务和合成音频。真实配对、实际 MTU、短录和长录留到统一验收。

## 更换测试版本

以下示例切换到 M1。建议先保存本地源码改动再切换。

```bash
git fetch origin
git switch --detach origin/versions/v0.1.0-m1
make -j2
make check
./build/smartglass_upper --version
```

首次克隆后可按同样步骤切换其他版本。版本保存在分支上，历史录音仍保留在运行时指定的目录。所有软件入口和实体设备按 [统一验收](ACCEPTANCE.md) 检查。
