/*
 * organize.c — the Organize screen: shelves (folders directly in documents/)
 * and their books. Replaces the old Files screen.
 *
 *   Shelves                [+ New shelf] [Rescan]
 *   Comics                          2 books ▸
 *   Science Fiction                 3 books ▸
 *   Unshelved                      10 books ▸
 *
 *   [◀ Back]  Comics                  2 books
 *   [ Rename ]   [ Delete ]   [ Select ]
 *   [cover] Krazy Kat 1922                 19.1 MB
 *           Krazy Kat: The Complete 1922  (title, when it differs)
 *
 * Tap a shelf = its books; tap a book = Move to… / Rename / Delete; Select =
 * a checkbox per row, then Move to… / Delete for all selected. Every change
 * goes through the fsops.h book and shelf operations (confined to the
 * storage, never kindling/) and returns KL_ACT_RESCAN. Only books from the
 * library scan are listed: never kindling/ or non-book files.
 *
 * Paths are copied before every dialog: the dialogs wait for input, and the
 * book list may change meanwhile (a wake rescans it). The cover scheduler
 * never re-sorts it while a shelf view or a dialog is shown (main.c sort_held).
 */
#define _GNU_SOURCE
#include "paths.h"
#include "ui.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NEWSHELF_W 190
#define RESCAN_W 130
#define BAR_GAP 12

static const char MOVE_TO[] = "Move to\xe2\x80\xa6"; /* Move to… */
static const char LQ[] = "\xe2\x80\x9c", RQ[] = "\xe2\x80\x9d"; /* “ ” */

static kl_action_t act(kl_act_type_t t)
{
    kl_action_t a;
    a.type = t;
    a.path[0] = '\0';
    return a;
}

/* ---- selection (by path) ------------------------------------------------ */

static void pick_clear(organize_t *o)
{
    for (int i = 0; i < o->npicked; i++)
        free(o->picked[i]);
    free(o->picked);
    o->picked = NULL;
    o->npicked = 0;
}

static int pick_find(const organize_t *o, const char *path)
{
    for (int i = 0; i < o->npicked; i++)
        if (strcmp(o->picked[i], path) == 0)
            return i;
    return -1;
}

static void pick_set(organize_t *o, const char *path, int on)
{
    int i = pick_find(o, path);
    if (!on && i >= 0) {
        free(o->picked[i]);
        o->picked[i] = o->picked[--o->npicked];
    } else if (on && i < 0) {
        char **v = realloc(o->picked, (size_t)(o->npicked + 1) * sizeof *v);
        if (!v)
            return;
        o->picked = v;
        if ((v[o->npicked] = strdup(path)) != NULL)
            o->npicked++;
    }
}

static void stop_selecting(organize_t *o)
{
    o->selecting = 0;
    pick_clear(o);
    if (o->sel)
        memset(o->sel, 0, (size_t)(o->rows.n > 0 ? o->rows.n : 1));
}

/* ---- loading -------------------------------------------------------------- */

void organize_init(organize_t *o, kl_booklist_t *books, kl_covers_t *covers)
{
    memset(o, 0, sizeof *o);
    o->books = books;
    o->covers = covers;
}

void organize_free(organize_t *o)
{
    kl_shelves_free(&o->shelves);
    kl_view_free(&o->rows);
    free(o->sel);
    o->sel = NULL;
    pick_clear(o);
}

static int shelf_index(const organize_t *o, const char *name)
{
    for (int i = 0; i < o->shelves.n; i++)
        if (strcmp(o->shelves.name[i], name) == 0)
            return i;
    return -1;
}

static const kl_book_t *row_book(const organize_t *o, int row)
{
    if (row < 0 || row >= o->rows.n)
        return NULL;
    return &o->books->v[o->rows.v[row]];
}

void organize_load(organize_t *o)
{
    kl_shelves_free(&o->shelves);
    memset(&o->shelves, 0, sizeof o->shelves);
    if (kl_shelves_load(kl_storage_root(), o->books, &o->shelves) < 0) {
        kl_shelves_free(&o->shelves);
        memset(&o->shelves, 0, sizeof o->shelves);
    }
    if (o->view == ORG_SHELF && o->shelf[0] && shelf_index(o, o->shelf) < 0) {
        o->view = ORG_SHELVES; /* renamed or deleted over scp */
        o->shelf[0] = '\0';
        o->selecting = 0;
    }
    kl_view_free(&o->rows);
    if (o->view == ORG_SHELF &&
        kl_library_filter(o->books, o->shelf[0] ? o->shelf : NULL, !o->shelf[0], "", &o->rows) < 0)
        kl_view_free(&o->rows);
    free(o->sel);
    o->sel = calloc((size_t)(o->rows.n > 0 ? o->rows.n : 1), 1);

    /* the selection follows the books, not the row numbers; books gone drop out */
    char **old = o->picked;
    int nold = o->npicked;
    o->picked = NULL;
    o->npicked = 0;
    if (o->selecting && o->sel) {
        for (int r = 0; r < o->rows.n; r++) {
            const char *p = row_book(o, r)->path;
            for (int i = 0; i < nold; i++)
                if (strcmp(old[i], p) == 0) {
                    o->sel[r] = 1;
                    pick_set(o, p, 1);
                    break;
                }
        }
    }
    for (int i = 0; i < nold; i++)
        free(old[i]);
    free(old);
    fprintf(stderr, "kindling-launcher: organize: shelves %d\n", o->shelves.n);
}

/* ---- geometry --------------------------------------------------------------- */

static kl_list_layout_t shelves_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, KL_PAGER_H, KL_ROW_H);
}

static kindle_rect_t header_rect(const kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    return (kindle_rect_t){c.x, c.y, c.w, KL_HEADER_H};
}

static kindle_rect_t rescan_rect(const kl_ui_t *ui)
{
    kindle_rect_t h = header_rect(ui);
    return (kindle_rect_t){h.x + h.w - KL_MARGIN - RESCAN_W, h.y + 6, RESCAN_W, h.h - 12};
}

static kindle_rect_t newshelf_rect(const kl_ui_t *ui)
{
    kindle_rect_t r = rescan_rect(ui);
    return (kindle_rect_t){r.x - BAR_GAP - NEWSHELF_W, r.y, NEWSHELF_W, r.h};
}

/* A header or bar button's touch area: its whole column of the row (>= 60 px). */
static int hit_column(kindle_rect_t b, kindle_rect_t row, int x, int y)
{
    kindle_rect_t c = {b.x, row.y, b.w, row.h};
    return kindle_rect_contains(c, x, y);
}

static kindle_rect_t bar_rect(const kl_ui_t *ui)
{
    return kl_org_bar(kl_content_rect(ui->w, ui->h));
}

static kindle_rect_t bar_button(const kl_ui_t *ui, int n, int i)
{
    kindle_rect_t b = bar_rect(ui);
    kindle_rect_t in = {b.x + KL_MARGIN, b.y + 6, b.w - 2 * KL_MARGIN, b.h - 12};
    return kl_hsplit(in, n, BAR_GAP, i);
}

static kl_list_layout_t shelf_layout(const kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h), b = bar_rect(ui);
    int top = b.y + b.h;
    kindle_rect_t area = {c.x, top, c.w, c.y + c.h - top};
    return kl_list_layout(area, 0, KL_PAGER_H, KL_THUMB_ROW_H);
}

/* Bar labels of the shelf view: n labels into out[4]. */
static int bar_labels(const organize_t *o, const char **out)
{
    if (o->selecting) {
        out[0] = "All on page";
        out[1] = MOVE_TO;
        out[2] = "Delete";
        out[3] = "Cancel";
        return 4;
    }
    if (!o->shelf[0]) {
        out[0] = "Select";
        return 1;
    }
    out[0] = "Rename";
    out[1] = "Delete";
    out[2] = "Select";
    return 3;
}

/* ---- drawing ------------------------------------------------------------------ */

static const char *books(int n)
{
    return n == 1 ? "book" : "books";
}

static void plural(char *buf, size_t n, int count, const char *one, const char *many)
{
    snprintf(buf, n, "%d %s", count, count == 1 ? one : many);
}

static void draw_shelves(organize_t *o, kl_ui_t *ui)
{
    kl_list_layout_t l = shelves_layout(ui);
    int rows = kl_list_rows(&l), n = o->shelves.n + 1;
    o->page = kl_page_clamp(o->page, n, rows);

    kindle_rect_t hr = header_rect(ui), ns = newshelf_rect(ui);
    ui_header(ui, (kindle_rect_t){hr.x, hr.y, ns.x - hr.x, hr.h}, "Shelves", NULL);
    ui_header_rule(ui, hr);
    ui_button(ui, ns, "+ New shelf", 0);
    ui_button(ui, rescan_rect(ui), "Rescan", 0);

    for (int i = 0; i < rows; i++) {
        int item = o->page * rows + i;
        if (item >= n)
            break;
        kindle_rect_t r = kl_list_row(&l, i);
        int count = item < o->shelves.n ? o->shelves.count[item] : o->shelves.unshelved;
        char meta[48];
        plural(meta, sizeof meta, count, "book \xe2\x96\xb8", "books \xe2\x96\xb8"); /* ▸ */
        int mw = ui_text_width(ui->font_s, meta) + 2 * KL_MARGIN;
        kindle_rect_t mr = {r.x + r.w - mw, r.y, mw, r.h};
        ui_text_in(ui, ui->font_s, mr, KL_MARGIN, KL_ALIGN_RIGHT, meta, KINDLE_GRAY(5));
        kindle_rect_t nr = {r.x, r.y, r.w - mw, r.h};
        ui_text_in(ui, ui->font_m, nr, KL_MARGIN, KL_ALIGN_LEFT,
                   item < o->shelves.n ? o->shelves.name[item] : "Unshelved", KINDLE_BLACK);
        ui_row_rule(ui, r);
    }
    ui_pager(ui, kl_list_pager(&l), o->page, kl_page_count(n, rows));
}

static void draw_check(kl_ui_t *ui, kindle_rect_t box, int on)
{
    /* black and white only: a tap pushes it with DU */
    kindle_fb_rect(ui->fb, box, KINDLE_WHITE);
    kindle_fb_key(ui->fb, box, on ? KINDLE_BLACK : KINDLE_WHITE);
    if (on)
        ui_text_in(ui, ui->font_l, box, 0, KL_ALIGN_CENTER, "\xe2\x9c\x93", KINDLE_WHITE); /* ✓ */
}

/* "Name.epub" -> stem "Name" (buf), ext ".epub" (pointer into name). */
static const char *split_name(const char *name, char *stem, size_t n)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        dot = name + strlen(name);
    size_t len = (size_t)(dot - name);
    if (len >= n)
        len = n - 1;
    memcpy(stem, name, len);
    stem[len] = '\0';
    return dot;
}

static void draw_book_row(organize_t *o, kl_ui_t *ui, kindle_rect_t r, int row)
{
    const kl_book_t *b = row_book(o, row);
    int x = r.x + KL_MARGIN;
    if (o->selecting) {
        kindle_rect_t box = kl_row_check(r);
        draw_check(ui, box, o->sel && o->sel[row]);
        x = box.x + box.w + BAR_GAP;
    }
    kindle_rect_t th = {x, r.y + (r.h - KL_THUMB_H) / 2, KL_THUMB_W, KL_THUMB_H};
    char pgm[PATH_MAX];
    const char *pp = NULL;
    if (b->cover == KL_COVER_READY && b->key[0] && o->covers &&
        covers_pgm_path(o->covers, b->key, pgm, sizeof pgm) == 0)
        pp = pgm;
    ui_cover(ui, th, b, pp);

    char size[32], stem[1024];
    kl_human_size(b->size, size, sizeof size);
    split_name(b->name, stem, sizeof stem);
    int sw = ui_text_width(ui->font_s, size) + 2 * KL_MARGIN;
    kindle_rect_t sr = {r.x + r.w - sw, r.y, sw, r.h};
    ui_text_in(ui, ui->font_s, sr, KL_MARGIN, KL_ALIGN_RIGHT, size, KINDLE_GRAY(5));

    int tx = th.x + th.w + KL_MARGIN, tw = sr.x - tx;
    int lh_m = ui_line_h(ui->font_m), lh_s = ui_line_h(ui->font_s);
    int titled = b->title && b->title[0] && strcmp(b->title, stem) != 0;
    if (titled) {
        int top = r.y + (r.h - lh_m - lh_s) / 2;
        ui_text_at(ui, ui->font_m, tx, top, tw, stem, KINDLE_BLACK);
        ui_text_at(ui, ui->font_s, tx, top + lh_m, tw, b->title, KINDLE_GRAY(5));
    } else {
        ui_text_in(ui, ui->font_m, (kindle_rect_t){tx, r.y, tw, r.h}, 0, KL_ALIGN_LEFT, stem,
                   KINDLE_BLACK);
    }
    ui_row_rule(ui, r);
}

/* Back, the shelf name, and "N books" ("N selected" in Select mode). */
static void draw_shelf_header(organize_t *o, kl_ui_t *ui)
{
    char sub[48];
    if (o->selecting) {
        int k = 0; /* sel[] is what Move to… / Delete act on */
        for (int r = 0; o->sel && r < o->rows.n; r++)
            k += o->sel[r] != 0;
        snprintf(sub, sizeof sub, "%d selected", k);
    } else
        plural(sub, sizeof sub, o->rows.n, "book", "books");
    ui_header_back(ui, header_rect(ui), o->shelf[0] ? o->shelf : "Unshelved", sub);
}

static void draw_shelf(organize_t *o, kl_ui_t *ui)
{
    kl_list_layout_t l = shelf_layout(ui);
    int rows = kl_list_rows(&l), n = o->rows.n;
    o->page = kl_page_clamp(o->page, n, rows);

    draw_shelf_header(o, ui);

    /* the actions as keys on a tray (Select mode's Cancel mid-gray) */
    ui_tray(ui, bar_rect(ui));
    const char *labels[4];
    int nb = bar_labels(o, labels);
    for (int i = 0; i < nb; i++)
        ui_button_on(ui, bar_button(ui, nb, i), labels[i],
                     o->selecting && i == nb - 1 ? KL_BTN_SECONDARY : KL_BTN_PLAIN, KINDLE_UI_TRAY);

    if (n == 0)
        ui_text_in(ui, ui->font_m, kl_list_row(&l, 0), KL_MARGIN, KL_ALIGN_CENTER,
                   "No books on this shelf.", KINDLE_GRAY(5));
    for (int i = 0; i < rows && o->page * rows + i < n; i++)
        draw_book_row(o, ui, kl_list_row(&l, i), o->page * rows + i);
    /* visible books first in the cover queue; the first row ends in front */
    for (int i = rows - 1; o->covers && i >= 0; i--) {
        const kl_book_t *b = row_book(o, o->page * rows + i);
        if (b && (b->cover == KL_COVER_UNKNOWN || b->cover == KL_COVER_QUEUED))
            covers_prefer(o->covers, b->path);
    }
    ui_pager(ui, kl_list_pager(&l), o->page, kl_page_count(n, rows));
}

void organize_covers_changed(organize_t *o, kl_ui_t *ui)
{
    if (o->view == ORG_SHELF) {
        kl_list_layout_t l = shelf_layout(ui);
        int rows = kl_list_rows(&l);
        for (int i = 0; i < rows; i++) {
            const kl_book_t *b = row_book(o, o->page * rows + i);
            if (!b)
                break;
            if (!b->cover_dirty)
                continue;
            kindle_rect_t r = kl_list_row(&l, i);
            ui_clear(ui, r);
            draw_book_row(o, ui, r, o->page * rows + i);
            ui_partial_refresh(ui, r);
        }
    }
    /* Home redraws every tile when it is shown again */
    for (int i = 0; i < o->books->n; i++)
        o->books->v[i].cover_dirty = 0;
}

void organize_draw(organize_t *o, kl_ui_t *ui)
{
    ui_clear(ui, kl_content_rect(ui->w, ui->h));
    if (o->view == ORG_SHELF)
        draw_shelf(o, ui);
    else
        draw_shelves(o, ui);
}

/* ---- operations ----------------------------------------------------------------- */

static int docs_dir(char *out, size_t n)
{
    return kl_snprintf(out, n, "%s/documents", kl_storage_root());
}

/* Destination folder of shelf index i (i == shelves.n: Unshelved = documents/). */
static int dest_dir(const organize_t *o, int i, char *out, size_t n)
{
    if (i < o->shelves.n)
        return kl_snprintf(out, n, "%s/documents/%s", kl_storage_root(), o->shelves.name[i]);
    return docs_dir(out, n);
}

/* Shelf picker; -1 = cancelled or the current shelf, else the index (shelves.n = Unshelved). */
static int pick_shelf(organize_t *o, kl_ui_t *ui)
{
    int n = o->shelves.n + 1;
    const char **items = malloc((size_t)n * sizeof *items);
    if (!items)
        return -1;
    for (int i = 0; i < o->shelves.n; i++)
        items[i] = o->shelves.name[i];
    items[n - 1] = "Unshelved";
    int cur = o->shelf[0] ? shelf_index(o, o->shelf) : n - 1;
    int r = ui_pick(ui, "Move to shelf", items, n, cur);
    free(items);
    return r == cur ? -1 : r;
}

/* Move path into dir; 0, or -1 with errno. Logs and tells the covers. */
static int move_one(organize_t *o, const char *path, const char *dir)
{
    char out[PATH_MAX];
    if (kl_book_move(kl_storage_root(), path, dir, out, sizeof out) < 0) {
        int e = errno;
        fprintf(stderr, "kindling-launcher: organize: move %s: %s\n", path, strerror(e));
        errno = e;
        return -1;
    }
    if (o->covers)
        covers_moved(o->covers, path, out);
    fprintf(stderr, "kindling-launcher: organize: moved %s -> %s\n", path, out);
    return 0;
}

/* The key is taken first (it needs the file), the cover and reading position
 * are forgotten only once the book is really gone. */
static int delete_one(organize_t *o, const char *path)
{
    char key[17] = "";
    if (o->covers && covers_key_of(o->covers, path, key) < 0)
        key[0] = '\0';
    if (kl_book_delete(kl_storage_root(), path) < 0) {
        int e = errno;
        fprintf(stderr, "kindling-launcher: organize: delete %s: %s\n", path, strerror(e));
        errno = e;
        return -1;
    }
    if (o->covers && key[0])
        covers_forget_key(o->covers, path, key);
    fprintf(stderr, "kindling-launcher: organize: deleted %s\n", path);
    return 0;
}

/* 1 if the book at path is still in the list (the target of an action is
 * re-resolved by path after every dialog). */
static int still_listed(const organize_t *o, const char *path)
{
    return kl_library_find(o->books, path) >= 0;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

typedef struct {
    char dir[PATH_MAX];
    char name[1024]; /* current file name */
    const char *ext;
} rename_ctx_t;

static const char *rename_check(const char *text, void *ctx)
{
    rename_ctx_t *c = ctx;
    char stem[1024], full[1100];
    kl_strlcpy(stem, text, sizeof stem);
    kl_name_trim(stem);
    const char *p = kl_book_stem_problem(stem);
    if (p)
        return p;
    if (kl_snprintf(full, sizeof full, "%s%s", stem, c->ext) < 0)
        return "That name is too long.";
    if ((p = kl_name_problem(full)) != NULL)
        return p;
    if (kl_dir_has_ci(c->dir, full, c->name) != 0)
        return "A book with that name already exists.";
    return NULL;
}

typedef struct {
    char docs[PATH_MAX];
    const char *except; /* the shelf being renamed, or NULL */
} shelf_ctx_t;

static const char *shelf_check(const char *text, void *ctx)
{
    shelf_ctx_t *c = ctx;
    char name[256];
    kl_strlcpy(name, text, sizeof name);
    kl_name_trim(name);
    const char *p = kl_shelf_name_problem(name);
    if (p)
        return p;
    /* no documents/ yet: kl_shelf_create makes it, nothing can clash */
    if (access(c->docs, F_OK) == 0 && kl_dir_has_ci(c->docs, name, c->except) != 0)
        return "A shelf or file with that name already exists.";
    return NULL;
}

/* A short reason for the dialogs (the log keeps strerror). */
const char *organize_reason(int e)
{
    switch (e) {
    case EXDEV:
        return "it is on another part of the storage (books outside documents/ can't be shelved)";
    case EROFS:
        return "the storage is read-only right now";
    case EBUSY:
        return "the storage is busy (connected to a computer?)";
    case ENOENT:
        return "it is gone (rescan)";
    case EEXIST:
        return "that name is taken";
    case EPERM:
    case EACCES:
        return "not allowed here";
    case ENOSPC:
        return "the storage is full";
    default:
        return strerror(e);
    }
}

static void failed_msg(kl_ui_t *ui, const char *title, const char *what, const char *name, int e)
{
    char m[PATH_MAX + 160];
    snprintf(m, sizeof m, "Could not %s %s: %s.", what, name, organize_reason(e));
    ui_message(ui, title, m, 10000);
}

static kl_action_t book_actions(organize_t *o, kl_ui_t *ui, const kl_book_t *b)
{
    /* copies: the list may be re-sorted while a dialog waits */
    char path[PATH_MAX], name[1024], stem[1024], disp[1024], size[32], msg[1100];
    kl_strlcpy(path, b->path, sizeof path);
    kl_strlcpy(name, b->name, sizeof name);
    kl_book_display(b, disp, sizeof disp);
    kl_human_size(b->size, size, sizeof size);
    snprintf(msg, sizeof msg, "%s \xc2\xb7 %s", disp, size);

    const char *const labels[] = {MOVE_TO, "Rename", "Delete", "Cancel"};
    int choice = ui_choose(ui, name, msg, labels, 4);
    if (choice >= 0 && choice <= 2 && !still_listed(o, path))
        return act(KL_ACT_RESCAN); /* gone meanwhile (rescan on wake) */
    switch (choice) {
    case 0: {
        int i = pick_shelf(o, ui);
        char dir[PATH_MAX];
        if (i < 0 || dest_dir(o, i, dir, sizeof dir) < 0)
            return act(KL_ACT_REDRAW);
        if (!still_listed(o, path))
            return act(KL_ACT_RESCAN);
        if (move_one(o, path, dir) < 0)
            failed_msg(ui, "Move failed", "move", name, errno);
        return act(KL_ACT_RESCAN);
    }
    case 1: {
        static rename_ctx_t c; /* PATH_MAX: off the stack */
        const char *slash = strrchr(path, '/');
        size_t dl = slash ? (size_t)(slash - path) : 0;
        if (dl >= sizeof c.dir)
            return act(KL_ACT_REDRAW);
        memcpy(c.dir, path, dl);
        c.dir[dl] = '\0';
        kl_strlcpy(c.name, name, sizeof c.name);
        c.ext = split_name(c.name, stem, sizeof stem);
        char out[1024], newpath[PATH_MAX];
        if (ui_text_entry(ui, "Rename book", stem, rename_check, &c, out, sizeof out) != 1)
            return act(KL_ACT_REDRAW);
        if (!still_listed(o, path))
            return act(KL_ACT_RESCAN);
        kl_name_trim(out);
        if (strcmp(out, stem) == 0)
            return act(KL_ACT_REDRAW);
        if (kl_book_rename(kl_storage_root(), path, out, newpath, sizeof newpath) < 0) {
            int e = errno;
            fprintf(stderr, "kindling-launcher: organize: rename %s: %s\n", path, strerror(e));
            failed_msg(ui, "Rename failed", "rename", name, e);
            return act(KL_ACT_RESCAN);
        }
        if (o->covers)
            covers_moved(o->covers, path, newpath);
        fprintf(stderr, "kindling-launcher: organize: renamed %s -> %s\n", path, newpath);
        return act(KL_ACT_RESCAN);
    }
    case 2: {
        char m[sizeof disp + 120];
        snprintf(m, sizeof m, "Delete %s%s%s (%s)? This cannot be undone.", LQ, disp, RQ, size);
        if (ui_confirm(ui, "Delete book", m, "Cancel", "Delete") != 1)
            return act(KL_ACT_REDRAW);
        if (!still_listed(o, path))
            return act(KL_ACT_RESCAN);
        if (delete_one(o, path) < 0)
            failed_msg(ui, "Delete failed", "delete", name, errno);
        return act(KL_ACT_RESCAN);
    }
    default:
        return act(KL_ACT_REDRAW);
    }
}

/* Paths of the selected books (malloc'd array of malloc'd strings). */
static char **selected_paths(const organize_t *o, int *n, uint64_t *total)
{
    char **v = calloc((size_t)(o->rows.n > 0 ? o->rows.n : 1), sizeof *v);
    *n = 0;
    *total = 0;
    if (!v)
        return NULL;
    for (int r = 0; r < o->rows.n; r++) {
        if (!o->sel || !o->sel[r])
            continue;
        const kl_book_t *b = row_book(o, r);
        if (!(v[*n] = strdup(b->path)))
            break;
        *total += b->size;
        (*n)++;
    }
    return v;
}

static void free_paths(char **v, int n)
{
    for (int i = 0; i < n; i++)
        free(v[i]);
    free(v);
}

static kl_action_t select_move(organize_t *o, kl_ui_t *ui)
{
    int n;
    uint64_t total;
    char **v = selected_paths(o, &n, &total);
    if (!v || n == 0) {
        free_paths(v, n);
        ui_message(ui, "Move to shelf", "Tap books to select them first.", 5000);
        return act(KL_ACT_REDRAW);
    }
    int i = pick_shelf(o, ui);
    char dir[PATH_MAX];
    if (i < 0 || dest_dir(o, i, dir, sizeof dir) < 0) {
        free_paths(v, n);
        return act(KL_ACT_REDRAW);
    }
    char note[300];
    snprintf(note, sizeof note, "%d %s to %s", n, books(n),
             i < o->shelves.n ? o->shelves.name[i] : "Unshelved");
    ui_notice(ui, "Moving\xe2\x80\xa6", note);
    int ok = 0, err = 0;
    const char *bad = NULL;
    for (int k = 0; k < n; k++) {
        if (!still_listed(o, v[k]))
            errno = ENOENT;
        else if (move_one(o, v[k], dir) == 0) {
            ok++;
            continue;
        }
        if (!bad) {
            err = errno;
            bad = v[k];
        }
    }
    if (bad) {
        char m[PATH_MAX + 200];
        snprintf(m, sizeof m, "Moved %d of %d %s. Could not move %s: %s.", ok, n, books(n),
                 base_name(bad), organize_reason(err));
        ui_message(ui, "Move to shelf", m, 10000);
    }
    free_paths(v, n);
    stop_selecting(o);
    return act(KL_ACT_RESCAN);
}

/* name, cut to at most max bytes on a UTF-8 character boundary, "…" added when cut. */
static void clip_name(const char *name, size_t max, char *out, size_t n)
{
    size_t len = strlen(name);
    if (len <= max) {
        kl_strlcpy(out, name, n);
        return;
    }
    while (max > 0 && ((unsigned char)name[max] & 0xC0) == 0x80)
        max--;
    snprintf(out, n, "%.*s\xe2\x80\xa6", (int)max, name);
}

void organize_delete_msg(char *const *paths, int n, uint64_t total, char *out, size_t sz)
{
    char size[32], nm[64];
    kl_human_size(total, size, sizeof size);
    int len = snprintf(out, sz, "Delete %d %s (%s)? This cannot be undone.", n, books(n), size);
    for (int i = 0; i < n && i < 3 && len >= 0 && (size_t)len < sz; i++) {
        clip_name(base_name(paths[i]), 40, nm, sizeof nm);
        len += snprintf(out + len, sz - (size_t)len, "\n%s%s%s", LQ, nm, RQ);
    }
    if (n > 3 && len >= 0 && (size_t)len < sz)
        snprintf(out + len, sz - (size_t)len, "\nand %d more", n - 3);
}

static kl_action_t select_delete(organize_t *o, kl_ui_t *ui)
{
    int n;
    uint64_t total;
    char **v = selected_paths(o, &n, &total);
    if (!v || n == 0) {
        free_paths(v, n);
        ui_message(ui, "Delete", "Tap books to select them first.", 5000);
        return act(KL_ACT_REDRAW);
    }
    char m[PATH_MAX + 200];
    organize_delete_msg(v, n, total, m, sizeof m);
    if (ui_confirm(ui, "Delete books", m, "Cancel", "Delete") != 1) {
        free_paths(v, n);
        return act(KL_ACT_REDRAW);
    }
    snprintf(m, sizeof m, "%d %s", n, books(n));
    ui_notice(ui, "Deleting\xe2\x80\xa6", m);
    int ok = 0, err = 0;
    const char *bad = NULL;
    for (int k = 0; k < n; k++) {
        if (!still_listed(o, v[k]))
            errno = ENOENT;
        else if (delete_one(o, v[k]) == 0) {
            ok++;
            continue;
        }
        if (!bad) {
            err = errno;
            bad = v[k];
        }
    }
    if (bad) {
        snprintf(m, sizeof m, "Deleted %d of %d %s. Could not delete %s: %s.", ok, n, books(n),
                 base_name(bad), organize_reason(err));
        ui_message(ui, "Delete", m, 10000);
    }
    free_paths(v, n);
    stop_selecting(o);
    return act(KL_ACT_RESCAN);
}

static kl_action_t new_shelf(kl_ui_t *ui)
{
    static shelf_ctx_t c;
    if (docs_dir(c.docs, sizeof c.docs) < 0)
        return act(KL_ACT_REDRAW);
    c.except = NULL;
    char name[256];
    if (ui_text_entry(ui, "New shelf", "", shelf_check, &c, name, sizeof name) != 1)
        return act(KL_ACT_REDRAW);
    kl_name_trim(name);
    if (kl_shelf_create(kl_storage_root(), name) < 0) {
        int e = errno;
        fprintf(stderr, "kindling-launcher: organize: shelf create %s: %s\n", name, strerror(e));
        failed_msg(ui, "New shelf", "create the shelf", name, e);
        return act(KL_ACT_RESCAN);
    }
    fprintf(stderr, "kindling-launcher: organize: shelf create %s\n", name);
    return act(KL_ACT_RESCAN);
}

static kl_action_t rename_shelf(organize_t *o, kl_ui_t *ui)
{
    static shelf_ctx_t c;
    char old[sizeof o->shelf], name[256];
    kl_strlcpy(old, o->shelf, sizeof old);
    if (docs_dir(c.docs, sizeof c.docs) < 0)
        return act(KL_ACT_REDRAW);
    c.except = old;
    if (ui_text_entry(ui, "Rename shelf", old, shelf_check, &c, name, sizeof name) != 1)
        return act(KL_ACT_REDRAW);
    kl_name_trim(name);
    if (strcmp(name, old) == 0)
        return act(KL_ACT_REDRAW);
    if (kl_shelf_rename(kl_storage_root(), old, name) < 0) {
        int e = errno;
        fprintf(stderr, "kindling-launcher: organize: shelf rename %s: %s\n", old, strerror(e));
        failed_msg(ui, "Rename shelf", "rename the shelf", old, e);
        return act(KL_ACT_RESCAN);
    }
    /* keep the cover index entries of the shelf's books */
    char from[PATH_MAX], to[PATH_MAX];
    size_t fl = 0;
    if (o->covers && kl_snprintf(from, sizeof from, "%s/%s/", c.docs, old) == 0) {
        fl = strlen(from);
        for (int i = 0; i < o->books->n; i++) {
            const char *p = o->books->v[i].path;
            if (strncmp(p, from, fl) == 0 &&
                kl_snprintf(to, sizeof to, "%s/%s/%s", c.docs, name, p + fl) == 0)
                covers_moved(o->covers, p, to);
        }
    }
    fprintf(stderr, "kindling-launcher: organize: shelf rename %s -> %s\n", old, name);
    kl_strlcpy(o->shelf, name, sizeof o->shelf);
    return act(KL_ACT_RESCAN);
}

/* kl_shelf_delete_cb: the cover index follows every moved book. */
static void shelf_moved(const char *oldpath, const char *newpath, void *ctx)
{
    organize_t *o = ctx;
    if (o->covers)
        covers_moved(o->covers, oldpath, newpath);
    fprintf(stderr, "kindling-launcher: organize: moved %s -> %s\n", oldpath, newpath);
}

static kl_action_t delete_shelf(organize_t *o, kl_ui_t *ui)
{
    char name[sizeof o->shelf], m[600];
    kl_strlcpy(name, o->shelf, sizeof name);
    int n = o->rows.n;
    snprintf(m, sizeof m, "Delete the shelf %s%s%s? Its %d %s to Unshelved. No book is deleted.", LQ,
             name, RQ, n, n == 1 ? "book moves" : "books move");
    if (ui_confirm(ui, "Delete shelf", m, "Cancel", "Delete") != 1)
        return act(KL_ACT_REDRAW);
    snprintf(m, sizeof m, "Moving the books of %s%s%s to Unshelved.", LQ, name, RQ);
    ui_notice(ui, "Deleting shelf\xe2\x80\xa6", m);
    kl_shelf_del_t res = {0, 0, 0, 0};
    if (kl_shelf_delete_cb(kl_storage_root(), name, &res, shelf_moved, o) < 0) {
        int e = errno;
        fprintf(stderr, "kindling-launcher: organize: shelf delete %s: %s\n", name, strerror(e));
        failed_msg(ui, "Delete shelf", "delete the shelf", name, e);
        return act(KL_ACT_RESCAN);
    }
    fprintf(stderr, "kindling-launcher: organize: shelf delete %s kept %d (moved %d, failed %d)\n", name,
            res.kept_files, res.moved, res.failed);
    o->view = ORG_SHELVES;
    o->shelf[0] = '\0';
    stop_selecting(o);
    if (res.failed > 0) {
        int t = res.moved + res.failed;
        snprintf(m, sizeof m, "Moved %d of %d %s to Unshelved. %d could not be moved (see the log), "
                              "so the shelf stays.", res.moved, t, books(t), res.failed);
        ui_message(ui, "Shelf kept", m, 15000);
    } else if (res.kept_files > 0) {
        snprintf(m, sizeof m, "Moved %d %s to Unshelved. kept: %d other %s, see over scp", res.moved,
                 books(res.moved), res.kept_files, res.kept_files == 1 ? "file" : "files");
        ui_message(ui, "Shelf kept", m, 15000);
    }
    return act(KL_ACT_RESCAN);
}

/* ---- input ------------------------------------------------------------------------ */

static kl_action_t page_to(organize_t *o, int np)
{
    if (np == o->page)
        return act(KL_ACT_NONE);
    o->page = np;
    return act(KL_ACT_REDRAW);
}

static kl_action_t handle_shelves(organize_t *o, kl_ui_t *ui, int x, int y)
{
    kl_list_layout_t l = shelves_layout(ui);
    int rows = kl_list_rows(&l), n = o->shelves.n + 1;
    kindle_rect_t hr = header_rect(ui);
    if (hit_column(newshelf_rect(ui), hr, x, y)) {
        ui_press(ui, newshelf_rect(ui));
        return new_shelf(ui);
    }
    if (hit_column(rescan_rect(ui), hr, x, y)) {
        ui_press(ui, rescan_rect(ui));
        fprintf(stderr, "kindling-launcher: organize: rescan\n");
        return act(KL_ACT_RESCAN);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph != KL_PAGER_NONE)
        return page_to(o, kl_page_clamp(o->page + (ph == KL_PAGER_NEXT ? 1 : -1), n, rows));
    int row = kl_list_row_hit(&l, x, y);
    int item = row >= 0 ? o->page * rows + row : -1;
    if (item < 0 || item >= n)
        return act(KL_ACT_NONE);
    ui_flash(ui, kl_list_row(&l, row));
    kl_strlcpy(o->shelf, item < o->shelves.n ? o->shelves.name[item] : "", sizeof o->shelf);
    o->view = ORG_SHELF;
    o->page = 0;
    stop_selecting(o);
    organize_load(o);
    return act(KL_ACT_REDRAW);
}

static kl_action_t handle_shelf(organize_t *o, kl_ui_t *ui, int x, int y)
{
    kl_list_layout_t l = shelf_layout(ui);
    int rows = kl_list_rows(&l), n = o->rows.n;
    kindle_rect_t hr = header_rect(ui);
    kindle_rect_t back = kl_back_button(hr);
    if (hit_column(back, hr, x, y)) {
        ui_press(ui, back);
        o->view = ORG_SHELVES;
        o->shelf[0] = '\0';
        o->page = 0;
        stop_selecting(o);
        organize_load(o);
        return act(KL_ACT_REDRAW);
    }
    const char *labels[4];
    int nb = bar_labels(o, labels);
    for (int i = 0; i < nb; i++) {
        kindle_rect_t b = bar_button(ui, nb, i);
        if (!hit_column(b, bar_rect(ui), x, y))
            continue;
        ui_press(ui, b);
        if (o->selecting) {
            if (i == 0) { /* all on page */
                for (int k = 0; k < rows && o->page * rows + k < n; k++) {
                    int r = o->page * rows + k;
                    if (o->sel)
                        o->sel[r] = 1;
                    pick_set(o, row_book(o, r)->path, 1);
                }
                return act(KL_ACT_REDRAW);
            }
            if (i == 1)
                return select_move(o, ui);
            if (i == 2)
                return select_delete(o, ui);
            stop_selecting(o);
            return act(KL_ACT_REDRAW);
        }
        if (i == nb - 1) { /* Select */
            stop_selecting(o);
            o->selecting = 1;
            return act(KL_ACT_REDRAW);
        }
        return i == 0 ? rename_shelf(o, ui) : delete_shelf(o, ui);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph != KL_PAGER_NONE)
        return page_to(o, kl_page_clamp(o->page + (ph == KL_PAGER_NEXT ? 1 : -1), n, rows));
    int row = kl_list_row_hit(&l, x, y);
    int item = row >= 0 ? o->page * rows + row : -1;
    if (item < 0 || item >= n)
        return act(KL_ACT_NONE);
    const kl_book_t *b = row_book(o, item);
    if (o->selecting) {
        int on = !(o->sel && o->sel[item]);
        if (o->sel)
            o->sel[item] = (unsigned char)on;
        pick_set(o, b->path, on);
        kindle_rect_t box = kl_row_check(kl_list_row(&l, row));
        draw_check(ui, box, on);
        draw_shelf_header(o, ui); /* the "N selected" count */
        if (!ui->render_only) {
            kindle_fb_refresh(ui->fb, box, KINDLE_REFRESH_DU);
            kindle_fb_refresh(ui->fb, header_rect(ui), KINDLE_REFRESH_GL16);
        }
        return act(KL_ACT_NONE);
    }
    ui_flash(ui, kl_list_row(&l, row));
    return book_actions(o, ui, b);
}

kl_action_t organize_handle(organize_t *o, kl_ui_t *ui, const kindle_event_t *ev)
{
    if (ev->type == KINDLE_EVENT_SWIPE) {
        int d = (ev->swipe.dir == KINDLE_SWIPE_LEFT || ev->swipe.dir == KINDLE_SWIPE_UP) ? 1 : -1;
        kl_list_layout_t l = o->view == ORG_SHELF ? shelf_layout(ui) : shelves_layout(ui);
        int rows = kl_list_rows(&l);
        int n = o->view == ORG_SHELF ? o->rows.n : o->shelves.n + 1;
        return page_to(o, kl_page_clamp(o->page + d, n, rows));
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return act(KL_ACT_NONE);
    if (o->view == ORG_SHELF)
        return handle_shelf(o, ui, ev->tap.x, ev->tap.y);
    return handle_shelves(o, ui, ev->tap.x, ev->tap.y);
}
