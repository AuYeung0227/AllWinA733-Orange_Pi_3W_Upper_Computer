#!/bin/sh
# Linux CLI 行为测试；允许在程序前传入 qemu 等测试运行器。
set -eu

if [ "$#" -eq 0 ]; then
    set -- ./build/smartglass_upper
fi

test_dir=$(mktemp -d)
trap 'rm -rf -- "$test_dir"' 0
trap 'exit 1' 1 2 15
output="$test_dir/output"
count=0

# 作用  检查一条命令的实际退出状态。
# 输入  期望状态、用例名及要执行的命令和参数。
# 输出  保存命令输出供检查，状态不符时报告失败。
check_status()
{
    expected=$1
    label=$2
    shift 2
    set +e
    "$@" >"$output" 2>&1
    status=$?
    set -e
    if [ "$status" -ne "$expected" ]; then
        printf 'FAIL: %s (expected %s, got %s)\n' "$label" "$expected" "$status" >&2
        cat "$output" >&2
        exit 1
    fi
    count=$((count + 1))
}

check_status 0 "help" "$@" --help
grep -q -- '--check' "$output"
grep -q -- '--min-free-mib=256' "$output"
# 用 ASCII 八进制写出期望的 UTF-8，避免测试与源码同时被错误转码。
help_prefix=$(printf '\347\224\250\346\263\225\357\274\232')
LC_ALL=C grep -Fq -- "$help_prefix" "$output"
check_status 0 "default help" "$@"
check_status 0 "version" "$@" --version
grep -q '0.4.0-m4' "$output"

# 错误参数必须失败，不能静默执行或报告成功。
check_status 2 "unknown option" "$@" --not-an-option
check_status 2 "conflicting actions" "$@" --version --check
check_status 2 "empty path" "$@" --check --storage-path=
check_status 2 "path without check" "$@" --storage-path=.
check_status 2 "duplicate path" "$@" --check --storage-path=. --storage-path=.
check_status 2 "invalid device address" "$@" --connect=bad
check_status 2 "negative seconds" "$@" --scan --seconds=-1
check_status 2 "zero scan duration" "$@" --scan --seconds=0
check_status 2 "manual without connect" "$@" --manual
check_status 2 "record directory without connect" "$@" --record-dir=records
check_status 2 "duplicate duration" "$@" --scan --seconds=1 --seconds=2
check_status 2 "pair without connect" "$@" --pair
check_status 2 "capture change without connect" "$@" --capture=on
check_status 2 "capture off with manual" "$@" --connect=02:00:00:00:00:01 --manual --capture=off
check_status 2 "events without connect" "$@" --events
check_status 2 "duplicate events" "$@" --connect=02:00:00:00:00:01 --events --events
check_status 2 "events while disabling capture" "$@" --connect=02:00:00:00:00:01 --events --capture=off
check_status 2 "segment limit without connect" "$@" --scan --segment-seconds=5
check_status 2 "zero segment duration" "$@" --connect=02:00:00:00:00:01 --segment-seconds=0
check_status 2 "duplicate segment duration" "$@" --connect=02:00:00:00:00:01 --segment-seconds=1 --segment-seconds=2
check_status 2 "recover mode conflict" "$@" --recover --scan
check_status 2 "recover has no BLE options" "$@" --recover --adapter=hci0
check_status 2 "reserve without connect or recover" "$@" --check --min-free-mib=64
check_status 2 "reserve not valid while scanning" "$@" --scan --min-free-mib=64
check_status 2 "zero reserve" "$@" --recover --min-free-mib=0
check_status 2 "negative reserve" "$@" --recover --min-free-mib=-1
check_status 2 "reserve suffix" "$@" --recover --min-free-mib=64MiB
check_status 2 "duplicate reserve" "$@" --recover --min-free-mib=64 --min-free-mib=128
check_status 2 "reserve overflow" "$@" --recover --min-free-mib=4294967296
check_status 0 "recover without old recordings" "$@" --recover "--record-dir=$test_dir/recover-absent"
check_status 0 "recover with explicit reserve" "$@" --recover --min-free-mib=64 "--record-dir=$test_dir/recover-absent"
[ ! -e "$test_dir/recover-absent" ]

# 路径中的空格和分号必须保持普通参数；环境检查不能创建录音或修改文件。
storage="$test_dir/space and ; literal"
mkdir "$storage"
printf 'keep\n' >"$storage/marker"
check_status 0 "read-only directory check" "$@" --check "--storage-path=$storage"
grep -q '^Architecture: ' "$output"
grep -q '^Storage available: ' "$output"
[ "$(cat "$storage/marker")" = "keep" ]
[ "$(find "$storage" -mindepth 1 -maxdepth 1 | wc -l)" -eq 1 ]

check_status 1 "missing directory" "$@" --check "--storage-path=$test_dir/missing"
[ ! -e "$test_dir/missing" ]
check_status 1 "regular file rejected" "$@" --check "--storage-path=$storage/marker"

printf 'PASS: %s CLI cases, read-only checks and failure paths\n' "$count"
