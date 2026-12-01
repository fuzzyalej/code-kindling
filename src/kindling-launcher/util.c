/* util.c — pure helpers (see util.h). */
#define _GNU_SOURCE
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int kl_strlcpy(char *dst, const char *src, size_t n)
{
    if (!dst || n == 0)
        return 1;
    if (!src)
        src = "";
    size_t len = strlen(src);
    if (len >= n) {
        memcpy(dst, src, n - 1);
        dst[n - 1] = '\0';
        return 1;
    }
    memcpy(dst, src, len + 1);
    return 0;
}

int kl_snprintf(char *dst, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(dst, n, fmt, ap);
    va_end(ap);
    return (r < 0 || (size_t)r >= n) ? -1 : 0;
}

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

int kl_strcasecmp(const char *a, const char *b)
{
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    for (;; x++, y++) {
        int cx = lower(*x), cy = lower(*y);
        if (cx != cy || !cx)
            return cx - cy;
    }
}

void kl_rstrip(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
}

ssize_t kl_read_file(const char *path, char *buf, size_t n)
{
    if (!buf || n == 0)
        return -1;
    buf[0] = '\0';
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t got = 0;
    while (got < n - 1) {
        ssize_t r = read(fd, buf + got, n - 1 - got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            buf[0] = '\0';
            return -1;
        }
        if (r == 0)
            break;
        got += (size_t)r;
    }
    buf[got] = '\0';
    close(fd);
    return (ssize_t)got;
}

int kl_read_int(const char *path, long *out)
{
    char buf[64];
    if (kl_read_file(path, buf, sizeof buf) <= 0)
        return -1;
    char *end;
    errno = 0;
    long v = strtol(buf, &end, 10);
    if (end == buf || errno)
        return -1;
    *out = v;
    return 0;
}

int kl_write_file_atomic(const char *path, const char *data, size_t len)
{
    char tmp[4096];
    if (kl_snprintf(tmp, sizeof tmp, "%s.tmp", path) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, data + done, len - done);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            int e = errno;
            close(fd);
            unlink(tmp);
            errno = e;
            return -1;
        }
        done += (size_t)w;
    }
    if (fsync(fd) < 0 && errno != EINVAL && errno != EROFS) {
        int e = errno;
        close(fd);
        unlink(tmp);
        errno = e;
        return -1;
    }
    if (close(fd) < 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return -1;
    }
    if (rename(tmp, path) < 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return -1;
    }
    return 0;
}

void kl_human_size(uint64_t bytes, char *buf, size_t n)
{
    static const char *const units[] = {"B", "KB", "MB", "GB", "TB"};
    if (bytes < 1024) {
        snprintf(buf, n, "%u B", (unsigned)bytes);
        return;
    }
    /* tenths of the unit, computed in integers to avoid FP rounding noise */
    int u = 0;
    uint64_t whole = bytes;
    while (whole >= 1024 * 1024 && u < 3) {
        whole /= 1024;
        u++;
    }
    /* now whole is in [1024, 1024^2) of unit u -> express in unit u+1 */
    uint64_t tenths = (whole * 10 + 512) / 1024;
    u++;
    if (tenths >= 10240 && u < 4) { /* rounding pushed it to 1024.0 */
        tenths = (tenths + 512) / 1024;
        u++;
    }
    if (tenths >= 1000)
        snprintf(buf, n, "%u %s", (unsigned)((tenths + 5) / 10), units[u]);
    else
        snprintf(buf, n, "%u.%u %s", (unsigned)(tenths / 10), (unsigned)(tenths % 10), units[u]);
}

void kl_format_uptime(long s, char *buf, size_t n)
{
    if (s < 0)
        s = 0;
    long d = s / 86400, h = (s / 3600) % 24, m = (s / 60) % 60;
    if (d)
        snprintf(buf, n, "%ldd %ldh %ldm", d, h, m);
    else if (h)
        snprintf(buf, n, "%ldh %ldm", h, m);
    else
        snprintf(buf, n, "%ldm", m);
}

int kl_page_count(int n, int per_page)
{
    if (per_page <= 0 || n <= 0)
        return 1;
    return (n + per_page - 1) / per_page;
}

int kl_page_clamp(int page, int n, int per_page)
{
    int pc = kl_page_count(n, per_page);
    if (page < 0)
        return 0;
    if (page >= pc)
        return pc - 1;
    return page;
}

static const struct {
    const char *ext;
    kl_format_t fmt;
} kl_exts[] = {
    {"epub", KL_FMT_EPUB}, {"pdf", KL_FMT_PDF},   {"cbz", KL_FMT_CBZ},
    {"cbr", KL_FMT_CBR},   {"djvu", KL_FMT_DJVU}, {"djv", KL_FMT_DJVU},
    {"txt", KL_FMT_TXT},   {"mobi", KL_FMT_MOBI}, {"prc", KL_FMT_MOBI},
    {"fb2", KL_FMT_FB2},   {"azw", KL_FMT_AZW},   {"azw3", KL_FMT_AZW3},
    {"xps", KL_FMT_XPS},   {"oxps", KL_FMT_XPS},
};

static const char *const kl_labels[KL_FMT_COUNT] = {
    "", "EPUB", "PDF", "CBZ", "CBR", "DJVU", "TXT", "MOBI", "FB2", "AZW", "AZW3", "XPS",
};

kl_format_t kl_format_of(const char *name)
{
    if (!name)
        return KL_FMT_NONE;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name || !dot[1])
        return KL_FMT_NONE;
    for (size_t i = 0; i < KL_ARRAY_LEN(kl_exts); i++)
        if (kl_strcasecmp(dot + 1, kl_exts[i].ext) == 0)
            return kl_exts[i].fmt;
    return KL_FMT_NONE;
}

const char *kl_format_label(kl_format_t f)
{
    if ((int)f < 0 || f >= KL_FMT_COUNT)
        return "";
    return kl_labels[f];
}

/* Parse a decimal int in [lo, hi] from s (whole value). */
static int parse_ranged(const char *s, long lo, long hi, long *out)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || errno)
        return -1;
    while (*end == ' ' || *end == '\t' || *end == '\r')
        end++;
    if (*end)
        return -1;
    if (v < lo || v > hi)
        return -1;
    *out = v;
    return 0;
}

int kl_parse_status(const char *text, kl_status_t *st)
{
    st->battery = st->charging = st->charger_online = st->frontlight = -1;
    st->state[0] = '\0';
    st->updated = 0;
    if (!text)
        return 0;
    int found = 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[128];
        if (len < sizeof line) {
            memcpy(line, p, len);
            line[len] = '\0';
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = '\0';
                const char *k = line, *v = eq + 1;
                long x;
                if (!strcmp(k, "battery")) {
                    if (!parse_ranged(v, 0, 100, &x)) {
                        st->battery = (int)x;
                        found++;
                    }
                } else if (!strcmp(k, "charging")) {
                    if (!parse_ranged(v, 0, 1, &x)) {
                        st->charging = (int)x;
                        found++;
                    }
                } else if (!strcmp(k, "charger_online")) {
                    if (!parse_ranged(v, 0, 1, &x)) {
                        st->charger_online = (int)x;
                        found++;
                    }
                } else if (!strcmp(k, "frontlight")) {
                    if (!parse_ranged(v, 0, 100, &x)) {
                        st->frontlight = (int)x;
                        found++;
                    }
                } else if (!strcmp(k, "state")) {
                    char tmp[sizeof st->state];
                    kl_strlcpy(tmp, v, sizeof tmp);
                    kl_rstrip(tmp);
                    if (tmp[0]) {
                        memcpy(st->state, tmp, sizeof tmp);
                        found++;
                    }
                } else if (!strcmp(k, "updated")) {
                    if (!parse_ranged(v, 0, 0x7fffffffL, &x)) {
                        st->updated = x;
                        found++;
                    }
                }
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return found;
}

int kl_parse_wireless_level(const char *text, const char *iface, int *dbm)
{
    if (!text || !iface || !*iface)
        return -1;
    size_t il = strlen(iface);
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!strncmp(p, iface, il) && p[il] == ':') {
            /* iface: status link level noise ... ("0000   54.  -56.  -95.") */
            const char *q = p + il + 1;
            char *end;
            strtol(q, &end, 16); /* status */
            if (end == q)
                return -1;
            q = end;
            strtod(q, &end); /* link quality */
            if (end == q)
                return -1;
            q = end;
            double lvl = strtod(q, &end);
            if (end == q)
                return -1;
            int v = (int)lvl;
            if (v > 0 && v >= 128)
                v -= 256; /* unsigned 8-bit dBm */
            else if (v > 0)
                v = v / 2 - 100; /* 0..100 quality -> rough dBm */
            *dbm = v;
            return 0;
        }
        const char *eol = strchr(p, '\n');
        if (!eol)
            break;
        p = eol + 1;
    }
    return -1;
}

int kl_signal_bars(int dbm)
{
    if (dbm >= -55)
        return 4;
    if (dbm >= -67)
        return 3;
    if (dbm >= -78)
        return 2;
    if (dbm >= -89)
        return 1;
    return 0;
}

static int conf_key_valid(const char *k)
{
    if (!k || !*k)
        return 0;
    for (const char *p = k; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_' ||
              (p != k && *p >= '0' && *p <= '9')))
            return 0;
    return 1;
}

static int conf_value_valid(const char *v)
{
    for (const char *p = v; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '-' || *p == '/'))
            return 0;
    return 1;
}

/* If line (length len) assigns key (optionally prefixed by "export "),
 * return pointer to the value start, else NULL. */
static const char *conf_match(const char *line, size_t len, const char *key)
{
    const char *p = line, *end = line + len;
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    if ((size_t)(end - p) > 7 && !strncmp(p, "export ", 7)) {
        p += 7;
        while (p < end && *p == ' ')
            p++;
    }
    size_t kl = strlen(key);
    if ((size_t)(end - p) > kl && !strncmp(p, key, kl) && p[kl] == '=')
        return p + kl + 1;
    return NULL;
}

int kl_conf_get(const char *text, const char *key, char *out, size_t n)
{
    if (!text || !conf_key_valid(key) || !out || !n)
        return -1;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        const char *v = conf_match(p, len, key);
        if (v) {
            size_t vl = len - (size_t)(v - p);
            while (vl && (v[vl - 1] == '\r' || v[vl - 1] == ' ' || v[vl - 1] == '\t'))
                vl--;
            if (vl >= 2 && (v[0] == '"' || v[0] == '\'') && v[vl - 1] == v[0]) {
                v++;
                vl -= 2;
            }
            if (vl >= n)
                vl = n - 1;
            memcpy(out, v, vl);
            out[vl] = '\0';
            return 0;
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return -1;
}

int kl_conf_set(const char *text, const char *key, const char *value, char *out, size_t n)
{
    if (!conf_key_valid(key) || !value || !conf_value_valid(value) || !out || !n)
        return -1;
    if (!text)
        text = "";
    size_t o = 0;
    int done = 0;
#define EMIT(s, l)                        \
    do {                                  \
        if (o + (l) >= n)                 \
            return -1;                    \
        memcpy(out + o, (s), (l));        \
        o += (l);                         \
    } while (0)
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (conf_match(p, len, key)) {
            if (!done) {
                EMIT(key, strlen(key));
                EMIT("=", 1);
                EMIT(value, strlen(value));
                EMIT("\n", 1);
                done = 1;
            }
        } else {
            EMIT(p, len);
            EMIT("\n", 1);
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    if (!done) {
        EMIT(key, strlen(key));
        EMIT("=", 1);
        EMIT(value, strlen(value));
        EMIT("\n", 1);
    }
#undef EMIT
    out[o] = '\0';
    return 0;
}

long kl_sleep_next(long s)
{
    switch (s) {
    case 300: return 600;
    case 600: return 1800;
    case 1800: return 0;
    case 0: return 300;
    default: return 600;
    }
}

void kl_sleep_label(long s, char *buf, size_t n)
{
    if (s <= 0)
        snprintf(buf, n, "Never");
    else if (s % 60 == 0)
        snprintf(buf, n, "%ld min", s / 60);
    else
        snprintf(buf, n, "%ld s", s);
}
