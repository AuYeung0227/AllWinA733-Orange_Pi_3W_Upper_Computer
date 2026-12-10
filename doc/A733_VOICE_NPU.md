# Zero 3W 本地推理与复验

2026-12-05，眼镜固件为 `4f67f29`。香橙派负责 BLE、触屏、模型推理和本地归档。x86 虚拟机负责模型转换。板上推理程序、音频前处理及后台均由 C 实现。

## M8 原版的计算位置

本页保留 M8 逐帧 NPU 词表的转换方法及原始板测。当前部署继续用 A733 NPU 做声纹投影，SenseVoice 编码和整句词表改由板端 CPU 分图执行。七种组合和切换方法见[首轮性能对照](A733_INFERENCE_PROFILE.md)。

| 阶段 | 香橙派 CPU | 香橙派 A733 NPU |
| --- | --- | --- |
| 人物声纹 ReDimNet2-B6 中文权重 | 按 3.2 秒取窗，前处理、编码、池化及最终向量归一化 | FP16 训练投影，4032 维输入、192 维输出 |
| 普通话 SenseVoice-Small | Log-Mel/LFR/CMVN、INT8 编码器前段、末层归一化和残差、CTC 贪心解码 | 最后一个编码块的两层前馈网络及 ReLU，另运行 512 到 25055 个词符的训练投影 |
| 分段与人物匹配 | Silero VAD、Pyannote 分人和重叠、CAM++ 聚类、指纹相同的登记向量余弦比对 | 取声纹时使用上表 B6 |

中文 B6 在六人的板测中保持了正确身份，较 B3 增加每个窗口的时间和内存。完整 B3/B6 分别用 ONNX opset 17 和 13 导入本版全志转换器，均在 LayerNorm 对齐阶段出现 `IndexError`。部署选择实际通过转换和数值对照的部分。SenseVoice-Large 缺乏本轮可复验的公开权重和 1 GB 板端部署结果，当前选用公开的 Small。更大模型需用同一批真实眼镜音频比较人物和文字准确度。[ReDimNet2 作者仓库](https://github.com/PalabraAI/redimnet2) · [SenseVoice 作者仓库](https://github.com/FunAudioLLM/SenseVoice) · [SenseVoice ONNX 权重与词表](https://huggingface.co/csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17)

## 在虚拟机转换

想从头练习全志工具链，可以先在 Ubuntu 编译完整 LeNet，再为 B6 声纹投影制作校准集、导出 INT8 NBG 并用厂商模拟器核对输出。训练权重的导出和换用自己的模型也有逐步命令。[ACUITY 量化与格式转换实操](B6_ACUITY_TUTORIAL.md)

准备作者的中文 B6 LM 权重、对应的 ReDimNet2 源码、同一版 SenseVoice 的浮点与 INT8 ONNX。导出 B6 的开发环境需 PyTorch、ONNX、ONNX Runtime 和 NumPy。开发工具只放在开发机。下面从项目根目录运行，路径变量替换成自己现有文件。输出目录放转换产物。

```sh
mkdir -p models
python3 tools/export_voiceprint.py "$REDIMNET2_SOURCE" "$B6_CHECKPOINT" models/b6.onnx
python3 tools/split_projection.py speaker models/b6.onnx models/speaker-head.onnx --prefix models/b6-prefix.onnx
python3 tools/split_projection.py asr "$SENSEVOICE_FP32" models/asr-head.onnx
python3 tools/split_encoder_ffn.py "$SENSEVOICE_FP32" models/encoder-ffn.onnx
python3 tools/split_asr_prefix.py "$SENSEVOICE_INT8" models/asr-encoder-prefix.int8.onnx --encoder

# SDK 指向解压后的 ai-sdk-main。容器读取 SDK 并写入当前项目的 models。
for kind in speaker asr encoder; do
    case "$kind" in
        speaker) part=speaker-head ;;
        asr) part=asr-head ;;
        encoder) part=encoder-ffn ;;
    esac
    docker run --rm -v "$SDK:/sdk:ro" -v "$PWD:/task" ubuntu-npu:v2.0.10.2 \
        bash /task/tools/convert_a733_projection.sh "$kind" "/task/models/$part.onnx" "/task/models/$part.nb"
done
```

实测使用 ACUITY 6.30.22、Vivante IDE 5.11.0、目标 `VIP9000NANODI_PLUS_PID0X1000003B`，运行库报告 `2.0.3.2-AW-2024-08-30`。厂商 LeNet 编译产物在本板执行后输出 10 类，最大值位于第 0 类。下面是这次真机部署文件的内容指纹。不同导出工具生成的二进制可能不同，替换前应重新做数值对照。

| 文件 | SHA-256 |
| --- | --- |
| b6.onnx | 91cd2d59955ae172b70bd766b351a81d16a501a8def3c5970078ffed20f6b0a8 |
| b6-prefix.onnx | f8031fb58e124e199fe0a5e42864e042ff1c0b2eb01b4c8bdce9bdb6d622f79f |
| speaker-head.nb | dbc6ef9d7f3994e9cd04afc08d087d3aed56f16c52622c2d54f8d613b7957dc7 |
| model.int8.onnx | c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51 |
| asr-encoder-prefix.int8.onnx | 35b44743c2c4d4d79037b8865c287fc371ba4406993cd74054f8a6e0b926ee01 |
| encoder-ffn.nb | 559173186bf65f0e71f4f9b585a3c35a7386d3e4edb4b31bf3cafe92905cd29d |
| asr-head.nb | 363830db80215e7773dccd7f6ec77ee5c4184c2023475f9fd316a9a338937843 |

## 在板上启用

先按[板端运行说明](VOICE_HUB_RUN.md)部署基础模型、图形面板、C 工具和后台。编译分析程序时需要 FFTW 单精度库及开发头文件（Ubuntu 包 `libfftw3-dev`）。设置 `VIP_DIR` 指向板上 SDK 的 `viplite-tina/lib/aarch64-none-linux-gnu/v2.0`，设置 `MODELS` 为存放上述混合推理文件的绝对路径。基础模型保留在原 ASR 和分人目录。

```sh
make -f Makefile.npu npu VIP_DIR="$VIP_DIR"
install -m 755 build/libsmartglass_vip.so "$HOME/.local/lib/smartglass/"
# 以下设置在现有 hub.env 中各保留一行。首次安装可直接追加。
cat >> "$HOME/.config/smartglass/hub.env" <<EOF
SMARTGLASS_VIP_LIBRARY="$HOME/.local/lib/smartglass/libsmartglass_vip.so"
SMARTGLASS_VOICE_PREFIX="$MODELS/b6-prefix.onnx"
SMARTGLASS_VOICE_HEAD="$MODELS/speaker-head.nb"
SMARTGLASS_ASR_PREFIX="$MODELS/asr-encoder-prefix.int8.onnx"
SMARTGLASS_ASR_HEAD="$MODELS/asr-head.nb"
SMARTGLASS_ASR_ENCODER="$MODELS/encoder-ffn.nb"
EOF
systemctl --user restart smartglass-hub
systemctl --user is-active smartglass-hub
```

环境文件里的 `VOICE_MODEL` 指向完整 b6.onnx。硬件模块使用构建时 VIP 库目录。如将厂商运行库移到其他位置，还应设置 `LD_LIBRARY_PATH` 指向新目录。切回完整 CPU 模型时移除上述六个 `SMARTGLASS_` 环境项并重启后台。后台按模型和后端的 SHA-256 单独管理结果。选择硬件后端后，设备或权重加载错误会使本次任务失败并进入重试。

## 板测结果

- 在同一批 4 名登记者和 2 名陌生人的独立查询片段上，B6 CPU 与混合版都认对 4/4，拒绝 2/2，未出现错认。一段测试音频的 CPU/NPU 最终声纹余弦为 0.99999996。六人样本不足以代表日常准确率。
- 一段公开普通话样例的 14 个字符在两条路径上一致。四人公开录音约 56.9 秒，得到 24 段，其中 21 段有文字、1 段标为重叠。两条路径的 156 个字符全部相同，在同一版程序、同一个人物库下，24 段的起止时间与人物编号也逐段一致。字符一致性以 CPU 输出为参照，真实眼镜中文字符错误率仍须人工逐字标注。
- 四人录音实测 同一版 CPU 57.73 秒、峰值 612812 KiB，混合版 77.45 秒、峰值 407776 KiB。这一版混合部署减少峰值内存，同时增加了端到端耗时。混合版驱动报告声纹投影 8 次、转写编码块 636 次、CTC 636 次，可分别核对。人数、拾音环境和任务启动开销会影响时延。
- 305.592 秒的测试输入在 300 秒处分窗，两段相同人声分别从第 742 和 300742 毫秒起，识别正文相同，峰值 425056 KiB。在同轮板测中，眼镜实时收音经三卷得到 150、150、68 帧，卷间包序连续。停止及撤权均收到确认。
- 已在当前板上运行完整 C 程序、双模型后台及 HDMI 面板。登记样本可从触屏回听，对话可按句回听；无人值守的回放验收使用 ALSA 文件回环。真实扬声器与真人 20 秒成功登记留待现场。真人普通话、陌生人和抢话的标注集决定最终准确度。

系统可见 RAM 为 825 MiB。整组已部署模型包括混合图、CPU 参照、分段及词表，约 596 MiB 文件空间，另需运行库与用户音频。16 kHz 单声道 PCM16 WAV 每分钟约 1.83 MiB，20 秒约 0.61 MiB。后台在可用空间低于 1 GiB 时暂停新推理。板上不保留开发用完整浮点 SenseVoice、Docker 工具链或转换副本。

交付时板端根分区可用 7639 MiB；本轮开发目录清理前后从 607 MiB 减为 356 MiB。虚拟机本轮工作目录从 1789 MiB 减为 431 MiB，保留可再次部署的模型、工具与转换日志。数字按各自设备的文件系统读数记录。
