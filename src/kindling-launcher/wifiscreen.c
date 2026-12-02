/*
 * wifiscreen.c — Settings > WiFi.
 *
 *   [◀ Back]  WiFi
 *   status: connected SSID / IP, or why not
 *   [ Scan ] [ Import ] [ Refresh ]
 *   SAVED NETWORKS      tap = connect (connected one: Forget / Close),
 *                       long-press = forget
 *   AVAILABLE NETWORKS  tap open network = connect; WPA/WPA2 = password
 *   pager
 *
 * Password entry (docs/plans/2026-12-01-settings.md, Task N2): the keyboard
 * asks for the password (8-63 characters, or 64 hex), wifi_add_psk adds the
 * network without saving it, and only once wpa_supplicant reports COMPLETED
 * for that SSID (polled every second for KL_WIFI_CONNECT_MS) is the config
 * saved. Otherwise the network is removed again and the saved config
 * reloaded, and the user may retype. kindling/wifi.txt (Import) still works.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "setgroup.h"
#include "netcfg.h"
#include "ui.h"
#include "util.h"
#include "wifi.h"
#include "wifiscreen.h"

#include <stdio.h>
#include <string.h>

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
        it[n++] = (item_t){IT_TEXT, 0, w->running ? "None yet: tap a network below"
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

/* Networks we can join with a password: WPA/WPA2-PSK (not WEP, EAP or
 * SAE-only WPA3). */
static int psk_ok(const kl_wpa_scan_t *sc)
{
    return !strcmp(sc->security, "WPA2") || !strcmp(sc->security, "WPA");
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
        kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_UI_EDGE);
        return;
    }
    case IT_TEXT:
        ui_text_in(ui, ui->font_s, r, KL_MARGIN, KL_ALIGN_LEFT, it->text, KINDLE_GRAY(5));
        return;
    case IT_SAVED: {
        const kl_wpa_saved_t *s = &w->saved[it->idx];
        const char *sub = s->current ? "Connected \xc2\xb7 tap to forget"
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
                 saved ? "saved" : !sc->secure ? "tap to connect"
                                 : psk_ok(sc) ? "tap to enter the password" : "not supported");
        draw_two_line(ui, r, 50, sc->ssid_text, sub);
        draw_bars(ui, r.x + r.w - KL_MARGIN - 34, r.y + (r.h - 26) / 2, kl_signal_bars(sc->dbm));
        break;
    }
    }
    ui_row_rule(ui, r);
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
    kindle_fb_round_rect_outline(ui->fb, box, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_UI_EDGE);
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
    kindle_rect_t s = status_rect(ui);
    ui_tray(ui, (kindle_rect_t){c.x, s.y + s.h, c.w, BUTTONS_H});
    for (int i = 0; i < 3; i++)
        ui_button_on(ui, kl_hsplit(buttons_rect(ui), 3, 12, i), labels[i], KL_BTN_PLAIN,
                     KINDLE_UI_TRAY);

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

static void connect_saved(wifiscreen_t *w, kl_ui_t *ui, int i)
{
    char msg[160];
    snprintf(msg, sizeof msg, "Connecting to %s\xe2\x80\xa6", w->saved[i].ssid);
    set_busy(ui, status_rect(ui), msg);
    if (wifi_select(w->saved[i].id) < 0) {
        ui_message(ui, "WiFi", "wpa_supplicant refused to select this network.", 6000);
        return;
    }
    set_pause(ui, 4000);
}

static const char *psk_validate(const char *text, void *ctx)
{
    (void)ctx;
    return kl_psk_problem(text);
}

static int connected_to(const kl_wpa_scan_t *sc)
{
    kl_wpa_status_t st;
    return wifi_get_status(&st) == 0 && !strcmp(st.state, "COMPLETED") &&
           strlen(st.ssid) == sc->ssid_len && !memcmp(st.ssid, sc->ssid, sc->ssid_len);
}

#define FAIL_TITLE "Couldn't connect \xe2\x80\x94 check the password"

static void fail_msg(const char *ssid, char *buf, size_t n)
{
    snprintf(buf, n, "\"%s\" did not accept the password, or is out of range. Nothing was saved.",
             ssid);
}

void wifiscreen_connect_failed_draw(kl_ui_t *ui, const char *ssid)
{
    char msg[200];
    fail_msg(ssid, msg, sizeof msg);
    ui_dialog_draw(ui, FAIL_TITLE, msg, "Cancel", "Retype");
}

/* Password entry for an unsaved WPA network; see the top of the file. */
static void connect_psk(kl_ui_t *ui, const kl_wpa_scan_t *sc)
{
    char title[140], pw[80] = "", msg[200];
    snprintf(title, sizeof title, "Password for %s", sc->ssid_text);
    for (;;) {
        if (!ui_text_entry(ui, title, pw, psk_validate, NULL, pw, sizeof pw))
            break;
        set_busy(ui, status_rect(ui), "Connecting\xe2\x80\xa6");
        fprintf(stderr, "kindling-launcher: settings: network: wifi add %s\n", sc->ssid_text);
        int id = wifi_add_psk(sc->ssid, sc->ssid_len, pw);
        if (id < 0) {
            ui_message(ui, "WiFi", "wpa_supplicant refused the network. Nothing was saved.", 8000);
            break;
        }
        int ok = 0;
        for (int t = 0; t < KL_WIFI_CONNECT_MS && !ok; t += 1000) {
            set_pause(ui, 1000);
            ok = connected_to(sc);
        }
        if (ok && wifi_commit() == 0) {
            fprintf(stderr, "kindling-launcher: settings: network: wifi saved %s\n", sc->ssid_text);
            break;
        }
        wifi_abandon(id);
        fprintf(stderr, "kindling-launcher: settings: network: wifi failed %s\n", sc->ssid_text);
        fail_msg(sc->ssid_text, msg, sizeof msg);
        if (ui_confirm(ui, FAIL_TITLE, msg, "Cancel", "Retype") != 1)
            break;
    }
    memset(pw, 0, sizeof pw);
}

/* The connected network: Forget / Close. */
static void connected_menu(wifiscreen_t *w, kl_ui_t *ui, const kl_wpa_saved_t *s)
{
    char m[160];
    snprintf(m, sizeof m, "IP %s", w->st.ip[0] ? w->st.ip : "(none yet)");
    static const char *const labels[] = {"Forget", "Close"};
    if (ui_choose(ui, s->ssid, m, labels, 2) != 0)
        return;
    if (wifi_forget(s->id) < 0)
        ui_message(ui, "WiFi", "Could not remove the network.", 6000);
    else
        fprintf(stderr, "kindling-launcher: settings: network: wifi forget %s\n", s->ssid);
}

kl_action_t wifiscreen_handle(wifiscreen_t *w, kl_ui_t *ui, const kindle_event_t *ev)
{
    kl_list_layout_t l = list_layout(ui);
    int rows = kl_list_rows(&l);
    item_t items[MAX_ITEMS];
    int n = build_items(w, items);

    if (ev->type == KINDLE_EVENT_SWIPE) {
        /* left/right like every list (kl_swipe_dir); up = next, down = previous */
        int d = kl_swipe_dir(ev);
        if (!d)
            d = ev->swipe.dir == KINDLE_SWIPE_UP ? 1 : -1;
        int np = kl_page_clamp(w->page + d, n, rows);
        if (np == w->page)
            return set_act(KL_ACT_NONE);
        w->page = np;
        return set_act(KL_ACT_REDRAW);
    }
    int x, y;
    if (ev->type == KINDLE_EVENT_TAP) {
        x = ev->tap.x;
        y = ev->tap.y;
    } else if (ev->type == KINDLE_EVENT_LONG_PRESS) {
        x = ev->long_press.x;
        y = ev->long_press.y;
    } else {
        return set_act(KL_ACT_NONE);
    }
    int lp = ev->type == KINDLE_EVENT_LONG_PRESS;

    if (!lp && kindle_rect_contains(kl_back_button(header_rect(ui)), x, y)) {
        ui_press(ui, kl_back_button(header_rect(ui)));
        return set_act(KL_ACT_BACK);
    }
    for (int b = 0; b < 3 && !lp; b++) {
        kindle_rect_t br = kl_hsplit(buttons_rect(ui), 3, 12, b);
        if (!kindle_rect_contains(br, x, y))
            continue;
        ui_press(ui, br);
        if (b == 0) {
            set_busy(ui, status_rect(ui), "Scanning\xe2\x80\xa6");
            if (wifi_scan_trigger() == 0)
                set_pause(ui, 4000);
        } else if (b == 1) {
            char msg[600];
            int r = wifi_import(msg, sizeof msg);
            ui_message(ui, r > 0 ? "WiFi import" : r == 0 ? "Nothing to import" : "Import failed", msg,
                       r < 0 ? 30000 : 15000);
            if (r > 0)
                set_pause(ui, 2000);
        }
        wifiscreen_refresh(w);
        return set_act(KL_ACT_REDRAW);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph != KL_PAGER_NONE && !lp) {
        int np = kl_page_clamp(w->page + (ph == KL_PAGER_NEXT ? 1 : -1), n, rows);
        if (np == w->page)
            return set_act(KL_ACT_NONE);
        w->page = np;
        return set_act(KL_ACT_REDRAW);
    }
    int row = kl_list_row_hit(&l, x, y);
    int k = row >= 0 ? w->page * rows + row : -1;
    if (k < 0 || k >= n)
        return set_act(KL_ACT_NONE);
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
            connected_menu(w, ui, s);
        } else {
            connect_saved(w, ui, it->idx);
        }
        wifiscreen_refresh(w);
        return set_act(KL_ACT_REDRAW);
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
                set_busy(ui, status_rect(ui), "Connecting\xe2\x80\xa6");
                if (wifi_connect_open(sc->ssid, sc->ssid_len) < 0)
                    ui_message(ui, "WiFi", "Could not add the network.", 6000);
                else
                    set_pause(ui, 4000);
            }
        } else if (psk_ok(sc)) {
            connect_psk(ui, sc);
        } else {
            char m[200];
            snprintf(m, sizeof m, "\"%s\" uses %s. Only open and WPA/WPA2 password networks can be "
                                  "joined.", sc->ssid_text, sc->security);
            ui_message(ui, "WiFi", m, 15000);
        }
        wifiscreen_refresh(w);
        return set_act(KL_ACT_REDRAW);
    }
    return set_act(KL_ACT_NONE);
}
