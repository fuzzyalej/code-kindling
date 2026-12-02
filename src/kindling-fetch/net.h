/* kindling-fetch HTTP layer. Two backends: net_curl.c (libcurl, HTTPS with
 * verification always on; the device) and net_file.c (host tests: answers
 * from $KINDLING_FETCH_URLMAP, never the network). */
#ifndef FK_NET_H
#define FK_NET_H

#include <stddef.h>

#include "fetch.h"

typedef struct { const char *url; size_t max; char *body; size_t len; long http; int err; } fk_req_t;
/* GET every request (parallel under curl), all done within total_ms. err = FK_OK or FK_E_*;
 * body malloc'd (NUL-terminated) when err == FK_OK and 200 <= http < 300. */
void fk_http_many(fk_req_t *r, int n, long total_ms);
/* GET url into fd (FK_FILE_MAX, FK_GET_MS, low-speed limits). FK_OK or FK_E_*. */
int  fk_http_download(const char *url, int fd);
void fk_req_free(fk_req_t *r, int n);

/* The mbedTLS X.509 verify flags that mean "the clock" (mbedtls/x509.h 2.28:
 * MBEDTLS_X509_BADCERT_EXPIRED, MBEDTLS_X509_BADCERT_FUTURE; net_curl.c checks
 * them against the header). */
#define FK_X509_EXPIRED 0x01ul
#define FK_X509_FUTURE  0x0200ul

/* net_curl.c: a libcurl result code (CURLcode), HTTP status and the mbedTLS
 * verify flags seen in the handshake (0 if none) -> FK_OK or FK_E_*. A TLS
 * failure is FK_E_TLS when the flags have FK_X509_EXPIRED or FK_X509_FUTURE,
 * else FK_E_CERT. A write error is our size cap (FK_E_TOOBIG); fk_http_download
 * reports its own disk write failures as FK_E_DISK before asking this map. */
int  fk_curl_code(int curl_code, long http, unsigned long verify_flags);

#endif
