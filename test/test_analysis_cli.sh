#!/bin/sh
# 仅使用合成音频和假模型，覆盖真实 CLI 的文件发布和任务生命周期。
set -eu
program=$1
fixture=$2
root=$(mktemp -d)
pid=
trap 'if [ -n "$pid" ]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" || true; fi; rm -rf -- "$root"' EXIT
trap 'exit 1' HUP INT TERM

"$program" --help | grep -q INPUT.wav
"$fixture" --fixture "$root/input.wav"
mkdir "$root/models with space" "$root/speakers" "$root/empty"
for name in model.int8.onnx tokens.txt silero_vad.onnx; do
    printf 'fixture only\n' > "$root/models with space/$name"
done
for name in segmentation.int8.onnx campplus-zh-cn.onnx; do
    printf 'fixture only\n' > "$root/speakers/$name"
done

# 作用  使用固定测试音频和模型目录运行分析命令。
# 输入  输出路径和本用例追加的命令行选项。
# 输出  把测试结果交由分析程序写出，并传回其退出状态。
analyze()
{
    "$program" "$root/input.wav" "$@" --asr-dir "$root/models with space" --speaker-dir "$root/speakers"
}

analyze "$root/result.json" --language zh >/dev/null
grep -q '"runtime": "synthetic-test-only"' "$root/result.json"
grep -q '"audio_ms": 1000' "$root/result.json"
grep -q '"threads": 1' "$root/result.json"
grep -q '"speaker_count_expected": null' "$root/result.json"
grep -q '"start_ms": 0, "end_ms": 1000, "speaker": "unknown"' "$root/result.json"
SMARTGLASS_ANALYSIS_FIXTURE=four analyze "$root/known.json" --threads 2 --speaker-count 4 >/dev/null
grep -q '"threads": 2' "$root/known.json"
grep -q '"speaker_count_expected": 4' "$root/known.json"
grep -q '"speaker": "unknown"' "$root/known.json"
cp "$root/result.json" "$root/snapshot.json"
if analyze "$root/result.json" >/dev/null 2>&1; then exit 1; fi
cmp "$root/result.json" "$root/snapshot.json"
if "$program" "$root/input.wav" "$root/missing.json" --asr-dir "$root/empty" --speaker-dir "$root/speakers" >/dev/null 2>&1; then exit 1; fi
test ! -e "$root/missing.json"
if analyze "$root/bad-option.json" --threads 5 >/dev/null 2>&1; then exit 1; fi
test ! -e "$root/bad-option.json"
for count in 0 9 4x; do
    if analyze "$root/bad-speaker-count.json" --speaker-count "$count" >/dev/null 2>&1; then exit 1; fi
    test ! -e "$root/bad-speaker-count.json"
done
if SMARTGLASS_ANALYSIS_FIXTURE=failure analyze "$root/failure.json" >/dev/null 2>&1; then exit 1; fi
test ! -e "$root/failure.json"

SMARTGLASS_ANALYSIS_FIXTURE=hold "$program" "$root/input.wav" "$root/held.json" \
    --asr-dir "$root/models with space" --speaker-dir "$root/speakers" >"$root/held.log" 2>&1 &
pid=$!
attempts=0
while ! grep -q fixture-ready "$root/held.log"; do
    kill -0 "$pid"
    attempts=$((attempts + 1))
    test "$attempts" -lt 100
    sleep 0.05
done
if analyze "$root/second.json" >"$root/second.log" 2>&1; then exit 1; fi
grep -q '已有一个语音分析任务' "$root/second.log"
test ! -e "$root/second.json"
kill -TERM "$pid"
if wait "$pid"; then pid=; exit 1; fi
pid=
test ! -e "$root/held.json"
test -z "$(find "$root" -name '*.part.*' -print -quit)"
analyze "$root/retry.json" >/dev/null
test -s "$root/retry.json"

printf '%s\n' 'PASS: analysis CLI missing dependencies, atomic no-overwrite, serialization and cancellation'
