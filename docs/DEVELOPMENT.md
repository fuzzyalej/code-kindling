# Developing Code Kindling

How the repository is laid out, how to test without the device, and the
loop for trying changes on it. Build details (host workarounds, adding a
package, the service list, the boot contract) are in [BUILD.md](BUILD.md);
how the pieces fit together is in [ARCHITECTURE.md](ARCHITECTURE.md).

## Repository layout

| Path | What |
|---|---|
| `Makefile` | entry point: Buildroot setup, image builds, QEMU, host tests (`make help`) |
| `configs/kindle_pw2_defconfig` | the device's Buildroot config (`kindle_pw2_qemu_defconfig` is generated from it) |
| `external.desc`, `external.mk`, `Config.in`, `package/` | the BR2_EXTERNAL tree: one package per program in `src/`, plus runit, the bundled MuPDF build and the reader fonts |
| `src/libkindle-eink/` | framebuffer, e-ink refresh, fonts, touch, keyboard, sleep screens |
| `src/kindling-launcher/` | Home, Organize, Get Books, Settings |
| `src/kindling-fetch/` | the Get Books helper (HTTPS, catalogue adapters, file checks) |
| `src/kindling-reader/` | the reader and its helper modes |
| `src/kindling-powerd/` | power daemon |
| `src/kindling-splash/` | boot splash |
| `board/kindle/pw2/rootfs-overlay/` | files copied into the image: runit stages, `/etc/sv/*` services, helper scripts in `/usr/sbin`, `CREDITS.txt` |
| `board/kindle/pw2/post-build.sh`, `post-image.sh` | stock modules/firmware into the image, enabled services, image checks |
| `board/kindle/pw2/stock-addons/` | the optional early-boot upstart job for the stock root |
| `board/kindle/pw2/stock-modules/`, `stock-firmware/` | your device's modules and firmware (gitignored, from `scripts/extract-modules.sh`) |
| `board/qemu/` | QEMU overlay, `run-qemu.sh`, `smoke-test.sh` |
| `board/host/` | host compiler and `crypt.h` workarounds |
| `scripts/` | host-side scripts (install, deploy, backup, early hook) and `emergency.sh`, the boot switcher that runs on the Kindle |
| `tests/` | host tests: `tests/*.c` (libkindle-eink), `launcher/`, `fetch/`, `reader/`, `powerd/`, `splash/`, `scripts/` (shell scripts against stubs), `on-device/` (programs run by hand on the Kindle) |
| `assets/` | the splash art and the sleep-screen slogans |
| `docs/` | see [docs/README.md](README.md) |

Each program's `README.md` under `src/` is its developer reference:
interfaces, environment variables, test list, on-device checklist.

## Host tests

```sh
make test               # every suite; ends with "=== all host test suites passed ==="
```

`make test` needs FreeType for the host. It uses the system's
(`pkg-config freetype2`) if there is one, otherwise it builds Buildroot's
`host-freetype` into `output/host`. `make test-fetch` also needs the libexpat headers and python3. The fixtures in
`tests/fetch/fixtures/` are captured by hand (see its README) and the tests
never use the network. The reader suites also need MuPDF for the
host: `make host-mupdf` builds it into `output/host-mupdf` with the same
options as the image (it runs automatically as part of `make test`).

One suite at a time:

| Target | Suite |
|---|---|
| `make test-eink` | libkindle-eink (`tests/`) |
| `make test-launcher` | launcher unit tests + the event loop fed through a FIFO |
| `make test-fetch` | kindling-fetch: parsers and adapters on saved answers, `get`, the CLI (never the network) |
| `make test-reader` | reader unit tests, document layer, page view |
| `make test-mupdf-link` | libkindle-eink + MuPDF in one program with one FreeType |
| `make test-powerd` | powerd unit + integration tests |
| `make test-splash`, `make test-png` | splash rendering and its PNG encoder |
| `make test-scripts` | `emergency.sh`, early hook, install scripts, run scripts, firewall, settings helper (all against stubs; nothing contacts a device) |

To run a suite by hand with Buildroot's FreeType and MuPDF (from the
repository root, after `make kindle-build` or `make host-mupdf`; use `gcc`
explicitly if `cc` is aliased to something else in your shell):

```sh
FT=$PWD/output/host MU=$PWD/output/host-mupdf

LD_LIBRARY_PATH=$FT/lib make -C src/kindling-launcher test CC=gcc \
  FREETYPE_CFLAGS=-I$FT/include/freetype2 FREETYPE_LIBS="-L$FT/lib -lfreetype"
                                     # -> "test_loop: all checks passed"
make -C tests test CC=gcc FREETYPE_CFLAGS=-I$FT/include/freetype2 \
  FREETYPE_LIBS="-L$FT/lib -lfreetype" RUNENV=LD_LIBRARY_PATH=$FT/lib
                                     # -> "ALL TESTS PASSED"
LD_LIBRARY_PATH=$FT/lib make -C src/kindling-reader test CC=gcc \
  FREETYPE_CFLAGS=-I$FT/include/freetype2 \
  MUPDF_CFLAGS=-I$MU/include MUPDF_LIBS="-L$MU/lib -lmupdf -lmupdf-third -lm"
sh tests/scripts/run.sh              # TEST_SH=dash, or busybox sh, for other shells
```

`make -C src/<program> sanitize` runs the same tests under ASan and UBSan.
Run `make -C src/<program> clean` when you switch between host and cross
builds: the host tests build in the source directories.

## Render shots

The launcher and the reader can draw every screen into a memory framebuffer
and save it, so you can look at a UI change without the device:

```sh
LD_LIBRARY_PATH=$FT/lib make -C src/kindling-launcher render CC=gcc \
  FREETYPE_CFLAGS=-I$FT/include/freetype2 FREETYPE_LIBS="-L$FT/lib -lfreetype"
make -C src/kindling-launcher clean  # -> tests/launcher/out/*.pgm (+ .png with ImageMagick)

LD_LIBRARY_PATH=$FT/lib make -C src/kindling-reader render CC=gcc \
  FREETYPE_CFLAGS=-I$FT/include/freetype2 \
  MUPDF_CFLAGS=-I$MU/include MUPDF_LIBS="-L$MU/lib -lmupdf -lmupdf-third -lm"
                                     # -> tests/reader/out

SPLASH_PREVIEW_DIR=/tmp/splash make test-splash   # splash previews as PNG
```

## Cross-compile check

After `make kindle-build`, the cross toolchain is in `output/host/bin`
(`arm-buildroot-linux-gnueabi-gcc`) with the sysroot in `output/staging`. To
check that a program builds for the device without warnings:

```sh
X=$PWD/output
make -C src/kindling-launcher clean all \
  CC=$X/host/bin/arm-buildroot-linux-gnueabi-gcc AR=$X/host/bin/arm-buildroot-linux-gnueabi-ar \
  FREETYPE_CFLAGS=-I$X/staging/usr/include/freetype2 FREETYPE_LIBS="-L$X/staging/usr/lib -lfreetype"
make -C src/kindling-launcher clean
make cross-mupdf-link                # the reader's link line against the built MuPDF
```

The code must build with `-Wall -Wextra -Werror -std=gnu11` and run on
kernel 3.0.35: avoid syscalls newer than 3.0 (`getrandom`, `memfd_create`,
`copy_file_range`, `statx`, `renameat2`, …). See [TOOLCHAIN.md](TOOLCHAIN.md).

## The deploy loop

```sh
git commit -am "…"       # our packages rebuild only when `git describe` changes
make deploy              # build, upload rootfs.ext3.new, reboot (the update is on trial)
ssh root@192.168.15.244 'tail -n 50 /mnt/storage/kindling/boot.log'
```

- Touch the screen after the reboot, or the trial update is rolled back on
  the next boot (that is the point: an image that can't draw or take touch
  never sticks).
- Storage is small once `documents.img` is there: if the upload doesn't fit
  (image + 16 MiB), deploy deletes an older `rootfs.ext3.old` first, and
  aborts if it still doesn't fit. The launcher also deletes `.old` after a
  good boot when less than `rootfs.ext3` + 64 MB is free.
- To rebuild one package without committing:
  `make -C buildroot O=$PWD/output BR2_EXTERNAL=$PWD kindling-launcher-rebuild all`.
- `/etc/kindling-release` in the image (shown in Settings → System
  information) is the `git describe` of the build; `-dirty` means
  uncommitted changes.
- For quick experiments you can also copy one binary over SSH and restart its
  service (`sv restart kindling-launcher`); the next update replaces it.
- `KINDLING_DEBUG=1` makes the launcher log every gesture and the reader log
  MuPDF's warnings; service output is in `/run/kindling/runsvdir.log`.

QEMU (`make qemu-build`, `make qemu-smoke`, `make qemu-run`) boots the same
userspace on an emulated ARM board, without the display: useful for runit,
services and SSH.

## Design records

`docs/plans/` (implementation plans) and `docs/reviews/` (safety reviews) are **historical records**: they describe
what was decided and why at the time, and are not kept up to date. The code,
the `src/*/README.md` files and the docs at the top of `docs/` describe what
is true now. A new feature normally starts as a spec, then a plan; open ideas
go in [BACKLOG.md](BACKLOG.md), and facts measured on the device go in
[DEVICE-FACTS.md](DEVICE-FACTS.md).
