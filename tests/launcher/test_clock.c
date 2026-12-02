/* Host tests for clock.c: the time zone table (POSIX TZ rules), the current
 * zone from settings.conf, the "Last synced" label and the battery page's
 * sysfs probe. */
#define _GNU_SOURCE
#include "clock.h"
#include "setconf.h"
#include "system.h"
#include "util.h"
#include "test-harness.h"

#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (strcmp(th_x, th_y) != 0) {                                           \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: \"%s\" vs \"%s\"\n",     \
                    __FILE__, __LINE__, th_x, th_y);                             \
        }                                                                        \
    } while (0)

static char tmp[256];

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static const char *P(const char *rel)
{
    static char b[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s/%s", tmp, rel);
    return b[i];
}

static void put(const char *rel, const char *text)
{
    FILE *f = fopen(P(rel), "w");
    if (!f)
        return;
    fputs(text, f);
    fclose(f);
}

/* "%H:%M %Z" of t under rule */
static const char *at(const char *rule, long t)
{
    static char buf[32];
    setenv("TZ", rule, 1);
    tzset();
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    strftime(buf, sizeof buf, "%H:%M %Z", &tm);
    return buf;
}

static const char *rule_of(const char *city)
{
    for (int i = 0; i < kl_tz_count(); i++)
        if (!strcmp(kl_tz_zones[i].city, city))
            return kl_tz_zones[i].rule;
    return "";
}

static void test_tz_table(void)
{
    CHECK(kl_tz_count() >= 28);
    CHECK_EQ_STR(kl_tz_zones[0].rule, "UTC0");
    CHECK_EQ_STR(kl_tz_zones[0].city, "UTC");
    for (int i = 0; i < kl_tz_count(); i++) {
        CHECK(kl_conf_value_ok(kl_tz_zones[i].rule, KL_VAL_TZ)); /* every rule storable */
        CHECK(kl_tz_zones[i].rule[0] != '\0');
        CHECK_EQ_INT(kl_tz_find(kl_tz_zones[i].rule), i);        /* rules are distinct */
    }
    int c = kl_tz_find("CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK(c >= 0);
    if (c >= 0)
        CHECK_EQ_STR(kl_tz_zones[c].city, "Copenhagen");
    CHECK_EQ_INT(kl_tz_find("Nowhere0"), -1);
    CHECK_EQ_INT(kl_tz_find(""), -1);
    CHECK_EQ_INT(kl_tz_find(NULL), -1);
    const char *need[] = {"Honolulu", "Anchorage", "Los Angeles", "Denver", "Chicago",
                          "New York", "Halifax", "S\xc3\xa3o Paulo", "Reykjav\xc3\xadk",
                          "London", "Lisbon", "Copenhagen", "Paris", "Berlin", "Athens",
                          "Helsinki", "Istanbul", "Moscow", "Dubai", "Karachi", "Kolkata",
                          "Dhaka", "Bangkok", "Singapore", "Beijing", "Tokyo", "Sydney",
                          "Auckland", "UTC"};
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++) {
        if (!rule_of(need[i])[0])
            fprintf(stderr, "missing city %s\n", need[i]);
        CHECK(rule_of(need[i])[0] != '\0');
    }
    CHECK_EQ_STR(rule_of("Dubai"), "<+04>-4");
}

#define JUL 1782907200L /* 2026-07-01 12:00 UTC */
#define JAN 1768478400L /* 2026-01-15 12:00 UTC */

static void test_tz_rules(void)
{
    CHECK_EQ_STR(at("CET-1CEST,M3.5.0,M10.5.0/3", JUL), "14:00 CEST");
    CHECK_EQ_STR(at("CET-1CEST,M3.5.0,M10.5.0/3", JAN), "13:00 CET");
    CHECK_EQ_STR(at("GMT0BST,M3.5.0/1,M10.5.0", JUL), "13:00 BST");
    CHECK_EQ_STR(at("GMT0BST,M3.5.0/1,M10.5.0", JAN), "12:00 GMT");
    CHECK_EQ_STR(at("EST5EDT,M3.2.0,M11.1.0", JUL), "08:00 EDT");
    CHECK_EQ_STR(at("EST5EDT,M3.2.0,M11.1.0", JAN), "07:00 EST");
    CHECK_EQ_STR(at("IST-5:30", JUL), "17:30 IST");
    CHECK_EQ_STR(at("IST-5:30", JAN), "17:30 IST");
    /* the table's own rules for those cities */
    CHECK_EQ_STR(at(rule_of("Copenhagen"), JUL), "14:00 CEST");
    CHECK_EQ_STR(at(rule_of("London"), JUL), "13:00 BST");
    CHECK_EQ_STR(at(rule_of("New York"), JAN), "07:00 EST");
    CHECK_EQ_STR(at(rule_of("Kolkata"), JAN), "17:30 IST");
    /* cities that share a zone use equivalent spellings of the same rule */
    CHECK_EQ_STR(at(rule_of("Paris"), JUL), "14:00 CEST");
    CHECK_EQ_STR(at(rule_of("Berlin"), JUL), "14:00 CEST");
    CHECK_EQ_STR(at(rule_of("Berlin"), JAN), "13:00 CET");
    CHECK_EQ_STR(at(rule_of("Athens"), JUL), "15:00 EEST");
    CHECK_EQ_STR(at(rule_of("Helsinki"), JUL), "15:00 EEST");
    CHECK_EQ_STR(at(rule_of("Helsinki"), JAN), "14:00 EET");
    CHECK_EQ_STR(at(rule_of("Dubai"), JAN), "16:00 +04");
    CHECK_EQ_STR(at(rule_of("Sydney"), JAN), "23:00 AEDT");
    CHECK_EQ_STR(at(rule_of("Sydney"), JUL), "22:00 AEST");
    CHECK_EQ_STR(at(rule_of("Los Angeles"), JUL), "05:00 PDT");
}

static void test_tz_current(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s", sys_settings_path());
    unlink(p);
    CHECK_EQ_STR(kl_tz_current(), "UTC0");                /* missing */
    put("storage/kindling/settings.conf", "KINDLING_TZ='JST-9'\n");
    CHECK_EQ_STR(kl_tz_current(), "JST-9");
    put("storage/kindling/settings.conf", "KINDLING_TZ='bad;rule'\n");
    CHECK_EQ_STR(kl_tz_current(), "UTC0");
    put("storage/kindling/settings.conf", "KINDLING_TZ=''\n");
    CHECK_EQ_STR(kl_tz_current(), "UTC0");
    /* apply: persisted (quoted), in the environment */
    put("storage/kindling/settings.conf", "A=1\n");
    CHECK_EQ_INT(kl_tz_apply("CET-1CEST,M3.5.0,M10.5.0/3"), 0);
    char buf[256];
    CHECK(kl_read_file(p, buf, sizeof buf) >= 0);
    CHECK_EQ_STR(buf, "A=1\nKINDLING_TZ='CET-1CEST,M3.5.0,M10.5.0/3'\n");
    CHECK_EQ_STR(getenv("TZ") ? getenv("TZ") : "", "CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK_EQ_STR(kl_tz_current(), "CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK_EQ_INT(kl_tz_apply("x;reboot"), -1);
    CHECK_EQ_INT(kl_tz_apply(""), -1);
    CHECK_EQ_STR(kl_tz_current(), "CET-1CEST,M3.5.0,M10.5.0/3");
}

static void test_synced_label(void)
{
    char b[64];
    setenv("TZ", "UTC0", 1);
    tzset();
    long now = 1796148000L; /* 2026-12-01 18:00 UTC */
    kl_synced_label(0, now, b, sizeof b);
    CHECK_EQ_STR(b, "Never synced");
    kl_synced_label(-5, now, b, sizeof b);
    CHECK_EQ_STR(b, "Never synced");
    kl_synced_label(1796133720L, now, b, sizeof b); /* 2026-12-01 14:02 */
    CHECK_EQ_STR(b, "Last synced 14:02");
    kl_synced_label(1796288400L, 1796464800L, b, sizeof b); /* 2026-12-03, now 12-05 */
    CHECK_EQ_STR(b, "Last synced 3 Dec");
    kl_synced_label(JUL, now, b, sizeof b);
    CHECK_EQ_STR(b, "Last synced 1 Jul");
    /* the stamp file */
    unlink(P("storage/kindling/ntp-synced"));
    CHECK_EQ_INT(kl_ntp_synced(), 0);
    put("storage/kindling/ntp-synced", "1796133720\n");
    CHECK_EQ_INT(kl_ntp_synced(), 1796133720L);
    put("storage/kindling/ntp-synced", "junk\n");
    CHECK_EQ_INT(kl_ntp_synced(), 0);
}

static int find_row(const kl_batt_row_t *rows, int n, const char *label)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(rows[i].label, label))
            return i;
    return -1;
}

static void test_battery_rows(void)
{
    kl_batt_row_t r[16];
    kl_status_t st;
    memset(&st, 0, sizeof st);
    st.battery = 82;
    st.charging = 0;
    st.charger_online = 0;
    mkdir(P("bat"), 0755);
    put("bat/capacity", "82\n");
    put("bat/status", "Discharging\n");
    put("bat/voltage_now", "3921000\n");
    put("bat/temp", "275\n");
    int n = kl_battery_rows(P("bat"), &st, r, 16);
    CHECK_EQ_INT(n, 5);
    if (n == 5) {
        CHECK_EQ_STR(r[0].label, "Charge");
        CHECK_EQ_STR(r[0].value, "82 %");
        CHECK_EQ_STR(r[1].label, "Status");
        CHECK_EQ_STR(r[1].value, "Discharging");
        CHECK_EQ_STR(r[2].label, "Charger");
        CHECK_EQ_STR(r[2].value, "Not connected");
        CHECK_EQ_STR(r[3].label, "Voltage");
        CHECK_EQ_STR(r[3].value, "3.92 V");
        CHECK_EQ_STR(r[4].label, "Temperature");
        CHECK_EQ_STR(r[4].value, "27.5 \xc2\xb0" "C");
    }
    put("bat/current_now", "-120000\n");
    n = kl_battery_rows(P("bat"), &st, r, 16);
    CHECK_EQ_INT(n, 6);
    CHECK_EQ_INT(find_row(r, n, "Current"), 4); /* after Voltage */
    if (n == 6)
        CHECK_EQ_STR(r[4].value, "-120 mA");
    /* max is honoured */
    CHECK_EQ_INT(kl_battery_rows(P("bat"), &st, r, 2), 2);
    /* charger online, unknown charger (no st) */
    st.charger_online = 1;
    n = kl_battery_rows(P("bat"), &st, r, 16);
    CHECK_EQ_STR(r[find_row(r, n, "Charger")].value, "Connected");
    st.charger_online = -1;
    CHECK_EQ_INT(find_row(r, kl_battery_rows(P("bat"), &st, r, 16), "Charger"), -1);
    CHECK_EQ_INT(find_row(r, kl_battery_rows(P("bat"), NULL, r, 16), "Charger"), -1);
    /* cycles and health */
    put("bat/cycle_count", "42\n");
    put("bat/charge_full", "1330000\n");
    put("bat/charge_full_design", "1420000\n");
    n = kl_battery_rows(P("bat"), NULL, r, 16);
    CHECK(find_row(r, n, "Cycles") >= 0);
    CHECK_EQ_STR(r[find_row(r, n, "Cycles")].value, "42");
    CHECK(find_row(r, n, "Health") >= 0);
    CHECK_EQ_STR(r[find_row(r, n, "Health")].value, "94 %");
    /* the PW2's max77696 driver: mV, mA, temp in Fahrenheit, a junk design
     * capacity (charge_full 1408 vs charge_full_design 790000) */
    put("bat/voltage_now", "3915\n");
    put("bat/current_now", "-99\n");
    put("bat/temp", "73\n");
    put("bat/charge_full", "1408\n");
    put("bat/charge_full_design", "790000\n");
    n = kl_battery_rows(P("bat"), NULL, r, 16);
    CHECK_EQ_STR(r[find_row(r, n, "Voltage")].value, "3.92 V");
    CHECK_EQ_STR(r[find_row(r, n, "Current")].value, "-99 mA");
    CHECK_EQ_STR(r[find_row(r, n, "Temperature")].value, "22.8 \xc2\xb0" "C");
    CHECK_EQ_INT(find_row(r, n, "Health"), -1);
    /* junk and missing */
    put("bat/capacity", "lots\n");
    put("bat/status", "\n");
    n = kl_battery_rows(P("bat"), NULL, r, 16);
    CHECK_EQ_INT(find_row(r, n, "Charge"), -1);
    CHECK_EQ_INT(find_row(r, n, "Status"), -1);
    CHECK_EQ_INT(kl_battery_rows(P("no-such-dir"), NULL, r, 16), 0);
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-clock-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    mkdir(P("storage"), 0755);
    char real[PATH_MAX];
    if (!realpath(P("storage"), real))
        return 1;
    setenv("KINDLING_STORAGE", real, 1);
    snprintf(tmp, sizeof tmp, "%.*s", (int)(strlen(real) - strlen("/storage")), real);
    mkdir(P("storage/kindling"), 0755);
    printf("test_clock\n");
    RUN(test_tz_table);
    RUN(test_tz_rules);
    RUN(test_tz_current);
    RUN(test_synced_label);
    RUN(test_battery_rows);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_clock");
}
