/*
 * set_owner.c — Settings > Owner: who to contact if the device is found.
 *
 *   Name               Alej             >     KINDLING_OWNER_NAME
 *   Phone              Not set          >     KINDLING_OWNER_PHONE
 *   Email              Not set          >     KINDLING_OWNER_EMAIL
 *   On the sleep screen: If found, please contact: Alej
 *
 * Values are KL_VAL_TEXT (printable UTF-8, one line, <= 127 bytes), written
 * single-quoted to settings.conf; run scripts never read them. A row opens
 * the text entry (an unset field) or Edit / Remove (a set one: the entry
 * refuses empty text, so Remove is how a field is cleared: KEY='').
 * Every sleep screen ends with the owner band when any field is set
 * (sleepprefs.h kl_owner_line, sleepscreen.c).
 */
#define _GNU_SOURCE
#include "setgroup.h"
#include "setconf.h"
#include "sleepprefs.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

#define OWNER_FIELDS 3
#define OWNER_TEXT_MAX 128 /* KL_VAL_TEXT: <= 127 bytes */

static const struct {
    const char *label, *key, *log;
} fields[OWNER_FIELDS] = {
    {"Name", "KINDLING_OWNER_NAME", "name"},
    {"Phone", "KINDLING_OWNER_PHONE", "phone"},
    {"Email", "KINDLING_OWNER_EMAIL", "email"},
};

typedef struct {
    char v[OWNER_FIELDS][OWNER_TEXT_MAX];
} owner_t;

static void owner_load(owner_t *s)
{
    for (int i = 0; i < OWNER_FIELDS; i++)
        if (kl_setting_get(fields[i].key, s->v[i], sizeof s->v[i]) < 0)
            s->v[i][0] = '\0';
}

static void owner_summary(void *p, char *buf, size_t n)
{
    owner_t *s = p;
    owner_load(s);
    for (int i = 0; i < OWNER_FIELDS; i++)
        if (s->v[i][0]) {
            kl_strlcpy(buf, s->v[i], n);
            return;
        }
    kl_strlcpy(buf, "Not set", n);
}

static void owner_enter(void *p)
{
    owner_load(p);
}

static kindle_rect_t preview_rect(const kl_list_layout_t *l)
{
    kindle_rect_t r = kl_list_row(l, OWNER_FIELDS);
    r.h = 2 * SET_ROW_H;
    return r;
}

static void draw_field(owner_t *s, kl_ui_t *ui, kindle_rect_t r, int i)
{
    set_row(ui, r, fields[i].label, s->v[i][0] ? s->v[i] : "Not set", 1, 1);
}

static void draw_preview(owner_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char line[400], text[480];
    if (kl_owner_line(s->v[0], s->v[1], s->v[2], line, sizeof line) == 0)
        snprintf(text, sizeof text, "On the sleep screen: %s", line);
    else
        snprintf(text, sizeof text,
                 "Set any of these to show \"If found, please contact: \xe2\x80\xa6\" at the "
                 "bottom of the sleep screen.");
    set_text_block(ui, r, text);
}

static void owner_draw(void *p, kl_ui_t *ui)
{
    owner_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_owner.name, NULL);
    for (int i = 0; i < OWNER_FIELDS; i++)
        draw_field(s, ui, kl_list_row(&l, i), i);
    draw_preview(s, ui, preview_rect(&l));
}

static const char *owner_validate(const char *text, void *ctx)
{
    (void)ctx;
    return kl_conf_value_ok(text, KL_VAL_TEXT) ? NULL : "Up to 127 characters, one line";
}

/* Save one field (written before it is shown). 0 / -1 (message shown). */
static int owner_save(owner_t *s, kl_ui_t *ui, int i, const char *value)
{
    if (kl_setting_set(fields[i].key, value, KL_VAL_TEXT) < 0) {
        ui_message(ui, "Owner", "Could not save the setting.", 6000);
        return -1;
    }
    kl_strlcpy(s->v[i], value, sizeof s->v[i]);
    fprintf(stderr, "kindling-launcher: settings: owner: %s %s\n", fields[i].log,
            value[0] ? "set" : "removed");
    return 0;
}

static kl_action_t owner_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    owner_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev))
        return set_act(KL_ACT_BACK);
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int i = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (i < 0 || i >= OWNER_FIELDS)
        return set_act(KL_ACT_NONE);
    ui_flash(ui, kl_list_row(&l, i));
    if (s->v[i][0]) {
        static const char *const labels[] = {"Edit", "Remove", "Cancel"};
        char msg[OWNER_TEXT_MAX + 8];
        snprintf(msg, sizeof msg, "%s", s->v[i]);
        int c = ui_choose(ui, fields[i].label, msg, labels, 3);
        if (c == 1)
            owner_save(s, ui, i, "");
        if (c != 0)
            return set_act(KL_ACT_REDRAW);
    }
    char out[OWNER_TEXT_MAX * 2];
    if (ui_text_entry(ui, fields[i].label, s->v[i], owner_validate, NULL, out, sizeof out) == 1)
        owner_save(s, ui, i, out);
    return set_act(KL_ACT_REDRAW);
}

static void owner_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    owner_enter(p);
    owner_draw(p, ui);
    shot(ui, "settings-owner", ctx);
}

const set_group_t set_group_owner = {
    .name = "Owner",
    .state_size = sizeof(owner_t),
    .summary = owner_summary,
    .enter = owner_enter,
    .draw = owner_draw,
    .handle = owner_handle,
    .render = owner_render,
};
