# M4 离线语音分析

`smartglass_analyze` 是独立的嵌入式 Linux C 程序。它读取一份已经保存的 WAV，依次用 Silero 切分语音、Pyannote 和 CAM++ 区分声源、SenseVoice INT8 转写。可在同一份录音的原始时间轴上查看每条文字及其匿名说话人标签。模型推理通过 Sherpa ONNX 公共 C API 在 CPU 上执行。 [Sherpa ONNX C API](https://github.com/k2-fsa/sherpa-onnx/blob/v1.12.23/sherpa-onnx/c-api/c-api.h)

## 编译

在上位机仓库目录运行。先提供官方 Sherpa ONNX **v1.12.23** Linux AArch64 CPU 共享库，解压目录需同时包含 `include/sherpa-onnx/c-api/c-api.h` 和 `lib/libsherpa-onnx-c-api.so`。下载文件名为 `sherpa-onnx-v1.12.23-linux-aarch64-shared-cpu.tar.bz2`。编译与推理使用同一目录的头文件与共享库。 [Sherpa ONNX v1.12.23 官方发布](https://github.com/k2-fsa/sherpa-onnx/releases/tag/v1.12.23)

也可解压 PyPI 的 `sherpa_onnx_core-1.12.23-py3-none-manylinux2014_aarch64.whl`，将 `SHERPA_DIR` 指向解压后的 `sherpa_onnx` 子目录。该包的 SHA256 为 `620f93712c3f54c055068ee100946f47a30c6e88c195ce776e7df1e69fdbd375`，包含相同版本的 C 头文件、Sherpa 和 ONNX Runtime AArch64 共享库。直接解包即可，编译和运行不需要安装 Python 包。 [PyPI 发布文件](https://pypi.org/project/sherpa-onnx-core/1.12.23/#files)

```sh
make -f Makefile.analysis analysis SHERPA_DIR=/已解压的/sherpa-onnx目录
make -f Makefile.analysis check-analysis
```

`check-analysis` 使用项目自造的 PCM 和模拟模型，可以独立于 Sherpa ONNX 运行。它检查 WAV、时间边界、未知标签、JSON 转义、依赖缺失、取消、结果不覆盖和同一用户任务互斥。基础接收和屏幕程序继续用原来的编译入口。

## 运行

使用已有 `sg-asr-3w` 和 `campp-host` 本地模型包中的 `models` 目录。也可以自行准备并放到其他目录，文件名如下。

| 参数 | 文件 |
| --- | --- |
| `--asr-dir` | `model.int8.onnx`、`tokens.txt`、`silero_vad.onnx` |
| `--speaker-dir` | `segmentation.int8.onnx`、`campplus-zh-cn.onnx` |

SenseVoice、Silero、Pyannote、CAM++ 各自有独立的权重使用条款。仓库只包含调用代码，不附带权重、录音、声纹库或模型输出。 [SenseVoice 模型](https://k2-fsa.github.io/sherpa/onnx/sense-voice/pretrained.html) · [Silero VAD](https://github.com/snakers4/silero-vad) · [Pyannote 分段模型](https://k2-fsa.github.io/sherpa/onnx/speaker-diarization/models.html) · [CAM++ 模型卡](https://modelscope.cn/models/iic/speech_campplus_sv_zh-cn_16k-common)

五个模型文件合计约 270 MB，板端验证使用的 AArch64 SDK 解包后约 35 MiB。模型和 SDK 都单独放在本地目录，GitHub 上的代码版本不包含这些文件。

```sh
./build/smartglass_analyze /录音片段/audio.wav /录音片段/analysis.json \
  --asr-dir /本地/sg-asr-3w/models \
  --speaker-dir /本地/campp-host/models \
  --language zh
```

- 输入是已经保存的 16 kHz 单声道 PCM16 WAV。每次最多五分钟，转写段按语音停顿切分且最长十秒。需要分析较长录音时，可在接收端预先设置 `--segment-seconds=300`，把每卷交给分析程序。
- 同一 Linux 用户同一时间只运行一个分析任务。分析进程独立于接收程序启动，VAD、说话人与转写模型按顺序释放和加载。Zero 3W 1 GB 默认一线程，可用 `--threads` 设为 1 到 4。录音与分析同时运行的影响需单独验收。
- 默认自动估算人数。知道一段录音里的实际参与人数时，可指定 `--speaker-count 1` 至 `--speaker-count 8`，例如 `--speaker-count 4`。它设定 Sherpa ONNX 的聚类数，低覆盖和混说片段仍可返回 `unknown`。JSON 中的 `speaker_count_expected` 记录这个输入值，自动模式为 `null`。 [Sherpa ONNX 聚类配置](https://github.com/k2-fsa/sherpa-onnx/blob/v1.12.23/sherpa-onnx/c-api/c-api.h)
- 输出 JSON 包含 `start_ms`、`end_ms`、`speaker` 和 `text`。时间单位为毫秒，基于输入 WAV 的起点。区间代表 VAD 和识别窗，可在同一说话轮内包含多句。`speaker_0` 等编号只在一份录音内有效。其他声源明显、重叠或覆盖不足时输出 `unknown`。这里没有姓名注册库。
- 已有 JSON 保持原样。程序在同一目录写入权限 `0600` 的临时文件，完成后通过文件系统硬链接原子发布，需要支持硬链接的本地文件系统，例如 ext4。正常取消或模型报告失败时会清理本次未发布文件。突然断电、运行库崩溃或 `SIGKILL` 后可能留有 `*.part.*` 临时文件，可确认没有分析进程后清理。
- JSON 的 `elapsed_ms` 为模型分段、加载和推理的总耗时，`peak_rss_kib` 为 Linux 进程峰值驻留内存，`rtf_milli` 是实时系数乘一千的整数值。静音样例跳过说话人模型和 SenseVoice，不能代替语音负载测试。

## 验收时核对

开发验证在 Windows 主机运行了 C 核心合成测试，并用独立的主机验证入口和 Sherpa ONNX 2.0.1 C 运行库实际跑了静音、普通话和公开多人音频。静音输出零段，普通话输出一段，多人样例输出八段，其中含 `unknown`。主机验证只核对推理、时间轴和结果格式。与 v1.12.23 AArch64 头文件及共享库的严格交叉编译和链接也已通过。

Zero 3W 1 GB 已使用官方 Sherpa ONNX v1.12.23 AArch64 运行库和一线程完成真实模型验证。当时使用自动人数估算。

| 公开样例 | 转写段数 | 推理总耗时 | 进程峰值 RSS |
| --- | ---: | ---: | ---: |
| 普通话短句 | 1 | 9,787 ms | 588,536 KiB |
| 四人普通话 | 8 | 32,949 ms | 637,844 KiB |
| 四人普通话，指定人数 4 | 8 | 34,003 ms | 620,720 KiB |

四人样例的自动模式产生了五个匿名编号，并包含 `unknown`。指定四人后，片段最终只分配了两个匿名编号，其余仍有 `unknown`。指定人数只是聚类约束，实际分组和转写内容仍需人工核对。M4 当前通过命令行生成 JSON。噪声、重叠、长录音和同时收音留到统一验收。
