#!/bin/sh
# 用同一个合成 WAV 核对示例的有效输入、损坏文件和参数退出码。
set -eu
example=$1
fixture=$2
work=$(mktemp -d)
trap 'rm -rf -- "$work"' 0
trap 'exit 1' 1 2 15
"$fixture" --fixture "$work/one.wav"
"$example" "$work/one.wav" > "$work/result"
grep -q '样本 16000，时长 1.000 秒' "$work/result"
printf 'RIFF' > "$work/broken.wav"
status=0
"$example" "$work/broken.wav" >/dev/null 2>&1 || status=$?
[ "$status" -eq 1 ]
status=0
"$example" >/dev/null 2>&1 || status=$?
[ "$status" -eq 2 ]
printf '%s\n' 'PASS: read-only WAV example, invalid file and usage'
