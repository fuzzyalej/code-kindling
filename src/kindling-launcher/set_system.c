/*
 * set_system.c — Settings > System.
 *
 *   Install update      Put rootfs.ext3 in kindling/update/  |  <size> · <date>
 *   Run a script                              >    kindling/scripts/NAME.sh
 *   Logs                                      >    boot, services, system, previous boot
 *   System information                        >    nested screen
 *   Credits                                   >    /usr/share/kindling/CREDITS.txt
 *   USB file transfer                         >    explains; offers boot to stock
 *
 * The file logic (update checks and staging, the scripts list, log tails) is
 * in sysupd.c; scripts run as background jobs (exec.h kl_job_*) so the screen
 * stays responsive and a tap stops them.
 */
#define _GNU_SOURCE
#include "exec.h"
#include "paths.h"
#include "setgroup.h"
#include "system.h"
#include "sysupd.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ROW_UPDATE = 0, ROW_SCRIPT, ROW_LOGS, ROW_SYSINFO, ROW_CREDITS, ROW_USB, ROW_COUNT };

typedef struct {
    int in_info;      /* the System information screen is open */
    kl_update_t upd;  /* update/ as of the last enter or redraw */
} sys_t;

#define USB_MSG                                                                         \
    "USB mass storage can't be used while Code Kindling runs: its own system image "   \
    "lives on the storage partition, and a computer writing to it at the same time "  \
    "would corrupt it.\n"                                                              \
    "Use scp/SFTP over WiFi or USB networking, or reboot into the stock Kindle "       \
    "software for USB transfer."

#define UPDATE_NONE "Put rootfs.ext3 in kindling/update/"
#define UPDATE_NONE_MSG                                                                \
    "To update Code Kindling, copy a new rootfs.ext3 (and its rootfs.ext3.md5 if you " \
    "have one) into the folder kindling/update/ on the Kindle, then come back here."

static void log_sys(const char *what)
{
    fprintf(stderr, "kindling-launcher: settings: system: %s\n", what);
}

/* Same as settings.c: stop background work, reboot, undo if it failed. */
static void reboot_now(kl_ui_t *ui)
{
    if (ui->reboot)
        ui->reboot(ui, 0);
    sys_reboot();
    if (ui->reboot)
        ui->reboot(ui, 1); /* still here: the reboot failed */
}

static void probe_update(sys_t *s)
{
    if (kl_update_probe(kl_kindling_dir(), &s->upd) < 0)
        memset(&s->upd, 0, sizeof s->upd);
}

/* "12.3 MB" and "2026-12-01 14:05" of the update file. */
static void update_size_when(const kl_update_t *u, char *sz, size_t szn, char *when, size_t wn)
{
    kl_human_size(u->size, sz, szn);
    when[0] = '\0';
    struct tm tm;
    time_t t = u->mtime;
    if (localtime_r(&t, &tm))
        strftime(when, wn, "%Y-%m-%d %H:%M", &tm);
}

/* The row value: "12.3 MB · 2026-12-01 14:05" */
static void update_label(const kl_update_t *u, char *buf, size_t n)
{
    char sz[32], when[32];
    update_size_when(u, sz, sizeof sz, when, sizeof when);
    snprintf(buf, n, "%s \xc2\xb7 %s", sz, when);
}

static void update_confirm_msg(const kl_update_t *u, char *buf, size_t n)
{
    char sz[32], when[32];
    update_size_when(u, sz, sizeof sz, when, sizeof when);
    snprintf(buf, n,
             "%s, %s%s. The Kindle restarts and switches to the new image; if it doesn't "
             "start, the old one comes back.",
             sz, when, u->has_md5 ? ", checksum file found" : "");
}

static void sys_summary(void *p, char *buf, size_t n)
{
    sys_t *s = p;
    probe_update(s);
    snprintf(buf, n, "%s", s->upd.present ? "Update ready" : "Update \xc2\xb7 Scripts \xc2\xb7 Logs");
}

static void sys_enter(void *p)
{
    sys_t *s = p;
    s->in_info = 0;
    probe_update(s);
}

/* ---- System information ---- */

static kl_list_layout_t info_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, 0, KL_ROW_H);
}

static void draw_info(kl_ui_t *ui)
{
    kl_list_layout_t l = info_layout(ui);
    ui_clear(ui, l.area);
    ui_header_back(ui, kl_list_header(&l), "System information", NULL);
    sys_info_row_t rows[16];
    int n = sys_info(rows, (int)KL_ARRAY_LEN(rows));
    int max = kl_list_rows(&l);
    for (int i = 0; i < n && i < max; i++) {
        kindle_rect_t r = kl_list_row(&l, i);
        kindle_rect_t kr = {r.x, r.y, 230, r.h};
        kindle_rect_t vr = {r.x + 230, r.y, r.w - 230, r.h};
        ui_text_in(ui, ui->font_s, kr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].key, KINDLE_GRAY(5));
        ui_text_in(ui, ui->font_m, vr, KL_MARGIN, KL_ALIGN_LEFT, rows[i].value, KINDLE_BLACK);
        ui_row_rule(ui, r);
    }
}

static void sys_draw(void *p, kl_ui_t *ui)
{
    sys_t *s = p;
    if (s->in_info) {
        draw_info(ui);
        return;
    }
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_system.name, NULL);
    char upd[96];
    if (s->upd.present)
        update_label(&s->upd, upd, sizeof upd);
    else
        snprintf(upd, sizeof upd, "%s", UPDATE_NONE);
    set_row(ui, kl_list_row(&l, ROW_UPDATE), "Install update", upd, 0, 1);
    set_row(ui, kl_list_row(&l, ROW_SCRIPT), "Run a script", NULL, 1, 1);
    set_row(ui, kl_list_row(&l, ROW_LOGS), "Logs", NULL, 1, 1);
    set_row(ui, kl_list_row(&l, ROW_SYSINFO), "System information", NULL, 1, 1);
    set_row(ui, kl_list_row(&l, ROW_CREDITS), "Credits", NULL, 1, 1);
    set_row(ui, kl_list_row(&l, ROW_USB), "USB file transfer", NULL, 1, 1);
}

/* ---- Install update ---- */

static void do_update(sys_t *s, kl_ui_t *ui, kindle_rect_t row)
{
    probe_update(s);
    if (!s->upd.present) {
        log_sys("update: none");
        ui_message(ui, "No update", UPDATE_NONE_MSG, 15000);
        return;
    }
    char m[320];
    update_confirm_msg(&s->upd, m, sizeof m);
    if (ui_confirm(ui, "Install update", m, "Cancel", "Install") != 1)
        return;
    set_busy(ui, row, "Checking\xe2\x80\xa6");
    char err[320];
    if (kl_update_stage(kl_storage_root(), err, sizeof err) < 0) {
        fprintf(stderr, "kindling-launcher: settings: system: update refused: %s\n", err);
        ui_message(ui, "Update not installed", err, 20000);
        probe_update(s);
        return;
    }
    log_sys("update staged, rebooting");
    ui_notice(ui, "Installing update\xe2\x80\xa6",
              "The Kindle restarts and switches to the new image.");
    reboot_now(ui);
    probe_update(s);
}

/* ---- Run a script ---- */

#define SCRIPTS_MAX 500

/* Full screen while a script runs: status bar, name, how to stop it. */
static void draw_running(kl_ui_t *ui, const char *name)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    char t[300];
    snprintf(t, sizeof t, "Running %s\xe2\x80\xa6", name);
    kindle_rect_t tr = {0, ui->h / 2 - 100, ui->w, 60};
    ui_text_in(ui, ui->font_l, tr, KL_MARGIN, KL_ALIGN_CENTER, t, KINDLE_BLACK);
    kindle_rect_t mr = {0, ui->h / 2 - 20, ui->w, 50};
    ui_text_in(ui, ui->font_m, mr, KL_MARGIN, KL_ALIGN_CENTER, "Tap anywhere to stop it.",
               KINDLE_GRAY(4));
    kindle_rect_t nr = {0, ui->h / 2 + 30, ui->w, 40};
    ui_text_in(ui, ui->font_s, nr, KL_MARGIN, KL_ALIGN_CENTER,
               "It is stopped after 60 seconds.", KINDLE_GRAY(6));
}

/* Run name (in kindling/scripts/) as a background job until it ends, a tap
 * stops it or the timeout; then its output in the text view. */
static void run_script(kl_ui_t *ui, const char *name)
{
    char dir[PATH_MAX], path[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/scripts", kl_kindling_dir());
    if (kl_snprintf(path, sizeof path, "%s/%s", dir, name) < 0)
        return;
    const char *argv[] = {kl_env("KINDLING_SH", "sh"), path, NULL};
    kl_job_t j;
    if (kl_job_start(&j, argv, dir, KL_SCRIPT_OUT_MAX, KL_SCRIPT_TIMEOUT_MS) < 0) {
        char m[300];
        snprintf(m, sizeof m, "%s could not be started: %s.", name, strerror(errno));
        ui_message(ui, "Script not started", m, 10000);
        return;
    }
    fprintf(stderr, "kindling-launcher: settings: system: script %s started pid %d\n", name,
            (int)j.pid);
    kl_wait_pid = (sig_atomic_t)j.pid; /* SIGTERM to the launcher stops it too */
    draw_running(ui, name);
    ui_full_refresh(ui);
    int stopped = 0;
    while (!kl_job_poll(&j, 0)) {
        if (kl_quit_requested) {
            kl_job_kill(&j);
            break;
        }
        kindle_event_t ev;
        kl_in_t r = ui->wait(ui, &ev, 200);
        if (r == KL_IN_EVENT && ev.type == KINDLE_EVENT_TAP) {
            kl_job_kill(&j);
            stopped = 1;
        } else if (r == KL_IN_TICK) {
            statusbar_update(ui);
        } else if (r == KL_IN_WAKE) {
            draw_running(ui, name);
            ui_full_refresh(ui);
        }
    }
    kl_wait_pid = 0;

    char sub[96], what[48];
    if (stopped) {
        snprintf(sub, sizeof sub, "stopped");
        snprintf(what, sizeof what, "stopped");
    } else if (j.status == KL_RUN_TIMEOUT) {
        snprintf(sub, sizeof sub, "timed out after %d s", KL_SCRIPT_TIMEOUT_MS / 1000);
        snprintf(what, sizeof what, "timeout");
    } else {
        snprintf(sub, sizeof sub, "exit %d", j.status);
        snprintf(what, sizeof what, "exit %d", j.status);
    }
    if (j.truncated) {
        size_t l = strlen(sub);
        snprintf(sub + l, sizeof sub - l, " \xc2\xb7 output cut at %d KB", KL_SCRIPT_OUT_MAX / 1024);
    }
    fprintf(stderr, "kindling-launcher: settings: system: script %s %s\n", name, what);
    if (!kl_quit_requested) {
        if (j.len)
            ui_text_view(ui, name, sub, j.buf, j.len, 0);
        else
            ui_text_view(ui, name, sub, "(no output)", 11, 0);
    }
    kl_job_free(&j);
}

static void do_scripts(kl_ui_t *ui)
{
    char **names = NULL;
    int n = kl_scripts_list(kl_kindling_dir(), &names, SCRIPTS_MAX);
    log_sys("scripts");
    if (n <= 0) {
        ui_message(ui, "No scripts", "Put .sh files in kindling/scripts/.", 10000);
        return;
    }
    int i = ui_pick(ui, "Run a script", (const char *const *)names, n, -1);
    if (i >= 0) {
        char m[400];
        snprintf(m, sizeof m,
                 "Run %s with sh? It runs as root, for at most %d seconds; you can stop it "
                 "with a tap.",
                 names[i], KL_SCRIPT_TIMEOUT_MS / 1000);
        if (ui_confirm(ui, "Run a script", m, "Cancel", "Run") == 1)
            run_script(ui, names[i]);
    }
    kl_names_free(names, n);
}

/* ---- Logs and Credits ---- */

static const char *const LOG_NAMES[] = {"Boot log", "Services log", "System log", "Previous boot"};
enum { LOG_BOOT = 0, LOG_SERVICES, LOG_SYSTEM, LOG_PREVIOUS, LOG_COUNT };

/* The text of log i (newest KL_LOG_MAX bytes), malloc'd; NULL if none.
 * src: where it came from, for the subtitle. */
static char *log_text(int i, size_t *len, char *src, size_t srcn)
{
    *len = 0;
    if (i == LOG_SYSTEM) {
        const char *cmd = kl_env("KINDLING_LOGREAD", "logread");
        snprintf(src, srcn, "%s", "logread");
        char *buf = malloc(KL_LOG_MAX + 1);
        if (!buf)
            return NULL;
        const char *argv[] = {cmd, NULL};
        int rc = kl_run(argv, buf, KL_LOG_MAX + 1, 5000);
        *len = strlen(buf);
        if (rc != 0 && *len == 0) {
            free(buf);
            return NULL;
        }
        return buf;
    }
    char path[PATH_MAX];
    if (i == LOG_BOOT)
        snprintf(path, sizeof path, "%s", kl_env("KINDLING_BOOTLOG", "/run/kindling/boot.log"));
    else if (i == LOG_SERVICES)
        snprintf(path, sizeof path, "%s", kl_env("KINDLING_SVLOG", "/run/kindling/runsvdir.log"));
    else
        snprintf(path, sizeof path, "%s/last-boot.log", kl_kindling_dir());
    snprintf(src, srcn, "%s", path);
    return kl_read_tail(path, KL_LOG_MAX, len);
}

static void show_log(kl_ui_t *ui, int i)
{
    size_t len;
    char src[PATH_MAX];
    char *text = log_text(i, &len, src, sizeof src);
    fprintf(stderr, "kindling-launcher: settings: system: log %s (%zu bytes)\n", LOG_NAMES[i], len);
    if (text && len)
        ui_text_view(ui, LOG_NAMES[i], src, text, len, 1);
    else
        ui_text_view(ui, LOG_NAMES[i], src, "(empty)", 7, 1);
    free(text);
}

static void do_logs(kl_ui_t *ui)
{
    log_sys("logs");
    int i = ui_pick(ui, "Logs", LOG_NAMES, LOG_COUNT, -1);
    if (i >= 0 && i < LOG_COUNT)
        show_log(ui, i);
}

static const char *credits_path(void)
{
    return kl_env("KINDLING_CREDITS", "/usr/share/kindling/CREDITS.txt");
}

/* The credits text, malloc'd (a message if the file is missing). */
static char *credits_text(size_t *len)
{
    char *t = kl_read_tail(credits_path(), KL_LOG_MAX, len);
    if (t && *len)
        return t;
    free(t);
    char m[PATH_MAX + 64];
    snprintf(m, sizeof m, "Code Kindling, made by fuzzyalej.\n\n(%s is missing.)", credits_path());
    *len = strlen(m);
    return strdup(m);
}

static void do_credits(kl_ui_t *ui)
{
    log_sys("credits");
    size_t len;
    char *t = credits_text(&len);
    if (t)
        ui_text_view_mono(ui, "Credits", NULL, t, len);
    free(t);
}

static kl_action_t sys_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    sys_t *s = p;
    if (s->in_info) {
        kl_list_layout_t l = info_layout(ui);
        if (set_back_tapped(ui, &l, ev)) {
            s->in_info = 0;
            return set_act(KL_ACT_REDRAW);
        }
        if (ev->type == KINDLE_EVENT_TAP)
            return set_act(KL_ACT_REDRAW); /* tap anywhere else: refresh the values */
        return set_act(KL_ACT_NONE);
    }
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev))
        return set_act(KL_ACT_BACK);
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (row < 0 || row >= ROW_COUNT)
        return set_act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    ui_flash(ui, rr);
    switch (row) {
    case ROW_UPDATE:
        do_update(s, ui, rr);
        break;
    case ROW_SCRIPT:
        do_scripts(ui);
        break;
    case ROW_LOGS:
        do_logs(ui);
        break;
    case ROW_CREDITS:
        do_credits(ui);
        break;
    case ROW_SYSINFO:
        s->in_info = 1;
        log_sys("information");
        break;
    case ROW_USB:
        if (ui_confirm(ui, "USB file transfer", USB_MSG, "Cancel", "Reboot to stock") == 1)
            settings_boot_to_stock(ui);
        break;
    default:
        break;
    }
    return set_act(KL_ACT_REDRAW);
}

static void sys_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    sys_t *s = p;
    s->in_info = 0;
    probe_update(s);
    kl_update_t real = s->upd;

    /* no update in kindling/update/: the row's hint and the tap's message */
    memset(&s->upd, 0, sizeof s->upd);
    sys_draw(s, ui);
    ui_dialog_draw(ui, "No update", UPDATE_NONE_MSG, "OK", NULL);
    shot(ui, "system-update-none", ctx);
    statusbar_draw(ui); /* the dialog's scrim covered the bars */
    ui_nav(ui, SCREEN_SETTINGS);

    /* the fixture's update (render.d/30-system.sh) */
    s->upd = real;
    sys_draw(s, ui);
    shot(ui, "settings-system", ctx);
    if (s->upd.present) {
        char m[320];
        update_confirm_msg(&s->upd, m, sizeof m);
        ui_dialog_draw(ui, "Install update", m, "Cancel", "Install");
        shot(ui, "system-update-ready", ctx);
        sys_draw(s, ui);
    }
    draw_running(ui, "hello.sh"); /* full screen, like the real one */
    shot(ui, "system-script-running", ctx);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
    sys_draw(s, ui);
    ui_pick(ui, "Logs", LOG_NAMES, LOG_COUNT, -1); /* render mode: draws, returns -1 */
    shot(ui, "system-logs", ctx);
    size_t len;
    char *t = credits_text(&len);
    int pages = t ? ui_text_view_mono_render(ui, "Credits", NULL, t, len, 0) : 0; /* full screen */
    shot(ui, "system-credits", ctx);
    for (int p = 1; p < pages; p++) {
        char name[32];
        snprintf(name, sizeof name, "system-credits-%d", p + 1);
        ui_text_view_mono_render(ui, "Credits", NULL, t, len, p);
        shot(ui, name, ctx);
    }
    free(t);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
    sys_draw(s, ui);
    ui_dialog_draw(ui, "USB file transfer", USB_MSG, "Cancel", "Reboot to stock");
    shot(ui, "settings-usb", ctx);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
    s->in_info = 1;
    sys_draw(s, ui);
    shot(ui, "settings-sysinfo", ctx);
    s->in_info = 0;
}

const set_group_t set_group_system = {
    .name = "System",
    .state_size = sizeof(sys_t),
    .summary = sys_summary,
    .enter = sys_enter,
    .draw = sys_draw,
    .handle = sys_handle,
    .render = sys_render,
};
