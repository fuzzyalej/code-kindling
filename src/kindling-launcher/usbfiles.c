/*
 * usbfiles.c — USB file transfer: the usb service's and kindling-docimg's
 * state files, and the "Connected to computer" screen (usbfiles.h).
 *
 *   +--------------------------------------+
 *   | status bar                           |
 *   |                                      |
 *   |        Connected to computer         |
 *   |  Your books are on the computer as a |
 *   |       drive named KINDLING.          |
 *   |    Eject it there to read again.     |
 *   |               [ Stop ]               |
 *   +--------------------------------------+
 *
 * No nav bar: while the drive is attached the books folder is not mounted,
 * so nothing else can be used; taps outside Stop do nothing. powerd does not
 * suspend while the drive is attached (/run/kindling-nosuspend, made by
 * kindling-usbfiles), so the screen offers no sleep.
 */
#define _GNU_SOURCE
#include "exec.h"
#include "paths.h"
#include "usbfiles.h"
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ATTACH_TIMEOUT_MS 60000
#define DETACH_TIMEOUT_MS 300000 /* fsck of a 4 GB FAT image */
#define STATUS_TIMEOUT_MS 10000
#define RECHECK_MS 5000          /* re-read the state file without a FIFO line */

#define TITLE "Connected to computer"
#define BODY1 "Your books are on the computer as a drive named KINDLING."
#define BODY2 "Eject it there to read again."
#define NO_IMAGE "not in use"

static void log_usb(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_usb(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("kindling-launcher: usbfiles: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* ---- state files ------------------------------------------------------- */

/* Calls fn(key, value, ctx) for every KEY=value line (value right-stripped). */
static void kv_each(const char *text, void (*fn)(const char *k, const char *v, void *ctx), void *ctx)
{
    while (text && *text) {
        const char *e = strchr(text, '\n');
        size_t len = e ? (size_t)(e - text) : strlen(text);
        char line[256];
        if (len < sizeof line) {
            memcpy(line, text, len);
            line[len] = '\0';
            kl_rstrip(line);
            char *eq = strchr(line, '=');
            if (eq && eq != line) {
                *eq = '\0';
                fn(line, eq + 1, ctx);
            }
        }
        text = e ? e + 1 : text + len;
    }
}

static int one_of(const char *v, const char *const *ok)
{
    for (; *ok; ok++)
        if (!strcmp(v, *ok))
            return 1;
    return 0;
}

static void usb_kv(const char *k, const char *v, void *ctx)
{
    kl_usb_state_t *st = ctx;
    static const char *const modes[] = {"network", "files", "none", NULL};
    static const char *const links[] = {"none", "host", "charger", "unknown", NULL};
    if (!strcmp(k, "mode") && one_of(v, modes))
        kl_strlcpy(st->mode, v, sizeof st->mode);
    else if (!strcmp(k, "link") && one_of(v, links))
        kl_strlcpy(st->link, v, sizeof st->link);
    else if (!strcmp(k, "medium") && (!strcmp(v, "none") || !strcmp(v, "attached")))
        st->attached = !strcmp(v, "attached");
}

void kl_usb_state_parse(const char *text, kl_usb_state_t *st)
{
    kl_strlcpy(st->mode, "network", sizeof st->mode);
    kl_strlcpy(st->link, "none", sizeof st->link);
    st->attached = 0;
    kv_each(text, usb_kv, st);
}

/* Read path into buf: 1 read, 0 missing, -1 error (buf = ""). */
static int read_state(const char *path, char *buf, size_t n)
{
    if (kl_read_file(path, buf, n) >= 0)
        return 1;
    buf[0] = '\0';
    return errno == ENOENT ? 0 : -1;
}

int kl_usb_state_read(kl_usb_state_t *st)
{
    char buf[512];
    int r = read_state(kl_env("KINDLING_USB_STATE", "/run/kindling-usb"), buf, sizeof buf);
    kl_usb_state_parse(buf, st);
    return r < 0 ? -1 : 0;
}

static int to_int(const char *v)
{
    char *end;
    errno = 0;
    long x = strtol(v, &end, 10);
    if (end == v || *end || errno || x < 0 || x > 1000000000L)
        return -1;
    return (int)x;
}

static void docimg_kv(const char *k, const char *v, void *ctx)
{
    kl_docimg_state_t *st = ctx;
    static const char *const states[] = {"mounted", "folder", "unavailable", NULL};
    if (!strcmp(k, "state") && one_of(v, states))
        kl_strlcpy(st->state, v, sizeof st->state);
    else if (!strcmp(k, "reason"))
        kl_strlcpy(st->reason, v, sizeof st->reason);
    else if (!strcmp(k, "size_mb"))
        st->size_mb = to_int(v);
    else if (!strcmp(k, "free_mb"))
        st->free_mb = to_int(v);
}

void kl_docimg_state_parse(const char *text, kl_docimg_state_t *st)
{
    kl_strlcpy(st->state, "folder", sizeof st->state);
    st->reason[0] = '\0';
    st->size_mb = st->free_mb = -1;
    kv_each(text, docimg_kv, st);
}

int kl_docimg_state_read(kl_docimg_state_t *st)
{
    char buf[1024];
    int r = read_state(kl_env("KINDLING_DOCIMG_STATE", "/run/kindling-docimg"), buf, sizeof buf);
    kl_docimg_state_parse(buf, st);
    return r < 0 ? -1 : 0;
}

void kl_docimg_label(const kl_docimg_state_t *st, char *buf, size_t n)
{
    if (!strcmp(st->state, "mounted")) {
        if (st->size_mb >= 0 && st->free_mb >= 0)
            snprintf(buf, n, "%d MB, %d MB free", st->size_mb, st->free_mb);
        else if (st->size_mb >= 0)
            snprintf(buf, n, "%d MB", st->size_mb);
        else
            kl_strlcpy(buf, "in use", n);
    } else if (st->reason[0]) {
        snprintf(buf, n, NO_IMAGE " \xe2\x80\x94 %s", st->reason); /* — */
    } else {
        kl_strlcpy(buf, NO_IMAGE, n);
    }
}

int kl_usb_wants_screen(const kl_usb_state_t *st)
{
    return !strcmp(st->mode, "files") && (!strcmp(st->link, "host") || st->attached);
}

void kl_usb_edge_init(kl_usb_edge_t *e)
{
    e->last_link[0] = '\0';
    e->used = 0;
}

int kl_usb_edge_update(kl_usb_edge_t *e, const kl_usb_state_t *st)
{
    int files = !strcmp(st->mode, "files"), host = !strcmp(st->link, "host");
    int rising = host && strcmp(e->last_link, "host") != 0;
    kl_strlcpy(e->last_link, st->link, sizeof e->last_link);
    if (!files || (!host && !st->attached)) {
        e->used = 0; /* the connection is over */
        return 0;
    }
    if (e->used)
        return 0;
    return st->attached || rising;
}

void kl_usb_edge_used(kl_usb_edge_t *e)
{
    e->used = 1;
}

int kl_usb_wants_button(const kl_usb_state_t *st, int charger_online, const kl_usb_edge_t *e)
{
    if (strcmp(st->mode, "files") || st->attached)
        return 0;
    if (!strcmp(st->link, "unknown"))
        return charger_online;
    return !strcmp(st->link, "host") && e->used;
}

int kl_usb_charger_online(void)
{
    char buf[512];
    kl_status_t s;
    if (kl_read_file(kl_env("KINDLING_STATUS", "/tmp/kindling-status"), buf, sizeof buf) > 0 &&
        kl_parse_status(buf, &s) > 0)
        return s.charger_online == 1;
    return 0;
}

int kl_usb_busy_list(const char *out, char *buf, size_t n)
{
    const char *b = out ? strstr(out, "busy:") : NULL;
    const char *s = b ? b + 5 : out ? out : "";
    while (*s == ' ' || *s == '\t' || *s == '\n')
        s++;
    size_t len = strcspn(s, "\n");
    if (len >= n)
        len = n - 1;
    memcpy(buf, s, len);
    buf[len] = '\0';
    kl_rstrip(buf);
    return b ? 0 : -1;
}

/* ---- the screen ----------------------------------------------------------- */

kindle_rect_t kl_usb_stop_rect(int w, int h)
{
    kindle_rect_t r = {(w - 220) / 2, h / 2 + 140, 220, 80};
    return r;
}

void usbfiles_busy_msg(const char *list, char *buf, size_t n)
{
    snprintf(buf, n, "Something is still using your books (%s). Try again in a moment.", list);
}

/* Centred lines of f, wrapped at the words to max_w; returns the y below. */
static int text_centered(kl_ui_t *ui, kindle_font_t *f, int y, int max_w, const char *text,
                         uint8_t gray)
{
    int lh = ui_line_h(f);
    const char *p = text;
    while (*p) {
        /* longest prefix of whole words that fits */
        size_t best = 0, i = 0;
        char line[256];
        for (;;) {
            size_t j = i;
            while (p[j] && p[j] != ' ')
                j++;
            if (j >= sizeof line)
                break;
            memcpy(line, p, j);
            line[j] = '\0';
            if (best && ui_text_width(f, line) > max_w)
                break;
            best = j;
            if (!p[j])
                break;
            i = j + 1;
        }
        if (!best)
            best = strlen(p) < sizeof line ? strlen(p) : sizeof line - 1;
        memcpy(line, p, best);
        line[best] = '\0';
        kindle_rect_t r = {0, y, ui->w, lh};
        ui_text_in(ui, f, r, KL_MARGIN, KL_ALIGN_CENTER, line, gray);
        y += lh;
        p += best;
        while (*p == ' ')
            p++;
    }
    return y;
}

void usbfiles_draw(kl_ui_t *ui)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    int max_w = ui->w - 2 * 56;
    int y = ui->h / 2 - 170;
    kindle_rect_t tr = {0, y, ui->w, 60};
    ui_text_in(ui, ui->font_l, tr, KL_MARGIN, KL_ALIGN_CENTER, TITLE, KINDLE_BLACK);
    y += 60 + 24;
    y = text_centered(ui, ui->font_m, y, max_w, BODY1, KINDLE_BLACK);
    y += 16;
    text_centered(ui, ui->font_m, y, max_w, BODY2, KINDLE_GRAY(4));
    ui_button(ui, kl_usb_stop_rect(ui->w, ui->h), "Stop", 0);
}

static const char *helper(void)
{
    return kl_env("KINDLING_USBFILES", "/usr/sbin/kindling-usbfiles");
}

/* kindling-usbfiles <verb>: its exit status; out gets its output. */
static int run_helper(const char *verb, char *out, size_t n, int timeout_ms)
{
    const char *argv[] = {helper(), verb, NULL};
    char junk[64];
    if (!out) {
        out = junk;
        n = sizeof junk;
    }
    out[0] = '\0';
    return kl_run(argv, out, n, timeout_ms);
}

/* 1 if `kindling-usbfiles status` says attached. */
static int helper_attached(void)
{
    char out[64];
    return run_helper("status", out, sizeof out, STATUS_TIMEOUT_MS) == 0 &&
           !strncmp(out, "attached", 8);
}

static void show(kl_ui_t *ui)
{
    usbfiles_draw(ui);
    ui_full_refresh(ui);
}

/* Detach with a notice (fsck may take a while). 0 ok; -1 shown as a message. */
static int detach(kl_ui_t *ui)
{
    ui_notice(ui, "Checking your books\xe2\x80\xa6", "");
    char out[512];
    int rc = run_helper("detach", out, sizeof out, DETACH_TIMEOUT_MS);
    if (rc == 0)
        return 0;
    char line[256], m[400];
    int busy = kl_usb_busy_list(out, line, sizeof line) == 0;
    log_usb("detach failed (%d): %s", rc, line);
    if (busy) { /* the computer has locked the medium */
        ui_message(ui, KL_USB_STOP_BUSY_TITLE, KL_USB_STOP_BUSY_MSG, 60000);
        return -1;
    }
    snprintf(m, sizeof m, "The drive could not be taken back from the computer%s%s. Eject it "
             "there, or try again.", line[0] ? ": " : "", line);
    ui_message(ui, "Can't stop", m, 20000);
    return -1;
}

int usbfiles_screen(kl_ui_t *ui)
{
    if (ui->render_only)
        return 0;
    kl_usb_state_t st;
    kl_usb_state_read(&st);
    if (!st.attached) {
        char out[512];
        log_usb("attach");
        int rc = run_helper("attach", out, sizeof out, ATTACH_TIMEOUT_MS);
        if (rc != 0) {
            char list[256], m[512];
            int busy = kl_usb_busy_list(out, list, sizeof list) == 0;
            log_usb("attach failed (%d): %s", rc, list);
            if (busy)
                usbfiles_busy_msg(list, m, sizeof m);
            else
                snprintf(m, sizeof m, "Your books could not be handed to the computer%s%s.",
                         list[0] ? ": " : "", list);
            ui_message(ui, "Can't connect", m, 20000);
            return 0;
        }
    }
    log_usb("connected");
    show(ui);
    /* Leave when the service says the medium is gone (eject, unplug), or the
     * host left before the medium showed up; Stop detaches first. */
    int seen_attached = st.attached;
    for (;;) {
        kindle_event_t ev;
        ui->want_usb = 1; /* only here: a dialog's wait leaves the line pending */
        kl_in_t in = ui->wait(ui, &ev, RECHECK_MS);
        ui->want_usb = 0;
        if (in == KL_IN_EVENT && ev.type == KINDLE_EVENT_TAP &&
            kindle_rect_contains(kl_usb_stop_rect(ui->w, ui->h), ev.tap.x, ev.tap.y)) {
            ui_press(ui, kl_usb_stop_rect(ui->w, ui->h));
            log_usb("stop");
            if (detach(ui) == 0)
                break;
            show(ui);
            continue;
        }
        if (in == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (in == KL_IN_WAKE) {
            show(ui);
            continue;
        }
        if (in != KL_IN_USB && in != KL_IN_TIMEOUT)
            continue;
        kl_usb_state_read(&st);
        if (st.attached) {
            seen_attached = 1;
            continue;
        }
        if (!strcmp(st.mode, "files") && !strcmp(st.link, "host") && !seen_attached)
            continue; /* the service has not seen the medium yet */
        if (!strcmp(st.mode, "files") && !strcmp(st.link, "unknown") && !seen_attached &&
            helper_attached())
            continue; /* manual mode: nothing tells us the host is there */
        if (helper_attached() && detach(ui) < 0) {
            show(ui);
            continue;
        }
        break;
    }
    log_usb("detached");
    return 1;
}
