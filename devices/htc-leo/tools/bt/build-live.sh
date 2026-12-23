#!/bin/sh
# Build the live-test tools on the PC with podman (nothing to install).
#   sh build-live.sh <kernel-source-tree> <kernel-build-dir> <out-dir>
# <kernel-build-dir> must be a configured and built tree of the SAME kernel and
# compiler as the phone (7.1.6, gcc 15): module versions are checked on load.
set -e
SRC=$(readlink -f "${1:?kernel source}"); OUT=$(readlink -f "${2:?kernel build dir}"); DST=$(readlink -f "${3:?out dir}")
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$DST/mod" "$DST/bin"
cp "$HERE/live/hd2btprobe.c" "$HERE/live/Makefile" "$DST/mod/"
python3 "$HERE/live/mk-msm-serial-bt.py" "$SRC" > "$DST/mod/msm_serial_bt.c"
cp "$HERE/live/bttest.c" "$HERE/live/ttyhci.c" "$DST/bin/"
podman run --rm -v "$DST/bin:/t:Z" docker.io/library/debian:trixie-slim sh -c '
  apt-get update -qq >/dev/null && apt-get install -y -qq --no-install-recommends gcc-arm-linux-gnueabihf libc6-dev-armhf-cross linux-libc-dev-armhf-cross >/dev/null
  cd /t && for t in bttest ttyhci; do arm-linux-gnueabihf-gcc -Os -Wall -static -o $t $t.c && arm-linux-gnueabihf-strip $t; done'
podman run --rm -v "$SRC:/src:Z" -v "$OUT:/out:Z" -v "$DST/mod:/mod:Z" docker.io/library/debian:testing sh -c '
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq >/dev/null && apt-get install -y -qq --no-install-recommends gcc gcc-15-arm-linux-gnueabihf libc6-dev make bc bison flex libssl-dev libelf-dev python3 kmod binutils-arm-linux-gnueabihf >/dev/null
  ln -sf /usr/bin/arm-linux-gnueabihf-gcc-15 /usr/local/bin/arm-linux-gnueabihf-gcc
  cd /src && make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- O=/out M=/mod modules
  arm-linux-gnueabihf-strip --strip-debug /mod/*.ko'
ls -l "$DST/mod/"*.ko "$DST/bin/bttest" "$DST/bin/ttyhci"
