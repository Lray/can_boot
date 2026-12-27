#!/bin/sh
set -eu

pid_file=/run/mcu-update/swupdate.pid
[ -f "$pid_file" ] || exit 1
pid=$(cat "$pid_file")
case "$pid" in
    ''|*[!0-9]*) exit 1 ;;
esac

(
    sleep 1
    kill -TERM "$pid" 2>/dev/null || true
) &
exit 0
