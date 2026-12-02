/*
 * setgroup.h — Settings groups: the set_group_t vtable each group module
 * (set_network.c, set_display.c, set_reading.c, set_device.c, set_owner.c,
 * set_system.c) implements, and the drawing helpers every group screen
 * shares.
 *
 * A group screen: Back header (title = group name), then at most 10 rows of
 * SET_ROW_H (80 px) in the content area; it never pages (only lists inside a
 * group do: use ui_pick / ui_text_view / a nested screen with ◀ ▶ and
 * kl_swipe_dir). Row i's centre is (379, 144 + 80*i) on the 758 x 1024
 * screen (test_loop.sh: set_xy i).
 *
 * settings.c owns the main screen and the dispatch: it calls enter() when a
 * group opens, then draw()/handle() until handle() returns KL_ACT_BACK.
 * Each group logs its actions as "settings: <group>: <what>" (lower-case
 * group name) on stderr with the "kindling-launcher: " prefix.
 */
#ifndef KL_SETGROUP_H
#define KL_SETGROUP_H

#include "ui.h"

typedef struct {
    const char *name;          /* main-row label and screen title */
    size_t state_size;         /* >= 1 */
    void (*summary)(void *st, char *buf, size_t n);   /* main-row value; at most one kl_run */
    void (*enter)(void *st);                          /* opened from main: reload state, page 0 */
    void (*draw)(void *st, kl_ui_t *ui);              /* content rect only, no refresh */
    kl_action_t (*handle)(void *st, kl_ui_t *ui, const kindle_event_t *ev); /* KL_ACT_BACK -> main */
    void (*render)(void *st, kl_ui_t *ui, kl_shot_fn shot, void *ctx); /* its shots */
} set_group_t;

extern const set_group_t set_group_network, set_group_display, set_group_reading,
                         set_group_device, set_group_owner, set_group_system;

/* Content area, KL_HEADER_H header, SET_ROW_H rows, KL_PAGER_H pager if pager. */
kl_list_layout_t set_layout(const kl_ui_t *ui, int pager);
/* Clear l->area, then a Back header with title (and subtitle, may be NULL). */
void set_header(kl_ui_t *ui, const kl_list_layout_t *l, const char *title, const char *subtitle);
/* A tap on the header's Back button (the full header height): flashes it; 1/0. */
int  set_back_tapped(kl_ui_t *ui, const kl_list_layout_t *l, const kindle_event_t *ev);
/* Label on the left (font_m; GRAY(8) when !enabled), value (font_s, GRAY(4))
 * and a › chevron on the right; a hairline at the bottom. Clears r first. */
void set_row(kl_ui_t *ui, kindle_rect_t r, const char *label, const char *value, int chevron,
             int enabled);
/* set_row with value "On"/"Off", + " · detail" if detail. */
void set_row_toggle(kl_ui_t *ui, kindle_rect_t r, const char *label, int on, const char *detail,
                    int enabled);
/* Label, then value right-aligned before the [−] [+] buttons (kl_step_minus/plus). */
void set_row_stepper(kl_ui_t *ui, kindle_rect_t r, const char *label, const char *value);
/* Word-wrapped text in r (margins inside), font_s, GRAY(4). Clears r first. */
void set_text_block(kl_ui_t *ui, kindle_rect_t r, const char *text);
/* Push r with a GL16 partial refresh (nothing in render mode). */
void set_row_push(kl_ui_t *ui, kindle_rect_t r);
/* Boxed one-line text in r ("Connecting…"), pushed with DU. */
void set_busy(kl_ui_t *ui, kindle_rect_t r, const char *text);
/* Wait ms while staying responsive to suspend/wake (touches are dropped;
 * returns early on wake). No-op in render mode. */
void set_pause(kl_ui_t *ui, int ms);
kl_action_t set_act(kl_act_type_t t);

/* settings.c: remove the boot flag and reboot into the stock Kindle software
 * (a message instead if the flag can't be removed). No-op in render mode. */
void settings_boot_to_stock(kl_ui_t *ui);

#endif
