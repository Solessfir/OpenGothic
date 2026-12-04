#!/bin/sh
# usage: kill.sh <Gothic2Notr executable>
# Closes only the game started from that executable. The main thread is renamed to "Main thread",
# so pgrep -x Gothic2Notr finds nothing, and pkill -f would also match the calling shell.
exe=$(realpath "$1")
pid=$(ps -eo pid=,args= | awk -v e="$exe" '$2==e {print $1}')
[ -n "$pid" ] || exit 0
kill $pid
i=0
while [ $i -lt 20 ] && kill -0 $pid 2>/dev/null; do i=$((i+1)); sleep 0.5; done
kill -0 $pid 2>/dev/null && kill -9 $pid
exit 0
