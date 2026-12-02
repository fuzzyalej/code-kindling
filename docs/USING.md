# Using Code Kindling

A short guide to the device. Paths like `kindling/…` and `documents/…` are
on the Kindle's storage: `/mnt/storage/…` over SSH in Code Kindling,
`/mnt/us/…` on stock, the root of the USB drive when stock is connected to a
computer.

The bottom bar has three screens: **Home**, **Organize** and **Settings**.
The top bar shows battery (with a bolt while charging), WiFi bars (or ✈ in
airplane mode) and the clock. Lists and grids page with ◀ ▶ or a swipe
(left or up = next).

## Adding books

Copy books into `documents/` on the storage. Each folder directly in
`documents/` is a **shelf**; books in its subfolders belong to it too.

```sh
scp "Dune.epub" root@192.168.15.244:/mnt/storage/documents/
scp -r "Science Fiction" root@192.168.15.244:/mnt/storage/documents/
```

Over USB networking use `192.168.15.244`; over WiFi use the Kindle's WiFi
address (Settings → System → System information), which needs SSH keys
(see [SSH](#ssh)). Home picks up new books after a wake, after a book closes,
or with Organize → Rescan. While Code Kindling runs, the Kindle can't be a USB
drive (its own system lives on that storage); for USB transfer, boot to stock.

**Opens in the reader:** EPUB, PDF, CBZ, FB2, XPS. **Shown but not opened
yet:** MOBI/PRC, AZW, AZW3, TXT, CBR, DJVU (a tap says so).

## Home

- A grid of covers, 3 × 3 per page. Books you have read come first, most
  recent first; then the rest, newest file first.
- **Tabs**: All, then one per shelf.
- **Search**: tap the field at the top and type; it filters by title, author
  or file name as you type. ✕ clears it.
- Covers appear in the background; until then a book shows a plain title
  card.
- Tap a cover to read. Home never moves or deletes anything.

## Organize

Where shelves and books are managed. It only ever shows books, never system
files.

- **+ New shelf**, **Rescan**, and a list of shelves with their book counts;
  **Unshelved** holds books directly in `documents/` (or elsewhere on the
  storage).
- In a shelf: **Rename**, **Delete** (its books move to Unshelved; nothing is
  ever deleted with a shelf), **Select** (pick several books to move or
  delete).
- Tap a book: **Move to…**, **Rename** (the file name; the extension stays)
  or **Delete** (asks first).

Every change is a real folder or file change, so SSH and the USB drive show
the same thing.

## Reading

- Tap the right side (or swipe left) for the next page, the left third (or
  swipe right) for the previous one. Tap a link in the book to follow it.
- Tap the **centre** for the menu; tap outside it to close:
  - top: **Library** (back to Home), the title, **Contents**;
  - bottom: **Light** (− / bar / +), text size **A− / A+**, typeface
    **Literata / Inter**, and where you are (`Chapter 4 · 12% · page 50 of
    6386`; the page count appears once it has been counted in the
    background).
  - PDF, CBZ and XPS: Library, Contents (if the file has one), Light and the
    page number.
- A faint line at the bottom shows how far you are.
- The book always reopens where you left it.
- Every few pages the screen does a full refresh to clear ghosting
  (Settings → Reading → Full refresh every).

## Sleep

- Press the power button to sleep, again to wake. After a while without use
  the Kindle sleeps by itself (Settings → Device → Sleep after; default
  10 min), but never while a cable or charger is connected.
- The sleep screen is a graffiti slogan (a different one each time), the
  cover of the book you are reading, or blank: Settings → Display → Sleep
  screen. A book's cover is available after you have opened it once.
- If you fill in Settings → Owner, every sleep screen ends with "If found,
  please contact: …".

## Settings

| Group | What's in it |
|---|---|
| **Network** | WiFi; SSH on/off; Internet over USB; Airplane mode |
| **Display** | Frontlight; Sleep screen (Graffiti / Book cover / Blank) |
| **Reading** | Default text size and typeface (with a sample); Full refresh every 1, 3, 6, 10, 20 pages or Never. Applies to the next book opened |
| **Device** | Battery details; Time zone; Network time on/off; Sync now; Sleep after (5, 10, 30 min, Never); Device name (below) |
| **Owner** | Name, phone, email for the sleep screen |
| **System** | Install update; Run a script; Logs; System information; Credits; USB file transfer |

At the bottom: **Reboot** and **Boot to stock Kindle**. Every choice is saved
in `kindling/settings.conf` and survives reboots and updates.

**Device name** (Settings → Device) is what the Kindle is called on your
networks: its hostname, the name your WiFi router lists, and the product name
your computer shows for the USB connection (made by "Code Kindling"). It is
kept to lowercase letters, digits and `-` (up to 63; "Sam's Kindle" becomes
`sams-kindle`; nothing left means `kindling`), and saved that way. WiFi uses
the new name at once (the DHCP lease is renewed); the USB name changes after
the next restart.

### WiFi

Settings → Network → WiFi lists networks. Tap a saved one to connect, an
unsaved secured one to type its password (WPA/WPA2 personal), the connected
one to forget it (or long-press any saved network).

From a computer, create `kindling/wifi.txt`; it is imported (and then
deleted) when the launcher starts, or with the **Import** button:

```
ssid=My Home
psk=my secret passphrase
ssid=Cafe          # open network: no psk line
hidden=1           # optional, after an ssid=: a hidden network
```

Saved networks are in `kindling/wpa_supplicant.conf` (only the derived key is
stored, never the passphrase; it is still enough to join that network, so
treat the storage accordingly). Delete that file and reboot to forget all
networks.

### SSH

- Without keys: `ssh root@192.168.15.244`, password `kindling`, over the USB
  cable only.
- Put your public keys in `kindling/authorized_keys` and reboot: then only
  keys are accepted, over USB **and** WiFi.
- Settings → Network → SSH turns the SSH server off and on; the choice
  survives reboots. It asks before turning SSH off.

### Internet over USB

Settings → Network → Internet over USB routes the Kindle's traffic through
your computer while WiFi is not connected (for network time, for example).
On the computer (its USB side at `192.168.15.201/24`):

```sh
sudo sysctl -w net.ipv4.ip_forward=1
sudo iptables -t nat -A POSTROUTING -s 192.168.15.0/24 -j MASQUERADE
```

### Updates, scripts and logs (System)

- **Install update**: copy a new `rootfs.ext3` (and optionally
  `rootfs.ext3.md5` and `emergency.sh`) into `kindling/update/`, then tap
  Install update. The Kindle checks the file, reboots into the new image on
  trial, and goes back to the old one if it doesn't come up. See
  [INSTALL.md](INSTALL.md#7-updating).
- **Run a script**: lists `kindling/scripts/*.sh`. It runs with `sh` as root,
  for up to 60 s (tap to stop), and shows the output.
- **Logs**: Boot log, Services log, System log, Previous boot.

### Back to stock

**Boot to stock Kindle** deletes `kindling/boot.flag` and reboots into the
Amazon software. To return, create `kindling/boot.flag` again (for example on
the USB drive) and restart. When nothing responds, plug in the USB cable and
hold the power button ~20 s: stock starts. More in
[RECOVERY.md](RECOVERY.md).
