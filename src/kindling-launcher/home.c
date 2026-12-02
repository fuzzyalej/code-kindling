/*
 * home.c — the Home screen: every readable book under the storage root (see
 * library.h for the scan rules) as a 3 x 3 cover grid, one tab per shelf.
 *
 *   tabs    All + one per shelf with books (natural order); they page
 *           sideways with ◂ / ▸ arrow tabs, never scroll
 *   search  "Search…", or the query with a ✕ clear; tapping it opens the
 *           search (search.c)
 *   grid    3 x 3 tiles: cover (image or typographic) + name under it
 *   connect "Connect to computer", only when home_t.usb_button (USB usage =
 *           Files without host detection, charger plugged in); the grid
 *           gives up KL_ROW_H for it
 *   pager   Prev / Page x / y / Next
 *
 * Input: tap a tile = open the book; tap a tab = show that shelf; swipe
 * left/up = next page, right/down = previous page (the pager does the same).
 * Home only shows and opens books: no delete, no move, no long-press actions.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TILES (KL_GRID_COLS * KL_GRID_ROWS)
#define TAB_PAD 20 /* label padding on each side of a tab */
#define TAB_INSET (KL_MARGIN - 3) /* tabs row inset; a pill is 3 px inside its tab */

static const char ARROW_L[] = "\xe2\x97\x82"; /* ◂ */
static const char ARROW_R[] = "\xe2\x96\xb8"; /* ▸ */

void home_init(home_t *h, kl_covers_t *covers)
{
    memset(h, 0, sizeof *h);
    h->covers = covers;
}

static void tabs_free(home_t *h)
{
    for (int i = 0; i < h->ntabs; i++)
        free(h->tabs[i]);
    free(h->tabs);
    h->tabs = NULL;
    h->ntabs = 0;
}

void home_free(home_t *h)
{
    kl_view_free(&h->view);
    tabs_free(h);
    kl_library_free(&h->books);
}

void home_filter_view(home_t *h)
{
    kl_view_free(&h->view);
    if (kl_library_filter(&h->books, h->tab > 0 ? h->tabs[h->tab - 1] : NULL, 0, h->query,
                          &h->view) < 0)
        kl_view_free(&h->view);
}

void home_refilter(home_t *h)
{
    char keep[PATH_MAX] = "";
    if (h->tab > 0 && h->tab <= h->ntabs)
        kl_strlcpy(keep, h->tabs[h->tab - 1], sizeof keep);
    tabs_free(h);
    h->tab = 0;

    kl_shelves_t sh;
    if (kl_shelves_load(kl_storage_root(), &h->books, &sh) >= 0 && sh.n > 0) {
        h->tabs = malloc((size_t)sh.n * sizeof *h->tabs);
        for (int i = 0; h->tabs && i < sh.n; i++) {
            if (sh.count[i] < 1)
                continue;
            char *s = strdup(sh.name[i]);
            if (!s)
                break;
            h->tabs[h->ntabs++] = s;
            if (keep[0] && strcmp(s, keep) == 0)
                h->tab = h->ntabs;
        }
    }
    kl_shelves_free(&sh);
    h->tab_follow = 1; /* tabs may have moved: show the selected tab's page */

    home_filter_view(h);
}

void home_rescan(home_t *h)
{
    kl_library_scan(kl_storage_root(), &h->books);
    if (h->covers)
        covers_attach(h->covers, &h->books);
    h->scanned = 1;
    fprintf(stderr, "kindling-launcher: library: %d books%s\n", h->books.n,
            h->books.truncated ? " (truncated)" : "");
    home_refilter(h);
}

/* ---- tabs geometry ---------------------------------------------------------- */

typedef struct {
    int n;       /* tabs incl. All */
    int *w;      /* width of each tab */
    int *starts; /* first tab of each page */
    int pages;
} tabgeom_t;

static const char *tab_label(const home_t *h, int i)
{
    return i == 0 ? "All" : h->tabs[i - 1];
}

/* The tabs inside the tab row: inset so the first pill lines up with the
 * search box below (tabs_hit gives the insets to the end tabs). */
static kindle_rect_t tabs_row(kindle_rect_t row)
{
    kindle_rect_t r = {row.x + TAB_INSET, row.y, row.w - 2 * TAB_INSET, row.h};
    return r;
}

static int tabgeom(const home_t *h, kl_ui_t *ui, kindle_rect_t row, tabgeom_t *g)
{
    g->n = h->ntabs + 1;
    g->w = malloc((size_t)g->n * sizeof *g->w);
    g->starts = malloc((size_t)g->n * sizeof *g->starts);
    if (!g->w || !g->starts) {
        free(g->w);
        free(g->starts);
        g->w = g->starts = NULL;
        g->pages = 0;
        return -1;
    }
    for (int i = 0; i < g->n; i++) {
        int w = ui_text_width(ui->font_m, tab_label(h, i)) + 2 * TAB_PAD;
        g->w[i] = w < KL_TAB_ARROW_W ? KL_TAB_ARROW_W : w > KL_TAB_MAX_W ? KL_TAB_MAX_W : w;
    }
    g->pages = kl_tabs_paginate(g->w, g->n, row.w, KL_TAB_ARROW_W, g->starts, g->n);
    return 0;
}

static void tabgeom_free(tabgeom_t *g)
{
    free(g->w);
    free(g->starts);
}

static int page_clamp(int p, int pages)
{
    return p < 0 ? 0 : p >= pages ? pages - 1 : p;
}

/* Tab rect of tab i on page p (i must be on that page). */
static kindle_rect_t tab_rect(const tabgeom_t *g, kindle_rect_t row, int p, int i)
{
    int x = row.x + (p > 0 ? KL_TAB_ARROW_W : 0);
    for (int k = g->starts[p]; k < i; k++)
        x += g->w[k];
    kindle_rect_t r = {x, row.y, g->w[i], row.h};
    return r;
}

static int page_end(const tabgeom_t *g, int p)
{
    return p + 1 < g->pages ? g->starts[p + 1] : g->n;
}

static kindle_rect_t arrow_rect(kindle_rect_t row, int right)
{
    kindle_rect_t r = {right ? row.x + row.w - KL_TAB_ARROW_W : row.x, row.y, KL_TAB_ARROW_W,
                       row.h};
    return r;
}

/* The selected tab is a black pill (the keyboard's pressed look), the others
 * plain labels. */
static void draw_tab(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, const char *label, int on)
{
    kindle_rect_t p = {r.x + 3, r.y, r.w - 6, r.h};
    ui_pill(ui, f, p, label, on, KINDLE_WHITE);
}

static void draw_tabs(home_t *h, kl_ui_t *ui, kindle_rect_t row)
{
    tabgeom_t g;
    if (tabgeom(h, ui, row, &g) < 0)
        return;
    if (h->tab_follow) {
        for (int q = 0; q < g.pages; q++)
            if (h->tab >= g.starts[q] && h->tab < page_end(&g, q))
                h->tab_page = q;
        h->tab_follow = 0;
    }
    h->tab_page = page_clamp(h->tab_page, g.pages);
    int p = h->tab_page, e = page_end(&g, p);
    for (int i = g.starts[p]; i < e; i++)
        draw_tab(ui, ui->font_m, tab_rect(&g, row, p, i), tab_label(h, i), i == h->tab);
    if (p > 0)
        draw_tab(ui, ui->font_l, arrow_rect(row, 0), ARROW_L, 0);
    if (e < g.n)
        draw_tab(ui, ui->font_l, arrow_rect(row, 1), ARROW_R, 0);
    tabgeom_free(&g);
}

/* Tab under (x,y): 0..ntabs, -2 = left arrow, -3 = right arrow, -1 = none. */
static int tabs_hit(home_t *h, kl_ui_t *ui, kindle_rect_t row, int x, int y)
{
    /* the TAB_INSET margins at the screen's edges count as the end tabs */
    if (y >= row.y && y < row.y + row.h && x >= row.x - TAB_INSET && x < row.x + row.w + TAB_INSET)
        x = x < row.x ? row.x : x >= row.x + row.w ? row.x + row.w - 1 : x;
    if (!kindle_rect_contains(row, x, y))
        return -1;
    tabgeom_t g;
    if (tabgeom(h, ui, row, &g) < 0)
        return -1;
    int p = page_clamp(h->tab_page, g.pages), e = page_end(&g, p), hit = -1;
    if (p > 0 && kindle_rect_contains(arrow_rect(row, 0), x, y))
        hit = -2;
    else if (e < g.n && kindle_rect_contains(arrow_rect(row, 1), x, y))
        hit = -3;
    else
        for (int i = g.starts[p]; i < e && hit < 0; i++)
            if (kindle_rect_contains(tab_rect(&g, row, p, i), x, y))
                hit = i;
    if (hit == -2 || hit == -3)
        h->tab_page = p + (hit == -2 ? -1 : 1);
    tabgeom_free(&g);
    return hit;
}

/* ---- search box --------------------------------------------------------------- */

static kindle_rect_t search_box(kindle_rect_t s)
{
    kindle_rect_t b = {s.x + KL_MARGIN, s.y + 8, s.w - 2 * KL_MARGIN, s.h - 16};
    return b;
}

void home_draw_search_field(kl_ui_t *ui, kindle_rect_t s, const char *text, int clear)
{
    kindle_rect_t b = search_box(s);
    kindle_fb_rect(ui->fb, s, KINDLE_WHITE);
    kindle_fb_round_rect_outline(ui->fb, b, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
    kindle_rect_t t = b;
    if (clear) {
        kindle_rect_t c = kl_search_clear(s);
        t.w = c.x - b.x;
        ui_text_in(ui, ui->font_m, c, 0, KL_ALIGN_CENTER, "\xe2\x9c\x95", KINDLE_BLACK); /* ✕ */
    }
    if (!text[0]) {
        ui_text_in(ui, ui->font_m, t, 16, KL_ALIGN_LEFT, "Search\xe2\x80\xa6", KINDLE_GRAY(6));
        return;
    }
    const char *p = text; /* too long: show its end (typing appends there) */
    while (*p && ui_text_width(ui->font_m, p) > t.w - 32) {
        const char *q = p;
        if (!kindle_utf8_next(&q))
            break;
        p = q;
    }
    ui_text_in(ui, ui->font_m, t, 16, KL_ALIGN_LEFT, p, KINDLE_BLACK);
}

/* ---- layout ---------------------------------------------------------------------- */

/* kl_home_layout, minus the connect row when the button is shown. */
static kl_home_layout_t layout(const home_t *h, const kl_ui_t *ui, kindle_rect_t *connect)
{
    kl_home_layout_t l = kl_home_layout(ui->w, ui->h);
    kindle_rect_t c = {0, 0, 0, 0};
    if (h->usb_button && l.grid.h > 3 * KL_ROW_H) {
        l.grid.h -= KL_ROW_H;
        c = (kindle_rect_t){KL_MARGIN, l.grid.y + l.grid.h, ui->w - 2 * KL_MARGIN, KL_ROW_H};
    }
    if (connect)
        *connect = c;
    return l;
}

/* ---- grid ------------------------------------------------------------------------ */

static kl_book_t *tile_book(home_t *h, int i)
{
    int idx = h->page * TILES + i;
    if (i < 0 || i >= TILES || idx >= h->view.n)
        return NULL;
    return &h->books.v[h->view.v[idx]];
}

static void draw_tile(home_t *h, kl_ui_t *ui, kindle_rect_t cell, const kl_book_t *b)
{
    char pgm[PATH_MAX];
    const char *pp = NULL;
    if (b->cover == KL_COVER_READY && b->key[0] && h->covers &&
        covers_pgm_path(h->covers, b->key, pgm, sizeof pgm) == 0)
        pp = pgm;
    ui_cover(ui, kl_tile_cover(cell), b, pp);
    char name[512];
    ui_text_in(ui, ui->font_s, kl_tile_title(cell), 0, KL_ALIGN_CENTER,
               kl_book_display(b, name, sizeof name), KINDLE_BLACK);
}

static void clear_dirty(home_t *h)
{
    for (int i = 0; i < h->books.n; i++)
        h->books.v[i].cover_dirty = 0;
}

void home_draw(home_t *h, kl_ui_t *ui)
{
    if (!h->scanned)
        home_rescan(h);
    kindle_rect_t connect;
    kl_home_layout_t l = layout(h, ui, &connect);
    ui_clear(ui, kl_content_rect(ui->w, ui->h));
    if (connect.w > 0)
        ui_button(ui, connect, "Connect to computer", 0);

    h->page = kl_page_clamp(h->page, h->view.n, TILES);
    int pages = kl_page_count(h->view.n, TILES);

    draw_tabs(h, ui, tabs_row(l.tabs));
    home_draw_search_field(ui, l.search, h->query, h->query[0] != '\0');

    if (h->books.n == 0) {
        kindle_rect_t m = kl_inset(l.grid, KL_MARGIN);
        ui_text_wrap(ui, ui->font_m, m,
                     "No books found.\n\n"
                     "Copy EPUB, PDF, CBZ, CBR, DJVU, MOBI, FB2 or TXT files to the "
                     "documents folder with scp, or reboot to stock and use USB. "
                     "New books appear on their own.",
                     KINDLE_GRAY(3));
    } else if (h->view.n == 0 && h->query[0]) {
        char msg[256];
        snprintf(msg, sizeof msg, "No books match \xe2\x80\x9c%s\xe2\x80\x9d.", h->query);
        ui_text_wrap(ui, ui->font_m, kl_inset(l.grid, KL_MARGIN), msg, KINDLE_GRAY(3));
    } else {
        for (int i = 0; i < TILES; i++) {
            const kl_book_t *b = tile_book(h, i);
            if (!b)
                break;
            draw_tile(h, ui, kl_grid_cell(l.grid, KL_GRID_COLS, KL_GRID_ROWS, i), b);
        }
        /* visible books first in the cover queue; the first tile ends in front */
        for (int i = TILES - 1; h->covers && i >= 0; i--) {
            const kl_book_t *b = tile_book(h, i);
            if (b && (b->cover == KL_COVER_UNKNOWN || b->cover == KL_COVER_QUEUED))
                covers_prefer(h->covers, b->path);
        }
    }
    clear_dirty(h); /* every book is drawn up to date from here on */
    ui_pager(ui, l.pager, h->page, pages);
}

void home_covers_changed(home_t *h, kl_ui_t *ui)
{
    kl_home_layout_t l = layout(h, ui, NULL);
    for (int i = 0; i < TILES; i++) {
        const kl_book_t *b = tile_book(h, i);
        if (!b)
            break;
        if (!b->cover_dirty)
            continue;
        kindle_rect_t cell = kl_grid_cell(l.grid, KL_GRID_COLS, KL_GRID_ROWS, i);
        ui_clear(ui, cell);
        draw_tile(h, ui, cell, b);
        ui_partial_refresh(ui, cell);
    }
    clear_dirty(h);
}

/* ---- input ------------------------------------------------------------------------ */

static home_action_t act(home_action_type_t t)
{
    home_action_t a;
    a.type = t;
    a.filepath[0] = '\0';
    return a;
}

static home_action_t page_by(home_t *h, int delta)
{
    int np = kl_page_clamp(h->page + delta, h->view.n, TILES);
    if (np == h->page)
        return act(HOME_ACTION_NONE);
    h->page = np;
    return act(delta > 0 ? HOME_ACTION_NEXT_PAGE : HOME_ACTION_PREV_PAGE);
}

home_action_t home_handle_event(home_t *h, kl_ui_t *ui, const kindle_event_t *ev)
{
    kindle_rect_t connect;
    kl_home_layout_t l = layout(h, ui, &connect);
    if (ev->type == KINDLE_EVENT_SWIPE) {
        switch (ev->swipe.dir) {
        case KINDLE_SWIPE_LEFT:
        case KINDLE_SWIPE_UP:
            return page_by(h, +1);
        case KINDLE_SWIPE_RIGHT:
        case KINDLE_SWIPE_DOWN:
            return page_by(h, -1);
        }
        return act(HOME_ACTION_NONE);
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return act(HOME_ACTION_NONE);
    int x = ev->tap.x, y = ev->tap.y;

    int t = tabs_hit(h, ui, tabs_row(l.tabs), x, y);
    if (t == -2 || t == -3)
        return act(HOME_ACTION_REFRESH); /* tab page changed */
    if (t >= 0) {
        h->tab = t;
        h->page = 0;
        home_refilter(h);
        return act(HOME_ACTION_REFRESH);
    }
    if (kindle_rect_contains(l.search, x, y)) {
        if (h->query[0] && kindle_rect_contains(kl_search_clear(l.search), x, y)) {
            h->query[0] = '\0';
            h->page = 0;
            home_refilter(h);
            return act(HOME_ACTION_REFRESH);
        }
        return home_search(h, ui);
    }

    if (connect.w > 0 && kindle_rect_contains(connect, x, y)) {
        ui_press(ui, connect);
        return act(HOME_ACTION_USB_CONNECT);
    }

    kl_pager_hit_t ph = kl_pager_hit(l.pager, x, y);
    if (ph == KL_PAGER_PREV)
        return page_by(h, -1);
    if (ph == KL_PAGER_NEXT)
        return page_by(h, +1);

    int cell = kl_grid_hit(l.grid, KL_GRID_COLS, KL_GRID_ROWS, x, y);
    const kl_book_t *b = tile_book(h, cell);
    if (b) {
        ui_flash(ui, kl_grid_cell(l.grid, KL_GRID_COLS, KL_GRID_ROWS, cell));
        home_action_t a = act(HOME_ACTION_OPEN_FILE);
        kl_strlcpy(a.filepath, b->path, sizeof a.filepath);
        return a;
    }
    return act(HOME_ACTION_NONE);
}
