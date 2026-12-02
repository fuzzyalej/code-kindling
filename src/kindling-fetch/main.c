/* kindling-fetch: Code Kindling's Get Books helper (CLI).
 *
 *   kindling-fetch [--lang en,es] search SOURCES_FILE QUERY
 *   kindling-fetch [--lang en,es] browse SOURCES_FILE SOURCE LIST [PAGE]
 *   kindling-fetch get URL DEST_DIR TITLE AUTHOR
 *   kindling-fetch --version
 *
 * Result and status lines on stdout, exit codes from fetch.h; see README.md
 * and docs/plans/2026-12-02-get-books.md ("Decisions"). */
#define _GNU_SOURCE
#include "fetch.h"
#include "name.h"
#include "net.h"
#include "search.h"
#include "sniff.h"
#include "srctab.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
#endif

#define QUERY_MAX 200

static int usage(void)
{
    fputs("usage: kindling-fetch [--lang en,es] search SOURCES_FILE QUERY\n"
          "       kindling-fetch [--lang en,es] browse SOURCES_FILE SOURCE LIST [PAGE]\n"
          "       kindling-fetch get URL DEST_DIR TITLE AUTHOR\n"
          "       kindling-fetch --version\n", stderr);
    return FK_E_USAGE;
}

/* ---- the .part file: removed on every way out but SIGKILL ---- */

static char part_path[PATH_MAX];
static volatile sig_atomic_t part_set;

static void on_signal(int sig)
{
    if (part_set)
        unlink(part_path);
    signal(sig, SIG_DFL);
    raise(sig);
}

static void catch_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
}

static int drop_part(int fd, int rc)
{
    if (fd >= 0)
        close(fd);
    if (part_set) {
        unlink(part_path);
        part_set = 0;
    }
    return rc;
}

static int is_https(const char *u) { return !strncmp(u, "https://", 8); }

/* "kf:<source>:<ref>": the adapter's page for ref, fetched, then the file URL in
 * it. FK_OK (url set) or an exit code. */
static int resolve_kf(const char *kf, char *url, size_t n)
{
    char id[16];
    const char *p = kf + 3, *colon = strchr(p, ':');
    if (!colon || colon == p || (size_t)(colon - p) >= sizeof id || !colon[1])
        return FK_E_USAGE;
    memcpy(id, p, (size_t)(colon - p));
    id[colon - p] = 0;
    const fk_adapter_t *ad = fk_source_index(id) >= 0 ? fk_find_adapter(id) : NULL;
    if (!ad || !ad->resolve_url || !ad->resolve_parse) {
        fprintf(stderr, "kindling-fetch: %s can't resolve %s\n", id, kf);
        return FK_E_USAGE;
    }
    char page[FK_URL_MAX];
    if (ad->resolve_url(colon + 1, page, sizeof page) < 0 || !is_https(page))
        return FK_E_USAGE;
    fk_req_t r = {.url = page, .max = fk_body_max(id)};
    fk_http_many(&r, 1, FK_SEARCH_MS);
    int rc = r.err;
    if (rc == FK_OK && (ad->resolve_parse(r.body, r.len, url, n) < 0 || !is_https(url)))
        rc = FK_E_PARSE;
    fk_req_free(&r, 1);
    return rc;
}

/* A mirror for a failed file URL: the first adapter (registry order) that has one. */
static int mirror_for(const char *url, char *out, size_t n)
{
    for (int i = 0; i < fk_nsources; i++) {
        const fk_adapter_t *ad = fk_find_adapter(fk_sources[i].id);
        if (ad && ad->fallback_url && ad->fallback_url(url, out, n) == 0 && is_https(out) &&
            strcmp(out, url))
            return 0;
    }
    return -1;
}

static int cmd_get(const char *url_arg, const char *dest_arg, const char *title, const char *author)
{
    char dest[PATH_MAX], url[FK_URL_MAX], out[PATH_MAX];
    /* DEST as given (never resolved through symlinks: the launcher matches the
     * printed path against its own storage root), made absolute */
    if (dest_arg[0] == '/') {
        if (snprintf(dest, sizeof dest, "%s", dest_arg) >= (int)sizeof dest)
            return FK_E_DISK;
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd) ||
            snprintf(dest, sizeof dest, "%s/%s", cwd, dest_arg) >= (int)sizeof dest)
            return FK_E_DISK;
    }
    for (size_t l = strlen(dest); l > 1 && dest[l - 1] == '/'; l--)
        dest[l - 1] = 0;
    if (!strncmp(url_arg, "kf:", 3)) {
        /* checked again below; resolving costs a request, so look at DEST first */
    } else if (!is_https(url_arg) || strlen(url_arg) >= sizeof url) {
        fprintf(stderr, "kindling-fetch: only https:// URLs\n");
        return FK_E_USAGE;
    }
    struct stat st;
    if (stat(dest, &st) < 0 || !S_ISDIR(st.st_mode) || access(dest, W_OK | X_OK) < 0) {
        fprintf(stderr, "kindling-fetch: %s is not a writable folder\n", dest);
        return FK_E_DISK;
    }
    if (!strncmp(url_arg, "kf:", 3)) {
        int rc = resolve_kf(url_arg, url, sizeof url);
        if (rc != FK_OK)
            return rc;
    } else {
        snprintf(url, sizeof url, "%s", url_arg);
    }

    catch_signals();
    if (snprintf(part_path, sizeof part_path, "%s/.part-%ld-XXXXXX", dest, (long)getpid()) >=
        (int)sizeof part_path)
        return FK_E_DISK;
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGHUP);
    sigprocmask(SIG_BLOCK, &block, &old); /* no signal between creating and recording it */
    int fd = mkstemp(part_path);
    if (fd >= 0)
        part_set = 1;
    sigprocmask(SIG_SETMASK, &old, NULL);
    if (fd < 0)
        return FK_E_DISK;

    int rc = fk_http_download(url, fd);
    char alt[FK_URL_MAX];
    /* The mirror after a network, server or certificate failure (e.g.
     * www.gutenberg.org's chain mbedTLS can't verify): the mirror's own
     * certificate is verified like any other, nothing is retried unverified. */
    if ((rc == FK_E_NET || rc == FK_E_SERVER || rc == FK_E_TIMEOUT || rc == FK_E_TLS ||
         rc == FK_E_CERT) &&
        mirror_for(url, alt, sizeof alt) == 0) {
        if (ftruncate(fd, 0) < 0 || lseek(fd, 0, SEEK_SET) < 0)
            return drop_part(fd, FK_E_DISK);
        rc = fk_http_download(alt, fd);
    }
    if (rc != FK_OK)
        return drop_part(fd, rc);
    if (fsync(fd) < 0 && errno != EINVAL)
        return drop_part(fd, FK_E_DISK);
    fk_type_t t = fk_sniff_fd(fd);
    if (t == FK_T_NONE) {
        fprintf(stderr, "kindling-fetch: not a book (EPUB, PDF, CBZ, FB2, XPS)\n");
        return drop_part(fd, FK_E_NOTBOOK);
    }
    if (close(fd) < 0)
        return drop_part(-1, FK_E_DISK);
    if (fk_place(part_path, dest, author, title, fk_type_ext(t), out, sizeof out) < 0) {
        fprintf(stderr, "kindling-fetch: can't save in %s: %s\n", dest, strerror(errno));
        return drop_part(-1, FK_E_DISK);
    }
    part_set = 0;
    printf("%s\n", out);
    return fflush(stdout) == 0 ? FK_OK : FK_E_DISK;
}

static int load_cfg(fk_run_cfg_t *c, char (*codes)[3], const char *langs, const char *sources)
{
    c->codes = (const char (*)[3])codes;
    c->ncodes = fk_langs_parse(langs, codes, FK_LANG_MAX);
    if (c->ncodes <= 0) {
        fprintf(stderr, "kindling-fetch: no known language in '%s'\n", langs);
        return -1;
    }
    if (fk_sources_load(sources, c->on) < 0)
        fprintf(stderr, "kindling-fetch: can't read %s, using the default sources\n", sources);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        printf("kindling-fetch %s\n", KINDLING_VERSION);
        return FK_OK;
    }
    const char *langs = FK_LANGS_DEFAULT;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--lang")) {
        if (i + 1 >= argc)
            return usage();
        langs = argv[i + 1];
        i += 2;
    }
    if (i >= argc)
        return usage();
    const char *cmd = argv[i++];
    int left = argc - i;
    char codes[FK_LANG_MAX][3];
    fk_run_cfg_t c;
    if (!strcmp(cmd, "search") && left == 2) {
        const char *q = argv[i + 1];
        if (!q[0] || strlen(q) > QUERY_MAX || load_cfg(&c, codes, langs, argv[i]) < 0)
            return usage();
        return fk_search(&c, q, stdout);
    }
    if (!strcmp(cmd, "browse") && (left == 3 || left == 4)) {
        int page = 1;
        if (left == 4) {
            char *end;
            long p = strtol(argv[i + 3], &end, 10);
            if (*end || p < 1 || p > 10000)
                return usage();
            page = (int)p;
        }
        if (load_cfg(&c, codes, langs, argv[i]) < 0)
            return usage();
        return fk_browse(&c, argv[i + 1], argv[i + 2], page, stdout);
    }
    if (!strcmp(cmd, "get") && left == 4)
        return cmd_get(argv[i], argv[i + 1], argv[i + 2], argv[i + 3]);
    return usage();
}
