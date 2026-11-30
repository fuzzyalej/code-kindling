#!/bin/sh
# Buildroot post-build hook: runs after packages + rootfs overlay are
# installed into $TARGET_DIR, before the ext3 image is generated.
#
# Usage (from Buildroot): post-build.sh <TARGET_DIR> [extra services to enable...]
# Environment from Buildroot: BR2_EXTERNAL_CODE_KINDLING_PATH, HOST_DIR, ...

set -eu

TARGET_DIR=$1
shift
EXT=${BR2_EXTERNAL_CODE_KINDLING_PATH:-$(cd "$(dirname "$0")/../../.." && pwd)}
BOARD=$EXT/board/kindle/pw2
KVER=3.0.35-lab126

# Services linked into /etc/service (started by runsvdir in stage 2).
# Extra names can be passed via BR2_ROOTFS_POST_SCRIPT_ARGS; a name prefixed
# with '-' disables a default (used by the QEMU config to drop usbnet).
SERVICES="syslogd klogd kindling-logkeeper usbnet dropbear wpa_supplicant wpa_actions udhcpc"
# Enabled automatically only once their binary is in the image (built by
# later tasks' packages): "<service>:<binary>".
AUTO_SERVICES="kindling-powerd:/usr/bin/kindling-powerd kindling-launcher:/usr/bin/kindling-launcher"

msg() { echo ">>> kindling post-build: $*"; }

# --- 1. stock kernel modules + firmware (from scripts/extract-modules.sh) ----
# stock-modules/<kver>/...  -> /lib/modules/<kver>/...
# (a bare module tree without a <kver>/ level is treated as $KVER)
if [ -d "$BOARD/stock-modules" ] &&
   [ -n "$(find "$BOARD/stock-modules" -mindepth 1 ! -name .gitkeep -print -quit)" ]; then
	mkdir -p "$TARGET_DIR/lib/modules"
	if [ -n "$(find "$BOARD/stock-modules" -mindepth 1 -maxdepth 1 -type d -name '[0-9]*.*' -print -quit)" ]; then
		rsync -a --exclude .gitkeep "$BOARD/stock-modules/" "$TARGET_DIR/lib/modules/"
	else
		mkdir -p "$TARGET_DIR/lib/modules/$KVER"
		rsync -a --exclude .gitkeep "$BOARD/stock-modules/" "$TARGET_DIR/lib/modules/$KVER/"
	fi
	msg "stock modules: $(find "$TARGET_DIR/lib/modules" -name '*.ko' | wc -l) .ko files"
else
	msg "no stock modules in $BOARD/stock-modules (run scripts/extract-modules.sh)"
fi
# stock-firmware/ is an overlay tree (lib/firmware/..., opt/ar6k/...)
if [ -d "$BOARD/stock-firmware" ]; then
	rsync -a --exclude .gitkeep "$BOARD/stock-firmware/" "$TARGET_DIR/"
	msg "stock firmware overlay copied"
fi

# --- 2. KOReader (populated by a later task) -------------------------------
if [ -d "$BOARD/koreader" ]; then
	mkdir -p "$TARGET_DIR/opt/koreader"
	rsync -a --delete "$BOARD/koreader/" "$TARGET_DIR/opt/koreader/"
	msg "KOReader copied to /opt/koreader"
	# Disable KOReader's OTA updater. It downloads ~90 MB (zsync temp files
	# rcksum-* into /opt/koreader, i.e. the rootfs, and a tarball into
	# $KO_HOME/ota), but only koreader.sh installs updates, and we don't use
	# it (src/kindling-launcher/README.md). Update KOReader by rebuilding the
	# image. hasOTAUpdates is the only gate: it adds the "Update" menu entry
	# (frontend/ui/elements/common_info_menu_table.lua), the only caller of
	# ui/otamanager. Fail the build if a new KOReader changed that line.
	ko_dev=$TARGET_DIR/opt/koreader/frontend/device/kindle/device.lua
	sed -i 's/^    hasOTAUpdates = yes,$/    hasOTAUpdates = no, -- Code Kindling: OTA disabled (post-build.sh)/' "$ko_dev"
	if [ "$(grep -c '^    hasOTAUpdates = no, -- Code Kindling' "$ko_dev")" != 1 ] ||
	   grep -q 'hasOTAUpdates = yes' "$ko_dev"; then
		echo "post-build: could not disable KOReader's OTA updater in $ko_dev" >&2
		exit 1
	fi
	msg "KOReader OTA updater disabled"
fi

# --- 3. directories ----------------------------------------------------------
mkdir -p "$TARGET_DIR/mnt/us" "$TARGET_DIR/mnt/storage" "$TARGET_DIR/opt" \
	"$TARGET_DIR/root" "$TARGET_DIR/var/lib" "$TARGET_DIR/var/cache" \
	"$TARGET_DIR/etc/service"
# init-none skeleton has no /var layout: point volatile bits at tmpfs.
for l in run:../run lock:../run/lock tmp:../tmp log:../tmp/log; do
	name=${l%%:*}
	dest=${l#*:}
	if [ ! -L "$TARGET_DIR/var/$name" ]; then
		rm -rf "$TARGET_DIR/var/$name"
		ln -s "$dest" "$TARGET_DIR/var/$name"
	fi
done

# --- 4. runit wiring ---------------------------------------------------------
chmod 0755 "$TARGET_DIR/sbin/init" "$TARGET_DIR/sbin/kindling-shutdown" \
	"$TARGET_DIR/usr/sbin/kindling-logkeeper" \
	"$TARGET_DIR"/etc/runit/1 "$TARGET_DIR"/etc/runit/2 "$TARGET_DIR"/etc/runit/3 \
	"$TARGET_DIR/etc/wpa_supplicant/action.sh"
for c in reboot poweroff halt; do
	ln -sfn kindling-shutdown "$TARGET_DIR/sbin/$c"
done
# runit control files live on tmpfs (runit-init/telinit creates them).
ln -sfn /run/runit/stopit "$TARGET_DIR/etc/runit/stopit"
ln -sfn /run/runit/reboot "$TARGET_DIR/etc/runit/reboot"

for d in "$TARGET_DIR"/etc/sv/*/; do
	d=${d%/}
	name=${d##*/}
	for f in run finish check; do
		[ -f "$d/$f" ] && chmod 0755 "$d/$f"
	done
	if [ -f "$d/log/run" ]; then
		chmod 0755 "$d/log/run"
		ln -sfn "/run/runit/supervise.$name.log" "$d/log/supervise"
	fi
	# Keep runsv state off the rootfs.
	rm -rf "$d/supervise"
	ln -sfn "/run/runit/supervise.$name" "$d/supervise"
done

for a in $AUTO_SERVICES; do
	if [ -x "$TARGET_DIR${a#*:}" ] && [ -d "$TARGET_DIR/etc/sv/${a%%:*}" ]; then
		SERVICES="$SERVICES ${a%%:*}"
	fi
done
for arg in "$@"; do
	case "$arg" in
		-*) SERVICES=$(echo " $SERVICES " | sed "s/ ${arg#-} / /") ;;
		*)  SERVICES="$SERVICES $arg" ;;
	esac
done
find "$TARGET_DIR/etc/service" -mindepth 1 -maxdepth 1 -type l -delete
for s in $SERVICES; do
	if [ -d "$TARGET_DIR/etc/sv/$s" ]; then
		ln -sfn "/etc/sv/$s" "$TARGET_DIR/etc/service/$s"
	else
		echo "post-build: unknown service '$s'" >&2
		exit 1
	fi
done
msg "enabled services:$(for s in $SERVICES; do printf ' %s' "$s"; done)"

for b in runit runit-init runsvdir runsv sv chpst svlogd; do
	[ -x "$TARGET_DIR/sbin/$b" ] || { echo "post-build: missing /sbin/$b" >&2; exit 1; }
done

# --- 5. fonts ----------------------------------------------------------------
if [ -f "$TARGET_DIR/usr/share/fonts/dejavu/DejaVuSans.ttf" ]; then
	mkdir -p "$TARGET_DIR/usr/share/kindling/fonts"
	ln -sfn ../../fonts/dejavu/DejaVuSans.ttf \
		"$TARGET_DIR/usr/share/kindling/fonts/DejaVuSans.ttf"
fi

# --- 6. version stamp ----------------------------------------------------------
{
	echo "Code Kindling"
	echo "built: $(date -u '+%Y-%m-%d %H:%M UTC')"
	echo "git: $(git -C "$EXT" describe --always --tags --dirty 2>/dev/null || echo unknown)"
} > "$TARGET_DIR/etc/kindling-release"

# --- 7. host-side convenience: arm-linux-gnueabi[hf]-* compiler names --------
# Buildroot's tuple is arm-buildroot-linux-gnueabi (softfp, see
# docs/TOOLCHAIN.md); add vendor-less aliases, e.g. arm-linux-gnueabi-gcc.
if [ -n "${HOST_DIR:-}" ] && [ -d "$HOST_DIR/bin" ]; then
	for t in "$HOST_DIR"/bin/arm-buildroot-linux-gnueabi*-*; do
		[ -e "$t" ] || continue
		name=${t##*/}
		ln -sfn "$name" "$HOST_DIR/bin/arm-${name#arm-buildroot-}"
	done
fi
