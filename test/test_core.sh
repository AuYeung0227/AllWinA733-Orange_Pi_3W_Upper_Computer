#!/bin/sh
# 临时目录只属于此测试，结束后回收，不接触真实录音。
set -eu
test_dir=$(mktemp -d)
trap 'rm -rf -- "$test_dir"' 0
trap 'exit 1' 1 2 15
"$1" "$test_dir/recordings"
