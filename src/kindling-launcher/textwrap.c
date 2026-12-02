/* textwrap.c — sanitize and wrap text to a width (see textwrap.h). */
#include "textwrap.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

size_t kl_text_sanitize(char *s, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r')
            continue;
        if (c == '\t')
            c = ' ';
        else if ((c < 0x20 && c != '\n') || c == 0x7f)
            c = '?';
        s[o++] = (char)c;
    }
    return o;
}

static int push(kl_lines_t *l, size_t off, size_t len)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        kl_line_t *v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) {
            errno = ENOMEM;
            return -1;
        }
        l->v = v;
        l->cap = cap;
    }
    l->v[l->n].off = off;
    l->v[l->n].len = len;
    l->n++;
    return 0;
}

/* Next code-point boundary after i (i < end). */
static size_t cp_next(const char *s, size_t i, size_t end)
{
    i++;
    while (i < end && ((unsigned char)s[i] & 0xc0) == 0x80)
        i++;
    return i;
}

static int wrap_para(const char *s, size_t ps, size_t pe, int max_w, kl_width_fn w, void *ctx,
                     kl_lines_t *out)
{
    if (ps == pe)
        return push(out, ps, 0);
    size_t pos = ps;
    while (pos < pe) {
        size_t start = pos, j = start, end, k;
        for (;;) {
            k = j;
            while (k < pe && s[k] == ' ')
                k++;
            if (k >= pe) { /* only spaces left */
                end = j;
                break;
            }
            size_t we = k;
            while (we < pe && s[we] != ' ')
                we++;
            if (w(ctx, s + start, we - start) <= max_w) {
                j = we;
                if (we >= pe) {
                    end = pe;
                    break;
                }
                continue;
            }
            if (j > start) { /* break before this word */
                end = j;
                break;
            }
            /* the first word alone is too wide: cut it */
            size_t c = cp_next(s, start, we);
            for (;;) {
                if (c >= we)
                    break;
                size_t nc = cp_next(s, c, we);
                if (w(ctx, s + start, nc - start) > max_w)
                    break;
                c = nc;
            }
            end = c;
            break;
        }
        if (push(out, start, end - start) < 0)
            return -1;
        pos = end;
        while (pos < pe && s[pos] == ' ')
            pos++;
    }
    return 0;
}

int kl_wrap_text(const char *s, size_t len, int max_w, kl_width_fn w, void *ctx, kl_lines_t *out)
{
    size_t p = 0;
    while (p < len) {
        const char *nl = memchr(s + p, '\n', len - p);
        size_t e = nl ? (size_t)(nl - s) : len;
        if (wrap_para(s, p, e, max_w, w, ctx, out) < 0)
            return -1;
        p = e + 1;
    }
    return 0;
}

void kl_lines_free(kl_lines_t *l)
{
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}
