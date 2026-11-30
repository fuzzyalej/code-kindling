#!/bin/sh
# shellcheck shell=sh
#
# Host tests for SSH-over-WiFi:
#   /usr/sbin/kindling-firewall {open|close|status}
#   /etc/sv/dropbear/run, /etc/sv/dropbear/finish
# iptables is a stub that keeps a rule list in a file (pre-filled with the
# stock rules, which must never change); chroot, dropbear, dropbearkey,
# kindling-firewall and sync are stubs that log their calls.
#
# Usage: tests/scripts/ssh-firewall.sh   (TEST_SH=dash to pick the shell)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OVL="$ROOT/board/kindle/pw2/rootfs-overlay"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi
# resolve the shell binary now: the scripts run with a PATH of stubs only.
# Stubs use #!/bin/sh: a "#!/usr/bin/busybox" stub would run the real applet.
set -- $TEST_SH
SHBIN=$(command -v "$1"); shift
TEST_SH="$SHBIN $*"

PASS=0
FAIL=0
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-ssh.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT
LOG="$SB/calls"
STATE="$SB/rules"
STOCK_RULES='INPUT -i lo -j ACCEPT
INPUT -i usb0 -j ACCEPT
INPUT -i wlan0 -p tcp -m state --state RELATED,ESTABLISHED -j ACCEPT'

mkdir -p "$SB/bin" "$SB/ipt" "$SB/stock/usr/sbin" "$SB/fw"
# Utilities the scripts may use, from the host, into a PATH without iptables.
for t in cat cp chmod mkdir rm grep awk mv; do
    p=$(command -v $t) && ln -s "$p" "$SB/bin/$t"
done

# iptables stub: -C/-I/-D against $STATE; NO_C=1 makes -C unsupported (rc 2)
cat > "$SB/ipt/iptables" <<EOF
#!/bin/sh
echo "iptables \$*" >> "$LOG"
op=\$1; shift; rule="\$*"
case \$op in
-C) [ -n "\${NO_C:-}" ] && exit 2; grep -qxF -- "\$rule" "$STATE" ;;
-I) { echo "\$rule"; cat "$STATE"; } > "$STATE.n"; mv "$STATE.n" "$STATE" ;;
-D) grep -qxF -- "\$rule" "$STATE" || exit 1
    awk -v r="\$rule" '!d && \$0 == r { d = 1; next } 1' "$STATE" > "$STATE.n"
    mv "$STATE.n" "$STATE" ;;
*) exit 0 ;;
esac
EOF
chmod +x "$SB/ipt/iptables"
cp "$SB/ipt/iptables" "$SB/stock/usr/sbin/iptables"
# chroot stub: run <root><cmd> on the host
printf '#!/bin/sh\necho "chroot $*" >> "%s"\nr=$1; c=$2; shift 2; exec "$r$c" "$@"\n' "$LOG" > "$SB/bin/chroot"
chmod +x "$SB/bin/chroot"

FW="$SB/fw/kindling-firewall"
sed '/^PATH=/d' "$OVL/usr/sbin/kindling-firewall" > "$FW"

reset_rules() { printf '%s\n' "$STOCK_RULES" > "$STATE"; }
fw() { : > "$LOG"; PATH="$SB/bin:$EXTRA_PATH" $TEST_SH "$FW" "$@" > "$SB/out" 2>&1; RC=$?; }
ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         log: /' "$LOG"; sed 's/^/         out: /' "$SB/out"; sed 's/^/         rules: /' "$STATE" 2>/dev/null; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
count() { grep -cxF -- "$1" "$STATE"; }
SSH_R='INPUT -i wlan0 -p tcp --dport 22 -j ACCEPT'
PING_R='INPUT -i wlan0 -p icmp --icmp-type echo-request -j ACCEPT'
stock_intact() { [ "$(grep -v -e '--dport 22' -e 'echo-request' "$STATE")" = "$STOCK_RULES" ]; }
never_flushes() { ! grep -q -e ' -F' -e ' -P' -e ' -X' -e ' -Z' "$LOG"; }

echo "kindling-firewall (own iptables on PATH)"
EXTRA_PATH="$SB/ipt"; export KINDLING_PID1_ROOT="$SB/stock"
reset_rules
fw status; check "status closed initially (rc 1)" '[ $RC -eq 1 ] && grep -qx closed "$SB/out"'
fw open;   check "open: rc 0" '[ $RC -eq 0 ]'
check "open: ssh + ping rules inserted once" '[ "$(count "$SSH_R")" = 1 ] && [ "$(count "$PING_R")" = 1 ]'
check "open: uses own iptables, not the stock chroot" '! grep -q "^chroot" "$LOG"'
fw open
check "open twice: still one copy each" '[ "$(count "$SSH_R")" = 1 ] && [ "$(count "$PING_R")" = 1 ]'
check "open twice: checked with -C, no second -I" 'grep -q "^iptables -C $SSH_R" "$LOG" && ! grep -q "^iptables -I" "$LOG"'
fw status; check "status open (rc 0)" '[ $RC -eq 0 ] && grep -qx open "$SB/out"'
fw close
check "close: rules gone" '[ "$(count "$SSH_R")" = 0 ] && [ "$(count "$PING_R")" = 0 ]'
check "close: stock rules intact" stock_intact
fw close; check "close twice: rc 0" '[ $RC -eq 0 ]'
printf '%s\n%s\n%s\n' "$SSH_R" "$SSH_R" "$PING_R" >> "$STATE"
fw close; check "close removes duplicates" '[ "$(count "$SSH_R")" = 0 ] && [ "$(count "$PING_R")" = 0 ] && stock_intact'

echo "kindling-firewall (iptables without -C)"
reset_rules
NO_C=1 fw open; NO_C=1 fw open
check "no -C: open twice leaves one copy each" '[ "$(count "$SSH_R")" = 1 ] && [ "$(count "$PING_R")" = 1 ] && stock_intact'
NO_C=1 fw status; check "no -C: status unavailable (rc 2)" '[ $RC -eq 2 ]'
NO_C=1 fw close; check "no -C: close works" '[ "$(count "$SSH_R")" = 0 ] && stock_intact'

echo "kindling-firewall (stock iptables via chroot /proc/1/root)"
EXTRA_PATH=""
reset_rules
fw open
check "stock: open via chroot <stock> /usr/sbin/iptables" 'grep -q "^chroot $SB/stock /usr/sbin/iptables -I $SSH_R" "$LOG"'
check "stock: rules inserted" '[ "$(count "$SSH_R")" = 1 ] && [ "$(count "$PING_R")" = 1 ]'
fw close
check "stock: close" '[ "$(count "$SSH_R")" = 0 ] && stock_intact'

echo "kindling-firewall (we are PID 1: /proc/1/root is our root)"
reset_rules
KINDLING_PID1_ROOT=/ fw open
check "pid1: open exits 0" '[ $RC -eq 0 ]'
check "pid1: no iptables/chroot call" '[ ! -s "$LOG" ]'
check "pid1: logs why" 'grep -q "no iptables" "$SB/out"'
KINDLING_PID1_ROOT=/ fw close; check "pid1: close exits 0" '[ $RC -eq 0 ] && [ ! -s "$LOG" ]'
KINDLING_PID1_ROOT=/ fw status; check "pid1: status unavailable (rc 2)" '[ $RC -eq 2 ]'
KINDLING_PID1_ROOT="$SB/missing" fw open; check "no stock binary: open exits 0" '[ $RC -eq 0 ] && [ ! -s "$LOG" ]'
fw bogus; check "bad argument: rc 64" '[ $RC -eq 64 ]'
EXTRA_PATH="$SB/ipt"; fw open; fw close
check "never flushes or changes policies" never_flushes
check "stock rules intact at the end" stock_intact

# ---- dropbear run / finish ---------------------------------------------------
echo "dropbear run/finish"
D="$SB/d"
mkdir -p "$D/bin" "$D/etc/dropbear" "$D/varrun" "$D/storage/kindling/dropbear" "$D/root"
for t in cat cp chmod mkdir rm; do ln -s "$(command -v $t)" "$D/bin/$t"; done
for s in dropbear kindling-firewall sync; do
    printf '#!/bin/sh\necho "%s $*" >> "%s"\n' "$s" "$LOG" > "$D/bin/$s"
    chmod +x "$D/bin/$s"
done
printf '#!/bin/sh\necho "dropbearkey $*" >> "%s"\necho k > "$4"\n' "$LOG" > "$D/bin/dropbearkey"
chmod +x "$D/bin/dropbearkey"
for f in run finish; do
    sed -e "s#/etc/dropbear#$D/etc/dropbear#g" -e "s#/var/run/dropbear#$D/varrun/dropbear#g" \
        -e "s#/mnt/storage#$D/storage#g" "$OVL/etc/sv/dropbear/$f" > "$D/$f"
done
export KINDLING_AUTH_KEYS="$D/root/authorized_keys" KINDLING_SSH_MODEFILE="$D/varrun/kindling/ssh-mode"
dr() { : > "$LOG"; PATH="$D/bin" $TEST_SH "$D/$1" > "$SB/out" 2>&1; RC=$?; }

dr run
check "no keys: password mode (no -s)" 'grep -qx "dropbear -F -E -R -p 22" "$LOG"'
check "no keys: firewall closed" 'grep -qx "kindling-firewall close" "$LOG" && ! grep -q "kindling-firewall open" "$LOG"'
check "no keys: ssh-mode=password" '[ "$(cat "$KINDLING_SSH_MODEFILE")" = password ]'
check "host keys generated and persisted" '[ -s "$D/storage/kindling/dropbear/dropbear_ed25519_host_key" ]'

: > "$KINDLING_AUTH_KEYS"
dr run
check "empty authorized_keys: still password mode" 'grep -qx "dropbear -F -E -R -p 22" "$LOG"'

echo "ssh-ed25519 AAAA test" > "$KINDLING_AUTH_KEYS"
dr run
check "keys: key-only (-s)" 'grep -qx "dropbear -F -E -R -s -p 22" "$LOG"'
check "keys: firewall opened before dropbear" '[ "$(grep -n "" "$LOG" | grep -e "kindling-firewall open" -e "^[0-9]*:dropbear " | cut -d: -f2 | cut -c1-8 | tr "\n" " ")" = "kindling dropbear " ]'
check "keys: ssh-mode=key" '[ "$(cat "$KINDLING_SSH_MODEFILE")" = key ]'
check "keys: host keys reused (no dropbearkey)" '! grep -q dropbearkey "$LOG"'

dr finish
check "finish: closes the firewall" 'grep -qx "kindling-firewall close" "$LOG"'
check "finish: removes ssh-mode" '[ ! -e "$KINDLING_SSH_MODEFILE" ]'

echo "ssh-firewall: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
