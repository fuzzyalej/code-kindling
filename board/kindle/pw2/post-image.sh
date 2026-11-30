#!/bin/sh
# Buildroot post-image hook: report the generated rootfs image.
# Usage (from Buildroot): post-image.sh <BINARIES_DIR>
set -eu

BINARIES_DIR=$1
IMG=$BINARIES_DIR/rootfs.ext3

if [ ! -f "$IMG" ]; then
	echo "post-image: $IMG not found" >&2
	exit 1
fi

# The switcher runs the stock e2fsck (e2fsprogs 1.41.10) on this image before
# every mount; any feature it doesn't know makes it fail (rc 8) and the
# device stays on stock. Only allow ext3 features 1.41.10 handles.
DUMPE2FS=${HOST_DIR:+$HOST_DIR/sbin/dumpe2fs}
[ -x "${DUMPE2FS:-}" ] || DUMPE2FS=$(command -v dumpe2fs || echo /sbin/dumpe2fs)
ALLOWED=" has_journal ext_attr resize_inode dir_index filetype sparse_super large_file needs_recovery "
features=$("$DUMPE2FS" -h "$IMG" 2>/dev/null | sed -n 's/^Filesystem features:[[:space:]]*//p')
if [ -z "$features" ]; then
	echo "post-image: cannot read ext3 features of $IMG with $DUMPE2FS" >&2
	exit 1
fi
for f in $features; do
	case "$ALLOWED" in
		*" $f "*) ;;
		*) echo "post-image: ext3 feature '$f' is not supported by the stock e2fsck 1.41.10" \
			"(see BR2_TARGET_ROOTFS_EXT2_MKFS_OPTIONS)" >&2; exit 1 ;;
	esac
done

size=$(stat -L -c %s "$IMG")
used=$(du -kL "$IMG" | cut -f1)
echo ""
echo "=== Code Kindling rootfs image ==="
echo "  path:      $IMG"
echo "  size:      $((size / 1024 / 1024)) MiB ($size bytes)"
echo "  on disk:   $((used / 1024)) MiB (sparse)"
echo "  ext3:      $features (stock e2fsck 1.41.10 compatible)"
echo "  deploy to: /mnt/us/kindling/rootfs.ext3 on the Kindle"
echo ""
