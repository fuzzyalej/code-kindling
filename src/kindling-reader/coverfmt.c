/* Cover helpers: a small tag scanner for EPUB container/OPF, zip path join,
 * gray fit, PGM save. Input comes from arbitrary book files: every scan is
 * bounded by the string end, every output is NUL-terminated and truncated. */
#include "coverfmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

/* ---- tag scanner ---- */

typedef struct {
    const char *name; /* element name incl. prefix, not NUL-terminated */
    size_t nlen;
    const char *attrs; /* after the name */
    const char *aend;  /* end of attributes (before '>' or "/>") */
    const char *after; /* first byte after '>' (or the string end) */
} tag_t;

static int is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* Next start tag at or after p (comments, <?..?>, <!..>, </..> skipped). */
static int next_tag(const char *p, tag_t *t)
{
    while (*p) {
        const char *lt = strchr(p, '<');
        if (!lt)
            return 0;
        p = lt + 1;
        if (strncmp(p, "!--", 3) == 0) {
            const char *e = strstr(p + 3, "-->");
            if (!e)
                return 0;
            p = e + 3;
            continue;
        }
        if (*p == '!' || *p == '?' || *p == '/' || !*p)
            continue;
        const char *q = p;
        while (*q && !is_ws(*q) && *q != '>' && *q != '/')
            q++;
        t->name = p;
        t->nlen = (size_t)(q - p);
        t->attrs = q;
        char quote = 0;
        while (*q) {
            if (quote) {
                if (*q == quote)
                    quote = 0;
            } else if (*q == '"' || *q == '\'') {
                quote = *q;
            } else if (*q == '>') {
                break;
            }
            q++;
        }
        t->aend = (q > t->attrs && q[-1] == '/' && !quote) ? q - 1 : q;
        t->after = *q ? q + 1 : q;
        return 1;
    }
    return 0;
}

/* Does the element's local name (after "prefix:") equal want? */
static int tag_is(const tag_t *t, const char *want)
{
    const char *n = t->name;
    size_t l = t->nlen;
    for (size_t i = 0; i < l; i++)
        if (n[i] == ':') {
            n += i + 1;
            l -= i + 1;
            break;
        }
    return strlen(want) == l && strncmp(n, want, l) == 0;
}

static void put_utf8(char **o, char *end, unsigned long cp)
{
    char b[4];
    int k;
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        cp = ' ';
    if (cp < 0x80) {
        b[0] = (char)cp;
        k = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        k = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        k = 3;
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        k = 4;
    }
    if (*o + k > end)
        return;
    memcpy(*o, b, (size_t)k);
    *o += k;
}

/* Copy s[0..len) to out (n bytes incl. NUL) decoding XML entities. Returns 0,
 * or -1 when the result did not fit (out is still NUL-terminated, truncated). */
static int xml_decode(const char *s, size_t len, char *out, size_t n)
{
    if (n == 0)
        return -1;
    char *o = out, *end = out + n - 1;
    int trunc = 0;
    for (size_t i = 0; i < len; i++) {
        char *before = o;
        if (s[i] == '&') {
            size_t j = i + 1;
            while (j < len && j - i <= 10 && s[j] != ';')
                j++;
            if (j < len && s[j] == ';') {
                const char *e = s + i + 1;
                size_t el = j - i - 1;
                if (el == 3 && !strncmp(e, "amp", 3))
                    put_utf8(&o, end, '&');
                else if (el == 2 && !strncmp(e, "lt", 2))
                    put_utf8(&o, end, '<');
                else if (el == 2 && !strncmp(e, "gt", 2))
                    put_utf8(&o, end, '>');
                else if (el == 4 && !strncmp(e, "quot", 4))
                    put_utf8(&o, end, '"');
                else if (el == 4 && !strncmp(e, "apos", 4))
                    put_utf8(&o, end, '\'');
                else if (el >= 2 && e[0] == '#') {
                    unsigned long cp = 0;
                    int hex = (e[1] == 'x' || e[1] == 'X');
                    int ok = (size_t)(1 + hex) < el;
                    for (size_t k = 1 + (size_t)hex; ok && k < el; k++) {
                        int d = (e[k] >= '0' && e[k] <= '9')   ? e[k] - '0'
                                : (hex && e[k] >= 'a' && e[k] <= 'f') ? e[k] - 'a' + 10
                                : (hex && e[k] >= 'A' && e[k] <= 'F') ? e[k] - 'A' + 10
                                                                        : -1;
                        if (d < 0)
                            ok = 0;
                        else
                            cp = cp * (hex ? 16 : 10) + (unsigned long)d;
                    }
                    if (ok) {
                        put_utf8(&o, end, cp);
                    } else {
                        goto literal;
                    }
                } else {
                    goto literal;
                }
                if (o == before)
                    trunc = 1;
                i = j;
                continue;
            }
        }
    literal:
        if (o < end)
            *o++ = s[i];
        else
            trunc = 1;
    }
    *o = '\0';
    return trunc ? -1 : 0;
}

/* Value of attribute `name` in tag t (decoded) into out. 1 found / 0 not. */
static int attr_get(const tag_t *t, const char *name, char *out, size_t n)
{
    const char *p = t->attrs, *e = t->aend;
    size_t nl = strlen(name);
    while (p < e) {
        while (p < e && is_ws(*p))
            p++;
        const char *an = p;
        while (p < e && !is_ws(*p) && *p != '=')
            p++;
        size_t al = (size_t)(p - an);
        if (al == 0) {
            p++; /* stray byte: make progress */
            continue;
        }
        while (p < e && is_ws(*p))
            p++;
        const char *v = p, *ve = p;
        if (p < e && *p == '=') {
            p++;
            while (p < e && is_ws(*p))
                p++;
            if (p < e && (*p == '"' || *p == '\'')) {
                char q = *p++;
                v = p;
                while (p < e && *p != q)
                    p++;
                ve = p;
                if (p < e)
                    p++;
            } else {
                v = p;
                while (p < e && !is_ws(*p))
                    p++;
                ve = p;
            }
        } else {
            v = ve = p;
        }
        if (al == nl && strncmp(an, name, nl) == 0) {
            xml_decode(v, (size_t)(ve - v), out, n);
            return 1;
        }
    }
    if (n)
        out[0] = '\0';
    return 0;
}

/* Does whitespace-separated list contain word? */
static int has_word(const char *list, const char *word)
{
    size_t wl = strlen(word);
    const char *p = list;
    while (*p) {
        while (*p && is_ws(*p))
            p++;
        const char *s = p;
        while (*p && !is_ws(*p))
            p++;
        if ((size_t)(p - s) == wl && strncmp(s, word, wl) == 0)
            return 1;
    }
    return 0;
}

/* ---- public ---- */

int rd_container_opf(const char *xml, char *out, size_t n)
{
    if (!xml || !out || n == 0)
        return -1;
    out[0] = '\0';
    tag_t t;
    for (const char *p = xml; next_tag(p, &t); p = t.after) {
        if (!tag_is(&t, "rootfile"))
            continue;
        char v[1024];
        if (attr_get(&t, "full-path", v, sizeof v) && v[0] && strlen(v) < n) {
            memcpy(out, v, strlen(v) + 1);
            return 0;
        }
        return -1;
    }
    return -1;
}

int rd_opf_cover_href(const char *opf, char *out, size_t n)
{
    if (!opf || !out || n == 0)
        return -1;
    out[0] = '\0';
    char meta_id[256] = "";
    char href[1024], type[128], props[256], id[256];
    tag_t t;
    /* pass 1: EPUB3 properties="cover-image"; remember the EPUB2 meta */
    for (const char *p = opf; next_tag(p, &t); p = t.after) {
        if (tag_is(&t, "item")) {
            if (attr_get(&t, "properties", props, sizeof props) && has_word(props, "cover-image") &&
                attr_get(&t, "href", href, sizeof href) && href[0] &&
                attr_get(&t, "media-type", type, sizeof type) && strncmp(type, "image/", 6) == 0 &&
                strlen(href) < n) {
                memcpy(out, href, strlen(href) + 1);
                return 0;
            }
        } else if (tag_is(&t, "meta") && !meta_id[0]) {
            char nm[64];
            if (attr_get(&t, "name", nm, sizeof nm) && strcmp(nm, "cover") == 0)
                attr_get(&t, "content", meta_id, sizeof meta_id);
        }
    }
    if (!meta_id[0])
        return -1;
    /* pass 2: the manifest item with that id */
    for (const char *p = opf; next_tag(p, &t); p = t.after) {
        if (!tag_is(&t, "item"))
            continue;
        if (attr_get(&t, "id", id, sizeof id) && strcmp(id, meta_id) == 0 &&
            attr_get(&t, "href", href, sizeof href) && href[0] &&
            attr_get(&t, "media-type", type, sizeof type) && strncmp(type, "image/", 6) == 0 &&
            strlen(href) < n) {
            memcpy(out, href, strlen(href) + 1);
            return 0;
        }
    }
    return -1;
}

/* Text of the first non-empty element of local name `want`, cleaned, into out. */
static void elem_text(const char *opf, const char *want, char *out, size_t n)
{
    tag_t t;
    if (n == 0)
        return;
    out[0] = '\0';
    for (const char *p = opf; next_tag(p, &t); p = t.after) {
        if (!tag_is(&t, want) || t.after - t.aend == 2 /* self-closing */)
            continue;
        const char *e = strchr(t.after, '<');
        size_t len = e ? (size_t)(e - t.after) : strlen(t.after);
        char tmp[1024];
        xml_decode(t.after, len, tmp, sizeof tmp);
        kl_field_clean(tmp);
        if (!tmp[0])
            continue;
        size_t l = strlen(tmp);
        if (l > n - 1) {
            l = n - 1;
            while (l > 0 && ((unsigned char)tmp[l] & 0xC0) == 0x80)
                l--; /* do not cut a UTF-8 sequence */
        }
        memcpy(out, tmp, l);
        out[l] = '\0';
        return;
    }
}

int rd_opf_meta(const char *opf, char *title, size_t tn, char *author, size_t an)
{
    if (!opf || !title || !author || tn == 0 || an == 0)
        return -1;
    title[0] = author[0] = '\0';
    tag_t t;
    int is_opf = 0;
    for (const char *p = opf; next_tag(p, &t); p = t.after)
        if (tag_is(&t, "package") || tag_is(&t, "metadata")) {
            is_opf = 1;
            break;
        }
    if (!is_opf)
        return -1;
    elem_text(opf, "title", title, tn);
    elem_text(opf, "creator", author, an);
    return 0;
}

int rd_zip_join(const char *opf_path, const char *href, char *out, size_t n)
{
    char path[1024]; /* result so far, no leading or trailing '/' */
    char src[2048];
    size_t pl = 0, sl = 0;
    if (!opf_path || !href || !out || n == 0)
        return -1;
    path[0] = '\0';
    out[0] = '\0';
    /* source: opf directory, '/', decoded href without fragment */
    const char *slash = strrchr(opf_path, '/');
    size_t dl = slash ? (size_t)(slash - opf_path) : 0;
    if (dl + 1 >= sizeof src)
        return -1;
    memcpy(src, opf_path, dl);
    sl = dl;
    src[sl++] = '/';
    for (const char *h = href; *h && *h != '#'; h++) {
        char c = *h;
        if (c == '%' && h[1] && h[2]) {
            int hi = (h[1] >= '0' && h[1] <= '9') ? h[1] - '0'
                     : (h[1] | 32) >= 'a' && (h[1] | 32) <= 'f' ? (h[1] | 32) - 'a' + 10 : -1;
            int lo = (h[2] >= '0' && h[2] <= '9') ? h[2] - '0'
                     : (h[2] | 32) >= 'a' && (h[2] | 32) <= 'f' ? (h[2] | 32) - 'a' + 10 : -1;
            if (hi >= 0 && lo >= 0) {
                c = (char)(hi * 16 + lo);
                if (c == '\0')
                    return -1;
                h += 2;
            }
        }
        if (sl + 1 >= sizeof src)
            return -1;
        src[sl++] = c;
    }
    src[sl] = '\0';
    /* resolve segments */
    const char *s = src;
    while (*s) {
        const char *e = strchr(s, '/');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l == 0 || (l == 1 && s[0] == '.')) {
            /* skip */
        } else if (l == 2 && s[0] == '.' && s[1] == '.') {
            if (pl == 0)
                return -1;
            while (pl > 0 && path[pl - 1] != '/')
                pl--;
            if (pl > 0)
                pl--; /* drop the '/' too */
            path[pl] = '\0';
        } else {
            if (pl + l + 2 > sizeof path)
                return -1;
            if (pl)
                path[pl++] = '/';
            memcpy(path + pl, s, l);
            pl += l;
            path[pl] = '\0';
        }
        s += l;
        if (*s == '/')
            s++;
    }
    if (pl == 0 || pl + 1 > n)
        return -1;
    memcpy(out, path, pl + 1);
    return 0;
}

void rd_gray_fit(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh)
{
    if (!dst || dw <= 0 || dh <= 0)
        return;
    memset(dst, 255, (size_t)dw * (size_t)dh);
    if (!src || sw <= 0 || sh <= 0)
        return;
    long long tw, th;
    if ((long long)sw * dh >= (long long)sh * dw) {
        tw = dw;
        th = (long long)sh * dw / sw;
    } else {
        th = dh;
        tw = (long long)sw * dh / sh;
    }
    if (tw < 1)
        tw = 1;
    if (th < 1)
        th = 1;
    long long ox = (dw - tw) / 2, oy = (dh - th) / 2;
    for (long long y = 0; y < th; y++) {
        long long y0 = y * sh / th, y1 = (y + 1) * sh / th;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (long long x = 0; x < tw; x++) {
            long long x0 = x * sw / tw, x1 = (x + 1) * sw / tw;
            if (x1 <= x0)
                x1 = x0 + 1;
            unsigned long long sum = 0;
            for (long long yy = y0; yy < y1; yy++)
                for (long long xx = x0; xx < x1; xx++)
                    sum += src[yy * sw + xx];
            unsigned long long cnt = (unsigned long long)((y1 - y0) * (x1 - x0));
            dst[(oy + y) * dw + ox + x] = (uint8_t)((sum + cnt / 2) / cnt);
        }
    }
}

int rd_gray_blank(const uint8_t *px, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (px[i] < 0xF0)
            return 0;
    return 1;
}

int rd_pgm_save(const char *path, const uint8_t *px, int w, int h)
{
    if (!path || !px || w <= 0 || h <= 0 || w > 10000 || h > 10000)
        return -1;
    size_t pn = (size_t)w * (size_t)h;
    char *buf = malloc(pn + 32);
    if (!buf)
        return -1;
    int hl = snprintf(buf, 32, "P5\n%d %d\n255\n", w, h);
    memcpy(buf + hl, px, pn);
    int rc = kl_write_file_atomic(path, buf, (size_t)hl + pn);
    free(buf);
    return rc == 0 ? 0 : -1;
}
