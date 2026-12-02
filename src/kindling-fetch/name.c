/* kindling-fetch: "Author - Title.<ext>" names, FAT-safe, and putting a
 * finished download in place without overwriting anything (see name.h). */
#define _GNU_SOURCE
#include "name.h"

#include "fsops.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Length of the valid UTF-8 sequence at p (1..4), or 0 if invalid. */
static int utf8_len(const unsigned char *p)
{
    int k;
    unsigned min;
    if (p[0] < 0x80)
        return 1;
    else if (p[0] >= 0xc2 && p[0] <= 0xdf)
        k = 2, min = 0x80;
    else if ((p[0] & 0xf0) == 0xe0)
        k = 3, min = 0x800;
    else if (p[0] >= 0xf0 && p[0] <= 0xf4)
        k = 4, min = 0x10000;
    else
        return 0;
    unsigned cp = p[0] & (0x7f >> k);
    for (int i = 1; i < k; i++) {
        if ((p[i] & 0xc0) != 0x80)
            return 0;
        cp = cp << 6 | (p[i] & 0x3f);
    }
    if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        return 0;
    return k;
}

static void trim_dots_spaces(char *s)
{
    size_t lead = strspn(s, ". ");
    memmove(s, s + lead, strlen(s + lead) + 1);
    size_t n = strlen(s);
    while (n && (s[n - 1] == '.' || s[n - 1] == ' '))
        s[--n] = 0;
}

/* Cleaned copy of src into dst[cap] (cap > FK_NAME_STEM_MAX): forbidden and
 * control bytes -> ' ', bad UTF-8 -> '_', spaces collapsed, dots/spaces
 * trimmed at both ends, cut to FK_NAME_STEM_MAX bytes on a code point. */
static void clean_part(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    while (*p && o + 4 < cap) {
        int k = utf8_len(p);
        if (k == 0) {
            dst[o++] = '_';
            p++;
        } else if (k == 1) {
            unsigned char c = *p++;
            dst[o++] = (c < 0x20 || c == 0x7f || strchr("\\/:*?\"<>|", c)) ? ' ' : (char)c;
        } else if (k == 2 && p[0] == 0xc2 && p[1] < 0xa0) { /* C1 controls, NBSP */
            dst[o++] = ' ';
            p += 2;
        } else {
            memcpy(dst + o, p, (size_t)k);
            o += (size_t)k;
            p += k;
        }
    }
    dst[o] = 0;
    /* collapse spaces */
    size_t w = 0;
    for (size_t r = 0; dst[r]; r++)
        if (!(dst[r] == ' ' && w && dst[w - 1] == ' '))
            dst[w++] = dst[r];
    dst[w] = 0;
    trim_dots_spaces(dst);
}

/* Cut s to at most max bytes, not inside a UTF-8 sequence (s is valid UTF-8). */
static void cut_utf8(char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max)
        return;
    n = max;
    while (n && ((unsigned char)s[n] & 0xc0) == 0x80)
        n--;
    s[n] = 0;
}

void fk_book_filename(const char *author, const char *title, const char *ext, char *out, size_t n)
{
    char a[4 * FK_NAME_STEM_MAX], t[4 * FK_NAME_STEM_MAX], stem[8 * FK_NAME_STEM_MAX + 8];
    if (n == 0)
        return;
    clean_part(author, a, sizeof a);
    clean_part(title, t, sizeof t);
    if (!a[0] && !t[0])
        snprintf(stem, sizeof stem, "Book");
    else if (!a[0])
        snprintf(stem, sizeof stem, "%s", t);
    else
        snprintf(stem, sizeof stem, "%s - %s", a, t[0] ? t : "Book");
    cut_utf8(stem, FK_NAME_STEM_MAX);
    trim_dots_spaces(stem);
    if (!stem[0])
        snprintf(stem, sizeof stem, "Book");
    snprintf(out, n, "%s.%s", stem, ext && *ext ? ext : "bin");
}

int fk_place(const char *tmp, const char *dir, const char *author, const char *title,
             const char *ext, char *out, size_t n)
{
    char name[NAME_MAX + 1], uniq[NAME_MAX + 1], path[PATH_MAX];
    fk_book_filename(author, title, ext, name, sizeof name);
    if (access(tmp, F_OK) < 0)
        return -1;
    /* A name that is free now can be taken before we use it (another program
     * writing the folder): link() refuses to replace it, so try again. FAT
     * has no hard links: there rename() is the best there is. */
    for (int tries = 0; tries < 8; tries++) {
        if (kl_unique_name(dir, name, uniq, sizeof uniq) < 0)
            return -1;
        if (kl_snprintf(path, sizeof path, "%s/%s", dir, uniq) < 0) {
            errno = ENAMETOOLONG;
            return -1;
        }
        if (link(tmp, path) == 0) {
            unlink(tmp);
        } else if (errno == EEXIST) {
            continue;
        } else if (errno == EPERM || errno == ENOTSUP || errno == EOPNOTSUPP || errno == EMLINK ||
                   errno == ENOSYS) {
            if (rename(tmp, path) < 0)
                return -1;
        } else {
            return -1;
        }
        if (kl_strlcpy(out, path, n)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        return 0;
    }
    errno = EEXIST;
    return -1;
}
