#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the boot splash's live steps on the switcher side:
#   * scripts/emergency.sh hands the steps it finished to runit stage 1 in
#     KINDLING_SPLASH_STEPS (splash_step), in the bridge and the early path,
#     with the real e2fsck outcome; nothing when stage 1 never runs;
#   * /etc/runit/1 and /etc/sv/kindling-launcher/run report their steps
#     through kindling-splash, and their splash calls can never fail.
# kindling-splash itself is tested by tests/splash/run.sh (make test-splash).
#
# Usage: tests/scripts/splash-steps.sh   (TEST_SH=dash to pick the shell)

. "$(dirname "$0")/harness.sh"
OVL="$ROOT/board/kindle/pw2/rootfs-overlay"

# chroot in front of the shared stub: remembers what stage 1 was given.
with_steps_probe() {
    mkdir -p "$SB/probe"
    cat >"$SB/probe/chroot" <<EOF
#!/bin/sh
case "\$2" in /etc/runit/1) echo "steps=\${KINDLING_SPLASH_STEPS:-}" >>"$SB/steps.seen" ;; esac
exec "$STUBS/chroot" "\$@"
EOF
    chmod +x "$SB/probe/chroot"
}

run_probe() {
    # shellcheck disable=SC2086
    { PATH="$SB/probe:$STUBS:$PATH" $TEST_SH "$SCRIPT" "$@" 2>&1; echo "$?" >"$SB/rc"; } | cat >"$SB/out"
    RC="$(cat "$SB/rc" 2>/dev/null)"
}

assert_steps() {
    [ "$(cat "$SB/steps.seen" 2>/dev/null)" = "steps=$1" ] && ok ||
        bad "stage 1 got '$(cat "$SB/steps.seen" 2>/dev/null)', expected 'steps=$1'"
}

t_bridge_steps() {
    setup "bridge: stage 1 gets storage, rootfs, e2fsck, amazon"
    unset KINDLING_SPLASH_STEPS
    with_flag; with_rootfs; with_steps_probe
    run_probe
    assert_rc0
    assert_called '^chroot .*/etc/runit/1'
    assert_steps "storage=ok rootfs=ok e2fsck=clean amazon=gone"
    teardown
}

t_early_steps() {
    setup "early: stage 1 gets the same steps"
    unset KINDLING_SPLASH_STEPS
    with_flag; with_rootfs; with_steps_probe
    run_probe --early
    assert_rc0
    assert_called '^stop --no-wait system_setup$'
    assert_steps "storage=ok rootfs=ok e2fsck=clean amazon=gone"
    teardown
}

t_e2fsck_outcomes() {
    for rc in 1 2 3; do
        setup "e2fsck rc=$rc -> 'fixed'"
        unset KINDLING_SPLASH_STEPS
        with_flag; with_rootfs; with_steps_probe
        STUB_E2FSCK_RC=$rc; export STUB_E2FSCK_RC
        run_probe
        assert_steps "storage=ok rootfs=ok e2fsck=fixed amazon=gone"
        teardown
    done
    setup "no e2fsck -> 'skipped'"
    unset KINDLING_SPLASH_STEPS
    with_flag; with_rootfs; with_steps_probe
    KINDLING_E2FSCK="$SB/no-e2fsck"; export KINDLING_E2FSCK
    run_probe
    assert_steps "storage=ok rootfs=ok e2fsck=skipped amazon=gone"
    teardown
    setup "e2fsck rc=4 -> stays stock, stage 1 never runs"
    unset KINDLING_SPLASH_STEPS
    with_flag; with_rootfs; with_steps_probe
    STUB_E2FSCK_RC=4; export STUB_E2FSCK_RC
    run_probe
    assert_stayed_stock
    assert_missing "$SB/steps.seen"
    teardown
}

t_stage1_hooks() {
    CURRENT="runit/1 and the launcher's run script report their steps"
    r1="$OVL/etc/runit/1"
    run="$OVL/etc/sv/kindling-launcher/run"
    # The first draw is in the background, before the slow parts of stage 1.
    a="$(grep -n '^splash &$' "$r1" | cut -d: -f1)"
    b="$(grep -n '^# --- stock kernel modules' "$r1" | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && ok || bad "stage 1 does not draw the splash early in the background"
    a="$(grep -n '^splash --step runit ok$' "$r1" | cut -d: -f1)"
    b="$(grep -n '^log "stage 1 done"$' "$r1" | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && ok || bad "stage 1 does not report 'runit ok' at its end"
    # the books row: kindling-docimg's state, after it ran, before 'launcher ok'
    a="$(grep -n '/usr/sbin/kindling-docimg boot' "$run" | head -n 1 | cut -d: -f1)"
    b="$(grep -n 'kindling-splash --step books ' "$run" | head -n 1 | cut -d: -f1)"
    c="$(grep -n 'kindling-splash --step launcher ok' "$run" | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ -n "$c" ] && [ "$a" -lt "$b" ] && [ "$b" -lt "$c" ] && ok ||
        bad "run script does not report 'books' after kindling-docimg and before 'launcher ok'"
    a="$(grep -n 'kindling-splash --step launcher ok' "$run" | cut -d: -f1)"
    b="$(grep -n '^exec /usr/bin/kindling-launcher' "$run" | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && ok || bad "run script does not report 'launcher ok' before the launcher"
    # splash() can never fail stage 1: missing binary / framebuffer -> 0.
    fn="$(sed -n '/^splash() {$/,/^}$/p' "$r1")"
    [ -n "$fn" ] && ok || bad "no splash() in runit/1"
    # shellcheck disable=SC2086
    $TEST_SH -c "$fn
splash --step runit ok; echo rc=\$?" >"$SB_OUT" 2>&1
    [ "$(cat "$SB_OUT")" = "rc=0" ] && ok || bad "splash() returned '$(cat "$SB_OUT")'"
    # A failing kindling-splash in the run script must not stop the launcher.
    sed -e "s|/usr/bin/kindling-splash|$SB_FAKE|g" -e 's|^exec /usr/bin/kindling-launcher|echo launcher-started|' \
        "$run" >"$SB_RUN"
    # shellcheck disable=SC2086
    $TEST_SH "$SB_RUN" >"$SB_OUT" 2>&1
    grep -q '^launcher-started$' "$SB_OUT" && ok || bad "run script stops when kindling-splash fails: $(cat "$SB_OUT")"
    $TEST_SH -n "$r1" && $TEST_SH -n "$run" && ok || bad "syntax"
    # emergency.sh's helper only sets a variable.
    body="$(sed -n '/^splash_step() {$/,/^}$/p' "$SCRIPT" | sed '1d;$d' | grep -v '^ *#')"
    echo "$body" | grep -v -E '^ *(KINDLING_SPLASH_STEPS=|export KINDLING_SPLASH_STEPS$|return 0$)' | grep -q . &&
        bad "splash_step does more than set a variable: $body" || ok
}

echo "splash steps tests (shell: $TEST_SH)"
T="$(mktemp -d "${TMPDIR:-/tmp}/kindling-splash-steps.XXXXXX")" || exit 1
SB_OUT="$T/out"; SB_RUN="$T/run"; SB_FAKE="$T/fake-splash"
printf '#!/bin/sh\nexit 1\n' >"$SB_FAKE"; chmod +x "$SB_FAKE"
for t in t_bridge_steps t_early_steps t_e2fsck_outcomes t_stage1_hooks; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done
rm -rf "$T"
echo "passed assertions: $PASS, failed: $FAIL"
[ "$FAIL" = 0 ]
