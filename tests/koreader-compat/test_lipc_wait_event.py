#!/usr/bin/env python3
"""Host tests for the lipc-wait-event stand-in (src/kindling-koreader-compat).

KOReader's Kindle input code (koreader-base input/input.c + input-kindle.h)
reads lipc-wait-event's stdout through a pipe that it select()s together with
the touchscreen. These tests run the stand-in the same way and check that:

  * the pipe never becomes readable (no EOF -> no busy loop in KOReader),
    and the stand-in prints nothing on stdout;
  * it uses no CPU while waiting;
  * it exits once stdout's reader goes away (KOReader's generator exited);
  * SIGTERM, SIGINT (sent by the generator on exit) and SIGHUP terminate it,
    even when the parent had them ignored;
  * it exits when its parent dies (PR_SET_PDEATHSIG), and at once when
    stdout is closed.

A control case shows the original bug: when the writer exits (as a missing
lipc-wait-event does), the pipe is readable forever and read() returns EOF.

Usage: test_lipc_wait_event.py path/to/lipc-wait-event
"""
import os
import select
import signal
import subprocess
import sys
import time

STUB = os.path.abspath(sys.argv[1])
# The exact argv koreader-base's generateFakeEvent() uses.
ARGV = [STUB, "-m", "-s", "0", "com.lab126.powerd",
        "goingToScreenSaver,outOfScreenSaver,exitingScreenSaver,charging,"
        "notCharging,wakeupFromSuspend,readyToSuspend"]

failures = 0
checks = 0


def check(cond, what):
    global failures, checks
    checks += 1
    if cond:
        print("  ok   %s" % what)
    else:
        failures += 1
        print("  FAIL %s" % what)


def cpu_ticks(pid):
    """utime + stime of pid in clock ticks (None if it is gone)."""
    try:
        with open("/proc/%d/stat" % pid) as f:
            fields = f.read().rsplit(")", 1)[1].split()
    except OSError:
        return None
    return int(fields[11]) + int(fields[12])


def proc_state(pid):
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0]
    except OSError:
        return None


def wait_exit(p, timeout=3.0):
    try:
        return p.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
        return "timeout"


def koreader_pipe():
    """The pipe as input.c creates it: pipe2(O_NONBLOCK | O_CLOEXEC)."""
    return os.pipe2(os.O_NONBLOCK | os.O_CLOEXEC)


def test_control_dead_writer():
    print("control: the writer exits (missing lipc-wait-event)")
    r, w = koreader_pipe()
    p = subprocess.Popen(["sh", "-c", "exit 127"], stdout=w)
    os.close(w)
    p.wait()
    spins = 0
    t0 = time.monotonic()
    while time.monotonic() - t0 < 0.2 and spins < 1000:
        ready, _, _ = select.select([r], [], [], 1.0)
        if not ready or os.read(r, 4096) != b"":
            break
        spins += 1
    os.close(r)
    check(spins >= 1000, "select() reports EOF over and over (%d times in "
          "<0.2 s): KOReader's EPIPE busy loop" % spins)


def test_blocks_and_exits_on_reader_close():
    print("stand-in under a KOReader-style pipe")
    r, w = koreader_pipe()
    p = subprocess.Popen(ARGV, stdout=w, stderr=subprocess.PIPE)
    os.close(w)
    time.sleep(0.3)
    t_start = cpu_ticks(p.pid)
    ready, _, _ = select.select([r], [], [], 2.0)
    check(not ready, "pipe not readable for 2 s (no EOF, no output)")
    check(p.poll() is None, "still running")
    t_end = cpu_ticks(p.pid)
    check(t_start is not None and t_end is not None and t_end - t_start <= 1,
          "no CPU used while waiting (%s -> %s ticks)" % (t_start, t_end))
    os.close(r)  # KOReader's generator exited
    rc = wait_exit(p)
    check(rc == 0, "exits with 0 once the reader closes (got %r)" % (rc,))
    err = p.stderr.read().decode()
    check("stand-in" in err and err.count("\n") == 1,
          "one note on stderr: %r" % err.strip())


def test_signals():
    print("signals")
    for sig in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        p = subprocess.Popen(ARGV, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        time.sleep(0.2)
        p.send_signal(sig)
        rc = wait_exit(p)
        check(rc == -sig, "%s terminates it (got %r)" % (sig.name, rc))
        p.stdout.close()


def test_ignored_signals_inherited():
    print("signals ignored by the parent (SIG_IGN survives exec)")
    sigs = (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)

    def ignore():
        for s in sigs:
            signal.signal(s, signal.SIG_IGN)

    for sig in sigs:
        p = subprocess.Popen(ARGV, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             preexec_fn=ignore)
        time.sleep(0.2)
        p.send_signal(sig)
        rc = wait_exit(p)
        check(rc == -sig, "%s still terminates it (got %r)" % (sig.name, rc))
        p.stdout.close()


def test_stdout_closed():
    print("stdout closed at start")
    p = subprocess.Popen(ARGV, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         preexec_fn=lambda: os.close(1))
    rc = wait_exit(p, 2.0)
    check(rc == 0, "exits at once with 0 (got %r)" % (rc,))


def test_stdout_devnull_no_spin():
    print("stdout is /dev/null (never 'closes')")
    p = subprocess.Popen(ARGV, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.3)
    t_start = cpu_ticks(p.pid)
    time.sleep(1.5)
    t_end = cpu_ticks(p.pid)
    check(p.poll() is None, "keeps waiting")
    check(t_start is not None and t_end is not None and t_end - t_start <= 1,
          "no CPU used (%s -> %s ticks)" % (t_start, t_end))
    p.terminate()
    check(wait_exit(p) == -signal.SIGTERM, "SIGTERM ends it")


def test_parent_death():
    print("parent killed with SIGKILL (stdout is /dev/null, so only "
          "PR_SET_PDEATHSIG can end it)")
    # A non-interactive sh starts background jobs with SIGINT/SIGQUIT ignored:
    # one more check that the stand-in restores the defaults.
    script = '"$@" >/dev/null 2>&1 & echo $!; wait'
    parent = subprocess.Popen(["sh", "-c", script, "sh"] + ARGV,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    pid = int(parent.stdout.readline())
    time.sleep(0.3)
    check(proc_state(pid) in ("S", "R"), "stand-in running under its parent")
    parent.kill()
    parent.wait()
    parent.stdout.close()
    t0 = time.monotonic()
    while time.monotonic() - t0 < 3.0 and proc_state(pid) not in (None, "Z", "X"):
        time.sleep(0.05)
    state = proc_state(pid)
    check(state in (None, "Z", "X"), "stand-in gone after its parent died "
          "(state %r)" % (state,))
    if state not in (None, "Z", "X"):
        os.kill(pid, signal.SIGKILL)


def main():
    if not os.access(STUB, os.X_OK):
        print("test_lipc_wait_event: %s is not executable" % STUB)
        return 1
    print("test_lipc_wait_event (%s)" % STUB)
    test_control_dead_writer()
    test_blocks_and_exits_on_reader_close()
    test_signals()
    test_ignored_signals_inherited()
    test_stdout_closed()
    test_stdout_devnull_no_spin()
    test_parent_death()
    if failures:
        print("test_lipc_wait_event: %d of %d checks FAILED" % (failures, checks))
        return 1
    print("test_lipc_wait_event: all %d checks passed" % checks)
    return 0


if __name__ == "__main__":
    sys.exit(main())
