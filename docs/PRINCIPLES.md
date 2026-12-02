# Why Code Kindling exists, and how it is built

## Why

The stock Paperwhite 2 runs a Java VM, X11 and about 20 Amazon daemons that
take ~170 MB of its 256 MB of RAM. It is slow and comes with a store, ads and
telemetry. The owner has root on the device and wanted two things: a fast,
quiet e-reader that does only what they need, and to learn embedded Linux by
building a whole system with Buildroot, from the boot switch to the pixels.

Code Kindling started out launching KOReader for books. KOReader worked, but
it felt heavy and full of options the owner didn't need, so it was replaced by
a small reader of our own on MuPDF, and removed (2026-12-02).

## Principles

These come from the intent, goals and anti-goals written down for each
milestone. When a change conflicts with one of them,
the principle wins or the principle gets changed on purpose.

### Never brick the device; there is always a way back to stock

- The stock root partition (p1) is never written by the normal install or by
  Code Kindling itself. Our whole system is one image file on the user
  partition, loop-mounted at boot. (The optional early-boot hook and boot
  splash swap each add or replace exactly one file on p1, with installers
  that check everything first and an uninstaller.)
- Getting back must need no soldering, no serial console and no computer: a
  USB cable plugged in at boot always gives stock, and three boots that never
  reach a working, touched home screen fall back to stock by themselves.
- A stock backup is taken before the first switch, and the install refuses to
  enable Code Kindling without one.
- Updates never overwrite the running image. A new image boots on trial and
  is rolled back automatically if it never reaches a good boot.
- The boot switcher never uses `set -e`, checks every command, and every path
  ends in "carry on with stock". Every failure mode has a host test.

### Our own small programs, in C, for e-ink

- The user interface (launcher, reader, sleep screen, keyboard, splash) is
  written in C by the project, directly on the framebuffer and the e-ink
  controller. No X11, no toolkit, no web view.
- No over-engineered UI framework: this is a 16-gray e-ink screen, not a
  phone. Flat screens, pages instead of scrolling, no animations, no
  shadows, no icons where a word will do, touch targets at least 60 px tall.
- Few options. A setting exists because the owner asked for it. The reader
  has two text choices (size and typeface) and shows nothing but the page
  while reading.
- Third-party code is used where writing our own would be silly (Linux,
  BusyBox, runit, dropbear, wpa_supplicant, FreeType, MuPDF), and kept
  minimal: MuPDF is built without its CJK/Noto fonts and JavaScript, and
  dependencies the image doesn't need stay out.

### E-ink first

Every screen update picks its refresh mode on purpose:

- screen and page changes: a full GC16 refresh (clean, no ghosting);
- touch feedback: DU (fast, black and white only; gray is never pushed with
  DU);
- small changes (a row, the clock, a cover tile): partial GL16;
- page turns in the reader: GL16, with a full GC16 every few pages to clear
  ghosting (configurable).

Nothing that runs in the background (covers, page counting) may delay a tap
or a page turn.

### What you see on the device is what you see over SSH

- A shelf is a folder in `documents/`. Creating, renaming or deleting a
  shelf, or moving a book, changes the folders; scp and the USB drive show
  the same structure.
- Renaming a book renames the file. There is no hidden database to get out of
  sync: covers and reading positions are caches keyed by the book's content.
- Everything Code Kindling keeps lives in one visible folder,
  `kindling/`, on the user partition, as plain text files where possible
  (`settings.conf`, `wifi.txt`, `authorized_keys`, logs).

### No cloud, nothing phones home

No store, no sync, no accounts, no ads, no telemetry. Get Books searches
free catalogues only when you search or browse, and downloads only what you
tap; nothing is sent on its own. The only outgoing traffic you don't start
yourself is network time (`pool.ntp.org`), which can be turned off in
Settings.

### The device works without a computer

Everything you set on the device survives a reboot and an update. WiFi
passwords, SSH, the clock, the sleep screen, installing an update, reading
logs and running a script are all in Settings. A computer is needed only to
build images and to copy files onto the device.

### Safe with your files

- Home only shows and opens books; it can't move or delete anything, so a
  stray tap never loses a book. Changes happen in Organize, with
  confirmations.
- Deleting a shelf never silently deletes books.
- Every file operation stays inside the user storage and never touches
  `kindling/`.
- A broken book can crash only a helper process, never Home.

### Testable without the device

Most of the system can be tested on a Linux PC: the C programs run against a
mock framebuffer, screens can be rendered to PNG, the boot scripts run
against stubbed commands, and the image boots in QEMU. The device is for
final checks, which are recorded in [DEVICE-FACTS.md](DEVICE-FACTS.md).

## Non-goals

- Other Kindle models (the design is PW2-specific, though it could be
  adapted).
- A new kernel: the stock 3.0.35 kernel and its proprietary e-ink driver are
  reused as they are.
- Amazon services of any kind, DRM-protected books, audio.
- Searching inside books, highlights, notes, dictionaries, PDF reflow.
