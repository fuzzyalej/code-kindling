/*
 * settings.c — the Settings screen.
 *
 *   WiFi                         Home Network  >   sub-screen (wifiscreen.c)
 *   Frontlight 40%     [-] [##########] [+]        writes powerd's control file
 *   Sleep after                       10 min       cycles 5/10/30 min/never
 *   SSH                       On (key-only, ...)   sv up/down dropbear
 *   USB file transfer                         >    explains; offers boot to stock
 *   System information                        >    sub-screen
 *   Reboot                                         confirm
 *   Boot to stock Kindle                           confirm
 *
 * See system.h for how each setting is applied.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "system.h"
#include "ui.h"
#include "util.h"
#include "wifi.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SET_ROW_H 80

typedef enum {
    ROW_WIFI = 0,
    ROW_FRONTLIGHT,
    ROW_SLEEP,
    ROW_SSH,
    ROW_USB,
    ROW_SYSINFO,
    ROW_REBOOT,
    ROW_STOCK,
    ROW_COUNT
} row_t;

void settings_init(settings_t *s)
{
    memset(s, 0, sizeof *s);
    s->frontlight = -1;
}

static kl_list_layout_t main_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, 0, SET_ROW_H);
}

static kl_action_t act(kl_act_type_t t)
{
    kl_action_t a;
    a.type = t;
    a.path[0] = '\0';
    return a;
}

void settings_load(settings_t *s)
{
    s->frontlight = sys_frontlight_get();
    s->sleep = sys_sleep_timeout_get();
    s->ssh = sys_service_status("dropbear");
    kl_wpa_status_t st;
    if (wifi_get_status(&st) < 0)
        kl_strlcpy(s->wifi_summary, "Off", sizeof s->wifi_summary);
    else if (!strcmp(st.state, "COMPLETED"))
        kl_strlcpy(s->wifi_summary, st.ssid, sizeof s->wifi_summary);
    else
        kl_strlcpy(s->wifi_summary, "Not connected", sizeof s->wifi_summary);
    s->loaded = 1;
}

/* Label on the left, value + chevron on the right. */
static void draw_row(kl_ui_t *ui, kindle_rect_t r, const char *label, const char *value, int chevron,
                     uint8_t label_gray)
{
    ui_clear(ui, r);
    int cw = chevron ? 30 : 0;
    int vw = value ? ui_text_width(ui->font_s, value) : 0;
    if (vw > r.w / 2)
        vw = r.w / 2;
    kindle_rect_t lr = {r.x, r.y, r.w - vw - cw - 2 * KL_MARGIN, r.h};
    ui_text_in(ui, ui->font_m, lr, KL_MARGIN, KL_ALIGN_LEFT, label, label_gray);
    if (value) {
        kindle_rect_t vr = {r.x + r.w - KL_MARGIN - cw - vw - 8, r.y, vw + 8, r.h};
        ui_text_in(ui, ui->font_s, vr, 0, KL_ALIGN_RIGHT, value, KINDLE_GRAY(4));
    }
    if (chevron) {
        kindle_rect_t cr = {r.x + r.w - KL_MARGIN - cw, r.y, cw, r.h};
        ui_text_in(ui, ui->font_l, cr, 0, KL_ALIGN_RIGHT, "\xe2\x80\xba", KINDLE_GRAY(3)); /* › */
    }
    kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
}

static void draw_frontlight(settings_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    ui_clear(ui, r);
    char label[48];
    if (s->frontlight >= 0)
        snprintf(label, sizeof label, "Frontlight %d%%", s->frontlight);
    else
        snprintf(label, sizeof label, "Frontlight");
    kindle_rect_t lr = {r.x, r.y, kl_fl_minus(r).x - r.x, r.h};
    ui_text_in(ui, ui->font_m, lr, KL_MARGIN, KL_ALIGN_LEFT, label, KINDLE_BLACK);
    ui_button(ui, kl_fl_minus(r), "\xe2\x88\x92", 0); /* − */
    ui_button(ui, kl_fl_plus(r), "+", 0);
    int lvl = s->frontlight < 0 ? 0 : (s->frontlight + 5) / 10;
    for (int i = 0; i < 10; i++) {
        kindle_rect_t seg = kl_fl_segment(r, i);
        seg.y += 10;
        seg.h -= 20;
        if (i < lvl)
            kindle_fb_rect(ui->fb, seg, KINDLE_BLACK);
        else
            kindle_fb_rect_outline(ui->fb, seg, 2, KINDLE_GRAY(8));
    }
    kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
}

static void draw_main(settings_t *s, kl_ui_t *ui)
{
    if (!s->loaded)
        settings_load(s);
    kl_list_layout_t l = main_layout(ui);
    ui_clear(ui, l.area);
    char v[96];
    snprintf(v, sizeof v, "Code Kindling %s", kl_version());
    ui_header(ui, kl_list_header(&l), "Settings", v);
    draw_row(ui, kl_list_row(&l, ROW_WIFI), "WiFi", s->wifi_summary, 1, KINDLE_BLACK);
    draw_frontlight(s, ui, kl_list_row(&l, ROW_FRONTLIGHT));
    kl_sleep_label(s->sleep, v, sizeof v);
    draw_row(ui, kl_list_row(&l, ROW_SLEEP), "Sleep after", v, 0, KINDLE_BLACK);
    draw_row(ui, kl_list_row(&l, ROW_SSH), "SSH", sys_ssh_label(s->ssh), 0, KINDLE_BLACK);
    draw_row(ui, kl_list_row(&l, ROW_USB), "USB file transfer", NULL, 1, KINDLE_BLACK);
    draw_row(ui, kl_list_row(&l, ROW_SYSINFO), "System information", NULL, 1, KINDLE_BLACK);
    draw_row(ui, kl_list_row(&l, ROW_REBOOT), "Reboot", NULL, 0, KINDLE_BLACK);
    draw_row(ui, kl_list_row(&l, ROW_STOCK), "Boot to stock Kindle", "dual boot", 0, KINDLE_BLACK);
}

/* ---- System information sub-screen ---- */

static kl_list_layout_t info_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, 0, KL_ROW_H);
}

static void draw_sysinfo(kl_ui_t *ui)
{
    kl_list_layout_t l = info_layout(ui);
    ui_clear(ui, l.area);
    ui_header_back(ui, kl_list_header(&l), "System", NULL);
    sys_info_row_t rows[16];
    int n = sys_info(rows, (int)KL_ARRAY_LEN(rows));
    int max = kl_list_rows(&l);
    for (int i = 0; i < n && i < max; i++) {
        kindle_rect_t r = kl_list_row(&l, i);
        kindle_rect_t kr = {r.x, r.y, 230, r.h};
        kindle_rect_t vr = {r.x + 230, r.y, r.w - 230, r.h};
        ui_text_in(ui, ui->font_s, kr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].key, KINDLE_GRAY(5));
        ui_text_in(ui, ui->font_m, vr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].value, KINDLE_BLACK);
        kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
    }
}

void settings_draw(settings_t *s, kl_ui_t *ui)
{
    switch (s->sub) {
    case SET_WIFI:
        wifiscreen_draw(&s->wifi, ui);
        break;
    case SET_SYSINFO:
        draw_sysinfo(ui);
        break;
    case SET_MAIN:
    default:
        draw_main(s, ui);
        break;
    }
}

/* ---- actions ---- */

#define USB_MSG                                                                         \
    "USB mass storage can't be used while Code Kindling runs: its own system image "   \
    "lives on the storage partition, and a computer writing to it at the same time "  \
    "would corrupt it.\n"                                                              \
    "Use scp/SFTP over WiFi or USB networking, or reboot into the stock Kindle "       \
    "software for USB transfer."

static void reboot_now(kl_ui_t *ui)
{
    if (ui->reboot)
        ui->reboot(ui, 0);
    sys_reboot();
    if (ui->reboot)
        ui->reboot(ui, 1); /* still here: the reboot failed */
}

static void do_reboot(kl_ui_t *ui)
{
    ui_notice(ui, "Rebooting\xe2\x80\xa6", "Code Kindling will start again in a moment.");
    if (!ui->render_only)
        reboot_now(ui);
}

static void do_boot_to_stock(kl_ui_t *ui)
{
    if (ui->render_only)
        return;
    if (sys_disable_boot_flag() < 0) {
        char m[200];
        snprintf(m, sizeof m, "Could not remove kindling/boot.flag: %s. Not rebooting.", strerror(errno));
        ui_message(ui, "Boot to stock", m, 15000);
        return;
    }
    ui_notice(ui, "Rebooting to stock\xe2\x80\xa6",
              "The stock Kindle software will start.\n\n"
              "To come back to Code Kindling, create the file kindling/boot.flag on the "
              "Kindle's USB drive and restart the Kindle.");
    reboot_now(ui);
}

/* Redraw a single row and push it with a quick partial refresh. */
static void refresh_row(kl_ui_t *ui, kindle_rect_t r)
{
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, r, KINDLE_REFRESH_GL16);
}

kl_action_t settings_handle(settings_t *s, kl_ui_t *ui, const kindle_event_t *ev)
{
    if (s->sub == SET_WIFI) {
        kl_action_t a = wifiscreen_handle(&s->wifi, ui, ev);
        if (a.type == KL_ACT_BACK) {
            s->sub = SET_MAIN;
            s->loaded = 0;
            return act(KL_ACT_REDRAW);
        }
        return a;
    }
    if (s->sub == SET_SYSINFO) {
        kl_list_layout_t l = info_layout(ui);
        if (ev->type == KINDLE_EVENT_TAP &&
            kindle_rect_contains(kl_back_button(kl_list_header(&l)), ev->tap.x, ev->tap.y)) {
            ui_flash(ui, kl_back_button(kl_list_header(&l)));
            s->sub = SET_MAIN;
            return act(KL_ACT_REDRAW);
        }
        if (ev->type == KINDLE_EVENT_TAP)
            return act(KL_ACT_REDRAW); /* tap anywhere else: refresh the values */
        return act(KL_ACT_NONE);
    }

    if (ev->type != KINDLE_EVENT_TAP)
        return act(KL_ACT_NONE);
    kl_list_layout_t l = main_layout(ui);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (row < 0 || row >= ROW_COUNT)
        return act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    switch ((row_t)row) {
    case ROW_WIFI:
        ui_flash(ui, rr);
        s->sub = SET_WIFI;
        s->wifi.loaded = 0;
        s->wifi.page = 0;
        return act(KL_ACT_REDRAW);
    case ROW_FRONTLIGHT: {
        int nl = kl_fl_hit(rr, ev->tap.x, ev->tap.y, s->frontlight < 0 ? 0 : s->frontlight);
        if (nl < 0)
            return act(KL_ACT_NONE);
        if (sys_frontlight_set(nl) < 0) {
            ui_message(ui, "Frontlight", "Could not write the frontlight control file.", 6000);
            return act(KL_ACT_REDRAW);
        }
        s->frontlight = nl;
        draw_frontlight(s, ui, rr);
        refresh_row(ui, rr);
        return act(KL_ACT_NONE);
    }
    case ROW_SLEEP: {
        long next = kl_sleep_next(s->sleep);
        if (sys_sleep_timeout_set(next) < 0) {
            char m[200];
            snprintf(m, sizeof m, "Could not save kindling/settings.conf: %s", strerror(errno));
            ui_message(ui, "Sleep", m, 8000);
            return act(KL_ACT_REDRAW);
        }
        s->sleep = next;
        char v[32];
        kl_sleep_label(s->sleep, v, sizeof v);
        draw_row(ui, rr, "Sleep after", v, 0, KINDLE_BLACK);
        refresh_row(ui, rr);
        return act(KL_ACT_NONE);
    }
    case ROW_SSH: {
        ui_flash(ui, rr);
        if (s->ssh == 1) {
            if (ui_confirm(ui, "Turn SSH off?",
                           "SSH logins (and scp/SFTP file transfer) stop until you turn SSH back "
                           "on here or reboot.",
                           "Cancel", "Turn off") != 1)
                return act(KL_ACT_REDRAW);
            sys_service_set("dropbear", 0);
        } else if (s->ssh == 0) {
            sys_service_set("dropbear", 1);
        } else {
            ui_message(ui, "SSH", "The dropbear service is not available (sv status dropbear failed).",
                       8000);
        }
        s->ssh = sys_service_status("dropbear");
        return act(KL_ACT_REDRAW);
    }
    case ROW_USB:
        ui_flash(ui, rr);
        if (ui_confirm(ui, "USB file transfer", USB_MSG, "Cancel", "Reboot to stock") == 1)
            do_boot_to_stock(ui);
        return act(KL_ACT_REDRAW);
    case ROW_SYSINFO:
        ui_flash(ui, rr);
        s->sub = SET_SYSINFO;
        return act(KL_ACT_REDRAW);
    case ROW_REBOOT:
        ui_flash(ui, rr);
        if (ui_confirm(ui, "Reboot", "Restart the Kindle now?", "Cancel", "Reboot") == 1)
            do_reboot(ui);
        return act(KL_ACT_REDRAW);
    case ROW_STOCK:
        ui_flash(ui, rr);
        if (ui_confirm(ui, "Boot to stock Kindle",
                       "Restart into the original Kindle software? To come back, create "
                       "kindling/boot.flag on the Kindle's USB drive and restart.",
                       "Cancel", "Reboot to stock") == 1)
            do_boot_to_stock(ui);
        return act(KL_ACT_REDRAW);
    case ROW_COUNT:
        break;
    }
    return act(KL_ACT_NONE);
}

/* For --render-screens. */
void settings_render_dialog(kl_ui_t *ui, int which)
{
    if (which == 0)
        ui_dialog_draw(ui, "USB file transfer", USB_MSG, "Cancel", "Reboot to stock");
    else
        ui_dialog_draw(ui, "Boot to stock Kindle",
                       "Restart into the original Kindle software? To come back, create "
                       "kindling/boot.flag on the Kindle's USB drive and restart.",
                       "Cancel", "Reboot to stock");
}
