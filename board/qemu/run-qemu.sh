#!/bin/sh
# Boot the QEMU build: run-qemu.sh <images dir> [extra kernel args...]
# SSH: ssh -p 2222 root@localhost   (password: kindling)
set -eu
IMAGES=${1:?usage: run-qemu.sh <images dir> [kernel args]}
shift
TOP=$(cd "$(dirname "$0")/../.." && pwd)

QEMU=$(command -v qemu-system-arm || true)
[ -z "$QEMU" ] && [ -x "$TOP/output-qemu/host/bin/qemu-system-arm" ] && \
	QEMU=$TOP/output-qemu/host/bin/qemu-system-arm
[ -n "$QEMU" ] || { echo "qemu-system-arm not found (make qemu-build builds one)" >&2; exit 1; }

# QEMU wants SD card sizes that are a power of two: pad a scratch copy.
SD=$IMAGES/rootfs-qemu-sd.img
cp --sparse=always "$IMAGES/rootfs.ext3" "$SD"
truncate -s 256M "$SD"

exec "$QEMU" -M vexpress-a9 -smp 1 -m 256 \
	-kernel "$IMAGES/zImage" -dtb "$IMAGES/vexpress-v2p-ca9.dtb" \
	-drive file="$SD",if=sd,format=raw \
	-append "root=/dev/mmcblk0 rootfstype=ext3 rw console=ttyAMA0 $*" \
	-net nic,model=lan9118 -net user,hostfwd=tcp:127.0.0.1:2222-:22 \
	-nographic
