/*
 * set_device.c — Settings > Device.
 *
 *   Battery                     82% · Charging   >    nested battery page
 *   Time zone                       Copenhagen   >    ui_pick of kl_tz_zones
 *   Network time                            On        toggle: KINDLING_NTP, sv up|down ntp
 *   Sync now               Last synced 14:02         runs $KINDLING_NTP_SYNC
 *   Sleep after                         10 min        cycles 5/10/30 min/never
 *   Device name                       kindling   >    text entry: KINDLING_DEVICE_NAME
 *
 * The battery page lists kl_battery_rows() of the max77696 sysfs node
 * ($KINDLING_SYSROOT/sys/class/power_supply/max77696-battery) like System
 * information does; Back returns to Device, a tap elsewhere refreshes it.
 *
 * A time zone is saved (KINDLING_TZ) and applied to the launcher at once
 * (setenv + tzset; the reader inherits it); runit stage 2 passes it to every
 * service from the next boot on. The launcher sets nothing at startup: TZ
 * comes from stage 2.
 *
 * Device name: the text entry's text is sanitised (kl_devname_sanitise, the
 * rule of /usr/sbin/kindling-devname: lowercase, [a-z0-9-], <= 63, empty ->
 * kindling) and saved that way, so the row shows what is used. It is the
 * hostname, the name udhcpc sends to the WiFi router and the USB product
 * string. sys_devname_set applies the first two at once (`hostname NAME`,
 * `sv restart udhcpc` unless Airplane mode is on); runit stage 1 sets the
 * hostname at boot and usbnet/run passes iProduct to g_ether, which is
 * never reloaded, so the USB name changes after a restart.
 */
#define _GNU_SOURCE
#include "clock.h"
#include "exec.h"
#include "paths.h"
#include "setconf.h"
#include "setgroup.h"
#include "system.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define BATT_SYS "/sys/class/power_supply/max77696-battery"

enum { ROW_BATTERY = 0, ROW_TZ, ROW_NTP, ROW_SYNC, ROW_SLEEP, ROW_NAME, ROW_COUNT };

#define SYNC_TIMEOUT_MS 40000
#define SYNC_FAIL_MSG "Couldn't reach the time server (needs WiFi or internet over USB)."

typedef struct {
    long sleep;     /* seconds, 0 = never */
    int ntp;        /* KINDLING_NTP */
    int in_battery; /* the battery page is open */
    char name[KL_DEVNAME_MAX]; /* effective device name (sys_devname_get) */
} dev_t_;

static void dev_summary(void *p, char *buf, size_t n)
{
    (void)p;
    kl_statusbar_info_t info;
    memset(&info, 0, sizeof info);
    statusbar_collect(&info);
    char clk[32];
    time_t now = time(NULL);
    struct tm tm;
    if (!localtime_r(&now, &tm) || !strftime(clk, sizeof clk, "%H:%M %Z", &tm))
        snprintf(clk, sizeof clk, "%s", info.clock);
    if (info.battery >= 0)
        snprintf(buf, n, "%d%% \xc2\xb7 %s", info.battery, clk);
    else
        snprintf(buf, n, "%s", clk);
}

static void dev_enter(void *p)
{
    dev_t_ *s = p;
    s->sleep = sys_sleep_timeout_get();
    s->ntp = kl_setting_bool("KINDLING_NTP", 1);
    s->in_battery = 0;
    sys_devname_get(s->name, sizeof s->name);
}

/* ---- battery page ---- */

static kl_list_layout_t batt_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, 0, KL_ROW_H);
}

static void draw_battery(kl_ui_t *ui)
{
    kl_list_layout_t l = batt_layout(ui);
    ui_clear(ui, l.area);
    ui_header_back(ui, kl_list_header(&l), "Battery", NULL);
    char buf[512], dir[256];
    kl_status_t st, *stp = NULL;
    if (kl_read_file(kl_env("KINDLING_STATUS", "/tmp/kindling-status"), buf, sizeof buf) > 0 &&
        kl_parse_status(buf, &st) > 0)
        stp = &st;
    kl_batt_row_t rows[12];
    int n = kl_battery_rows(kl_sys_path(dir, sizeof dir, BATT_SYS), stp, rows, (int)KL_ARRAY_LEN(rows));
    int max = kl_list_rows(&l);
    if (n == 0) {
        ui_text_in(ui, ui->font_m, kl_list_row(&l, 0), KL_MARGIN, KL_ALIGN_LEFT,
                   "No battery information", KINDLE_GRAY(5));
        return;
    }
    for (int i = 0; i < n && i < max; i++) {
        kindle_rect_t r = kl_list_row(&l, i);
        kindle_rect_t kr = {r.x, r.y, 230, r.h};
        kindle_rect_t vr = {r.x + 230, r.y, r.w - 230, r.h};
        ui_text_in(ui, ui->font_s, kr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].label, KINDLE_GRAY(5));
        ui_text_in(ui, ui->font_m, vr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].value, KINDLE_BLACK);
        ui_row_rule(ui, r);
    }
}

/* ---- Device screen ---- */

static void battery_label(char *v, size_t n)
{
    kl_statusbar_info_t info;
    memset(&info, 0, sizeof info);
    statusbar_collect(&info);
    if (info.battery < 0)
        snprintf(v, n, "Unknown");
    else if (info.charging)
        snprintf(v, n, "%d%% \xc2\xb7 Charging", info.battery);
    else
        snprintf(v, n, "%d%%", info.battery);
}

static const char *tz_label(void)
{
    const char *rule = kl_tz_current();
    int i = kl_tz_find(rule);
    return i >= 0 ? kl_tz_zones[i].city : rule;
}

static void draw_ntp_row(dev_t_ *s, kl_ui_t *ui, kindle_rect_t r)
{
    set_row_toggle(ui, r, "Network time", s->ntp, NULL, 1);
}

static void draw_sync_row(kl_ui_t *ui, kindle_rect_t r)
{
    char v[48];
    kl_synced_label(kl_ntp_synced(), (long)time(NULL), v, sizeof v);
    set_row(ui, r, "Sync now", v, 0, 1);
}

static void draw_sleep_row(dev_t_ *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[32];
    kl_sleep_label(s->sleep, v, sizeof v);
    set_row(ui, r, "Sleep after", v, 0, 1);
}

static void dev_draw(void *p, kl_ui_t *ui)
{
    dev_t_ *s = p;
    if (s->in_battery) {
        draw_battery(ui);
        return;
    }
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_device.name, NULL);
    char v[64];
    battery_label(v, sizeof v);
    set_row(ui, kl_list_row(&l, ROW_BATTERY), "Battery", v, 1, 1);
    set_row(ui, kl_list_row(&l, ROW_TZ), "Time zone", tz_label(), 1, 1);
    draw_ntp_row(s, ui, kl_list_row(&l, ROW_NTP));
    draw_sync_row(ui, kl_list_row(&l, ROW_SYNC));
    draw_sleep_row(s, ui, kl_list_row(&l, ROW_SLEEP));
    set_row(ui, kl_list_row(&l, ROW_NAME), "Device name", s->name, 1, 1);
}

static void save_failed(kl_ui_t *ui, const char *title)
{
    char m[200];
    snprintf(m, sizeof m, "Could not save kindling/settings.conf: %s", strerror(errno));
    ui_message(ui, title, m, 8000);
}

static kl_action_t tap_sleep(dev_t_ *s, kl_ui_t *ui, kindle_rect_t rr)
{
    long next = kl_sleep_next(s->sleep);
    if (sys_sleep_timeout_set(next) < 0) {
        save_failed(ui, "Sleep");
        return set_act(KL_ACT_REDRAW);
    }
    s->sleep = next;
    fprintf(stderr, "kindling-launcher: settings: device: sleep after %ld\n", next);
    draw_sleep_row(s, ui, rr);
    set_row_push(ui, rr);
    return set_act(KL_ACT_NONE);
}

static const char **tz_items(void)
{
    static const char *items[64];
    int n = kl_tz_count();
    for (int i = 0; i < n && i < (int)KL_ARRAY_LEN(items); i++)
        items[i] = kl_tz_zones[i].city;
    return items;
}

static kl_action_t tap_tz(kl_ui_t *ui)
{
    fprintf(stderr, "kindling-launcher: settings: device: time zone\n");
    int n = kl_tz_count();
    if (n > 64)
        n = 64;
    int pick = ui_pick(ui, "Time zone", tz_items(), n, kl_tz_find(kl_tz_current()));
    if (pick >= 0) {
        const char *rule = kl_tz_zones[pick].rule;
        if (kl_tz_apply(rule) < 0) {
            save_failed(ui, "Time zone");
        } else {
            fprintf(stderr, "kindling-launcher: settings: device: tz %s\n", rule);
            statusbar_update(ui);
        }
    }
    return set_act(KL_ACT_REDRAW); /* ui_pick drew over the screen */
}

static kl_action_t tap_ntp(dev_t_ *s, kl_ui_t *ui, kindle_rect_t rr)
{
    int on = !s->ntp;
    if (kl_setting_set("KINDLING_NTP", on ? "1" : "0", KL_VAL_WORD) < 0) {
        save_failed(ui, "Network time");
        return set_act(KL_ACT_REDRAW);
    }
    s->ntp = on;
    fprintf(stderr, "kindling-launcher: settings: device: network time %s\n", on ? "on" : "off");
    draw_ntp_row(s, ui, rr);
    set_row_push(ui, rr);
    if (sys_service_set("ntp", on) < 0)
        fprintf(stderr, "kindling-launcher: settings: device: sv %s ntp failed\n",
                on ? "up" : "down");
    return set_act(KL_ACT_NONE);
}

static kl_action_t tap_sync(kl_ui_t *ui, kindle_rect_t rr)
{
    set_busy(ui, rr, "Syncing\xe2\x80\xa6");
    char out[512];
    const char *argv[] = {kl_ntp_sync_cmd(), NULL};
    int rc = kl_run(argv, out, sizeof out, SYNC_TIMEOUT_MS);
    fprintf(stderr, "kindling-launcher: settings: device: sync %s (rc %d)\n",
            rc == 0 ? "ok" : "failed", rc);
    if (rc == 0) {
        statusbar_update(ui);
        ui_message(ui, "Network time", "Clock set.", 4000);
    } else {
        ui_message(ui, "Network time", SYNC_FAIL_MSG, 8000);
    }
    return set_act(KL_ACT_REDRAW);
}

static const char *name_validate(const char *text, void *ctx)
{
    (void)ctx;
    return kl_conf_value_ok(text, KL_VAL_TEXT) ? NULL : "Up to 63 letters, digits or -";
}

static kl_action_t tap_name(dev_t_ *s, kl_ui_t *ui)
{
    fprintf(stderr, "kindling-launcher: settings: device: name\n");
    char in[256], name[KL_DEVNAME_MAX];
    if (ui_text_entry(ui, "Device name", s->name, name_validate, NULL, in, sizeof in) != 1)
        return set_act(KL_ACT_REDRAW);
    if (sys_devname_set(in, name, sizeof name) < 0) {
        save_failed(ui, "Device name");
        return set_act(KL_ACT_REDRAW);
    }
    kl_strlcpy(s->name, name, sizeof s->name);
    fprintf(stderr, "kindling-launcher: settings: device: name %s\n", name);
    char m[160];
    snprintf(m, sizeof m, "Saved as \"%s\". WiFi uses it now; the USB name updates after restart.",
             name);
    ui_message(ui, "Device name", m, 6000);
    return set_act(KL_ACT_REDRAW);
}

static kl_action_t dev_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    dev_t_ *s = p;
    if (s->in_battery) {
        kl_list_layout_t l = batt_layout(ui);
        if (set_back_tapped(ui, &l, ev)) {
            s->in_battery = 0;
            return set_act(KL_ACT_REDRAW);
        }
        if (ev->type == KINDLE_EVENT_TAP)
            return set_act(KL_ACT_REDRAW); /* tap anywhere else: refresh the values */
        return set_act(KL_ACT_NONE);
    }
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev))
        return set_act(KL_ACT_BACK);
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (row < 0 || row >= ROW_COUNT)
        return set_act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    switch (row) {
    case ROW_BATTERY:
        ui_flash(ui, rr);
        s->in_battery = 1;
        fprintf(stderr, "kindling-launcher: settings: device: battery\n");
        return set_act(KL_ACT_REDRAW);
    case ROW_TZ:
        ui_flash(ui, rr);
        return tap_tz(ui);
    case ROW_NTP:
        return tap_ntp(s, ui, rr);
    case ROW_SYNC:
        return tap_sync(ui, rr);
    case ROW_SLEEP:
        return tap_sleep(s, ui, rr);
    case ROW_NAME:
        ui_flash(ui, rr);
        return tap_name(s, ui);
    }
    return set_act(KL_ACT_NONE);
}

static void dev_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    dev_t_ *s = p;
    s->in_battery = 0;
    sys_devname_get(s->name, sizeof s->name);
    dev_draw(s, ui);
    shot(ui, "settings-device", ctx);
    ui_pick(ui, "Time zone", tz_items(), kl_tz_count() > 64 ? 64 : kl_tz_count(),
            kl_tz_find(kl_tz_current()));
    shot(ui, "device-tz-picker", ctx);
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
    s->in_battery = 1;
    dev_draw(s, ui);
    shot(ui, "device-battery", ctx);
    s->in_battery = 0;
}

const set_group_t set_group_device = {
    .name = "Device",
    .state_size = sizeof(dev_t_),
    .summary = dev_summary,
    .enter = dev_enter,
    .draw = dev_draw,
    .handle = dev_handle,
    .render = dev_render,
};
