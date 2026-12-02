/* gbstore.c — see gbstore.h. */
#define _GNU_SOURCE
#include "gbstore.h"
#include "srctab.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- download records ----------------------------------------------------- */

void gb_records_free(gb_records_t *r)
{
    free(r->v);
    r->v = NULL;
    r->n = r->cap = 0;
}

/* relpath stays under the root: not absolute, no ".." part, not empty. */
static int relpath_ok(const char *p)
{
    if (!*p || *p == '/')
        return 0;
    for (const char *s = p; *s;) {
        size_t len = strcspn(s, "/");
        if (len == 2 && s[0] == '.' && s[1] == '.')
            return 0;
        s += len;
        if (*s == '/')
            s++;
    }
    return 1;
}

int gb_records_add(gb_records_t *r, const char *source, const char *id, const char *relpath)
{
    if (!relpath_ok(relpath)) {
        errno = EINVAL;
        return -1;
    }
    if (r->n == r->cap) {
        int nc = r->cap ? r->cap * 2 : 16;
        gb_record_t *v = realloc(r->v, (size_t)nc * sizeof *v);
        if (!v)
            return -1;
        r->v = v;
        r->cap = nc;
    }
    gb_record_t *e = &r->v[r->n];
    if (kl_strlcpy(e->source, source, sizeof e->source) || kl_strlcpy(e->id, id, sizeof e->id) ||
        kl_strlcpy(e->relpath, relpath, sizeof e->relpath)) {
        errno = EINVAL; /* too long: never matches a result anyway */
        return -1;
    }
    r->n++;
    return 0;
}

int gb_records_load(const char *path, gb_records_t *out)
{
    out->n = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int rc = 0;
    while ((len = getline(&line, &cap, f)) >= 0) {
        kl_rstrip(line);
        char *fld[5];
        int nf = 0;
        char *s = line;
        for (;;) {
            if (nf < 5)
                fld[nf] = s;
            nf++;
            char *t = strchr(s, '\t');
            if (!t)
                break;
            *t = '\0';
            s = t + 1;
        }
        if (nf != 4)
            continue;
        errno = 0;
        if (gb_records_add(out, fld[0], fld[1], fld[3]) < 0 && errno == ENOMEM) {
            rc = -1;
            break;
        }
    }
    if (ferror(f))
        rc = -1;
    free(line);
    fclose(f);
    if (rc < 0)
        out->n = 0;
    return rc;
}

/* Copy s into d (n bytes) with control bytes (tab, CR, LF...) as spaces. */
static void clean_into(char *d, size_t n, const char *s)
{
    kl_strlcpy(d, s ? s : "", n);
    kl_field_clean(d);
}

int gb_record_append(const char *path, const char *source, const char *id, const char *url,
                     const char *relpath)
{
    char s[16], i[128], u[FK_URL_MAX], p[PATH_MAX];
    clean_into(s, sizeof s, source);
    clean_into(i, sizeof i, id);
    clean_into(u, sizeof u, url);
    clean_into(p, sizeof p, relpath);
    size_t need = strlen(s) + strlen(i) + strlen(u) + strlen(p) + 5;
    char *line = malloc(need);
    if (!line)
        return -1;
    int len = snprintf(line, need, "%s\t%s\t%s\t%s\n", s, i, u, p);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    int rc = -1;
    if (fd >= 0) {
        rc = write(fd, line, (size_t)len) == len ? 0 : -1;
        if (close(fd) != 0)
            rc = -1;
    }
    free(line);
    return rc;
}

const char *gb_on_shelf(const gb_records_t *r, const char *root, const char *source, const char *id,
                        char *buf, size_t n)
{
    for (int k = r->n - 1; k >= 0; k--) {
        const gb_record_t *e = &r->v[k];
        if (strcmp(e->source, source) || strcmp(e->id, id))
            continue;
        struct stat st;
        if (kl_snprintf(buf, n, "%s/%s", root, e->relpath) == 0 && lstat(buf, &st) == 0 &&
            S_ISREG(st.st_mode))
            return buf;
    }
    return NULL;
}

/* ---- editions ------------------------------------------------------------- */

/* Lower case (ASCII), ASCII punctuation -> ' ' (bytes >= 0x80 kept), spaces
 * collapsed, trimmed; at most len bytes of in. */
static void norm_words(const char *in, size_t len, char *out, size_t n)
{
    size_t o = 0;
    int space = 1; /* drop leading spaces */
    for (size_t k = 0; k < len && in[k] && o + 1 < n; k++) {
        unsigned char c = (unsigned char)in[k];
        if (c >= 0x80 || isalnum(c)) {
            out[o++] = (char)(c < 0x80 ? tolower(c) : c);
            space = 0;
        } else if (!space) {
            out[o++] = ' ';
            space = 1;
        }
    }
    while (o > 0 && out[o - 1] == ' ')
        o--;
    /* never end inside a UTF-8 sequence cut by n */
    if (o > 0 && o + 1 >= n) {
        size_t b = o;
        while (b > 0 && ((unsigned char)out[b - 1] & 0xC0) == 0x80)
            b--;
        if (b > 0 && ((unsigned char)out[b - 1] & 0x80)) {
            unsigned char lead = (unsigned char)out[b - 1];
            size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
            if (o - (b - 1) < want)
                o = b - 1;
        }
    }
    if (n)
        out[o] = '\0';
}

void gb_norm_title(const char *in, char *out, size_t n)
{
    if (!n)
        return;
    norm_words(in ? in : "", (size_t)-1, out, n);
    static const char *const art[] = {"the ", "a ", "an "};
    for (size_t k = 0; k < KL_ARRAY_LEN(art); k++) {
        size_t l = strlen(art[k]);
        if (!strncmp(out, art[k], l)) {
            memmove(out, out + l, strlen(out + l) + 1);
            break;
        }
    }
}

void gb_norm_author(const char *in, char *out, size_t n)
{
    if (!n)
        return;
    if (!in)
        in = "";
    const char *comma = strchr(in, ',');
    if (!comma) {
        norm_words(in, (size_t)-1, out, n);
        return;
    }
    /* "Last, First[, dates]" -> "First Last" */
    const char *first = comma + 1;
    size_t flen = strcspn(first, ",");
    char a[256], b[256], j[520];
    norm_words(first, flen, a, sizeof a);
    norm_words(in, (size_t)(comma - in), b, sizeof b);
    snprintf(j, sizeof j, "%s %s", a, b);
    norm_words(j, (size_t)-1, out, n);
}

int gb_have_edition(const kl_booklist_t *l, const char *title, const char *author)
{
    if (!l || !title || !author)
        return 0;
    char t[256], a[256], bt[256], ba[256];
    gb_norm_title(title, t, sizeof t);
    gb_norm_author(author, a, sizeof a);
    if (!*t || !*a)
        return 0;
    for (int i = 0; i < l->n; i++) {
        const kl_book_t *b = &l->v[i];
        if (!b->title || !b->author)
            continue;
        gb_norm_author(b->author, ba, sizeof ba);
        if (strcmp(a, ba))
            continue;
        gb_norm_title(b->title, bt, sizeof bt);
        if (!strcmp(t, bt))
            return 1;
    }
    return 0;
}

/* ---- network state, sentences -------------------------------------------- */

gb_net_t gb_net_state(int has_route, int airplane, int wpa_answers)
{
    if (has_route)
        return GB_NET_OK;
    if (airplane)
        return GB_NET_AIRPLANE;
    if (!wpa_answers)
        return GB_NET_WIFI_OFF;
    return GB_NET_NOT_CONNECTED;
}

const char *gb_net_name(gb_net_t s)
{
    switch (s) {
    case GB_NET_OK: return "ok";
    case GB_NET_AIRPLANE: return "airplane";
    case GB_NET_WIFI_OFF: return "wifi-off";
    case GB_NET_NOT_CONNECTED: return "not-connected";
    }
    return "?";
}

const char *gb_error_text(int code)
{
    switch (code) {
    case FK_E_NET:
        return "Couldn't reach the server. Check the network.";
    case FK_E_TLS:
        return "Couldn't check the server's certificate. This usually means the clock is "
               "wrong: check the time in Settings \xe2\x86\x92 Device.";
    case FK_E_SERVER:
    case FK_E_PARSE:
        return "The server answered with an error. Try again later.";
    case FK_E_NOTBOOK:
        return "That file isn't a book the reader can open, so it wasn't kept.";
    case FK_E_DISK:
        return "The library isn't available or is full, so the book couldn't be saved.";
    case FK_E_TIMEOUT:
        return "The server took too long. Try again.";
    case FK_E_TOOBIG:
        return "That file is too big (over 100 MB).";
    case FK_E_CERT:
        return "This site's certificate isn't trusted by the Kindle. Try another source.";
    }
    static char buf[64];
    snprintf(buf, sizeof buf, "Something went wrong (code %d).", code);
    return buf;
}

#define DOT " \xc2\xb7 "

void gb_row_meta(const fk_result_t *r, char *out, size_t n)
{
    if (!n)
        return;
    out[0] = '\0';
    size_t o = 0;
#define ADD(s)                                                                     \
    do {                                                                           \
        if (o < n) {                                                               \
            int w_ = snprintf(out + o, n - o, "%s%s", o ? DOT : "", (s));          \
            o = w_ < 0 ? n : o + (size_t)w_;                                       \
        }                                                                          \
    } while (0)
    if (r->author[0])
        ADD(r->author);
    if (r->lang[0]) {
        char tag[4] = {0};
        for (int k = 0; k < 3 && r->lang[k]; k++)
            tag[k] = (char)toupper((unsigned char)r->lang[k]);
        ADD(tag);
    }
    int si = fk_source_index(r->source);
    ADD(si >= 0 ? fk_sources[si].label : r->source);
    if (!strcmp(r->source, "wikipedia")) {
        ADD("Article");
    } else if (r->format[0] && strcmp(r->format, "epub")) {
        char f[8] = {0};
        for (int k = 0; k < 7 && r->format[k]; k++)
            f[k] = (char)toupper((unsigned char)r->format[k]);
        ADD(f);
    }
#undef ADD
}

void gb_details_text(const fk_result_t *r, int failed, char *out, size_t n)
{
    if (!n)
        return;
    gb_row_meta(r, out, n);
    size_t o = strlen(out);
    if (failed && o < n)
        o += (size_t)snprintf(out + o, n - o, "\n\nDownload failed: %s", gb_error_text(failed));
    if (r->summary[0] && o < n)
        snprintf(out + o, n - o, "\n\n%s", r->summary);
}
