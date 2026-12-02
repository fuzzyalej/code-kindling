/* sleepprefs.c — sleep screen settings, pure logic (see sleepprefs.h). */
#define _GNU_SOURCE
#include "sleepprefs.h"

#include "util.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

kl_sleep_style_t kl_sleep_style_parse(const char *v)
{
    if (v && !strcmp(v, "cover"))
        return KL_SLEEP_COVER;
    if (v && !strcmp(v, "blank"))
        return KL_SLEEP_BLANK;
    return KL_SLEEP_GRAFFITI;
}

const char *kl_sleep_style_key(kl_sleep_style_t s)
{
    switch (s) {
    case KL_SLEEP_COVER:
        return "cover";
    case KL_SLEEP_BLANK:
        return "blank";
    default:
        return "graffiti";
    }
}

const char *kl_sleep_style_label(kl_sleep_style_t s)
{
    switch (s) {
    case KL_SLEEP_COVER:
        return "Book cover";
    case KL_SLEEP_BLANK:
        return "Blank";
    default:
        return "Graffiti";
    }
}

kl_sleep_style_t kl_sleep_style_next(kl_sleep_style_t s)
{
    switch (s) {
    case KL_SLEEP_GRAFFITI:
        return KL_SLEEP_COVER;
    case KL_SLEEP_COVER:
        return KL_SLEEP_BLANK;
    default:
        return KL_SLEEP_GRAFFITI;
    }
}

/* Cut s (NUL-terminated) back to a whole UTF-8 sequence at its end. */
static void utf8_trim_tail(char *s)
{
    size_t len = strlen(s);
    if (!len)
        return;
    size_t i = len;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80)
        i--; /* continuation bytes */
    if (i == 0)
        return;
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (len - (i - 1) < need)
        s[i - 1] = '\0';
}

int kl_owner_line(const char *name, const char *phone, const char *email, char *out, size_t n)
{
    if (!out || !n)
        return -1;
    out[0] = '\0';
    const char *f[3] = {name, phone, email};
    char line[1024];
    size_t len = (size_t)snprintf(line, sizeof line, "If found, please contact: ");
    int any = 0;
    for (int i = 0; i < 3; i++) {
        if (!f[i] || !*f[i])
            continue;
        int r = snprintf(line + len, sizeof line - len, "%s%s", any ? " \xc2\xb7 " : "", f[i]);
        if (r < 0 || (size_t)r >= sizeof line - len) {
            len = sizeof line - 1;
            break;
        }
        len += (size_t)r;
        any = 1;
    }
    if (!any)
        return -1;
    kl_strlcpy(out, line, n);
    if (strlen(line) >= n)
        utf8_trim_tail(out);
    return 0;
}

static int key_ok(const char *k)
{
    if (!k || strlen(k) != 16)
        return 0;
    for (int i = 0; i < 16; i++)
        if (!((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f')))
            return 0;
    return 1;
}

int kl_sleep_cover_path(const char *kindling_dir, const char *key, char *out, size_t n)
{
    if (!kindling_dir || !key_ok(key))
        return -1;
    return kl_snprintf(out, n, "%s/covers/%s-sleep.pgm", kindling_dir, key);
}

int kl_last_book_key(const char *last_book, char key[17])
{
    key[0] = '\0';
    if (!last_book)
        return -1;
    const char *nl = strchr(last_book, '\n');
    if (!nl)
        return -1;
    const char *k = nl + 1;
    size_t len = strcspn(k, "\r\n");
    if (len != 16)
        return -1;
    char tmp[17];
    memcpy(tmp, k, 16);
    tmp[16] = '\0';
    if (!key_ok(tmp))
        return -1;
    memcpy(key, tmp, 17);
    return 0;
}

static int is_reg(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

void kl_sleep_plan(const char *kindling_dir, const char *conf, const char *open_key,
                   const char *last_book, kl_sleep_plan_t *p)
{
    memset(p, 0, sizeof *p);
    char v[160];
    p->style = kl_sleep_style_parse(conf && kl_conf_get(conf, "KINDLING_SLEEP_SCREEN", v, sizeof v) == 0
                                        ? v : NULL);
    if (p->style == KL_SLEEP_COVER) {
        char lk[17];
        const char *key = open_key;
        if (!key && kl_last_book_key(last_book, lk) == 0)
            key = lk;
        if (!key || kl_sleep_cover_path(kindling_dir, key, p->cover, sizeof p->cover) < 0 ||
            !is_reg(p->cover)) {
            p->cover[0] = '\0';
            p->style = KL_SLEEP_GRAFFITI;
        }
    }
    char name[160] = "", phone[160] = "", email[160] = "";
    if (conf) {
        if (kl_conf_get(conf, "KINDLING_OWNER_NAME", name, sizeof name) < 0)
            name[0] = '\0';
        if (kl_conf_get(conf, "KINDLING_OWNER_PHONE", phone, sizeof phone) < 0)
            phone[0] = '\0';
        if (kl_conf_get(conf, "KINDLING_OWNER_EMAIL", email, sizeof email) < 0)
            email[0] = '\0';
    }
    kl_owner_line(name, phone, email, p->owner, sizeof p->owner);
}

int kl_last_book_write(const char *kindling_dir, const char *path, const char key[17])
{
    if (!kindling_dir || !path || !*path || strchr(path, '\n') || !key_ok(key))
        return -1;
    char file[PATH_MAX], data[PATH_MAX + 32];
    if (kl_snprintf(file, sizeof file, "%s/last-book", kindling_dir) < 0 ||
        kl_snprintf(data, sizeof data, "%s\n%s\n", path, key) < 0)
        return -1;
    return kl_write_file_atomic(file, data, strlen(data));
}

int kl_full_every_next(int pages)
{
    static const int cycle[] = {1, 3, 6, 10, 20};
    if (pages <= 0)
        return 1;
    for (size_t i = 0; i < KL_ARRAY_LEN(cycle); i++)
        if (pages < cycle[i])
            return cycle[i];
    return 0;
}
