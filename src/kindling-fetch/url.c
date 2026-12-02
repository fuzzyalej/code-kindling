/* kindling-fetch URL helpers (see url.h) and the User-Agent (fetch.h). */
#include "url.h"
#include "fetch.h"

#include <string.h>

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
#endif

const char *fk_user_agent(void)
{
    return "CodeKindling/" KINDLING_VERSION " (+" FK_PROJECT_URL ")";
}

static int unreserved(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

int fk_url_encode(const char *s, char *out, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    if (n == 0)
        return -1;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (unreserved(*p)) {
            if (o + 1 >= n)
                goto full;
            out[o++] = (char)*p;
        } else {
            if (o + 3 >= n)
                goto full;
            out[o++] = '%';
            out[o++] = hex[*p >> 4];
            out[o++] = hex[*p & 15];
        }
    }
    out[o] = 0;
    return 0;
full:
    out[0] = 0;
    return -1;
}

int fk_url_host(const char *url, char *out, size_t n)
{
    const char *p = strstr(url, "://");
    if (!p || p == url || n == 0)
        return -1;
    p += 3;
    size_t alen = strcspn(p, "/?#");
    const char *at = NULL;
    for (const char *q = p; q < p + alen; q++)
        if (*q == '@')
            at = q;
    if (at) {
        alen -= (size_t)(at + 1 - p);
        p = at + 1;
    }
    size_t hlen;
    if (*p == '[') {                                /* IPv6 literal */
        const char *e = memchr(p, ']', alen);
        if (!e)
            return -1;
        hlen = (size_t)(e + 1 - p);
    } else {
        const char *c = memchr(p, ':', alen);
        hlen = c ? (size_t)(c - p) : alen;
    }
    if (hlen == 0 || hlen >= n)
        return -1;
    memcpy(out, p, hlen);
    out[hlen] = 0;
    return 0;
}

int fk_url_title(const char *title, char *out, size_t n)
{
    char t[FK_URL_MAX];
    size_t len = strlen(title);
    if (len >= sizeof t)
        return -1;
    for (size_t i = 0; i <= len; i++)
        t[i] = title[i] == ' ' ? '_' : title[i];
    return fk_url_encode(t, out, n);
}
