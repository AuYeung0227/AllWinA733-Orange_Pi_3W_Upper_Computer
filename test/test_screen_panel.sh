#!/bin/sh
# 使用人工静音 WAV 和临时目录，测试不需要蓝牙、触摸或 HDMI。
set -eu
program=$1
font=$2
playback_test=$3
work=$(mktemp -d)
trap 'rm -rf -- "$work"' 0
trap 'exit 1' 1 2 15

root="$work/Recordings"
day="$root/2026-12-02"

# 作用  构造面板归档测试所需的一帧静音。
# 输入  无。
# 输出  向标准输出写出 16 kHz 单声道 PCM WAV。
make_wav()
{
    # 标准 44 字节小端 PCM WAV 头，加一帧 640 字节的 16kHz 单声道静音。
    printf 'RIFF\244\002\000\000WAVEfmt \020\000\000\000\001\000\001\000\200\076\000\000\000\175\000\000\002\000\020\000data\200\002\000\000'
    dd if=/dev/zero bs=640 count=1 2>/dev/null
}

for ordinal in 00001 00002 00003 00004 00005 00006; do
    clip="$day/20261202_121000_$ordinal"
    mkdir -p "$clip"
    make_wav > "$clip/audio.wav"
done

# 未完成的、坏文件和符号链接均不能当成已保存录音。
mkdir -p "$day/20261202_121001_00001" "$day/20261202_121002_00001" "$day/20261202_121003_00001"
make_wav > "$day/20261202_121001_00001/audio.wav.pending"
printf 'RIFF' > "$day/20261202_121002_00001/audio.wav"
ln -s "$day/20261202_121000_00001/audio.wav" "$day/20261202_121003_00001/audio.wav"

"$program" "--preview=$work/with-recordings.ppm" "--record-dir=$root" "--font=$font" > "$work/output"
grep -q '6 条' "$work/output"
[ "$(wc -c < "$work/with-recordings.ppm")" -eq 1843216 ]
head -n 3 "$work/with-recordings.ppm" | grep -qx '1024 600'

"$program" "--preview=$work/empty.ppm" "--record-dir=$work/absent" "--font=$font" > "$work/output"
grep -q '0 条' "$work/output"
[ ! -e "$work/absent" ]
if cmp -s "$work/with-recordings.ppm" "$work/empty.ppm"; then
    echo 'FAIL: archive and empty preview are identical' >&2
    exit 1
fi
if "$program" "--preview=$work/with-recordings.ppm" "--record-dir=$root" "--font=$font" >/dev/null 2>&1; then
    echo 'FAIL: preview overwrote an existing file' >&2
    exit 1
fi
if "$program" "--preview=$work/invalid.ppm" --touch=/dev/null "--font=$font" >/dev/null 2>&1; then
    echo 'FAIL: preview accepted a touch device' >&2
    exit 1
fi
[ ! -e "$work/invalid.ppm" ]
if "$program" "--preview=$work/invalid.ppm" --eye=02:00:00:00:00:01 "--font=$font" >/dev/null 2>&1; then
    echo 'FAIL: preview accepted a live Bluetooth target' >&2
    exit 1
fi
[ ! -e "$work/invalid.ppm" ]
if "$program" --panel --pair >/dev/null 2>&1; then
    echo 'FAIL: panel accepted pairing without an explicit target' >&2
    exit 1
fi
mkdir -p "$day/20261202_120000_00001"
make_wav > "$day/20261202_120000_00001/audio.recovered.wav"
make_wav > "$day/20261202_121000_00006/audio.recovered.wav"
"$program" "--preview=$work/recovered.ppm" "--record-dir=$root" "--font=$font" > "$work/output"
grep -q '7 条' "$work/output"
# 用两个连续的 20 ms 块测试重采样，首块为 -258，第二块为 +257。
fixture="$day/20261202_121000_00005/audio.wav"
{
    printf 'RIFF\044\005\000\000WAVEfmt \020\000\000\000\001\000\001\000\200\076\000\000\000\175\000\000\002\000\020\000data\000\005\000\000'
    dd if=/dev/zero bs=640 count=1 2>/dev/null | tr '\000' '\376'
    dd if=/dev/zero bs=640 count=1 2>/dev/null | tr '\000' '\001'
} > "$fixture"
cat > "$work/alsa.conf" <<EOF
</usr/share/alsa/alsa.conf>
pcm.test_stereo {
    type file
    slave.pcm "null"
    file "$work/stereo-%r-%c.raw"
    format raw
}
pcm.test_interval {
    type file
    slave.pcm "null"
    file "$work/interval.raw"
    format raw
}
pcm.test_mono {
    type file
    slave.pcm { type multi slaves.a { pcm "null" channels 1 } bindings.0 { slave a channel 0 } }
    file "$work/mono-%r-%c.raw"
    format raw
}
EOF
ALSA_CONFIG_PATH="$work/alsa.conf" "$playback_test" "$root"
# 960 帧原电平后是 -87、85 两个过渡值，随后 958 帧到达并保持新电平。
{
    dd if=/dev/zero bs=3840 count=1 2>/dev/null | tr '\000' '\376'
    printf '\251\377\251\377\125\000\125\000'
    dd if=/dev/zero bs=3832 count=1 2>/dev/null | tr '\000' '\001'
} > "$work/expected.raw"
cmp "$work/expected.raw" "$work/stereo-48000-2.raw"
# 从 20 至 35 ms 的输出应全为第二帧的电平，总长为 15 × 48 × 4 字节。
dd if=/dev/zero bs=2880 count=1 2>/dev/null | tr '\000' '\001' | cmp - "$work/interval.raw"
dd if="$fixture" bs=1 skip=44 2>/dev/null | cmp - "$work/mono-16000-1.raw"

# 给同一段声音加 468 字节 JUNK，使 PCM 正文从第 512 字节开始。
mkdir -p "$work/card/SD"
{
    printf 'RIFF\370\006\000\000'
    dd if="$fixture" bs=1 skip=8 count=28 2>/dev/null
    printf 'JUNK\314\001\000\000'
    dd if=/dev/zero bs=460 count=1 2>/dev/null
    dd if="$fixture" bs=1 skip=36 2>/dev/null
} > "$work/card/SD/segment_001.wav"
ALSA_CONFIG_PATH="$work/alsa.conf" "$playback_test" "$work/card" sd
dd if=/dev/zero bs=2880 count=1 2>/dev/null | tr '\000' '\001' | cmp - "$work/interval.raw"
mkdir -p "$work/registered/.voicehub/enroll-a1B2c3"
cp "$fixture" "$work/registered/.voicehub/enroll-a1B2c3/audio.wav"
ALSA_CONFIG_PATH="$work/alsa.conf" "$playback_test" "$work/registered" enroll
dd if=/dev/zero bs=2880 count=1 2>/dev/null | tr '\000' '\001' | cmp - "$work/interval.raw"
printf 'PASS: panel preview, complete WAV selection, empty state and no overwrite\n'
