/*
 * clock.h — Settings > Device: time zones, network time, battery details.
 *
 * Time zones are POSIX TZ rules (glibc parses them without a zoneinfo
 * database, which the image doesn't have), stored as KINDLING_TZ='<rule>'
 * (KL_VAL_TZ) in settings.conf. runit stage 2 reads it with kindling-setting
 * and passes TZ to every service; the launcher also setenv+tzsets it on a
 * change. Cities that share a zone use equivalent spellings of the same rule
 * (e.g. Paris "…M3.5.0/2…" = Copenhagen's), so every rule maps back to
 * exactly one city.
 *
 * Network time: $KINDLING_NTP_SYNC (/usr/sbin/kindling-ntp-sync) sets the
 * clock and the RTC, and writes the epoch into <storage>/kindling/ntp-synced.
 */
#ifndef KL_CLOCK_H
#define KL_CLOCK_H

#include <stddef.h>

#include "util.h"

typedef struct {
    const char *city, *rule;
} kl_tz_zone_t;

/* West to east; the first entry is {"UTC", "UTC0"}. Rules are distinct. */
extern const kl_tz_zone_t kl_tz_zones[];
int kl_tz_count(void);
int kl_tz_find(const char *rule);  /* index or -1 */
/* KINDLING_TZ from settings.conf, validated (KL_VAL_TZ, non-empty), else
 * "UTC0". Static buffer. */
const char *kl_tz_current(void);
/* kl_setting_set(KINDLING_TZ, KL_VAL_TZ), then setenv("TZ") + tzset(). 0 / -1. */
int kl_tz_apply(const char *rule);

/* "Last synced 14:02" (same local day as now), "Last synced 3 Dec",
 * "Never synced" (epoch <= 0). Local time. */
void kl_synced_label(long epoch, long now, char *buf, size_t n);
/* Epoch in <storage>/kindling/ntp-synced, 0 if missing or garbage. */
long kl_ntp_synced(void);
/* $KINDLING_NTP_SYNC, else /usr/sbin/kindling-ntp-sync. */
const char *kl_ntp_sync_cmd(void);

typedef struct {
    char label[24], value[48];
} kl_batt_row_t;
/* Probe <dir> (sysfs power_supply node), rows in this order: Charge
 * (capacity, "82 %"), Status, Charger (st->charger_online from powerd, when
 * st is given and it is known), Voltage (voltage_now -> "3.92 V"), Current
 * (current_now -> "-120 mA"), Temperature (temp -> "27.5 °C"), Cycles
 * (cycle_count), Health (charge_full / charge_full_design -> "94 %").
 * Units: the sysfs ABI says µV, µA and 0.1 °C, but the PW2's max77696 driver
 * reports mV, mA and °F; told apart by magnitude (|V| < 100000 -> mV,
 * |I| < 10000 -> mA, temp < 150 -> °F). Health only when 10..120 %.
 * Missing/unreadable/implausible fields are left out. Returns the count. */
int kl_battery_rows(const char *dir, const kl_status_t *st, kl_batt_row_t *rows, int max);

#endif
