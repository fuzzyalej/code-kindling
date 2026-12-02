/*
 * getbooks.c — the Get Books screen (ui.h): search free catalogues, browse
 * their lists, download books into <storage>/documents/Downloaded/.
 *
 *   +------------------------------------------+
 *   | [◀ Back] [ Title or author…   ] [Search] |  search row (Back: a list is shown)
 *   | Pride and Prejudice                      |
 *   | Jane Austen · EN · Gutenberg  [On shelf] |  rows of KL_GB_ROW_H, 7 per page
 *   | ...                                      |
 *   | [◀ Prev]      Page 1 / 2      [Next ▶]   |  pager (only with > 1 page)
 *   +------------------------------------------+
 *
 * Modes: BROWSE (empty query: one row per enabled source list), SEARCHING
 * ("Searching…" + Cancel), RESULTS (a search's results, then "<Source>: no
 * answer" rows), LIST (a browse list's results), NET (no network: one
 * sentence and one button).
 *
 * All network work is $KINDLING_FETCH (kindling-fetch), run as kl_job_*
 * background jobs and polled by the main loop through getbooks_tick(); it
 * runs only on Search, on a Browse list, and on Get / Retry — never when the
 * tab opens. One search at a time (a new one, or Cancel, kills the old);
 * downloads one at a time, FIFO (Queued, Downloading…). Stop kills the
 * helper's process group and deletes its Downloaded/.part-<pid>-* file.
 * A saved book is recorded in <storage>/kindling/downloads (gbstore.h).
 *
 * Log lines (prefix "kindling-launcher: "): getbooks: enter, net <state>,
 * search "<q>", browse <src> <list>, results <n> (<f> failed), cancel,
 * get <src> <id>, saved <relpath>, failed <src> <id> <code>, stop.
 */
#define _GNU_SOURCE
#include "exec.h"
#include "gbstore.h"
#include "netcfg.h"
#include "paths.h"
#include "result.h"
#include "setconf.h"
#include "setgroup.h"
#include "srctab.h"
#include "textwrap.h"
#include "ui.h"
#include "util.h"
#include "wifi.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GB_MAX_RESULTS 400
#define GB_SEARCH_CAP (512 * 1024)
#define GB_GET_CAP (16 * 1024)
#define GB_SEARCH_TIMEOUT (FK_SEARCH_MS + 5000)
#define GB_GET_TIMEOUT (FK_GET_MS + 30000)
#define GB_CMD_TIMEOUT 30000
#define GB_ROWS_MAX 16
#define DOT " \xc2\xb7 "

typedef enum { M_BROWSE = 0, M_SEARCHING, M_RESULTS, M_LIST, M_NET } gb_mode_t;
typedef enum { B_GET = 0, B_QUEUED, B_DOWNLOADING, B_ON_SHELF, B_FAILED } gb_btn_state_t;

typedef struct {
    fk_result_t r;
    int st;   /* B_QUEUED, B_DOWNLOADING, B_FAILED */
    int code; /* B_FAILED: the exit code */
} gb_dl_t;

typedef struct { int src, list; } gb_browse_t; /* fk_sources[src].list_ids[list] */

struct getbooks {
    kl_booklist_t *books; /* borrowed */
    gb_mode_t mode;
    gb_mode_t res_mode;   /* RESULTS or LIST: what res[] came from */
    char query[128];
    char list_title[96];  /* LIST: "Gutenberg · Popular" */
    fk_result_t *res;
    int nres;
    struct { char src[16]; int code; } fail[FK_SRC_MAX];
    int nfail;
    int page;
    gb_records_t rec;
    gb_net_t net;
    int src_on[FK_SRC_MAX];
    gb_browse_t browse[2 * FK_SRC_MAX];
    int nbrowse;
    /* the search / browse job */
    kl_job_t sj;
    int sj_on;
    gb_mode_t sj_mode;    /* RESULTS (search) or LIST (browse) */
    char sj_title[96];
    /* downloads: queue + failures, the running one is dl[dj_idx] */
    gb_dl_t *dl;
    int ndl, capdl;
    kl_job_t dj;
    int dj_on;
    pid_t dj_pid;
    /* drawn button state per visible row (-1: not a result row) */
    int shown[GB_ROWS_MAX];
    int msg_code;  /* a message to show when on screen (0 = none) */
    int msg_dl;    /* a download failure message was shown this session */
};

/* ---- paths, settings -------------------------------------------------------- */

static const char *kindling_file(const char *name, char *buf, size_t n)
{
    return kl_snprintf(buf, n, "%s/%s", kl_kindling_dir(), name) == 0 ? buf : NULL;
}

static const char *downloaded_dir(char *buf, size_t n)
{
    return kl_snprintf(buf, n, "%s/documents/Downloaded", kl_storage_root()) == 0 ? buf : NULL;
}

/* "en,es" from KINDLING_BOOK_LANGUAGES (the preset when missing or empty). */
static void lang_codes(char *buf, size_t n)
{
    char v[128], codes[FK_LANG_MAX][3];
    int k = 0;
    if (kl_setting_get("KINDLING_BOOK_LANGUAGES", v, sizeof v) == 0)
        k = fk_langs_parse(v, codes, FK_LANG_MAX);
    if (k == 0)
        k = fk_langs_parse(FK_LANGS_DEFAULT, codes, FK_LANG_MAX);
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < k && o + 4 < n; i++)
        o += (size_t)snprintf(buf + o, n - o, "%s%s", o ? "," : "", codes[i]);
}

/* First run: sources.txt and the languages key with the presets when missing
 * (only when <storage>/kindling exists); never overwritten. */
static void presets_write(void)
{
    struct stat st;
    if (stat(kl_kindling_dir(), &st) != 0 || !S_ISDIR(st.st_mode))
        return;
    char v[128], p[PATH_MAX];
    if (kl_setting_get("KINDLING_BOOK_LANGUAGES", v, sizeof v) < 0)
        kl_setting_set("KINDLING_BOOK_LANGUAGES", FK_LANGS_DEFAULT, KL_VAL_TEXT);
    int on[FK_SRC_MAX];
    if (kindling_file("sources.txt", p, sizeof p) && access(p, F_OK) != 0 && errno == ENOENT &&
        fk_sources_load(p, on) == 0)
        fk_sources_save(p, on);
}

static void browse_rebuild(getbooks_t *g)
{
    g->nbrowse = 0;
    for (int i = 0; i < fk_nsources; i++)
        for (int j = 0; j < 2 && fk_sources[i].list_ids[j]; j++)
            if (g->src_on[i] && g->nbrowse < (int)KL_ARRAY_LEN(g->browse))
                g->browse[g->nbrowse++] = (gb_browse_t){i, j};
}

static void sources_reload(getbooks_t *g)
{
    char p[PATH_MAX];
    if (!kindling_file("sources.txt", p, sizeof p) || fk_sources_load(p, g->src_on) < 0)
        fk_sources_load("", g->src_on);
    browse_rebuild(g);
}

static int any_source_on(const getbooks_t *g)
{
    for (int i = 0; i < fk_nsources; i++)
        if (g->src_on[i])
            return 1;
    return 0;
}

/* ---- network state ------------------------------------------------------------ */

static gb_net_t net_check(getbooks_t *g)
{
    char p[PATH_MAX], text[8192];
    kl_sys_path(p, sizeof p, "/proc/net/route");
    int route = kl_read_file(p, text, sizeof text) > 0 && kl_default_route(text);
    int airplane = kl_setting_bool("KINDLING_AIRPLANE", 0);
    int wpa = 0;
    if (!route && !airplane) { /* only then ask wpa_supplicant (wpa_cli status) */
        kl_wpa_status_t st;
        wpa = wifi_get_status(&st) == 0;
    }
    g->net = gb_net_state(route, airplane, wpa);
    fprintf(stderr, "kindling-launcher: getbooks: net %s\n", gb_net_name(g->net));
    return g->net;
}

/* ---- download queue ------------------------------------------------------------ */

static gb_dl_t *dl_find(const getbooks_t *g, const char *source, const char *id)
{
    for (int i = 0; i < g->ndl; i++)
        if (!strcmp(g->dl[i].r.source, source) && !strcmp(g->dl[i].r.id, id))
            return &g->dl[i];
    return NULL;
}

static void dl_remove(getbooks_t *g, gb_dl_t *d)
{
    int i = (int)(d - g->dl);
    memmove(&g->dl[i], &g->dl[i + 1], (size_t)(g->ndl - i - 1) * sizeof *g->dl);
    g->ndl--;
}

static gb_dl_t *dl_add(getbooks_t *g, const fk_result_t *r)
{
    if (g->ndl == g->capdl) {
        int nc = g->capdl ? g->capdl * 2 : 8;
        gb_dl_t *v = realloc(g->dl, (size_t)nc * sizeof *v);
        if (!v)
            return NULL;
        g->dl = v;
        g->capdl = nc;
    }
    gb_dl_t *d = &g->dl[g->ndl++];
    d->r = *r;
    d->st = B_QUEUED;
    d->code = 0;
    return d;
}

static gb_dl_t *dl_running(const getbooks_t *g)
{
    for (int i = 0; i < g->ndl; i++)
        if (g->dl[i].st == B_DOWNLOADING)
            return &g->dl[i];
    return NULL;
}

/* Delete Downloaded/.part-<pid>-* (pid 0: every .part-*). */
static void parts_delete(pid_t pid)
{
    char dir[PATH_MAX], pre[48], p[PATH_MAX];
    if (!downloaded_dir(dir, sizeof dir))
        return;
    if (pid > 0)
        snprintf(pre, sizeof pre, ".part-%ld-", (long)pid);
    else
        snprintf(pre, sizeof pre, ".part-");
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)))
        if (!strncmp(e->d_name, pre, strlen(pre)) &&
            kl_snprintf(p, sizeof p, "%s/%s", dir, e->d_name) == 0)
            unlink(p);
    closedir(d);
}

/* Start the first queued download, if none runs. */
static void dl_start_next(getbooks_t *g)
{
    if (g->dj_on)
        return;
    for (int i = 0; i < g->ndl; i++) {
        gb_dl_t *d = &g->dl[i];
        if (d->st != B_QUEUED)
            continue;
        char dest[PATH_MAX];
        if (!downloaded_dir(dest, sizeof dest)) {
            d->st = B_FAILED;
            d->code = FK_E_DISK;
            continue;
        }
        mkdir(dest, 0755); /* documents/ must exist: else get fails with 14 */
        const char *argv[] = {kl_env("KINDLING_FETCH", "/usr/bin/kindling-fetch"), "get", d->r.url,
                              dest, d->r.title, d->r.author, NULL};
        if (kl_job_start(&g->dj, argv, NULL, GB_GET_CAP, GB_GET_TIMEOUT) < 0) {
            d->st = B_FAILED;
            d->code = 127;
            fprintf(stderr, "kindling-launcher: getbooks: failed %s %s 127\n", d->r.source, d->r.id);
            continue;
        }
        g->dj_on = 1;
        g->dj_pid = g->dj.pid;
        d->st = B_DOWNLOADING;
        fprintf(stderr, "kindling-launcher: getbooks: get %s %s\n", d->r.source, d->r.id);
        return;
    }
}

static void dl_stop(getbooks_t *g, gb_dl_t *d)
{
    if (d->st == B_DOWNLOADING && g->dj_on) {
        kl_job_kill(&g->dj);
        kl_job_free(&g->dj);
        g->dj_on = 0;
        parts_delete(g->dj_pid);
    }
    fprintf(stderr, "kindling-launcher: getbooks: stop %s %s\n", d->r.source, d->r.id);
    dl_remove(g, d);
    dl_start_next(g);
}

/* Queue r (or re-queue a failed one at the end). */
static void dl_queue(getbooks_t *g, const fk_result_t *r)
{
    gb_dl_t *d = dl_find(g, r->source, r->id);
    if (d)
        dl_remove(g, d);
    dl_add(g, r);
    dl_start_next(g);
}

static int job_code(const kl_job_t *j)
{
    return j->status == KL_RUN_TIMEOUT ? FK_E_TIMEOUT : j->status;
}

/* The finished download: record the book, or mark the row Failed. GB_* bits. */
static int dl_done(getbooks_t *g)
{
    int code = job_code(&g->dj);
    gb_dl_t *d = dl_running(g);
    char dest[PATH_MAX];
    const char *root = kl_storage_root();
    char *path = NULL;
    if (code == 0 && downloaded_dir(dest, sizeof dest)) {
        size_t dl = strlen(dest);
        for (char *l = g->dj.buf; l && *l;) {
            char *e = strchr(l, '\n');
            if (e)
                *e = '\0';
            kl_rstrip(l);
            if (!strncmp(l, dest, dl) && l[dl] == '/' && l[dl + 1])
                path = l; /* the last such line */
            l = e ? e + 1 : NULL;
        }
        if (!path)
            code = FK_E_PARSE;
    }
    int bits = GB_ROWS;
    if (d && code == 0) {
        const char *rel = path + strlen(root) + 1;
        char rp[PATH_MAX];
        if (!kindling_file("downloads", rp, sizeof rp) ||
            gb_record_append(rp, d->r.source, d->r.id, d->r.url, rel) < 0)
            fprintf(stderr, "kindling-launcher: getbooks: could not record %s\n", rel);
        gb_records_add(&g->rec, d->r.source, d->r.id, rel);
        fprintf(stderr, "kindling-launcher: getbooks: saved %s\n", rel);
        dl_remove(g, d);
        bits |= GB_RESCAN;
    } else if (d) {
        parts_delete(g->dj_pid);
        d->st = B_FAILED;
        d->code = code;
        fprintf(stderr, "kindling-launcher: getbooks: failed %s %s %d\n", d->r.source, d->r.id, code);
        if (!g->msg_dl && (code == FK_E_TLS || code == FK_E_CERT || code == FK_E_DISK)) {
            g->msg_dl = 1;
            g->msg_code = code;
        }
    }
    kl_job_free(&g->dj);
    g->dj_on = 0;
    dl_start_next(g);
    return bits;
}

/* ---- search / browse jobs ------------------------------------------------------- */

static void search_kill(getbooks_t *g)
{
    if (!g->sj_on)
        return;
    kl_job_free(&g->sj); /* kills the group */
    g->sj_on = 0;
}

/* The mode to go back to from SEARCHING / NET: the stored results, else Browse. */
static gb_mode_t rest_mode(const getbooks_t *g)
{
    return g->nres || g->nfail ? g->res_mode : M_BROWSE;
}

/* argv tail after "--lang <codes>": search QUERY or browse SRC LIST. 0 / -1. */
static int job_begin(getbooks_t *g, const char *const *tail, int ntail, gb_mode_t m,
                     const char *title)
{
    search_kill(g);
    if (net_check(g) != GB_NET_OK) {
        g->mode = M_NET;
        return -1;
    }
    char codes[64], sp[PATH_MAX];
    lang_codes(codes, sizeof codes);
    if (!kindling_file("sources.txt", sp, sizeof sp))
        return -1;
    const char *argv[12];
    int k = 0;
    argv[k++] = kl_env("KINDLING_FETCH", "/usr/bin/kindling-fetch");
    argv[k++] = "--lang";
    argv[k++] = codes;
    argv[k++] = tail[0];
    argv[k++] = sp;
    for (int i = 1; i < ntail; i++)
        argv[k++] = tail[i];
    argv[k] = NULL;
    if (kl_job_start(&g->sj, argv, NULL, GB_SEARCH_CAP, GB_SEARCH_TIMEOUT) < 0) {
        g->mode = rest_mode(g);
        g->msg_code = 127;
        return -1;
    }
    g->sj_on = 1;
    g->sj_mode = m;
    kl_strlcpy(g->sj_title, title ? title : "", sizeof g->sj_title);
    g->mode = M_SEARCHING;
    return 0;
}

static void search_start(getbooks_t *g)
{
    const char *tail[] = {"search", g->query};
    if (job_begin(g, tail, 2, M_RESULTS, NULL) == 0)
        fprintf(stderr, "kindling-launcher: getbooks: search \"%s\"\n", g->query);
}

static void browse_start(getbooks_t *g, const gb_browse_t *b)
{
    const fk_source_t *s = &fk_sources[b->src];
    char title[96];
    snprintf(title, sizeof title, "%s" DOT "%s", s->label, s->list_names[b->list]);
    const char *tail[] = {"browse", s->id, s->list_ids[b->list]};
    if (job_begin(g, tail, 3, M_LIST, title) == 0)
        fprintf(stderr, "kindling-launcher: getbooks: browse %s %s\n", s->id, s->list_ids[b->list]);
}

static void results_clear(getbooks_t *g)
{
    free(g->res);
    g->res = NULL;
    g->nres = g->nfail = 0;
}

/* Parse the finished search/browse output into res[] and fail[]. */
static void search_done(getbooks_t *g)
{
    int code = job_code(&g->sj);
    results_clear(g);
    g->res = calloc(GB_MAX_RESULTS, sizeof *g->res);
    for (char *l = g->sj.buf; g->res && l && *l;) {
        char *e = strchr(l, '\n');
        if (e)
            *e = '\0';
        char src[16];
        int val = 0;
        switch (fk_line_kind(l, src, &val)) {
        case FK_LINE_RESULT:
            if (g->nres < GB_MAX_RESULTS && fk_result_parse(l, &g->res[g->nres]) == 0)
                g->nres++;
            break;
        case FK_LINE_FAIL:
            if (g->nfail < FK_SRC_MAX) {
                kl_strlcpy(g->fail[g->nfail].src, src, sizeof g->fail[0].src);
                g->fail[g->nfail++].code = val;
            }
            break;
        default:
            break;
        }
        l = e ? e + 1 : NULL;
    }
    kl_job_free(&g->sj);
    g->sj_on = 0;
    g->res_mode = g->sj_mode;
    kl_strlcpy(g->list_title, g->sj_title, sizeof g->list_title);
    g->mode = g->res_mode;
    g->page = 0;
    fprintf(stderr, "kindling-launcher: getbooks: results %d (%d failed)\n", g->nres, g->nfail);
    /* nothing found and it failed: a certificate error always says so (the
     * clock, or an untrusted site); others only when no "no answer" row
     * shows it */
    if (code != 0 && g->nres == 0 && (code == FK_E_TLS || code == FK_E_CERT || g->nfail == 0))
        g->msg_code = code;
}

/* ---- public: lifecycle ---------------------------------------------------------- */

getbooks_t *getbooks_new(kl_booklist_t *books)
{
    getbooks_t *g = calloc(1, sizeof *g);
    if (!g)
        return NULL;
    g->books = books;
    g->sj.fd = g->dj.fd = -1;
    fk_sources_load("", g->src_on); /* the defaults until the tab opens */
    browse_rebuild(g);
    parts_delete(0); /* no download can be running now */
    return g;
}

void getbooks_free(getbooks_t *g)
{
    if (!g)
        return;
    search_kill(g);
    if (g->dj_on) {
        kl_job_free(&g->dj);
        parts_delete(g->dj_pid);
    }
    results_clear(g);
    free(g->dl);
    gb_records_free(&g->rec);
    free(g);
}

void getbooks_enter(getbooks_t *g)
{
    fprintf(stderr, "kindling-launcher: getbooks: enter\n");
    presets_write();
    sources_reload(g);
    char p[PATH_MAX];
    if (kindling_file("downloads", p, sizeof p))
        gb_records_load(p, &g->rec);
    g->msg_code = 0;
    net_check(g);
    if (g->mode == M_BROWSE || g->mode == M_NET)
        g->mode = g->net == GB_NET_OK ? rest_mode(g) : M_NET;
}

int getbooks_busy(const getbooks_t *g)
{
    return g->sj_on || g->dj_on;
}

int getbooks_downloading(const getbooks_t *g)
{
    return g->dj_on;
}

int getbooks_tick(getbooks_t *g)
{
    int bits = 0;
    if (g->sj_on && kl_job_poll(&g->sj, 0)) {
        search_done(g);
        bits |= GB_LIST;
    }
    if (g->dj_on && kl_job_poll(&g->dj, 0))
        bits |= dl_done(g);
    return bits;
}

/* ---- drawing ---------------------------------------------------------------------- */

static int nitems(const getbooks_t *g)
{
    if (g->mode == M_BROWSE)
        return g->nbrowse;
    if (g->mode == M_RESULTS || g->mode == M_LIST)
        return g->nres + g->nfail;
    return 0;
}

static int row_state(const getbooks_t *g, const fk_result_t *r, int *code)
{
    gb_dl_t *d = dl_find(g, r->source, r->id);
    if (code)
        *code = d ? d->code : 0;
    if (d)
        return d->st;
    char buf[PATH_MAX];
    if (gb_on_shelf(&g->rec, kl_storage_root(), r->source, r->id, buf, sizeof buf))
        return B_ON_SHELF;
    return B_GET;
}

static const char *source_label(const char *id)
{
    int i = fk_source_index(id);
    return i >= 0 ? fk_sources[i].label : id;
}

static kindle_rect_t back_key(kindle_rect_t s)
{
    return (kindle_rect_t){s.x + KL_MARGIN, s.y, 128, s.h};
}

static int has_back(const getbooks_t *g)
{
    return g->mode == M_RESULTS || g->mode == M_LIST;
}

static kindle_rect_t field_rect(const getbooks_t *g, kindle_rect_t s)
{
    kindle_rect_t sb = kl_gb_search_button(s);
    int x0 = has_back(g) ? back_key(s).x + back_key(s).w + 12 : s.x + KL_MARGIN;
    return (kindle_rect_t){x0, s.y + 8, sb.x - 12 - x0, s.h - 16};
}

static void draw_search_row(getbooks_t *g, kl_ui_t *ui, kindle_rect_t s)
{
    kindle_fb_rect(ui->fb, s, KINDLE_WHITE);
    if (has_back(g))
        ui_button_on(ui, back_key(s), "\xe2\x97\x80 Back", KL_BTN_SECONDARY, KINDLE_WHITE);
    kindle_rect_t b = field_rect(g, s);
    kindle_fb_round_rect_outline(ui->fb, b, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
    if (g->mode == M_LIST)
        ui_text_in(ui, ui->font_m, b, 16, KL_ALIGN_LEFT, g->list_title, KINDLE_GRAY(4));
    else if (g->query[0])
        ui_text_in(ui, ui->font_m, b, 16, KL_ALIGN_LEFT, g->query, KINDLE_BLACK);
    else
        ui_text_in(ui, ui->font_m, b, 16, KL_ALIGN_LEFT, "Title or author\xe2\x80\xa6",
                   KINDLE_GRAY(6));
    ui_button_on(ui, kl_gb_search_button(s), "Search", KL_BTN_PRIMARY, KINDLE_WHITE);
    ui_header_rule(ui, s);
}

static const char *btn_label(int st)
{
    switch (st) {
    case B_QUEUED: return "Queued";
    case B_DOWNLOADING: return "Downloading\xe2\x80\xa6";
    case B_ON_SHELF: return "On shelf";
    case B_FAILED: return "Failed";
    default: return "Get";
    }
}

static kl_btn_t btn_style(int st)
{
    switch (st) {
    case B_GET: return KL_BTN_PRIMARY;
    case B_QUEUED:
    case B_DOWNLOADING: return KL_BTN_SECONDARY;
    default: return KL_BTN_PLAIN;
    }
}

/* Item i of the current list in row rect r; returns the button state drawn (-1
 * if not a result row). */
static int draw_item(getbooks_t *g, kl_ui_t *ui, kindle_rect_t r, int i)
{
    ui_clear(ui, r);
    int st = -1;
    int tx = r.x + KL_MARGIN;
    if (g->mode == M_BROWSE) {
        const gb_browse_t *b = &g->browse[i];
        const fk_source_t *s = &fk_sources[b->src];
        char t[96];
        snprintf(t, sizeof t, "%s" DOT "%s", s->label, s->list_names[b->list]);
        int tw = r.w - 2 * KL_MARGIN - 40;
        ui_text_in(ui, ui->font_m, (kindle_rect_t){tx, r.y + 18, tw, 36}, 0, KL_ALIGN_LEFT, t,
                   KINDLE_BLACK);
        ui_text_in(ui, ui->font_s, (kindle_rect_t){tx, r.y + 56, tw, 28}, 0, KL_ALIGN_LEFT,
                   s->name, KINDLE_GRAY(4));
        ui_text_in(ui, ui->font_m, (kindle_rect_t){r.x + r.w - KL_MARGIN - 40, r.y, 40, r.h}, 0,
                   KL_ALIGN_RIGHT, "\xe2\x80\xba", KINDLE_GRAY(4)); /* › */
    } else if (i < g->nres) {
        const fk_result_t *res = &g->res[i];
        st = row_state(g, res, NULL);
        kindle_rect_t btn = kl_gb_button(r);
        int tw = btn.x - KL_MARGIN - tx;
        char meta[512];
        gb_row_meta(res, meta, sizeof meta);
        ui_text_in(ui, ui->font_m, (kindle_rect_t){tx, r.y + 10, tw, 36}, 0, KL_ALIGN_LEFT,
                   res->title[0] ? res->title : "(no title)", KINDLE_BLACK);
        ui_text_in(ui, ui->font_s, (kindle_rect_t){tx, r.y + 46, tw, 28}, 0, KL_ALIGN_LEFT, meta,
                   KINDLE_GRAY(4));
        if (st == B_GET && gb_have_edition(g->books, res->title, res->author))
            ui_text_in(ui, ui->font_s, (kindle_rect_t){tx, r.y + 72, tw, 26}, 0, KL_ALIGN_LEFT,
                       "you have another edition", KINDLE_GRAY(8));
        ui_button_on(ui, (kindle_rect_t){btn.x, r.y + 1, btn.w, r.h - 2}, btn_label(st),
                     btn_style(st), KINDLE_WHITE);
    } else {
        char t[96];
        snprintf(t, sizeof t, "%s: no answer", source_label(g->fail[i - g->nres].src));
        ui_text_in(ui, ui->font_m, r, KL_MARGIN, KL_ALIGN_LEFT, t, KINDLE_GRAY(6));
    }
    ui_row_rule(ui, r);
    return st;
}

static int font_width(void *ctx, const char *s, size_t len)
{
    char buf[512];
    if (len >= sizeof buf)
        len = sizeof buf - 1;
    memcpy(buf, s, len);
    buf[len] = '\0';
    return ui_text_width(ctx, buf);
}

/* A title and a wrapped sentence, each line centred, above the middle of the
 * list area (network states, empty lists). */
static void draw_center(kl_ui_t *ui, kindle_rect_t list, const char *title, const char *text)
{
    int y = list.y + list.h / 2 - 140;
    if (title) {
        ui_text_in(ui, ui->font_l, (kindle_rect_t){list.x, y, list.w, 48}, KL_MARGIN,
                   KL_ALIGN_CENTER, title, KINDLE_BLACK);
        y += 64;
    }
    if (!text)
        return;
    kl_lines_t lines = {0};
    int lh = ui_line_h(ui->font_m) + 4;
    if (kl_wrap_text(text, strlen(text), list.w - 128, font_width, ui->font_m, &lines) == 0)
        for (int i = 0; i < lines.n && i < 4; i++) {
            char buf[512];
            size_t n = lines.v[i].len < sizeof buf ? lines.v[i].len : sizeof buf - 1;
            memcpy(buf, text + lines.v[i].off, n);
            buf[n] = '\0';
            ui_text_in(ui, ui->font_m, (kindle_rect_t){list.x, y + i * lh, list.w, lh}, KL_MARGIN,
                       KL_ALIGN_CENTER, buf, KINDLE_GRAY(4));
        }
    kl_lines_free(&lines);
}

/* The one button of the list area (Cancel, the network states): centred
 * below the middle; (379, 560) on 758 x 1024. */
static kindle_rect_t center_button(kindle_rect_t list, int w)
{
    return (kindle_rect_t){list.x + (list.w - w) / 2, list.y + list.h / 2 + 28, w, 64};
}

static const char *net_title(gb_net_t s)
{
    switch (s) {
    case GB_NET_AIRPLANE: return "Airplane mode is on";
    case GB_NET_WIFI_OFF: return "WiFi is off";
    default: return "Not connected";
    }
}

static const char *net_button(gb_net_t s)
{
    switch (s) {
    case GB_NET_AIRPLANE: return "Turn off";
    case GB_NET_WIFI_OFF: return "Turn on WiFi";
    default: return "Network settings";
    }
}

#define NET_BTN_W 300
#define CANCEL_W 200

static int pages(const getbooks_t *g, const kl_gb_layout_t *l)
{
    return kl_page_count(nitems(g), kl_gb_rows(l));
}

void getbooks_draw(getbooks_t *g, kl_ui_t *ui)
{
    kl_gb_layout_t l = kl_gb_layout(ui->w, ui->h);
    ui_clear(ui, kl_content_rect(ui->w, ui->h));
    draw_search_row(g, ui, l.search);
    for (int i = 0; i < GB_ROWS_MAX; i++)
        g->shown[i] = -1;
    int per = kl_gb_rows(&l);
    switch (g->mode) {
    case M_SEARCHING:
        ui_text_in(ui, ui->font_l, (kindle_rect_t){l.list.x, l.list.y + l.list.h / 2 - 60, l.list.w, 48},
                   KL_MARGIN, KL_ALIGN_CENTER, "Searching\xe2\x80\xa6", KINDLE_BLACK);
        ui_button_on(ui, center_button(l.list, CANCEL_W), "Cancel", KL_BTN_SECONDARY, KINDLE_WHITE);
        return;
    case M_NET:
        draw_center(ui, l.list, net_title(g->net),
                    "Get Books needs the internet: WiFi, or Internet over USB.");
        ui_button_on(ui, center_button(l.list, NET_BTN_W), net_button(g->net), KL_BTN_PRIMARY,
                     KINDLE_WHITE);
        return;
    case M_BROWSE:
        if (!any_source_on(g)) {
            draw_center(ui, l.list, NULL,
                        "No sources are on. Turn some on in Settings \xe2\x86\x92 Reading "
                        "\xe2\x86\x92 Sources.");
            return;
        }
        if (g->nbrowse == 0) {
            draw_center(ui, l.list, NULL, "Type a title or author to search.");
            return;
        }
        break;
    default:
        if (nitems(g) == 0) {
            draw_center(ui, l.list, "No books found", NULL);
            return;
        }
        break;
    }
    g->page = kl_page_clamp(g->page, nitems(g), per);
    int first = g->page * per, n = nitems(g);
    for (int k = 0; k < per && first + k < n; k++) {
        int st = draw_item(g, ui, kl_gb_row(&l, k), first + k);
        if (k < GB_ROWS_MAX)
            g->shown[k] = st;
    }
    if (pages(g, &l) > 1)
        ui_pager(ui, l.pager, g->page, pages(g, &l));
}

void getbooks_changed(getbooks_t *g, kl_ui_t *ui, int bits)
{
    kl_gb_layout_t l = kl_gb_layout(ui->w, ui->h);
    if (bits & GB_LIST) {
        getbooks_draw(g, ui);
        if (!ui->render_only)
            kindle_fb_refresh(ui->fb, kl_content_rect(ui->w, ui->h), KINDLE_REFRESH_GC16);
    } else if ((bits & GB_ROWS) && (g->mode == M_RESULTS || g->mode == M_LIST)) {
        int per = kl_gb_rows(&l), first = g->page * per;
        for (int k = 0; k < per && k < GB_ROWS_MAX && first + k < g->nres; k++) {
            if (row_state(g, &g->res[first + k], NULL) == g->shown[k])
                continue;
            kindle_rect_t r = kl_gb_row(&l, k);
            g->shown[k] = draw_item(g, ui, r, first + k);
            set_row_push(ui, r);
        }
    }
    if (g->msg_code) {
        int c = g->msg_code;
        g->msg_code = 0;
        ui_message(ui, "Get Books", gb_error_text(c), 15000);
        statusbar_draw(ui);
        getbooks_draw(g, ui);
        ui_nav(ui, SCREEN_GETBOOKS);
        ui_full_refresh(ui);
    }
}

/* ---- input ---------------------------------------------------------------------- */

static kl_action_t act_open(const char *path)
{
    kl_action_t a = set_act(KL_ACT_OPEN_FILE);
    kl_strlcpy(a.path, path, sizeof a.path);
    return a;
}

/* The row's button (or the details dialog's right button) for result i. */
static kl_action_t press_result(getbooks_t *g, kl_ui_t *ui, int i, kindle_rect_t row, int from_dialog)
{
    fk_result_t r = g->res[i]; /* a copy: dialogs wait, jobs may finish */
    int st = row_state(g, &r, NULL);
    char buf[PATH_MAX];
    switch (st) {
    case B_ON_SHELF:
        if (gb_on_shelf(&g->rec, kl_storage_root(), r.source, r.id, buf, sizeof buf))
            return act_open(buf);
        return set_act(KL_ACT_REDRAW);
    case B_QUEUED:
    case B_DOWNLOADING:
        if (ui_confirm(ui, "Stop this download?", r.title, "Keep", "Stop") == 1) {
            gb_dl_t *d = dl_find(g, r.source, r.id);
            if (d)
                dl_stop(g, d);
        }
        return set_act(KL_ACT_REDRAW);
    default: /* Get, Failed: (re)try */
        dl_queue(g, &r);
        if (from_dialog)
            return set_act(KL_ACT_REDRAW);
        draw_item(g, ui, row, i);
        set_row_push(ui, row);
        return set_act(KL_ACT_NONE);
    }
}

static kl_action_t details(getbooks_t *g, kl_ui_t *ui, int i, kindle_rect_t row)
{
    fk_result_t r = g->res[i];
    char msg[1024];
    int code = 0;
    int st = row_state(g, &r, &code);
    /* a Failed row always tells why (the popup only comes once a session) */
    gb_details_text(&r, st == B_FAILED ? code : 0, msg, sizeof msg);
    if (st == B_FAILED)
        fprintf(stderr, "kindling-launcher: getbooks: details failed %s %s %d\n", r.source, r.id,
                code);
    const char *right = st == B_ON_SHELF ? "Open" : st == B_FAILED ? "Retry"
                        : st == B_GET ? "Get" : "Stop";
    if (ui_confirm(ui, r.title[0] ? r.title : "(no title)", msg, "Close", right) != 1)
        return set_act(KL_ACT_REDRAW);
    /* the list may have changed while the dialog waited */
    if (i >= g->nres || strcmp(g->res[i].source, r.source) || strcmp(g->res[i].id, r.id))
        return set_act(KL_ACT_REDRAW);
    kl_action_t a = press_result(g, ui, i, row, 1);
    return a.type == KL_ACT_NONE ? set_act(KL_ACT_REDRAW) : a;
}

static kl_action_t net_action(getbooks_t *g, kl_ui_t *ui, kindle_rect_t btn)
{
    ui_press(ui, btn);
    if (g->net == GB_NET_NOT_CONNECTED)
        return set_act(KL_ACT_SETTINGS_NETWORK);
    if (g->net == GB_NET_AIRPLANE &&
        kl_setting_set("KINDLING_AIRPLANE", "0", KL_VAL_WORD) < 0) {
        ui_message(ui, "Airplane mode", "Could not save the setting (is the storage writable?).",
                   8000);
        return set_act(KL_ACT_REDRAW);
    }
    set_busy(ui, btn, "Turning WiFi on\xe2\x80\xa6");
    const char *argv[] = {kl_env("KINDLING_AIRPLANE_CMD", "/usr/sbin/kindling-airplane"), "off",
                          NULL};
    fprintf(stderr, "kindling-launcher: getbooks: wifi on\n");
    if (kl_run(argv, NULL, 0, GB_CMD_TIMEOUT) != 0)
        ui_message(ui, "Get Books", "Couldn't turn WiFi on.", 8000);
    if (net_check(g) == GB_NET_OK)
        g->mode = rest_mode(g);
    return set_act(KL_ACT_REDRAW);
}

static kl_action_t edit_query(getbooks_t *g, kl_ui_t *ui)
{
    char q[sizeof g->query];
    if (!ui_text_entry(ui, "Get Books: title or author", g->query, NULL, NULL, q, sizeof q))
        return set_act(KL_ACT_REDRAW);
    kl_strlcpy(g->query, q, sizeof g->query);
    if (!g->query[0]) {
        search_kill(g);
        results_clear(g);
        g->mode = M_BROWSE;
        g->page = 0;
        if (net_check(g) != GB_NET_OK)
            g->mode = M_NET;
        return set_act(KL_ACT_REDRAW);
    }
    search_start(g);
    return set_act(KL_ACT_REDRAW);
}

kl_action_t getbooks_handle(getbooks_t *g, kl_ui_t *ui, const kindle_event_t *ev)
{
    kl_gb_layout_t l = kl_gb_layout(ui->w, ui->h);
    int dir = kl_swipe_dir(ev);
    if (dir && nitems(g) > 0) {
        int np = kl_page_clamp(g->page + dir, nitems(g), kl_gb_rows(&l));
        if (np == g->page)
            return set_act(KL_ACT_NONE);
        g->page = np;
        return set_act(KL_ACT_REDRAW);
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int x = ev->tap.x, y = ev->tap.y;
    /* search row */
    if (kindle_rect_contains(l.search, x, y)) {
        if (has_back(g) && kindle_rect_contains(back_key(l.search), x, y)) {
            ui_press(ui, back_key(l.search));
            results_clear(g);
            g->mode = M_BROWSE;
            g->query[0] = '\0';
            g->page = 0;
            if (net_check(g) != GB_NET_OK)
                g->mode = M_NET;
            return set_act(KL_ACT_REDRAW);
        }
        kindle_rect_t sb = kl_gb_search_button(l.search);
        if (kindle_rect_contains(sb, x, y)) {
            ui_press(ui, sb);
            if (g->query[0]) {
                search_start(g);
                return set_act(KL_ACT_REDRAW);
            }
        }
        return edit_query(g, ui);
    }
    if (g->mode == M_SEARCHING) {
        kindle_rect_t c = center_button(l.list, CANCEL_W);
        if (!kindle_rect_contains(c, x, y))
            return set_act(KL_ACT_NONE);
        ui_press(ui, c);
        search_kill(g);
        fprintf(stderr, "kindling-launcher: getbooks: cancel\n");
        g->mode = rest_mode(g);
        return set_act(KL_ACT_REDRAW);
    }
    if (g->mode == M_NET) {
        kindle_rect_t b = center_button(l.list, NET_BTN_W);
        if (kindle_rect_contains(b, x, y))
            return net_action(g, ui, b);
        return set_act(KL_ACT_NONE);
    }
    int per = kl_gb_rows(&l), n = nitems(g);
    if (n > per && kindle_rect_contains(l.pager, x, y)) {
        kl_pager_hit_t h = kl_pager_hit(l.pager, x, y);
        int np = g->page + (h == KL_PAGER_NEXT ? 1 : h == KL_PAGER_PREV ? -1 : 0);
        np = kl_page_clamp(np, n, per);
        if (np == g->page)
            return set_act(KL_ACT_NONE);
        ui_press(ui, h == KL_PAGER_NEXT ? kl_pager_next(l.pager) : kl_pager_prev(l.pager));
        g->page = np;
        return set_act(KL_ACT_REDRAW);
    }
    if (!kindle_rect_contains(l.list, x, y))
        return set_act(KL_ACT_NONE);
    int k = (y - l.list.y) / KL_GB_ROW_H;
    int i = g->page * per + k;
    if (k >= per || i >= n)
        return set_act(KL_ACT_NONE);
    kindle_rect_t row = kl_gb_row(&l, k);
    if (g->mode == M_BROWSE) {
        ui_flash(ui, row);
        browse_start(g, &g->browse[i]);
        return set_act(KL_ACT_REDRAW);
    }
    if (i >= g->nres)
        return set_act(KL_ACT_NONE); /* a "no answer" row */
    kindle_rect_t btn = kl_gb_button(row);
    if (x >= btn.x - 8) {
        ui_press(ui, btn);
        kl_action_t a = press_result(g, ui, i, row, 0);
        if (a.type == KL_ACT_NONE && k < GB_ROWS_MAX)
            g->shown[k] = row_state(g, &g->res[i], NULL);
        return a;
    }
    ui_flash(ui, row);
    return details(g, ui, i, row);
}

/* ---- render mode ---------------------------------------------------------------- */

/* Built-in answers for the shots: 12 results across the search sources and one
 * failed source. */
static const char *const render_lines[] = {
    "gutenberg\tPride and Prejudice\tAusten, Jane\ten\tepub\thttps://example.org/1342.epub\t"
    "A novel of manners.\t1342",
    "gutenberg\tEmma\tAusten, Jane\ten\tepub\thttps://example.org/158.epub\t\t158",
    "gutenberg\tPersuasion\tAusten, Jane\ten\tepub\thttps://example.org/105.epub\t\t105",
    "gutenberg\tLady Susan\tAusten, Jane\ten\tepub\thttps://example.org/946.epub\t\t946",
    "wikisource\tSense and Sensibility\tJane Austen\ten\tepub\thttps://example.org/ss.epub\t\tss",
    "wikisource\tAlice in Wonderland\tCarroll, Lewis\ten\tepub\thttps://example.org/alice.epub\t"
    "Alice falls down a rabbit hole into a fantasy world of odd creatures.\talice",
    "elejandria\tOrgullo y prejuicio\tJane Austen\tes\tepub\tkf:elejandria:/libro/orgullo\t\torgullo",
    "wikipedia\tJane Austen\t\ten\tpdf\thttps://example.org/Jane_Austen.pdf\t\tJane_Austen",
    "archive\tThe Complete Novels of Jane Austen, with an Introduction, Notes and a Chronology of "
    "Her Life\tAusten, Jane\ten\tpdf\tkf:archive:complete\t\tcomplete",
    "archive\tNorthanger Abbey\tAusten, Jane\ten\tepub\tkf:archive:northanger\t\tnorthanger",
    "archive\tMansfield Park\tAusten, Jane\t\tepub\tkf:archive:mansfield\t\tmansfield",
    "archive\tThe Watsons\t\t\tfb2\tkf:archive:watsons\t\twatsons",
};

/* A shot of the screen as drawn now, its bars redrawn (a dialog shot before
 * faded them). */
static void render_shot(getbooks_t *g, kl_ui_t *ui, kl_shot_fn shot, void *ctx, const char *name)
{
    statusbar_draw(ui);
    getbooks_draw(g, ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    shot(ui, name, ctx);
}

/* The caller has drawn the status and nav bars (screen SCREEN_GETBOOKS). */
void getbooks_render_shots(getbooks_t *g, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    results_clear(g);
    g->query[0] = '\0';
    g->mode = M_BROWSE;
    fk_sources_load("", g->src_on);
    browse_rebuild(g);
    render_shot(g, ui, shot, ctx, "getbooks-browse");

    int saved[FK_SRC_MAX];
    memcpy(saved, g->src_on, sizeof saved);
    memset(g->src_on, 0, sizeof g->src_on);
    browse_rebuild(g);
    render_shot(g, ui, shot, ctx, "getbooks-no-sources");
    memcpy(g->src_on, saved, sizeof saved);
    browse_rebuild(g);

    kl_strlcpy(g->query, "austen", sizeof g->query);
    g->mode = M_SEARCHING;
    render_shot(g, ui, shot, ctx, "getbooks-searching");

    /* results: an On shelf record (a file of the fixture), Downloading,
     * Queued and Failed rows; "Alice in Wonderland" is in the library */
    g->res = calloc(KL_ARRAY_LEN(render_lines), sizeof *g->res);
    for (size_t i = 0; g->res && i < KL_ARRAY_LEN(render_lines); i++)
        if (fk_result_parse(render_lines[i], &g->res[g->nres]) == 0)
            g->nres++;
    kl_strlcpy(g->fail[0].src, "archive", sizeof g->fail[0].src);
    g->fail[0].code = FK_E_TIMEOUT;
    g->nfail = 1;
    gb_records_add(&g->rec, "gutenberg", "1342", "documents/Pride and Prejudice.epub");
    if (g->nres >= 5) {
        gb_dl_t *d;
        if ((d = dl_add(g, &g->res[1])))
            d->st = B_DOWNLOADING;
        if ((d = dl_add(g, &g->res[2])))
            d->st = B_QUEUED;
        if ((d = dl_add(g, &g->res[4]))) {
            d->st = B_FAILED;
            d->code = FK_E_TIMEOUT;
        }
    }
    g->mode = g->res_mode = M_RESULTS;
    g->page = 0;
    render_shot(g, ui, shot, ctx, "getbooks-results");
    g->page = 1;
    render_shot(g, ui, shot, ctx, "getbooks-results-p2");

    g->page = 0;
    statusbar_draw(ui);
    getbooks_draw(g, ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    if (g->nres > 5) {
        char msg[1024];
        gb_details_text(&g->res[5], 0, msg, sizeof msg);
        ui_dialog_draw(ui, g->res[5].title, msg, "Close", "Get");
    }
    shot(ui, "getbooks-details", ctx);

    /* a Failed row's details: the reason, every time */
    statusbar_draw(ui);
    getbooks_draw(g, ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    if (g->nres > 4) {
        char msg[1024];
        gb_details_text(&g->res[4], FK_E_CERT, msg, sizeof msg);
        ui_dialog_draw(ui, g->res[4].title, msg, "Close", "Retry");
    }
    shot(ui, "getbooks-details-failed", ctx);

    static const struct { gb_net_t s; const char *name; } nets[] = {
        {GB_NET_AIRPLANE, "getbooks-airplane"},
        {GB_NET_WIFI_OFF, "getbooks-wifi-off"},
        {GB_NET_NOT_CONNECTED, "getbooks-not-connected"}};
    g->query[0] = '\0';
    for (size_t i = 0; i < KL_ARRAY_LEN(nets); i++) {
        g->mode = M_NET;
        g->net = nets[i].s;
        render_shot(g, ui, shot, ctx, nets[i].name);
    }

    kl_strlcpy(g->query, "austen", sizeof g->query);
    g->mode = M_RESULTS;
    statusbar_draw(ui);
    getbooks_draw(g, ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    ui_dialog_draw(ui, "Get Books", gb_error_text(FK_E_TLS), "OK", NULL);
    shot(ui, "getbooks-tls-error", ctx);

    statusbar_draw(ui);
    getbooks_draw(g, ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    ui_dialog_draw(ui, "Get Books", gb_error_text(FK_E_CERT), "OK", NULL);
    shot(ui, "getbooks-cert-error", ctx);

    /* leave nothing behind */
    results_clear(g);
    g->ndl = 0;
    g->rec.n = 0;
    g->query[0] = '\0';
    g->mode = M_BROWSE;
    g->page = 0;
}
