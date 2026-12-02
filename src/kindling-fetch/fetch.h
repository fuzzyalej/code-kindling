/* kindling-fetch: exit codes, limits, the User-Agent.
 * See docs/plans/2026-12-02-get-books.md ("Decisions"). */
#ifndef FK_FETCH_H
#define FK_FETCH_H

/* Exit codes of every subcommand (and err values of fk_req_t). search/browse:
 * 0 if at least one source answered; else 11 if any failed with TLS, else 18
 * if any failed with 18, else 10 if all failed with 10, else 12.
 * FK_E_TLS: a certificate expired or not yet valid (most likely the clock);
 * FK_E_CERT: any other TLS failure (a certificate not trusted, a bad name, a
 * failed handshake). */
enum { FK_OK = 0, FK_E_USAGE = 2, FK_E_NET = 10, FK_E_TLS = 11, FK_E_SERVER = 12,
       FK_E_NOTBOOK = 13, FK_E_DISK = 14, FK_E_TIMEOUT = 15, FK_E_PARSE = 16, FK_E_TOOBIG = 17,
       FK_E_CERT = 18 };

#define FK_PER_SOURCE 20            /* results kept per source */
#define FK_SEARCH_MS 20000          /* search/browse total */
#define FK_CONNECT_MS 10000         /* per request */
#define FK_GET_MS 300000            /* one download */
#define FK_LOWSPEED_BPS 100         /* download aborted under this ... */
#define FK_LOWSPEED_S 30            /* ... for this long */
#define FK_BODY_MAX (2u << 20)      /* JSON, HTML */
#define FK_XML_MAX (4u << 20)
#define FK_FILE_MAX (100u << 20)
#define FK_URL_MAX 1024
#define FK_PROJECT_URL "https://github.com/fuzzyalej/code-kindling"

/* "CodeKindling/<KINDLING_VERSION> (+FK_PROJECT_URL)": the User-Agent of every
 * request. Nothing about the device or its owner goes in it. */
const char *fk_user_agent(void);

#endif
