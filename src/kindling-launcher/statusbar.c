/*
 * statusbar.c — top bar: title, WiFi bars, battery, clock.
 *
 * Battery comes from powerd's status file ($KINDLING_STATUS) when it is
 * fresh (written within the last 10 minutes); otherwise from sysfs
 * (max77696-battery/capacity + status). WiFi: wlan0 operstate "up" plus the
 * signal level from /proc/net/wireless; with Airplane mode on (KINDLING_AIRPLANE
 * in settings.conf) an airplane instead of the bars.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "setconf.h"
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define BATT_SYS "/sys/class/power_supply/max77696-battery"
#define STATUS_MAX_AGE 600

void statusbar_collect(kl_statusbar_info_t *info)
{
    char buf[512], path[512];
    info->battery = -1;
    info->charging = 0;
    info->wifi = -1;
    info->airplane = kl_setting_bool("KINDLING_AIRPLANE", 0);

    kl_status_t st;
    if (kl_read_file(kl_env("KINDLING_STATUS", "/tmp/kindling-status"), buf, sizeof buf) > 0 &&
        kl_parse_status(buf, &st) > 0 && st.battery >= 0) {
        long age = (long)time(NULL) - st.updated;
        if (st.updated == 0 || (age > -STATUS_MAX_AGE && age < STATUS_MAX_AGE)) {
            info->battery = st.battery;
            info->charging = st.charging == 1;
        }
    }
    if (info->battery < 0) {
        long cap;
        if (kl_read_int(kl_sys_path(path, sizeof path, BATT_SYS "/capacity"), &cap) == 0 &&
            cap >= 0 && cap <= 100)
            info->battery = (int)cap;
        if (kl_read_file(kl_sys_path(path, sizeof path, BATT_SYS "/status"), buf, sizeof buf) > 0)
            info->charging = strncmp(buf, "Charging", 8) == 0;
    }

    const char *iface = kl_env("KINDLING_WIFI_IFACE", "wlan0");
    char rel[128];
    snprintf(rel, sizeof rel, "/sys/class/net/%s/operstate", iface);
    if (kl_read_file(kl_sys_path(path, sizeof path, rel), buf, sizeof buf) > 0 &&
        strncmp(buf, "up", 2) == 0) {
        int dbm;
        info->wifi = 4;
        if (kl_read_file(kl_sys_path(path, sizeof path, "/proc/net/wireless"), buf, sizeof buf) > 0 &&
            kl_parse_wireless_level(buf, iface, &dbm) == 0)
            info->wifi = kl_signal_bars(dbm);
    }

    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm))
        strftime(info->clock, sizeof info->clock, "%H:%M", &tm);
    else
        kl_strlcpy(info->clock, "--:--", sizeof info->clock);
}

static void draw_battery(kl_ui_t *ui, int x, int y, int pct, int charging)
{
    /* 34x18 body + 4x8 nub */
    kindle_rect_t body = {x, y, 34, 18};
    kindle_fb_rect(ui->fb, body, KINDLE_WHITE);
    kindle_fb_rect_outline(ui->fb, body, 2, KINDLE_BLACK);
    kindle_fb_rect(ui->fb, (kindle_rect_t){x + 34, y + 5, 4, 8}, KINDLE_BLACK);
    if (pct > 0) {
        int fw = (30 - 4) * (pct > 100 ? 100 : pct) / 100;
        if (fw < 2)
            fw = 2;
        kindle_fb_rect(ui->fb, (kindle_rect_t){x + 4, y + 4, fw, 10}, KINDLE_BLACK);
    }
    if (charging) {
        /* lightning bolt: white-outlined black zigzag in the middle */
        static const signed char pts[][2] = {{20, 1}, {12, 10}, {17, 10}, {13, 17}, {23, 7}, {18, 7}, {22, 1}};
        for (int i = 0; i < (int)(sizeof pts / sizeof pts[0]) - 1; i++) {
            int x0 = pts[i][0], y0 = pts[i][1], x1 = pts[i + 1][0], y1 = pts[i + 1][1];
            int steps = (x1 - x0) * (x1 - x0) > (y1 - y0) * (y1 - y0) ? (x1 > x0 ? x1 - x0 : x0 - x1)
                                                                      : (y1 > y0 ? y1 - y0 : y0 - y1);
            if (steps == 0)
                steps = 1;
            for (int s = 0; s <= steps; s++) {
                int px = x + x0 + (x1 - x0) * s / steps, py = y + y0 + (y1 - y0) * s / steps;
                kindle_fb_rect(ui->fb, (kindle_rect_t){px - 1, py - 1, 3, 3}, KINDLE_WHITE);
            }
            for (int s = 0; s <= steps; s++) {
                int px = x + x0 + (x1 - x0) * s / steps, py = y + y0 + (y1 - y0) * s / steps;
                kindle_fb_pixel(ui->fb, px, py, KINDLE_BLACK);
            }
        }
    }
}

static void draw_wifi(kl_ui_t *ui, int x, int y, int bars)
{
    /* 4 bars, 5px wide, heights 6/10/14/18, bottom aligned at y+18 */
    for (int i = 0; i < 4; i++) {
        int bh = 6 + 4 * i;
        kindle_rect_t b = {x + i * 7, y + 18 - bh, 5, bh};
        if (i < bars)
            kindle_fb_rect(ui->fb, b, KINDLE_BLACK);
        else
            kindle_fb_rect_outline(ui->fb, b, 1, KINDLE_GRAY(6));
    }
}

void statusbar_draw_info(kl_ui_t *ui, const kl_statusbar_info_t *info)
{
    kindle_rect_t r = kl_status_rect(ui->w, ui->h);
    ui_clear(ui, r);
    int right = r.x + r.w - KL_MARGIN;

    /* clock */
    int cw = ui_text_width(ui->font_m, info->clock);
    kindle_rect_t cr = {right - cw, r.y, cw, r.h - 2};
    ui_text_in(ui, ui->font_m, cr, 0, KL_ALIGN_LEFT, info->clock, KINDLE_BLACK);
    right -= cw + 20;

    /* battery */
    char pct[16];
    if (info->battery >= 0)
        snprintf(pct, sizeof pct, "%d%%", info->battery);
    else
        snprintf(pct, sizeof pct, "--%%");
    int pw = ui_text_width(ui->font_s, pct);
    kindle_rect_t pr = {right - pw, r.y, pw, r.h - 2};
    ui_text_in(ui, ui->font_s, pr, 0, KL_ALIGN_LEFT, pct, KINDLE_BLACK);
    right -= pw + 6 + 38;
    draw_battery(ui, right, r.y + (r.h - 2 - 18) / 2, info->battery, info->charging);
    right -= 18;

    /* wifi */
    if (info->airplane) {
        static const char plane[] = "\xe2\x9c\x88"; /* U+2708 */
        int aw = ui_text_width(ui->font_s, plane);
        right -= aw;
        kindle_rect_t ar = {right, r.y, aw, r.h - 2};
        ui_text_in(ui, ui->font_s, ar, 0, KL_ALIGN_LEFT, plane, KINDLE_BLACK);
        right -= 12;
    } else if (info->wifi >= 0) {
        right -= 26;
        draw_wifi(ui, right, r.y + (r.h - 2 - 18) / 2, info->wifi);
        right -= 12;
    }

    kindle_rect_t tr = {r.x, r.y, right - r.x, r.h - 2};
    ui_text_in(ui, ui->font_s, tr, KL_MARGIN, KL_ALIGN_LEFT, "Code Kindling", KINDLE_BLACK);
    ui_header_rule(ui, r);
}

void statusbar_draw(kl_ui_t *ui)
{
    kl_statusbar_info_t info;
    statusbar_collect(&info);
    statusbar_draw_info(ui, &info);
}

void statusbar_update(kl_ui_t *ui)
{
    statusbar_draw(ui);
    ui_partial_refresh(ui, kl_status_rect(ui->w, ui->h));
}
