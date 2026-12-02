/* kindling-fetch HTTP layer over libcurl (the device). HTTPS only, redirects
 * only to HTTPS, certificate and host name verification always on against
 * $KINDLING_CA_BUNDLE (default /etc/ssl/certs/ca-certificates.crt): nothing
 * in this file, the CLI or the environment turns verification off.
 * No cookies, no Referer, no headers besides the User-Agent (and
 * Accept-Encoding when libcurl has gzip built in).
 *
 * A TLS failure is FK_E_TLS (a certificate expired or not yet valid: most
 * likely the clock) or FK_E_CERT (anything else, e.g. a root not in the
 * bundle). libcurl 8.12's mbedTLS backend never fills CURLINFO_SSL_VERIFYRESULT,
 * so a CURLOPT_SSL_CTX_FUNCTION callback puts verify_rec() in front of
 * libcurl's own mbedTLS verify callback: it calls libcurl's, then ORs the
 * flags into the transfer's state. It never changes the flags or the result,
 * so verification is exactly libcurl's.
 *
 * Under -DFK_CURL_CODE_ONLY (tests/fetch, when the libcurl headers exist)
 * this file compiles to fk_curl_code() alone, without needing -lcurl. */
#define _GNU_SOURCE
#include "net.h"

#include <curl/curl.h>

int fk_curl_code(int curl_code, long http, unsigned long verify_flags)
{
    int tls = verify_flags & (FK_X509_EXPIRED | FK_X509_FUTURE) ? FK_E_TLS : FK_E_CERT;
    switch ((CURLcode)curl_code) {
    case CURLE_OK:
        return http >= 200 && http < 300 ? FK_OK : FK_E_SERVER;
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
    case CURLE_COULDNT_CONNECT:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR:
    case CURLE_PARTIAL_FILE:
    case CURLE_GOT_NOTHING:
        return FK_E_NET;
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CIPHER:
    case CURLE_SSL_ENGINE_NOTFOUND:
    case CURLE_SSL_ENGINE_SETFAILED:
    case CURLE_SSL_ENGINE_INITFAILED:
    case CURLE_SSL_ISSUER_ERROR:
    case CURLE_SSL_CRL_BADFILE:
    case CURLE_SSL_SHUTDOWN_FAILED:
    case CURLE_SSL_PINNEDPUBKEYNOTMATCH:
    case CURLE_SSL_INVALIDCERTSTATUS:
        return tls;
    case CURLE_OPERATION_TIMEDOUT:
        return FK_E_TIMEOUT;
    case CURLE_WRITE_ERROR:
    case CURLE_FILESIZE_EXCEEDED:
        return FK_E_TOOBIG;
    default:
        return FK_E_SERVER;
    }
}

#ifndef FK_CURL_CODE_ONLY

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509.h>

#if MBEDTLS_VERSION_NUMBER >= 0x03000000
#error "verify_rec() reads mbedtls_ssl_config.f_vrfy/p_vrfy: mbedTLS 2.x only"
#endif
_Static_assert(FK_X509_EXPIRED == MBEDTLS_X509_BADCERT_EXPIRED, "FK_X509_EXPIRED");
_Static_assert(FK_X509_FUTURE == MBEDTLS_X509_BADCERT_FUTURE, "FK_X509_FUTURE");

#define CA_DEFAULT "/etc/ssl/certs/ca-certificates.crt"

/* ---- the mbedTLS verify flags of a transfer (see the top of the file) ---- */

typedef int (*vrfy_fn)(void *, mbedtls_x509_crt *, int, uint32_t *);

typedef struct {
    vrfy_fn f;      /* libcurl's verify callback of the current connection */
    void *p;
    uint32_t flags; /* every flag any certificate of any handshake had */
} vrec_t;

static int verify_rec(void *ud, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    vrec_t *v = ud;
    int r = v->f ? v->f(v->p, crt, depth, flags) : 0;
    v->flags |= *flags;
    return r;
}

/* CURLOPT_SSL_CTX_FUNCTION: libcurl has set up the connection's
 * mbedtls_ssl_config (CA, VERIFY_REQUIRED, its verify callback); put
 * verify_rec in front of that callback. */
static CURLcode ssl_ctx_cb(CURL *h, void *ctx, void *ud)
{
    (void)h;
    mbedtls_ssl_config *c = ctx;
    vrec_t *v = ud;
    v->f = c->f_vrfy;
    v->p = c->p_vrfy;
    /* = mbedtls_ssl_conf_verify(c, verify_rec, v), without linking libmbedtls */
    c->f_vrfy = verify_rec;
    c->p_vrfy = v;
    return CURLE_OK;
}

/* Only when libcurl's TLS backend is mbedTLS (ctx is an mbedtls_ssl_config
 * then); otherwise nothing is recorded and every TLS failure is FK_E_CERT. */
static void record_verify(CURL *h, vrec_t *v)
{
    const curl_version_info_data *vi = curl_version_info(CURLVERSION_NOW);
    if (!vi || !vi->ssl_version || strncmp(vi->ssl_version, "mbedTLS", 7))
        return;
    if (curl_easy_setopt(h, CURLOPT_SSL_CTX_DATA, v) == CURLE_OK)
        curl_easy_setopt(h, CURLOPT_SSL_CTX_FUNCTION, ssl_ctx_cb);
}

static int global_ok;

static int global_init(void)
{
    if (!global_ok && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK)
        global_ok = 1;
    return global_ok ? 0 : -1;
}

/* The options every request gets. 0 / -1 (an option this libcurl refuses:
 * the request is not made, so verification can never be silently missing). */
static int common_opts(CURL *h, const char *url, long timeout_ms)
{
    const char *ca = getenv("KINDLING_CA_BUNDLE");
    if (!ca || !*ca)
        ca = CA_DEFAULT;
    if (curl_easy_setopt(h, CURLOPT_URL, url) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "https") != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "https") != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_CAINFO, ca) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_USERAGENT, fk_user_agent()) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)FK_CONNECT_MS) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, timeout_ms) != CURLE_OK ||
        curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L) != CURLE_OK)
        return -1;
    /* gzip/deflate only if this libcurl has zlib; not an error otherwise */
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
    return 0;
}

/* ---- fk_http_many: one multi handle, one easy handle per request ---- */

typedef struct {
    fk_req_t *r;
    size_t cap;
    int toobig;
    vrec_t v;
} body_t;

static size_t body_write(char *p, size_t sz, size_t nm, void *ud)
{
    body_t *b = ud;
    size_t n = sz * nm;
    if (n > b->r->max || b->r->len > b->r->max - n) {
        b->toobig = 1;
        return 0; /* CURLE_WRITE_ERROR */
    }
    if (b->r->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 16384;
        while (cap < b->r->len + n + 1)
            cap *= 2;
        char *nb = realloc(b->r->body, cap);
        if (!nb)
            return 0;
        b->r->body = nb;
        b->cap = cap;
    }
    memcpy(b->r->body + b->r->len, p, n);
    b->r->len += n;
    b->r->body[b->r->len] = 0;
    return n;
}

void fk_http_many(fk_req_t *r, int n, long total_ms)
{
    for (int i = 0; i < n; i++) {
        r[i].body = NULL;
        r[i].len = 0;
        r[i].http = 0;
        r[i].err = FK_E_NET;
    }
    if (n <= 0 || global_init() < 0)
        return;
    CURLM *m = curl_multi_init();
    CURL **h = calloc((size_t)n, sizeof *h);
    body_t *b = calloc((size_t)n, sizeof *b);
    if (!m || !h || !b)
        goto out;
    for (int i = 0; i < n; i++) {
        b[i].r = &r[i];
        h[i] = curl_easy_init();
        if (h[i])
            record_verify(h[i], &b[i].v);
        if (!h[i] || common_opts(h[i], r[i].url, total_ms) < 0 ||
            curl_easy_setopt(h[i], CURLOPT_WRITEFUNCTION, body_write) != CURLE_OK ||
            curl_easy_setopt(h[i], CURLOPT_WRITEDATA, &b[i]) != CURLE_OK ||
            curl_easy_setopt(h[i], CURLOPT_PRIVATE, (char *)&b[i]) != CURLE_OK ||
            curl_multi_add_handle(m, h[i]) != CURLM_OK) {
            if (h[i])
                curl_easy_cleanup(h[i]);
            h[i] = NULL;
            r[i].err = FK_E_NET;
        }
    }
    int running = 1;
    while (running) {
        if (curl_multi_perform(m, &running) != CURLM_OK)
            break;
        if (running && curl_multi_poll(m, NULL, 0, 1000, NULL) != CURLM_OK)
            break;
    }
    /* Every handle that finished; anything still unfinished stays FK_E_NET
     * (cannot happen past CURLOPT_TIMEOUT_MS). */
    CURLMsg *msg;
    int left;
    while ((msg = curl_multi_info_read(m, &left)) != NULL) {
        if (msg->msg != CURLMSG_DONE)
            continue;
        char *priv = NULL;
        curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, &priv);
        body_t *bb = (body_t *)priv;
        if (!bb)
            continue;
        long http = 0;
        curl_easy_getinfo(msg->easy_handle, CURLINFO_RESPONSE_CODE, &http);
        bb->r->http = http;
        if (msg->data.result == CURLE_WRITE_ERROR && !bb->toobig)
            bb->r->err = FK_E_NET; /* out of memory */
        else
            bb->r->err = fk_curl_code(msg->data.result, http, bb->v.flags);
    }
out:
    for (int i = 0; h && i < n; i++) {
        if (h[i]) {
            curl_multi_remove_handle(m, h[i]);
            curl_easy_cleanup(h[i]);
        }
        if (r[i].err != FK_OK) {
            free(r[i].body);
            r[i].body = NULL;
            r[i].len = 0;
        } else if (!r[i].body) {
            r[i].body = calloc(1, 1); /* an empty 2xx answer: "" */
            if (!r[i].body)
                r[i].err = FK_E_NET;
        }
    }
    free(h);
    free(b);
    if (m)
        curl_multi_cleanup(m);
}

/* ---- fk_http_download: one transfer into fd ---- */

typedef struct {
    CURL *h;
    int fd;
    size_t total;
    int disk, toobig, server;
    vrec_t v;
} dl_t;

static size_t dl_write(char *p, size_t sz, size_t nm, void *ud)
{
    dl_t *d = ud;
    size_t n = sz * nm;
    long http = 0;
    curl_easy_getinfo(d->h, CURLINFO_RESPONSE_CODE, &http);
    if (http < 200 || http >= 300) { /* an error page never reaches the file */
        d->server = 1;
        return 0;
    }
    if (n > FK_FILE_MAX || d->total > FK_FILE_MAX - n) {
        d->toobig = 1;
        return 0;
    }
    for (size_t off = 0; off < n;) {
        ssize_t w = write(d->fd, p + off, n - off);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            d->disk = 1;
            return 0;
        }
        off += (size_t)w;
    }
    d->total += n;
    return n;
}

int fk_http_download(const char *url, int fd)
{
    if (global_init() < 0)
        return FK_E_NET;
    dl_t d = {.fd = fd};
    d.h = curl_easy_init();
    if (!d.h)
        return FK_E_NET;
    int rc;
    if (common_opts(d.h, url, (long)FK_GET_MS) < 0 ||
        curl_easy_setopt(d.h, CURLOPT_LOW_SPEED_LIMIT, (long)FK_LOWSPEED_BPS) != CURLE_OK ||
        curl_easy_setopt(d.h, CURLOPT_LOW_SPEED_TIME, (long)FK_LOWSPEED_S) != CURLE_OK ||
        curl_easy_setopt(d.h, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)FK_FILE_MAX) != CURLE_OK ||
        curl_easy_setopt(d.h, CURLOPT_WRITEFUNCTION, dl_write) != CURLE_OK ||
        curl_easy_setopt(d.h, CURLOPT_WRITEDATA, &d) != CURLE_OK) {
        rc = FK_E_NET;
    } else {
        record_verify(d.h, &d.v);
        CURLcode c = curl_easy_perform(d.h);
        long http = 0;
        curl_easy_getinfo(d.h, CURLINFO_RESPONSE_CODE, &http);
        if (c == CURLE_WRITE_ERROR && d.disk)
            rc = FK_E_DISK;
        else if (c == CURLE_WRITE_ERROR && d.server)
            rc = FK_E_SERVER;
        else if (c == CURLE_WRITE_ERROR && !d.toobig)
            rc = FK_E_NET;
        else
            rc = fk_curl_code(c, http, d.v.flags);
    }
    curl_easy_cleanup(d.h);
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

#endif /* FK_CURL_CODE_ONLY */
