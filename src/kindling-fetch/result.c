/* kindling-fetch result lines (see result.h). Pure: also linked into the
 * launcher, which parses what kindling-fetch prints. */
#include "result.h"

#include <stdio.h>
#include <string.h>

/* Length of the valid UTF-8 sequence at s[0..len), or 0 if invalid
 * (bad lead byte, missing continuation, overlong, surrogate, > U+10FFFF). */
static size_t utf8_seq(const unsigned char *s, size_t len)
{
    unsigned char c = s[0];
    size_t k;
    unsigned char lo = 0x80, hi = 0xbf;
    if (c < 0x80)
        return 1;
    if (c >= 0xc2 && c <= 0xdf)
        k = 2;
    else if (c >= 0xe0 && c <= 0xef) {
        k = 3;
        if (c == 0xe0)
            lo = 0xa0;
        else if (c == 0xed)
            hi = 0x9f;
    } else if (c >= 0xf0 && c <= 0xf4) {
        k = 4;
        if (c == 0xf0)
            lo = 0x90;
        else if (c == 0xf4)
            hi = 0x8f;
    } else
        return 0;
    if (len < k)
        return 0;
    if (s[1] < lo || s[1] > hi)
        return 0;
    for (size_t i = 2; i < k; i++)
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    return k;
}

/* Clean src[0..len) into dst (room for max - 1 bytes + NUL). dst may equal
 * src: the write position never passes the read position. Spaces are only
 * written before a following visible character, so the result is trimmed
 * and collapsed; a code point that doesn't fit ends the field. */
static void clean_into(char *dst, size_t max, const char *src, size_t len)
{
    const unsigned char *s = (const unsigned char *)src;
    size_t i = 0, o = 0;
    int space = 0;
    if (max == 0)
        return;
    while (i < len) {
        size_t k = utf8_seq(s + i, len - i);
        const char *put;
        if (k == 0) {                                   /* invalid byte */
            put = "?";
            k = 1;
            i += 1;
        } else if ((k == 1 && (s[i] <= ' ' || s[i] == 0x7f)) ||
                   (k == 2 && s[i] == 0xc2 && s[i + 1] <= 0xa0)) { /* C1 controls, U+00A0 */
            space = 1;
            i += k;
            continue;
        } else {
            put = src + i;
            i += k;
        }
        if (space && o > 0) {
            if (o + 1 + k > max - 1)
                break;
            dst[o++] = ' ';
        }
        space = 0;
        if (o + k > max - 1)
            break;
        memmove(dst + o, put, k);
        o += k;
    }
    dst[o] = 0;
}

void fk_field_clean(char *s, size_t max)
{
    clean_into(s, max, s, strlen(s));
}

void fk_field_set(char *dst, size_t max, const char *src, size_t len)
{
    if (!src)
        len = 0;
    if (src == NULL || len == 0) {
        if (max)
            dst[0] = 0;
        return;
    }
    clean_into(dst, max, src, len);
}

static int has_sep(const char *s)
{
    return strpbrk(s, "\t\r\n") != NULL;
}

int fk_result_format(const fk_result_t *r, char *out, size_t n)
{
    const char *f[8] = {r->source, r->title, r->author, r->lang, r->format, r->url, r->summary, r->id};
    for (int i = 0; i < 8; i++)
        if (has_sep(f[i]))
            return -1;
    int w = snprintf(out, n, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                     f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
    if (w < 0 || (size_t)w >= n) {
        if (n)
            out[0] = 0;
        return -1;
    }
    return 0;
}

int fk_result_parse(const char *line, fk_result_t *r)
{
    struct { char *p; size_t n; } f[8] = {
        {r->source, sizeof r->source}, {r->title, sizeof r->title}, {r->author, sizeof r->author},
        {r->lang, sizeof r->lang}, {r->format, sizeof r->format}, {r->url, sizeof r->url},
        {r->summary, sizeof r->summary}, {r->id, sizeof r->id}};
    size_t end = strcspn(line, "\r\n");
    const char *p = line;
    for (int i = 0; i < 8; i++) {
        const char *stop = memchr(p, '\t', (size_t)(line + end - p));
        size_t len;
        if (i < 7) {
            if (!stop)
                return -1;
            len = (size_t)(stop - p);
        } else {
            if (stop)
                return -1;                              /* a 9th field */
            len = (size_t)(line + end - p);
        }
        if (len >= f[i].n)
            return -1;
        memcpy(f[i].p, p, len);
        f[i].p[len] = 0;
        fk_field_clean(f[i].p, f[i].n);
        p += len + 1;
    }
    if (line[end] && line[end + strspn(line + end, "\r\n")])
        return -1;                                      /* more after the line end */
    return 0;
}

fk_line_t fk_line_kind(const char *line, char src[16], int *val)
{
    size_t end = strcspn(line, "\r\n");
    if (line[0] == '#') {
        fk_line_t k;
        const char *p;
        if (!strncmp(line, "#done\t", 6))
            k = FK_LINE_DONE;
        else if (!strncmp(line, "#fail\t", 6))
            k = FK_LINE_FAIL;
        else
            return FK_LINE_OTHER;
        p = line + 6;
        const char *tab = memchr(p, '\t', (size_t)(line + end - p));
        if (!tab || tab == p || tab - p >= 16)
            return FK_LINE_OTHER;
        const char *d = tab + 1;
        if (d == line + end || line + end - d > 9)
            return FK_LINE_OTHER;
        int v = 0;
        for (const char *q = d; q < line + end; q++) {
            if (*q < '0' || *q > '9')
                return FK_LINE_OTHER;
            v = v * 10 + (*q - '0');
        }
        memcpy(src, p, (size_t)(tab - p));
        src[tab - p] = 0;
        *val = v;
        return k;
    }
    int tabs = 0;
    for (size_t i = 0; i < end; i++)
        tabs += line[i] == '\t';
    return tabs == 7 ? FK_LINE_RESULT : FK_LINE_OTHER;
}

int fk_lang_wanted(const char *lang, const char (*codes)[3], int n)
{
    if (!lang || !lang[0])
        return 1;
    for (int i = 0; i < n; i++)
        if (!strcmp(lang, codes[i]))
            return 1;
    return 0;
}

int fk_format_rank(const char *format)
{
    static const char *const order[] = {"epub", "fb2", "pdf", "cbz", "xps"};
    for (int i = 0; i < 5; i++)
        if (format && !strcmp(format, order[i]))
            return i;
    return -1;
}
