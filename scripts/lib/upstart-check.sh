# shellcheck shell=sh
# Static checks for an upstart job file before it goes onto a stock Kindle
# (upstart 0.6.6, FW 5.12.x). Source this file; it is not meant to be run.
# There is no upstart on the host, so this checks what can be checked:
#
#   * every stanza keyword is one the stock jobs on FW 5.12.2.2 actually use
#     (a strict subset of the 0.6.6 grammar: description version start stop
#     task respawn normal expect console env export emits exec
#     [pre-start|post-start|pre-stop|post-stop] script|exec);
#   * "start on" / "stop on" have an event expression with balanced
#     parentheses; job names after starting/started/stopping/stopped are in
#     $UPSTART_KNOWN_JOBS (space-separated) when that is set;
#   * console takes output|owner|none; description/version quotes balance;
#   * script blocks are closed by "end script", not nested, and each body
#     passes "sh -n" with every shell in $UPSTART_CHECK_SHELLS (default:
#     sh, plus "busybox sh" and dash when present);
#   * no job is both "task" and "respawn".
#
# The real check happens on the device: scripts/install-early-boot.sh asks
# upstart itself (`status <job>`) after installing and removes the file if
# upstart did not load it.
#
# Usage: upstart_check FILE   -> 0 if fine; problems on stderr, 1 otherwise.

upstart_check() {
    # Sourced from zsh: behave like sh for this function (no-op elsewhere).
    emulate -L sh 2>/dev/null || :
    _uc_file="$1"
    [ -r "$_uc_file" ] || { echo "upstart-check: cannot read $_uc_file" >&2; return 1; }
    _uc_tmp="$(mktemp -d "${TMPDIR:-/tmp}/upstart-check.XXXXXX")" || return 1
    _uc_rc=0
    # awk does the stanza scan and writes each script body to $tmp/body.N.
    awk -v tmp="$_uc_tmp" -v known="${UPSTART_KNOWN_JOBS:-}" -v f="$_uc_file" '
    function err(msg) { printf "upstart-check: %s:%d: %s\n", f, NR, msg > "/dev/stderr"; bad = 1 }
    BEGIN {
        split("description version start stop task respawn normal expect console env export emits exec script pre-start post-start pre-stop post-stop", kw, " ")
        for (i in kw) ok[kw[i]] = 1
        nk = split(known, kj, " "); for (i = 1; i <= nk; i++) isknown[kj[i]] = 1
        inscript = 0; nbody = 0; bad = 0; task = 0; respawn = 0; starts = 0
    }
    inscript {
        if ($0 ~ /^[ \t]*end[ \t]+script[ \t]*$/) { inscript = 0; close(body); next }
        if ($0 ~ /^[ \t]*((pre|post)-(start|stop)[ \t]+)?script[ \t]*$/) { err("nested script block"); next }
        print > body
        next
    }
    /^[ \t]*(#|$)/ { next }
    {
        k = $1
        if (k == "end") { err("\"end script\" without a script block"); next }
        if (!(k in ok)) { err("unknown or unsupported stanza \"" k "\""); next }
        if (k ~ /^(pre|post)-(start|stop)$/) {
            if ($2 == "script" && NF == 2) { nbody++; body = tmp "/body." nbody; printf "" > body; inscript = 1; start_line = NR }
            else if ($2 != "exec" || NF < 3) err(k " needs \"script\" or \"exec COMMAND\"")
            next
        }
        if (k == "script") {
            if (NF != 1) err("\"script\" takes no arguments")
            nbody++; body = tmp "/body." nbody; printf "" > body; inscript = 1; start_line = NR; next
        }
        if (k == "start" || k == "stop") {
            if ($2 != "on" || NF < 3) { err(k " needs \"on EVENT...\""); next }
            if (k == "start") starts++
            line = $0; sub(/#.*/, "", line)
            o = gsub(/\(/, "(", line); c = gsub(/\)/, ")", line)
            if (o != c) err("unbalanced parentheses in \"" k " on\"")
            n = split(line, w, /[ \t()]+/)
            for (i = 1; i < n; i++)
                if (w[i] ~ /^(starting|started|stopping|stopped)$/ && nk > 0 && !(w[i+1] in isknown))
                    err("\"" w[i] " " w[i+1] "\": unknown job \"" w[i+1] "\"")
            next
        }
        if (k == "console") { if (NF != 2 || $2 !~ /^(output|owner|none)$/) err("console takes output|owner|none"); next }
        if (k == "description" || k == "version") {
            q = gsub(/"/, "\"", $0); if (q % 2) err("unbalanced quotes in " k); next
        }
        if (k == "task") { task = 1; if (NF != 1) err("\"task\" takes no arguments"); next }
        if (k == "respawn") { respawn = 1; next }
        if (k == "exec" && NF < 2) err("exec needs a command")
    }
    END {
        if (inscript) { NR = start_line; err("script block not closed by \"end script\"") }
        if (task && respawn) err("a job cannot be both task and respawn")
        exit bad
    }' "$_uc_file" || _uc_rc=1

    _uc_shells="${UPSTART_CHECK_SHELLS:-}"
    if [ -z "$_uc_shells" ]; then
        _uc_shells="sh"
        command -v busybox >/dev/null 2>&1 && _uc_shells="$_uc_shells:busybox sh"
        command -v dash >/dev/null 2>&1 && _uc_shells="$_uc_shells:dash"
    fi
    # No IFS word splitting (zsh, if someone sources this from it, would not
    # split): walk the colon list by hand, and eval to split "busybox sh".
    for _uc_body in "$_uc_tmp"/body.*; do
        [ -f "$_uc_body" ] || continue
        _uc_rest="$_uc_shells"
        while [ -n "$_uc_rest" ]; do
            _uc_sh="${_uc_rest%%:*}"
            case "$_uc_rest" in *:*) _uc_rest="${_uc_rest#*:}" ;; *) _uc_rest="" ;; esac
            [ -n "$_uc_sh" ] || continue
            if ! eval "$_uc_sh -n \"\$_uc_body\"" 2>"$_uc_tmp/err"; then
                echo "upstart-check: $_uc_file: script block ${_uc_body##*.} fails '$_uc_sh -n': $(cat "$_uc_tmp/err")" >&2
                _uc_rc=1
            fi
        done
    done
    rm -rf "$_uc_tmp"
    return "$_uc_rc"
}
