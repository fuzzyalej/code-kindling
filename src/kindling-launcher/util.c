/* util.c — pure helpers (see util.h). */
#define _GNU_SOURCE
#include "util.h"
/* the frontlight curve of kindling-powerd (header-only, kernel style) */
#include "../kindling-powerd/fl_curve.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

/* One UTF-8 code point at p (NUL-terminated): its length, or 0 if invalid
 * (overlong, surrogate, > U+10FFFF, truncated). *cp gets the code point. */
static size_t utf8_one(const unsigned char *p, unsigned *cp)
{
    unsigned c = p[0];
    size_t n;
    unsigned min;
    if (c < 0x80) {
        *cp = c;
        return 1;
    } else if ((c & 0xe0) == 0xc0) {
        n = 2, min = 0x80, c &= 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
        n = 3, min = 0x800, c &= 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
        n = 4, min = 0x10000, c &= 0x07;
    } else {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80)
            return 0;
        c = (c << 6) | (p[i] & 0x3f);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
        return 0;
    *cp = c;
    return n;
}

int kl_conf_value_ok(const char *v, kl_val_kind_t kind)
{
    if (!v)
        return 0;
    size_t len = strlen(v);
    switch (kind) {
    case KL_VAL_WORD:
        for (const char *p = v; *p; p++)
            if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                  (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '-' || *p == '/'))
                return 0;
        return 1;
    case KL_VAL_TZ:
        if (len > 63)
            return 0;
        for (const char *p = v; *p; p++)
            if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                  (*p >= '0' && *p <= '9') || strchr(",.:+<>/-", *p)))
                return 0;
        return 1;
    case KL_VAL_TEXT: {
        if (len > 127)
            return 0;
        const unsigned char *p = (const unsigned char *)v;
        while (*p) {
            unsigned cp;
            size_t n = utf8_one(p, &cp);
            if (!n || cp < 0x20 || (cp >= 0x7f && cp <= 0x9f))
                return 0;
            p += n;
        }
        return 1;
    }
    }
    return 0;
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

/* Decode a shell single-quote concatenation ('a'\''b' -> a'b; unquoted
 * characters and \x are taken as-is) into out (truncated to n-1). -1 if a
 * quote is not closed (the caller then copies the value literally). */
static int conf_unquote(const char *v, size_t vl, char *out, size_t n)
{
    size_t o = 0, i = 0;
#define PUT(c)                    \
    do {                          \
        if (o + 1 < n)            \
            out[o++] = (c);       \
    } while (0)
    while (i < vl) {
        if (v[i] == '\'') {
            size_t j = i + 1;
            while (j < vl && v[j] != '\'')
                j++;
            if (j >= vl)
                return -1;
            for (size_t k = i + 1; k < j; k++)
                PUT(v[k]);
            i = j + 1;
        } else if (v[i] == '\\' && i + 1 < vl) {
            PUT(v[i + 1]);
            i += 2;
        } else {
            PUT(v[i]);
            i++;
        }
    }
#undef PUT
    out[o] = '\0';
    return 0;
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
            if (vl >= 1 && v[0] == '\'' && conf_unquote(v, vl, out, n) == 0)
                return 0;
            if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') {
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

/* KEY=value (WORD) or KEY='v' with ' -> '\'' (TZ/TEXT), plus '\n'. */
static int conf_emit_assign(const char *key, const char *value, kl_val_kind_t kind, char *out,
                            size_t n, size_t *o)
{
#define EMIT(s, l)                        \
    do {                                  \
        if (*o + (l) >= n)                \
            return -1;                    \
        memcpy(out + *o, (s), (l));       \
        *o += (l);                        \
    } while (0)
    EMIT(key, strlen(key));
    EMIT("=", 1);
    if (kind == KL_VAL_WORD) {
        EMIT(value, strlen(value));
    } else {
        EMIT("'", 1);
        for (const char *p = value; *p; p++) {
            if (*p == '\'')
                EMIT("'\\''", 4);
            else
                EMIT(p, 1);
        }
        EMIT("'", 1);
    }
    EMIT("\n", 1);
#undef EMIT
    return 0;
}

int kl_conf_set_kind(const char *text, const char *key, const char *value, kl_val_kind_t kind,
                     char *out, size_t n)
{
    if (!conf_key_valid(key) || !value || !kl_conf_value_ok(value, kind) || !out || !n)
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
                if (conf_emit_assign(key, value, kind, out, n, &o) < 0)
                    return -1;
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
#undef EMIT
    if (!done && conf_emit_assign(key, value, kind, out, n, &o) < 0)
        return -1;
    out[o] = '\0';
    return 0;
}

int kl_conf_set(const char *text, const char *key, const char *value, char *out, size_t n)
{
    return kl_conf_set_kind(text, key, value, KL_VAL_WORD, out, n);
}

#define CONF_FILE_MAX (256 * 1024)

/* Whole file into a malloc'd NUL-terminated buffer; missing file = "" when
 * missing_ok. NULL (errno) on error. */
static char *conf_slurp(const char *path, int missing_ok, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT && missing_ok) {
            *len = 0;
            return calloc(1, 1);
        }
        return NULL;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || st.st_size > CONF_FILE_MAX) {
        int e = st.st_size > CONF_FILE_MAX ? EFBIG : errno;
        close(fd);
        errno = e;
        return NULL;
    }
    size_t cap = (size_t)st.st_size + 1, got = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        errno = ENOMEM;
        return NULL;
    }
    for (;;) {
        if (got + 1 >= cap) {
            if (cap > CONF_FILE_MAX) {
                free(buf);
                close(fd);
                errno = EFBIG;
                return NULL;
            }
            char *nb = realloc(buf, cap * 2);
            if (!nb) {
                free(buf);
                close(fd);
                errno = ENOMEM;
                return NULL;
            }
            buf = nb;
            cap *= 2;
        }
        ssize_t r = read(fd, buf + got, cap - 1 - got);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            int e = errno;
            free(buf);
            close(fd);
            errno = e;
            return NULL;
        }
        if (r == 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    buf[got] = '\0';
    *len = got;
    return buf;
}

int kl_conf_file_get(const char *path, const char *key, char *out, size_t n)
{
    size_t len;
    char *text = conf_slurp(path, 0, &len);
    if (!text)
        return -1;
    int rc = kl_conf_get(text, key, out, n);
    free(text);
    return rc;
}

int kl_conf_file_set(const char *path, const char *key, const char *value, kl_val_kind_t kind)
{
    if (!conf_key_valid(key) || !value || !kl_conf_value_ok(value, kind)) {
        errno = EINVAL;
        return -1;
    }
    size_t len;
    char *text = conf_slurp(path, 1, &len);
    if (!text)
        return -1;
    /* worst case: a new line with every byte of value quoted */
    size_t n = len + strlen(key) + 4 * strlen(value) + 8;
    char *out = malloc(n);
    if (!out) {
        free(text);
        errno = ENOMEM;
        return -1;
    }
    int rc = kl_conf_set_kind(text, key, value, kind, out, n);
    free(text);
    if (rc < 0) {
        free(out);
        errno = EINVAL;
        return -1;
    }
    rc = kl_write_file_atomic(path, out, strlen(out));
    int e = errno;
    free(out);
    errno = e;
    return rc;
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

/* ---- book identity, ordering, search, cover metadata --------------------- */

uint64_t kl_fnv1a64(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

int kl_book_key(const char *path, char hex[17])
{
    if (!path || !hex)
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(f);
        return -1;
    }
    unsigned char buf[65536];
    size_t n = fread(buf, 1, sizeof buf, f);
    int err = ferror(f);
    fclose(f);
    if (err)
        return -1;
    char pre[32];
    int pl = snprintf(pre, sizeof pre, "%lld:", (long long)st.st_size);
    uint64_t h = kl_fnv1a64(0xcbf29ce484222325ULL, pre, (size_t)pl);
    h = kl_fnv1a64(h, buf, n);
    snprintf(hex, 17, "%016llx", (unsigned long long)h);
    return 0;
}

static int ascii_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int is_digit(int c)
{
    return c >= '0' && c <= '9';
}

int kl_natcmp(const char *a, const char *b)
{
    const char *orig_a = a, *orig_b = b;
    int zero_diff = 0; /* fewer leading zeros sorts first */
    while (*a && *b) {
        if (is_digit((unsigned char)*a) && is_digit((unsigned char)*b)) {
            const char *a0 = a, *b0 = b;
            while (*a == '0')
                a++;
            while (*b == '0')
                b++;
            const char *as = a, *bs = b;
            while (is_digit((unsigned char)*a))
                a++;
            while (is_digit((unsigned char)*b))
                b++;
            size_t la = (size_t)(a - as), lb = (size_t)(b - bs);
            if (la != lb)
                return la < lb ? -1 : 1;
            int c = memcmp(as, bs, la);
            if (c)
                return c < 0 ? -1 : 1;
            if (!zero_diff) {
                size_t za = (size_t)(as - a0), zb = (size_t)(bs - b0);
                if (za != zb)
                    zero_diff = za < zb ? -1 : 1;
            }
            continue;
        }
        int ca = ascii_lower((unsigned char)*a), cb = ascii_lower((unsigned char)*b);
        if (ca != cb)
            return ca < cb ? -1 : 1;
        a++;
        b++;
    }
    if (*a || *b)
        return *a ? 1 : -1;
    if (zero_diff)
        return zero_diff;
    int c = strcmp(orig_a, orig_b);
    return c < 0 ? -1 : c > 0;
}

int kl_icontains(const char *hay, const char *needle)
{
    if (!needle || !*needle)
        return 1;
    if (!hay)
        return 0;
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nl && hay[i] &&
               ascii_lower((unsigned char)hay[i]) == ascii_lower((unsigned char)needle[i]))
            i++;
        if (i == nl)
            return 1;
        if (!hay[i])
            return 0;
    }
    return 0;
}

int kl_meta_format(const kl_meta_t *m, char *buf, size_t n)
{
    if (!m || !buf || n == 0)
        return -1;
    return kl_snprintf(buf, n, "v=1\ntitle=%s\nauthor=%s\ncover=%d\n", m->title, m->author,
                       m->cover ? 1 : 0);
}

int kl_meta_parse(const char *text, kl_meta_t *m)
{
    if (!text || !m)
        return -1;
    kl_meta_t r;
    memset(&r, 0, sizeof r);
    int ver = 0;
    while (*text) {
        const char *nl = strchr(text, '\n');
        size_t len = nl ? (size_t)(nl - text) : strlen(text);
        char line[600];
        if (len >= sizeof line)
            len = sizeof line - 1;
        memcpy(line, text, len);
        line[len] = '\0';
        kl_rstrip(line);
        text += nl ? (size_t)(nl - text) + 1 : strlen(text);
        if (strcmp(line, "v=1") == 0)
            ver = 1;
        else if (strncmp(line, "title=", 6) == 0)
            kl_strlcpy(r.title, line + 6, sizeof r.title);
        else if (strncmp(line, "author=", 7) == 0)
            kl_strlcpy(r.author, line + 7, sizeof r.author);
        else if (strncmp(line, "cover=", 6) == 0)
            r.cover = line[6] == '1';
    }
    if (!ver)
        return -1;
    *m = r;
    return 0;
}

void kl_field_clean(char *s)
{
    if (!s)
        return;
    char *w = s;
    int pending = 0;
    for (const char *r = s; *r; r++) {
        unsigned char c = (unsigned char)*r;
        if (c < 0x20 || c == ' ') {
            pending = 1;
            continue;
        }
        if (pending && w != s)
            *w++ = ' ';
        pending = 0;
        *w++ = (char)c;
    }
    *w = '\0';
}

void kl_devname_sanitise(const char *raw, char *out, size_t n)
{
    if (!out || !n)
        return;
    size_t cap = n - 1 < KL_DEVNAME_MAX - 1 ? n - 1 : KL_DEVNAME_MAX - 1;
    size_t o = 0;
    int dash = 0; /* a '-' is pending: written only before the next [a-z0-9] */
    for (const unsigned char *p = (const unsigned char *)(raw ? raw : ""); *p; p++) {
        unsigned c = *p;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c == ' ' || c == '_' || c == '-') {
            dash = o > 0;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
            continue;
        if (o + (size_t)dash + 1 > cap)
            break;
        if (dash)
            out[o++] = '-';
        dash = 0;
        out[o++] = (char)c;
    }
    out[o] = '\0';
    if (!o)
        kl_strlcpy(out, "kindling", n);
}

/* ---- frontlight levels ---- */

static int fl_clamp(int v)
{
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

int kl_fl_step(int cur, int dir)
{
    int c = fl_clamp(cur);
    if (dir < 0)
        return c == 0 ? 0 : (c - 1) / KL_FL_STEP * KL_FL_STEP;
    if (dir > 0)
        return fl_clamp((c / KL_FL_STEP + 1) * KL_FL_STEP);
    return c;
}

int kl_fl_seg_level(int cur, int seg, int right_half)
{
    if (seg < 0)
        seg = 0;
    if (seg > KL_FL_SEGS - 1)
        seg = KL_FL_SEGS - 1;
    int lv = seg * 10 + (right_half ? 10 : 5);
    return lv == cur ? lv - KL_FL_STEP : lv;
}

int kl_fl_seg_fill(int level, int seg)
{
    if (level < 0)
        return 0;
    int q = (fl_clamp(level) + KL_FL_STEP / 2) / KL_FL_STEP; /* 5 % units */
    int full = q / 2, half = q % 2;
    return seg < full ? 2 : seg == full && half ? 1 : 0;
}

int kl_fl_raw_to_pct(long raw, long max)
{
    if (max <= 0)
        return -1;
    if (max > 1000000)
        max = 1000000;
    if (raw > max)
        raw = max;
    int min;
    double gamma;
    fl_curve_from_env(&min, &gamma);
    return fl_raw_to_pct(raw < 0 ? 0 : (int)raw, (int)max, min, gamma);
}
