/* Host tests: settings backend (frontlight, settings.conf, runit services,
 * system info, boot flag) and the frontlight row hit-testing. */
#define _GNU_SOURCE
#include "layout.h"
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

static void put(const char *path, const char *text)
{
    kl_write_file_atomic(path, text, strlen(text));
}

static void test_frontlight(void)
{
    /* nothing available */
    CHECK_EQ_INT(sys_frontlight_get(), -1);
    /* sysfs fallback, powerd's curve inverted (min 1, gamma 3): 513/4095 -> 50% */
    mkdir(P("sys/sys"), 0755);
    mkdir(P("sys/sys/class"), 0755);
    mkdir(P("sys/sys/class/backlight"), 0755);
    mkdir(P("sys/sys/class/backlight/max77696-bl"), 0755);
    put(P("sys/sys/class/backlight/max77696-bl/brightness"), "513\n");
    put(P("sys/sys/class/backlight/max77696-bl/max_brightness"), "4095\n");
    CHECK_EQ_INT(sys_frontlight_get(), 50);
    put(P("sys/sys/class/backlight/max77696-bl/brightness"), "2\n");
    CHECK_EQ_INT(sys_frontlight_get(), 5);
    put(P("sys/sys/class/backlight/max77696-bl/brightness"), "0\n");
    CHECK_EQ_INT(sys_frontlight_get(), 0);
    setenv("KINDLING_FL_GAMMA", "1", 1); /* the curve follows powerd's env */
    put(P("sys/sys/class/backlight/max77696-bl/brightness"), "2048\n");
    CHECK_EQ_INT(sys_frontlight_get(), 50);
    unsetenv("KINDLING_FL_GAMMA");
    CHECK_EQ_INT(sys_frontlight_get(), 79);
    /* control file beats sysfs */
    CHECK_EQ_INT(sys_frontlight_set(30), 0);
    CHECK_EQ_INT(sys_frontlight_get(), 30);
    char buf[16];
    kl_read_file(P("frontlight"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "30\n");
    CHECK_EQ_INT(sys_frontlight_set(150), 0);
    kl_read_file(P("frontlight"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "100\n");
    CHECK_EQ_INT(sys_frontlight_set(-5), 0);
    kl_read_file(P("frontlight"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "0\n");
    /* powerd's status file beats both */
    put(P("status"), "battery=50\nfrontlight=70\nstate=awake\n");
    CHECK_EQ_INT(sys_frontlight_get(), 70);
    unlink(P("status"));
    /* unwritable control file */
    setenv("KINDLING_FRONTLIGHT", P("nodir/frontlight"), 1);
    CHECK_EQ_INT(sys_frontlight_set(50), -1);
    setenv("KINDLING_FRONTLIGHT", P("frontlight"), 1);
}

static void test_sleep_conf(void)
{
    CHECK_EQ_INT(sys_sleep_timeout_get(), 600); /* default */
    unlink(P("log"));
    CHECK_EQ_INT(sys_sleep_timeout_set(1800), 0);
    CHECK_EQ_INT(sys_sleep_timeout_get(), 1800);
    char buf[512];
    kl_read_file(sys_settings_path(), buf, sizeof buf);
    CHECK(strstr(buf, "KINDLING_IDLE_TIMEOUT=1800\n") != NULL);
    CHECK(strstr(buf, "# Code Kindling settings") != NULL);
    /* powerd restarted so it picks the value up */
    char log[1024];
    kl_read_file(P("log"), log, sizeof log);
    CHECK(strstr(log, "sv|restart|/etc/sv/kindling-powerd\n") != NULL);
    /* other keys survive */
    put(sys_settings_path(), "FOO=bar\nKINDLING_IDLE_TIMEOUT=600\n");
    CHECK_EQ_INT(sys_sleep_timeout_set(0), 0);
    kl_read_file(sys_settings_path(), buf, sizeof buf);
    CHECK_EQ_STR(buf, "FOO=bar\nKINDLING_IDLE_TIMEOUT=0\n");
    CHECK_EQ_INT(sys_sleep_timeout_get(), 0);
    put(sys_settings_path(), "KINDLING_IDLE_TIMEOUT=garbage\n");
    CHECK_EQ_INT(sys_sleep_timeout_get(), 600);
}

static void test_services(void)
{
    CHECK_EQ_INT(sys_service_status("dropbear"), 1);
    setenv("KL_STUB_SV_DOWN", "1", 1);
    CHECK_EQ_INT(sys_service_status("dropbear"), 0);
    unsetenv("KL_STUB_SV_DOWN");
    unlink(P("log"));
    CHECK_EQ_INT(sys_service_set("dropbear", 0), 0);
    CHECK_EQ_INT(sys_service_set("dropbear", 1), 0);
    char log[1024];
    kl_read_file(P("log"), log, sizeof log);
    CHECK(strstr(log, "sv|down|/etc/sv/dropbear\nsv|up|/etc/sv/dropbear\n") != NULL);
    setenv("KINDLING_SV", "/nonexistent/sv", 1);
    CHECK_EQ_INT(sys_service_status("dropbear"), -1);
    CHECK_EQ_INT(sys_service_set("dropbear", 1), -1);
    char sv[PATH_MAX], cwd[PATH_MAX];
    if (getcwd(cwd, sizeof cwd))
        snprintf(sv, sizeof sv, "%s/stubs/sv", cwd);
    setenv("KINDLING_SV", sv, 1);
}

/* tests/devname-cases.txt: the same table as tests/scripts/net-services.sh
 * runs through kindling-devname -s. */
static void test_devname_cases(void)
{
    FILE *f = fopen("../devname-cases.txt", "r");
    CHECK(f != NULL);
    if (!f)
        return;
    char line[512], out[KL_DEVNAME_MAX];
    int cases = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = '\0';
        char *tab = strchr(line, '\t');
        if (line[0] == '#' || !tab)
            continue;
        *tab = '\0';
        kl_devname_sanitise(line, out, sizeof out);
        CHECK_EQ_STR(out, tab + 1);
        cases++;
    }
    fclose(f);
    CHECK(cases >= 20);
    /* a short buffer: no '-' at the cut; NULL input */
    char small[5];
    kl_devname_sanitise("abc def", small, sizeof small);
    CHECK_EQ_STR(small, "abc");
    kl_devname_sanitise(NULL, out, sizeof out);
    CHECK_EQ_STR(out, "kindling");
}

static void test_devname(void)
{
    char name[KL_DEVNAME_MAX], log[1024];
    unlink(sys_settings_path());
    /* no setting: /etc/hostname, then "kindling" */
    mkdir(P("sys/etc"), 0755);
    put(P("sys/etc/hostname"), "Kindling_Image\n");
    sys_devname_get(name, sizeof name);
    CHECK_EQ_STR(name, "kindling-image");
    unlink(P("sys/etc/hostname"));
    sys_devname_get(name, sizeof name);
    CHECK_EQ_STR(name, "kindling");
    /* a value kindling-setting would refuse counts as missing, like in shell */
    put(sys_settings_path(), "KINDLING_DEVICE_NAME='My Kindle'\n");
    sys_devname_get(name, sizeof name);
    CHECK_EQ_STR(name, "kindling");
    put(sys_settings_path(), "KINDLING_DEVICE_NAME=Hand_Edited\n");
    sys_devname_get(name, sizeof name);
    CHECK_EQ_STR(name, "hand-edited");

    /* set: saved sanitised, hostname applied, udhcpc restarted */
    unlink(P("log"));
    CHECK_EQ_INT(sys_devname_set("Sam's Kindle", name, sizeof name), 0);
    CHECK_EQ_STR(name, "sams-kindle");
    char v[128];
    CHECK_EQ_INT(kl_conf_file_get(sys_settings_path(), "KINDLING_DEVICE_NAME", v, sizeof v), 0);
    CHECK_EQ_STR(v, "sams-kindle");
    sys_devname_get(name, sizeof name);
    CHECK_EQ_STR(name, "sams-kindle");
    kl_read_file(P("log"), log, sizeof log);
    CHECK(strstr(log, "hostname|sams-kindle\nsv|restart|/etc/sv/udhcpc\n") != NULL);

    /* Airplane mode: hostname only, udhcpc stays down */
    put(sys_settings_path(), "KINDLING_AIRPLANE=1\n");
    unlink(P("log"));
    CHECK_EQ_INT(sys_devname_set("  ", name, sizeof name), 0);
    CHECK_EQ_STR(name, "kindling");
    kl_read_file(P("log"), log, sizeof log);
    CHECK(strstr(log, "hostname|kindling\n") != NULL);
    CHECK(strstr(log, "udhcpc") == NULL);
    unlink(sys_settings_path());
}

static void test_ssh_label(void)
{
    setenv("KINDLING_SSH_MODEFILE", P("ssh-mode"), 1);
    CHECK_EQ_STR(sys_ssh_label(0), "Off");
    CHECK_EQ_STR(sys_ssh_label(-1), "Unavailable");
    CHECK_EQ_STR(sys_ssh_label(1), "On (port 22)"); /* no mode file */
    put(P("ssh-mode"), "key\n");
    CHECK_EQ_STR(sys_ssh_label(1), "On (key-only, WiFi+USB)");
    CHECK_EQ_STR(sys_ssh_label(0), "Off");
    put(P("ssh-mode"), "password\n");
    CHECK_EQ_STR(sys_ssh_label(1), "On (USB only, password)");
    sys_info_row_t rows[16];
    int n = sys_info(rows, 16), saw = 0;
    for (int i = 0; i < n; i++)
        if (!strcmp(rows[i].key, "SSH"))
            saw = !strcmp(rows[i].value, "On (USB only, password)");
    CHECK(saw);
    unlink(P("ssh-mode"));
}

static void test_info(void)
{
    char ip[64];
    CHECK_EQ_INT(sys_ifaddr("lo", ip, sizeof ip), 0);
    CHECK_EQ_STR(ip, "127.0.0.1");
    CHECK_EQ_INT(sys_ifaddr("kl-nonexistent0", ip, sizeof ip), -1);
    CHECK_EQ_STR(ip, "");
    char b[64];
    CHECK_EQ_INT(sys_disk_free(tmp, b, sizeof b), 0);
    CHECK(strstr(b, " free of ") != NULL);
    CHECK_EQ_INT(sys_disk_free(P("missing"), b, sizeof b), -1);
    mkdir(P("sys/proc"), 0755);
    put(P("sys/proc/uptime"), "3723.45 1000.00\n");
    CHECK_EQ_INT(sys_uptime(), 3723);
    sys_info_row_t rows[16];
    int n = sys_info(rows, 16);
    CHECK(n >= 8);
    int saw_uptime = 0, saw_version = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(rows[i].key, "Uptime"))
            saw_uptime = !strcmp(rows[i].value, "1h 2m");
        if (!strcmp(rows[i].key, "Version"))
            saw_version = strstr(rows[i].value, "Code Kindling") != NULL;
    }
    CHECK(saw_uptime);
    CHECK(saw_version);
    /* the books image (kindling-docimg's state file) */
    put(P("docimg"), "state=mounted\nsize_mb=2536\nfree_mb=1200\n");
    setenv("KINDLING_DOCIMG_STATE", P("docimg"), 1);
    n = sys_info(rows, 16);
    int saw_img = 0;
    for (int i = 0; i < n; i++)
        if (!strcmp(rows[i].key, "Books image"))
            saw_img = !strcmp(rows[i].value, "2536 MB, 1200 MB free");
    CHECK(saw_img);
    unsetenv("KINDLING_DOCIMG_STATE");
    CHECK_EQ_INT(sys_info(rows, 2), 2);
}

static void test_boot_flag(void)
{
    mkdir(P("storage/kindling"), 0755);
    put(P("storage/kindling/boot.flag"), "");
    CHECK_EQ_INT(sys_disable_boot_flag(), 0);
    CHECK(access(P("storage/kindling/boot.flag"), F_OK) != 0);
    CHECK_EQ_INT(sys_disable_boot_flag(), 0); /* already gone: fine */
}

static void test_fl_levels(void)
{
    CHECK_EQ_INT(kl_fl_step(0, -1), 0);
    CHECK_EQ_INT(kl_fl_step(1, -1), 0);
    CHECK_EQ_INT(kl_fl_step(10, -1), 5);
    CHECK_EQ_INT(kl_fl_step(14, -1), 10);
    CHECK_EQ_INT(kl_fl_step(14, +1), 15);
    CHECK_EQ_INT(kl_fl_step(98, +1), 100);
    CHECK_EQ_INT(kl_fl_step(150, -1), 95);
    CHECK_EQ_INT(kl_fl_step(-7, +1), 5);
    /* every 5 % step from 0 reaches 100 in 20 taps, and back */
    int v = 0, n = 0;
    while (v < 100 && n < 50)
        v = kl_fl_step(v, +1), n++;
    CHECK_EQ_INT(n, 20);
    while (v > 0 && n < 100)
        v = kl_fl_step(v, -1), n++;
    CHECK_EQ_INT(n, 40);
    CHECK_EQ_INT(kl_fl_seg_level(0, 0, 0), 5);
    CHECK_EQ_INT(kl_fl_seg_level(0, 0, 1), 10);
    CHECK_EQ_INT(kl_fl_seg_level(10, 0, 1), 5);
    CHECK_EQ_INT(kl_fl_seg_level(0, 12, 1), 100); /* clamped segment */
    /* fills: 35 % = 3 full + 1 half; 37 rounds to 35, 38 to 40 */
    int full[] = {2, 2, 2, 1, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 10; i++) {
        CHECK_EQ_INT(kl_fl_seg_fill(35, i), full[i]);
        CHECK_EQ_INT(kl_fl_seg_fill(37, i), full[i]);
        CHECK_EQ_INT(kl_fl_seg_fill(100, i), 2);
        CHECK_EQ_INT(kl_fl_seg_fill(0, i), 0);
        CHECK_EQ_INT(kl_fl_seg_fill(-1, i), 0);
    }
    CHECK_EQ_INT(kl_fl_seg_fill(38, 3), 2);
    CHECK_EQ_INT(kl_fl_seg_fill(5, 0), 1);
    CHECK_EQ_INT(kl_fl_seg_fill(95, 9), 1);
    CHECK_EQ_INT(kl_fl_raw_to_pct(100, 0), -1);
    CHECK_EQ_INT(kl_fl_raw_to_pct(5, 4095), 10);
    CHECK_EQ_INT(kl_fl_raw_to_pct(99999, 4095), 100);
}

static void test_fl_hit(void)
{
    kindle_rect_t row = {0, 200, 758, 80};
    kindle_rect_t m = kl_fl_minus(row), p = kl_fl_plus(row), bar = kl_fl_bar(row);
    CHECK(m.h >= 60 && p.h >= 60);
    CHECK(m.x + m.w < bar.x && bar.x + bar.w < p.x);
    CHECK_EQ_INT(p.x + p.w, 758 - KL_MARGIN);
    /* -/+ in 5 % steps; off-grid levels snap in the direction of the step */
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, m.y + 5, 40), 35);
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, m.y + 5, 37), 35);
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, m.y + 5, 5), 0);
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, m.y + 5, 0), 0);
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, m.y + 5, -1), 0);
    CHECK_EQ_INT(kl_fl_hit(row, p.x + 5, p.y + 5, 40), 45);
    CHECK_EQ_INT(kl_fl_hit(row, p.x + 5, p.y + 5, 37), 40);
    CHECK_EQ_INT(kl_fl_hit(row, p.x + 5, p.y + 5, 95), 100);
    CHECK_EQ_INT(kl_fl_hit(row, p.x + 5, p.y + 5, 100), 100);
    CHECK_EQ_INT(kl_fl_hit(row, p.x + 5, p.y + 5, -1), 5);
    /* segment i: left half i*10+5, right half (i+1)*10 */
    kindle_rect_t s0 = kl_fl_segment(row, 0), s4 = kl_fl_segment(row, 4), s9 = kl_fl_segment(row, 9);
    CHECK_EQ_INT(kl_fl_hit(row, s4.x + 1, s4.y + 1, 0), 45);
    CHECK_EQ_INT(kl_fl_hit(row, s4.x + s4.w - 1, s4.y + 1, 0), 50);
    CHECK_EQ_INT(kl_fl_hit(row, s4.x + s4.w + 1, s4.y + 1, 0), 50); /* gap -> left segment */
    CHECK_EQ_INT(kl_fl_hit(row, s0.x + 1, s0.y + 1, 50), 5);
    CHECK_EQ_INT(kl_fl_hit(row, s0.x + 1, s0.y + 1, 5), 0); /* tap the level: one step down */
    CHECK_EQ_INT(kl_fl_hit(row, s0.x + s0.w - 1, s0.y + 1, 10), 5);
    CHECK_EQ_INT(kl_fl_hit(row, s9.x + s9.w - 1, s9.y + 1, 0), 100);
    CHECK_EQ_INT(kl_fl_hit(row, s9.x + 1, s9.y + 1, 0), 95);
    CHECK_EQ_INT(kl_fl_hit(row, 10, 210, 50), -1); /* label */
    CHECK_EQ_INT(kl_fl_hit(row, m.x + 5, row.y + 2, 50), -1); /* above buttons */
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-sys-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    char cwd[PATH_MAX], sv[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd))
        return 1;
    snprintf(sv, sizeof sv, "%s/stubs/sv", cwd);
    setenv("KINDLING_SV", sv, 1);
    snprintf(sv, sizeof sv, "%s/stubs/hostname", cwd);
    setenv("KINDLING_HOSTNAME_CMD", sv, 1);
    snprintf(sv, sizeof sv, "%s/stubs/sv", cwd);
    setenv("KL_STUB_LOG", P("log"), 1);
    setenv("KINDLING_STATUS", P("status"), 1);
    setenv("KINDLING_FRONTLIGHT", P("frontlight"), 1);
    setenv("KINDLING_SYSROOT", P("sys"), 1);
    mkdir(P("sys"), 0755);
    mkdir(P("storage"), 0755);
    setenv("KINDLING_STORAGE", P("storage"), 1);
    printf("test_system\n");
    RUN(test_frontlight);
    RUN(test_sleep_conf);
    RUN(test_services);
    RUN(test_info);
    RUN(test_ssh_label);
    RUN(test_devname_cases);
    RUN(test_devname);
    RUN(test_boot_flag);
    RUN(test_fl_levels);
    RUN(test_fl_hit);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_system");
}
