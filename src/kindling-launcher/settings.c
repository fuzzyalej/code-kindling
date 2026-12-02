/*
 * settings.c — the Settings main screen and the dispatch to its six groups.
 *
 *   Settings                         Code Kindling <version>
 *   Network     WiFi: Home · SSH on                      >
 *   Display     Light 40%                                >
 *   Reading                                              >
 *   Device      82% · 14:05                              >
 *   Owner       Not set                                  >
 *   System      Code Kindling <version>                  >
 *   ─────────────────────────────────────────────────────
 *   [ Reboot ]                   [ Boot to stock Kindle ]
 *
 * Each group is a set_group_t (setgroup.h) in its own set_<group>.c with
 * private state (settings_t.st[i], callocated here); the summaries are the
 * groups' own. Logs "settings: main" when the main screen is (re)entered and
 * "settings: group <Name>" when a group opens.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "setgroup.h"
#include "system.h"
#include "ui.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const set_group_t *const groups[SET_GROUP_COUNT] = {
    [SET_G_NETWORK] = &set_group_network, [SET_G_DISPLAY] = &set_group_display,
    [SET_G_READING] = &set_group_reading, [SET_G_DEVICE] = &set_group_device,
    [SET_G_OWNER] = &set_group_owner,     [SET_G_SYSTEM] = &set_group_system,
};

#define STOCK_MSG                                                                   \
    "Restart into the original Kindle software? To come back, create "             \
    "kindling/boot.flag on the Kindle's USB drive and restart."

static void log_main(void)
{
    fprintf(stderr, "kindling-launcher: settings: main\n");
}

void settings_init(settings_t *s)
{
    s->group = -1;
    for (int i = 0; i < SET_GROUP_COUNT; i++) {
        s->st[i] = calloc(1, groups[i]->state_size ? groups[i]->state_size : 1);
        if (!s->st[i]) {
            fprintf(stderr, "kindling-launcher: settings: out of memory\n");
            exit(1); /* at startup only; runit restarts us */
        }
    }
}

void settings_reset(settings_t *s)
{
    s->group = -1;
    log_main();
}

void settings_open_group(settings_t *s, int group)
{
    if (group < 0 || group >= SET_GROUP_COUNT) {
        settings_reset(s);
        return;
    }
    groups[group]->enter(s->st[group]);
    s->group = group;
    fprintf(stderr, "kindling-launcher: settings: group %s\n", groups[group]->name);
}

static void draw_main(settings_t *s, kl_ui_t *ui)
{
    kindle_rect_t c = kl_content_rect(ui->w, ui->h);
    ui_clear(ui, c);
    char v[160];
    snprintf(v, sizeof v, "Code Kindling %s", kl_version());
    ui_header(ui, (kindle_rect_t){c.x, c.y, c.w, KL_HEADER_H}, "Settings", v);
    for (int i = 0; i < SET_GROUP_COUNT; i++) {
        v[0] = '\0';
        groups[i]->summary(s->st[i], v, sizeof v);
        set_row(ui, kl_set_main_row(ui->w, ui->h, i), groups[i]->name, v, 1, 1);
    }
    /* the two buttons as keys on a tray, above the nav bar's */
    kindle_rect_t b0 = kl_set_main_button(ui->w, ui->h, 0);
    kindle_rect_t nav = kl_nav_rect(ui->w, ui->h);
    ui_tray(ui, (kindle_rect_t){0, b0.y - 8, ui->w, nav.y - (b0.y - 8)});
    ui_button_on(ui, b0, "Reboot", KL_BTN_PLAIN, KINDLE_UI_TRAY);
    ui_button_on(ui, kl_set_main_button(ui->w, ui->h, 1), "Boot to stock Kindle", KL_BTN_PLAIN,
                 KINDLE_UI_TRAY);
}

void settings_draw(settings_t *s, kl_ui_t *ui)
{
    if (s->group >= 0 && s->group < SET_GROUP_COUNT)
        groups[s->group]->draw(s->st[s->group], ui);
    else
        draw_main(s, ui);
}

/* ---- Reboot / Boot to stock ---- */

static void reboot_now(kl_ui_t *ui)
{
    if (ui->reboot)
        ui->reboot(ui, 0);
    sys_reboot();
    if (ui->reboot)
        ui->reboot(ui, 1); /* still here: the reboot failed */
}

static void do_reboot(kl_ui_t *ui)
{
    ui_notice(ui, "Rebooting\xe2\x80\xa6", "Code Kindling will start again in a moment.");
    if (!ui->render_only)
        reboot_now(ui);
}

/* Also used by Settings > System > USB file transfer (set_system.c). */
void settings_boot_to_stock(kl_ui_t *ui)
{
    if (ui->render_only)
        return;
    if (sys_disable_boot_flag() < 0) {
        char m[200];
        snprintf(m, sizeof m, "Could not remove kindling/boot.flag: %s. Not rebooting.", strerror(errno));
        ui_message(ui, "Boot to stock", m, 15000);
        return;
    }
    ui_notice(ui, "Rebooting to stock\xe2\x80\xa6",
              "The stock Kindle software will start.\n\n"
              "To come back to Code Kindling, create the file kindling/boot.flag on the "
              "Kindle's USB drive and restart the Kindle.");
    reboot_now(ui);
}

kl_action_t settings_handle(settings_t *s, kl_ui_t *ui, const kindle_event_t *ev)
{
    if (s->group >= 0 && s->group < SET_GROUP_COUNT) {
        kl_action_t a = groups[s->group]->handle(s->st[s->group], ui, ev);
        if (a.type == KL_ACT_BACK) {
            s->group = -1;
            log_main();
            return set_act(KL_ACT_REDRAW);
        }
        return a;
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int hit = kl_set_main_hit(ui->w, ui->h, ev->tap.x, ev->tap.y);
    if (hit >= 0 && hit < SET_GROUP_COUNT) {
        ui_flash(ui, kl_set_main_row(ui->w, ui->h, hit));
        settings_open_group(s, hit);
        return set_act(KL_ACT_REDRAW);
    }
    if (hit == 6) {
        ui_press(ui, kl_set_main_button(ui->w, ui->h, 0));
        if (ui_confirm(ui, "Reboot", "Restart the Kindle now?", "Cancel", "Reboot") == 1)
            do_reboot(ui);
        return set_act(KL_ACT_REDRAW);
    }
    if (hit == 7) {
        ui_press(ui, kl_set_main_button(ui->w, ui->h, 1));
        if (ui_confirm(ui, "Boot to stock Kindle", STOCK_MSG, "Cancel", "Reboot to stock") == 1)
            settings_boot_to_stock(ui);
        return set_act(KL_ACT_REDRAW);
    }
    return set_act(KL_ACT_NONE);
}

/* The status bar and nav bar around a settings screen. */
static void frame(kl_ui_t *ui)
{
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
}

void settings_render_shots(settings_t *s, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    s->group = -1;
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    frame(ui);
    draw_main(s, ui);
    shot(ui, "settings", ctx);
    ui_dialog_draw(ui, "Boot to stock Kindle", STOCK_MSG, "Cancel", "Reboot to stock");
    shot(ui, "settings-boot-to-stock", ctx);
    for (int i = 0; i < SET_GROUP_COUNT; i++) {
        groups[i]->enter(s->st[i]);
        s->group = i;
        kindle_fb_clear(ui->fb, KINDLE_WHITE);
        frame(ui);
        groups[i]->render(s->st[i], ui, shot, ctx);
    }
    s->group = -1;
}
