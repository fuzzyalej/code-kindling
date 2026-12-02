# Toolchain & libc vs. the stock 3.0.35 kernel

> **2026-12-02:** KOReader was removed from Code Kindling. The softfp ABI
> and glibc were chosen so its prebuilt `kindlepw2` package would run; that
> is why KOReader appears below. No binary in the image needs them any more
> (stock tools such as `iptables` run chrooted in the stock root, on the
> stock libc). The toolchain stays because it is built, tested and verified
> on the device; the kernel constraint (point 3) still applies in full.

Code Kindling keeps the **stock Kindle PW2 kernel (3.0.35-lab126)**. When the
toolchain was chosen it also had to run the prebuilt **KOReader `kindlepw2`**
package (since removed). Together these fixed three things:

1. **ABI: soft-float EABI** (`arm-linux-gnueabi`, `-mfloat-abi=softfp`,
   VFPv3/NEON), with loader `/lib/ld-linux.so.3`. The stock FW 5.12.2.2
   userspace looks like this:

   * glibc 2.20 (`/lib/ld-2.20.so`, `libc-2.20.so`)
   * interpreter `/lib/ld-linux.so.3`
   * `Tag_CPU_arch: v7`, `Tag_FP_arch: VFPv3`, no `Tag_ABI_VFP_args`

   KOReader's `kindlepw2` build matched it. The hard-float `kindlehf` build
   needs FW ≥ 5.16.3, which the PW2 never gets, so it is **not** an option.
2. **glibc**, because KOReader's binaries were glibc-linked. The stock glibc
   is 2.20, and ours had to be **≥** that so the symbol versions resolved.
3. **Must run on Linux 3.0.35.**

## Decision

| Item | Choice |
|------|--------|
| Toolchain | Buildroot 2024.02.13 **internal** toolchain (option b below) |
| libc | **glibc 2.38** (`2.38-81-gc8cb4d2…`) |
| Kernel headers | **3.2.102** (`BR2_KERNEL_HEADERS_VERSION`, `…_CUSTOM_3_2`) |
| glibc `--enable-kernel` | 3.2 (derived from the headers) |
| GCC | 12.4.0 (C and C++) |
| ABI | `BR2_ARM_EABI=y`, `BR2_ARM_FPU_NEON=y`, i.e. `-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp` |
| Loader | `/lib/ld-linux.so.3`, the same path as stock |
| Cross prefix | `output/host/bin/arm-buildroot-linux-gnueabi-` (post-build adds `arm-linux-gnueabi-*` aliases) |

This deviates from the original plan, which assumed `gnueabihf`. The spec's
libc choice, glibc, is kept.

## Why glibc 2.38 runs on a 3.0 kernel

The official minimum kernel for glibc ≥ 2.24 is 3.2, and `configure` refuses
`--enable-kernel` below 3.2. That floor only applies at build time. At
runtime:

### 1. The "FATAL: kernel too old" check was removed in glibc 2.36

The check used to live in the dynamic loader (`_dl_discover_osversion` and
`DL_SYSDEP_OSCHECK`). It compared `uname -r` with the configured minimum and
aborted. glibc 2.36 NEWS says:

> The Linux kernel version check has been removed along with the
> LD_ASSUME_KERNEL environment variable. The minimum kernel used to built
> glibc is still provided through NT_GNU_ABI_TAG ELF note and also printed
> when libc.so is issued directly.

Running `grep -r "kernel too old"` over the glibc-2.38 sources finds nothing.
`file` prints "for GNU/Linux 3.2.0" because of the ELF ABI note, but nothing
checks the note anymore. The kernel never looked at it in the first place.

### 2. Nothing glibc assumes at 3.2 is missing from 3.0

`--enable-kernel=X` sets `__LINUX_KERNEL_VERSION`, which turns on
`__ASSUME_*` macros. Each macro drops the runtime fallback for one syscall. In
glibc 2.38 (`sysdeps/unix/sysv/linux/kernel-features.h` plus
`arm/kernel-features.h`):

* **Unconditional assumptions** (made at any minimum version): statfs64,
  pselect/ppoll, set_robust_list, `*_CLOEXEC`/`*_NONBLOCK` flags (2.6.27),
  preadv/pwritev (2.6.30), **sendmmsg (3.0)**, the direct socket syscalls
  (ARM EABI has had them since 2.6.x), recvmmsg (2.6.33), accept4 (ARM
  2.6.36) and SysV IPC. **All of these exist in 3.0.35.**
* **Version-guarded assumptions**: the lowest guard is **3.15**
  (renameat2). After that come execveat 3.19, mlock2 4.4/4.7, statx 4.11,
  time64 5.1, clone3 5.3, faccessat2 5.8, close_range 5.9 and more. With
  `--enable-kernel=3.2` none of them are assumed, so glibc keeps the ENOSYS
  fallbacks.
* **No guard falls between 3.0 and 3.2.** A glibc built for 3.2 is
  therefore functionally identical to one built for 3.0. On ARM,
  `set_robust_list` is also detected at runtime below 3.14.3.
* For syscall numbers the 3.0 kernel doesn't know, such as the time64 calls
  (403+), ARM returns `-ENOSYS` through `sys_ni_syscall`. Only the private
  `0xf0000+` range raises SIGILL. So the fallbacks are actually taken.

Do not raise the kernel headers above 3.2.x, and do not use Buildroot's
default 6.x headers. glibc would then be configured with `--enable-kernel=6.x`
and would assume statx, time64, clone3 and others, which break on the Kindle.
`BR2_PACKAGE_GLIBC_KERNEL_COMPAT` is a fallback if newer headers are ever
needed.

### 3. Other packages

Buildroot compiles busybox, dropbear, wpa_supplicant and the rest against the
3.2 headers. Those headers are a superset of what 3.0 offers. The only 3.1/3.2
additions are things like `process_vm_readv`, which none of our packages
use. **Our own C code** should treat ENOSYS as possible for anything newer
than 3.0, for example `getrandom()` (3.17): use `/dev/urandom` instead.

### 4. Prebuilt binaries on glibc 2.38 (history: KOReader)

glibc uses symbol versioning and is backward compatible. A binary linked
against glibc 2.19 or 2.20 (stock Kindle tools, or KOReader `kindlepw2` when
we shipped it) asks for `GLIBC_2.4`…`GLIBC_2.20` symbols, and 2.38 still
provides all of them. Since the loader path (`/lib/ld-linux.so.3`) and the
float ABI (softfp) also match, such binaries load against our libc unchanged.

Before choosing, I checked `koreader-kindlepw2-v2026.07.1.zip` with readelf
only, without running anything:

* `luajit` is `ELF 32-bit ARM EABI5, interpreter /lib/ld-linux.so.3,
  for GNU/Linux 3.0.35`, with `Tag_CPU_arch: v7`, `Tag_FP_arch: VFPv3` and
  no `Tag_ABI_VFP_args`. That makes it softfp.
* The highest glibc symbol version required by any ELF in the package is
  **`GLIBC_2.12`**.
* KOReader bundles its own `libstdc++.so.6`, `libz`, `libfreetype` and the
  rest. From the system it needs only `libc.so.6`, `libm.so.6`,
  `libpthread.so.0`, `librt.so.1`, `libdl.so.2`, `libutil.so.1`,
  `ld-linux.so.3` and `libgcc_s.so.1`. glibc 2.38 still ships the
  pthread/rt/dl/util sonames as compat stubs, and GCC provides `libgcc_s`.
  Optional helpers also link `liblipc`, `libX11` and `libglib`, which are
  Kindle-framework only and not needed outside the stock OS.

## Options considered

* **(a) koxtoolchain `kindlepw2`** (crosstool-ng: `arm-kindlepw2-linux-gnueabi`,
  glibc 2.19/2.20-era, 3.0.35 headers), wired in as
  `BR2_TOOLCHAIN_EXTERNAL_CUSTOM`. It is what KOReader itself uses and it
  matches stock exactly. **Not chosen** for these reasons:
  * We would have to build a crosstool-ng toolchain from source on this
    aarch64 host with gcc 16. That means ancient glibc built by a modern
    host and an extra 1 h+ fragile step outside Buildroot.
  * The rootfs would carry an unmaintained 2014-era glibc.
  * It gives no runtime advantage given points 1–4.

  It stays the **fallback** if on-device testing ever shows a glibc-2.38 vs
  3.0 problem. In that case build koxtoolchain, then set
  `BR2_TOOLCHAIN_EXTERNAL=y`, `BR2_TOOLCHAIN_EXTERNAL_CUSTOM=y`,
  `BR2_TOOLCHAIN_EXTERNAL_PATH=…/x-tools/arm-kindlepw2-linux-gnueabi`,
  `BR2_TOOLCHAIN_EXTERNAL_CUSTOM_PREFIX="arm-kindlepw2-linux-gnueabi"`,
  `BR2_TOOLCHAIN_EXTERNAL_CUSTOM_GLIBC=y`,
  `BR2_TOOLCHAIN_EXTERNAL_HEADERS_3_0=y`, the matching
  `BR2_TOOLCHAIN_EXTERNAL_GCC_*`, and `BR2_TOOLCHAIN_EXTERNAL_CXX=y`.
* **(b) Buildroot internal glibc, softfp.** **Chosen.** One maintained,
  reproducible toolchain, built entirely by `make kindle-build`, with a
  current glibc. Point 1 removes the reason we would need an older one.
* **(c) Reuse the stock glibc 2.20 from p1.** Fragile: no matching sysroot
  or headers, so Buildroot packages would be built against a different libc
  than they run on. Last resort only.
* **musl or uClibc-ng.** These have no kernel check, but KOReader's prebuilt
  binaries needed glibc and `/lib/ld-linux.so.3`. Rejected at the time.
* **Hard-float (`gnueabihf`).** That was the first attempt. It couldn't run
  KOReader `kindlepw2` or stock binaries (loader `/lib/ld-linux-armhf.so.3`,
  VFP argument passing). Rejected. Softfp costs little: VFP and NEON
  instructions are still used, and floats are only passed in integer
  registers at call boundaries.

## Verifying

* On the host: `file output/target/bin/busybox` should report
  `ELF 32-bit LSB executable, ARM, EABI5 version 1 (SYSV), dynamically
  linked, interpreter /lib/ld-linux.so.3, for GNU/Linux 3.2.0`.
  `readelf -A` should show `Tag_FP_arch: VFPv3` and **no**
  `Tag_ABI_VFP_args`.
* On the device, from the stock shell with the image loop-mounted at `$M`:
  `chroot $M /bin/busybox uname -a` should print without "kernel too old", and
  `chroot $M /lib/libc.so.6` prints the glibc banner. This is also a safe
  check that runs before any boot switch.
