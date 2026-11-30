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
#include "fsops.h"
#include "library.h"
#include "wpa_conf.h"

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
/* ---- generic screen actions --------------------------------------------- */

typedef enum {
    KL_ACT_NONE = 0,  /* nothing to do */
    KL_ACT_REDRAW,    /* state changed: full redraw */
    KL_ACT_BACK,      /* leave the sub-screen */
    KL_ACT_OPEN_FILE, /* open path with KOReader */
} kl_act_type_t;

typedef struct {
    kl_act_type_t type;
    char path[PATH_MAX];
} kl_action_t;

/* ---- file manager (filemgr.c) ------------------------------------------- */

typedef struct {
    char cwd[PATH_MAX];  /* always inside the storage root */
    kl_entries_t entries;
    int page;
    int loaded;
    int error;           /* errno of the last failed listing, 0 = ok */
    int changed;         /* files were created/deleted: library needs a rescan */
} filemgr_t;

void filemgr_init(filemgr_t *f);
void filemgr_free(filemgr_t *f);
void filemgr_load(filemgr_t *f);
void filemgr_draw(filemgr_t *f, kl_ui_t *ui);
kl_action_t filemgr_handle(filemgr_t *f, kl_ui_t *ui, const kindle_event_t *ev);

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

/* ---- UI context --------------------------------------------------------- */

typedef enum {
    KL_IN_EVENT = 0, /* *ev holds a touch gesture */
    KL_IN_TIMEOUT,   /* timeout_ms elapsed */
    KL_IN_TICK,      /* minute boundary: update the clock */
    KL_IN_WAKE,      /* resumed from suspend (or display needs a full redraw) */
} kl_in_t;

typedef struct kl_ui kl_ui_t;

struct kl_ui {
    kindle_fb_t *fb;
    kindle_font_t *font_l; /* titles, ~30 px */
    kindle_font_t *font_m; /* list rows, ~24 px */
    kindle_font_t *font_s; /* secondary text, ~18 px */
    int w, h;
    int render_only; /* --render-screens: no input, no commands with effects */
    /* Wait for input (provided by main.c). timeout_ms < 0 = no timeout.
     * Handles suspend (draws the sleep screen) internally. */
    kl_in_t (*wait)(kl_ui_t *ui, kindle_event_t *ev, int timeout_ms);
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
    HOME_ACTION_REFRESH,   /* list rescanned: redraw */
} home_action_type_t;

typedef struct {
    home_action_type_t type;
    char filepath[PATH_MAX];
} home_action_t;

typedef struct {
    kl_booklist_t books;
    int page;
    int scanned;
} home_t;

void home_init(home_t *h);
void home_free(home_t *h);
void home_rescan(home_t *h);
kl_list_layout_t home_layout(const kl_ui_t *ui);
void home_draw(home_t *h, kl_ui_t *ui);
home_action_t home_handle_event(home_t *h, kl_ui_t *ui, const kindle_event_t *ev);

/* ---- generic screen actions --------------------------------------------- */

typedef enum {
    KL_ACT_NONE = 0,  /* nothing to do */
    KL_ACT_REDRAW,    /* state changed: full redraw */
    KL_ACT_BACK,      /* leave the sub-screen */
    KL_ACT_OPEN_FILE, /* open path with KOReader */
} kl_act_type_t;

typedef struct {
    kl_act_type_t type;
    char path[PATH_MAX];
} kl_action_t;

/* ---- file manager (filemgr.c) ------------------------------------------- */

typedef struct {
    char cwd[PATH_MAX];  /* always inside the storage root */
    kl_entries_t entries;
    int page;
    int loaded;
    int error;           /* errno of the last failed listing, 0 = ok */
    int changed;         /* files were created/deleted: library needs a rescan */
} filemgr_t;

void filemgr_init(filemgr_t *f);
void filemgr_free(filemgr_t *f);
void filemgr_load(filemgr_t *f);
void filemgr_draw(filemgr_t *f, kl_ui_t *ui);
kl_action_t filemgr_handle(filemgr_t *f, kl_ui_t *ui, const kindle_event_t *ev);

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
