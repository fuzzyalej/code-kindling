/*
 * wifiscreen.c — Settings > WiFi.
 *
 *   [◀ Back]  WiFi
 *   status: connected SSID / IP, or why not
 *   [ Scan ] [ Import ] [ Refresh ]
 *   SAVED NETWORKS      tap = connect, long-press = forget
 *   AVAILABLE NETWORKS  tap open network = connect; secured = how to add it
 *   pager
 *
 * There is no on-screen keyboard: WPA networks are added through
 * kindling/wifi.txt (see wifi.h for the import flow).
 */
#define _GNU_SOURCE
#include "paths.h"
#include "ui.h"
#include "util.h"
#include "wifi.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define STATUS_H 92
#define BUTTONS_H 76

typedef enum { IT_SECTION, IT_SAVED, IT_SCAN, IT_TEXT } item_kind_t;
typedef struct {
    item_kind_t kind;
    int idx;
    const char *text;
} item_t;

#define MAX_ITEMS (2 + 2 + 16 + 32)

static kindle_rect_t header_rect(const kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    return (kindle_rect_t){c.x, c.y, c.w, KL_HEADER_H};
}

static kindle_rect_t status_rect(const kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    return (kindle_rect_t){c.x, c.y + KL_HEADER_H, c.w, STATUS_H};
}

static kindle_rect_t buttons_rect(const kl_ui_t *ui)
{
    kindle_rect_t s = status_rect(ui);
    return (kindle_rect_t){s.x + KL_MARGIN, s.y + s.h + 4, s.w - 2 * KL_MARGIN, BUTTONS_H - 12};
}

static kl_list_layout_t list_layout(const kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    int top = c.y + KL_HEADER_H + STATUS_H + BUTTONS_H;
    kindle_rect_t area = {c.x, top, c.w, c.y + c.h - top};
    return kl_list_layout(area, 0, KL_PAGER_H, KL_ROW_H);
}

void wifiscreen_refresh(wifiscreen_t *w)
{
    w->running = wifi_get_status(&w->st) == 0;
    w->nsaved = wifi_list_saved(w->saved, (int)KL_ARRAY_LEN(w->saved));
    if (w->nsaved < 0) {
        w->nsaved = 0;
        w->running = 0;
    }
    w->nscan = w->running ? wifi_scan_results(w->scan, (int)KL_ARRAY_LEN(w->scan)) : 0;
    if (w->nscan < 0)
        w->nscan = 0;
    w->loaded = 1;
}

static int build_items(const wifiscreen_t *w, item_t *it)
{
    int n = 0;
    it[n++] = (item_t){IT_SECTION, 0, "SAVED NETWORKS"};
    if (w->nsaved == 0)
        it[n++] = (item_t){IT_TEXT, 0, w->running ? "None yet: add them with kindling/wifi.txt"
                                                  : "Unavailable (WiFi service not running)"};
    for (int i = 0; i < w->nsaved; i++)
        it[n++] = (item_t){IT_SAVED, i, NULL};
    it[n++] = (item_t){IT_SECTION, 0, "AVAILABLE NETWORKS"};
    if (w->nscan == 0)
        it[n++] = (item_t){IT_TEXT, 0, w->running ? "None found yet: tap Scan" : "Unavailable"};
    for (int i = 0; i < w->nscan; i++)
        it[n++] = (item_t){IT_SCAN, i, NULL};
    return n;
}

static int saved_index(const wifiscreen_t *w, const char *ssid)
{
    for (int i = 0; i < w->nsaved; i++)
        if (!strcmp(w->saved[i].ssid, ssid))
            return i;
    return -1;
}

static void draw_bars(kl_ui_t *ui, int x, int y, int bars)
{
    for (int i = 0; i < 4; i++) {
        int bh = 8 + 6 * i;
        kindle_rect_t b = {x + i * 9, y + 26 - bh, 6, bh};
        if (i < bars)
            kindle_fb_rect(ui->fb, b, KINDLE_BLACK);
        else
            kindle_fb_rect_outline(ui->fb, b, 1, KINDLE_GRAY(7));
    }
}

static void draw_two_line(kl_ui_t *ui, kindle_rect_t r, int right_w, const char *l1, const char *l2)
{
    int lh_m = ui_line_h(ui->font_m), lh_s = ui_line_h(ui->font_s);
    int top = r.y + (r.h - lh_m - lh_s) / 2;
    int tw = r.w - 2 * KL_MARGIN - right_w;
    ui_text_at(ui, ui->font_m, r.x + KL_MARGIN, top, tw, l1, KINDLE_BLACK);
    ui_text_at(ui, ui->font_s, r.x + KL_MARGIN, top + lh_m, tw, l2, KINDLE_GRAY(5));
}

static void draw_item(const wifiscreen_t *w, kl_ui_t *ui, kindle_rect_t r, const item_t *it)
{
    switch (it->kind) {
    case IT_SECTION: {
        kindle_rect_t t = {r.x, r.y + r.h / 3, r.w, r.h * 2 / 3};
        ui_text_in(ui, ui->font_s, t, KL_MARGIN, KL_ALIGN_LEFT, it->text, KINDLE_GRAY(4));
        kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 2, r.w - 2 * KL_MARGIN, KINDLE_GRAY(4));
        return;
    }
    case IT_TEXT:
        ui_text_in(ui, ui->font_s, r, KL_MARGIN, KL_ALIGN_LEFT, it->text, KINDLE_GRAY(5));
        return;
    case IT_SAVED: {
        const kl_wpa_saved_t *s = &w->saved[it->idx];
        const char *sub = s->current ? "Connected \xc2\xb7 long-press to forget"
                          : s->disabled ? "Disabled \xc2\xb7 tap to connect"
                                        : "Tap to connect \xc2\xb7 long-press to forget";
        const char *tag = s->current ? "\xe2\x9c\x93" : ""; /* ✓ */
        draw_two_line(ui, r, 40, s->ssid[0] ? s->ssid : "(unnamed)", sub);
        kindle_rect_t tr = {r.x + r.w - KL_MARGIN - 40, r.y, 40, r.h};
        ui_text_in(ui, ui->font_l, tr, 0, KL_ALIGN_RIGHT, tag, KINDLE_BLACK);
        break;
    }
    case IT_SCAN: {
        const kl_wpa_scan_t *sc = &w->scan[it->idx];
        int saved = saved_index(w, sc->ssid_text) >= 0;
        char sub[96];
        snprintf(sub, sizeof sub, "%s \xc2\xb7 %d dBm \xc2\xb7 %s", sc->security, sc->dbm,
                 saved ? "saved" : sc->secure ? "add via wifi.txt" : "tap to connect");
        draw_two_line(ui, r, 50, sc->ssid_text, sub);
        draw_bars(ui, r.x + r.w - KL_MARGIN - 34, r.y + (r.h - 26) / 2, kl_signal_bars(sc->dbm));
        break;
    }
    }
    kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
}

static void draw_status(const wifiscreen_t *w, kl_ui_t *ui)
{
    kindle_rect_t s = status_rect(ui);
    ui_clear(ui, s);
    char l1[160], l2[160];
    if (!w->running) {
        snprintf(l1, sizeof l1, "WiFi service not running");
        snprintf(l2, sizeof l2, "wpa_supplicant does not answer (check: sv status wpa_supplicant)");
    } else if (!strcmp(w->st.state, "COMPLETED")) {
        snprintf(l1, sizeof l1, "Connected to %s", w->st.ssid);
        snprintf(l2, sizeof l2, "IP %s  \xc2\xb7  %s", w->st.ip[0] ? w->st.ip : "waiting for DHCP\xe2\x80\xa6",
                 w->st.key_mgmt[0] ? w->st.key_mgmt : "");
    } else {
        snprintf(l1, sizeof l1, "Not connected (%s)", w->st.state);
        snprintf(l2, sizeof l2, "Tap a saved network to connect");
    }
    kindle_rect_t box = kl_inset(s, 8);
    kindle_fb_rect_outline(ui->fb, box, 2, KINDLE_GRAY(8));
    int lh_m = ui_line_h(ui->font_m);
    int top = box.y + (box.h - lh_m - ui_line_h(ui->font_s)) / 2;
    ui_text_at(ui, ui->font_m, box.x + 12, top, box.w - 24, l1, KINDLE_BLACK);
    ui_text_at(ui, ui->font_s, box.x + 12, top + lh_m, box.w - 24, l2, KINDLE_GRAY(4));
}

void wifiscreen_draw(wifiscreen_t *w, kl_ui_t *ui)
{
    if (!w->loaded)
        wifiscreen_refresh(w);
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    ui_clear(ui, c);
    ui_header_back(ui, header_rect(ui), "WiFi", kl_env("KINDLING_WIFI_IFACE", "wlan0"));
    draw_status(w, ui);
    static const char *const labels[] = {"Scan", "Import", "Refresh"};
    for (int i = 0; i < 3; i++)
        ui_button(ui, kl_hsplit(buttons_rect(ui), 3, 12, i), labels[i], 0);

    item_t items[MAX_ITEMS];
    int n = build_items(w, items);
    kl_list_layout_t l = list_layout(ui);
    int rows = kl_list_rows(&l);
    w->page = kl_page_clamp(w->page, n, rows);
    for (int i = 0; i < rows; i++) {
        int k = w->page * rows + i;
        if (k >= n)
            break;
        draw_item(w, ui, kl_list_row(&l, i), &items[k]);
    }
    ui_pager(ui, kl_list_pager(&l), w->page, kl_page_count(n, rows));
}

/* Wait ms while staying responsive to suspend/wake (events are dropped). */
static void pause_ms(kl_ui_t *ui, int ms)
{
    if (ui->render_only || !ui->wait)
        return;
    kindle_event_t ev;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long long left = ms - ((long long)(t1.tv_sec - t0.tv_sec) * 1000 +
                               (t1.tv_nsec - t0.tv_nsec) / 1000000);
        if (left <= 0)
            return;
        kl_in_t r = ui->wait(ui, &ev, (int)left);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            return;
        if (r == KL_IN_TICK)
            statusbar_update(ui);
    }
}

static void busy(wifiscreen_t *w, kl_ui_t *ui, const char *text)
{
    (void)w;
    kindle_rect_t s = status_rect(ui);
    ui_clear(ui, s);
    kindle_fb_rect_outline(ui->fb, kl_inset(s, 8), 2, KINDLE_GRAY(8));
    ui_text_in(ui, ui->font_m, s, 20, KL_ALIGN_LEFT, text, KINDLE_BLACK);
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, s, KINDLE_REFRESH_DU);
}

static kl_action_t act(kl_act_type_t t)
{
    kl_action_t a;
    a.type = t;
    a.path[0] = '\0';
    return a;
}

static void connect_saved(wifiscreen_t *w, kl_ui_t *ui, int i)
{
    char msg[160];
    snprintf(msg, sizeof msg, "Connecting to %s\xe2\x80\xa6", w->saved[i].ssid);
    busy(w, ui, msg);
    if (wifi_select(w->saved[i].id) < 0) {
        ui_message(ui, "WiFi", "wpa_supplicant refused to select this network.", 6000);
        return;
    }
    pause_ms(ui, 4000);
}

void wifiscreen_secured_help(kl_ui_t *ui, const kl_wpa_scan_t *sc)
{
    char msg[700];
    snprintf(msg, sizeof msg,
             "\"%s\" is protected (%s). There is no on-screen keyboard yet.\n"
             "Put a file kindling/wifi.txt on the Kindle storage with:\n"
             "    ssid=%s\n"
             "    psk=your password\n"
             "then tap Import. The file is deleted after import.",
             sc->ssid_text, sc->security, sc->ssid_text);
    ui_message(ui, "Add network", msg, 60000);
}

kl_action_t wifiscreen_handle(wifiscreen_t *w, kl_ui_t *ui, const kindle_event_t *ev)
{
    kl_list_layout_t l = list_layout(ui);
    int rows = kl_list_rows(&l);
    item_t items[MAX_ITEMS];
    int n = build_items(w, items);

    if (ev->type == KINDLE_EVENT_SWIPE) {
        int d = (ev->swipe.dir == KINDLE_SWIPE_LEFT || ev->swipe.dir == KINDLE_SWIPE_UP) ? 1 : -1;
        int np = kl_page_clamp(w->page + d, n, rows);
        if (np == w->page)
            return act(KL_ACT_NONE);
        w->page = np;
        return act(KL_ACT_REDRAW);
    }
    int x, y;
    if (ev->type == KINDLE_EVENT_TAP) {
        x = ev->tap.x;
        y = ev->tap.y;
    } else if (ev->type == KINDLE_EVENT_LONG_PRESS) {
        x = ev->long_press.x;
        y = ev->long_press.y;
    } else {
        return act(KL_ACT_NONE);
    }
    int lp = ev->type == KINDLE_EVENT_LONG_PRESS;

    if (!lp && kindle_rect_contains(kl_back_button(header_rect(ui)), x, y)) {
        ui_flash(ui, kl_back_button(header_rect(ui)));
        return act(KL_ACT_BACK);
    }
    for (int b = 0; b < 3 && !lp; b++) {
        kindle_rect_t br = kl_hsplit(buttons_rect(ui), 3, 12, b);
        if (!kindle_rect_contains(br, x, y))
            continue;
        ui_flash(ui, br);
        if (b == 0) {
            busy(w, ui, "Scanning\xe2\x80\xa6");
            if (wifi_scan_trigger() == 0)
                pause_ms(ui, 4000);
        } else if (b == 1) {
            char msg[600];
            int r = wifi_import(msg, sizeof msg);
            ui_message(ui, r > 0 ? "WiFi import" : r == 0 ? "Nothing to import" : "Import failed", msg,
                       r < 0 ? 30000 : 15000);
            if (r > 0)
                pause_ms(ui, 2000);
        }
        wifiscreen_refresh(w);
        return act(KL_ACT_REDRAW);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph != KL_PAGER_NONE && !lp) {
        int np = kl_page_clamp(w->page + (ph == KL_PAGER_NEXT ? 1 : -1), n, rows);
        if (np == w->page)
            return act(KL_ACT_NONE);
        w->page = np;
        return act(KL_ACT_REDRAW);
    }
    int row = kl_list_row_hit(&l, x, y);
    int k = row >= 0 ? w->page * rows + row : -1;
    if (k < 0 || k >= n)
        return act(KL_ACT_NONE);
    const item_t *it = &items[k];
    if (it->kind == IT_SAVED) {
        const kl_wpa_saved_t *s = &w->saved[it->idx];
        ui_flash(ui, kl_list_row(&l, row));
        if (lp) {
            char q[200];
            snprintf(q, sizeof q, "Remove \"%s\" from the saved networks?", s->ssid);
            if (ui_confirm(ui, "Forget network", q, "Cancel", "Forget") == 1 && wifi_forget(s->id) < 0)
                ui_message(ui, "WiFi", "Could not remove the network.", 6000);
        } else if (s->current && !strcmp(w->st.state, "COMPLETED")) {
            char m[200];
            snprintf(m, sizeof m, "Connected to %s.\nIP address: %s", s->ssid, w->st.ip[0] ? w->st.ip : "(none yet)");
            ui_message(ui, "WiFi", m, 8000);
        } else {
            connect_saved(w, ui, it->idx);
        }
        wifiscreen_refresh(w);
        return act(KL_ACT_REDRAW);
    }
    if (it->kind == IT_SCAN && !lp) {
        const kl_wpa_scan_t *sc = &w->scan[it->idx];
        ui_flash(ui, kl_list_row(&l, row));
        int si = saved_index(w, sc->ssid_text);
        if (si >= 0) {
            connect_saved(w, ui, si);
        } else if (!sc->secure) {
            char q[200];
            snprintf(q, sizeof q, "Connect to the open network \"%s\"? Traffic is not encrypted.",
                     sc->ssid_text);
            if (ui_confirm(ui, "Open network", q, "Cancel", "Connect") == 1) {
                busy(w, ui, "Connecting\xe2\x80\xa6");
                if (wifi_connect_open(sc->ssid, sc->ssid_len) < 0)
                    ui_message(ui, "WiFi", "Could not add the network.", 6000);
                else
                    pause_ms(ui, 4000);
            }
        } else {
            wifiscreen_secured_help(ui, sc);
        }
        wifiscreen_refresh(w);
        return act(KL_ACT_REDRAW);
    }
    return act(KL_ACT_NONE);
}
