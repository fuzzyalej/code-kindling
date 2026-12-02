/*
 * set_network.c — Settings > Network.
 *
 *   WiFi                    Home Network  >   nested WiFi screen (wifiscreen.c)
 *   SSH              On · key-only, WiFi+USB      KINDLING_SSH, sv up/down dropbear
 *   USB usage                         Network >   KINDLING_USB_MODE, sv restart usb
 *   Internet over USB  Off · cable not connected  KINDLING_USB_INET, kindling-usbinet
 *   (how to share the computer's connection: one text block)
 *   Airplane mode                         Off     KINDLING_AIRPLANE, kindling-airplane
 *
 * Every toggle shows the saved choice and writes settings.conf before it
 * applies it; the run scripts read the same keys at boot (kindling-setting),
 * so the choices survive a reboot (docs/plans/2026-12-01-settings.md, N1-N4).
 * USB usage (network | files | none, default network) picks what the cable
 * does: USB networking (g_ether), the books drive (Files, usbfiles.h) or
 * nothing. Files needs the books image (kindling-docimg state "mounted").
 * Internet over USB is greyed out and the SSH detail drops "+USB" unless the
 * usage is Network.
 * Commands: $KINDLING_AIRPLANE_CMD, $KINDLING_USBINET, $KINDLING_PING, $KINDLING_SV
 * (+ $KINDLING_SV_DIR); $KINDLING_USB_IFACE (usb0) for tests.
 */
#define _GNU_SOURCE
#include "exec.h"
#include "paths.h"
#include "setconf.h"
#include "setgroup.h"
#include "system.h"
#include "usbfiles.h"
#include "util.h"
#include "wifi.h"
#include "wifiscreen.h"

#include <stdio.h>
#include <string.h>

enum { ROW_WIFI = 0, ROW_SSH, ROW_USBMODE, ROW_USB, ROW_HOSTCMD, ROW_AIRPLANE, ROW_COUNT };

#define CMD_TIMEOUT_MS 20000
#define PING_TIMEOUT_MS 3000
#define USB_HOST "192.168.15.201"
#define HOST_CMD "To share a Linux computer's connection, run there: sudo sysctl -w " \
                 "net.ipv4.ip_forward=1; sudo iptables -t nat -A POSTROUTING -s " \
                 "192.168.15.0/24 -j MASQUERADE"

enum { USB_NET = 0, USB_FILES, USB_NONE, USB_MODES };
static const char *const USB_MODE_KEY[USB_MODES] = {"network", "files", "none"};
static const char *const USB_MODE_LABEL[USB_MODES] = {"Network", "Files", "Nothing"};
#define NO_IMAGE_MSG "Your books aren't in the books image yet; restart the Kindle to move them."
#define SV_TIMEOUT_MS 20000

/* KINDLING_USB_MODE as an index (anything unknown: Network). */
static int usb_mode_get(void)
{
    char v[16];
    if (kl_setting_get("KINDLING_USB_MODE", v, sizeof v) == 0)
        for (int i = 0; i < USB_MODES; i++)
            if (!strcmp(v, USB_MODE_KEY[i]))
                return i;
    return USB_NET;
}

typedef struct {
    int in_wifi;          /* the nested WiFi screen is open */
    wifiscreen_t wifi;
    int ssh_on;           /* the persisted choice, KINDLING_SSH (default 1) */
    int ssh;              /* dropbear: 1 running, 0 down, -1 unknown */
    int airplane;         /* KINDLING_AIRPLANE (default 0) */
    int usb_on;           /* KINDLING_USB_INET (default 0) */
    int usb_mode;         /* KINDLING_USB_MODE: USB_NET, USB_FILES, USB_NONE */
    char usb_ip[48];      /* usb0's address, "" = none (cable not connected) */
    int usb_host;         /* ping of the host: 1 answers, 0 silent */
    char wifi_summary[96];
} net_t;

static void wifi_label(char *buf, size_t n)
{
    kl_wpa_status_t st;
    if (wifi_get_status(&st) < 0)
        kl_strlcpy(buf, "Off", n);
    else if (!strcmp(st.state, "COMPLETED"))
        kl_strlcpy(buf, st.ssid, n);
    else
        kl_strlcpy(buf, "Not connected", n);
}

static void net_summary(void *p, char *buf, size_t n)
{
    (void)p;
    char w[96];
    if (kl_setting_bool("KINDLING_AIRPLANE", 0))
        kl_strlcpy(w, "Airplane mode", sizeof w);
    else
        wifi_label(w, sizeof w);
    snprintf(buf, n, "%s%s \xc2\xb7 SSH %s",
             strcmp(w, "Off") && strcmp(w, "Not connected") && strcmp(w, "Airplane mode") ? "WiFi: " : "",
             w, kl_setting_bool("KINDLING_SSH", 1) ? "on" : "off");
}

/* The SSH row's detail: what dropbear is doing, next to the saved On/Off. */
static void ssh_detail(const net_t *s, char *buf, size_t n)
{
    buf[0] = '\0';
    if (s->ssh == 1) {
        /* "On (key-only, WiFi+USB)" -> "key-only, WiFi+USB" */
        const char *l = sys_ssh_label(1), *o = strchr(l, '(');
        kl_strlcpy(buf, o ? o + 1 : l, n);
        size_t k = strlen(buf);
        if (k && buf[k - 1] == ')')
            buf[k - 1] = '\0';
        if (!s->ssh_on)
            snprintf(buf, n, "still running");
        char *plus = strstr(buf, "+USB");
        if (plus && s->usb_mode != USB_NET) /* no USB networking: WiFi only */
            memmove(plus, plus + 4, strlen(plus + 4) + 1);
    } else if (s->ssh == 0) {
        if (s->ssh_on)
            kl_strlcpy(buf, "not running", n);
    } else {
        kl_strlcpy(buf, "unavailable", n);
    }
}

/* usb0's address, and one ping of the host when there is one. */
static void usb_reload(net_t *s)
{
    s->usb_on = kl_setting_bool("KINDLING_USB_INET", 0);
    s->usb_mode = usb_mode_get();
    s->usb_host = 0;
    if (sys_ifaddr(kl_env("KINDLING_USB_IFACE", "usb0"), s->usb_ip, sizeof s->usb_ip) < 0) {
        s->usb_ip[0] = '\0';
        return;
    }
    const char *argv[] = {kl_env("KINDLING_PING", "ping"), "-c", "1", "-W", "1", USB_HOST, NULL};
    s->usb_host = kl_run(argv, NULL, 0, PING_TIMEOUT_MS) == 0;
}

static void usb_detail(const net_t *s, char *buf, size_t n)
{
    if (s->usb_mode != USB_NET)
        snprintf(buf, n, "USB usage is %s", USB_MODE_LABEL[s->usb_mode]);
    else if (!s->usb_ip[0])
        kl_strlcpy(buf, "cable not connected", n);
    else
        snprintf(buf, n, "%s \xc2\xb7 %s", s->usb_ip, s->usb_host ? "host answers" : "host silent");
}

static void ssh_reload(net_t *s)
{
    s->ssh_on = kl_setting_bool("KINDLING_SSH", 1);
    s->ssh = sys_service_status("dropbear");
}

static void net_enter(void *p)
{
    net_t *s = p;
    s->in_wifi = 0;
    ssh_reload(s);
    s->airplane = kl_setting_bool("KINDLING_AIRPLANE", 0);
    usb_reload(s);
    wifi_label(s->wifi_summary, sizeof s->wifi_summary);
}

/* The host command, 3 lines of font_s in the 80 px row (set_text_block's 8 px
 * insets leave room for 2). */
static void host_cmd_block(kl_ui_t *ui, kindle_rect_t r)
{
    ui_clear(ui, r);
    int lh = ui_line_h(ui->font_s), th = 3 * lh;
    kindle_rect_t t = {r.x + KL_MARGIN, r.y + (r.h - th) / 2, r.w - 2 * KL_MARGIN, th};
    ui_text_wrap(ui, ui->font_s, t, HOST_CMD, KINDLE_GRAY(4));
}

static void net_draw(void *p, kl_ui_t *ui)
{
    net_t *s = p;
    if (s->in_wifi) {
        wifiscreen_draw(&s->wifi, ui);
        return;
    }
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_network.name, NULL);
    if (s->airplane)
        set_row(ui, kl_list_row(&l, ROW_WIFI), "WiFi", "Airplane mode", 0, 0);
    else
        set_row(ui, kl_list_row(&l, ROW_WIFI), "WiFi", s->wifi_summary, 1, 1);
    char d[96];
    ssh_detail(s, d, sizeof d);
    set_row_toggle(ui, kl_list_row(&l, ROW_SSH), "SSH", s->ssh_on, d, 1);
    set_row(ui, kl_list_row(&l, ROW_USBMODE), "USB usage", USB_MODE_LABEL[s->usb_mode], 1, 1);
    usb_detail(s, d, sizeof d);
    set_row_toggle(ui, kl_list_row(&l, ROW_USB), "Internet over USB", s->usb_on, d,
                   s->usb_mode == USB_NET);
    host_cmd_block(ui, kl_list_row(&l, ROW_HOSTCMD));
    set_row_toggle(ui, kl_list_row(&l, ROW_AIRPLANE), "Airplane mode", s->airplane,
                   s->airplane ? "WiFi off" : NULL, 1);
}

/* Save KINDLING_USB_INET, then run $KINDLING_USBINET apply (it reads the
 * setting: route + DNS over usb0 only while WiFi has no address). */
static kl_action_t toggle_usb(net_t *s, kl_ui_t *ui)
{
    int on = !s->usb_on;
    if (kl_setting_set("KINDLING_USB_INET", on ? "1" : "0", KL_VAL_WORD) < 0) {
        ui_message(ui, "Internet over USB", "Could not save the setting (is the storage "
                                            "writable?). Nothing was changed.", 8000);
        return set_act(KL_ACT_REDRAW);
    }
    fprintf(stderr, "kindling-launcher: settings: network: usb internet %s\n", on ? "on" : "off");
    const char *argv[] = {kl_env("KINDLING_USBINET", "/usr/sbin/kindling-usbinet"), "apply", NULL};
    if (kl_run(argv, NULL, 0, CMD_TIMEOUT_MS) != 0)
        ui_message(ui, "Internet over USB", "kindling-usbinet failed; the setting is saved and "
                                            "is applied within 30 s by the usb service.", 8000);
    usb_reload(s);
    return set_act(KL_ACT_REDRAW);
}

/* Pick Network / Files / Nothing; save KINDLING_USB_MODE, then
 * `sv restart usb` (its run script reads the mode once at start). Files
 * needs the books image mounted (kindling-docimg). */
static kl_action_t pick_usb_mode(net_t *s, kl_ui_t *ui)
{
    int m = ui_pick(ui, "USB usage", USB_MODE_LABEL, USB_MODES, s->usb_mode);
    if (m < 0 || m == s->usb_mode)
        return set_act(KL_ACT_REDRAW); /* ui_pick drew over the screen */
    if (m == USB_FILES) {
        kl_docimg_state_t di;
        kl_docimg_state_read(&di);
        if (strcmp(di.state, "mounted")) {
            fprintf(stderr, "kindling-launcher: settings: network: usb mode files refused (%s)\n",
                    di.state);
            ui_message(ui, "Files not available", di.reason[0] ? di.reason : NO_IMAGE_MSG, 15000);
            return set_act(KL_ACT_REDRAW);
        }
    }
    if (kl_setting_set("KINDLING_USB_MODE", USB_MODE_KEY[m], KL_VAL_WORD) < 0) {
        ui_message(ui, "USB usage", "Could not save the setting (is the storage writable?). "
                                    "Nothing was changed.", 8000);
        return set_act(KL_ACT_REDRAW);
    }
    fprintf(stderr, "kindling-launcher: settings: network: usb mode %s\n", USB_MODE_KEY[m]);
    char svc[PATH_MAX];
    kl_snprintf(svc, sizeof svc, "%s/usb", kl_env("KINDLING_SV_DIR", "/etc/sv"));
    const char *argv[] = {kl_env("KINDLING_SV", "sv"), "restart", svc, NULL};
    if (kl_run(argv, NULL, 0, SV_TIMEOUT_MS) != 0)
        ui_message(ui, "USB usage", "The usb service could not be restarted; the setting is "
                                    "saved and is applied at the next boot.", 8000);
    usb_reload(s);
    return set_act(KL_ACT_REDRAW);
}

/* Save KINDLING_AIRPLANE, then run $KINDLING_AIRPLANE_CMD on|off. */
static kl_action_t toggle_airplane(net_t *s, kl_ui_t *ui, kindle_rect_t row)
{
    int on = !s->airplane;
    if (kl_setting_set("KINDLING_AIRPLANE", on ? "1" : "0", KL_VAL_WORD) < 0) {
        ui_message(ui, "Airplane mode", "Could not save the setting (is the storage writable?). "
                                        "Nothing was changed.", 8000);
        return set_act(KL_ACT_REDRAW);
    }
    fprintf(stderr, "kindling-launcher: settings: network: airplane %s\n", on ? "on" : "off");
    set_busy(ui, row, on ? "Turning WiFi off\xe2\x80\xa6" : "Turning WiFi on\xe2\x80\xa6");
    const char *argv[] = {kl_env("KINDLING_AIRPLANE_CMD", "/usr/sbin/kindling-airplane"),
                          on ? "on" : "off", NULL};
    if (kl_run(argv, NULL, 0, CMD_TIMEOUT_MS) != 0)
        ui_message(ui, "Airplane mode", "kindling-airplane failed; the setting is saved and is "
                                        "applied at the next boot.", 8000);
    s->airplane = on;
    wifi_label(s->wifi_summary, sizeof s->wifi_summary);
    return set_act(KL_ACT_REDRAW);
}

/* Save the choice, then apply it (a crash in between keeps the choice; the
 * dropbear run script reads KINDLING_SSH at every start). */
static kl_action_t toggle_ssh(net_t *s, kl_ui_t *ui)
{
    int on = !s->ssh_on;
    if (!on && ui_confirm(ui, "Turn SSH off?",
                          "SSH logins (and scp/SFTP) stop until you turn SSH on again here, "
                          "also after a reboot.",
                          "Cancel", "Turn off") != 1)
        return set_act(KL_ACT_REDRAW);
    if (kl_setting_set("KINDLING_SSH", on ? "1" : "0", KL_VAL_WORD) < 0) {
        ui_message(ui, "SSH", "Could not save the setting (is the storage writable?). Nothing was "
                              "changed.", 8000);
        return set_act(KL_ACT_REDRAW);
    }
    sys_service_set("dropbear", on);
    fprintf(stderr, "kindling-launcher: settings: network: ssh %s\n", on ? "on" : "off");
    if (on)
        set_pause(ui, 500); /* let runsv start it before we ask */
    ssh_reload(s);
    return set_act(KL_ACT_REDRAW);
}

static kl_action_t net_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    net_t *s = p;
    if (s->in_wifi) {
        kl_action_t a = wifiscreen_handle(&s->wifi, ui, ev);
        if (a.type == KL_ACT_BACK) {
            s->in_wifi = 0;
            wifi_label(s->wifi_summary, sizeof s->wifi_summary);
            return set_act(KL_ACT_REDRAW);
        }
        return a;
    }
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev))
        return set_act(KL_ACT_BACK);
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (row < 0 || row >= ROW_COUNT || row == ROW_HOSTCMD || (row == ROW_WIFI && s->airplane) ||
        (row == ROW_USB && s->usb_mode != USB_NET))
        return set_act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    ui_flash(ui, rr);
    if (row == ROW_WIFI) {
        s->in_wifi = 1;
        s->wifi.loaded = 0;
        s->wifi.page = 0;
        fprintf(stderr, "kindling-launcher: settings: network: wifi\n");
        return set_act(KL_ACT_REDRAW);
    }
    if (row == ROW_AIRPLANE)
        return toggle_airplane(s, ui, rr);
    if (row == ROW_USB)
        return toggle_usb(s, ui);
    if (row == ROW_USBMODE)
        return pick_usb_mode(s, ui);
    return toggle_ssh(s, ui);
}

static void net_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    net_t *s = p;
    net_draw(s, ui);
    shot(ui, "settings-network", ctx);
    s->in_wifi = 1;
    s->wifi.loaded = 0;
    s->wifi.page = 0;
    net_draw(s, ui);
    shot(ui, "wifi", ctx);
    kindle_kbd_t k;
    kindle_kbd_init(&k, kindle_kbd_area(ui->w, ui->h), ui->font_m, "pass", 79, "OK");
    ui_text_entry_draw(ui, "Password for Neighbour 5G", &k, "8 to 63 characters");
    shot(ui, "entry-wifi-password", ctx);
    statusbar_draw(ui); /* the entry screen drew over the bars */
    ui_nav(ui, SCREEN_SETTINGS);
    net_draw(s, ui);
    wifiscreen_connect_failed_draw(ui, "Neighbour 5G");
    shot(ui, "wifi-connect-failed", ctx);
    s->in_wifi = 0;
    ui_nav(ui, SCREEN_SETTINGS); /* the dialog's scrim covered it */

    /* Airplane mode on: greyed WiFi row, the airplane in the status bar */
    kl_statusbar_info_t info;
    statusbar_collect(&info);
    info.airplane = 1;
    statusbar_draw_info(ui, &info);
    s->airplane = 1;
    net_draw(s, ui);
    shot(ui, "settings-network-airplane", ctx);
    s->airplane = 0;
    statusbar_draw(ui);

    /* USB usage: the picker, then Files (Internet over USB greyed out) */
    ui_pick(ui, "USB usage", USB_MODE_LABEL, USB_MODES, s->usb_mode);
    shot(ui, "settings-network-usb-pick", ctx);
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
    int mode = s->usb_mode;
    s->usb_mode = USB_FILES;
    net_draw(s, ui);
    shot(ui, "settings-network-files", ctx);
    s->usb_mode = mode;
    net_draw(s, ui);
    ui_dialog_draw(ui, "Files not available", NO_IMAGE_MSG, "OK", NULL);
    shot(ui, "settings-network-files-refused", ctx);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_SETTINGS);
}

const set_group_t set_group_network = {
    .name = "Network",
    .state_size = sizeof(net_t),
    .summary = net_summary,
    .enter = net_enter,
    .draw = net_draw,
    .handle = net_handle,
    .render = net_render,
};
