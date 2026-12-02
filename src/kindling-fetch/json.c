/* kindling-fetch: bounded JSON accessors over jsmn (see json.h). The parser
 * itself is compiled here only (JSMN_STATIC), in strict mode with parent links. */
#define FK_JSON_IMPL
#define JSMN_STATIC
#include "json.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

int fk_json_parse(fk_json_t *j, const char *js, size_t len, jsmntok_t *toks, int ntoks)
{
    jsmn_parser p;
    j->js = js;
    j->t = toks;
    j->n = 0;
    if (!js || !toks || ntoks <= 0 || len == 0 || len >= INT_MAX)
        return -1;
    if (ntoks > FK_JSON_TOKENS)
        ntoks = FK_JSON_TOKENS;
    jsmn_init(&p);
    int n = jsmn_parse(&p, js, len, toks, (unsigned)ntoks);
    if (n <= 0)
        return -1;
    /* Nesting: count the objects/arrays on each token's parent chain (keys sit
     * between an object and its values, so they don't count). Parents always
     * come before their children, so each walk is short or fails fast. */
    for (int i = 0; i < n; i++) {
        int depth = 0;
        for (int k = i; k >= 0; k = toks[k].parent) {
            if (toks[k].parent >= k)       /* never: parents precede children */
                return -1;
            if (toks[k].type == JSMN_OBJECT || toks[k].type == JSMN_ARRAY)
                if (++depth > FK_JSON_DEPTH)
                    return -1;
        }
    }
    j->n = n;
    return 0;
}

int fk_json_is(const fk_json_t *j, int tok, jsmntype_t type)
{
    return tok >= 0 && tok < j->n && j->t[tok].type == type;
}

int fk_json_next(const fk_json_t *j, int tok)
{
    if (tok < 0 || tok >= j->n)
        return -1;
    int end = j->t[tok].end, i = tok + 1;
    while (i < j->n && j->t[i].start < end)
        i++;
    return i;
}

int fk_json_get(const fk_json_t *j, int obj, const char *key)
{
    if (!fk_json_is(j, obj, JSMN_OBJECT))
        return -1;
    size_t klen = strlen(key);
    int i = obj + 1;
    for (int k = 0; k < j->t[obj].size && i >= 0 && i + 1 < j->n; k++) {
        const jsmntok_t *t = &j->t[i];
        if (t->type == JSMN_STRING && (size_t)(t->end - t->start) == klen &&
            !memcmp(j->js + t->start, key, klen))
            return i + 1;
        i = fk_json_next(j, i + 1);         /* past the value */
    }
    return -1;
}

int fk_json_at(const fk_json_t *j, int arr, int idx)
{
    if (!fk_json_is(j, arr, JSMN_ARRAY) || idx < 0 || idx >= j->t[arr].size)
        return -1;
    int i = arr + 1;
    for (int k = 0; k < idx && i >= 0; k++)
        i = fk_json_next(j, i);
    return i >= 0 && i < j->n ? i : -1;
}

int fk_json_path(const fk_json_t *j, int obj, const char *dotted)
{
    char key[64];
    const char *p = dotted;
    int tok = obj;
    for (;;) {
        size_t l = strcspn(p, ".");
        if (l == 0 || l >= sizeof key)
            return -1;
        memcpy(key, p, l);
        key[l] = 0;
        tok = fk_json_get(j, tok, key);
        if (tok < 0)
            return -1;
        if (!p[l])
            return tok;
        p += l + 1;
    }
}

static int hex4(const char *s, const char *e, unsigned *v)
{
    unsigned x = 0;
    if (e - s < 4)
        return -1;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        x <<= 4;
        if (c >= '0' && c <= '9')
            x |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            x |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            x |= (unsigned)(c - 'A' + 10);
        else
            return -1;
    }
    *v = x;
    return 0;
}

/* Append b[0..l) to out if it fits whole; -1 (out full) otherwise. */
static int put(char *out, size_t n, size_t *o, const char *b, size_t l)
{
    if (*o + l >= n)
        return -1;
    memcpy(out + *o, b, l);
    *o += l;
    out[*o] = 0;
    return 0;
}

static size_t utf8(unsigned cp, char *b)
{
    if (cp < 0x80) {
        b[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        b[0] = (char)(0xc0 | cp >> 6);
        b[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        b[0] = (char)(0xe0 | cp >> 12);
        b[1] = (char)(0x80 | (cp >> 6 & 0x3f));
        b[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    b[0] = (char)(0xf0 | cp >> 18);
    b[1] = (char)(0x80 | (cp >> 12 & 0x3f));
    b[2] = (char)(0x80 | (cp >> 6 & 0x3f));
    b[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

int fk_json_str(const fk_json_t *j, int tok, char *out, size_t n)
{
    if (n == 0)
        return -1;
    out[0] = 0;
    if (tok < 0 || tok >= j->n)
        return -1;
    const jsmntok_t *t = &j->t[tok];
    if (t->type != JSMN_STRING && t->type != JSMN_PRIMITIVE)
        return -1;
    const char *s = j->js + t->start, *e = j->js + t->end;
    size_t o = 0;
    if (t->type == JSMN_PRIMITIVE)
        return put(out, n, &o, s, (size_t)(e - s));
    while (s < e) {
        char b[4];
        size_t l;
        if (*s != '\\') {
            /* copy a whole UTF-8 sequence at once, so a cut never splits one */
            l = 1;
            while (s + l < e && ((unsigned char)s[l] & 0xc0) == 0x80 && l < 4)
                l++;
            if (put(out, n, &o, s, l) < 0)
                return -1;
            s += l;
            continue;
        }
        if (++s >= e)
            return -1;
        char c = *s++;
        switch (c) {
        case '"': case '\\': case '/': b[0] = c; l = 1; break;
        case 'b': b[0] = '\b'; l = 1; break;
        case 'f': b[0] = '\f'; l = 1; break;
        case 'n': b[0] = '\n'; l = 1; break;
        case 'r': b[0] = '\r'; l = 1; break;
        case 't': b[0] = '\t'; l = 1; break;
        case 'u': {
            unsigned cp, lo;
            if (hex4(s, e, &cp) < 0)
                return -1;
            s += 4;
            if (cp >= 0xd800 && cp < 0xdc00) {
                if (e - s >= 6 && s[0] == '\\' && s[1] == 'u' && hex4(s + 2, e, &lo) == 0 &&
                    lo >= 0xdc00 && lo < 0xe000) {
                    s += 6;
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                } else {
                    cp = '?';                       /* lone high surrogate */
                }
            } else if ((cp >= 0xdc00 && cp < 0xe000) || cp == 0) {
                cp = '?';                           /* lone low surrogate, NUL */
            }
            l = utf8(cp, b);
            break;
        }
        default:
            return -1;
        }
        if (put(out, n, &o, b, l) < 0)
            return -1;
    }
    return 0;
}

/* See json.h. */
void fk_json_detag(char *s)
{
    char *o = s;
    for (const char *p = s; *p; p++) {
        if (*p == '<') {
            const char *e = strchr(p, '>');
            if (!e)
                break;
            p = e;
            continue;
        }
        *o++ = *p;
    }
    *o = 0;
    static const struct { const char *ent; char c; } named[] = {
        {"&quot;", '"'}, {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&apos;", '\''}};
    o = s;
    for (const char *p = s; *p;) {
        if (*p == '&') {
            size_t i, k = 0;
            for (i = 0; i < sizeof named / sizeof named[0]; i++)
                if (!strncmp(p, named[i].ent, (k = strlen(named[i].ent))))
                    break;
            if (i < sizeof named / sizeof named[0]) {
                *o++ = named[i].c;
                p += k;
                continue;
            }
            if (p[1] == '#') {
                int hex = p[2] == 'x' || p[2] == 'X';
                char *end;
                long v = strtol(p + 2 + hex, &end, hex ? 16 : 10);
                if (end != p + 2 + hex && *end == ';' && end - p <= 10) {
                    *o++ = v > 0 && v < 128 ? (char)v : '?';
                    p = end + 1;
                    continue;
                }
            }
        }
        *o++ = *p++;
    }
    *o = 0;
}
