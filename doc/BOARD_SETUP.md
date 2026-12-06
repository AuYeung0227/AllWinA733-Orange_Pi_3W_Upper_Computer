# 板端操作说明

快速部署见 [部署指南](../DEPLOYMENT.md)，本页补充退出语义与验收步骤。

## 当前版本

0.1.0-m1：M0 检查仍可用，新增 BLE 扫描、连接、基本控制和录音。x64/ARM64 自动测试已通过，实际眼镜无线连接和持续收音仍需在板子验证。

## 先检查软件

```bash
make
make check
./build/smartglass_upper --version
./build/smartglass_upper --check
bluetoothctl --version
./build/smartglass_upper --scan
```

make check 使用临时目录与 dbus-run-session 隔离模拟服务，不占用系统 BlueZ，也不使用真实录音。系统总线地址的测试覆盖只在测试子进程有效。

--check 不建立连接、不创建录音目录；free 字段不是 MemAvailable。HCI/socket 存在仍不能证明无线收音通过。

## 第一次真实眼镜测试

1. 眼镜开机，退出其他蓝牙客户端。
2. 执行 --scan，抄下兼容候选的地址。
3. 按部署指南用 --connect=地址 --manual 连接。
4. 核对 codec=21 与实际 MTU>=166。
5. 讲话，确认接收计数增加。
6. 输入 stop 回车，等待写入应答和约两秒无新包后的片段信息。
7. 输入 quit，查看 Recordings 中的 audio.wav 和 metadata.json。
8. 使用播放器验证内容，再做十分钟持续收音。

收到写入应答仅表示请求应答，不代表眼镜已保存。纯 BLE 没有完整状态，因此文件边界仍是接收间隔推断。

## 文件与退出

- 一个接收片段一个目录，首包才建日期/片段目录，根目录可能在连接准备时建立。
- audio.packets 是有效通知和接收时间，audio.wav 是 PCM16，metadata.json 记录结束原因与不完整标志。
- 正常本机退出会排空队列。若退出切断了正在接收的片段，该片段标记 incomplete。
- quit/Ctrl+C/--seconds/断线不自动发送 stop；眼镜 SD 可继续录音。
- 没有自动重连；再次连接需重新运行程序，不能跨连接拼接。
- 存储/解码错误保留原始数据和 pending；启动恢复在 M2 实现。
- 日期按板子本地时区，校时可信度本版未检测；可用 timedatectl 查看系统时间。

## 退出码与报告

0：所选本地操作完成，不能解释为完整眼镜业务通过。  
1：连接、协议、控制应答、接收或文件失败。  
2：参数无效或冲突。

发生错误时回传命令、--version、BlueZ 版本与错误文字即可。公开仓库不放用户录音或设备地址；不要把自己的完整诊断原文直接提交为源码。
