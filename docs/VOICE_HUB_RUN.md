# 语音中枢部署和板测

## M5 声纹登记

在开发分支或阶段版本上安装 `libsqlite3-dev`，用 `make all screen` 编译。接好触摸屏和眼镜后，启动原有面板，打开「声纹登记」，选择槽位 1–4 和新建人物或复录编号。替换已有槽位需要在屏上勾选。按「开始 20 秒登记」后，由一人对着眼镜说话。无需串口。

命令行可独立复查，先设置环境变量 `EYE` 为自己眼镜的 BLE 地址。使用同一录音目录使面板和后台共享数据库。

```sh
./build/smartglass_enroll ./Recordings "$EYE" probe
./build/smartglass_enroll ./Recordings "$EYE" 1 --prepare-abort
./build/smartglass_enroll ./Recordings "$EYE" 1 --prepare-timeout
./build/smartglass_enroll ./Recordings "$EYE" 1
./build/smartglass_enroll ./Recordings "$EYE" recover
```

默认保护已有槽位。命令末尾的 `--replace` 表示允许覆盖本次选择的一个槽位。登记编号、设备会话、槽位和文件目录保存在录音根下权限为 0700 的 `.voicehub`。眼镜已保存且板端包序、20 秒边界、解码帧数和文件大小核对通过后发布 `audio.wav`。提取成功后才能启用声纹。

2026-12-05 在 Zero 3W 原生编译并运行登记测试。真实眼镜通过配对加密握手和协议 v1 能力查询，实际 ATT MTU 为 517，预约后取消得到终态。静音环境的 20 秒采集共收到连续 1000 包，Opus 解码产生 320000 个 16 kHz 单声道样本，眼镜同时报告 1000 帧。设备返回 −4（有效语音不足），程序正确拒绝登记。完整成功回执、缺包拒绝和重复恢复另用本地合成包测试。真人有效登记和扬声器回听留待现场验收。

固件交接源码为 `codex/ble-dual-enrollment` 的 `4f67f29`。交接端烧写日志显示应用分区 1176704 字节并通过设备哈希校验。上位机会回读临时授权的撤销结果。

## M6 板上声纹

编译分析工具时安装 `libssl-dev libsqlite3-dev libonnxruntime-dev libfftw3-dev`，使用与 ONNX Runtime C 头文件相容的 Sherpa 运行库。开发机从作者的中文权重导出固定 3.2 秒 ONNX。板端选定一个模型，登记与查询共用同一 SHA-256 对应的模板。

```sh
make analysis SHERPA_DIR="$SHERPA_DIR"
./build/smartglass_voice extract ./Recordings "$MODEL" "$ASR/silero_vad.onnx" "$SPEAKER/segmentation.int8.onnx" "$SPEAKER/campplus-zh-cn.onnx"
./build/smartglass_voice status ./Recordings
./build/smartglass_voice match ./Recordings "$MODEL" ./test.wav
./build/smartglass_voice name ./Recordings 1 张三
```

使用本机合规测试样本，先用 4 人登记，另外 2 人作为陌生人，每人另取一段查询。B3 和 B6 均正确识别 4/4，并拒绝 2/2 陌生人。同人最低余弦分别为 0.600 和 0.707；不同人最高为 0.366 和 0.417。加载并提取单个 3.2 秒窗口的中位耗时分别为 1.29 和 3.50 秒，峰值 RSS 约 106 和 216 MiB。板上单独测试了 20 秒单人、静音及多人 WAV；分别得到一个 192 维模板和两条质量拒绝。上述数据用于初步选型，真实眼镜远近讲和不同噪声需独立测量。

当前默认推荐中文 ReDimNet2-B6，B3 适合希望缩短处理时间的部署。CPU 参照使用完整浮点声纹图，SenseVoice 使用现有 INT8 权重。模型导出工具为 `tools/export_voiceprint.py`，上游代码及权重来自 [ReDimNet2 作者仓库](https://github.com/PalabraAI/redimnet2)。权重指纹可用 `sha256sum` 复核，B3 为 `23bd7c29428906d371902acc37431b9ab904beb82bfe15e6feb585f801403419`，B6 为 `91cd2d59955ae172b70bd766b351a81d16a501a8def3c5970078ffed20f6b0a8`。

## M7 自动分析和触屏对话

安装 `libjson-c-dev` 后执行 `make screen`。使用 M6 的 SDK 编译 `make analysis SHERPA_DIR="$SHERPA_DIR"`，依次安装和启动后台。下例中的四个路径变量须先指向本机的录音根、SenseVoice 目录、分人模型目录和中文 B6 ONNX 文件。录音根与面板启动参数 `--record-dir` 相同。

```sh
install -d "$HOME/.local/lib/smartglass" "$HOME/.config/smartglass" "$HOME/.config/systemd/user"
install -m 755 build/smartglass_hub build/smartglass_voice build/smartglass_analyze "$HOME/.local/lib/smartglass/"
printf 'RECORD_DIR="%s"\nASR_DIR="%s"\nSPEAKER_DIR="%s"\nVOICE_MODEL="%s"\n' "$RECORD_DIR" "$ASR" "$SPEAKER" "$MODEL" > "$HOME/.config/smartglass/hub.env"
install -m 644 deploy/smartglass-hub.service "$HOME/.config/systemd/user/"
systemctl --user daemon-reload
systemctl --user enable --now smartglass-hub.service
systemctl --user status smartglass-hub.service
```

后台发现封存的 `日期/片段/audio.wav`，以及 `SD/` 下完成的 WAV。相同内容的副本共享一个任务，录音与转写存在同一个系统上，模型文件留在板上。后台一次只分析一条，进程中断后重新排队。失败会退避重试，连续三次失败后可先停止服务，用同一组参数运行 `smartglass_hub retry` 后再启动。可用空间低于 1 GiB 时排队等待。后台对长逻辑 WAV 按 300 秒分窗，同一文件只发布一份全长时间轴。实时接收仍可主动换卷。

在触屏上点录音行左侧进入对话，右侧「播放」仍可播放整段。详情中短句按人声变化及重叠分界，点中一句按原 WAV 的时间段回听，点「上一页／下一页」浏览全文。没有有效语音时显示相应状态。登记页会跟踪同一会话的抽取结果。

板测中，两个相同 WAV 来源只生成一个任务。一次四人公开普通话录音生成 24 个时间区间，21 个有识别文字，含 1 个被模型标为重叠的区间。耗时约音频时长的 1.03 倍，峰值 RSS 约 512 MiB；此数值没有人工逐句核对。模拟任务在结果发布后中断，重启使用已发布结果。真实 HDMI 的首页、登记页和对话页帧缓冲均已验证切换。对话回听以 ALSA 文件回环逐样本核对了 20–35 ms 区间。现场扬声器保持静音。

## M8 部署和当前眼镜联调

混合运行配置、两套后端的对照、模型规模及 SHA-256 见[A733 模型部署](A733_VOICE_NPU.md)。登记页的「回听登记样本」可回听已保存的 20 秒 WAV。同步完成的 `SD/*.wav` 也显示在录音列表，回放会跳过眼镜写入的 RIFF 元数据区。自动队列保留旧版本结果，模型或后端改变后自动生成新版本。

2026-12-05 交接固件 `4f67f29` 的真机测试完成了加密握手、MTU 517、槽位准备及取消、准备超时、20 秒收音、静音拒绝，以及普通开始、停止和撤权。此次双端有效登记还需要一名真人对着眼镜说话。现有公开四人样例和板上的独立声纹质检用于比对算法。

同一固件在停止录音后执行 SD 补传时，`LIST_BEGIN` 返回管理状态 `04`、负载 `07 01 00 00`（小端错误 `0x107`，超时）。本轮没有文件清单，尚未进入分块 CRC 和重复同步。旧固件曾经成功的补传见[历史验证记录](VALIDATION.md)。眼镜端应核对 SD 驱动返回该超时的位置，以及卡座接触和供电。待眼镜能列目录后，再用同一固件下载和重复同步。
