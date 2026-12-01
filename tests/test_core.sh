#!/bin/sh
# ��ʱĿ¼ֻ���ڴ˲��ԣ���������գ����Ӵ���ʵ¼����
set -eu
test_dir=$(mktemp -d)
trap 'rm -rf -- "$test_dir"' 0
trap 'exit 1' 1 2 15
"$1" "$test_dir/recordings"
