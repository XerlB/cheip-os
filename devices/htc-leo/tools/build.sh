#!/bin/sh
# Build the telephony tools as static ARM binaries in a throw-away container.
# Usage: ./build.sh OUTDIR     (needs podman and network the first time)
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh OUTDIR}
mkdir -p "$out"
out=$(cd "$out" && pwd)
podman run --rm --security-opt label=disable -v "$here":/src:ro -v "$out":/out debian:trixie sh -c '
  set -e
  apt-get update -qq
  apt-get install -y -qq --no-install-recommends gcc-arm-linux-gnueabihf libc6-dev-armhf-cross >/dev/null
  cd /src
  for t in smemdump smdat smdd smdtty-filter rpcprobe freezewatch dalprobe; do
    [ -f $t.c ] || continue
    arm-linux-gnueabihf-gcc -Os -Wall -Wextra -static -pthread -I. -o /out/$t $t.c
    arm-linux-gnueabihf-strip /out/$t
  done
  ls -l /out
'
