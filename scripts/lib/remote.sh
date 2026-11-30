# shellcheck shell=sh
# Shared helpers for host-side scripts that talk to the Kindle over ssh.
# Source this file; it is not meant to be executed.
#
# Env:
#   KINDLE_IP    device address (default 192.168.15.244, USB networking)
#   KINDLE_USER  ssh user (default root)
#   SSH_OPTS     extra ssh/scp options (word-split)
#   DRY_RUN=1    print commands instead of running them

KINDLE_IP="${KINDLE_IP:-192.168.15.244}"
KINDLE_USER="${KINDLE_USER:-root}"
DRY_RUN="${DRY_RUN:-0}"
# Stock Kindle dropbear/openssh keys change on reflash; do not pin host keys.
SSH_BASE_OPTS="-o ConnectTimeout=10 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"

target() { echo "$KINDLE_USER@$KINDLE_IP"; }

say()  { printf '==> %s\n' "$*"; }
warn() { printf 'WARNING: %s\n' "$*" >&2; }
die()  { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

# remote 'command string' : run on the Kindle (prints it in dry-run mode)
remote() {
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] ssh %s %s\n' "$(target)" "$1"
        return 0
    fi
    remote_exec "$1"
}

# remote_capture 'command' : like remote, but in dry-run prints to stderr and
# echoes $2 (a placeholder value) so callers can keep going.
remote_capture() {
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] ssh %s %s\n' "$(target)" "$1" >&2
        echo "${2:-}"
        return 0
    fi
    remote_exec "$1"
}

# remote_exec SCRIPT: run SCRIPT on the device. dropbear (stock USBNetwork and
# our image) drops the session when an exec command exceeds MAX_CMD_LEN (9000
# bytes; seen on the device with the 9.6 KB --check-only script). So a long
# script goes on stdin into a temp file on the device and runs from there
# with stdin from /dev/null: it can't read its own source and needs no length
# limit. Short commands are passed as before. The marker comment lets the test
# ssh stub treat the uploaded script as the command.
REMOTE_STDIN_MIN=2048
REMOTE_STDIN_WRAP='f=/tmp/.kindling-remote.$$; cat >"$f" && sh "$f" </dev/null; rc=$?; rm -f "$f"; exit $rc # KINDLING_STDIN_SCRIPT'
remote_exec() {
    if [ "${#1}" -ge "$REMOTE_STDIN_MIN" ]; then
        # shellcheck disable=SC2086
        printf '%s\n' "$1" | ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "$REMOTE_STDIN_WRAP"
    else
        # shellcheck disable=SC2086
        ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "$1"
    fi
}

# push LOCAL REMOTE_PATH
push() {
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] scp %s %s:%s\n' "$1" "$(target)" "$2"
        return 0
    fi
    # Stream over ssh instead of scp: OpenSSH >= 9 scp needs an SFTP server,
    # which stock Kindles (and Code Kindling images before 0425fb4) lack.
    [ -r "$1" ] || { echo "push: cannot read $1" >&2; return 1; }
    # shellcheck disable=SC2086
    ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "cat > $(squote "$2")" < "$1"
}

# Quote a string for safe use inside a remote single-quoted shell command.
squote() { printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"; }
