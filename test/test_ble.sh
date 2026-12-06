#!/bin/sh
# 在 dbus-run-session 内模拟 BlueZ，不访问真实系统蓝牙。
set -eu
program=$1
server=$2
test_dir=$(mktemp -d)
server_pid=
# 作用  退出蓝牙测试时回收私有服务和临时目录。
# 输入  当前服务 PID 及本用例的工作目录。
# 输出  终止并等待服务，移除本次用例生成的文件。
cleanup()
{
    if [ -n "$server_pid" ]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -rf -- "$test_dir"
}
trap cleanup 0
trap 'exit 1' 1 2 15
export DBUS_SYSTEM_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS"

# 作用  在私有 D-Bus 上启动指定场景的 BlueZ 替身。
# 输入  模拟场景名称。
# 输出  保存服务 PID 和日志，等待就绪标志，启动失败结束测试。
start_server()
{
    mode=$1
    ready="$test_dir/$mode.ready"
    "$server" "$ready" "$mode" >"$test_dir/$mode.server" 2>&1 &
    server_pid=$!
    attempts=0
    while [ ! -e "$ready" ]; do
        attempts=$((attempts + 1))
        if [ "$attempts" -gt 100 ] || ! kill -0 "$server_pid" 2>/dev/null; then
            cat "$test_dir/$mode.server" >&2
            exit 1
        fi
        sleep 0.05
    done
}
# 作用  结束当前隔离的 BlueZ 测试服务。
# 输入  当前服务 PID。
# 输出  等待服务退出并清空 PID 变量。
stop_server()
{
    kill "$server_pid" 2>/dev/null || true
    wait "$server_pid" 2>/dev/null || true
    server_pid=
}
# 作用  在指定模拟场景下验证接收进程。
# 输入  场景名、期望退出码、用例名及额外参数。
# 输出  保存输出并检查退出状态，结果不符时测试失败。
run_capture()
{
    mode=$1
    expected=$2
    case_name=$3
    shift 3
    start_server "$mode"
    set +e
    "$program" --connect=02:00:00:00:00:01 --seconds=1 --min-free-mib=1 "--record-dir=$test_dir/$case_name" "$@" >"$test_dir/$case_name.output" 2>&1
    status=$?
    set -e
    if [ "$status" -ne "$expected" ]; then
        cat "$test_dir/$case_name.output" >&2
        cat "$test_dir/$mode.server" >&2
        exit 1
    fi
    stop_server
    rm -f -- "$ready"
}
start_server scan
"$program" --scan --seconds=1 >"$test_dir/scan.output" 2>&1
grep -q 'OMI Glass' "$test_dir/scan.output"
# 核对扫描提示的 UTF-8 原字节，基准不依赖源码字符编码。
scan_prefix=$(printf '\346\211\253\346\217\217 BLE \347\234\274\351\225\234')
LC_ALL=C grep -Fq -- "$scan_prefix" "$test_dir/scan.output"
stop_server

run_capture normal 0 normal --manual --events
grep -qx '@SG READY -1' "$test_dir/normal.output"
grep -qx '@SG RESULT 30 OK' "$test_dir/normal.output"
grep -qx '@SG AUDIO 1' "$test_dir/normal.output"
wav=$(find "$test_dir/normal" -name audio.wav -print -quit)
[ -n "$wav" ]
[ "$(wc -c < "$wav")" -eq 1964 ]

run_capture drop 1 drop --manual
wav=$(find "$test_dir/drop" -name audio.wav -print -quit)
[ -n "$wav" ]
[ "$(wc -c < "$wav")" -eq 83244 ]
grep -q '"incomplete": true' "$(dirname "$wav")/metadata.json"

# 130 个连续包，按每秒 50 包换卷。仅最后一卷受真实模拟断线影响。
run_capture drop 1 rollover --manual --segment-seconds=1
set -- "$test_dir"/rollover/*/*/audio.wav
[ "$#" -eq 3 ]
[ "$(wc -c < "$1")" -eq 32044 ]
[ "$(wc -c < "$2")" -eq 32044 ]
[ "$(wc -c < "$3")" -eq 19244 ]
for wav in "$1" "$2"; do
    grep -q '"reason": "segment_limit"' "$(dirname "$wav")/metadata.json"
    grep -q '"incomplete": false' "$(dirname "$wav")/metadata.json"
done
grep -q '"incomplete": true' "$(dirname "$3")/metadata.json"

for mode in bad_codec low_mtu no_acquire malformed control_error bad_opus; do
    run_capture "$mode" 1 "$mode" --manual --events
    [ -z "$(find "$test_dir/$mode" -name audio.wav -print -quit)" ]
done
grep -qx '@SG RESULT 30 ERROR' "$test_dir/control_error.output"
pending=$(find "$test_dir/bad_opus" -name audio.wav.pending -print -quit)
[ -n "$pending" ]
grep -q '"status": "error"' "$(dirname "$pending")/metadata.json"
[ -s "$(dirname "$pending")/audio.packets" ]

# 未配对或未授权都不能自动开启采集。撤回不依赖可用的录音目录。
run_capture omi_unpaired 1 omi_unpaired --manual
run_capture omi_query 1 omi_query --manual
grep -q -- '--capture=on' "$test_dir/omi_query.output"
[ -z "$(find "$test_dir/omi_query" -name audio.wav -print -quit)" ]
run_capture omi_on 0 omi_on --pair --capture=on --manual --events
grep -qx '@SG READY 1' "$test_dir/omi_on.output"
wav=$(find "$test_dir/omi_on" -name audio.wav -print -quit)
[ -n "$wav" ]
[ "$(wc -c < "$wav")" -eq 1964 ]
run_capture omi_off 0 omi_off --capture=off
[ ! -e "$test_dir/omi_off" ]
! grep -q '^@SG ' "$test_dir/omi_off.output"

printf 'PASS: isolated BlueZ scan, Unix FD/MTU, control, WAV, HUP drain and refusal cases\n'
printf 'PASS: OMI pairing, capture authorization, encrypted setup and WAV\n'
printf 'PASS: continuous recording rolls over without losing accepted frames\n'
