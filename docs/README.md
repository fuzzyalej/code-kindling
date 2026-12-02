# Code Kindling documentation

Start with the [project README](../README.md) (what it is, fast install).

## Guides

| Document | For |
|---|---|
| [INSTALL.md](INSTALL.md) | Installing from a stock Kindle, updating, back to stock, uninstalling |
| [USING.md](USING.md) | Using the device: Home, Organize, the reader, Settings, WiFi, SSH |
| [RECOVERY.md](RECOVERY.md) | Getting back to stock in every situation; how the boot switcher fails safe |
| [PRINCIPLES.md](PRINCIPLES.md) | Why the project exists and the rules it follows |
| [ARCHITECTURE.md](ARCHITECTURE.md) | How it works: boot, storage, programs, refresh, updates, logs |
| [DEVELOPMENT.md](DEVELOPMENT.md) | Repository layout, host tests, render shots, the deploy loop |

## References

| Document | For |
|---|---|
| [BUILD.md](BUILD.md) | Build reference: host prerequisites, make targets, services, boot contract, adding a package |
| [TOOLCHAIN.md](TOOLCHAIN.md) | Why the toolchain is softfp + glibc 2.38 on a 3.0.35 kernel |
| [EARLY-BOOT.md](EARLY-BOOT.md) | The optional early-boot hook: design, safety gate, install, staged test plan |
| [DEVICE-FACTS.md](DEVICE-FACTS.md) | Facts measured on the device (paths, timings, spike results) |
| [BACKLOG.md](BACKLOG.md) | Open ideas and decided-but-not-scheduled work |
| `src/*/README.md` | Developer reference for each program and library |
| [package/kindling-mupdf/README.md](../package/kindling-mupdf/README.md) | How MuPDF is built and linked |

## Design history

These are records of decisions at the time they were made. They are **not**
updated as the code changes; where they disagree with the code or the guides
above, the code wins.

- [plans/](plans/README.md): implementation plans, task by task
- [reviews/](reviews/README.md): safety reviews of the early boot hook
