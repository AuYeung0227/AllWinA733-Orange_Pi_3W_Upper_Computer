# 在 Ubuntu 上用全志 ACUITY 量化模型并生成 A733 NBG

第一次请按 **准备环境 → 手写数字整网 → B6 声纹 → 换自己的模型** 的顺序做。手写数字实验教你从训练好的网络走完整条路。声纹实验教你在真实模型遇到不兼容算子时，怎样找出可转换的部分、制作正确的校准数据，并验证编译后的输出。每次都可以开一个新目录重做。

**本页导航**　[准备环境](#start) · [整网量化](#lenet) · [真实 B6 声纹](#voice) · [换自己的模型](#your-model) · [部署包](#deploy) · [从训练权重开始](#pytorch) · [排错](#troubleshooting)

**运行位置**　除末尾明确标为「可选板端」的小节外，所有命令都在 Ubuntu 虚拟机的同一个 **Bash** 终端执行。USB、眼镜、香橙派和声卡都可以断开。2026-12-10 在本项目的 x86_64 Ubuntu 虚拟机上执行了两个实验和一次已编译 NBG 的模拟推理。

| 你手里的文件 | 接下来做什么 | 判断成功的依据 |
| --- | --- | --- |
| 训练权重 `.pt` 或 Caffe 权重 | 恢复训练时的网络，导出固定输入的 ONNX，或直接导入 Caffe | 同一输入在原框架和导出模型上得到相符的结果 |
| `.onnx` 或 `.prototxt` + `.caffemodel` | ACUITY `import` 解析网络 | 得到非空的 `net.json`（图结构）和 `net.data`（权重），浮点推理能重现基准 |
| 输入说明 `.yml`、校准样本清单 `.txt` | `quantize` 观察代表性样本的数值范围，计算整数刻度和零点 | 得到 `.quantize` 参数文件，在独立验证集上仍达到任务指标 |
| 图、权重和 `.quantize` | `export ovxlib` 面向 A733 编译 | 生成 `network_binary.nb`，核对目标芯片、输入输出格式，再用模拟器执行 |
| `.nb`、输入样例、期望输出 | 准备部署包，交给板端 VIPLite 运行时 | 输出能和开发机基准对上，实板速度和内存要在板上另测 |

<a id="start"></a>

## 1　准备 Ubuntu 工作目录

每个代码框整体复制。以下命令打印本次工作的绝对路径，记下来。以后重开终端时，用 `export WORK='上次打印的绝对路径'` 和 `source "$WORK/env.sh"` 恢复环境。

```bash
export WORK="$(mktemp -d "$HOME/b6-acuity.XXXXXX")"
mkdir -p "$WORK"/{lenet,head,whole,audio/cal,audio/eval,pip-target}
printf '实验目录 %s\n' "$WORK"
```

下面两个小函数可以直接读。`pegasus` 的第一个参数选择实验目录，后面的参数全交给官方工具。`refpy` 负责读数据、跑参考 ONNX 和比较数字。容器中 `/sdk` 是虚拟机上的 SDK，`/models` 是已有模型，`/job` 是刚创建的工作目录。`docker0` 是 Docker 的网桥，执行命令时选择镜像名。

```bash
cat > "$WORK/env.sh" <<'SH'
export IMAGE=ubuntu-npu:v2.0.10.2
export SDK="$HOME/桌面/OrangePi_Zero_3w/Upper_Computer_Project/docker_data/ai-sdk-main"
export BASE="$HOME/zero3w-voice-hub"
export MODEL_DIR="$BASE/models"
export TOOLS="$BASE/source"
export VIV=/root/Vivante_IDE/VivanteIDE5.11.0/cmdtools
export TARGET=VIP9000NANODI_PLUS_PID0X1000003B
export ACUITY=/root/acuity-toolkit-whl-6.30.22/bin
: "${WORK:?先在当前 Bash 设置 WORK 为本次实验目录}"

# 第一个参数是实验子目录，其余参数原样传给官方 pegasus。
pegasus() {
    local subdir="$1"
    shift
    docker run --rm -i --network none \
        -v "$SDK:/sdk:ro" -v "$MODEL_DIR:/models:ro" -v "$WORK:/job" \
        -w "/job/$subdir" -e ACUITY_PATH="$ACUITY" -e VIV_SDK="$VIV" \
        "$IMAGE" bash -ec 'source /sdk/scripts/pegasus_setup.sh v3; exec python3 "$ACUITY_PATH/pegasus.py" "$@"' bash "$@"
}

# 参考模型需要支持 ONNX opset 17 的运行库，安装在实验目录里。
refpy() {
    docker run --rm -i --network none --user "$(id -u):$(id -g)" \
        -v "$WORK:/job" -v "$TOOLS:/tools:ro" -v "$MODEL_DIR:/models:ro" -v "$SDK:/sdk:ro" \
        -w /job -e HOME=/tmp -e PYTHONPATH=/job/pip-target \
        "$IMAGE" python3 "$@"
}
SH
source "$WORK/env.sh"
```

先检查本机工具和输入。`v3` 是 A733 的 SDK 配置，目标标识末尾的 `1000003B` 随后会出现在 NBG 的芯片信息里。镜像标签、ACUITY 版本和 Vivante IDE 版本是三个不同的版本号。

```bash
docker image inspect "$IMAGE" --format '{{.RepoTags}}'
test -r "$SDK/scripts/pegasus_setup.sh" && test -x "$SDK/tools/nbinfo" && echo '找到 SDK'
test -r "$TOOLS/split_projection.py" && test -s "$MODEL_DIR/b6.onnx" && echo '找到 B6'
sha256sum "$MODEL_DIR/b6.onnx"
pegasus lenet import caffe -h | sed -n '1,20p'
```

本机镜像为 `ubuntu-npu:v2.0.10.2`，ACUITY 为 `6.30.22`，Vivante IDE 为 `5.11.0`。项目原始 `b6.onnx` 的 SHA-256 为 `91cd2d59955ae172b70bd766b351a81d16a501a8def3c5970078ffed20f6b0a8`。在另一台机器重做时，修改 `SDK`、`MODEL_DIR`、`TOOLS` 即可。工具脚本在[项目 tools 目录](../tools)。

给参考程序准备依赖。厂商镜像自带的 ONNX Runtime 1.10 读不了本例 B6 的 opset 17。以下命令只把新版参考库放进 `$WORK/pip-target`，`pegasus` 继续使用镜像自带的依赖。首次下载需要联网。

```bash
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$WORK:/job" "$IMAGE" \
    python3 -m pip --disable-pip-version-check install --no-cache-dir --only-binary=:all: \
    --target /job/pip-target --index-url https://pypi.org/simple \
    numpy==1.24.4 onnx==1.15.0 onnxruntime==1.16.3 protobuf==4.25.8
refpy -c 'import numpy, onnx, onnxruntime; print(numpy.__version__, onnx.__version__, onnxruntime.__version__)'
```

最后一行应显示 `1.24.4 1.15.0 1.16.3`。后面的转换和模拟命令都可以离线运行。

<a id="lenet"></a>

## 2　实验一：用完整 LeNet 学会四条官方命令

SDK 自带一个识别手写数字的小模型，数据、标签和预处理配置都在 `models/lenet`。这一节能完整体验 `import → inference → quantize → export`，也能在最短路径上检查自己的环境。

### 2.1　分开校准和验证，再导入

清单每行是图片路径和数字标签。取前 8 张给量化器估计范围，后 2 张留到评估时再看。两份 YAML 只换清单，保留示例的 28×28 灰度输入和 `1/255` 缩放。

```bash
cp -r "$SDK/models/lenet/." "$WORK/lenet/"
cd "$WORK/lenet"
head -n 8 dataset.txt > cal.txt
tail -n 2 dataset.txt > eval.txt
sed 's/path: dataset.txt/path: cal.txt/' lenet_inputmeta.yml > cal.yml
sed 's/path: dataset.txt/path: eval.txt/' lenet_inputmeta.yml > eval.yml
cat eval.txt

pegasus lenet import caffe --model lenet.prototxt --weights lenet.caffemodel \
    --output-model net.json --output-data net.data
test -s net.json && test -s net.data
```

现在应有 `net.json` 和 `net.data`。Caffe 的 `.prototxt` 定义网络，`.caffemodel` 提供训练权重，缺一项就应先检查导入。

### 2.2　保存浮点基准，再校准整数模型

```bash
pegasus lenet inference --model net.json --model-data net.data --device CPU \
    --dtype float32 --iterations 2 --with-input-meta eval.yml \
    --postprocess-file lenet_postprocess_file.yml --output-dir ref-float

pegasus lenet quantize --model net.json --model-data net.data --device CPU \
    --with-input-meta cal.yml --iterations 8 --rebuild \
    --quantizer asymmetric_affine --qtype uint8 --model-quantize net-u8.quantize
test -s net-u8.quantize
```

`--device CPU` 在虚拟机上计算参考结果和校准统计量。`--quantizer asymmetric_affine --qtype uint8` 用缩放系数和零点把实数映射到 0–255。`--iterations 8` 读取 8 个校准样本。输出 `net-u8.quantize` 记录量化参数，原来的 `net.data` 此时仍然保留。

### 2.3　用同一批验证图片检查精度

```bash
pegasus lenet inference --model net.json --model-data net.data --device CPU \
    --dtype quantized --model-quantize net-u8.quantize --iterations 2 \
    --with-input-meta eval.yml --postprocess-file lenet_postprocess_file.yml \
    --output-dir ref-u8
```

```bash
refpy - <<'PY'
from pathlib import Path
import numpy as np

d = Path("/job/lenet")
labels = [int(s.split()[-1]) for s in (d / "eval.txt").read_text().splitlines()]
for group in ("ref-float", "ref-u8"):
    predicted = []
    for i in range(len(labels)):
        f = d / group / f"iter_{i}_output_9_out0_1_10.tensor"
        scores = np.loadtxt(f)
        if scores.size != 10 or not np.isfinite(scores).all():
            raise ValueError(f"第 {i} 张图的输出异常")
        predicted.append(int(np.argmax(scores)))
    print(group, "预测", predicted, "标签", labels)
PY
```

本机结果为 `ref-float 预测 [0, 9]` 和 `ref-u8 预测 [0, 9]`，与这两张留出图片的标签一致。这个检查能发现装错模型、预处理错误或明显量化损失。评价识别准确率时要换更大的独立标注集。

### 2.4　为 A733 编译并检查产物

```bash
pegasus lenet export ovxlib --model net.json --model-data net.data \
    --dtype quantized --model-quantize net-u8.quantize --with-input-meta cal.yml \
    --postprocess-file lenet_postprocess_file.yml --target-ide-project linux64 \
    --optimize "$TARGET" --viv-sdk "$VIV" --pack-nbg-unify --output-path wksp/lenet
test -s wksp_nbg_unify/network_binary.nb
"$SDK/tools/nbinfo" -a wksp_nbg_unify/network_binary.nb > nbinfo.txt
sha256sum wksp_nbg_unify/network_binary.nb
grep -Ei '0x1000003b|Data Format|Quantization Format' nbinfo.txt
```

`--dtype quantized` 将刚才的量化参数用于导出，`--optimize "$TARGET"` 选择 A733 目标。`--target-ide-project linux64` 选择配套的主机示例工程。`--pack-nbg-unify` 将编译图和权重打包，这版 SDK 把最终文件写入与 `wksp` 同级的 `wksp_nbg_unify`。

**检查点**　本机 LeNet 的 NBG 为 **443,144 字节**，输入为 UINT8，输出为 FP16。可见同一个模型的输入输出类型可以不同。你已经完成一个模型的整网量化和格式转换。

<a id="voice"></a>

## 3　实验二：把真正的 B6 声纹投影转成 INT8

### 3.1　先弄清网络吃什么、吐什么

本项目用作者发布的 `b6-vb2+vox2+cnc2_v0-lm.pt` 中文训练权重，虚拟机里保存为 `models/b6.pt`。已导出的 `b6.onnx` 接收 `waveform`，形状为 `[1,51200]` 的 float32 张量。一行是 16 kHz 单声道录音的 3.2 秒，PCM16 采样值除以 32768。输出 `embedding` 有 192 个实数，方向用于比对说话人。权重只定义学到的参数，推理还需要对应网络和相同的声音预处理。[作者的模型与权重](https://github.com/PalabraAI/redimnet2/releases/tag/v1.0.0)

```bash
refpy - <<'PY'
import onnx
from collections import Counter

model = onnx.load("/models/b6.onnx")
onnx.checker.check_model(model)
for port in list(model.graph.input) + list(model.graph.output):
    shape = [d.dim_value or d.dim_param for d in port.type.tensor_type.shape.dim]
    print(port.name, onnx.TensorProto.DataType.Name(port.type.tensor_type.elem_type), shape)
print("opset", [(v.domain or "ai.onnx", v.version) for v in model.opset_import])
print("节点数", len(model.graph.node), "归一化节点", Counter(n.op_type for n in model.graph.node)["LayerNormalization"])
PY
```

本机打印 `waveform FLOAT [1, 51200]`、`embedding FLOAT ['Gemmembedding_dim_0', 192]` 和 opset 17。输出第一维在图里保留了符号名，实际送入一个窗口时会得到一行 192 个数。完整图有 1,744 个节点，其中 12 个是 `LayerNormalization`。手里只有 PyTorch 权重时，可先做[从训练权重开始](#pytorch)。

### 3.2　尝试整网导入，找到拆分位置

```bash
if pegasus whole import onnx --model /models/b6.onnx --inputs waveform \
    --input-size-list 51200 --outputs embedding --output-model net.json --output-data net.data \
    > "$WORK/whole/import.log" 2>&1 && test -s "$WORK/whole/net.json" && test -s "$WORK/whole/net.data"; then
    echo '当前版本已能导入整网，可以继续验证整网的浮点输出'
else
    tail -n 14 "$WORK/whole/import.log"
fi
```

在这版 ACUITY 上，完整 B6 在 `BroadcastOp._align_layernorm_data` 报 `IndexError: list index out of range`。这是导入优化器在对齐 LayerNorm 的轴和常量时遇到的问题，此时尚未开始校准。项目以前用 opset 13 导出也在同一阶段遇错。换 SDK 或等价改写归一化之后，应重新和原始浮点输出对照。

这次保留前段在 CPU 上执行，由 NPU 计算最后一层已训练投影。对每个窗口，前段得到 4032 个数，投影计算 `y = Wx + b` 得到 192 维声纹。脚本把这一层写成等价的 1×1 卷积，以便转换器识别。权重和偏置直接从原 B6 取出。[拆分脚本](../tools/split_projection.py)

```bash
refpy /tools/split_projection.py speaker /models/b6.onnx /job/head/head.onnx \
    --prefix /job/head/prefix.onnx
```

看到 `speaker inputs=4032 outputs=192` 即取到了真实投影。`prefix.onnx` 的输入仍是波形，`head.onnx` 的输入已变成 `[1,4032,1,1]` 的特征。给后者校准时，先用前段计算特征。

### 3.3　用公开录音做两份数据

先用固定样例复现数字，之后再换成自己的录音。一段录音给校准，另一段独立录音给验证。网络不稳定时，也可以在电脑下载这两个同名文件，通过 SFTP 放入下列 `cal`、`eval` 目录，再执行校验。[公开录音出处](https://github.com/k2-fsa/sherpa-onnx/releases/tag/speaker-segmentation-models)

```bash
release=https://github.com/k2-fsa/sherpa-onnx/releases/download/speaker-segmentation-models
curl -fL --retry 3 "$release/0-four-speakers-zh.wav" -o "$WORK/audio/cal/0-four-speakers-zh.wav"
curl -fL --retry 3 "$release/1-two-speakers-en.wav" -o "$WORK/audio/eval/1-two-speakers-en.wav"
(cd "$WORK/audio" && sha256sum -c - <<'SUM'
bedf036caed208386c67b4ef4b11f83d74dd0d420b102163a1c33cd09cde7010  cal/0-four-speakers-zh.wav
f1c877dc01595e28be7147bf2fe38e5268147a868bf3fdb5c37b97f5940e21f3  eval/1-two-speakers-en.wav
SUM
)
```

下一段保存为 `prepare.py`，只在虚拟机运行。它检查 WAV 格式、换算幅度、按 3.2 秒切窗、运行前段并生成两份样本清单。每个验证窗还会跑完整 B6，与拆分前后的浮点声纹比对。重复的完整录音会报错。正式数据应先按录音会话划分，再切窗，以避免相邻片段泄漏到另一组。

<details>
<summary>展开并复制数据准备代码（执行一次）</summary>

```bash
cat > "$WORK/prepare.py" <<'PY'
from pathlib import Path
import hashlib
import wave

import numpy as np
import onnxruntime as ort

root = Path("/job")
head = root / "head"
session_options = ort.SessionOptions()
session_options.intra_op_num_threads = 1
session_options.inter_op_num_threads = 1

# 输入为 ONNX 文件路径，返回只用一个 CPU 线程的参考会话。
def session(path):
    return ort.InferenceSession(str(path), session_options, providers=["CPUExecutionProvider"])

# 输入为两组非零声纹，返回方向相似度，用来检查拆图前后的差异。
def cosine(a, b):
    a, b = a.ravel().astype(np.float64), b.ravel().astype(np.float64)
    scale = np.linalg.norm(a) * np.linalg.norm(b)
    if not np.isfinite(scale) or scale <= 0:
        raise ValueError("声纹为零或含非有限值")
    return float(np.dot(a, b) / scale)

full = session("/models/b6.onnx")
prefix = session(head / "prefix.onnx")
projection = session(head / "head.onnx")
seen = set()
for group in ("cal", "eval"):
    folder = head / group
    folder.mkdir(exist_ok=True)
    features = []
    for wav_path in sorted((root / "audio" / group).glob("*.wav")):
        with wave.open(str(wav_path), "rb") as wav:
            if (wav.getnchannels(), wav.getframerate(), wav.getsampwidth(), wav.getcomptype()) != (1, 16000, 2, "NONE"):
                raise ValueError(f"{wav_path} 需要 16 kHz、单声道、PCM16 WAV")
            raw = wav.readframes(wav.getnframes())
        digest = hashlib.sha256(raw).digest()
        if digest in seen:
            raise ValueError(f"发现重复录音 {wav_path}")
        seen.add(digest)
        audio = np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0
        # 每个完整的 3.2 秒窗口生成一个样本，练习时丢弃不足一个窗的尾部。
        for offset in range(0, audio.size - 51200 + 1, 51200):
            window = audio[offset:offset + 51200].reshape(1, 51200)
            pooled = prefix.run(None, {"waveform": window})[0].reshape(1, 4032, 1, 1)
            index = len(features)
            name = f"{group}/{index:04d}.npy"
            np.save(head / name, pooled)
            features.append(name)
            if group == "eval":
                expected = full.run(None, {"waveform": window})[0]
                scores = projection.run(None, {"features": pooled})[0]
                if cosine(expected, scores) < 0.9999:
                    raise ValueError("浮点拆图与原模型的声纹不一致")
                np.save(folder / f"ref-{index:04d}.npy", expected.reshape(192))
    if not features:
        raise ValueError(f"{group} 目录需要至少一段满 3.2 秒的有效录音")
    (head / f"{group}.txt").write_text("".join(name + "\n" for name in features))
    print(f"{group}: {len(features)} 个窗口")
PY
```

</details>

```bash
refpy /job/prepare.py
wc -l "$WORK/head/cal.txt" "$WORK/head/eval.txt"
head -n 2 "$WORK/head/cal.txt"
```

样例得到 **17 个校准窗口、5 个验证窗口**，每行路径指向一个特征 `.npy`。不足 3.2 秒的尾部在这次练习中跳过。真实部署应按业务的取窗策略准备不同人声、声量、停顿和眼镜拾音环境。公开样例的这点数据只用来跑通工具链。

### 3.4　导入投影，告诉 ACUITY 怎样读取特征

```bash
pegasus head import onnx --model head.onnx --inputs features \
    --input-size-list 4032,1,1 --outputs scores --output-model net.json --output-data net.data
test -s "$WORK/head/net.json" && test -s "$WORK/head/net.data" && echo '投影已导入'
```

`--inputs features` 和 `--outputs scores` 是投影 ONNX 的端口名。这个 importer 的 `--input-size-list 4032,1,1` 省略最前面的 batch=1。输入 YAML 的 `shape` 则写完整四维。YAML 的 `lid` 要指向导入后 `net.json` 里的输入层名，可能与 ONNX 端口名不同。

<details>
<summary>展开并复制输入配置生成代码（执行一次）</summary>

```bash
cat > "$WORK/meta.py" <<'PY'
import json
import sys
from pathlib import Path
import yaml

name, layout, dimensions = sys.argv[1:]
head = Path("/job") / name
shape = [int(value) for value in dimensions.split(",")]
layers = json.loads((head / "net.json").read_text())["Layers"]
inputs = [name for name, layer in layers.items() if layer["op"].lower() == "input"]
if len(inputs) != 1:
    raise ValueError("本例需要一个输入端口")
for group in ("cal", "eval"):
    meta = yaml.safe_load(Path("/sdk/models/lenet/lenet_inputmeta.yml").read_text())
    db = meta["input_meta"]["databases"][0]
    db["path"] = f"{group}.txt"
    port = db["ports"][0]
    port.update(lid=inputs[0], category="undefined", dtype="float32",
                layout=layout, shape=shape,
                preprocess={"preproc_node_params": {
                    "add_preproc_node": False, "preproc_type": "TENSOR"}})
    (head / f"{group}.yml").write_text(yaml.safe_dump(meta))
PY
```

</details>

```bash
refpy /job/meta.py head nchw 1,4032,1,1
cd "$WORK/head"
cal_count=$(wc -l < cal.txt)
eval_count=$(wc -l < eval.txt)
cat cal.yml
```

检查 `path` 指向 `cal.txt` 或 `eval.txt`，`shape` 对应 `[1,4032,1,1]`，预处理使用 `TENSOR`。这些 `.npy` 已经在正确的数值域中，不能再应用图片的缩放或减均值。

### 3.5　先运行浮点，再做逐通道 INT8 校准

```bash
pegasus head inference --model net.json --model-data net.data --device CPU \
    --dtype float32 --with-input-meta eval.yml --iterations "$eval_count" \
    --postprocess dump_results --output-dir ref-float

pegasus head quantize --model net.json --model-data net.data --device CPU \
    --with-input-meta cal.yml --iterations "$cal_count" --rebuild \
    --quantizer perchannel_symmetric_affine --qtype int8 --model-quantize net-pcq.quantize
test -s net-pcq.quantize
```

`perchannel_symmetric_affine` 为权重的不同通道计算各自的刻度，`--qtype int8` 选有符号 8 位。`--rebuild` 根据这次的校准输入重新统计。实际输入输出端口还要查看导出的元数据，本次两端都是带零点的 INT8。

在相同的 5 个留出窗口上运行量化图，再将每个结果与完整浮点 B6 的 192 维输出逐一比较。`.tensor` 是还原到实数域的结果，`.qnt.tensor` 是整数码值。

```bash
pegasus head inference --model net.json --model-data net.data --device CPU \
    --dtype quantized --model-quantize net-pcq.quantize --with-input-meta eval.yml \
    --iterations "$eval_count" --postprocess dump_results --output-dir ref-pcq
```

```bash
refpy - <<'PY'
from pathlib import Path
import numpy as np

base = Path("/job/head")
count = len((base / "eval.txt").read_text().splitlines())
if not count:
    raise ValueError("验证清单为空")
for group in ("ref-float", "ref-pcq"):
    similarities = []
    for i in range(count):
        # .tensor 是还原到实数域的输出，.qnt.tensor 保存整数码值。
        files = list((base / group).glob(f"iter_{i}_*_1_192_1_1.tensor"))
        if len(files) != 1:
            raise ValueError(f"第 {i} 个窗口的输出文件数为 {len(files)}")
        a = np.load(base / "eval" / f"ref-{i:04d}.npy").astype(np.float64)
        b = np.loadtxt(files[0], dtype=np.float64).reshape(192)
        norm = np.linalg.norm(a) * np.linalg.norm(b)
        if not np.isfinite(norm) or norm <= 0:
            raise ValueError("输出退化，检查输入单位和校准范围")
        similarities.append(np.dot(a, b) / norm)
    print(group, "窗口数", count, "最小余弦", round(min(similarities), 7),
          "平均余弦", round(float(np.mean(similarities)), 7))
PY
```

| 与完整 B6 比较 | 验证窗 | 最低余弦 | 平均余弦 |
| --- | ---: | ---: | ---: |
| ACUITY 浮点投影 | 5 | 1.0000000 | 1.0000000 |
| ACUITY INT8 投影 | 5 | 0.9998543 | 0.9998707 |

这里比较的是**同一段音频经过两种实现的输出**。如果目的是认人，还需要在独立多人录音上比较同人、异人得分，并记录误认和拒识。上表的余弦不能直接设成认人阈值。

### 3.6　导出 NBG，检查数据类型和芯片

```bash
pegasus head export ovxlib --model net.json --model-data net.data \
    --dtype quantized --model-quantize net-pcq.quantize --with-input-meta cal.yml \
    --target-ide-project linux64 --optimize "$TARGET" --viv-sdk "$VIV" \
    --pack-nbg-unify --output-path wksp/head
test -s wksp_nbg_unify/network_binary.nb
"$SDK/tools/nbinfo" -a wksp_nbg_unify/network_binary.nb > nbinfo.txt
sha256sum wksp_nbg_unify/network_binary.nb
stat -c '%n %s bytes' head.onnx net-pcq.quantize wksp_nbg_unify/network_binary.nb
grep -Ei '0x1000003b|Data Format|TF Scale|TF Zeropoint' nbinfo.txt
```

本次 `head.onnx` 为 **3,097,559 字节**，量化参数为 **12,197 字节**，编译后的投影 NBG 为 **654,856 字节**。前段 ONNX 另占 **48,083,839 字节**，计算整体部署占用时要加上它。`nbinfo` 给出输入 INT8、scale 约 0.017656、零点 4，输出 INT8、scale 约 0.040066、零点 −1。换校准数据后请读自己的 `nbg_meta.json`，里面保存了更完整的精度。

### 3.7　让厂商模拟器实际加载刚编译的 `.nb`

前面 `inference` 验证的是 ACUITY 图。现在取第一个留出窗口，编译 SDK 随 NBG 生成的 x86 示例，加载**最终交付文件**再推理。`.tensor` 在这里是每行一个十进制实数的文本，生成的示例读取后按输入端口格式转换。

```bash
refpy - <<'PY'
import numpy as np
from pathlib import Path

base = Path("/job/head")
np.savetxt(base / "sample.tensor", np.load(base / "eval/0000.npy").ravel(), fmt="%.9g")
PY
```

```bash
docker run --rm --network none -v "$SDK:/sdk:ro" -v "$WORK:/job" \
    -w /job/head/wksp_nbg_unify -e VIV_SDK="$VIV" "$IMAGE" bash -ec '
    source /sdk/scripts/pegasus_setup.sh v3
    export VIVANTE_SDK_DIR="$VIV_SDK/vsimulator"
    export LD_LIBRARY_PATH="$VIVANTE_SDK_DIR/lib:$VIVANTE_SDK_DIR/lib/x64_linux:$VIVANTE_SDK_DIR/lib/x64_linux/vsim:$VIV_SDK/common/lib:${LD_LIBRARY_PATH:-}"
    make -f makefile.linux -j2 USE_IDE_LIB=1
    ./head network_binary.nb /job/head/sample.tensor
'
```

```bash
refpy - <<'PY'
from pathlib import Path
import json
import numpy as np

head = Path("/job/head")
compiled = head / "wksp_nbg_unify"
meta = json.loads((compiled / "nbg_meta.json").read_text())
out = next(iter(meta["Outputs"].values()))["quantize"]
raw = np.fromfile(compiled / "output0_1_1_192_1.dat", dtype=np.int8)
ref = np.load(head / "eval/ref-0000.npy").astype(np.float64)
if raw.size != 192 or out["qtype"] != "i8":
    raise ValueError("输出类型或长度与投影模型不符")
v = (raw.astype(np.float64) - out["zero_point"]) * out["scale"]
cos = np.dot(ref, v) / (np.linalg.norm(ref) * np.linalg.norm(v))
print(f"编译后 NBG 和完整浮点模型的余弦 {cos:.7f}")
PY
```

本机模拟器得到 192 字节的原始 INT8 输出。按输出端口的 `实数 = (码值 − 零点) × scale` 还原后，与完整 B6 同一窗口的余弦为 **0.9998806**。这一步检查了编译产物、端口方向和数据解释。模拟器耗时不能用来估算香橙派上的延迟。

<a id="your-model"></a>

## 4　换成自己的模型

先按下表填写你自己模型的资料。能对着一份新模型填出右栏，再走完浮点验证、整数验证和 NBG 检查，就可以独立复用这套工具链。

| 要弄清的东西 | B6 投影示例 | 你的模型从哪里查 |
| --- | --- | --- |
| 原模型和端口 | ONNX，`features → scores` | 原框架的导出程序、ONNX 输入/输出名称和 opset |
| 一次喂多少数据 | 一个样本，NCHW `[1,4032,1,1]` | 训练代码中的形状、batch、轴顺序和固定窗口 |
| 数值代表什么 | 前段输出的 float32 特征 | 音频的采样率和单位，图片的 RGB/BGR、缩放与均值，传感器的单位。核对预处理在图内还是图外 |
| 哪些样本用于校准 | 训练投影的真实输入 | 从实际场景覆盖常见值和极端值，同一会话留在一组。冻结一份独立验证集 |
| 按什么判断可用 | 同一音频的向量余弦、人物误认和拒识 | 分类看标注集 Top-1，回归看误差，中文转写看字符错误率。转换前记录原模型分数，并按业务定允许下降量 |
| 给哪个设备执行 | A733 v3、VIPLite v2.0 | SDK 的目标 PID、板端驱动、运行库与应用端口类型 |

### 4.1　准备一个能迁移的练习目录

下面的模板适用于**单输入、固定四维 NCHW、batch=1、float32 输入，以及一个固定长度的向量输出**。第一次可以用刚做过的 B6 投影演练，目录和文件都准备好了。

```bash
mkdir -p "$WORK/custom"/{cal,eval}
cp "$WORK/head/head.onnx" "$WORK/custom/model.onnx"
cp "$WORK/head/cal/"[0-9]*.npy "$WORK/custom/cal/"
cp "$WORK/head/eval/"[0-9]*.npy "$WORK/custom/eval/"
```

换自己的模型时，同样新建干净目录，把 `custom/model.onnx` 换成自己的模型。如果 ONNX 引用外部权重，按原相对路径一并复制。用训练或推理时的前处理，把**每条完整输入张量**存成一个 `.npy`，分别放入 `custom/cal/` 和 `custom/eval/`。例如图像模型需要 `[1,3,H,W]` 时，先做与训练相同的读图、缩放和通道变换，再保存 `np.save(目标路径, tensor.astype(np.float32))`。已有特征输入模型可直接保存原特征。每次换模型应从空实验目录开始，避免残留旧特征或评估输出。

<details>
<summary>展开并复制通用的输入检查和浮点参考程序（执行一次）</summary>

```bash
cat > "$WORK/custom_inputs.py" <<'PY'
import hashlib
import shlex
from pathlib import Path

import numpy as np
import onnx
import onnxruntime as ort

root = Path("/job/custom")
onnx.checker.check_model(str(root / "model.onnx"))
opts = ort.SessionOptions()
opts.intra_op_num_threads = 1
session = ort.InferenceSession(str(root / "model.onnx"), opts, providers=["CPUExecutionProvider"])
if len(session.get_inputs()) != 1 or len(session.get_outputs()) != 1:
    raise ValueError("本练习模板需要单输入、单输出")
port = session.get_inputs()[0]
output = session.get_outputs()[0]
shape = port.shape
if port.type != "tensor(float)" or len(shape) != 4 or shape[0] != 1 or not all(
        isinstance(n, int) and n > 0 for n in shape):
    raise ValueError(f"本模板针对固定四维、batch=1 的 float32 输入，当前为 {port.type} {shape}")
if sum(isinstance(n, int) and n > 1 for n in output.shape) != 1 or any(
        not isinstance(n, int) or n < 1 for n in output.shape):
    raise ValueError(f"此比较程序需要一个固定长度的向量输出，当前为 {output.shape}")
print("输入", port.name, shape, "输出", output.name, output.shape)
values = {"INPUT": port.name, "OUTPUT": output.name, "FULL_SHAPE": ",".join(map(str, shape)),
          "IMPORT_SHAPE": ",".join(map(str, shape[1:]))}
(root / "ports.env").write_text("".join(f"{k}={shlex.quote(v)}\n" for k, v in values.items()))
(root / "reference").mkdir(exist_ok=True)
cal_hashes = set()
for group in ("cal", "eval"):
    paths = sorted((root / group).glob("*.npy"))
    if not paths:
        raise ValueError(f"{group} 需要至少一个真实输入张量")
    for index, path in enumerate(paths):
        a = np.load(path, allow_pickle=False)
        if list(a.shape) != shape or a.dtype != np.float32 or not np.isfinite(a).all():
            raise ValueError(f"{path.name} 的形状、dtype 或数值不符合 ONNX")
        digest = hashlib.sha256(a.tobytes()).digest()
        if group == "cal":
            cal_hashes.add(digest)
        else:
            if digest in cal_hashes:
                raise ValueError(f"{path.name} 同时出现在校准集")
            y = session.run([output.name], {port.name: a})[0]
            np.save(root / "reference" / f"{index:04d}.npy", y.ravel())
    (root / f"{group}.txt").write_text("".join(str(p.relative_to(root)) + "\n" for p in paths))
PY
```

</details>

这段程序从自己的 ONNX 读出端口名和形状，逐条核对样本，生成 `ports.env`、两份输入清单和每个验证样本的 ONNX 参考输出。以下命令复用第 3.4 节建好的 `meta.py` 生成 YAML。执行 `import` 后若产物缺失，停在该步查看错误。

```bash
refpy /job/custom_inputs.py
cd "$WORK/custom"
source ./ports.env
pegasus custom import onnx --model model.onnx --inputs "$INPUT" \
    --input-size-list "$IMPORT_SHAPE" --outputs "$OUTPUT" --output-model net.json --output-data net.data
test -s net.json && test -s net.data
refpy /job/meta.py custom nchw "$FULL_SHAPE"
cal_count=$(wc -l < cal.txt)
eval_count=$(wc -l < eval.txt)
pegasus custom inference --model net.json --model-data net.data --device CPU --dtype float32 \
    --iterations "$eval_count" --with-input-meta eval.yml --postprocess dump_results --output-dir ref-float
pegasus custom quantize --model net.json --model-data net.data --device CPU \
    --with-input-meta cal.yml --iterations "$cal_count" --rebuild \
    --quantizer perchannel_symmetric_affine --qtype int8 --model-quantize net-pcq.quantize
pegasus custom inference --model net.json --model-data net.data --device CPU --dtype quantized \
    --model-quantize net-pcq.quantize --iterations "$eval_count" --with-input-meta eval.yml \
    --postprocess dump_results --output-dir ref-pcq
```

<details>
<summary>展开并复制量化前后的数值比较程序（执行一次）</summary>

```bash
cat > "$WORK/custom_check.py" <<'PY'
from pathlib import Path
import json
import numpy as np

root = Path("/job/custom")
layers = json.loads((root / "net.json").read_text())["Layers"]
out, = [name.replace("/", "_") for name, layer in layers.items() if layer["op"].lower() == "output"]
for group in ("ref-float", "ref-pcq"):
    errors, similarities = [], []
    for i, reference in enumerate(sorted((root / "reference").glob("*.npy"))):
        y = np.load(reference).astype(np.float64).ravel()
        files = [p for p in (root / group).glob(f"iter_{i}_{out}_out0_*.tensor")
                 if not p.name.endswith(".qnt.tensor")]
        if len(files) != 1:
            raise ValueError(f"请核对输出层名 {out} 与 {group} 的文件名")
        z = np.loadtxt(files[0], dtype=np.float64).ravel()
        if y.size != z.size or not np.isfinite(z).all() or not np.isfinite(y).all():
            raise ValueError("输出元素数或数值异常")
        errors.append(np.mean(np.abs(y - z)))
        norm = np.linalg.norm(y) * np.linalg.norm(z)
        if norm > 0:
            similarities.append(np.dot(y, z) / norm)
    print(group, "样本数", len(errors), "平均绝对误差", np.mean(errors),
          "最低余弦", min(similarities) if similarities else "零向量，无定义")
PY
```

</details>

```bash
refpy /job/custom_check.py
```

先看 `ref-float` 与原始 ONNX 是否相符，再解释 `ref-pcq` 多出来的误差。有类别标签的分类模型还应在这批样本上比较原模型和整数模型各自识别对了几个。在本机拿 B6 投影演练，浮点和 INT8 输出相对 ONNX 的平均绝对误差分别约为 `0.00000032` 和 `0.01694`。在你自己的任务指标达标后再编译。

```bash
pegasus custom export ovxlib --model net.json --model-data net.data --dtype quantized \
    --model-quantize net-pcq.quantize --with-input-meta cal.yml --target-ide-project linux64 \
    --optimize "$TARGET" --viv-sdk "$VIV" --pack-nbg-unify --output-path wksp/custom
test -s "$WORK/custom/wksp_nbg_unify/network_binary.nb"
"$SDK/tools/nbinfo" -a "$WORK/custom/wksp_nbg_unify/network_binary.nb" > "$WORK/custom/nbinfo.txt"
grep -Ei '0x1000003b|Data Format|Quantization Format' "$WORK/custom/nbinfo.txt"
```

你得到的交付文件是 `$WORK/custom/wksp_nbg_unify/network_binary.nb`。继续按第 3.7 节验证自己的 NBG 时，把示例程序名 `./head` 换成导出名 `./custom`，并换成自己的多个留出样本。输出的文件名、维数、整数类型、刻度和零点，都以自己生成的 `nbg_meta.json` 和 `nbinfo.txt` 为准。

### 4.2　遇到不同模型时从哪一步改

| 你的模型 | 具体怎么改 | 先验证什么 |
| --- | --- | --- |
| 只有 PyTorch 权重 | 用原模型类加载参数，设 `eval()`，用一条真实格式的输入导出 ONNX。可先照文末的 B6 权重练一次 | 同一输入的 PyTorch 输出与 ONNX Runtime 输出 |
| 单张图片，准备用 JPG 做校准 | 从第 2 节的图片 YAML 起步，按训练配置改宽高、通道、均值和 scale。若已预处理好 `.npy`，使用第 4.1 节的张量路径 | 对同一张图片逐项核对送入网络的值，避免做两次归一化 |
| 可变长语音、序列或多输入 | 按真实使用场景确定固定窗、padding 和 mask 的语义。多输入各配一个端口，把同一条样本的各输入按 SDK 端口顺序绑定。用 `pegasus custom import onnx -h` 查当前版本的多输入语法 | 同一真实样本的各输入要同时对齐，每个输出分别与原模型比较 |
| 检测、分割或多个输出 | 另写比较程序，按输出名还原布局和后处理，不能直接使用本节的单向量比较程序 | 先比较各输出张量，再用标注集计算检测或分割指标 |
| 某个算子无法导入 | 保留最早的报错和输入形状，先检查导出版本、轴和常量，再尝试等价替换或沿真实中间张量拆图 | 替换前后逐样本浮点对照，拆图时用上一段真实输出做下一段输入 |
| 浮点正常、INT8 失准 | 先核对校准样本分布、预处理和饱和情况，补充代表性样本。必要时比较不同量化方案，或让敏感层保留浮点 | 在同一份独立验证集上对照。记录数值误差与业务指标，而后再测真机速度 |

建议为每次练习记下原模型 SHA-256、SDK/ONNX 版本、输入布局、数据清单、量化命令、NBG 指纹及两组验证结果。以后更新模型或换板子时，可以定位差异发生在哪一步。

<a id="deploy"></a>

## 5　从虚拟机产物到部署包

**先认清现有上位机接受的格式。** 项目当前的 C 后端只接受没有量化参数的 FP16 输入输出。第 3 节导出的 INT8 NBG 需要能读取 INT8 端口及其量化参数的运行程序，直接覆盖上位机的 `speaker-head.nb` 会被拒绝。下表对应两种实际用途。[后端端口检查](../spa/plugins/viplite/vip_backend.c) · [当前模型与服务部署](A733_VOICE_NPU.md)

| 目的 | 运行对象 | 准备的文件 |
| --- | --- | --- |
| 学会整数模型转换和部署 | 厂商模拟器，或在板上独立运行厂商 `vpm_run` | 本教程的 INT8 NBG、测试输入和参考输出 |
| 使用项目当前的上位机做录音识人 | 板端 C 应用、ONNX Runtime 和 VIPLite | 与原权重匹配的完整 B6、`prefix.onnx`、FP16 `speaker-head.nb` 及配置 |

### 5.1　把 INT8 样例打包（Ubuntu，可离线完成）

该包只含投影、一个已量化的公开样例输入、完整浮点参考、端口元数据和小型 VIPLite 测试程序所需文件。`input_0.dat` 来自第 3.7 节，是模拟器实际喂入的 4032 字节。用 SHA-256 验证传输前后文件完全相同。

```bash
mkdir -p "$WORK/board-pack/vip"
cp "$WORK/head/wksp_nbg_unify/network_binary.nb" "$WORK/board-pack/head-pcq.nb"
cp "$WORK/head/wksp_nbg_unify/input_0.dat" "$WORK/board-pack/input_0.dat"
cp "$WORK/head/wksp_nbg_unify/nbg_meta.json" "$WORK/board-pack/"
cp "$SDK/examples/vpm_run/vpm_run.c" "$WORK/board-pack/"
vip="$SDK/viplite-tina/lib/aarch64-none-linux-gnu/v2.0"
cp -r "$vip/inc" "$WORK/board-pack/vip/"
cp "$vip/libVIPhal.so" "$vip/libNBGlinker.so" "$WORK/board-pack/vip/"
refpy - <<'PY'
from pathlib import Path
import numpy as np

root = Path("/job")
np.savetxt(root / "board-pack/expected.txt",
           np.load(root / "head/eval/ref-0000.npy").ravel(), fmt="%.9g")
PY
cd "$WORK/board-pack"
printf '[network]\n./head-pcq.nb\n[input]\n./input_0.dat\n' > sample.txt
find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
sha256sum -c SHA256SUMS
```

### 5.2　以后需要时在板端独立验证（可选）

这一节提供将来可运行的命令，本次只在 Ubuntu 验证到打包和校验。需要 Linux arm64 板端具备 A733 NPU 驱动、设备访问权限和 GCC。模拟器生成的 x86 程序留在 Ubuntu。输入板子的 SSH 用户和地址后，下面的命令会新建一个独立目录。

```bash
# 在 Ubuntu 虚拟机执行
read -rp '香橙派的 用户名@地址：' BOARD_SSH
BOARD_DIR=$(ssh "$BOARD_SSH" 'mktemp -d "$HOME/b6-int8-test.XXXXXX"')
if test -n "$BOARD_DIR"; then scp -r "$WORK/board-pack/." "$BOARD_SSH:$BOARD_DIR/"; fi
printf '板上目录 %s\n' "$BOARD_DIR"
```

接下来才在香橙派 SSH 终端操作。输入上一步打印的板上目录。这里按 SDK A733 v2.0 示例编译 `vpm_run`，会生成仅用于这一次验证的可执行文件。`--save_txt 1` 让它把还原为浮点数的结果写成 `output_0.txt`。

```bash
# 可选板端，在香橙派终端执行
read -rp '粘贴板上目录：' BOARD_DIR
cd "$BOARD_DIR" &&
sha256sum -c SHA256SUMS &&
cc -O2 -DNPU_SW_VERSION=2 -DSAVE_OUTPUT_TXT_FILE -I./vip/inc vpm_run.c \
    -L./vip -Wl,-rpath,'$ORIGIN/vip' -Wl,-rpath-link,./vip -lNBGlinker -lVIPhal -lm -o vpm_run &&
./vpm_run -s sample.txt --save_txt 1
```

```bash
paste expected.txt output_0.txt | awk '
    NF != 2 {bad=1; next}
    {dot+=$1*$2; a+=$1*$1; b+=$2*$2; n++}
    END {if(bad || n!=192 || a<=0 || b<=0) exit 1;
         printf "输出维数 %d，余弦 %.7f\n",n,dot/sqrt(a*b)}'
```

先核对输出有 192 项，再与第 3.7 节的模拟器结果比较。需要测性能时，在板端记录加载、第一次推理、连续推理和整段应用的时间分别是多少。该投影的单次耗时只代表声纹计算的最后一层。

### 5.3　复现项目现用的 FP16 投影（可选）

项目的转换脚本选择 `--dtype float`，本工具链生成的投影端口是 FP16。这条路径不使用整数校准。要按项目原来的接口集成，可以在 Ubuntu 单独生成 FP16 产物并核对两端类型。

```bash
docker run --rm --network none -v "$SDK:/sdk:ro" -v "$TOOLS:/tools:ro" -v "$WORK:/job" \
    "$IMAGE" bash /tools/convert_a733_projection.sh speaker /job/head/head.onnx /job/head/speaker-head-fp16.nb
"$SDK/tools/nbinfo" -a "$WORK/head/speaker-head-fp16.nb" | grep -E 'Data Format|Quantization Format'
```

本机重建的 FP16 NBG 为 1,553,624 字节，SHA-256 与项目已部署版本一致。应用需要完整 B6 的已登记指纹，前段和投影须配套。新导出文件即使数值一致、二进制指纹也可能不同。要替换业务模型时，应先核对模型来源、接口及已有登记数据的模型版本。[模型加载代码](../src/smartglass/voice/voice_embed.c) · [项目使用的模型指纹和安装说明](A733_VOICE_NPU.md)

<a id="pytorch"></a>

## 附录 A　从训练权重开始：亲手导出一次 B6 ONNX

已经有 ONNX 时可直接从第 3.1 节开始。从训练权重起步时，先在虚拟机恢复原网络、核对参数，再导出 ONNX。下面列出的 CPU 版依赖在此虚拟机上重新跑过，独立环境放在工作目录里。下载 PyTorch 及依赖会用到网络和额外磁盘，当前实验的导出环境约占 1.1 GiB。这部分工具只装在开发机。

```bash
sha256sum "$MODEL_DIR/b6.pt"
cat "$TOOLS/upstream.sha"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$WORK:/job" "$IMAGE" \
    python3 -m pip --disable-pip-version-check install --no-cache-dir --only-binary=:all: \
    --index-url https://pypi.org/simple --target /job/bootstrap uv==0.8.22
export UV_CACHE_DIR="$WORK/uv-cache" UV_PYTHON_INSTALL_DIR="$WORK/uv-python"
UV="$WORK/bootstrap/bin/uv"
"$UV" python install --no-bin 3.11
"$UV" venv --python 3.11 "$WORK/export-env"
"$UV" pip install --python "$WORK/export-env/bin/python" --index-url https://download.pytorch.org/whl/cpu \
    'torch==2.6.0+cpu' 'torchaudio==2.6.0+cpu'
"$UV" pip install --python "$WORK/export-env/bin/python" --index-url https://pypi.org/simple \
    numpy==1.26.4 scipy==1.13.1 onnx==1.17.0 onnxruntime==1.20.1
"$WORK/export-env/bin/python" "$TOOLS/export_voiceprint.py" \
    "$TOOLS/PalabraAI-redimnet2-c5bbe0b" "$MODEL_DIR/b6.pt" "$WORK/whole/reexport.onnx"
```

项目中的 `b6.pt` 指纹为 `287365f6f485b19e65e5176554f8f7123bfa8d85185f3d2c040eab51acec9868`，源码版本为 `c5bbe0b76e37df698c403f8844e41304ceab6307`。导出脚本同时运行 PyTorch 和 ONNX Runtime。实测新导出为 51,181,379 字节、输出 192 维，自检余弦 `0.99999994`。这检验了导出过程，在第 3 节仍使用起始 SHA 已知的项目模型。[项目导出脚本](../tools/export_voiceprint.py) · [作者源码](https://github.com/PalabraAI/redimnet2)

换自己的 `.pt` 时，要替换模型类、参数加载、示例输入、输入输出名和评估指标。先保留一小组真实输入及原框架输出。导出后在 ONNX Runtime 读回同一组样本，通过后再给 ACUITY 导入。直接改文件扩展名无法完成转换。

<a id="troubleshooting"></a>

## 附录 B　按症状定位问题

| 现象 | 优先检查 |
| --- | --- |
| 找不到 `pegasus`、`/sdk` 或 Docker 镜像 | 在 Ubuntu 的 Bash 执行 `source "$WORK/env.sh"`，检查 `docker image ls`、`printf '%s\n' "$SDK"`，确认带「桌面」的真实路径与挂载点 |
| ORT 提示不支持 opset、ACUITY 出现依赖版本问题 | 在 `refpy` 中打印版本检查参考库，`pegasus` 保持厂商原环境。训练、参考和官方转换环境分开安装 |
| 导入报 LayerNorm 或 shape 错误 | 从 `import.log` 找首个失败算子，对照原 ONNX 的具体轴和维度。若 `net.json` 或 `net.data` 缺失，在导入步骤排查 |
| 提示找不到输入、输出整数全一样 | 核对 YAML 的 `lid`、相对清单路径、形状、样本范围和 dtype。送给子图的必须是该子图真正接收的特征 |
| 量化推理结果像整数乱码 | 先辨认 `.qnt.tensor`、`.tensor` 和 NBG 的原始字节。用元数据的 dtype、scale、zero point 把码值还原。输入量化公式是 `q = clip(round(x / scale) + zero_point)`，裁剪到实际整数类型的范围 |
| 导出结束找不到 `.nb` 或板端加载报错 | 检查目标目录 `wksp_nbg_unify`、`nbinfo` 的 PID/端口和运行库版本。x86 示例只能在虚拟机运行，arm64 板要用匹配的 VIPLite 运行时 |
| 文件为 root 所有，整理实验目录时权限不足 | 以下命令只修正本次实验目录的所有者，先核实打印的绝对路径。已安装 SDK、原模型及录音目录都应留在工作目录之外 |

```bash
# 只操作开头 mktemp 创建的本次练习目录
work_real=$(realpath -e -- "$WORK")
if [[ "$work_real" == "$HOME"/b6-acuity.* && -f "$work_real/env.sh" ]]; then
    printf '本次实验目录 %s\n' "$work_real"
    docker run --rm --network none -v "$work_real:/job" "$IMAGE" chown -R "$(id -u):$(id -g)" /job
    du -sh "$work_real"
fi
```

保留你需要的 `.nb`、`nbg_meta.json`、校准配置、验证结果和文件校验清单后，可以从文件管理器删除这个实验目录来回收空间。正式录音、校准特征、个人声纹和厂商库保存在自己的开发环境。项目仓库只保存说明和项目代码。

参数以虚拟机所装版本的 `pegasus … -h`、`$SDK/models/lenet`、`$SDK/scripts/pegasus_setup.sh` 和 `$SDK/examples/vpm_run` 为准。同为 A733 的公开示例也给出了 v3 选择、量化和模拟器命令，可交叉查阅。[A733 ACUITY 使用示例](https://docs.radxa.com/en/cubie/a7z/app-dev/npu-dev/cubie-acuity-usage)
