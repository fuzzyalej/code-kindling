/* Host tests: settings.conf value kinds (quoting, validation), the file
 * helpers and the kl_setting_* wrappers. */
#define _GNU_SOURCE
#include "setconf.h"
#include "system.h"
#include "util.h"
#include "test-harness.h"

#include <errno.h>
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

static void test_conf_text_quoting(void)
{
    char out[512], v[256];
    CHECK_EQ_INT(kl_conf_set_kind("", "K", "O'Brien", KL_VAL_TEXT, out, sizeof out), 0);
    CHECK_EQ_STR(out, "K='O'\\''Brien'\n");
    CHECK_EQ_INT(kl_conf_get(out, "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "O'Brien");
    CHECK_EQ_INT(kl_conf_set_kind("", "K", "$(reboot)", KL_VAL_TEXT, out, sizeof out), 0);
    CHECK_EQ_STR(out, "K='$(reboot)'\n");
    CHECK_EQ_INT(kl_conf_set_kind("", "K", "\xc3\x85se \xc3\x98", KL_VAL_TEXT, out, sizeof out), 0);
    CHECK_EQ_INT(kl_conf_get(out, "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "\xc3\x85se \xc3\x98");
    /* several quotes, and an empty text value */
    CHECK_EQ_INT(kl_conf_set_kind("A=1\n", "K", "''a'", KL_VAL_TEXT, out, sizeof out), 0);
    CHECK_EQ_INT(kl_conf_get(out, "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "''a'");
    CHECK_EQ_INT(kl_conf_set_kind("", "K", "", KL_VAL_TEXT, out, sizeof out), 0);
    CHECK_EQ_STR(out, "K=''\n");
    CHECK_EQ_INT(kl_conf_get(out, "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "");
    /* old forms unchanged */
    CHECK_EQ_INT(kl_conf_get("K=\"x y\"\n", "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "x y");
    CHECK_EQ_INT(kl_conf_get("K=plain\n", "K", v, sizeof v), 0);
    CHECK_EQ_STR(v, "plain");
    /* decoding truncates to the buffer */
    char small[4];
    CHECK_EQ_INT(kl_conf_get("K='abcdef'\n", "K", small, sizeof small), 0);
    CHECK_EQ_STR(small, "abc");
}

static void test_conf_text_rejects_newline(void)
{
    char out[512], s128[129];
    CHECK_EQ_INT(kl_conf_set_kind("", "K", "a\nb", KL_VAL_TEXT, out, sizeof out), -1);
    memset(s128, 'a', 128);
    s128[128] = '\0';
    CHECK_EQ_INT(kl_conf_value_ok("a\x01", KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_conf_value_ok(s128, KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_conf_value_ok(s128 + 1, KL_VAL_TEXT), 1); /* 127 bytes */
    CHECK_EQ_INT(kl_conf_value_ok("a\x7f", KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_conf_value_ok("a\tb", KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_conf_value_ok("\xff\xfe", KL_VAL_TEXT), 0); /* not UTF-8 */
}

static void test_conf_tz(void)
{
    char out[512];
    CHECK_EQ_INT(kl_conf_set_kind("A=1\n", "KINDLING_TZ", "CET-1CEST,M3.5.0,M10.5.0/3", KL_VAL_TZ,
                                  out, sizeof out), 0);
    CHECK_EQ_STR(out, "A=1\nKINDLING_TZ='CET-1CEST,M3.5.0,M10.5.0/3'\n");
    CHECK_EQ_INT(kl_conf_value_ok("<+04>-4", KL_VAL_TZ), 1);
    CHECK_EQ_INT(kl_conf_value_ok("CET;reboot", KL_VAL_TZ), 0);
    CHECK_EQ_INT(kl_conf_set_kind("", "X", "a b", KL_VAL_WORD, out, sizeof out), -1);
    CHECK_EQ_INT(kl_conf_set_kind("", "X", "a/b-c_1.2", KL_VAL_WORD, out, sizeof out), 0);
    CHECK_EQ_STR(out, "X=a/b-c_1.2\n");
    char tz64[65];
    memset(tz64, 'A', 64);
    tz64[64] = '\0';
    CHECK_EQ_INT(kl_conf_value_ok(tz64, KL_VAL_TZ), 0);
    CHECK_EQ_INT(kl_conf_value_ok(tz64 + 1, KL_VAL_TZ), 1);
    /* kl_conf_set is the WORD kind */
    CHECK_EQ_INT(kl_conf_set("", "X", "it's", out, sizeof out), -1);
}

static void test_conf_file(void)
{
    char p[PATH_MAX], buf[256], v[64];
    snprintf(p, sizeof p, "%s", P("f.conf"));
    CHECK_EQ_INT(kl_conf_file_get(p, "A", v, sizeof v), -1); /* missing file */
    CHECK_EQ_INT(kl_conf_file_set(p, "A", "1", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_conf_file_set(p, "B", "x y", KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_conf_file_set(p, "A", "2", KL_VAL_WORD), 0);
    kl_read_file(p, buf, sizeof buf);
    CHECK_EQ_STR(buf, "A=2\nB='x y'\n");
    CHECK_EQ_INT(kl_conf_file_get(p, "B", v, sizeof v), 0);
    CHECK_EQ_STR(v, "x y");
    errno = 0;
    CHECK_EQ_INT(kl_conf_file_set("/nonexistent/dir/f", "A", "1", KL_VAL_WORD), -1);
    CHECK_EQ_INT(errno, ENOENT);
    errno = 0;
    CHECK_EQ_INT(kl_conf_file_set(p, "A", "a b", KL_VAL_WORD), -1);
    CHECK_EQ_INT(errno, EINVAL);
    kl_read_file(p, buf, sizeof buf);
    CHECK_EQ_STR(buf, "A=2\nB='x y'\n"); /* untouched */
}

static void test_setting_wrappers(void)
{
    char v[64];
    /* kindling/ missing: kl_setting_set creates it */
    CHECK_EQ_INT(kl_setting_set("KINDLING_AIRPLANE", "1", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_setting_bool("KINDLING_AIRPLANE", 0), 1);
    CHECK_EQ_INT(kl_setting_get("KINDLING_AIRPLANE", v, sizeof v), 0);
    CHECK_EQ_STR(v, "1");
    const char *t = "KINDLING_IDLE_TIMEOUT=abc\nKINDLING_SSH=yes\n";
    CHECK_EQ_INT(kl_write_file_atomic(sys_settings_path(), t, strlen(t)), 0);
    CHECK_EQ_INT(kl_setting_int("KINDLING_IDLE_TIMEOUT", 600, 0, 86400), 600);
    CHECK_EQ_INT(kl_setting_bool("KINDLING_SSH", 1), 1);
    CHECK_EQ_INT(kl_setting_bool("KINDLING_AIRPLANE", 0), 0);
    CHECK_EQ_INT(kl_setting_set("KINDLING_SSH", "0", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_setting_bool("KINDLING_SSH", 1), 0);
    CHECK_EQ_INT(kl_setting_set("KINDLING_IDLE_TIMEOUT", "1800", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_setting_int("KINDLING_IDLE_TIMEOUT", 600, 0, 86400), 1800);
    CHECK_EQ_INT(kl_setting_int("KINDLING_IDLE_TIMEOUT", 600, 0, 1000), 600); /* out of range */
    CHECK_EQ_INT(kl_setting_set("KINDLING_IDLE_TIMEOUT", "-5", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_setting_int("KINDLING_IDLE_TIMEOUT", 600, 0, 86400), 600);
    CHECK_EQ_INT(kl_setting_set("KINDLING_IDLE_TIMEOUT", "12x", KL_VAL_WORD), 0);
    CHECK_EQ_INT(kl_setting_int("KINDLING_IDLE_TIMEOUT", 600, 0, 86400), 600);
    CHECK_EQ_INT(kl_setting_set("KINDLING_OWNER_NAME", "O'Brien", KL_VAL_TEXT), 0);
    CHECK_EQ_INT(kl_setting_get("KINDLING_OWNER_NAME", v, sizeof v), 0);
    CHECK_EQ_STR(v, "O'Brien");
    CHECK_EQ_INT(kl_setting_get("KINDLING_MISSING", v, sizeof v), -1);
    char want[PATH_MAX];
    snprintf(want, sizeof want, "%s/kindling/reader/settings.conf", P("storage"));
    CHECK_EQ_STR(kl_reader_settings_path(), want);
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-setconf-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    mkdir(P("storage"), 0755);
    char real[PATH_MAX];
    if (!realpath(P("storage"), real))
        return 1;
    setenv("KINDLING_STORAGE", real, 1);
    /* keep tmp consistent with the resolved storage root */
    snprintf(tmp, sizeof tmp, "%.*s", (int)(strlen(real) - strlen("/storage")), real);
    printf("test_setconf\n");
    RUN(test_conf_text_quoting);
    RUN(test_conf_text_rejects_newline);
    RUN(test_conf_tz);
    RUN(test_conf_file);
    RUN(test_setting_wrappers);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_setconf");
}
