# 语音中枢部署和板测

## M5 声纹登记

在开发分支或阶段版本上安装 `libsqlite3-dev`，用 `make all screen` 编译。接好触摸屏和眼镜后，启动原有面板，打开「声纹登记」，选择槽位 1–4 和新建人物或复录编号。替换已有槽位需要在屏上勾选。按「开始 20 秒登记」后，由一人对着眼镜说话。无需串口。

命令行可独立复查，先设置环境变量 `EYE` 为自己眼镜的 BLE 地址。使用同一录音目录使面板和后台共享数据库。

```sh
./build/smartglass_enroll ./Recordings "$EYE" probe
./build/smartglass_enroll ./Recordings "$EYE" 1 --prepare-abort
./build/smartglass_enroll ./Recordings "$EYE" 1
./build/smartglass_enroll ./Recordings "$EYE" recover
```

默认保护已有槽位。命令末尾的 `--replace` 表示允许覆盖本次选择的一个槽位。登记编号、设备会话、槽位和文件目录保存在录音根下权限为 0700 的 `.voicehub`。眼镜已保存且板端包序、20 秒边界、解码帧数和文件大小核对通过后发布 `audio.wav`。提取成功后才能启用声纹。

2026-12-05 在 Zero 3W 原生编译并运行登记测试。真实眼镜通过配对加密握手和协议 v1 能力查询，实际 ATT MTU 为 517，预约后取消得到终态。静音环境的 20 秒采集共收到连续 1000 包，Opus 解码产生 320000 个 16 kHz 单声道样本，眼镜同时报告 1000 帧。设备返回 −4（有效语音不足），程序正确拒绝登记。完整成功回执、缺包拒绝和重复恢复另用本地合成包测试。真人有效登记和扬声器回听留待现场验收。
