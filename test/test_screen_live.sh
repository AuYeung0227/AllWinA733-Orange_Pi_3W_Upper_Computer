#!/bin/sh
# 在独立 D-Bus 总线上串起面板控制模块、正式接收程序与模拟设备。
set -eu
work=$(mktemp -d)
server_pid=
# 作用  结束面板联测启动的服务并清理临时数据。
# 输入  当前测试进程变量和临时目录。
# 输出  回收本次联测资源。
cleanup()
{
    if [ -n "$server_pid" ]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    rm -rf -- "$work"
}
trap cleanup 0
trap 'exit 1' 1 2 15
export DBUS_SYSTEM_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS"
"$3" "$work/ready" screen_live > "$work/server.log" 2>&1 &
server_pid=$!
attempt=0
while [ ! -e "$work/ready" ]; do
    attempt=$((attempt + 1))
    if [ "$attempt" -ge 100 ] || ! kill -0 "$server_pid" 2>/dev/null; then
        cat "$work/server.log" >&2
        exit 1
    fi
    sleep 0.05
done
"$1" --through-bluez "$2" "$work/recordings" || { cat "$work/server.log" >&2; exit 1; }
wav=$(find "$work/recordings" -name audio.wav -print -quit)
[ -n "$wav" ]
[ "$(wc -c < "$wav")" -eq 1964 ]
printf 'PASS: panel start/stop through receiver and isolated BlueZ saves WAV\n'
