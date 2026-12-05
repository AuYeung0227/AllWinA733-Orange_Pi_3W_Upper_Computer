# A733 端侧语音推理首轮实测

**选用 `split_asr_cpu`。** 香橙派继续用 NPU 做 ReDimNet2-B6 的声纹投影，SenseVoice 的编码和整句词表在板端 CPU 上执行。处理同一段 56.86 秒录音，总耗时 **55.99 秒**，单进程峰值 **424.8 MiB**。对比原 M8 省 **21.79 秒（28.0%）**，峰值内存多用 **43.2 MiB**。首轮最低内存方案为 380.0 MiB，对应 77.36 秒。

## 七种组合的第一轮

| 方案 | 总耗时（秒） | 峰值 RSS（MiB） | 人物比对阶段（秒） | 转写阶段（秒） |
| --- | ---: | ---: | ---: | ---: |
| 声纹 CPU，完整 CPU 转写（`all_cpu`） | 56.93 | 599.25 | 22.96 | 12.20 |
| 原 M8，三处均用 NPU（`old_hybrid`） | 77.78 | 381.54 | 24.55 | 30.96 |
| 仅声纹投影切回 CPU（`identity_cpu`） | 77.36 | 380.00 | 23.72 | 31.56 |
| 保留声纹 NPU，完整 CPU 转写（`asr_cpu`） | 58.72 | 598.20 | 24.63 | 11.92 |
| 保留声纹和编码 NPU，整句 CPU 词表（`ctc_cpu`） | 61.33 | 430.43 | 24.61 | 14.47 |
| 编码末层切回 CPU，词表逐步用 NPU（`ffn_cpu`） | 75.05 | 404.74 | 24.56 | 28.64 |
| 声纹投影用 NPU，转写在 CPU 分图执行（`split_asr_cpu`） | 55.99 | 424.78 | 23.75 | 10.59 |

总耗时从启动分析进程到退出，包含加载模型、语音检测、分人、人物比对和转写。峰值取 GNU time 报告的进程最大驻留内存，1024 KiB 等于 1 MiB。人物比对和转写用应用内的单调时钟单独计时。

每种组合取第一轮一次。使用同一份 16 kHz 单声道公开录音、同一个人物库、同样的单线程设置，每次开始前等 CPU 和 NPU 的最高温区读数降到 65 °C 或以下。七种组合都产生 **24 段**，起止、说话人、重叠标记和文字逐段一致，其中 4 段匹配已登记人物。登记用的是这份录音中的一位说话人，结果用于核对后端切换。真实识别准确率还需独立录音及人工标注。一次测量不能确定相差不到一秒的方案在其他录音中的先后。[公开四人普通话样本](https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-segmentation-models/0-four-speakers-zh.wav)

## 时间花在哪里

原 M8 的转写用了 **30.96 秒**。SenseVoice 对每个编码步都调用 NPU 给 25,055 个词符打分，本段共 **636 次**。词表这一路等待同步驱动调用共 **15.624 秒**，显式准备输入和读回结果共 **0.100 秒**。最后编码块的前馈层同为 636 次，驱动耗时 **2.965 秒**。声纹投影 8 次合计 **0.018 秒**。驱动调用时间包含驱动和设备执行，现有计时未拆分设备内部耗时。

只把词表换成整句 CPU 计算，总耗时由 77.78 降到 **61.33 秒**，转写由 30.96 降到 **14.47 秒**。继续把编码末层并回 CPU 前缀，转写降到 **10.59 秒**。这条路线保留原 INT8 量化计算，每句话一次返回最佳词号，前处理和内存分配方式也与完整 Sherpa CPU 路径有区别。录音时 BLE 程序接包并写 WAV，录音归档后后台才做模型推理。

## 量化和板端部署

Ubuntu 虚拟机内使用已有的全志镜像 `ubuntu-npu:v2.0.10.2`、ACUITY 6.30.22 和 Vivante IDE 5.11.0，将支持的子图编译为 A733 的 `.nb`。完整 B6 导入这版转换器时在 LayerNorm 对齐处报错。选中方案由香橙派 CPU 执行 B6 浮点前缀，再通过 VIPLite 把最终投影交给 NPU，使用 FP16 输入输出，得到 192 维声纹。转写则复用已有的 8 位量化 SenseVoice 权重，拆成包含所有编码层的前缀和整句词表，保留原来的动态量化、矩阵乘法、缩放和偏置。虚拟机负责模型转换，日常推理全部在香橙派本机完成。[全志转换脚本](../tools/convert_a733_projection.sh) · [M8 构建说明和权重指纹](A733_VOICE_NPU.md)

1. 在开发机用同一份 SenseVoice INT8 模型导出以下两个文件，然后复制到板上的模型目录。保留旧 M8 模型用于回退时，两份新增模型合计约 **227.6 MiB**。板上只需 C 程序、模型和运行库。
2. 备份 `~/.config/smartglass/hub.env`，停止空闲的 `smartglass-hub.service`。将按 M8 构建说明编译的 `smartglass_analyze`、`smartglass_voice`、`smartglass_hub` 和 `libsmartglass_vip.so` 安装到现有服务的程序目录。
3. 保留原有的声纹配置。在 `hub.env` 中将 `SMARTGLASS_ASR_PREFIX` 指向新 `asr-prefix.int8.onnx`，将 `SMARTGLASS_ASR_CPU_CTC` 指向 `ctc-ids.int8.onnx`。填写实际绝对路径，移除旧 `SMARTGLASS_ASR_HEAD` 和 `SMARTGLASS_ASR_ENCODER` 两项。
4. 启动后台。新结果中的 `configured_backends` 应为声纹 `cpu+vip-projection`、转写 `cpu-split-ctc`。需要切回原 M8 时，恢复备份的环境文件，重启同一个服务即可。

```sh
# 开发机导出
python3 tools/split_asr_prefix.py "$SENSEVOICE_INT8" asr-prefix.int8.onnx \
    --cpu-ctc ctc-ids.int8.onnx

# 板端安装及配置完成后启动
systemctl --user start smartglass-hub.service
systemctl --user is-active smartglass-hub.service
```

## 复验这一轮

从项目根目录运行。测试 shell 需要 M8 的声纹与转写硬件路径。若服务已切到优化版，在测试 shell 里载入切换前备份的 M8 环境文件。测试使用新的私有输出目录并单独建人物库。音频、声纹及转写均留在本机。

```sh
set -a
. "$M8_ENV_FILE"
set +a
export SMARTGLASS_VIP_LIBRARY="$PWD/build/libsmartglass_vip.so"
python3 tools/bench_voice_routes.py --bin-dir "$PWD/build" \
    --enroll-wav "$ENROLL_20S" --dialogue-wav "$FOUR_SPEAKERS_WAV" \
    --cpu-prefix "$CPU_PREFIX" --cpu-ctc "$CPU_CTC" \
    --rounds 1 --cool-before-c 65 --output "$HOME/voice-bench-$(date +%s)"
```

对话 WAV 的 SHA-256 为 `bedf036caed208386c67b4ef4b11f83d74dd0d420b102163a1c33cd09cde7010`。登记 WAV 从这份录音中取 1.2 至 5.8 秒，重复并截到 20 秒，SHA-256 为 `64e45100a3e87e00bb54e2f654e7cf35701e58b40adf0c5a2ced45c4dd174a3e`。
