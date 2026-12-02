/* Host tests: kl_run() and the WiFi backend (wifi.txt import, wpa_cli
 * command sequences) against the stub wpa_cli / sv in stubs/. */
#define _GNU_SOURCE
#include "exec.h"
#include "paths.h"
#include "util.h"
#include "wifi.h"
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
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed\n  got:  \"%s\"\n  want: \"%s\"\n", \
                    __FILE__, __LINE__, th_x, th_y);                             \
        }                                                                        \
    } while (0)

static char tmp[256];
static char stubdir[PATH_MAX];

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

static void get(const char *path, char *buf, size_t n)
{
    if (kl_read_file(path, buf, n) < 0)
        buf[0] = '\0';
}

static void test_run(void)
{
    char out[64];
    CHECK_EQ_INT(kl_run((const char *const[]){"sh", "-c", "echo hi; echo err >&2; exit 3", NULL}, out,
                        sizeof out, 2000),
                 3);
    CHECK_EQ_STR(out, "hi\nerr\n");
    /* arguments are not interpreted by a shell */
    CHECK_EQ_INT(kl_run((const char *const[]){"echo", "$(id)", ";", "x`y`", NULL}, out, sizeof out, 2000), 0);
    CHECK_EQ_STR(out, "$(id) ; x`y`\n");
    CHECK_EQ_INT(kl_run((const char *const[]){"/nonexistent/binary", NULL}, out, sizeof out, 2000),
                 KL_RUN_EXEC_FAILED);
    /* output larger than the buffer is truncated, child not blocked */
    char small[8];
    CHECK_EQ_INT(kl_run((const char *const[]){"sh", "-c", "head -c 200000 /dev/zero | tr '\\0' x", NULL},
                        small, sizeof small, 5000),
                 0);
    CHECK_EQ_STR(small, "xxxxxxx");
    CHECK_EQ_INT(kl_run((const char *const[]){"true", NULL}, NULL, 0, 2000), 0);
    /* timeout kills the child */
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    CHECK_EQ_INT(kl_run((const char *const[]){"sleep", "10", NULL}, out, sizeof out, 300), KL_RUN_TIMEOUT);
    clock_gettime(CLOCK_MONOTONIC, &b);
    CHECK((b.tv_sec - a.tv_sec) < 3);
    CHECK_EQ_INT(kl_run((const char *const[]){"sh", "-c", "kill -TERM $$", NULL}, out, sizeof out, 2000),
                 128 + 15);
    CHECK_EQ_INT(kl_run(NULL, out, sizeof out, 100), KL_RUN_FORK_FAILED);
    CHECK_EQ_INT(kl_run((const char *const[]){NULL}, out, sizeof out, 100), KL_RUN_FORK_FAILED);
}

static void test_queries(void)
{
    kl_wpa_status_t st;
    CHECK_EQ_INT(wifi_get_status(&st), 0);
    CHECK_EQ_STR(st.state, "COMPLETED");
    CHECK_EQ_STR(st.ip, "192.168.1.23");
    kl_wpa_saved_t s[8];
    CHECK_EQ_INT(wifi_list_saved(s, 8), 3);
    CHECK_EQ_STR(s[1].ssid, "Caf\xc3\xa9 Wien");
    kl_wpa_scan_t r[8];
    CHECK_EQ_INT(wifi_scan_results(r, 8), 5);
    CHECK_EQ_STR(r[0].ssid_text, "Home Network");

    setenv("KL_STUB_WPA", "down", 1);
    CHECK_EQ_INT(wifi_get_status(&st), -1);
    CHECK_EQ_INT(wifi_list_saved(s, 8), -1);
    CHECK_EQ_INT(wifi_scan_results(r, 8), -1);
    CHECK_EQ_INT(wifi_scan_trigger(), -1);
    unsetenv("KL_STUB_WPA");

    /* wpa_cli missing entirely */
    setenv("KINDLING_WPA_CLI", "/nonexistent/wpa_cli", 1);
    CHECK_EQ_INT(wifi_get_status(&st), -1);
    CHECK_EQ_INT(wifi_list_saved(s, 8), -1);
    char cli[PATH_MAX];
    snprintf(cli, sizeof cli, "%s/wpa_cli", stubdir);
    setenv("KINDLING_WPA_CLI", cli, 1);
}

static void test_connect_open(void)
{
    unlink(P("log"));
    const uint8_t ssid[] = "Free \"Public\"";
    CHECK_EQ_INT(wifi_connect_open(ssid, sizeof ssid - 1), 0);
    char log[2048];
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "wpa_cli|-p|/var/run/wpa_supplicant|-i|wlan0|add_network\n") != NULL);
    /* quotes in the SSID -> hex form, passed as one argv element */
    CHECK(strstr(log, "|set_network|3|ssid|46726565202250" "75626c696322\n") != NULL);
    CHECK(strstr(log, "|set_network|3|key_mgmt|NONE\n") != NULL);
    CHECK(strstr(log, "|select_network|3\n") != NULL);
    CHECK(strstr(log, "|save_config\n") != NULL);
    CHECK(strstr(log, "sv|restart|/etc/sv/udhcpc\n") != NULL);

    unlink(P("log"));
    CHECK_EQ_INT(wifi_select(2), 0);
    CHECK_EQ_INT(wifi_forget(1), 0);
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "|select_network|2\n") != NULL);
    CHECK(strstr(log, "|remove_network|1\n") != NULL);
}

static void test_import(void)
{
    char msg[512], conf[4096];
    mkdir(P("storage"), 0755);
    mkdir(P("storage/kindling"), 0755);

    /* no file */
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), 0);
    CHECK(strstr(msg, "No import file") != NULL);

    /* conf missing -> created with header; plaintext file removed */
    unlink(P("wpa.conf"));
    unlink(P("log"));
    put(P("storage/kindling/wifi.txt"), "ssid=My \"Net\"\npsk=pa\"ss\\word\n\nssid=Cafe\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), 2);
    CHECK(strstr(msg, "Imported 2 networks: My \"Net\", Cafe.") != NULL);
    CHECK(access(P("storage/kindling/wifi.txt"), F_OK) != 0);
    get(P("wpa.conf"), conf, sizeof conf);
    CHECK_EQ_STR(conf,
                 "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n"
                 "# added by kindling-launcher\nnetwork={\n\tssid=4d7920224e657422\n"
                 "\tpsk=78655c96c9f4255e72901dd7d8b5d7ecad5af7a2d29a536a8180eec76f69b82a\n}\n"
                 "# added by kindling-launcher\nnetwork={\n\tssid=\"Cafe\"\n\tkey_mgmt=NONE\n}\n");
    CHECK(strstr(conf, "pa\"ss") == NULL);
    struct stat st;
    CHECK_EQ_INT(stat(P("wpa.conf"), &st), 0);
    CHECK_EQ_INT(st.st_mode & 0777, 0600);
    char log[2048];
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "|reconfigure\n") != NULL);

    /* re-import of an existing SSID replaces its block */
    put(P("storage/kindling/wifi.txt"), "ssid=Cafe\npsk=12345678\nhidden=yes\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), 1);
    get(P("wpa.conf"), conf, sizeof conf);
    CHECK(strstr(conf, "key_mgmt=NONE") == NULL);
    CHECK(strstr(conf, "ssid=4d7920224e657422") != NULL);
    char *cafe = strstr(conf, "ssid=\"Cafe\"");
    CHECK(cafe != NULL && strstr(cafe + 1, "ssid=\"Cafe\"") == NULL);
    CHECK(strstr(conf, "\tscan_ssid=1\n") != NULL);

    /* parse error: nothing changes, file kept */
    char before[4096];
    get(P("wpa.conf"), before, sizeof before);
    put(P("storage/kindling/wifi.txt"), "ssid=New\npsk=short\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), -1);
    CHECK(strstr(msg, "line 2") != NULL);
    CHECK(access(P("storage/kindling/wifi.txt"), F_OK) == 0);
    get(P("wpa.conf"), conf, sizeof conf);
    CHECK_EQ_STR(conf, before);

    /* empty file */
    put(P("storage/kindling/wifi.txt"), "# nothing\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), -1);
    CHECK(access(P("storage/kindling/wifi.txt"), F_OK) == 0);

    /* wpa_supplicant not running: still saved */
    setenv("KL_STUB_WPA", "down", 1);
    put(P("storage/kindling/wifi.txt"), "ssid=Offline\npsk=12345678\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), 1);
    CHECK(strstr(msg, "not running") != NULL);
    get(P("wpa.conf"), conf, sizeof conf);
    CHECK(strstr(conf, "ssid=\"Offline\"") != NULL);
    unsetenv("KL_STUB_WPA");

    /* unwritable conf location: wifi.txt kept */
    setenv("KINDLING_WPA_CONF", P("missing-dir/wpa.conf"), 1);
    put(P("storage/kindling/wifi.txt"), "ssid=X\n");
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), -1);
    CHECK(access(P("storage/kindling/wifi.txt"), F_OK) == 0);
    setenv("KINDLING_WPA_CONF", P("wpa.conf"), 1);
}

/* Password entry: the PSK goes over as PBKDF2 hex, nothing is saved before
 * the network connects, and a failure leaves no network behind (Review
 * Focus 4). */
static void test_add_psk_ok_saves(void)
{
    unlink(P("log"));
    char want[160], hex[65], log[4096];
    CHECK_EQ_INT(kl_wpa_psk_hex("password1", (const uint8_t *)"Home", 4, hex), 0);
    CHECK_EQ_INT(wifi_add_psk((const uint8_t *)"Home", 4, "password1"), 3);
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "|add_network\n") != NULL);
    CHECK(strstr(log, "|set_network|3|ssid|\"Home\"\n") != NULL);
    CHECK(strstr(log, "|set_network|3|key_mgmt|WPA-PSK\n") != NULL);
    snprintf(want, sizeof want, "|set_network|3|psk|%s\n", hex);
    CHECK(strstr(log, want) != NULL);
    CHECK(strstr(log, "|select_network|3\n") != NULL);
    CHECK(strstr(log, "save_config") == NULL);
    CHECK(strstr(log, "remove_network") == NULL);
    CHECK(strstr(log, "password1") == NULL);
    CHECK_EQ_INT(wifi_commit(), 0);
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "|save_config\n") != NULL);
    CHECK(strstr(log, "sv|restart|/etc/sv/udhcpc\n") != NULL);
    CHECK(strstr(log, "password1") == NULL);
}

static void test_add_psk_fail_cleans_up(void)
{
    unlink(P("log"));
    char log[4096];
    setenv("KL_STUB_WPA_FAIL", "psk", 1);
    CHECK_EQ_INT(wifi_add_psk((const uint8_t *)"Home", 4, "password1"), -1);
    unsetenv("KL_STUB_WPA_FAIL");
    get(P("log"), log, sizeof log);
    CHECK(strstr(log, "|remove_network|3\n") != NULL);
    CHECK(strstr(log, "select_network") == NULL);
    CHECK(strstr(log, "save_config") == NULL);
    CHECK(strstr(log, "password1") == NULL);

    unlink(P("log"));
    wifi_abandon(3);
    get(P("log"), log, sizeof log);
    char *rm = strstr(log, "|remove_network|3\n"), *rc = strstr(log, "|reconfigure\n");
    CHECK(rm != NULL && rc != NULL && rm < rc);
    CHECK(strstr(log, "save_config") == NULL);

    /* bad input: nothing sent at all */
    unlink(P("log"));
    CHECK_EQ_INT(wifi_add_psk((const uint8_t *)"Home", 4, "short"), -1);
    CHECK_EQ_INT(wifi_add_psk((const uint8_t *)"", 0, "password1"), -1);
    CHECK(access(P("log"), F_OK) != 0);

    /* wpa_supplicant down: -1 */
    setenv("KL_STUB_WPA", "down", 1);
    CHECK_EQ_INT(wifi_add_psk((const uint8_t *)"Home", 4, "password1"), -1);
    unsetenv("KL_STUB_WPA");
}

/* Default conf path follows the storage; rootfs fallback without it. */
static void test_conf_path(void)
{
    char want[PATH_MAX];
    unsetenv("KINDLING_WPA_CONF");
    /* storage/kindling does not exist yet (runs before test_import) */
    CHECK_EQ_STR(kl_wpa_conf_path(), KL_WPA_CONF_ROOTFS);
    mkdir(P("storage/kindling"), 0755);
    snprintf(want, sizeof want, "%s/wpa_supplicant.conf", kl_kindling_dir());
    CHECK_EQ_STR(kl_wpa_conf_path(), want);
    CHECK(strstr(kl_wpa_conf_path(), "/storage/kindling/wpa_supplicant.conf") != NULL);

    /* the import writes to that default path */
    char msg[512], conf[4096];
    put(P("storage/kindling/wifi.txt"), "ssid=Persist\npsk=12345678\n");
    setenv("KL_STUB_WPA", "down", 1);
    CHECK_EQ_INT(wifi_import(msg, sizeof msg), 1);
    unsetenv("KL_STUB_WPA");
    get(want, conf, sizeof conf);
    CHECK(strstr(conf, "ssid=\"Persist\"") != NULL);
    CHECK(strstr(conf, "update_config=1") != NULL);
    unlink(want);
    rmdir(P("storage/kindling"));

    /* explicit override wins */
    setenv("KINDLING_WPA_CONF", P("wpa.conf"), 1);
    CHECK_EQ_STR(kl_wpa_conf_path(), P("wpa.conf"));
}

/* Version comes from the release file's git: line. */
static void test_version(void)
{
    put(P("release"), "Code Kindling\nbuilt: x\ngit: abc1234\n");
    setenv("KINDLING_RELEASE", P("release"), 1);
    CHECK_EQ_STR(kl_version(), "abc1234");
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-wifi-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    char cwd[PATH_MAX], cli[PATH_MAX], sv[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd))
        return 1;
    snprintf(stubdir, sizeof stubdir, "%s/stubs", cwd);
    snprintf(cli, sizeof cli, "%s/wpa_cli", stubdir);
    snprintf(sv, sizeof sv, "%s/sv", stubdir);
    setenv("KINDLING_WPA_CLI", cli, 1);
    setenv("KINDLING_SV", sv, 1);
    setenv("KL_STUB_LOG", P("log"), 1);
    setenv("KINDLING_WPA_CONF", P("wpa.conf"), 1);
    setenv("KINDLING_STORAGE", P("storage"), 1);
    mkdir(P("storage"), 0755);
    printf("test_wifi\n");
    RUN(test_conf_path);
    RUN(test_version);
    RUN(test_run);
    RUN(test_queries);
    RUN(test_connect_open);
    RUN(test_add_psk_ok_saves);
    RUN(test_add_psk_fail_cleans_up);
    RUN(test_import);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_wifi");
}
