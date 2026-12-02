/* kindling-fetch HTTP layer, file backend (host tests only; never the network).
 *
 * $KINDLING_FETCH_URLMAP names a file of lines
 *     URL<TAB>BODY_PATH[<TAB>STATUS[<TAB>DELAY_MS]]
 * ('#' comments and blank lines ignored; a relative BODY_PATH is taken from
 * the map file's directory). STATUS: empty = 200, an HTTP code, or
 *     net      no network (FK_E_NET)
 *     tls      certificate expired / not yet valid: the clock (FK_E_TLS)
 *     cert     certificate not trusted (FK_E_CERT)
 *     timeout  FK_E_TIMEOUT
 *     drop     the body is cut after half its bytes, then FK_E_NET
 * An unknown URL (or no map) is FK_E_NET. DELAY_MS counts against the time
 * limit: fk_http_many treats its requests as parallel (each delay is compared
 * with total_ms, nothing sleeps); fk_http_download really sleeps it, after
 * writing the first half of the body, so a test can kill a download midway.
 * Every requested URL is appended to $KINDLING_FETCH_LOG (if set) as
 * "URL<TAB>User-Agent", what the libcurl backend would send. */
#define _GNU_SOURCE
#include "net.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char path[4096];
    int status;   /* HTTP code, or one of the ST_* below */
    long delay;
} entry_t;

enum { ST_NET = -1, ST_TLS = -2, ST_TIMEOUT = -3, ST_DROP = -4, ST_CERT = -5 };

static void log_url(const char *url)
{
    const char *log = getenv("KINDLING_FETCH_LOG");
    if (!log || !*log)
        return;
    FILE *f = fopen(log, "a");
    if (!f)
        return;
    fprintf(f, "%s\t%s\n", url, fk_user_agent());
    fclose(f);
}

/* 0 found (e filled), -1 not in the map. */
static int lookup(const char *url, entry_t *e)
{
    const char *map = getenv("KINDLING_FETCH_URLMAP");
    if (!map || !*map)
        return -1;
    FILE *f = fopen(map, "r");
    if (!f)
        return -1;
    char *line = NULL;
    size_t cap = 0;
    int found = -1;
    while (found < 0 && getline(&line, &cap, f) >= 0) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !line[0])
            continue;
        char *f1 = line, *f2 = strchr(f1, '\t');
        if (!f2)
            continue;
        *f2++ = 0;
        if (strcmp(f1, url))
            continue;
        char *f3 = strchr(f2, '\t'), *f4 = NULL;
        if (f3) {
            *f3++ = 0;
            f4 = strchr(f3, '\t');
            if (f4)
                *f4++ = 0;
        }
        if (f2[0] == '/') {
            snprintf(e->path, sizeof e->path, "%s", f2);
        } else {
            const char *slash = strrchr(map, '/');
            int dl = slash ? (int)(slash - map) : 1;
            snprintf(e->path, sizeof e->path, "%.*s/%s", dl, slash ? map : ".", f2);
        }
        e->status = 200;
        if (f3 && *f3) {
            if (!strcmp(f3, "net"))
                e->status = ST_NET;
            else if (!strcmp(f3, "tls"))
                e->status = ST_TLS;
            else if (!strcmp(f3, "cert"))
                e->status = ST_CERT;
            else if (!strcmp(f3, "timeout"))
                e->status = ST_TIMEOUT;
            else if (!strcmp(f3, "drop"))
                e->status = ST_DROP;
            else
                e->status = atoi(f3);
        }
        e->delay = f4 && *f4 ? atol(f4) : 0;
        found = 0;
    }
    free(line);
    fclose(f);
    return found;
}

/* The body file, malloc'd and NUL-terminated. 0 / -1. */
static int slurp(const char *path, char **out, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    size_t cap = 4096, n = 0;
    char *b = malloc(cap);
    while (b) {
        if (n + 1 >= cap) {
            char *nb = realloc(b, cap * 2);
            if (!nb) {
                free(b);
                b = NULL;
                break;
            }
            b = nb;
            cap *= 2;
        }
        size_t r = fread(b + n, 1, cap - n - 1, f);
        if (r == 0)
            break;
        n += r;
    }
    int bad = !b || ferror(f);
    fclose(f);
    if (bad) {
        free(b);
        return -1;
    }
    b[n] = 0;
    *out = b;
    *len = n;
    return 0;
}

static int status_err(int status)
{
    switch (status) {
    case ST_NET:
    case ST_DROP:
        return FK_E_NET;
    case ST_TLS:
        return FK_E_TLS;
    case ST_CERT:
        return FK_E_CERT;
    case ST_TIMEOUT:
        return FK_E_TIMEOUT;
    default:
        return status >= 200 && status < 300 ? FK_OK : FK_E_SERVER;
    }
}

void fk_http_many(fk_req_t *r, int n, long total_ms)
{
    for (int i = 0; i < n; i++) {
        entry_t e;
        r[i].body = NULL;
        r[i].len = 0;
        r[i].http = 0;
        log_url(r[i].url);
        if (lookup(r[i].url, &e) < 0) {
            r[i].err = FK_E_NET;
            continue;
        }
        if (e.delay > total_ms) {
            r[i].err = FK_E_TIMEOUT;
            continue;
        }
        r[i].err = status_err(e.status);
        if (e.status > 0)
            r[i].http = e.status;
        if (r[i].err != FK_OK)
            continue;
        char *b;
        size_t len;
        if (slurp(e.path, &b, &len) < 0) {
            r[i].err = FK_E_NET;
            continue;
        }
        if (len > r[i].max) {
            free(b);
            r[i].err = FK_E_TOOBIG;
            continue;
        }
        r[i].body = b;
        r[i].len = len;
    }
}

static int write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static void sleep_ms(long ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
        ;
}

int fk_http_download(const char *url, int fd)
{
    entry_t e;
    log_url(url);
    if (lookup(url, &e) < 0)
        return FK_E_NET;
    int err = status_err(e.status);
    if (err != FK_OK && e.status != ST_DROP)
        return e.delay > FK_GET_MS ? FK_E_TIMEOUT : err;
    char *b;
    size_t len;
    if (slurp(e.path, &b, &len) < 0)
        return FK_E_NET;
    if (len > FK_FILE_MAX) {
        free(b);
        return FK_E_TOOBIG;
    }
    size_t half = len / 2;
    int rc = FK_OK;
    if (write_all(fd, b, half) < 0)
        rc = FK_E_DISK;
    else if (e.delay > FK_GET_MS)
        rc = FK_E_TIMEOUT;
    else {
        sleep_ms(e.delay);
        if (e.status == ST_DROP)
            rc = FK_E_NET;
        else if (write_all(fd, b + half, len - half) < 0)
            rc = FK_E_DISK;
    }
    free(b);
    return rc;
}

void fk_req_free(fk_req_t *r, int n)
{
    for (int i = 0; i < n; i++) {
        free(r[i].body);
        r[i].body = NULL;
        r[i].len = 0;
    }
}
