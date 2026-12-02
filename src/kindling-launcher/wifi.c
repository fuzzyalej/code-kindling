/* wifi.c — see wifi.h. */
#define _GNU_SOURCE
#include "wifi.h"
#include "exec.h"
#include "paths.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONF_HEADER "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n"

int wifi_cli(char *out, size_t n, const char *const args[])
{
    const char *argv[16];
    int i = 0;
    argv[i++] = kl_env("KINDLING_WPA_CLI", "wpa_cli");
    argv[i++] = "-p";
    argv[i++] = kl_env("KINDLING_WPA_CTRL", "/var/run/wpa_supplicant");
    argv[i++] = "-i";
    argv[i++] = kl_env("KINDLING_WIFI_IFACE", "wlan0");
    for (int k = 0; args[k] && i < (int)KL_ARRAY_LEN(argv) - 1; k++)
        argv[i++] = args[k];
    argv[i] = NULL;
    return kl_run(argv, out, n, KL_WIFI_TIMEOUT_MS);
}

/* wpa_cli exits 0 even for FAIL replies; treat "FAIL"/connection errors as
 * failure. */
static int cli_ok(const char *const args[], char *out, size_t n)
{
    char tmp[256];
    if (!out) {
        out = tmp;
        n = sizeof tmp;
    }
    int rc = wifi_cli(out, n, args);
    if (rc != 0)
        return -1;
    if (strstr(out, "FAIL") || strstr(out, "Failed to connect") || strstr(out, "UNKNOWN COMMAND"))
        return -1;
    return 0;
}

int wifi_get_status(kl_wpa_status_t *st)
{
    char out[2048];
    memset(st, 0, sizeof *st);
    if (wifi_cli(out, sizeof out, (const char *const[]){"status", NULL}) != 0)
        return -1;
    return kl_wpa_parse_status(out, st) > 0 && st->state[0] ? 0 : -1;
}

int wifi_list_saved(kl_wpa_saved_t *nets, int max)
{
    char out[4096];
    if (cli_ok((const char *const[]){"list_networks", NULL}, out, sizeof out) < 0 ||
        !strstr(out, "network id"))
        return -1;
    return kl_wpa_parse_networks(out, nets, max);
}

int wifi_scan_trigger(void)
{
    return cli_ok((const char *const[]){"scan", NULL}, NULL, 0);
}

int wifi_scan_results(kl_wpa_scan_t *res, int max)
{
    char out[8192];
    if (cli_ok((const char *const[]){"scan_results", NULL}, out, sizeof out) < 0 ||
        !strstr(out, "bssid"))
        return -1;
    return kl_wpa_parse_scan(out, res, max);
}

static int save_config(void)
{
    return cli_ok((const char *const[]){"save_config", NULL}, NULL, 0);
}

int wifi_select(int id)
{
    char ids[24];
    snprintf(ids, sizeof ids, "%d", id);
    if (cli_ok((const char *const[]){"select_network", ids, NULL}, NULL, 0) < 0)
        return -1;
    save_config(); /* select_network disables the others; persist */
    wifi_kick_dhcp();
    return 0;
}

int wifi_forget(int id)
{
    char ids[24];
    snprintf(ids, sizeof ids, "%d", id);
    if (cli_ok((const char *const[]){"remove_network", ids, NULL}, NULL, 0) < 0)
        return -1;
    return save_config();
}

/* add_network; the reply's last line is the new id. -1 on failure. */
static long add_network(void)
{
    char out[256];
    if (cli_ok((const char *const[]){"add_network", NULL}, out, sizeof out) < 0)
        return -1;
    char *last = out;
    kl_rstrip(out);
    char *nl = strrchr(out, '\n');
    if (nl)
        last = nl + 1;
    char *end;
    long id = strtol(last, &end, 10);
    if (end == last || *end || id < 0)
        return -1;
    return id;
}

static void remove_network(const char *ids)
{
    cli_ok((const char *const[]){"remove_network", ids, NULL}, NULL, 0);
}

int wifi_connect_open(const uint8_t *ssid, size_t len)
{
    char val[2 * KL_SSID_MAX + 3];
    if (kl_wpa_format_ssid(ssid, len, val, sizeof val) < 0)
        return -1;
    long id = add_network();
    if (id < 0)
        return -1;
    char ids[24];
    snprintf(ids, sizeof ids, "%ld", id);
    if (cli_ok((const char *const[]){"set_network", ids, "ssid", val, NULL}, NULL, 0) < 0 ||
        cli_ok((const char *const[]){"set_network", ids, "key_mgmt", "NONE", NULL}, NULL, 0) < 0) {
        remove_network(ids);
        return -1;
    }
    if (cli_ok((const char *const[]){"select_network", ids, NULL}, NULL, 0) < 0)
        return -1;
    save_config();
    wifi_kick_dhcp();
    return 0;
}

int wifi_add_psk(const uint8_t *ssid, size_t len, const char *pass)
{
    char val[2 * KL_SSID_MAX + 3], hex[65];
    kl_psk_kind_t kind = kl_wpa_psk_kind(pass);
    if (kl_wpa_format_ssid(ssid, len, val, sizeof val) < 0 || kind == KL_PSK_INVALID)
        return -1;
    if (kind == KL_PSK_HEX)
        kl_strlcpy(hex, pass, sizeof hex);
    else if (kl_wpa_psk_hex(pass, ssid, len, hex) < 0)
        return -1;
    long id = add_network();
    if (id < 0) {
        memset(hex, 0, sizeof hex);
        return -1;
    }
    char ids[24];
    snprintf(ids, sizeof ids, "%ld", id);
    int ok = cli_ok((const char *const[]){"set_network", ids, "ssid", val, NULL}, NULL, 0) == 0 &&
             cli_ok((const char *const[]){"set_network", ids, "key_mgmt", "WPA-PSK", NULL}, NULL, 0) == 0 &&
             cli_ok((const char *const[]){"set_network", ids, "psk", hex, NULL}, NULL, 0) == 0 &&
             cli_ok((const char *const[]){"select_network", ids, NULL}, NULL, 0) == 0;
    memset(hex, 0, sizeof hex);
    if (!ok) {
        /* select_network may have disabled the others: reload the saved config */
        wifi_abandon((int)id);
        return -1;
    }
    return (int)id;
}

int wifi_commit(void)
{
    if (save_config() < 0)
        return -1;
    wifi_kick_dhcp();
    return 0;
}

void wifi_abandon(int id)
{
    char ids[24];
    snprintf(ids, sizeof ids, "%d", id);
    remove_network(ids);
    cli_ok((const char *const[]){"reconfigure", NULL}, NULL, 0);
}

void wifi_kick_dhcp(void)
{
    char svc[PATH_MAX];
    kl_snprintf(svc, sizeof svc, "%s/udhcpc", kl_env("KINDLING_SV_DIR", "/etc/sv"));
    const char *argv[] = {kl_env("KINDLING_SV", "sv"), "restart", svc, NULL};
    kl_run(argv, NULL, 0, KL_WIFI_TIMEOUT_MS);
}

const char *wifi_import_path(void)
{
    static char p[PATH_MAX];
    kl_snprintf(p, sizeof p, "%s/wifi.txt", kl_kindling_dir());
    return p;
}

int wifi_import(char *msg, size_t n)
{
    const char *path = wifi_import_path();
    struct stat st;
    if (stat(path, &st) < 0) {
        snprintf(msg, n, "No import file. Create kindling/wifi.txt on the storage with lines "
                         "ssid=... and psk=..., then tap Import.");
        return 0;
    }
    if (st.st_size > 16384) {
        snprintf(msg, n, "kindling/wifi.txt is too large.");
        return -1;
    }
    char *text = malloc(16385);
    char *conf = malloc(KL_WIFI_CONF_MAX);
    char *tmp = malloc(KL_WIFI_CONF_MAX);
    int ret = -1;
    if (!text || !conf || !tmp) {
        snprintf(msg, n, "Out of memory.");
        goto out;
    }
    if (kl_read_file(path, text, 16385) < 0) {
        snprintf(msg, n, "Cannot read kindling/wifi.txt: %s", strerror(errno));
        goto out;
    }
    kl_wifi_net_t nets[16];
    int line = 0;
    char err[128];
    int cnt = kl_wifi_import_parse(text, nets, (int)KL_ARRAY_LEN(nets), &line, err, sizeof err);
    memset(text, 0, 16385);
    if (cnt < 0) {
        snprintf(msg, n, "kindling/wifi.txt line %d: %s. Nothing was changed.", line, err);
        goto out;
    }
    if (cnt == 0) {
        snprintf(msg, n, "kindling/wifi.txt has no networks (expected ssid=... lines).");
        goto out;
    }

    const char *confp = kl_wpa_conf_path();
    ssize_t cl = kl_read_file(confp, conf, KL_WIFI_CONF_MAX);
    if (cl < 0) {
        if (errno != ENOENT) {
            snprintf(msg, n, "Cannot read %s: %s", confp, strerror(errno));
            goto out;
        }
        kl_strlcpy(conf, CONF_HEADER, KL_WIFI_CONF_MAX);
    } else if (cl >= KL_WIFI_CONF_MAX - 1) {
        snprintf(msg, n, "%s is too large.", confp);
        goto out;
    }
    char names[256] = "";
    for (int i = 0; i < cnt; i++) {
        char ssid[2 * KL_SSID_MAX + 3], block[512];
        if (kl_wpa_format_ssid(nets[i].ssid, nets[i].ssid_len, ssid, sizeof ssid) < 0 ||
            kl_wpa_network_block(&nets[i], block, sizeof block) < 0) {
            snprintf(msg, n, "Invalid network #%d in kindling/wifi.txt. Nothing was changed.", i + 1);
            goto out;
        }
        if (kl_wpa_conf_remove_ssid(conf, ssid, tmp, KL_WIFI_CONF_MAX) < 0)
            goto toolarge;
        size_t tl = strlen(tmp);
        int need_nl = tl && tmp[tl - 1] != '\n';
        if (tl + need_nl + strlen(block) + 1 >= KL_WIFI_CONF_MAX)
            goto toolarge;
        if (need_nl)
            tmp[tl++] = '\n';
        memcpy(tmp + tl, block, strlen(block) + 1);
        memset(block, 0, sizeof block);
        memcpy(conf, tmp, strlen(tmp) + 1);
        size_t nl = strlen(names);
        char disp[KL_SSID_MAX + 1];
        memcpy(disp, nets[i].ssid, nets[i].ssid_len);
        disp[nets[i].ssid_len] = '\0';
        for (size_t k = 0; k < nets[i].ssid_len; k++)
            if ((unsigned char)disp[k] < 0x20)
                disp[k] = '?';
        snprintf(names + nl, sizeof names - nl, "%s%s", nl ? ", " : "", disp);
    }
    memset(nets, 0, sizeof nets);
    if (kl_write_file_atomic(confp, conf, strlen(conf)) < 0) {
        snprintf(msg, n, "Cannot write %s: %s. kindling/wifi.txt was kept.", confp, strerror(errno));
        goto out;
    }
    chmod(confp, 0600);
    int removed = unlink(path) == 0;
    sync();
    int live = cli_ok((const char *const[]){"reconfigure", NULL}, NULL, 0) == 0;
    if (live)
        wifi_kick_dhcp();
    snprintf(msg, n, "Imported %d network%s: %s.\n%s%s", cnt, cnt == 1 ? "" : "s", names,
             live ? "WiFi is reconnecting." : "The WiFi service is not running; the networks "
                                               "will be used when it starts.",
             removed ? "" : "\nWARNING: could not delete kindling/wifi.txt (it contains your "
                            "password). Delete it by hand.");
    ret = cnt;
    goto out;
toolarge:
    snprintf(msg, n, "wpa_supplicant.conf would become too large. Nothing was changed.");
out:
    if (conf)
        memset(conf, 0, KL_WIFI_CONF_MAX);
    if (tmp)
        memset(tmp, 0, KL_WIFI_CONF_MAX);
    free(text);
    free(conf);
    free(tmp);
    return ret;
}
