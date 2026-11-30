# kindling-koreader-compat

Stand-ins for Amazon tools that the bundled KOReader (kindlepw2 v2026.07.1)
runs on a Kindle and that Code Kindling doesn't have. KOReader is a stopgap
until our own MuPDF reader replaces it (design spec, "Later milestones").
The goal is only to keep it from wasting resources. Remove this package
together with KOReader.

| file | installed as |
|---|---|
| `lipc-wait-event.c` | `/usr/bin/lipc-wait-event` |

## `lipc-wait-event`: the input busy loop

**Symptom (on the device).** While KOReader was open, `kindling/koreader/crash.log`
filled with `WARN Polling for input events returned an error: 32 -> Broken pipe`:
172,000 lines (6 MB) in one session, i.e. a busy loop costing CPU, battery and
flash writes.

**Cause** (KOReader v2026.07.1, koreader-base 6e4bc81):

1. `frontend/device/kindle/device.lua`, `Kindle:openInputDevices()` (line 590):
   `self.input:open("fake_events")`.
2. koreader-base `input/input.c:111-155`: for `"fake_events"` it creates a
   `pipe2(O_NONBLOCK)`, forks a generator and adds the read end to the
   input fds that every `waitForEvent` `select()`s.
3. `input/input-kindle.h:143-160`, `generateFakeEvent()`: the generator runs
   `lipc-wait-event -m -s 0 com.lab126.powerd goingToScreenSaver,outOfScreenSaver,...`
   (via `popen_noshell`/`execvp`) and turns its output lines into input events.
   Code Kindling has no lipc, so the exec fails, `fgets()` hits EOF at once,
   and the generator (and its uevent child) exit, closing every write end of
   the pipe.
4. From then on `select()` always reports the read end readable
   (`input.c:455`), and `read()` returns 0, which `input.c:502-507` turns into
   `false, EPIPE`.
5. `frontend/device/input.lua:1614-1631` (`Input:waitEvent`) logs the warning and returns to
   UIManager, which calls `waitEvent` again right away: a busy loop.

The strings in the bundled `libs/libkoreader-input.so` (`lipc-wait-event`,
`com.lab126.powerd`, the event list, `Forked off fake event generator`)
confirm that this code is what we ship.

**Fix.** This stand-in never prints an event. It keeps the pipe open, so
`select()` blocks on the touchscreen as intended. It exits when:

- the pipe's reader goes away: `poll()` on stdout with no requested events
  returns `POLLERR`/`POLLHUP` (KOReader's generator exited or was killed);
- it gets `SIGTERM`, `SIGINT` (the generator sends this on exit), `SIGHUP` or
  `SIGQUIT`. These are reset to their defaults first, because `SIG_IGN`
  survives `exec`;
- its parent dies (`PR_SET_PDEATHSIG`).

Dying on `SIGINT` matters. When KOReader quits, `closeAllInputDevices()`
(`input.c:297-300`) sends `SIGTERM` to the generator and `waitpid()`s for it.
The generator's handler (`input-kindle.h:28-34`) sends `SIGINT` to
`lipc-wait-event` and waits for it to close the pipe. A stand-in that
survived `SIGINT` would hang KOReader's exit.

It also stays in KOReader's process group, which the launcher signals when
KOReader exits. It doesn't spin: `poll()` with no events and no timeout only
returns on an error or hangup, or on a signal. It writes one line to stderr
(KOReader's `crash.log`) when it starts, which helps diagnosis.

**Rejected alternatives.**

- KOReader has no setting or environment variable to skip `fake_events` on
  Kindle (`openInputDevices` opens it unconditionally).
- Translating kindling-powerd's `suspend`/`wake` into `goingToScreenSaver`/
  `outOfScreenSaver` lines. powerd sends `suspend` fire-and-forget right
  before it writes `/sys/power/state`, so KOReader could only react after
  resume: it would draw its screensaver *after* waking up, then redraw. Also,
  the events FIFO has a single reader (the launcher). Without the events,
  KOReader just doesn't know about sleep: the page stays on the e-ink screen
  while suspended and is still there on wake.

**Other lipc calls are left alone.** On PW2 without the lipc Lua bindings,
KOReader runs `lipc-set-prop`, `lipc-get-prop` and `powerd_test` only on
explicit user actions: WiFi toggle (`device.lua:290-291`) and "Sleep"
(`powerd.lua:244`). `resetT1Timeout` (`powerd.lua:319`) has no caller in this
version, and `isWifiUp` is commented out. Each such call fails once with
"not found" in `crash.log` and does no harm, so no stubs are needed.

## Build and test

```sh
make                         # host build -> build/lipc-wait-event
make test                    # tests/koreader-compat/test_lipc_wait_event.py
make install DESTDIR=...     # -> $DESTDIR/usr/bin/lipc-wait-event
```

The test runs the binary the way KOReader does (stdout on a
`pipe2(O_NONBLOCK)`, the exact argv). It checks that the pipe never becomes
readable and that no CPU is used. It checks the exit paths: reader closed,
`SIGTERM`/`SIGINT`/`SIGHUP` (also when inherited as ignored), parent killed,
stdout closed at start. A control case reproduces the original EOF spin with
a writer that just exits. `board/qemu/smoke-test.sh` runs the ARM binary in
the image as well.
