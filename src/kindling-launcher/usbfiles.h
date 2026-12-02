/*
 * usbfiles.h — USB file transfer (Settings → Network → USB usage = Files):
 * the state files of the usb service and kindling-docimg, and the
 * "Connected to computer" screen.
 *
 * $KINDLING_USB_STATE (/run/kindling-usb), written by the usb service:
 *   mode=network|files|none  link=none|host|charger|unknown  medium=none|attached
 * The service writes the line "usb" to the events FIFO after every change;
 * the launcher re-reads the file then, and after a book closes.
 *
 * $KINDLING_DOCIMG_STATE (/run/kindling-docimg), written by kindling-docimg at
 * boot: state=mounted|folder|unavailable, reason=, size_mb=, free_mb=, imported=.
 *
 * $KINDLING_USBFILES (/usr/sbin/kindling-usbfiles) attach|detach|status: the
 * launcher calls attach (and detach from the Stop button); the service calls
 * detach on eject or unplug. Exit 0 ok, 1 failed (one line on stderr; a busy
 * folder: "busy: <pid> <comm>, …"); status prints idle or attached.
 *
 * Logs "usbfiles: …" lines ("kindling-launcher: " prefix) on stderr.
 */
#ifndef KL_USBFILES_H
#define KL_USBFILES_H

#include "ui.h"

#include <stddef.h>

typedef struct {
    char mode[8];  /* "network" (default), "files", "none" */
    char link[8];  /* "none" (default), "host", "charger", "unknown" */
    int attached;  /* medium=attached */
} kl_usb_state_t;

/* Parse $KINDLING_USB_STATE. Missing file -> mode "network", link "none",
 * attached 0 and 0; -1 only on a read error (st holds the defaults). */
int kl_usb_state_read(kl_usb_state_t *st);
/* The same from text (unknown keys and bad values ignored). */
void kl_usb_state_parse(const char *text, kl_usb_state_t *st);

typedef struct {
    char state[12];    /* "mounted", "folder" (default), "unavailable" */
    char reason[128];  /* why not mounted, "" if none given */
    int size_mb, free_mb; /* -1 unknown */
} kl_docimg_state_t;

/* Parse $KINDLING_DOCIMG_STATE. Missing file -> state "folder", 0; -1 only
 * on a read error. */
int kl_docimg_state_read(kl_docimg_state_t *st);
void kl_docimg_state_parse(const char *text, kl_docimg_state_t *st);
/* System information's value: "2536 MB, 1200 MB free", or
 * "not in use — <reason>" ("not in use" without a reason). */
void kl_docimg_label(const kl_docimg_state_t *st, char *buf, size_t n);

/* 1 iff mode files and (link host or attached): a computer is there (the
 * level; the launcher attaches on the edge, kl_usb_edge_update). */
int kl_usb_wants_screen(const kl_usb_state_t *st);

/* Attach on the edge, not the level: after an eject or Stop the cable is
 * still in (mode=files link=host medium=none), and attaching again would make
 * the drive pop back after every eject. */
typedef struct {
    char last_link[8]; /* "" before the first read */
    int used;          /* the Connected screen already ran for this connection */
} kl_usb_edge_t;
void kl_usb_edge_init(kl_usb_edge_t *e);
/* Feed a fresh state. 1 = show the Connected screen now: link went to host
 * from anything else (the first read counts, with medium none), or the medium
 * is attached and the screen hasn't run for this connection (a launcher
 * restart). Leaving Files or the link leaving host ends the connection. */
int kl_usb_edge_update(kl_usb_edge_t *e, const kl_usb_state_t *st);
/* The screen ran (or its attach failed): no more automatic attach until the
 * link leaves host. */
void kl_usb_edge_used(kl_usb_edge_t *e);
/* Home's "Connect to computer" button: mode files, not attached, and either
 * link unknown (no host detection) with charger_online, or link host with
 * the automatic attach already used for this connection. */
int kl_usb_wants_button(const kl_usb_state_t *st, int charger_online, const kl_usb_edge_t *e);
/* charger_online from powerd's status file ($KINDLING_STATUS); 0 if unknown. */
int kl_usb_charger_online(void);

/* The list from a helper's "busy: 123 kindling-cover, 77 sh" line (anywhere
 * in out) into buf; 0, or -1 (no busy line: buf = the first line of out). */
int kl_usb_busy_list(const char *out, char *buf, size_t n);

/* The Stop button's touch rect on the Connected screen (>= 60 px tall). */
kindle_rect_t kl_usb_stop_rect(int w, int h);

/* Run `kindling-usbfiles attach` (skipped when the state already says
 * attached); on failure a "Can't connect" message and return 0. Then the
 * Connected screen until the state says detached (the "usb" FIFO line, or a
 * re-read every few seconds) or Stop is tapped (-> detach; a busy detach,
 * the computer holding the drive, shows "Can't stop yet" and the screen
 * stays). On leaving, a
 * still-attached medium (status) is detached. Logs "usbfiles: detached".
 * Returns 1. The caller pauses the cover helper around it, then rescans the
 * library and goes Home. */
int usbfiles_screen(kl_ui_t *ui);
/* Render mode: draw the Connected screen (no refresh). */
void usbfiles_draw(kl_ui_t *ui);
/* The "Can't connect" message text for a busy list. */
void usbfiles_busy_msg(const char *list, char *buf, size_t n);
/* Stop when detach fails because the computer holds the drive. */
#define KL_USB_STOP_BUSY_TITLE "Can't stop yet"
#define KL_USB_STOP_BUSY_MSG "The computer is still using the drive. Eject it there first."

#endif
