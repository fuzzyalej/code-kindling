# Using Code Kindling

A short guide to the device. Paths like `kindling/…` and `documents/…` are
on the Kindle's storage: `/mnt/storage/…` over SSH in Code Kindling,
`/mnt/us/…` on stock, the root of the USB drive when stock is connected to a
computer.

The bottom bar has four screens: **Home**, **Get Books**, **Organize** and
**Settings**.
The top bar shows battery (with a bolt while charging), WiFi bars (or ✈ in
airplane mode) and the clock. Lists and grids page with ◀ ▶ or a swipe
(left or up = next).

## Adding books

Copy books into `documents/` on the storage. Each folder directly in
`documents/` is a **shelf**; books in its subfolders belong to it too.
`documents/` is a small drive image of its own (see
[USB drive](#usb-drive-files-mode)), so books can also go in over USB.

```sh
scp "Dune.epub" root@192.168.15.244:/mnt/storage/documents/
scp -r "Science Fiction" root@192.168.15.244:/mnt/storage/documents/
```

Over USB networking use `192.168.15.244`; over WiFi use the Kindle's WiFi
address (Settings → System → System information), which needs SSH keys
(see [SSH](#ssh)). Home picks up new books after a wake, after a book closes,
or with Organize → Rescan.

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

## Get Books

Finds free, DRM-free books and saves them on the shelf **Downloaded**. It
needs a network: WiFi, or Internet over USB. Nothing goes out until you
search, open a list or tap Get; opening the tab sends nothing.

- **Search**: type a title or author and tap Search. Every source that is
  on is asked at once, up to 20 results each; this takes up to 20 s. Cancel
  stops it.
- **Browse**: with the field empty, the tab lists what can be browsed:
  Gutenberg · Popular, Standard Ebooks · New, unglue.it · Free books. Tap a
  list to see its first page.
- **Results** show the title, then author · language · source (and Article
  or PDF where it applies). A source that did not answer is a gray row, for
  example "Gutenberg: no answer"; the others still count.
- Tap the row's button: **Get** queues the book, then **Queued**,
  **Downloading…** (no percentage), then **On shelf** (tap to open it). If it
  fails the button says **Failed**; tap to retry. Tap Queued or Downloading…
  and **Stop** ends it; nothing half-written is kept. Downloads go one at a
  time and keep running while you use other screens. The Kindle stays awake
  while one runs.
- Tap the row itself for details (summary, source, language) with Close and
  Get / Open / Retry. For a **Failed** book the details also say why it
  failed ("Download failed: …"), every time you open them.
- **On shelf** means that book is already saved. "You have another edition"
  means your library has a book with the same title and author, from
  anywhere.
- **Where files go:** `documents/Downloaded/`, named `Author - Title.epub`
  (or `.pdf`, …); a name that exists gets ` (2)`, ` (3)`. Nothing is ever
  overwritten. The file type is checked from the file itself; a web page
  instead of a book is thrown away. The book then shows on Home and in
  Organize like any other. With the USB drive attached to a computer
  ("Files" mode), saving says the library isn't available.
- **Network messages:** "Airplane mode is on" (button: Turn off), "WiFi is
  off" (Turn on WiFi), "Not connected" (Network settings). After Turn off or
  Turn on WiFi the screen may say "Not connected" until WiFi is up; open
  the tab again.
- **The clock and certificates.** Every address is checked with HTTPS, and
  there are two different certificate messages:
  - "Couldn't check the server's certificate. This usually means the clock
    is wrong" — the certificate looked expired or not yet valid. That is
    what a date far off looks like: check the date and time (Settings →
    Device → Sync now).
  - "This site's certificate isn't trusted by the Kindle. Try another
    source." — the clock is fine; the site's certificate chain doesn't end
    in a certificate authority the Kindle knows. Changing the clock won't
    help. Try another source; a newer Code Kindling image brings an updated
    list of certificate authorities. (For Project Gutenberg the Kindle
    already retries on the gutenberg.pglaf.org mirror.)

  The first such failure of a session pops up its message; after that, tap
  the Failed row to read the reason.
- **Settings → Reading → Book languages:** English, Spanish, French, German,
  Italian, Portuguese; at least one stays on. Results in another known
  language are hidden. **Sources:** switch each source on or off. Standard
  Ebooks and unglue.it are browse-only.

The sources:

| Source | What it gives |
|---|---|
| **Project Gutenberg** | Public-domain books, found through Gutendex, which is often slow and can answer "no answer" within the 20 s limit. Books come as EPUB without images; if www.gutenberg.org fails (also with a certificate error), one retry goes to the gutenberg.pglaf.org mirror, whose certificate is checked too. |
| **Wikisource** | Texts from the Wikisource of each language, as EPUB made by ws-export.wmcloud.org. |
| **Elejandría** | Spanish books. Its own search needs JavaScript, so the Kindle downloads its public sitemap (about 400 KB) and matches your words on the device. Titles and authors come from the page addresses, without accents. |
| **Wikipedia** | Articles, saved as PDF in the mobile layout. |
| **Internet Archive** | Public-domain EPUBs that are not for lending. |
| **arXiv** | Papers as PDF. Off by default. |
| **Standard Ebooks** | Browse only: the newest carefully made EPUBs, English. |
| **unglue.it** | Browse only: free ebooks, most popular first. |

Free does not mean safe everywhere. You decide what to download: Elejandría
marks some books public domain that are not so in every country.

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
| **Network** | WiFi; SSH on/off; USB usage (Network / Files / Nothing); Internet over USB; Airplane mode |
| **Display** | Frontlight; Sleep screen (Graffiti / Book cover / Blank) |
| **Reading** | Default text size and typeface (with a sample); Full refresh every 1, 3, 6, 10, 20 pages or Never (applies to the next book opened); Book languages; Sources |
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
  cable only (USB usage: Network).
- Put your public keys in `kindling/authorized_keys` and reboot: then only
  keys are accepted, over USB **and** WiFi.
- Settings → Network → SSH turns the SSH server off and on; the choice
  survives reboots. It asks before turning SSH off.

### USB usage

Settings → Network → **USB usage** decides what the USB port does:

| Mode | The port is |
|---|---|
| **Network** (default) | a network card: SSH over the cable, Internet over USB |
| **Files** | a USB drive named KINDLING holding your books |
| **Nothing** | off (charging still works) |

It is separate from the SSH switch (which only turns the SSH server on or
off). SSH and Internet over USB need Network mode. The choice is saved in
`kindling/settings.conf`. Files is refused until your books are in the books
image (see below); if it says so, restart the Kindle.

### USB drive (Files mode)

Your books live in `kindling/documents.img`, a FAT drive image mounted as
`documents/`. On the first boot after the update, everything in `documents/`
is moved into it, once (`kindling/documents.migrated` marks it done). The
image takes most of the free space on the storage, keeping room for an update.

1. Settings → Network → USB usage → Files.
2. Plug the Kindle into a computer. It shows **Connected to computer**
   (the open book is closed first, at the same page) and the computer sees a
   drive called **KINDLING** with only your books: shelves are its folders.
3. Add, rename or delete books there. Eject the drive on the computer.
4. The Kindle returns to Home with the library rescanned.

With the cable still in after the eject, Home shows a **Connect to computer**
button to attach again. **Stop** on the Connected screen takes the books back
without ejecting. Pulling the cable also takes them back. The Kindle doesn't
sleep while the drive is attached, and a wall charger does nothing.

Things to know:

- Books that are in the real `documents/` folder at boot, for example added
  while running stock, are moved into the image. On a name clash both are
  kept: the new one becomes `name (2).ext`.
- The stock Kindle software doesn't see the books any more, nor its own
  dictionaries and books, which were in `documents/` too. Stock shows the
  image as a file, `kindling/documents.img`.
- Books outside `documents/` stay in the library but aren't on the drive.
- Computer busy with the drive (it refuses the eject)? Eject it there first.
- **Stop** says "Can't stop yet" while the computer still has the drive
  mounted: eject it there; the Kindle then returns to Home by itself.

### Internet over USB

Settings → Network → Internet over USB (Network mode only) routes the Kindle's traffic through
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
  trial, and goes back to the old one if it doesn't come up. Once the new
  image is kept, the previous one (`kindling/rootfs.ext3.old`) is deleted
  if the storage is too full for another update. See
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
