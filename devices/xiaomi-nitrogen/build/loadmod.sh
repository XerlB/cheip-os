#!/bin/sh
# Copy a kernel module into the phone's test system and load it.
#   loadmod.sh <file.ko> [param=value ...]
set -u
KO="$1"; shift; HERE="$(cd "$(dirname "$0")" && pwd)"
python3 "$HERE/nsh.py" 'rm -f /tmp/m.ko; (nc -l -p 9000 > /tmp/m.ko 2>/dev/null &); sleep 1; echo ready' >/dev/null
sleep 1; nc -w 3 172.16.42.1 9000 < "$KO"; sleep 1
python3 "$HERE/nsh.py" "insmod /tmp/m.ko $*; echo insmod exit \$?"
