/*
 * ui.h — shared types of kindling-launcher: the UI context, drawing
 * helpers, the input wait primitive and the per-screen interfaces.
 *
 * Gray: 0 = black, 255 = white. Refresh policy: screen/page changes use a
 * full GC16 refresh; small feedback (button/row highlight) uses DU; the
 * status bar clock tick uses a partial GL16 refresh of the bar only.
 */
#ifndef KL_UI_H
#define KL_UI_H

#include <limits.h>

#include "kindle-eink.h"
#include "layout.h"
#include "covers.h"
#include "fsops.h"
#include "library.h"
#include "wpa_conf.h"

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
#endif

/* ---- UI context --------------------------------------------------------- */

typedef enum {
    KL_IN_EVENT = 0, /* *ev holds a touch gesture */
    KL_IN_TIMEOUT,   /* timeout_ms elapsed */
    KL_IN_TICK,      /* minute boundary: update the clock */
    KL_IN_WAKE,      /* resumed from suspend (or display needs a full redraw) */
    KL_IN_COVERS,    /* background covers changed (only while ui->want_covers) */
} kl_in_t;

typedef struct kl_ui kl_ui_t;

struct kl_ui {
    kindle_fb_t *fb;
    kindle_font_t *font_l; /* titles, ~30 px */
    kindle_font_t *font_m; /* list rows, ~24 px */
    kindle_font_t *font_s; /* secondary text, ~18 px */
    kindle_font_t *font_xs; /* thumbnail labels, ~14 px; may be NULL */
    int w, h;
    int render_only; /* --render-screens: no input, no commands with effects */
    /* Wait for input (provided by main.c). timeout_ms < 0 = no timeout.
     * Handles suspend (draws the sleep screen) internally. */
    kl_in_t (*wait)(kl_ui_t *ui, kindle_event_t *ev, int timeout_ms);
    int want_covers; /* set by the main loop around its wait: KL_IN_COVERS wanted */
    /* Around sys_reboot (main.c; may be NULL): failed = 0 before it (stop
     * background work), 1 if it returned (undo that). */
    void (*reboot)(kl_ui_t *ui, int failed);
    void *app; /* main.c state */
};

/* ---- drawing helpers (ui.c) -------------------------------------------- */

typedef enum { KL_ALIGN_LEFT, KL_ALIGN_CENTER, KL_ALIGN_RIGHT } kl_align_t;

/* Text vertically centred in r, clipped (with ellipsis) to r's width minus
 * padding. Returns drawn width. */
int ui_text_in(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, int pad, kl_align_t a,
               const char *text, uint8_t gray);
/* Text at (x,y) top-left, clipped to max_w. */
int ui_text_at(kl_ui_t *ui, kindle_font_t *f, int x, int y, int max_w, const char *text,
               uint8_t gray);
int ui_text_width(kindle_font_t *f, const char *text);
int ui_line_h(kindle_font_t *f);
/* Draw word-wrapped text inside r (top-aligned), honours '\n'. Returns the
 * y below the last line. */
int ui_text_wrap(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, const char *text, uint8_t gray);

/* Button: 2px black outline (inverted = black fill, white label). */
void ui_button(kl_ui_t *ui, kindle_rect_t r, const char *label, int inverted);
/* Invert the pixels of r and push them with a DU refresh (touch feedback). */
void ui_flash(kl_ui_t *ui, kindle_rect_t r);
/* Header bar of a content area: title on the left, optional back button. */
void ui_header(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *subtitle);
/* Header with a "Back" button on the left (kl_back_button()). */
void ui_header_back(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *subtitle);
/* Pager row: [ < ]  Page x / y  [ > ] (buttons drawn only when usable). */
void ui_pager(kl_ui_t *ui, kindle_rect_t r, int page, int pages);
void ui_nav(kl_ui_t *ui, screen_t active);
void ui_clear(kl_ui_t *ui, kindle_rect_t r);
void ui_full_refresh(kl_ui_t *ui);
void ui_partial_refresh(kl_ui_t *ui, kindle_rect_t r);

/* Draw a modal dialog over the current screen (does not refresh). button
 * labels may be NULL (one-button / no-button dialog). */
void ui_dialog_draw(kl_ui_t *ui, const char *title, const char *msg, const char *left,
                    const char *right);
/* Run a two-button modal dialog. Returns 1 (right/confirm), 0 (left/cancel)
 * or 0 on timeout (timeout_ms < 0 = none). The caller redraws afterwards. */
int ui_confirm(kl_ui_t *ui, const char *title, const char *msg, const char *cancel,
               const char *ok);
/* Show a message until tapped or timeout_ms elapses. */
void ui_message(kl_ui_t *ui, const char *title, const char *msg, int timeout_ms);
/* Full-screen notice (e.g. "Rebooting…"), GC16. */
void ui_notice(kl_ui_t *ui, const char *title, const char *msg);
/* Sleep screen shown while suspended. */
void ui_draw_sleep(kl_ui_t *ui);

/* Stacked-button choice dialog (n <= 6). Returns the index, or -1 (tap outside,
 * timeout, wake). The caller redraws afterwards. */
int ui_choose(kl_ui_t *ui, const char *title, const char *msg, const char *const *labels, int n);
/* Full-screen paged list with a Back header; items[current] is marked "(here)"
 * (current < 0: none). Returns the index, or -1 (Back, timeout, wake). */
int ui_pick(kl_ui_t *ui, const char *title, const char *const *items, int n, int current);

/* ---- covers (tiles.c) ---------------------------------------------------- */

/* Box r is a cover box (KL_COVER_W x KL_COVER_H) or a thumbnail
 * (KL_THUMB_W x KL_THUMB_H). Typographic cover: white, 2 px frame, title,
 * author, format label; a thumbnail gets the frame and format label only. */
void ui_typo_cover(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *author,
                   kl_format_t fmt);
/* The cover image (a PGM, scaled down with kl_gray_scale when larger than r),
 * or the typographic cover when pgm_path is NULL or unreadable. */
void ui_cover(kl_ui_t *ui, kindle_rect_t r, const kl_book_t *b, const char *pgm_path);

/* ---- text entry (entry.c) ------------------------------------------------ */

typedef const char *(*ui_validate_fn)(const char *text, void *ctx); /* NULL = accept */
/* Full-screen text entry with the on-screen keyboard. validate (may be NULL) is
 * asked for the trimmed text when OK is tapped; a returned message is shown
 * under the field and entry goes on. 1 = accepted (trimmed text in out),
 * 0 = cancelled (Cancel, timeout, wake). */
int ui_text_entry(kl_ui_t *ui, const char *title, const char *initial, ui_validate_fn validate,
                  void *ctx, char *out, size_t n);
/* Render mode: draw the entry screen with k's text and msg; no refresh. */
void ui_text_entry_draw(kl_ui_t *ui, const char *title, kindle_kbd_t *k, const char *msg);

/* ---- status bar (statusbar.c) ------------------------------------------ */

typedef struct {
    int battery;  /* -1 unknown */
    int charging; /* 0/1 */
    int wifi;     /* -1 down, 0..4 bars */
    char clock[8];
} kl_statusbar_info_t;

/* Gather battery (powerd status file, sysfs fallback), WiFi and clock. */
void statusbar_collect(kl_statusbar_info_t *info);
void statusbar_draw_info(kl_ui_t *ui, const kl_statusbar_info_t *info);
/* Collect + draw (no refresh). */
void statusbar_draw(kl_ui_t *ui);
/* Redraw and push just the bar with a partial GL16 refresh. */
void statusbar_update(kl_ui_t *ui);

/* ---- home screen (home.c) ---------------------------------------------- */

typedef enum {
    HOME_ACTION_NONE = 0,
    HOME_ACTION_OPEN_FILE, /* filepath set */
    HOME_ACTION_NEXT_PAGE, /* page advanced: redraw */
    HOME_ACTION_PREV_PAGE, /* page went back: redraw */
    HOME_ACTION_REFRESH,   /* tab, tab page or search changed: redraw */
} home_action_type_t;

typedef struct {
    home_action_type_t type;
    char filepath[PATH_MAX];
} home_action_t;

/* Home: shelf tabs (All + one per shelf with books), the search box, a 3 x 3
 * cover grid of the selected tab's books and a pager. It only shows and opens
 * books: no delete, no move, no long-press actions (that is Organize). */
typedef struct {
    kl_booklist_t books;
    kl_covers_t *covers;        /* borrowed (main.c), may be NULL */
    int scanned;
    char **tabs; int ntabs;     /* shelves with >= 1 book, natural order */
    int tab;                    /* 0 = All, i = tabs[i-1] */
    int tab_page;
    int tab_follow;             /* set by home_refilter: next draw shows tab's page */
    char query[128];            /* "" = no search */
    kl_view_t view;             /* filtered book indices */
    int page;
} home_t;

void home_init(home_t *h, kl_covers_t *covers);
void home_free(home_t *h);
/* kl_library_scan + covers_attach + home_refilter; logs "library: N books". */
void home_rescan(home_t *h);
/* Rebuild the tabs (keep the selected tab by name, else All) and the view. */
void home_refilter(home_t *h);
/* Only the view: the selected tab's books matching h->query (tabs unchanged). */
void home_filter_view(home_t *h);
void home_draw(home_t *h, kl_ui_t *ui);
home_action_t home_handle_event(home_t *h, kl_ui_t *ui, const kindle_event_t *ev);
/* Redraw the visible tiles whose book has cover_dirty set, GL16 each; clear
 * every book's flag. */
void home_covers_changed(home_t *h, kl_ui_t *ui);
/* The search box in row s (Home and typing): text (or "Search…" when empty),
 * the end of it when too long, and the ✕ when clear is set. Row cleared
 * first; no refresh. */
void home_draw_search_field(kl_ui_t *ui, kindle_rect_t s, const char *text, int clear);

/* ---- search as you type (search.c) -------------------------------------- */

#define KL_SEARCH_DEBOUNCE_MS 300
/* Modal: keyboard up (done_label "Done"), strip of matches with thumbnails.
 * Returns OPEN_FILE (tapped a match; keyboard closed), or REFRESH (Done: h->query
 * kept and the grid shows the filtered tab; ✕: query cleared). */
home_action_t home_search(home_t *h, kl_ui_t *ui);
void home_draw_typing(home_t *h, kl_ui_t *ui, kindle_kbd_t *k, int strip_page); /* no refresh */

/* ---- generic screen actions --------------------------------------------- */

typedef enum {
    KL_ACT_NONE = 0,  /* nothing to do */
    KL_ACT_REDRAW,    /* state changed: full redraw */
    KL_ACT_BACK,      /* leave the sub-screen */
    KL_ACT_OPEN_FILE, /* open path with KOReader */
    KL_ACT_RESCAN,    /* files changed: rescan the library, reload Organize, redraw */
} kl_act_type_t;

typedef struct {
    kl_act_type_t type;
    char path[PATH_MAX];
} kl_action_t;

/* ---- Organize (organize.c) ----------------------------------------------- */

/* Organize: the shelves (folders in documents/) with their book counts, then
 * Unshelved; a shelf's books as a paged list with thumbnails. Book actions
 * (Move to…, Rename, Delete), Select mode, new/rename/delete shelf, all
 * through fsops.h. Only books are ever listed: never kindling/ or other files. */
typedef enum { ORG_SHELVES = 0, ORG_SHELF } org_view_t;
typedef struct {
    org_view_t view;
    char shelf[256];        /* open shelf name; "" = Unshelved */
    kl_shelves_t shelves;
    kl_view_t rows;         /* books of the open shelf (indices into *books) */
    unsigned char *sel;     /* per row, select mode */
    int selecting, page;
    kl_booklist_t *books;   /* borrowed: &home.books */
    kl_covers_t *covers;    /* borrowed */
    /* private: the selection by path (row indices go stale on a re-sort) */
    char **picked;
    int npicked;
} organize_t;

void organize_init(organize_t *o, kl_booklist_t *books, kl_covers_t *covers);
void organize_free(organize_t *o);
/* Shelves + rows of the open shelf (shelf gone -> ORG_SHELVES); keeps the
 * selection by path. Logs "organize: shelves N". */
void organize_load(organize_t *o);
void organize_draw(organize_t *o, kl_ui_t *ui);
/* Redraw the visible rows whose book has cover_dirty set, GL16 each; clear
 * every book's flag (Home redraws all its tiles when shown again). */
void organize_covers_changed(organize_t *o, kl_ui_t *ui);
/* KL_ACT_RESCAN after every change on disk, KL_ACT_REDRAW, or KL_ACT_NONE. */
kl_action_t organize_handle(organize_t *o, kl_ui_t *ui, const kindle_event_t *ev);
/* The Select → Delete question: count, total size, the first three file names
 * (each cut to 40 bytes), "and N more". */
void organize_delete_msg(char *const *paths, int n, uint64_t total, char *out, size_t sz);

/* ---- WiFi screen (wifiscreen.c) ------------------------------------------ */

typedef struct {
    int loaded;
    int running; /* wpa_supplicant reachable */
    kl_wpa_status_t st;
    kl_wpa_saved_t saved[16];
    int nsaved;
    kl_wpa_scan_t scan[32];
    int nscan;
    int page;
} wifiscreen_t;

void wifiscreen_refresh(wifiscreen_t *w);
void wifiscreen_draw(wifiscreen_t *w, kl_ui_t *ui);
kl_action_t wifiscreen_handle(wifiscreen_t *w, kl_ui_t *ui, const kindle_event_t *ev);
/* "How to add this protected network" dialog. */
void wifiscreen_secured_help(kl_ui_t *ui, const kl_wpa_scan_t *sc);

/* ---- settings (settings.c) ------------------------------------------------ */

typedef enum { SET_MAIN = 0, SET_WIFI, SET_SYSINFO } settings_sub_t;

typedef struct {
    settings_sub_t sub;
    wifiscreen_t wifi;
    int loaded;
    int frontlight;        /* 0..100, -1 unknown */
    long sleep;            /* seconds, 0 = never */
    int ssh;               /* 1 on, 0 off, -1 unknown */
    char wifi_summary[96];
} settings_t;

void settings_init(settings_t *s);
/* Re-read frontlight, sleep timeout, SSH and WiFi state. */
void settings_load(settings_t *s);
/* --render-screens: draw the USB (0) / boot-to-stock (1) dialog. */
void settings_render_dialog(kl_ui_t *ui, int which);
void settings_draw(settings_t *s, kl_ui_t *ui);
kl_action_t settings_handle(settings_t *s, kl_ui_t *ui, const kindle_event_t *ev);

#endif
