/*
 * libkindle-eink — framebuffer, EPDC refresh, touch and font rendering for
 * the Kindle Paperwhite 2 (i.MX6 SoloLite, mxc_epdc_fb, 758x1024 8bpp).
 *
 * Conventions
 * -----------
 *  - Coordinates are in pixels, origin top-left, x to the right, y down.
 *  - Gray levels are LOGICAL: 0 = black (KINDLE_BLACK), 255 = white
 *    (KINDLE_WHITE). This is the native convention of the PW2's
 *    mxc_epdc_fb at 8bpp with vinfo.grayscale == GRAYSCALE_8BIT (KOReader
 *    only inverts for the legacy "eink_fb" driver, cf. koreader-base
 *    ffi/framebuffer_linux.lua). If the driver reports
 *    GRAYSCALE_8BIT_INVERTED (hardware "night mode", e.g. left behind by a
 *    crashed program) or is the legacy eink_fb, the library inverts on
 *    write/read so callers always use the logical convention.
 *    The panel shows 16 levels; KINDLE_GRAY(n) maps n=0..15 to 0x00..0xFF.
 *  - All drawing is clipped to the screen. Off-screen coordinates,
 *    negative/zero sizes and NULL pointers are silently ignored.
 *  - Nothing appears on the panel until kindle_fb_refresh() is called.
 */
#ifndef KINDLE_EINK_H
#define KINDLE_EINK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Geometry                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int x, y; /* top-left */
    int w, h; /* size; w <= 0 or h <= 0 means empty */
} kindle_rect_t;

/* Intersection of a and b ({0,0,0,0}-sized if disjoint). */
kindle_rect_t kindle_rect_intersect(kindle_rect_t a, kindle_rect_t b);
/* 1 if (x,y) lies inside r (half-open: [x, x+w) x [y, y+h)). */
int kindle_rect_contains(kindle_rect_t r, int x, int y);

/* ------------------------------------------------------------------ */
/* Gray levels                                                         */
/* ------------------------------------------------------------------ */

#define KINDLE_BLACK ((uint8_t)0x00)
#define KINDLE_WHITE ((uint8_t)0xFF)
/* n in 0..15 (panel has 16 levels) -> 0x00, 0x11, ..., 0xFF */
#define KINDLE_GRAY(n) ((uint8_t)(((n) & 0x0F) * 0x11))

/* Mock-display geometry (the PW2 panel). Real devices use the values
 * reported by the driver. */
#define KINDLE_MOCK_WIDTH 758
#define KINDLE_MOCK_HEIGHT 1024

/* ------------------------------------------------------------------ */
/* Refresh modes                                                       */
/* ------------------------------------------------------------------ */

typedef enum {
    KINDLE_REFRESH_GC16 = 0, /* full 16-level, flashes; clean, slow     */
    KINDLE_REFRESH_DU,       /* fast 1-bit (forced monochrome), partial */
    KINDLE_REFRESH_A2,       /* fastest 1-bit, partial, ghosts          */
    KINDLE_REFRESH_GL16,     /* 16-level without flash, partial         */
    KINDLE_REFRESH_AUTO,     /* driver picks (DU or GC16), partial      */
    KINDLE_REFRESH_GC16_FAST,/* fast 16-level ("ui" mode), partial      */
    KINDLE_REFRESH_REAGL,    /* PW2 REAGL (flash-less GL16), FULL       */
    KINDLE_REFRESH_REAGLD,   /* REAGL dithered, FULL                    */
    KINDLE_REFRESH_MODE_COUNT
} kindle_refresh_mode_t;

/* Arguments of the most recent refresh/wait (always recorded; this is
 * what host tests inspect under KINDLE_FB_MOCK). */
typedef struct {
    int count;              /* number of updates actually submitted */
    kindle_rect_t region;   /* clipped region that was submitted */
    kindle_refresh_mode_t mode;
    int full;               /* 1 = UPDATE_MODE_FULL, 0 = PARTIAL */
    uint32_t waveform;      /* WAVEFORM_MODE_* sent to the driver */
    uint32_t flags;         /* EPDC_FLAG_* sent to the driver */
    uint32_t marker;        /* update marker of the last submission */
    uint32_t waited_marker; /* last marker passed to the wait ioctl */
    int wait_count;
} kindle_refresh_record_t;

/* ------------------------------------------------------------------ */
/* Framebuffer                                                         */
/* ------------------------------------------------------------------ */

#define KINDLE_FB_RECENT 8 /* submissions remembered for kindle_fb_wait_recent */

/* Fields are read-only for callers; use the functions below to draw. */
typedef struct kindle_fb {
    int fd;            /* /dev/fb0, or -1 for memory framebuffers */
    uint8_t *mem;      /* mmap base (whole smem) or memory buffer */
    size_t mem_len;
    uint8_t *pixels;   /* top-left visible pixel (mem + yoffset*stride + xoffset) */
    int width, height; /* visible resolution (xres, yres) */
    int stride;        /* bytes per line (finfo.line_length; may exceed width) */
    int bpp;           /* always 8 */
    int invert;        /* 1 if stored values are 255 - logical gray */
    int owns_mem;      /* internal: free()/munmap() on close */
    int is_mmap;       /* internal */
    uint32_t next_marker; /* internal: last marker handed out */
    kindle_refresh_record_t last_refresh;
    /* internal: the last KINDLE_FB_RECENT submissions (marker, CLOCK_MONOTONIC
     * ms), for kindle_fb_wait_recent */
    uint32_t recent_marker[KINDLE_FB_RECENT];
    long long recent_ms[KINDLE_FB_RECENT];
    unsigned recent_next;
} kindle_fb_t;

/* Open the display framebuffer (/dev/fb0, or $KINDLE_FB_DEV).
 * Only 8bpp is supported. Returns NULL (errno set) on failure.
 * Built with -DKINDLE_FB_MOCK: returns a 758x1024 memory framebuffer. */
kindle_fb_t *kindle_fb_open(void);
/* Open a specific fbdev node (under KINDLE_FB_MOCK: same as
 * kindle_fb_open(), path ignored). */
kindle_fb_t *kindle_fb_open_dev(const char *path);
/* In-memory framebuffer (no device, refreshes are only recorded).
 * stride 0 = width. buf NULL = allocated (and freed on close); otherwise
 * buf must hold stride*height bytes and stays owned by the caller. */
kindle_fb_t *kindle_fb_open_mem(int width, int height, int stride, uint8_t *buf);
void kindle_fb_close(kindle_fb_t *fb);

int kindle_fb_width(const kindle_fb_t *fb);
int kindle_fb_height(const kindle_fb_t *fb);
kindle_rect_t kindle_fb_bounds(const kindle_fb_t *fb); /* {0,0,w,h} */

void kindle_fb_pixel(kindle_fb_t *fb, int x, int y, uint8_t gray);
/* Logical gray at (x,y); KINDLE_WHITE when out of bounds. */
uint8_t kindle_fb_get_pixel(const kindle_fb_t *fb, int x, int y);
void kindle_fb_rect(kindle_fb_t *fb, kindle_rect_t r, uint8_t gray);
/* Rectangle border `thickness` px wide, drawn inside r. */
void kindle_fb_rect_outline(kindle_fb_t *fb, kindle_rect_t r, int thickness, uint8_t gray);
/* Rounded rectangle, filled / border `thickness` px wide drawn inside r.
 * radius is clamped to half the smaller side (0 = square corners). Hard
 * edges (no antialiasing), so the shape survives a 1-bit DU refresh. */
void kindle_fb_round_rect(kindle_fb_t *fb, kindle_rect_t r, int radius, uint8_t gray);
void kindle_fb_round_rect_outline(kindle_fb_t *fb, kindle_rect_t r, int radius, int thickness,
                                  uint8_t gray);
/* ---- the controls' look (the on-screen keyboard's visual language) ----
 * Apps draw their controls with these so every screen matches the keyboard:
 * light-gray trays, white keys with a 1 px black outline and 7 px rounded
 * corners, mid-gray secondary controls, black + white label when pressed or
 * selected. Gray fills need a GL16/GC16 refresh: DU is black and white only. */
#define KINDLE_UI_RADIUS 7
#define KINDLE_UI_LINE 1
#define KINDLE_UI_TRAY KINDLE_GRAY(13)      /* 0xDD: tray behind keys */
#define KINDLE_UI_EDGE KINDLE_GRAY(9)       /* hairline on a tray's edge, header rules */
#define KINDLE_UI_SECONDARY KINDLE_GRAY(11) /* 0xBB: secondary control fill */
#define KINDLE_UI_RULE KINDLE_GRAY(12)      /* separator between list rows */
/* A key-shaped control: r filled with `fill` inside KINDLE_UI_RADIUS rounded
 * corners, a KINDLE_UI_LINE black outline. The corners keep what is under. */
void kindle_fb_key(kindle_fb_t *fb, kindle_rect_t r, uint8_t fill);
/* Invert the pixels inside r's rounded rect of radius rad (touch feedback;
 * applying it twice restores r). */
void kindle_fb_invert_round(kindle_fb_t *fb, kindle_rect_t r, int radius);
/* Fade r towards gray for a modal scrim: white -> lo_white, black ->
 * hi_black, linear between (lo_white > hi_black). */
void kindle_fb_fade(kindle_fb_t *fb, kindle_rect_t r, uint8_t hi_black, uint8_t lo_white);
void kindle_fb_hline(kindle_fb_t *fb, int x, int y, int w, uint8_t gray);
void kindle_fb_vline(kindle_fb_t *fb, int x, int y, int h, uint8_t gray);
/* Copy r.w*r.h bytes of logical gray (row stride r.w) to r, clipped. */
void kindle_fb_blit(kindle_fb_t *fb, kindle_rect_t r, const uint8_t *data);
void kindle_fb_clear(kindle_fb_t *fb, uint8_t gray);

/* ------------------------------------------------------------------ */
/* EPDC refresh (kindle-epdc.c)                                        */
/* ------------------------------------------------------------------ */

/* Push region r to the panel. GC16, REAGL and REAGLD use
 * UPDATE_MODE_FULL, everything else PARTIAL. r is clipped to the screen;
 * empty regions are dropped, 1px-thin regions are grown to 2px. */
void kindle_fb_refresh(kindle_fb_t *fb, kindle_rect_t r, kindle_refresh_mode_t mode);
/* Same, with explicit update mode (full: 1 = FULL/flash, 0 = PARTIAL).
 * Returns the update marker, or 0 if nothing was submitted. */
uint32_t kindle_fb_refresh_ex(kindle_fb_t *fb, kindle_rect_t r,
                              kindle_refresh_mode_t mode, int full);
/* Block until the last submitted update has been displayed.
 * Returns 0 on success (or nothing pending), -1 on ioctl error. */
int kindle_fb_wait(kindle_fb_t *fb);
int kindle_fb_wait_marker(kindle_fb_t *fb, uint32_t marker);
/* Wait for marker only while it may still be running: when it was
 * submitted less than max_age_ms ago (one of the last KINDLE_FB_RECENT
 * submissions), block as kindle_fb_wait_marker (the ioctl returns at once
 * for an update that has already completed); otherwise return at once
 * without the ioctl, so a caller passing a bound >= the longest update it
 * submits (e.g. 700 ms for GL16/GC16 page updates) never waits for a
 * completed update and never blocks longer than that update still runs.
 * Returns 0 waited (marker recorded in last_refresh.waited_marker /
 * wait_count, also on memory framebuffers), 1 not waited (too old,
 * unknown, or marker 0), -1 on ioctl error. */
int kindle_fb_wait_recent(kindle_fb_t *fb, uint32_t marker, int max_age_ms);

/* ------------------------------------------------------------------ */
/* Touch input + gestures (kindle-touch.c)                             */
/* ------------------------------------------------------------------ */

typedef enum {
    KINDLE_EVENT_NONE = 0, /* no event (timeout / error) */
    KINDLE_EVENT_TAP,
    KINDLE_EVENT_SWIPE,
    KINDLE_EVENT_LONG_PRESS,
} kindle_event_type_t;

typedef enum {
    KINDLE_SWIPE_UP = 0, /* finger moved towards y = 0 */
    KINDLE_SWIPE_DOWN,
    KINDLE_SWIPE_LEFT,   /* finger moved towards x = 0 */
    KINDLE_SWIPE_RIGHT,
} kindle_swipe_dir_t;

/* Coordinates are display pixels. */
typedef struct {
    kindle_event_type_t type;
    union {
        struct { int x, y; } tap;
        struct { kindle_swipe_dir_t dir; int x1, y1, x2, y2; } swipe;
        struct { int x, y; } long_press;
    };
} kindle_event_t;

/* Gesture thresholds (defaults; adjustable per kindle_gesture_t). */
#define KINDLE_TAP_MAX_MS 300    /* tap: released within ...           */
#define KINDLE_TAP_SLOP_PX 30    /* ... never moving >= 30px from start */
#define KINDLE_SWIPE_MIN_PX 50   /* swipe: > 50px along dominant axis   */
#define KINDLE_LONG_PRESS_MS 500 /* long press: held >= 500ms in slop   */

/* Raw -> display mapping flags (also from env, see
 * kindle_touch_flags_from_env). Applied in this order: swap, then invert. */
#define KINDLE_TOUCH_SWAP_XY 0x1u  /* raw X drives display Y and vice versa */
#define KINDLE_TOUCH_INVERT_X 0x2u /* display x = w-1-x */
#define KINDLE_TOUCH_INVERT_Y 0x4u /* display y = h-1-y */

#define KINDLE_GESTURE_MAX_SLOTS 16

struct input_event; /* <linux/input.h> */

/* Pure gesture state machine: evdev events in, gestures out. Handles MT
 * protocol B (ABS_MT_SLOT / ABS_MT_TRACKING_ID, -1 = lift), protocol A
 * (SYN_MT_REPORT, empty frame = lift) and single touch (ABS_X/ABS_Y +
 * BTN_TOUCH); BTN_TOUCH 0 always counts as lift. Only the first finger
 * of a touch is tracked. Times come from the event timestamps (ms).
 * Fields are internal except the thresholds and raw_x/raw_y. */
typedef struct {
    /* configuration */
    int raw_min_x, raw_max_x, raw_min_y, raw_max_y; /* raw axis ranges */
    int disp_w, disp_h;
    unsigned flags;
    int tap_max_ms, tap_slop_px, swipe_min_px, long_press_ms;
    /* last raw coordinates of the tracked finger (for calibration) */
    int raw_x, raw_y;
    /* evdev decoding */
    int mode_a, mode_b, dropped;
    int slot, primary_slot;
    struct { int active, x, y; } slots[KINDLE_GESTURE_MAX_SLOTS];
    int a_contacts, a_cur_x, a_cur_y, a_has_pos, a_x, a_y;
    int st_x, st_y, st_has_abs, btn_touch, btn_up;
    /* gesture */
    int down, moved, long_fired;
    long long t_down;
    int start_x, start_y, last_x, last_y; /* display coords */
} kindle_gesture_t;

void kindle_gesture_init(kindle_gesture_t *g, int raw_min_x, int raw_max_x,
                         int raw_min_y, int raw_max_y, int disp_w, int disp_h,
                         unsigned flags);
/* Map raw panel coordinates to display coordinates (clamped). */
void kindle_gesture_map(const kindle_gesture_t *g, int raw_x, int raw_y, int *x, int *y);
/* Feed one event. Returns 1 and fills *out if a gesture completed, else 0
 * with out->type = KINDLE_EVENT_NONE. */
int kindle_gesture_feed(kindle_gesture_t *g, const struct input_event *ev,
                        kindle_event_t *out);
/* Emit a pending long press if now_ms (same clock as event timestamps) is
 * past the deadline. Returns 1 if *out was filled. */
int kindle_gesture_tick(kindle_gesture_t *g, long long now_ms, kindle_event_t *out);
/* ms until the pending long-press deadline (>= 0), or -1 if none. */
int kindle_gesture_timeout_ms(const kindle_gesture_t *g, long long now_ms);

/* KINDLE_TOUCH_SWAP_XY / KINDLE_TOUCH_INVERT_X / KINDLE_TOUCH_INVERT_Y env
 * vars: set and not "0"/"" -> flag on. */
unsigned kindle_touch_flags_from_env(void);

typedef struct kindle_touch kindle_touch_t;

/* Find and open the touchscreen: $KINDLE_TOUCH_DEV if set, else scan
 * /dev/input/event* for devices with ABS_MT_POSITION_X or ABS_X,
 * preferring names containing "cyttsp". Raw ranges come from EVIOCGABS;
 * the display size defaults to 758x1024 (see set_display_size); mapping
 * flags come from the environment. NULL on failure. */
kindle_touch_t *kindle_touch_open(void);
kindle_touch_t *kindle_touch_open_dev(const char *path);
void kindle_touch_close(kindle_touch_t *t);
void kindle_touch_set_display_size(kindle_touch_t *t, int w, int h);
int kindle_touch_fd(const kindle_touch_t *t);
const char *kindle_touch_name(const kindle_touch_t *t);
/* The recognizer (to read raw_x/raw_y or tune thresholds). */
kindle_gesture_t *kindle_touch_gesture(kindle_touch_t *t);
/* Wait up to timeout_ms (-1 = forever) for a gesture. Returns 1 (event in
 * *out), 0 (timeout, out->type = NONE) or -1 (error, e.g. device gone). */
int kindle_touch_read_timeout(kindle_touch_t *t, int timeout_ms, kindle_event_t *out);
/* Blocking; returns type KINDLE_EVENT_NONE only on error. */
kindle_event_t kindle_touch_read(kindle_touch_t *t);

/* ------------------------------------------------------------------ */
/* Fonts (kindle-font.c, FreeType2)                                    */
/* ------------------------------------------------------------------ */

typedef struct kindle_font kindle_font_t;

/* All values in pixels. ascent: baseline to top of the line box;
 * descent: baseline to bottom (positive); height_px = ascent + descent
 * (the line height, also returned for empty strings); width_px: advance
 * width of the string (0 for ""), widened to cover any glyph overhang. */
typedef struct {
    int width_px, height_px, ascent, descent;
} kindle_text_metrics_t;

/* Load a TrueType/OpenType font at size_px pixels per em. NULL on error. */
kindle_font_t *kindle_font_load(const char *path, int size_px);
void kindle_font_free(kindle_font_t *f);
kindle_text_metrics_t kindle_font_measure(kindle_font_t *f, const char *text);

/* Draw UTF-8 text. (x, y) is the TOP-LEFT of the line box: the baseline
 * is at y + ascent and glyphs fall within [x, x+width_px) x
 * [y, y+height_px) of kindle_font_measure() (except unusually tall
 * glyphs exceeding the font's ascender/descender).
 * Antialiased coverage is blended onto the existing pixels:
 * out = bg + (gray - bg) * coverage / 255. Clipped to the screen.
 * Invalid UTF-8 renders as U+FFFD; missing glyphs as the font's .notdef. */
void kindle_fb_text(kindle_fb_t *fb, int x, int y, const char *text,
                    kindle_font_t *font, uint8_t gray);
/* Like kindle_fb_text, but never draws beyond x + max_width: text that
 * doesn't fit is cut on a code point boundary and ended with an ellipsis
 * ("…", or "..." if the font lacks it). Returns the width drawn in px
 * (0 if not even the ellipsis fits). */
int kindle_fb_text_clip(kindle_fb_t *fb, int x, int y, const char *text,
                        kindle_font_t *font, uint8_t gray, int max_width);

/* Decode the next UTF-8 code point at *s and advance *s. Returns 0 at the
 * terminating NUL (without advancing) and U+FFFD for invalid, overlong,
 * surrogate or truncated sequences. Errors consume the maximal invalid
 * subpart (WHATWG/Unicode practice: a truncated sequence is one U+FFFD,
 * a bad lead byte is one byte); never reads past the NUL. */
uint32_t kindle_utf8_next(const char **s);

/* ---- On-screen keyboard (kindle-kbd.c) --------------------------------------
 * A QWERTY (ASCII) keyboard drawn over the bottom 3/8 of the screen, with
 * one-shot shift, a numbers/symbols layer, backspace, space and a done key
 * (label chosen by the caller): white rounded keys on a light-gray tray, the
 * special keys mid-gray. Keys are >= 70 px tall on a 1024 px screen (81 on
 * the PW2). UTF-8 text out.
 * The caller owns the text field above the keyboard. */
#define KINDLE_KBD_TEXT_MAX 256
#define KINDLE_KBD_MAX_KEYS 48

typedef enum {
    KINDLE_KEY_CHAR = 0, KINDLE_KEY_SHIFT, KINDLE_KEY_BACKSPACE,
    KINDLE_KEY_LAYER, KINDLE_KEY_SPACE, KINDLE_KEY_DONE
} kindle_key_kind_t;

typedef struct {
    kindle_key_kind_t kind;
    const char *label;  /* what is drawn (upper-case while shift is on) */
    const char *text;   /* KINDLE_KEY_CHAR: the UTF-8 appended; else NULL */
    kindle_rect_t r;
} kindle_key_t;

typedef enum { KINDLE_KBD_LETTERS = 0, KINDLE_KBD_SYMBOLS } kindle_kbd_layer_t;

typedef enum {
    KINDLE_KBD_NONE = 0, /* nothing changed */
    KINDLE_KBD_TEXT,     /* text changed */
    KINDLE_KBD_LAYOUT,   /* layer/shift toggled: key labels differ, redraw */
    KINDLE_KBD_DONE      /* done key pressed */
} kindle_kbd_result_t;

typedef struct {
    kindle_rect_t area;
    kindle_font_t *font;       /* not owned */
    const char *done_label;    /* not copied */
    kindle_kbd_layer_t layer;
    int shift;                 /* one-shot: cleared by the next character */
    char text[KINDLE_KBD_TEXT_MAX];
    size_t max;                /* max bytes of text, < KINDLE_KBD_TEXT_MAX */
    kindle_key_t keys[KINDLE_KBD_MAX_KEYS];
    int nkeys;
} kindle_kbd_t;

/* The bottom 3/8: {0, h - h*3/8, w, h*3/8} (384 px of 1024). */
kindle_rect_t kindle_kbd_area(int screen_w, int screen_h);
/* initial is cut to max bytes (on a code point boundary). */
void kindle_kbd_init(kindle_kbd_t *k, kindle_rect_t area, kindle_font_t *font,
                     const char *initial, size_t max, const char *done_label);
/* Index of the key containing (x, y), or -1 (also for the gaps). */
int kindle_kbd_hit(const kindle_kbd_t *k, int x, int y);
/* Apply a key: state only, no drawing. A character that would push the text
 * past max bytes, or backspace on empty text, returns KINDLE_KBD_NONE.
 * A press that changes the text returns KINDLE_KBD_TEXT (a shifted letter
 * included; check k->shift to see that the labels changed). The shift and
 * layer keys return KINDLE_KBD_LAYOUT. */
kindle_kbd_result_t kindle_kbd_press(kindle_kbd_t *k, int key);
/* Whole keyboard (area filled with the gray tray). No refresh. */
void kindle_kbd_draw(kindle_fb_t *fb, const kindle_kbd_t *k);
void kindle_kbd_draw_key(kindle_fb_t *fb, const kindle_kbd_t *k, int key, int inverted);
/* Tap at (x,y): invert the key + DU refresh of the key only, press, redraw
 * the key normally (DU of the key; GL16 of the key for the gray backspace
 * and done keys, which DU would turn black or white); when the labels change (shift or
 * layer key, KINDLE_KBD_LAYOUT; or a letter while shift is on, which still
 * returns KINDLE_KBD_TEXT) there is no invert: the keyboard area is redrawn
 * and refreshed with one GC16 (flashing, of the area only). Labels are drawn
 * in sizes derived from the key height (font's typeface). Never a
 * full-screen refresh. A tap that hits no key does nothing (KINDLE_KBD_NONE). */
kindle_kbd_result_t kindle_kbd_tap(kindle_kbd_t *k, kindle_fb_t *fb, int x, int y);

/* ---- Sleep screen (kindle-sleep.c) ------------------------------------------
 * Punk graffiti: one slogan of assets/sleep-slogans.txt in big figlet
 * lettering (pre-rendered into kindle-sleep-art.h), drawn black on white
 * with a built-in 1-bit 12x24 cell font (no FreeType, no font file). The
 * launcher and the reader show the next slogan on every suspend; the
 * rotation is shared through a small state file (the index of the slogan
 * shown last, one decimal line). */

/* Number of slogans (>= 1), and slogan i's text (NULL if out of range). */
int kindle_sleep_count(void);
const char *kindle_sleep_slogan(int i);

/* The shared rotation file: $KINDLING_SLEEP_STATE if set, else
 * ${KINDLING_STORAGE:-/mnt/storage}/kindling/sleep-slogan. 0, or -1 if it
 * does not fit in buf. */
int kindle_sleep_state_path(char *buf, size_t n);

/* Advance the rotation and return the index to show now: the one after the
 * index in state_path (NULL = kindle_sleep_state_path()), written back
 * atomically (temp file + rename). The file wins, so the launcher and the
 * reader take turns in one rotation. A missing or unreadable file continues
 * from the index this process returned last (0 at first), so the rotation
 * still advances when the file cannot be written. The directory is never
 * created (storage not mounted: nothing is written). Never fails: always
 * 0 .. kindle_sleep_count() - 1. */
int kindle_sleep_next(const char *state_path);

/* Draw the sleep screen of slogan `slogan` (taken modulo the count) into
 * fb, centred. No refresh: the caller refreshes the whole screen (GC16). */
void kindle_sleep_draw(kindle_fb_t *fb, int slogan);

/* Sleep screen extras (settings: book cover, blank, owner band). */
#define KINDLE_SLEEP_BAND_H 72
/* Draw a full-screen 8-bit binary PGM (P5, maxval 255) of exactly the fb's
 * width x height 1:1. 0, or -1 (NULL/missing file, bad header, wrong size,
 * short data: nothing is drawn). No refresh. */
int kindle_sleep_draw_pgm(kindle_fb_t *fb, const char *path);
/* The owner band: a white KINDLE_SLEEP_BAND_H px band at the bottom with a
 * 2 px black rule on top and `text` centred in `font` (clipped to w - 32,
 * ellipsis). No-op if font or text is NULL or text is empty. No refresh. */
void kindle_sleep_owner_band(kindle_fb_t *fb, kindle_font_t *font, const char *text);

#ifdef __cplusplus
}
#endif

#endif /* KINDLE_EINK_H */
