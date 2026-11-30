#!/bin/sh
# QEMU smoke test for the Code Kindling userspace (make qemu-smoke).
#   smoke-test.sh <images dir> [pid1|nonpid1]
# Boots the image, waits for runit stage 2, checks dropbear answers on the
# forwarded port, logs in with the root password, checks services, then
# switches dropbear to key-only with a fresh key, then powers off through
# our poweroff path and checks that stage 3 ran.
# Needs ssh on the host (password auth via SSH_ASKPASS, no sshpass needed).
set -u
IMAGES=${1:?usage: smoke-test.sh <images dir> [pid1|nonpid1]}
MODE=${2:-pid1}
HERE=$(cd "$(dirname "$0")" && pwd)
LOG=$(mktemp /tmp/kindling-qemu.XXXXXX.log)
ASKPASS=$(mktemp /tmp/kindling-askpass.XXXXXX)
printf '#!/bin/sh\necho kindling\n' > "$ASKPASS"
chmod 700 "$ASKPASS"

args=
[ "$MODE" = nonpid1 ] && args=init=/sbin/nonpid1-init

fail() { echo "FAIL: $*"; echo "(serial log: $LOG)"; kill "$QPID" 2>/dev/null; exit 1; }
SSH_OPTS="-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o PreferredAuthentications=password -o LogLevel=ERROR"
ssh_k() {
	SSH_ASKPASS=$ASKPASS SSH_ASKPASS_REQUIRE=force DISPLAY=none \
	timeout 20 ssh -p 2222 $SSH_OPTS root@127.0.0.1 "$@"
}
# scp/sftp with the same password login (no tty: setsid keeps askpass in use)
sftp_k() { # sftp_k <tool> <args...>
	tool=$1; shift
	SSH_ASKPASS=$ASKPASS SSH_ASKPASS_REQUIRE=force DISPLAY=none \
	timeout 30 setsid -w "$tool" $SSH_OPTS "$@" < /dev/null
}

timeout 300 "$HERE/run-qemu.sh" "$IMAGES" $args < /dev/null > "$LOG" 2>&1 &
QPID=$!

i=0
until grep -q "qemunet: eth0 up" "$LOG"; do
	grep -q "Kernel panic" "$LOG" && fail "kernel panic"
	kill -0 $QPID 2>/dev/null || fail "qemu exited"
	i=$((i + 1)); [ $i -gt 120 ] && fail "timeout waiting for stage 2"
	sleep 1
done
echo "ok: runit stage 1+2 ($MODE)"
sleep 3

# First boot generates host keys (slow under emulation): poll up to 60 s.
i=0
while :; do
	banner=$(timeout 5 bash -c 'exec 3<>/dev/tcp/127.0.0.1/2222; head -c 20 <&3' 2>/dev/null)
	case "$banner" in SSH-2.0-dropbear*) break ;; esac
	i=$((i + 1)); [ $i -gt 30 ] && fail "no dropbear banner"
	sleep 2
done
echo "ok: dropbear listening ($banner)"

out=$(ssh_k 'sv status /etc/service/*; /lib/libc.so.6 | head -n 1') || fail "ssh login"
echo "$out" | sed 's/^/   /'
# Core services must be up. Hardware services (kindling-launcher without a
# framebuffer, powerd without the PMIC) may restart-loop in QEMU: report only.
for svc in syslogd klogd dropbear qemunet; do
	echo "$out" | grep -q "^run: /etc/service/$svc:" || fail "core service $svc is not running"
done
echo "ok: ssh login + core services up"

# Service output must go to tmpfs, not to the console/p4.
ssh_k 'grep -q "qemunet: eth0 up" /run/kindling/runsvdir.log' || fail "service output not in /run/kindling/runsvdir.log"
echo "ok: service output in /run/kindling/runsvdir.log"

# No user storage in QEMU: stage 1's WiFi block must take the rootfs fallback
# (proves the block runs) and wpa_supplicant's template must be intact.
ssh_k 'grep -q "WiFi networks fall back to /etc/wpa_supplicant/wpa_supplicant.conf" /run/kindling/boot.log &&
	grep -q "^update_config=1" /etc/wpa_supplicant/wpa_supplicant.conf' ||
	fail "stage 1 WiFi config fallback not logged"
echo "ok: stage 1 WiFi config (storage absent -> rootfs fallback logged)"

# KOReader's lipc-wait-event stand-in (src/kindling-koreader-compat): it
# blocks while its stdout reader lives, and exits once the reader is gone
# (otherwise this pipeline hangs and ssh_k's 20 s timeout fails the check).
out=$(ssh_k 'lipc-wait-event -m -s 0 com.lab126.powerd x 2>/dev/null |
	{ sleep 1; pidof lipc-wait-event >/dev/null && echo alive; }
	pidof lipc-wait-event >/dev/null || echo gone') || fail "lipc-wait-event stand-in hung"
[ "$out" = "alive
gone" ] || fail "lipc-wait-event stand-in: got '$out'"
echo "ok: lipc-wait-event stand-in blocks, exits when its reader goes"

# SFTP (dropbear + gesftpserver at /usr/libexec/sftp-server): scp -s forces
# the SFTP protocol (the OpenSSH >= 9 default), then a plain sftp batch.
XFER=$(mktemp /tmp/kindling-sftp.XXXXXX)
echo "kindling sftp $$" > "$XFER"
sftp_k scp -s -P 2222 "$XFER" root@127.0.0.1:/tmp/sftp-up >/dev/null 2>&1 || { rm -f "$XFER"; fail "scp (SFTP mode) upload"; }
[ "$(ssh_k cat /tmp/sftp-up)" = "kindling sftp $$" ] || { rm -f "$XFER"; fail "scp upload content"; }
printf 'get /tmp/sftp-up %s.back\n' "$XFER" > "$XFER.batch"
sftp_k sftp -o BatchMode=no -P 2222 -b "$XFER.batch" root@127.0.0.1 >/dev/null 2>&1 || { rm -f "$XFER"*; fail "sftp get"; }
cmp -s "$XFER" "$XFER.back" || { rm -f "$XFER"*; fail "sftp round trip content"; }
rm -f "$XFER" "$XFER.batch" "$XFER.back"
echo "ok: scp (SFTP mode) + sftp round trip"

# Login mode: no authorized_keys -> password mode, and no iptables in QEMU
# (runit is PID 1, or nonpid1-init shares our root) -> firewall untouched.
[ "$(ssh_k cat /run/kindling/ssh-mode)" = password ] || fail "ssh-mode is not 'password' without authorized_keys"
ssh_k 'grep -q "kindling-firewall: no iptables" /run/kindling/runsvdir.log' || fail "kindling-firewall did not skip (no iptables)"
echo "ok: no authorized_keys -> password mode, firewall skipped"

# Install a key, restart dropbear: key-only (-s), password login refused.
KEY=$(mktemp -u /tmp/kindling-key.XXXXXX)
ssh-keygen -q -t ed25519 -N '' -C kindling-smoke -f "$KEY" || fail "ssh-keygen"
ssh_k 'mkdir -p /root/.ssh && chmod 700 /root/.ssh && cat > /root/.ssh/authorized_keys && chmod 600 /root/.ssh/authorized_keys' < "$KEY.pub" ||
	fail "install authorized_keys"
ssh_k 'sv restart /etc/service/dropbear' >/dev/null 2>&1
ssh_key() {
	timeout 20 ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR \
		-o BatchMode=yes -o IdentitiesOnly=yes -o PreferredAuthentications=publickey -i "$KEY" root@127.0.0.1 "$@"
}
i=0
until [ "$(ssh_key cat /run/kindling/ssh-mode 2>/dev/null)" = key ]; do
	i=$((i + 1)); [ $i -gt 15 ] && { rm -f "$KEY" "$KEY.pub"; fail "key login / ssh-mode=key after dropbear restart"; }
	sleep 2
done
ssh_key 'ps | grep -q "[d]ropbear -F -E -R -s -p 22"' || { rm -f "$KEY" "$KEY.pub"; fail "dropbear not started with -s"; }
if ssh_k true >/dev/null 2>&1; then rm -f "$KEY" "$KEY.pub"; fail "password login still accepted in key-only mode"; fi
echo "ok: authorized_keys -> key-only (key login ok, password refused)"

ssh_key poweroff >/dev/null 2>&1
rm -f "$KEY" "$KEY.pub"
i=0
until grep -q "reboot: Power down\|System halted" "$LOG"; do
	i=$((i + 1)); [ $i -gt 60 ] && fail "no power down after poweroff"
	sleep 1
done
grep -q "kindling: stage 3" "$LOG" || fail "stage 3 did not run"
echo "ok: poweroff ran stage 3 and powered down"
wait $QPID 2>/dev/null
rm -f "$ASKPASS" "$LOG"
echo "PASS ($MODE)"
