# kindling-powerd

Power management daemon for Code Kindling on the Kindle Paperwhite 2. It runs on the stock `3.0.35-lab126` kernel with the Maxim MAX77696 PMIC, and replaces Amazon's `powerd`.

It does four things:

- Monitors the battery and charger and publishes the result in a **status file**.
- Applies the frontlight level written to a **control file**.
- Suspends to RAM when the power key is released (pressed and let go) or the idle timeout runs out. The idle timeout does not apply while a charger or USB host is connected (`charger_online=1`), so an SSH session over USB networking is not cut off; the power key still suspends. On resume it restores the frontlight and sends `wake` on the **events FIFO**.
- Treats input events and touches of the **activity file** as user activity.

It runs under runit (`/etc/sv/kindling-powerd/run`) and logs to stderr. The run script takes `KINDLING_IDLE_TIMEOUT`, `KINDLING_IDLE_WHEN_PLUGGED` and `KINDLING_FL_MIN` (digits only) and `KINDLING_FL_GAMMA` (digits and one dot) from `/mnt/storage/kindling/settings.conf` if present. `-v` turns on verbose logging.

## Build and test

```sh
make                                  # native build -> build/kindling-powerd
make CROSS_COMPILE=arm-linux-gnueabihf-   # or CC=... ; CFLAGS/LDFLAGS honoured
make test                             # host unit tests + integration test
make sanitize                         # same, built with ASan + UBSan
make install DESTDIR=$TARGET_DIR      # -> $DESTDIR/usr/bin/kindling-powerd
```

The tests live in `tests/powerd/`:

- `test_core.c` unit-tests the pure helpers: parsing, the frontlight curve (spot values, the 5 % grid round trip, the env values), status formatting, idle maths, the suspend guard (`test_suspend_blocked_by_flag`), the dark-sleep state file (`test_dark_state`).
- `test_integration.sh` builds a fake sysfs tree (phases: power key, idle + activity file, no idle suspend while plugged in, `KINDLING_IDLE_WHEN_PLUGGED=1`, the suspend guard flag, the saved frontlight level; phase A also checks the dark sleep: `bl_power`, LEDs, their restore and the startup recovery) in a temp dir and runs the daemon against it with `KINDLING_*` overrides. It needs `python3`, which it uses to emit a binary `struct input_event`.

## Interfaces

### Status file: `$KINDLING_STATUS` (default `/tmp/kindling-status`)

The daemon writes the file atomically: it writes `<path>.tmp`, then `rename()`s it into place. Each line is a `key=value` pair:

```
battery=87             # 0..100, -1 if unreadable
charging=1             # 1 iff power_supply status == "Charging"
charger_online=1       # max77696-charger/online (fallback: Charging || Full)
frontlight=40          # desired / remembered level, 0..100 %
state=awake            # awake | suspending
updated=1795958246     # epoch seconds of this write
```

The file is rewritten every `KINDLING_POLL_INTERVAL` seconds, and immediately whenever the frontlight or the state changes. Readers must ignore keys they don't know.

### Frontlight control: `$KINDLING_FRONTLIGHT` (default `/tmp/kindling-frontlight`)

The file holds one integer from 0 to 100 (percent). Values outside that range are clamped and garbage is ignored. The daemon watches the file's directory with inotify. If inotify is unavailable, it re-reads the file once a second.

The percentage is perceived brightness, not a share of the raw range. The daemon maps it along a curve (`fl_curve.h`):

```
raw = 0                                              if pct = 0
raw = round(min + (max - min) * (pct / 100) ^ gamma) otherwise, clamped to 1..max
```

`max` is `max_brightness` (4095 on the PW2). The defaults are `min` 1 and `gamma` 3. They come from a dark-room test on the device: raw 1 is the lowest visible light, raw 2 the lowest readable. `KINDLING_FL_MIN` and `KINDLING_FL_GAMMA` override them. With the defaults (the UIs move in 5 % steps):

| % | raw | % | raw | % | raw | % | raw |
|---|-----|---|-----|---|-----|---|-----|
| 0 | 0 | 25 | 65 | 50 | 513 | 75 | 1728 |
| 5 | 2 | 30 | 112 | 55 | 682 | 80 | 2097 |
| 10 | 5 | 35 | 177 | 60 | 885 | 85 | 2515 |
| 15 | 15 | 40 | 263 | 65 | 1125 | 90 | 2986 |
| 20 | 34 | 45 | 374 | 70 | 1405 | 95 | 3511 |
| | | | | | | 100 | 4095 |

At the bottom several percentages share a raw value (1–4 % give raw 1, 5–7 % raw 2): the hardware has no finer steps there. Reading the hardware back uses the inverse: a raw value the curve produces gives the percentage that maps to it (the multiple of 5 if there is one, so 0, 5, …, 100 round-trip), any other raw value the nearest percentage. The launcher's and the reader's sysfs fallback use the same inverse.

**Saved level.** Each level read from the control file is also written to `$KINDLING_FL_SAVE` (default `/mnt/storage/kindling/frontlight`, one line `NN`), but only when it differs from the saved one: one small write per user change. The write is atomic (`<path>.tmp`, `fsync`, `rename`). At startup the daemon uses, in this order: the control file (powerd restarted, `/tmp` kept), the saved level (after a reboot), the current hardware level (adopted, not saved). A failed save is logged and otherwise ignored.

The level has its own file rather than a key in `settings.conf`: the launcher rewrites `settings.conf` as a whole (read, change one key, rename), so a second writer could lose either side's change.

The daemon tries these hardware paths in order (each under `$KINDLING_SYSROOT`):

1. `/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-bl.0/backlight/max77696-bl/{brightness,max_brightness}`
2. `/sys/class/backlight/max77696-bl/{brightness,max_brightness}` (the class alias of the same device).
3. `/sys/devices/virtual/misc/frontlight`. If it is a directory, the daemon writes `<dir>/brightness`; otherwise it writes the node itself. It writes the **percentage** unscaled. On the PW2 this node is a misc character device (10:162), not a sysfs value (docs/DEVICE-FACTS.md); paths 1 and 2 exist there, so this fallback is never reached.

### Events FIFO: `$KINDLING_EVENTS` (default `/run/kindling-events`)

The daemon creates the FIFO with mode `0666` if it is missing. For each event it opens the FIFO with `O_WRONLY|O_NONBLOCK`, writes one line and closes it. If nobody is reading (`ENXIO`), the event is dropped.

| line      | meaning |
|-----------|---------|
| `suspend` | About to suspend. The daemon writes `/sys/power/state` `KINDLING_SUSPEND_DELAY_MS` later (default 1 s), so a sleep-screen refresh started on this line has time to finish. No acknowledgement is expected. |
| `wake`    | The suspend write returned (resumed or aborted). The launcher should do a full e-ink refresh. |

Readers should open the FIFO `O_RDWR`, or re-open it after EOF, because each event is a separate open/close. They must ignore unknown lines.

### Activity file: `$KINDLING_ACTIVITY` (default `/run/kindling-activity`)

These things reset the idle timer:

- any event from an opened input device (touch screen, keys);
- any change to this file's mtime, or the file appearing or disappearing.

The launcher just runs `touch` on it (or calls `utimensat`). The contents are ignored. The daemon checks the file on every loop wakeup, and always before an idle suspend, so the check costs nothing extra.

## Environment

| variable | default | meaning |
|----------|---------|---------|
| `KINDLING_SYSROOT` | `""` | prefix for every `/sys` path, including `/sys/power/state` |
| `KINDLING_STATUS` | `/tmp/kindling-status` | status file |
| `KINDLING_FRONTLIGHT` | `/tmp/kindling-frontlight` | frontlight control file |
| `KINDLING_FL_SAVE` | `$KINDLING_STORAGE/kindling/frontlight` | saved frontlight level, restored at startup (`KINDLING_STORAGE` defaults to `/mnt/storage`). Empty: don't save or restore. |
| `KINDLING_FL_MIN` | `1` | raw brightness for 1 %, the bottom of the curve (an integer ≥ 1) |
| `KINDLING_FL_GAMMA` | `3` | curve exponent, 0.2..5 (`1` = linear) |
| `KINDLING_DARK_STATE` | `/run/kindling-powerd-dark` | old `bl_power` / LED values while suspended (`bl_power=N`, `led<i>=MANUAL BRIGHT`). Empty: don't keep |
| `KINDLING_EVENTS` | `/run/kindling-events` | events FIFO |
| `KINDLING_ACTIVITY` | `/run/kindling-activity` | activity file |
| `KINDLING_IDLE_TIMEOUT` | `600` | idle-suspend seconds (fractional allowed; `0` disables) |
| `KINDLING_IDLE_WHEN_PLUGGED` | `0` | `1` = idle-suspend even while `charger_online=1` (the old behaviour). By default there is no idle suspend while plugged in. |
| `KINDLING_NOSUSPEND` | `/run/kindling-nosuspend` | suspend guard flag file; while it exists nothing suspends (see Behaviour) |
| `KINDLING_POLL_INTERVAL` | `60` | battery refresh seconds (fractional allowed) |
| `KINDLING_SUSPEND_STATE` | `mem` | string written to `/sys/power/state` |
| `KINDLING_SUSPEND_DELAY_MS` | `1000` | milliseconds between sending `suspend` and writing `/sys/power/state` (clamped to 0..5000), so the UI's sleep screen refresh finishes first. The tests set `0`. |
| `KINDLING_INPUT_DIR` | `/dev/input` | directory scanned for `event*` |
| `KINDLING_POWER_DEV` | unset | power-key device opened in addition to the scan, without capability checks. It may be a FIFO carrying `struct input_event`, which is how the tests use it. |

## Behaviour

- **Input scan.** The daemon opens every `event*` device whose `EVIOCGBIT` capabilities include `EV_KEY` or `EV_ABS`.
  - Devices that report `KEY_POWER` are power keys. All opened devices count as activity sources.
  - If no device is found, the daemon carries on and rescans every poll interval.
  - It rescans when a device errors out, and on `SIGHUP`.
- **Plugged in.** While `charger_online=1` the idle timer is off (unless `KINDLING_IDLE_WHEN_PLUGGED=1`). The charger state is re-read before every idle suspend, so a cable plugged in since the last poll still prevents it. Unplugging counts as activity: the full idle timeout starts again from the moment the daemon notices (within one poll interval).
- **Suspend guard.** While `$KINDLING_NOSUSPEND` exists, neither the power key nor the idle timeout suspends: the request is dropped (no `suspend` event, frontlight untouched), the idle timer restarts, and the daemon logs `suspend blocked (usb drive attached), power key ignored` (or `idle timeout ignored`). `kindling-usbfiles attach` creates the file and `detach` removes it: on the device a suspend makes the computer lose the USB drive and the Kindle wakes again by itself (`docs/DEVICE-FACTS.md`, "USB files spike").
- **Power key.** A suspend starts on the power key's **release**, not its press. This works plugged in or not.
  - A `KEY_POWER` press (value 1) outside the debounce window arms the key; the release (value 0) while armed starts the suspend. Repeats (value 2) are ignored.
  - Why: on the PW2 the MAX77696 onkey-release interrupt is a wake source. Suspending on the press let the release land inside the kernel's device-suspend phase, which aborted the suspend (`wakeup irq pending`) or woke the device at once (diagnosed on the device 2026-11-30: the wake source decoded to the PMIC onkey interrupt).
  - A release more than 3 s after the press does not suspend: a long hold is reboot territory.
  - Suspending and draining input disarm the key, so the release of the wake press never starts a new suspend.
- **Suspend sequence.** On a power-key release or when the idle timeout runs out, the daemon:
  1. sets `state=suspending` and sends `suspend`;
  2. goes dark: frontlight brightness raw 0, backlight `bl_power` 4 (powerdown), and the indicator LED off: both MAX77696 LED cells get `manual_mode` 1 (taken from the charger) and `brightness` 0. The old `bl_power` and LED values go to `$KINDLING_DARK_STATE` first. The saved frontlight level is not touched;
  3. calls `sync()`;
  4. waits until `KINDLING_SUSPEND_DELAY_MS` (default 1000 ms) have passed since `suspend` was sent. Both UIs draw a full GC16 sleep screen on `suspend`, and the EPDC driver's suspend waits for an update in flight, stretching the kernel's wake-sensitive device-suspend phase from ~0.11 s to ~0.45 s;
  5. checks with `EVIOCGKEY` that `KEY_POWER` is up on every power-key device. If it is down it waits up to 3 s for the release; if it is still held then, the suspend is cancelled (logged) and the resume path below runs without writing `/sys/power/state`. If the ioctl fails (e.g. the FIFO stand-in of the tests), the daemon goes ahead;
  6. writes `mem\n` to `/sys/power/state`. The write blocks until resume.
- **After the write returns:**
  1. undo the dark: LED `brightness` back, then its old `manual_mode` (0 = the charger drives it again), `bl_power` back, then the remembered frontlight level; `$KINDLING_DARK_STATE` is removed. At startup a leftover state file (powerd died asleep) is undone the same way;
  2. drain pending input and disarm the power key;
  3. ignore power-key presses for 2 s, which swallows the wake press;
  4. reset the idle timer;
  5. re-read the battery;
  6. set `state=awake` and send `wake`.

  A failed write (for example `EBUSY` when a wakeup event aborts the suspend) is logged, and the daemon runs the same resume path. It does not retry.
- **Signals.** `SIGTERM`/`SIGINT` restore the remembered frontlight level and exit 0. `SIGPIPE` is ignored. Transient errors never make the daemon exit. The main loop does not allocate memory.
- **Clock.** Idle timing uses `CLOCK_MONOTONIC`, which does not advance during suspend.
- **Battery fallback.** If the max77696 `capacity` file is unreadable, the daemon falls back to `/sys/devices/system/wario_battery/wario_battery0/battery_capacity`, the Lab126 driver on the PW2.

## What is known about suspend on PW2 / 3.0.35-lab126

**Verified on our device** (2026-11-29, see `docs/DEVICE-FACTS.md`): `echo mem > /sys/power/state` suspends and resumes (about 0.7 s), and `g_ether` re-enumerates after resume. Observed: an idle suspend while connected over USB networking killed the SSH session, hence no idle suspend while plugged in.

The research below was done 2026-11-29, before that.

**Confirmed from the device code of an open-source Kindle e-reader app** (2026-11-29):

- That app never writes `/sys/power/state` itself. It leaves suspend to Amazon's `powerd`:
  - To trigger a suspend it simulates the power button (`lipc-set-prop com.lab126.powerd powerButton 1`, or `powerd_test -p`).
  - It listens for lipc events: `goingToScreenSaver`, `outOfScreenSaver`, `readyToSuspend`, `wakeupFromSuspend`, `charging`, `notCharging`.
  - It sets timed wakeups with `rtcWakeup <s>`, which powerd only accepts in the `readyToSuspend` state.
- PW2 paths it uses:
  - frontlight: `/sys/class/backlight/max77696-bl/brightness`
  - battery status: `/sys/class/power_supply/max77696-battery/status`
  - capacity: `/sys/devices/system/wario_battery/wario_battery0/battery_capacity`
  - charging: `/sys/devices/system/wario_charger/wario_charger0/charging`
  - cover hall sensor: `/sys/devices/system/wario_hall/wario_hall0/hall_enable`
- Its brightness scale is 0..24, set through the lipc `flIntensity` property. It writes raw sysfs only to turn the light off, and it marks the PW2 `canTurnFrontlightOff = no`. The raw `max_brightness` is not documented.
- It auto-detects input devices. The PW2 touch screen is usually `/dev/input/event1`. The power button reaches the app only through powerd events, so its code doesn't show which input device carries it.

**Community reports** (MobileRead; anecdotal):

- `/sys/power/state` offers `standby mem`.
- A user on a Paperwhite ran `echo mem > /sys/power/state` from cron while Amazon powerd was still running. The device suspended, and both the power button and USB plug-in woke it. An open SSH session stopped it from waking cleanly.
  <https://www.mobileread.com/forums/showthread.php?p=2784963>
- An older report on an unspecified Kindle says `echo mem` left the device "almost completely dead", with no USB wake, and only a reboot brought it back.
  <https://www.mobileread.com/forums/showthread.php?p=2524719>
- On a PW1, a timed wake worked with `rtcwake -d /dev/rtc1 -m no -s N` followed by `echo mem`. The RTC was **rtc1**, not rtc0. Battery readings were stale for 3–10 s after resume.
  <https://www.mobileread.com/forums/showthread.php?p=4320956>
- Amazon powerd's state machine, measured on a Kindle Touch and reported to match the PW2/PW3: active (~10 min) → screensaver (~60 s) → readyToSuspend (~5 s) → suspended. It stays in the screensaver state while charging.
  <https://www.mobileread.com/forums/showthread.php?p=2610501>
- **Unconfirmed:** that Amazon firmware wakes the PW2 by RTC every few minutes while it is suspended. No source was found.

## Needs on-device verification

1. Done (2026-11-29): `/sys/power/state` lists `standby mem`, and `echo mem` suspends and resumes. Still open: whether USB plug-in wakes the device.
2. Done: the power key is `max77696-onkey` (`/dev/input/event0`, `KEY_POWER`); presses and releases are both delivered (see "Power key" above).
3. Partly done: `max_brightness` of `max77696-bl` is 4095, and `/sys/devices/virtual/misc/frontlight` is a misc character device. Still open: whether brightness 0 really turns the light off, given that app's `canTurnFrontlightOff = no`.
4. Confirm that `max77696-charger/online` exists, and how it relates to `max77696-uic`.
5. Check that the EPDC (`mxc_epdc_fb`) survives suspend/resume without Amazon powerd, and that a full refresh on `wake` is enough.
6. Check the wake sources: which RTC (`rtc0` or `rtc1`) can wake the device, and whether `/sys/class/rtc/rtcN/wakealarm` works. This matters for a future periodic battery check or a deep-sleep timer.
7. Check Wi-Fi and USB networking (`g_ether`) across suspend. An active USB/SSH session may block or break resume.
8. Check whether battery values are stale right after resume. The daemon already re-reads the battery 5 s after resume; check that this is enough.

## Sysfs nodes (PW2, stock 3.0.35-lab126 kernel)

| Node | Use |
|---|---|
| `/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-bl.0/backlight/max77696-bl/brightness` (fallback `/sys/class/backlight/max77696-bl/`) | frontlight, raw 0..`max_brightness` (4095) |
| `.../max77696-bl/bl_power` | 4 while suspended, back to its old value (0) on wake |
| `/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.{0,1}/manual_mode` | 1 while suspended (LED taken from the charger), old value (0) on wake |
| `.../max77696-leds.{0,1}/leds/max77696-leds.{0,1}/brightness` | 0 while suspended, old value on wake |

The LED nodes come from the 2021 stock dump (`device-dump/firmware-dump/full-tree.txt`); the stock userspace never writes them (the kernel's charger driver drives the LED), and their semantics were inferred from the driver's attribute names, not read from its source.
