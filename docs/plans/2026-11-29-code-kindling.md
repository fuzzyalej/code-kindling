# Code Kindling Implementation Plan

> **2026-12-02:** KOReader was removed from Code Kindling; formats only it opened are in [the backlog](../BACKLOG.md). Kept as history.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a custom Buildroot-based Linux distribution ("Code Kindling") for a jailbroken Kindle PW2 that replaces the Amazon stack with a minimal, ad-free, custom e-reader OS — dual-booting safely alongside the stock OS.

**Architecture:** Buildroot cross-compiles a glibc ARM rootfs (busybox, runit, dropbear, custom C launcher, KOReader). The stock kernel 3.0.35 is kept as-is (proprietary EPDC modules require exact ABI match). The rootfs lives as a loop-mounted ext3 image on the user partition (p4). A boot-switcher script hooks into stock init via the existing `emergency.sh` mechanism in bridge.conf. Recovery is always possible by deleting a flag file from USB — no soldering needed.

**Tech Stack:** Buildroot (build system), C (UI + daemons), glibc, runit (init), busybox, FreeType2 (fonts), stb_image.h (images), dropbear (SSH), wpa_supplicant (WiFi), KOReader (document reader, pre-built)

**Spec:** `docs/superpowers/specs/2026-11-29-kindle-custom-os-design.md`

## Global Constraints

- **Target:** ARM Cortex-A9 (armv7-a+neon), glibc, Linux 3.0.35-lab126
- **Host build:** Linux only (Buildroot does not build on macOS). Use Docker (`docker run -it --rm -v $(pwd):/build ubuntu:22.04`) from macOS, or build natively on the existing Kali ARM host.
- **RAM budget:** Entire Code Kindling userspace must fit in <30MB RSS (device has 256MB total)
- **Display:** 758×1024, 8bpp grayscale (16 levels), direct framebuffer /dev/fb0, EPDC ioctls for refresh
- **No X11, no Wayland** — framebuffer-direct only
- **Stock p1 is NEVER modified** — Code Kindling rootfs lives on p4 as a loop image
- **Stock kernel binary + modules used as-is** — no kernel compilation
- **KOReader:** pre-built Kindle release, bundled at /opt/koreader/
- **All C code cross-compiled** via Buildroot's toolchain (`$(BUILDROOT)/output/host/bin/arm-linux-gnueabihf-gcc`)

## Review Focus

1. **Boot-switcher failure leaves device in stock mode** — if emergency.sh crashes or the loop mount fails, stock Kindle must boot normally, never hang. Test: corrupt rootfs.ext3 and verify stock boots.
2. **Framebuffer write outside display bounds** — kindle_fb_pixel/rect/blit with x≥758 or y≥1024 must clamp or reject, never write past the mmap'd region. Test: draw at (800, 1100) and verify no crash.
3. **Touch coordinate mapping** — raw touch events may have different resolution than the display (e.g., 0-4095 vs 0-758). Without calibration the UI is unusable. Test: tap corners and verify coordinates map to display corners.
4. **KOReader fails to launch** — if the KOReader binary is missing, corrupt, or missing a shared lib, the launcher must show an error on screen and return to home, not crash. Test: rename /opt/koreader and attempt launch.
5. **WiFi config with special characters in PSK** — wpa_supplicant config with quotes, backslashes, or unicode in SSID/PSK must be properly escaped. Test: connect with PSK containing `"` and `\`.

---

## File Structure

```
code-kindling/                      # NEW — top-level project directory
├── Makefile                        # Orchestrates: buildroot setup, build, deploy
├── configs/
│   └── kindle_pw2_defconfig        # Buildroot defconfig (rootfs-only, glibc, armv7a)
├── board/kindle/pw2/
│   ├── post-build.sh               # Buildroot hook: copy stock modules, overlay, build C apps
│   ├── post-image.sh               # Buildroot hook: package final rootfs.ext3
│   ├── stock-modules/              # Copied from device: /lib/modules/3.0.35-lab126/
│   └── rootfs-overlay/
│       ├── etc/
│       │   ├── sv/                 # runit service dirs
│       │   │   ├── syslogd/run
│       │   │   ├── dropbear/run
│       │   │   ├── usbnet/run
│       │   │   └── kindling-launcher/run
│       │   ├── runit/
│       │   │   ├── 1              # Stage 1: mount, modules, hostname
│       │   │   ├── 2              # Stage 2: runsvdir /etc/sv
│       │   │   └── 3              # Stage 3: shutdown
│       │   └── wpa_supplicant/
│       │       └── wpa_supplicant.conf
│       └── usr/share/kindling/
│           └── fonts/
│               └── DejaVuSans.ttf  # Default UI font (from Buildroot)
├── src/
│   ├── libkindle-eink/
│   │   ├── include/
│   │   │   └── kindle-eink.h       # Public API header
│   │   ├── kindle-fb.c             # Framebuffer open/close/pixel/rect/blit/clear
│   │   ├── kindle-epdc.c           # EPDC ioctl: refresh modes (GC16/DU/A2/GL16/AUTO)
│   │   ├── kindle-touch.c          # Touch input: open, read, gesture recognition
│   │   ├── kindle-font.c           # FreeType2 wrapper: load, measure, render glyphs
│   │   └── Makefile
│   ├── kindling-launcher/
│   │   ├── main.c                  # Event loop, screen routing
│   │   ├── home.c                  # Home screen: book list from /mnt/storage
│   │   ├── filemgr.c               # File manager: browse, create, delete
│   │   ├── settings.c              # Settings: WiFi, frontlight, sleep, system info
│   │   ├── statusbar.c             # Status bar: battery %, WiFi icon, clock
│   │   ├── koreader.c              # KOReader launch/return handling
│   │   ├── ui.h                    # Shared types (screen_t, rect_t, etc.)
│   │   └── Makefile
│   └── kindling-powerd/
│       ├── powerd.c                # Battery monitor, sleep/wake, frontlight, USB events
│       └── Makefile
├── scripts/
│   ├── emergency.sh                # Boot-switcher: THE key script, placed at /mnt/us/emergency.sh
│   ├── deploy.sh                   # Build + SCP to Kindle + reboot
│   ├── backup-stock.sh             # Backup stock p1 rootfs to p4
│   └── setup-first-time.sh         # First-time Kindle setup (create dirs, copy modules, etc.)
└── tests/
    ├── test-fb.c                   # Host-side: framebuffer ops with mocked mmap
    ├── test-touch.c                # Host-side: gesture recognition with synthetic events
    └── on-device/
        ├── test-epdc.sh            # On-device: draw patterns, verify EPDC refresh modes
        ├── test-touch-calibrate.sh # On-device: tap corners, print coordinates
        └── test-koreader.sh        # On-device: verify KOReader launches and exits cleanly
```

---

### Task 1: Buildroot Skeleton + Defconfig

**Files:**
- Create: `code-kindling/Makefile`
- Create: `code-kindling/configs/kindle_pw2_defconfig`
- Create: `code-kindling/board/kindle/pw2/post-build.sh`
- Create: `code-kindling/board/kindle/pw2/post-image.sh`

**Interfaces:**
- Consumes: nothing (first task)
- Produces: `make kindle-build` target that outputs `output/images/rootfs.ext3` (a bootable ext3 image with busybox, runit, dropbear, glibc for armv7-a+neon)

- [ ] **Step 1: Create project directory and top-level Makefile**

Create `code-kindling/Makefile` with targets:
- `buildroot-setup`: clones Buildroot 2024.02.x (LTS), symlinks board/ and configs/
- `kindle-build`: runs `make kindle_pw2_defconfig && make` inside buildroot/
- `deploy`: calls `scripts/deploy.sh`

- [ ] **Step 2: Write the Buildroot defconfig**

Create `configs/kindle_pw2_defconfig`. Key settings:
```
BR2_arm=y
BR2_cortex_a9=y
BR2_ARM_ENABLE_NEON=y
BR2_ARM_ENABLE_VFP=y
BR2_TOOLCHAIN_BUILDROOT_GLIBC=y
BR2_TARGET_GENERIC_HOSTNAME="kindling"
BR2_TARGET_GENERIC_ISSUE="Code Kindling"
BR2_INIT_RUNIT=y
BR2_SYSTEM_BIN_SH_BUSYBOX=y
BR2_PACKAGE_BUSYBOX=y
BR2_PACKAGE_DROPBEAR=y
BR2_PACKAGE_WPA_SUPPLICANT=y
BR2_PACKAGE_FREETYPE=y
BR2_TARGET_ROOTFS_EXT2=y
BR2_TARGET_ROOTFS_EXT2_3=y
BR2_TARGET_ROOTFS_EXT2_SIZE="200M"
# NO kernel build
BR2_LINUX_KERNEL=n
```

- [ ] **Step 3: Write post-build.sh**

Buildroot calls this after rootfs is assembled but before image creation. It must:
1. Copy stock kernel modules from `board/kindle/pw2/stock-modules/` into `$(TARGET_DIR)/lib/modules/`
2. Copy the rootfs-overlay into `$(TARGET_DIR)/`
3. Set permissions (runit stages executable, service run scripts executable)

- [ ] **Step 4: Write post-image.sh**

Runs after rootfs.ext3 is created. For now, just prints the image path and size.

- [ ] **Step 5: Run `make kindle-build` on the host**

Expected: Buildroot downloads toolchain + packages (~30 min first time), produces `output/images/rootfs.ext3`. Verify it's ext3 with `file output/images/rootfs.ext3`, check size is <200MB, and inspect contents with `debugfs -R "ls -l /" output/images/rootfs.ext3`.

- [ ] **Step 6: Verify rootfs boots under QEMU**

```bash
qemu-system-arm -M vexpress-a9 -kernel output/images/zImage \
  -dtb output/images/vexpress-v2p-ca9.dtb \
  -drive file=output/images/rootfs.ext3,if=sd,format=raw \
  -append "root=/dev/mmcblk0 rootfstype=ext3 console=ttyAMA0" \
  -nographic
```

This won't have the Kindle's EPDC or touchscreen, but verifies runit boots, services start, and dropbear listens. Build a minimal vexpress kernel in Buildroot alongside the rootfs for QEMU testing (separate defconfig target `kindle_pw2_qemu_defconfig`). The spec's anti-goal requires QEMU testability where possible.

- [ ] **Step 7: Commit**

```bash
git add code-kindling/
git commit -m "feat: Buildroot skeleton with kindle_pw2_defconfig

Produces a minimal ext3 rootfs (busybox, runit, dropbear, glibc)
targeting armv7-a+neon. No kernel build — stock kernel used as-is.
QEMU boot verified."
```

---

### Task 2: Runit Init + Service Definitions

**Files:**
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/runit/1`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/runit/2`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/runit/3`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/sv/syslogd/run`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/sv/dropbear/run`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/sv/usbnet/run`

**Interfaces:**
- Consumes: Task 1's rootfs with runit installed
- Produces: A rootfs where runit boots through 3 stages, starts syslogd, dropbear (SSH on port 22), and usbnet (g_ether gadget at 192.168.15.244)

- [ ] **Step 1: Write runit stage 1 (`etc/runit/1`)**

Mount proc, sysfs, devtmpfs, tmpfs. Set hostname to "kindling". Load stock kernel modules from `/lib/modules/3.0.35-lab126/`: specifically `g_ether.ko` (USB networking). Mount `/mnt/us` (p4, vfat) read-write for user storage access.

- [ ] **Step 2: Write runit stage 2 (`etc/runit/2`)**

`exec runsvdir /etc/sv` — starts all services.

- [ ] **Step 3: Write runit stage 3 (`etc/runit/3`)**

Sync, unmount filesystems, power off.

- [ ] **Step 4: Write service run scripts**

Each is a `#!/bin/sh` with `exec <daemon>`:
- `syslogd/run`: `exec syslogd -n` (busybox syslogd, foreground)
- `dropbear/run`: `exec dropbear -F -R` (foreground, generate keys on first run)
- `usbnet/run`: `exec sh -c 'modprobe g_ether host_addr=... dev_addr=...; ifconfig usb0 192.168.15.244 netmask 255.255.255.0 up; sleep infinity'`

- [ ] **Step 5: Rebuild and verify**

`make kindle-build`. Inspect rootfs: verify `/etc/runit/1` is executable, `/etc/sv/dropbear/run` exists. Check that `/lib/modules/` has the stock modules.

- [ ] **Step 6: Commit**

```bash
git commit -m "feat: runit init stages + syslogd, dropbear, usbnet services"
```

---

### Task 3: Boot-Switcher Script (emergency.sh)

**Files:**
- Create: `code-kindling/scripts/emergency.sh`
- Create: `code-kindling/scripts/setup-first-time.sh`
- Create: `code-kindling/scripts/backup-stock.sh`

**Interfaces:**
- Consumes: Task 2's rootfs image
- Produces: `emergency.sh` placed at `/mnt/us/emergency.sh` on the Kindle. When `/mnt/us/kindling/boot.flag` exists, it loop-mounts `rootfs.ext3` and does `switch_root` into Code Kindling. When the flag is absent, it exits cleanly and stock Kindle boots.

- [ ] **Step 1: Write emergency.sh**

This is the most critical script. It runs as root from stock init's bridge.conf pre-start (the `BRIDGE_EMERGENCY` check). Placed at `/mnt/us/emergency.sh`.

Logic sequence: check boot.flag → check rootfs.ext3 exists → stop Amazon services → loop-mount rootfs → move /proc, /sys, /dev into it → bind-mount /mnt/us as /mnt/storage → pivot_root → exec runit-init.

**Safety contract (every one of these must hold, test each):**
- boot.flag missing → `exit 0` → stock boots
- rootfs.ext3 missing → `exit 0` → stock boots
- rootfs.ext3 corrupt (mount fails) → `exit 0` → stock boots
- Any command fails → `exit 0` → stock boots (use explicit error checks, not `set -e`)
- Script must stop Amazon services before pivot: `stop <service> 2>/dev/null || true` for each of: framework, lab126_gui, powerd, cmd, todo, archive, rcm, otav3, dpmd, appmgrd, otaupd, tmd, volumd, pillow, webreader, mesquite

- [ ] **Step 2: Write setup-first-time.sh**

Script to run on the host to prepare the Kindle for first Code Kindling boot:
1. Copy rootfs.ext3 to Kindle via SCP
2. Copy emergency.sh to /mnt/us/emergency.sh
3. Create /mnt/us/kindling/ directory
4. Create boot.flag
5. Print recovery instructions

- [ ] **Step 3: Write backup-stock.sh**

Via RUNME.sh mechanism on the Kindle: `dd if=/dev/mmcblk0p1 of=/mnt/us/kindling/stock-backup.img bs=1M`

- [ ] **Step 4: Test the boot-switcher — flag absent**

Deploy emergency.sh to Kindle WITHOUT boot.flag. Reboot. Verify stock Kindle boots normally. The script should exit immediately.

- [ ] **Step 5: Test the boot-switcher — flag present, with rootfs**

Deploy rootfs.ext3 and emergency.sh. Create boot.flag. Reboot. Expected: device boots into Code Kindling, SSH accessible at 192.168.15.244 over USB. If it fails, hold power 20s, plug USB, delete boot.flag, reboot → stock Kindle.

- [ ] **Step 6: Commit**

```bash
git commit -m "feat: dual-boot switcher via emergency.sh

Hooks into bridge.conf's emergency.sh mechanism. Checks for boot.flag,
loop-mounts rootfs.ext3, pivot_roots into Code Kindling. Every failure
path falls back to stock Kindle boot."
```

---

### Task 4: Extract Stock Kernel Modules from Device

**Files:**
- Populate: `code-kindling/board/kindle/pw2/stock-modules/`
- Create: `code-kindling/scripts/extract-modules.sh`

**Interfaces:**
- Consumes: SSH access to stock Kindle (or USB storage access)
- Produces: `board/kindle/pw2/stock-modules/` directory containing the full `/lib/modules/3.0.35-lab126/` tree from the device — all .ko files, modules.dep, etc. These are copied into the rootfs by post-build.sh (Task 1).

- [ ] **Step 1: Write extract-modules.sh**

Via SSH or by mounting the p1 image with debugfs:
```bash
# Extract from device over SSH
ssh root@kindle "tar czf /mnt/us/modules.tar.gz /lib/modules/"
scp root@kindle:/mnt/us/modules.tar.gz .
tar xzf modules.tar.gz -C board/kindle/pw2/stock-modules/

# OR extract from p1 backup image via debugfs
```

- [ ] **Step 2: Run extraction and verify critical modules exist**

Check that `stock-modules/` contains at least:
- `mxc_epdc_eink.ko` and `mxc_epdc_fb.ko` (display)
- `cyttsp4_*.ko` (touchscreen)
- `g_ether.ko` (USB networking)
- WiFi driver (likely `ath6kl_sdio.ko` or similar)
- `modules.dep`

- [ ] **Step 3: Rebuild rootfs with real stock modules**

`make kindle-build`. Verify modules appear in rootfs at `/lib/modules/3.0.35-lab126/`.

- [ ] **Step 4: Commit (modules go in .gitignore with extraction script tracked)**

```bash
echo "board/kindle/pw2/stock-modules/" >> .gitignore
git commit -m "feat: stock kernel module extraction script

Extracts /lib/modules/ from device. Binary modules tracked via
extraction script, not in git (proprietary Amazon blobs)."
```

---

### Task 5: libkindle-eink — Framebuffer Core

**Files:**
- Create: `code-kindling/src/libkindle-eink/include/kindle-eink.h`
- Create: `code-kindling/src/libkindle-eink/kindle-fb.c`
- Create: `code-kindling/src/libkindle-eink/kindle-epdc.c`
- Create: `code-kindling/src/libkindle-eink/Makefile`
- Create: `code-kindling/tests/test-fb.c`

**Interfaces:**
- Consumes: Buildroot cross-compiler, `/dev/fb0` on device
- Produces:
  - `kindle_fb_open(void) → kindle_fb_t*` — opens /dev/fb0, mmaps 758×1024×1 (8bpp), returns handle
  - `kindle_fb_close(kindle_fb_t*)` — unmaps, closes
  - `kindle_fb_pixel(kindle_fb_t*, int x, int y, uint8_t gray)` — set single pixel (bounds-checked)
  - `kindle_fb_rect(kindle_fb_t*, kindle_rect_t r, uint8_t gray)` — fill rectangle
  - `kindle_fb_blit(kindle_fb_t*, kindle_rect_t r, uint8_t* data)` — copy buffer region
  - `kindle_fb_clear(kindle_fb_t*, uint8_t gray)` — fill entire screen
  - `kindle_fb_refresh(kindle_fb_t*, kindle_rect_t r, kindle_refresh_mode_t mode)` — trigger EPDC refresh
  - `kindle_refresh_mode_t` enum: `KINDLE_REFRESH_GC16`, `KINDLE_REFRESH_DU`, `KINDLE_REFRESH_A2`, `KINDLE_REFRESH_GL16`, `KINDLE_REFRESH_AUTO`
  - Note: `kindle_fb_text()` is defined in Task 7 (font rendering), not here — it depends on FreeType2

- [ ] **Step 1: Write test-fb.c (host-side, mocked framebuffer)**

Test framebuffer operations using a malloc'd buffer instead of mmap'd /dev/fb0. Verify:
- `kindle_fb_pixel` at (0,0), (757,1023) writes correct offset
- `kindle_fb_pixel` at (758,0), (0,1024), (-1,0) is clamped/rejected (no crash)
- `kindle_fb_rect` fills correct region
- `kindle_fb_clear` fills all 758*1024 bytes

Compile and run on host: `gcc -o test-fb tests/test-fb.c src/libkindle-eink/kindle-fb.c -DKINDLE_FB_MOCK -I src/libkindle-eink/include && ./test-fb`

- [ ] **Step 2: Run test to verify it fails**

Expected: compilation fails (files don't exist yet)

- [ ] **Step 3: Write kindle-eink.h**

Define all public types and function signatures. `kindle_fb_t` contains: fd, mmap pointer, width (758), height (1024), stride (758), bpp (8). `kindle_rect_t`: x, y, w, h. When `KINDLE_FB_MOCK` is defined, `kindle_fb_open` allocates a buffer instead of opening /dev/fb0.

- [ ] **Step 4: Implement kindle-fb.c**

Framebuffer operations. All drawing functions bounds-check: clamp coordinates to [0, width-1] × [0, height-1]. `kindle_fb_open`: open `/dev/fb0`, query `FBIOGET_VSCREENINFO` for dimensions, mmap. Under `KINDLE_FB_MOCK`: malloc(758*1024).

- [ ] **Step 5: Implement kindle-epdc.c**

EPDC refresh. The ioctl structure must match the stock kernel's `mxc_epdc_fb.h`. Reference: KOReader's `ffi/framebuffer_mxcfb.lua` for the exact ioctl numbers and struct layout. Key ioctl: `MXCFB_SEND_UPDATE` with `mxcfb_update_data` struct containing: update_region, waveform_mode, update_mode, update_marker, temp, flags.

- [ ] **Step 6: Run tests to verify they pass**

```bash
gcc -o test-fb tests/test-fb.c src/libkindle-eink/kindle-fb.c -DKINDLE_FB_MOCK -I src/libkindle-eink/include && ./test-fb
```
Expected: all assertions pass.

- [ ] **Step 7: Cross-compile and test on device**

```bash
arm-linux-gnueabihf-gcc -o test-epdc tests/on-device/test-epdc.c \
  src/libkindle-eink/kindle-fb.c src/libkindle-eink/kindle-epdc.c \
  -I src/libkindle-eink/include
scp test-epdc root@kindle:/tmp/
ssh root@kindle /tmp/test-epdc
```

Expected: rectangles and text appear on the e-ink display with correct refresh modes.

- [ ] **Step 8: Commit**

```bash
git commit -m "feat: libkindle-eink framebuffer + EPDC library

Direct /dev/fb0 rendering with EPDC refresh mode control.
Bounds-checked pixel/rect/blit/clear ops. Host-mockable for testing."
```

---

### Task 6: libkindle-eink — Touch Input

**Files:**
- Create: `code-kindling/src/libkindle-eink/kindle-touch.c`
- Create: `code-kindling/tests/test-touch.c`

**Interfaces:**
- Consumes: `/dev/input/event*` on device (Cyttsp4 touchscreen)
- Produces:
  - `kindle_touch_open(void) → kindle_touch_t*` — scans /dev/input/event* for touchscreen, opens it
  - `kindle_touch_read(kindle_touch_t*) → kindle_event_t` — blocking read, returns gesture
  - `kindle_touch_close(kindle_touch_t*)`
  - `kindle_event_t`: union with `type` field: `KINDLE_EVENT_TAP {x, y}`, `KINDLE_EVENT_SWIPE {dir, x1, y1, x2, y2}` (dir: UP/DOWN/LEFT/RIGHT), `KINDLE_EVENT_LONG_PRESS {x, y}`

- [ ] **Step 1: Write test-touch.c (host-side, synthetic events)**

Feed synthetic `input_event` structs into the gesture recognizer. Verify:
- Single touch-down + touch-up at same position within 300ms → TAP
- Touch-down + move >50px horizontally + touch-up → SWIPE LEFT/RIGHT
- Touch-down + move >50px vertically + touch-up → SWIPE UP/DOWN
- Touch-down held >500ms without move → LONG_PRESS
- Raw coordinates scaled to display dimensions (the touch panel may report 0-4095, display is 758×1024)

- [ ] **Step 2: Run test to verify it fails**

- [ ] **Step 3: Implement kindle-touch.c**

Open `/dev/input/event*`, identify the Cyttsp4 device via `EVIOCGNAME`. Read `EV_ABS` events (`ABS_MT_POSITION_X`, `ABS_MT_POSITION_Y`, `ABS_MT_TRACKING_ID`). Map raw coordinates to display coordinates using `EVIOCGABS` to get the axis range. Gesture state machine: accumulate events between `SYN_REPORT`, classify gesture on finger-up.

- [ ] **Step 4: Run host tests**

Expected: all gesture recognition tests pass with synthetic events.

- [ ] **Step 5: Cross-compile calibration test for device**

```bash
arm-linux-gnueabihf-gcc -o test-touch-cal tests/on-device/test-touch-calibrate.c \
  src/libkindle-eink/kindle-touch.c src/libkindle-eink/kindle-fb.c \
  src/libkindle-eink/kindle-epdc.c -I src/libkindle-eink/include
```

Deploy and run. Tap the four corners of the screen. Verify printed coordinates match expected positions (top-left near 0,0; bottom-right near 757,1023).

- [ ] **Step 6: Commit**

```bash
git commit -m "feat: touch input with gesture recognition

Cyttsp4 touchscreen via evdev. Coordinate scaling from raw to display.
Gesture state machine: tap, swipe (4-dir), long press."
```

---

### Task 7: libkindle-eink — Font Rendering

**Files:**
- Create: `code-kindling/src/libkindle-eink/kindle-font.c`

**Interfaces:**
- Consumes: FreeType2 (from Buildroot), kindle-fb.c
- Produces:
  - `kindle_font_load(const char* path, int size_px) → kindle_font_t*`
  - `kindle_font_free(kindle_font_t*)`
  - `kindle_font_measure(kindle_font_t*, const char* text) → kindle_text_metrics_t` (width_px, height_px, ascent, descent)
  - `kindle_fb_text(kindle_fb_t*, int x, int y, const char* text, kindle_font_t*, uint8_t gray)` — render text to framebuffer at position

- [ ] **Step 1: Write host-side font test**

Create `tests/test-font.c`. Using `KINDLE_FB_MOCK` mode, load a .ttf font, render text to the mock buffer, verify: glyphs produce nonzero pixels at expected positions, `kindle_font_measure` returns width > 0 for non-empty strings and 0 for empty string, rendering "A" produces pixels only within the measured bounding box.

Compile: `gcc -o test-font tests/test-font.c src/libkindle-eink/kindle-font.c src/libkindle-eink/kindle-fb.c -DKINDLE_FB_MOCK -I src/libkindle-eink/include -lfreetype`

- [ ] **Step 2: Run test to verify it fails**

- [ ] **Step 3: Implement kindle-font.c**

Initialize FreeType2 library. `kindle_font_load`: `FT_New_Face` from .ttf path, `FT_Set_Pixel_Sizes`. `kindle_fb_text(kindle_fb_t*, int x, int y, const char* text, kindle_font_t*, uint8_t gray)`: iterate characters, `FT_Load_Char` with `FT_RENDER_MODE_NORMAL` (8-bit grayscale), blit each glyph bitmap into the framebuffer at the correct offset, advancing x by `face->glyph->advance.x >> 6`. Handle UTF-8 by decoding to Unicode codepoints before `FT_Load_Char`.

- [ ] **Step 4: Run host tests to verify they pass**

- [ ] **Step 5: Cross-compile and test on device**

Render "Code Kindling" in DejaVu Sans at 32px onto the e-ink display. Verify text is legible and correctly positioned. Test with: ASCII, accented characters (é, ñ), and CJK if a suitable font is available.

- [ ] **Step 6: Commit**

```bash
git commit -m "feat: FreeType2 font rendering to framebuffer

UTF-8 text rendering with configurable font and size. Grayscale
glyph blitting to 8bpp framebuffer."
```

---

### Task 8: Kindling Launcher — Status Bar + Home Screen

**Files:**
- Create: `code-kindling/src/kindling-launcher/ui.h`
- Create: `code-kindling/src/kindling-launcher/statusbar.c`
- Create: `code-kindling/src/kindling-launcher/home.c`
- Create: `code-kindling/src/kindling-launcher/main.c`
- Create: `code-kindling/src/kindling-launcher/Makefile`

**Interfaces:**
- Consumes: libkindle-eink (all of: kindle-fb, kindle-epdc, kindle-touch, kindle-font)
- Produces: `kindling-launcher` binary that:
  - Draws a status bar at top: battery % (from `/sys/class/power_supply/max77696-battery/capacity`), WiFi indicator, clock (from `time()`)
  - Lists files in `/mnt/storage/` with filename, size, format badge (epub/pdf/cbz/txt). Book cover thumbnails deferred — MVP is a text list.
  - Handles tap on file → returns `home_action_t` with type `HOME_ACTION_OPEN_FILE` and filepath (used by Task 9 to launch KOReader)
  - Handles swipe up/down → paginate file list (`HOME_ACTION_NEXT_PAGE` / `HOME_ACTION_PREV_PAGE`)
  - Full-screen GC16 refresh on page changes
  - `home_action_t`: struct with `type` enum (`HOME_ACTION_NONE`, `HOME_ACTION_OPEN_FILE`, `HOME_ACTION_NEXT_PAGE`, `HOME_ACTION_PREV_PAGE`) and `char filepath[PATH_MAX]`

- [ ] **Step 1: Define ui.h**

Shared types: `screen_t` enum (`SCREEN_HOME`, `SCREEN_FILES`, `SCREEN_SETTINGS`), `home_action_t` struct (see Produces above), `statusbar_draw(kindle_fb_t*, kindle_font_t*)`, `home_draw(kindle_fb_t*, kindle_font_t*, const char* dir, int page)`, `home_handle_event(kindle_event_t) → home_action_t`.

- [ ] **Step 2: Implement statusbar.c**

`statusbar_draw`: read battery from sysfs, format time with `strftime`, draw a 40px tall bar at top of screen: left-aligned "Code Kindling", right-aligned "95% 14:32". Use `kindle_fb_rect` for background, `kindle_fb_text` for labels.

- [ ] **Step 3: Implement home.c**

`home_draw`: `opendir`/`readdir` on `/mnt/storage/`, filter for readable formats (epub, pdf, cbz, cbr, djvu, txt, mobi, fb2). Sort alphabetically. Display as a list: each row is 60px tall, shows filename and size. 15 items per page. `home_handle_event`: tap on row → return `OPEN_FILE` with full path; swipe left/right → next/prev page.

- [ ] **Step 4: Implement main.c**

Event loop:
1. `kindle_fb_open()`, `kindle_touch_open()`, `kindle_font_load("/usr/share/kindling/fonts/DejaVuSans.ttf", 24)`
2. Draw status bar + home screen
3. `kindle_fb_refresh` with GC16
4. Loop: `kindle_touch_read` → `home_handle_event` → redraw if needed
5. On `OPEN_FILE`: (placeholder) print path and redraw home

- [ ] **Step 5: Cross-compile, deploy, test on device**

```bash
make -C src/kindling-launcher CC=arm-linux-gnueabihf-gcc
scp src/kindling-launcher/kindling-launcher root@kindle:/tmp/
ssh root@kindle /tmp/kindling-launcher
```

Expected: home screen appears on e-ink display showing files from storage. Tapping a file prints its path. Swiping paginates.

- [ ] **Step 6: Commit**

```bash
git commit -m "feat: launcher with status bar and home screen

Lists books from /mnt/storage with touch navigation. Status bar
shows battery and clock. Direct framebuffer rendering via libkindle-eink."
```

---

### Task 9: Kindling Launcher — KOReader Integration

**Files:**
- Create: `code-kindling/src/kindling-launcher/koreader.c`
- Modify: `code-kindling/src/kindling-launcher/main.c` — wire OPEN_FILE to koreader_launch

**Interfaces:**
- Consumes: `home_handle_event` returning `OPEN_FILE` action with filepath
- Produces: `koreader_launch(const char* filepath) → int` — forks, execs KOReader with the file, waits for exit, returns exit code. On return, the launcher redraws the home screen.

- [ ] **Step 1: Implement koreader.c**

`koreader_launch`:
1. `fork()`
2. Child: `chdir("/opt/koreader")`, set `LD_LIBRARY_PATH=/opt/koreader/libs`, exec `./reader.lua <filepath>`
3. Parent: `waitpid()` — block until KOReader exits
4. On return: return exit code (0 = success, nonzero = error)
5. Error handling: if `/opt/koreader/reader.lua` doesn't exist, return -1 (caller shows error on screen)

- [ ] **Step 2: Wire into main.c**

When `home_handle_event` returns `OPEN_FILE`:
1. Clear screen
2. Call `koreader_launch(filepath)`
3. If return != 0: draw error message ("KOReader failed to open: <file>")
4. Redraw status bar + home screen
5. Full GC16 refresh

- [ ] **Step 3: Download and package KOReader for the rootfs**

Fetch the latest KOReader Kindle release from GitHub releases. Extract to `board/kindle/pw2/koreader/`. Add to post-build.sh: copy to `$(TARGET_DIR)/opt/koreader/`.

- [ ] **Step 4: Test on device**

Tap a book file. Expected: KOReader opens the file. Press back/home in KOReader. Expected: returns to Code Kindling home screen. Test with: an EPUB, a PDF, a CBZ. Test with a missing KOReader binary — expected: error message on screen, return to home.

- [ ] **Step 5: Commit**

```bash
git commit -m "feat: KOReader integration — tap book to read

Launches KOReader for EPUB/PDF/CBZ/DJVU. Returns to launcher on exit.
Graceful error handling when KOReader binary is missing."
```

---

### Task 10: WiFi Configuration

**Files:**
- Create: `code-kindling/src/kindling-launcher/settings.c` (WiFi section)
- Modify: `code-kindling/src/kindling-launcher/main.c` — add SCREEN_SETTINGS routing
- Modify: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/sv/wpa_supplicant/run` (if not created)

**Interfaces:**
- Consumes: libkindle-eink (UI), wpa_supplicant, wpa_cli
- Produces: `settings_wifi_draw(kindle_fb_t*, kindle_font_t*)` — shows saved networks, scan results. `settings_wifi_handle_event(kindle_event_t) → action`. Writes `/etc/wpa_supplicant/wpa_supplicant.conf` and signals wpa_supplicant to reconnect.

- [ ] **Step 1: Write wpa_supplicant service run script**

```bash
#!/bin/sh
exec wpa_supplicant -i wlan0 -c /etc/wpa_supplicant/wpa_supplicant.conf -D nl80211,wext
```

- [ ] **Step 2: Implement WiFi settings screen**

Two states:
- **Saved networks list**: show configured SSIDs, tap to connect/forget. "Scan" button.
- **Scan results**: run `wpa_cli scan && wpa_cli scan_results`, show SSIDs with signal strength. Tap to connect → prompt for PSK (on-screen keyboard or pre-configured).

For PSK input without an on-screen keyboard (MVP): write a config file on the host, SCP it over. The settings screen shows connection status and IP address.

- [ ] **Step 3: Test WiFi connection on device**

Enable WiFi, scan for networks. Connect to a known network. Verify: `wpa_cli status` shows COMPLETED, `ifconfig wlan0` shows an IP, `ping -c1 8.8.8.8` works, dropbear is reachable over WiFi.

- [ ] **Step 4: Test PSK with special characters**

Create a wpa_supplicant.conf entry with PSK containing `"` and `\` characters. Verify: config file is properly escaped (the `"` appears as `\"` inside the psk="" value), `wpa_supplicant` parses it without error, connection succeeds if the PSK is correct.

- [ ] **Step 5: Commit**

```bash
git commit -m "feat: WiFi configuration via wpa_supplicant

Scan and connect to WiFi networks. Settings screen shows connection
status and IP. PSK entry via config file (on-screen keyboard deferred).
Special characters in PSK properly escaped."
```

---

### Task 11: Power Management Daemon

**Files:**
- Create: `code-kindling/src/kindling-powerd/powerd.c`
- Create: `code-kindling/src/kindling-powerd/Makefile`
- Create: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/sv/kindling-powerd/run`

**Interfaces:**
- Consumes: sysfs paths (battery, frontlight, power button via input events)
- Produces: `kindling-powerd` daemon that:
  - Reads `/sys/class/power_supply/max77696-battery/capacity` and `status` periodically (every 60s)
  - Writes frontlight brightness to `/sys/devices/virtual/misc/frontlight` (or the max77696-bl path)
  - Monitors power button via `/dev/input/event*` (KEY_POWER)
  - On power button press: `echo mem > /sys/power/state` (suspend to RAM)
  - On idle timeout (configurable, default 10 min): suspend
  - On wake: resume, trigger full display refresh
  - Exposes battery/frontlight state via a simple file: `/tmp/kindling-status` (JSON or key=value, read by statusbar.c)

- [ ] **Step 1: Implement powerd.c**

Main loop with `poll()` on power button input device + periodic timer:
1. Read battery state → write to `/tmp/kindling-status`
2. On KEY_POWER event → suspend (`echo mem > /sys/power/state`)
3. On resume → write "wake" event to a pipe the launcher reads
4. Frontlight control: read desired brightness from `/tmp/kindling-frontlight` (written by settings), write to sysfs

- [ ] **Step 2: Write runit service script**

```bash
#!/bin/sh
exec kindling-powerd
```

- [ ] **Step 3: Test on device**

Verify: battery status appears in `/tmp/kindling-status`. Press power button → device sleeps (screen goes blank, low power). Press power button again → device wakes, screen refreshes. Frontlight: `echo 50 > /tmp/kindling-frontlight` → frontlight adjusts.

- [ ] **Step 4: Commit**

```bash
git commit -m "feat: power management daemon

Battery monitoring, suspend/resume on power button, frontlight
control via sysfs. Idle timeout suspend. Status exposed for launcher."
```

---

### Task 12: File Manager

**Files:**
- Create: `code-kindling/src/kindling-launcher/filemgr.c`
- Modify: `code-kindling/src/kindling-launcher/main.c` — add SCREEN_FILES routing

**Interfaces:**
- Consumes: libkindle-eink (UI), POSIX filesystem APIs
- Produces: `filemgr_draw(kindle_fb_t*, kindle_font_t*, const char* cwd)` and `filemgr_handle_event(kindle_event_t) → action`. Full file browser: navigate directories, see file sizes/types, delete files, create folders.

- [ ] **Step 1: Implement filemgr.c**

Directory listing with:
- Current path shown at top
- Entries sorted: directories first (with "/" suffix), then files
- Each row: icon (folder/file), name, size (human-readable: KB/MB)
- Tap directory → navigate into it
- Tap file → offer "Open with KOReader" or "Delete" (long-press for delete)
- Tap ".." row → navigate up
- Swipe for pagination

- [ ] **Step 2: Add navigation bar**

Bottom 60px of screen: three touch targets — [Home] [Files] [Settings]. Highlight current screen. Tap to switch. This lives in main.c and is shared across all screens.

- [ ] **Step 3: Test on device**

Navigate to `/mnt/storage/documents/`. Verify files are listed with correct sizes. Navigate into a subdirectory and back. Delete a test file. Create a folder.

- [ ] **Step 4: Commit**

```bash
git commit -m "feat: file manager with navigation bar

Browse, navigate, delete files and create folders. Bottom nav bar
shared across home/files/settings screens."
```

---

### Task 13: Settings Screen + Frontlight Control

**Files:**
- Modify: `code-kindling/src/kindling-launcher/settings.c` — add frontlight, sleep, system info sections

**Interfaces:**
- Consumes: kindling-powerd status file, sysfs, libkindle-eink
- Produces: Complete settings screen with sections: WiFi (from Task 10), Frontlight (brightness slider), Sleep (timeout selector), System (IP, free space, uptime, version, SSH toggle, USB mass storage toggle, reboot, boot-to-stock toggle)

- [ ] **Step 1: Implement frontlight slider**

Horizontal bar showing brightness 0-100%. Tap left/right halves to decrease/increase by 10%. Current value read from sysfs, written to `/tmp/kindling-frontlight` for powerd.

- [ ] **Step 2: Implement system info section**

Display: hostname, IP address (from `ifconfig wlan0`), free space (`statvfs("/mnt/storage")`), uptime (`/proc/uptime`), Code Kindling version (compiled-in string), kernel version (`uname`).

SSH toggle: `sv up dropbear` / `sv down dropbear` — shows "SSH: ON (port 22)" or "SSH: OFF".
USB mass storage toggle: switches USB gadget between `g_ether` (networking) and `g_mass_storage file=/dev/mmcblk0p4` (Kindle appears as USB drive). Shows current mode.
Reboot button: tap → confirm → `reboot`.
Boot-to-stock: tap → remove `/mnt/us/kindling/boot.flag` → `reboot` → stock Kindle boots.

- [ ] **Step 3: Test on device**

Adjust frontlight — verify brightness changes. Check system info is correct. Tap "Boot to Stock" — verify Kindle reboots into stock Amazon OS. Re-enable Code Kindling by creating boot.flag and rebooting.

- [ ] **Step 4: Commit**

```bash
git commit -m "feat: settings screen with frontlight, system info, boot toggle

Frontlight brightness control, system info display, reboot and
boot-to-stock toggle for easy dual-boot switching."
```

---

### Task 14: Polish — Boot Splash + Deploy Script

**Files:**
- Create: `code-kindling/assets/splash.raw` (758×1024 8bpp grayscale boot logo)
- Modify: `code-kindling/board/kindle/pw2/rootfs-overlay/etc/runit/1` — add splash display
- Create: `code-kindling/scripts/deploy.sh`
- Modify: `code-kindling/Makefile` — add `deploy` target

**Interfaces:**
- Consumes: all previous tasks
- Produces: Polished boot experience (splash screen while services start), one-command deploy workflow

- [ ] **Step 1: Create boot splash**

A simple 758×1024 raw 8bpp image: "Code Kindling" text centered, version below. Generated by a small C program or a script using ImageMagick. Displayed immediately in runit stage 1 by writing directly to /dev/fb0: `cat /usr/share/kindling/splash.raw > /dev/fb0` followed by EPDC GC16 refresh ioctl.

- [ ] **Step 2: Write deploy.sh**

```bash
#!/bin/sh
# Build and deploy to Kindle in one step
set -e
cd "$(dirname "$0")/.."
make kindle-build
KINDLE_IP="${1:-192.168.15.244}"
scp output/images/rootfs.ext3 root@$KINDLE_IP:/mnt/us/kindling/rootfs.ext3
ssh root@$KINDLE_IP reboot
echo "Deployed. Kindle rebooting into Code Kindling."
```

- [ ] **Step 3: End-to-end test**

From a clean state: `make deploy`. Verify: Kindle reboots, splash appears within 3 seconds, home screen within 10 seconds, all features work (books, KOReader, WiFi, settings, file manager, frontlight, power button sleep/wake).

- [ ] **Step 4: Commit**

```bash
git commit -m "feat: boot splash and one-command deploy

Splash screen displayed immediately on boot. deploy.sh builds and
pushes rootfs to Kindle in one step. End-to-end boot time <10s."
```

---

## Dependency Graph

```
Task 1 (Buildroot skeleton)
  └── Task 2 (runit + services)
        └── Task 3 (boot-switcher) ← Task 4 (stock modules) also feeds into Task 2
              └── DEVICE BOOTS INTO CODE KINDLING (SSH works)
                    ├── Task 5 (libkindle-eink: framebuffer)
                    │     ├── Task 6 (libkindle-eink: touch)
                    │     └── Task 7 (libkindle-eink: fonts)
                    │           └── Task 8 (launcher: status bar + home)
                    │                 ├── Task 9 (KOReader integration)
                    │                 ├── Task 10 (WiFi)
                    │                 ├── Task 12 (file manager)
                    │                 └── Task 13 (settings + frontlight)
                    └── Task 11 (powerd) — independent of UI, runs in parallel
Task 14 (polish) depends on all above
```

Tasks 5-7 (libkindle-eink) are sequential. Tasks 9, 10, 11, 12, 13 can be developed in parallel after Task 8.
