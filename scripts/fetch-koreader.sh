#!/bin/sh
# fetch-koreader.sh — download the KOReader "kindlepw2" release and unpack it
# into board/kindle/pw2/koreader/ (gitignored; post-build.sh copies it to
# /opt/koreader in the rootfs).
#
# Usage: scripts/fetch-koreader.sh [DEST_DIR]
#
# Environment:
#   KOREADER_VERSION  release tag (e.g. v2026.07.1); default: latest stable
#   KOREADER_SHA256   expected sha256 of the archive; default: the digest
#                     GitHub publishes for the asset (required if GitHub
#                     does not publish one)
#   KOREADER_FLAVOR   asset flavor (default kindlepw2: soft-float, built for
#                     the PW2+ glibc 2.20-era userspace we run on)
#
# Why kindlepw2: the PW2 runs Amazon's soft-float (armel) glibc 2.20. The
# "kindlehf" build needs a hard-float userspace (FW >= 5.16.3) and
# "kindle-legacy" targets pre-PW2 devices.
#
# Needs: curl, unzip, sha256sum, python3 (only to parse the GitHub API JSON).
set -eu

FLAVOR=${KOREADER_FLAVOR:-kindlepw2}
VERSION=${KOREADER_VERSION:-latest}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=${1:-$ROOT/board/kindle/pw2/koreader}

die() { echo "fetch-koreader: $*" >&2; exit 1; }
for c in curl unzip sha256sum python3; do
	command -v "$c" >/dev/null 2>&1 || die "missing host tool: $c"
done

if [ "$VERSION" = latest ]; then
	API=https://api.github.com/repos/koreader/koreader/releases/latest
else
	API=https://api.github.com/repos/koreader/koreader/releases/tags/$VERSION
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/fetch-koreader.XXXXXX")
trap 'rm -rf "$TMP"' EXIT INT TERM

echo "fetch-koreader: querying $API"
curl -fsSL -H 'Accept: application/vnd.github+json' -o "$TMP/release.json" "$API" \
	|| die "GitHub API request failed"

# Prints: tag, asset name, url, digest (one per line). Only accepts a
# koreader-<flavor>-<tag>.zip (or .targz) asset hosted on github.com.
python3 -I - "$TMP/release.json" "$FLAVOR" > "$TMP/asset" <<'EOF'
import json, re, sys
d = json.load(open(sys.argv[1]))
flavor = sys.argv[2]
tag = d["tag_name"]
if d.get("prerelease") or d.get("draft"):
    sys.exit("release %s is a prerelease/draft" % tag)
pat = re.compile(r"^koreader-%s-%s\.(zip|targz)$" % (re.escape(flavor), re.escape(tag)))
for a in d["assets"]:
    if pat.match(a["name"]):
        url = a["browser_download_url"]
        if not url.startswith("https://github.com/koreader/koreader/releases/download/"):
            sys.exit("unexpected download URL: " + url)
        dig = a.get("digest") or ""
        dig = dig[7:] if dig.startswith("sha256:") else ""
        print(tag); print(a["name"]); print(url); print(dig)
        break
else:
    sys.exit("no koreader-%s asset in release %s" % (flavor, tag))
EOF

TAG=$(sed -n 1p "$TMP/asset")
NAME=$(sed -n 2p "$TMP/asset")
URL=$(sed -n 3p "$TMP/asset")
DIGEST=${KOREADER_SHA256:-$(sed -n 4p "$TMP/asset")}
[ -n "$DIGEST" ] || die "no sha256 published for $NAME; set KOREADER_SHA256"

if [ -f "$DEST/.kindling-release" ] && grep -qx "sha256=$DIGEST" "$DEST/.kindling-release"; then
	echo "fetch-koreader: $NAME already installed in $DEST"
	exit 0
fi

echo "fetch-koreader: downloading $NAME"
curl -fL --retry 3 -o "$TMP/$NAME" "$URL" || die "download failed"
echo "$DIGEST  $TMP/$NAME" | sha256sum -c - >/dev/null || die "sha256 mismatch for $NAME"
echo "fetch-koreader: sha256 OK ($DIGEST)"

mkdir "$TMP/x"
case "$NAME" in
*.zip)   unzip -q "$TMP/$NAME" -d "$TMP/x" ;;
*.targz) tar -xzf "$TMP/$NAME" -C "$TMP/x" --no-same-owner ;;
esac
[ -f "$TMP/x/koreader/reader.lua" ] || die "archive lacks koreader/reader.lua"
[ -f "$TMP/x/koreader/luajit" ] || die "archive lacks koreader/luajit"
[ -f "$TMP/x/koreader/koreader.sh" ] || die "archive lacks koreader/koreader.sh"

printf 'tag=%s\nasset=%s\nsha256=%s\n' "$TAG" "$NAME" "$DIGEST" > "$TMP/x/koreader/.kindling-release"
mkdir -p "$(dirname "$DEST")"
rm -rf "$DEST.new"
mv "$TMP/x/koreader" "$DEST.new"
rm -rf "$DEST"
mv "$DEST.new" "$DEST"
echo "fetch-koreader: installed $TAG into $DEST"
