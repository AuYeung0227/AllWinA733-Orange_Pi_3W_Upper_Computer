"""板测工具。只在新目录登记样本、运行分析、保存计时，不访问正式人物库。"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import sqlite3
import struct
import subprocess
import time
import wave


# 作用  读取板端 CPU 和 NPU 温区。
# 输入  无。
# 输出  返回可读温区最高摄氏温度，无读数返回 None。
def compute_temperature():
    readings = []
    for zone in Path("/sys/class/thermal").glob("thermal_zone[0-9]*"):
        name = (zone / "type").read_text().lower()
        if "cpu" in name or "npu" in name:
            readings.append(int((zone / "temp").read_text()) / 1000)
    return max(readings) if readings else None


# 作用  测量一条推理命令的端到端耗时与资源占用。
# 输入  命令、运行环境、日志路径及可选的起始温度上限。
# 输出  生成计时日志并返回耗时、峰值内存和阶段计数，运行出错抛出异常。
def run(cmd, env, log, cool_before):
    """GNU time 覆盖子进程从加载到退出；应用内部另外报告每阶段时间。"""
    started = time.monotonic()
    temp = compute_temperature()
    while cool_before is not None:
        if temp is None:
            raise ValueError("本机没有可读的 CPU/NPU 温区，无法按指定起始温度比较")
        if temp <= cool_before:
            break
        if time.monotonic() - started >= 300:
            raise RuntimeError(f"五分钟后温度仍为 {temp:.1f}°C，检查散热后再选择起始条件")
        time.sleep(2)
        temp = compute_temperature()
    wait = time.monotonic() - started
    timing = log.with_suffix(".time")
    with log.open("x") as stream:
        subprocess.run(["/usr/bin/time", "-f", "%e %M", "-o", timing, *cmd],
                       env=env, stdout=stream, stderr=stream, check=True)
    elapsed, rss = timing.read_text().split()
    info = {"wall_s": float(elapsed), "rss_kib": int(rss), "cool_wait_s": round(wait, 2),
            "start_c": temp, "end_c": compute_temperature()}
    text = log.read_text(errors="replace")
    # 超过一个分析窗口时，同一阶段或硬件层会报告多次，整段录音应取各窗口之和。
    phases, layers, buffers = {}, {}, {}
    for phase, ms in re.findall(r"profile phase=(\w+) ms=([.\d]+)", text):
        phases[phase] = phases.get(phase, 0.0) + float(ms)
    for n, ms, layer in re.findall(r"VIPLite runs=(\d+) hardware_ms=([.\d]+) layer=(\d+x\d+)", text):
        row = layers.setdefault(layer, dict(layer=layer, runs=0, driver_ms=0.0))
        row["runs"] += int(n)
        row["driver_ms"] += float(ms)
    for layer, a, b in re.findall(r"profile layer=(\d+x\d+) input_ms=([.\d]+) output_ms=([.\d]+)", text):
        pair = buffers.setdefault(layer, [0.0, 0.0])
        pair[0] += float(a)
        pair[1] += float(b)
    info.update(phase_ms=phases, vip=list(layers.values()), buffer_ms=buffers)
    utterances = re.findall(r"profile cpu_ctc calls=(\d+) frames=(\d+) run_ms=([.\d]+)", text)
    if utterances:
        info["cpu_ctc"] = {
            "calls": sum(int(n) for n, _, _ in utterances),
            "frames": sum(int(n) for _, n, _ in utterances),
            "run_ms": sum(float(ms) for _, _, ms in utterances),
        }
    return info


# 作用  逐项持久化已完成的测量。
# 输入  打开的结果流及一项测量记录。
# 输出  写入并同步一行 JSON，同时打印到终端。
def emit(stream, result):
    line = json.dumps(result, ensure_ascii=False)
    print(line, file=stream, flush=True)
    os.fsync(stream.fileno())  # 每个成功的测量独立落盘，断电后也能找到已完成轮次。
    print(line, flush=True)


# 作用  比较两份声纹向量的方向。
# 输入  两个等维且范数非零的数值序列。
# 输出  返回余弦相似度。
def cosine(a, b):
    return sum(x * y for x, y in zip(a, b)) / math.sqrt(sum(x*x for x in a) * sum(y*y for y in b))


# 作用  检查声明的 CPU 与 NPU 路线是否确实被调用。
# 输入  本次测量统计及后端环境设置。
# 输出  一致时正常返回，硬件计数不匹配时抛出异常。
def verify_layers(info, route):
    """用驱动回执核对每个后端开关，避免误把静默回退计成加速。"""
    shapes = {"SMARTGLASS_VOICE_HEAD": "4032x192", "SMARTGLASS_ASR_ENCODER": "512x512",
              "SMARTGLASS_ASR_HEAD": "512x25055"}
    expected = {shape for key, shape in shapes.items() if key in route}
    runs = {row["layer"]: row["runs"] for row in info["vip"] if row["runs"] > 0}
    if expected != set(runs) or expected != set(info["buffer_ms"]):
        raise ValueError(f"期望硬件层 {sorted(expected)}，实际回执 {runs}；请核对模型和计时库")
    if {"512x512", "512x25055"} <= expected and runs["512x512"] != runs["512x25055"]:
        raise ValueError("同一批转写帧的编码和词表调用数不一致")
    if "SMARTGLASS_ASR_CPU_CTC" in route:
        cpu_ctc = info.get("cpu_ctc", {})
        if cpu_ctc.get("calls", 0) <= 0 or cpu_ctc.get("frames", 0) < cpu_ctc["calls"]:
            raise ValueError("缺少按整句提交 CPU 词表的计数")
        if "512x512" in runs and runs["512x512"] != cpu_ctc["frames"]:
            raise ValueError("NPU 编码步数与整句 CPU 词表处理的步数不一致")


# 作用  按命令行配置执行不同声纹和转写路线的板端测量。
# 输入  通过命令行传入程序、模型、测试数据与输出目录。
# 输出  写出分路线的计时及验证结果。
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("bin-dir", "enroll-wav", "dialogue-wav", "cpu-prefix", "cpu-ctc", "output"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=1)
    parser.add_argument("--cool-before-c", type=float, help="各轮开始前等待 CPU/NPU 最高温降到指定摄氏度，不计入推理耗时")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("至少运行一轮")
    os.umask(0o077)
    out = args.output.resolve()
    speaker = Path(os.environ["SPEAKER_DIR"])
    asr = Path(os.environ["ASR_DIR"])
    b6 = os.environ["VOICE_MODEL"]
    settings = ("SMARTGLASS_VOICE_PREFIX", "SMARTGLASS_VOICE_HEAD", "SMARTGLASS_ASR_PREFIX",
                "SMARTGLASS_ASR_HEAD", "SMARTGLASS_ASR_ENCODER")
    voice_prefix, voice_head, encoder_prefix, npu_ctc, encoder = [os.environ[k] for k in settings]
    base = os.environ.copy()
    for key in (*settings, "SMARTGLASS_ASR_CPU_CTC", "SMARTGLASS_RECORD_DIR", "SMARTGLASS_RECIPE"):
        base.pop(key, None)
    base.update(SMARTGLASS_PROFILE="1", SMARTGLASS_SPEAKER_MODEL=b6)
    npu_voice = dict(SMARTGLASS_VOICE_PREFIX=voice_prefix, SMARTGLASS_VOICE_HEAD=voice_head)
    with wave.open(str(args.enroll_wav), "rb") as w:
        if w.getparams()[:4] != (1, 2, 16000, 320000):
            parser.error("登记输入须为 20 秒、16 kHz、单声道 PCM16 WAV")
    out.mkdir(mode=0o700, parents=True, exist_ok=False)
    sample = out / "sample"
    sample.mkdir()
    shutil.copyfile(args.enroll_wav, sample / "audio.wav")
    voice = args.bin_dir / "smartglass_voice"
    analyze = args.bin_dir / "smartglass_analyze"
    # 四种拆分组合共享相同前处理和解码。Sherpa 全 CPU 另作生产参照。
    cpu_ctc = {"SMARTGLASS_ASR_CPU_CTC": str(args.cpu_ctc.resolve())}
    late = {"SMARTGLASS_ASR_PREFIX": str(args.cpu_prefix.resolve())}
    early = dict(SMARTGLASS_ASR_PREFIX=encoder_prefix, SMARTGLASS_ASR_ENCODER=encoder)
    vip_ctc = {"SMARTGLASS_ASR_HEAD": npu_ctc}
    cases = [
        ("all_cpu", {}), ("old_hybrid", npu_voice | early | vip_ctc),
        ("identity_cpu", early | vip_ctc), ("asr_cpu", npu_voice),
        ("ctc_cpu", npu_voice | early | cpu_ctc), ("ffn_cpu", npu_voice | late | vip_ctc),
        ("split_asr_cpu", npu_voice | late | cpu_ctc),
    ]
    reference = vector = gallery = None
    all_match = True
    with (out / "metrics.jsonl").open("x") as metrics:
        for turn in range(args.rounds):
            # 交替先后顺序。每次登记到全新库，避免命中已有模板。
            for mode in (("cpu", "vip") if turn % 2 == 0 else ("vip", "cpu")):
                root = out / f"enroll-{turn}-{mode}"
                env = base | (npu_voice if mode == "vip" else {})
                subprocess.run([voice, "status", root], env=env, check=True, stdout=subprocess.DEVNULL)
                db = root / ".voicehub" / "index.sqlite"
                with sqlite3.connect(db) as conn:
                    conn.execute("INSERT INTO people(id,name) VALUES(1,'benchmark')")
                    conn.execute("INSERT INTO enrollment(id,person,device,slot,dir,state) "
                                 "VALUES(1,1,'fixture',1,?,'sample')", (str(sample),))
                info = run([voice, "extract", root, b6, asr/"silero_vad.onnx",
                            speaker/"segmentation.int8.onnx", speaker/"campplus-zh-cn.onnx"],
                           env, out / f"enroll-{turn}-{mode}.log", args.cool_before_c)
                with sqlite3.connect(db) as conn:
                    row = conn.execute("SELECT vector FROM voices").fetchone()
                if not row:
                    raise ValueError("样本未通过单人语音质检，不能计为成功登记")
                verify_layers(info, npu_voice if mode == "vip" else {})
                current = struct.unpack("=192f", row[0])
                if vector is None:
                    vector, gallery = current, root
                emit(metrics, dict(task="enrollment", turn=turn, route=mode,
                                   cosine=cosine(vector, current), **info))
            # 固定同一人物库。第二轮逆序，之后轮换起始项以减少顺序偏差。
            order = cases[turn % len(cases):] + cases[:turn % len(cases)]
            if turn % 2:
                order = order[::-1]
            for name, route in order:
                prefix = out / f"dialogue-{turn}-{name}"
                result = prefix.with_suffix(".json")
                env = base | route | {"SMARTGLASS_RECORD_DIR": str(gallery)}
                info = run([analyze, args.dialogue_wav, result, "--asr-dir", asr, "--speaker-dir", speaker,
                            "--threads", "1", "--language", "zh", "--windowed", "yes"],
                           env, prefix.with_suffix(".log"), args.cool_before_c)
                data = json.loads(result.read_text())
                segments = data["segments"]
                fields = ("start_ms", "end_ms", "speaker", "overlap", "person_id", "display_name", "text")
                values = [[s[k] for k in fields] for s in segments]
                digest = hashlib.sha256(json.dumps(values, ensure_ascii=False).encode()).hexdigest()
                if reference is None:
                    reference = digest
                if set(info["phase_ms"]) != {"vad", "diarization", "identity", "asr"}:
                    raise ValueError("未收到完整的分阶段计时，请使用带 SMARTGLASS_PROFILE 的新程序")
                verify_layers(info, route)
                all_match = all_match and digest == reference
                emit(metrics, dict(task="dialogue", turn=turn, route=name, analysis_ms=data["elapsed_ms"],
                                   segments=len(segments), named=sum(s["person_id"] > 0 for s in segments),
                                   matches_cpu=digest == reference, **info))
    if not all_match:
        raise SystemExit("对照发现时间、人物或文字差异；各轮结果仍在输出目录中，请逐段核对")


if __name__ == "__main__":
    main()
