/* clock.c — time zones, network-time stamp, battery details (see clock.h). */
#define _GNU_SOURCE
#include "clock.h"

#include "paths.h"
#include "setconf.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* US/Canada: second Sunday of March to first Sunday of November; EU: last
 * Sunday of March 01:00 UTC to last Sunday of October 01:00 UTC. */
const kl_tz_zone_t kl_tz_zones[] = {
    {"UTC", "UTC0"},
    {"Honolulu", "HST10"},
    {"Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Los Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"Phoenix", "MST7"},
    {"Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"Mexico City", "CST6"},
    {"Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"New York", "EST5EDT,M3.2.0,M11.1.0"},
    {"Halifax", "AST4ADT,M3.2.0,M11.1.0"},
    {"S\xc3\xa3o Paulo", "<-03>3"},
    {"Reykjav\xc3\xadk", "GMT0"},
    {"London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Lagos", "WAT-1"},
    {"Copenhagen", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Paris", "CET-1CEST,M3.5.0/2,M10.5.0/3"},   /* = Copenhagen, explicit /2 */
    {"Berlin", "CET-1CEST-2,M3.5.0,M10.5.0/3"},  /* = Copenhagen, explicit DST offset */
    {"Johannesburg", "SAST-2"},
    {"Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Helsinki", "EET-2EEST-3,M3.5.0/3,M10.5.0/4"}, /* = Athens, explicit DST offset */
    {"Istanbul", "<+03>-3"},
    {"Moscow", "MSK-3"},
    {"Nairobi", "EAT-3"},
    {"Dubai", "<+04>-4"},
    {"Karachi", "PKT-5"},
    {"Kolkata", "IST-5:30"},
    {"Dhaka", "<+06>-6"},
    {"Bangkok", "<+07>-7"},
    {"Singapore", "<+08>-8"},
    {"Beijing", "CST-8"},
    {"Tokyo", "JST-9"},
    {"Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};

int kl_tz_count(void)
{
    return (int)(sizeof kl_tz_zones / sizeof kl_tz_zones[0]);
}

int kl_tz_find(const char *rule)
{
    if (!rule || !*rule)
        return -1;
    for (int i = 0; i < kl_tz_count(); i++)
        if (!strcmp(kl_tz_zones[i].rule, rule))
            return i;
    return -1;
}

const char *kl_tz_current(void)
{
    static char v[80];
    if (kl_setting_get("KINDLING_TZ", v, sizeof v) < 0 || !v[0] ||
        !kl_conf_value_ok(v, KL_VAL_TZ))
        snprintf(v, sizeof v, "UTC0");
    return v;
}

int kl_tz_apply(const char *rule)
{
    if (!rule || !*rule || !kl_conf_value_ok(rule, KL_VAL_TZ)) {
        errno = EINVAL;
        return -1;
    }
    if (kl_setting_set("KINDLING_TZ", rule, KL_VAL_TZ) < 0)
        return -1;
    setenv("TZ", rule, 1);
    tzset();
    return 0;
}

void kl_synced_label(long epoch, long now, char *buf, size_t n)
{
    static const char *const mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (epoch <= 0) {
        snprintf(buf, n, "Never synced");
        return;
    }
    time_t te = (time_t)epoch, tn = (time_t)now;
    struct tm e, t;
    localtime_r(&te, &e);
    localtime_r(&tn, &t);
    if (e.tm_year == t.tm_year && e.tm_yday == t.tm_yday)
        snprintf(buf, n, "Last synced %02d:%02d", e.tm_hour, e.tm_min);
    else
        snprintf(buf, n, "Last synced %d %s", e.tm_mday, mon[e.tm_mon % 12]);
}

long kl_ntp_synced(void)
{
    char p[PATH_MAX], buf[32];
    kl_snprintf(p, sizeof p, "%s/ntp-synced", kl_kindling_dir());
    if (kl_read_file(p, buf, sizeof buf) < 0)
        return 0;
    char *end;
    errno = 0;
    long v = strtol(buf, &end, 10);
    while (*end == '\n' || *end == '\r' || *end == ' ')
        end++;
    if (end == buf || *end || errno || v < 0)
        return 0;
    return v;
}

const char *kl_ntp_sync_cmd(void)
{
    return kl_env("KINDLING_NTP_SYNC", "/usr/sbin/kindling-ntp-sync");
}

/* ---- battery ---- */

static int batt_long(const char *dir, const char *name, long *v)
{
    char p[PATH_MAX], buf[32];
    kl_snprintf(p, sizeof p, "%s/%s", dir, name);
    if (kl_read_file(p, buf, sizeof buf) <= 0)
        return -1;
    char *end;
    errno = 0;
    long x = strtol(buf, &end, 10);
    while (*end == '\n' || *end == '\r' || *end == ' ')
        end++;
    if (end == buf || *end || errno)
        return -1;
    *v = x;
    return 0;
}

static void batt_add(kl_batt_row_t *rows, int max, int *n, const char *label, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void batt_add(kl_batt_row_t *rows, int max, int *n, const char *label, const char *fmt, ...)
{
    if (*n >= max)
        return;
    kl_batt_row_t *r = &rows[(*n)++];
    snprintf(r->label, sizeof r->label, "%s", label);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->value, sizeof r->value, fmt, ap);
    va_end(ap);
}

/* tenths -> "-0.5", "27.5" (sign kept for |x| < 10) */
static void tenths(long x, char *buf, size_t n)
{
    snprintf(buf, n, "%s%ld.%ld", x < 0 ? "-" : "", labs(x) / 10, labs(x) % 10);
}

int kl_battery_rows(const char *dir, const kl_status_t *st, kl_batt_row_t *rows, int max)
{
    int n = 0;
    long v;
    char buf[64], p[PATH_MAX];

    if (batt_long(dir, "capacity", &v) == 0 && v >= 0 && v <= 100)
        batt_add(rows, max, &n, "Charge", "%ld %%", v);

    kl_snprintf(p, sizeof p, "%s/status", dir);
    if (kl_read_file(p, buf, sizeof buf) > 0) {
        buf[strcspn(buf, "\r\n")] = '\0';
        int ok = buf[0] != '\0';
        for (const char *c = buf; *c; c++)
            if (*c < 0x20 || *c > 0x7e)
                ok = 0;
        if (ok)
            batt_add(rows, max, &n, "Status", "%s", buf);
    }

    if (st && st->charger_online >= 0)
        batt_add(rows, max, &n, "Charger", "%s",
                 st->charger_online ? "Connected" : "Not connected");

    if (batt_long(dir, "voltage_now", &v) == 0 && v > 0) {
        long mv = v >= 100000 ? (v + 500) / 1000 : v;  /* µV or mV */
        long cv = (mv + 5) / 10;                       /* centivolts */
        batt_add(rows, max, &n, "Voltage", "%ld.%02ld V", cv / 100, cv % 100);
    }

    if (batt_long(dir, "current_now", &v) == 0) {
        long ma = labs(v) >= 10000 ? v / 1000 : v;     /* µA or mA */
        batt_add(rows, max, &n, "Current", "%ld mA", ma);
    }

    if (batt_long(dir, "temp", &v) == 0 && v > -400 && v < 1000) {
        long dc = v;                                   /* 0.1 °C */
        if (v >= 0 && v < 150) {                       /* °F (max77696) */
            long t = (v - 32) * 50;                    /* 0.1 °C * 9 */
            dc = (t >= 0 ? t + 4 : t - 4) / 9;         /* rounded */
        }
        tenths(dc, buf, sizeof buf);
        batt_add(rows, max, &n, "Temperature", "%s \xc2\xb0" "C", buf);
    }

    if (batt_long(dir, "cycle_count", &v) == 0 && v >= 0)
        batt_add(rows, max, &n, "Cycles", "%ld", v);

    long full, design;
    if (batt_long(dir, "charge_full", &full) == 0 && batt_long(dir, "charge_full_design", &design) == 0 &&
        full > 0 && design > 0) {
        long pct = (long)((full * 100LL + design / 2) / design);
        if (pct >= 10 && pct <= 120)
            batt_add(rows, max, &n, "Health", "%ld %%", pct);
    }
    return n;
}
