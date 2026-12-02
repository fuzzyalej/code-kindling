# render.d/30-system.sh — System render fixtures/env (stream S): an update
# waiting in kindling/update/ (3 MiB with the ext2/3 magic at byte 1080, and
# its .md5) for settings-system and system-update-ready.
mkdir -p "$S/kindling/update"
python3 -I - "$S/kindling/update/rootfs.ext3" <<'PYEOF'
import sys
b = bytearray(3 * 1024 * 1024)
b[1080:1082] = b"\x53\xef"
open(sys.argv[1], "wb").write(b)
PYEOF
md5sum "$S/kindling/update/rootfs.ext3" | sed 's|  .*|  rootfs.ext3|' > "$S/kindling/update/rootfs.ext3.md5"
touch -d '2026-12-01 14:05' "$S/kindling/update/rootfs.ext3"
# Credits from the overlay (the image's /usr/share/kindling/CREDITS.txt).
export KINDLING_CREDITS="$HERE/../../board/kindle/pw2/rootfs-overlay/usr/share/kindling/CREDITS.txt"
# Credits use the monospace text view (the image's DejaVu Sans Mono).
export KINDLING_MONO_FONT="${KINDLING_MONO_FONT:-$HERE/../fonts/DejaVuSansMono.ttf}"
