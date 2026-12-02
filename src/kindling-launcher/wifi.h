/*
 * wifi.h — WiFi backend: wpa_cli queries/commands and the wifi.txt import.
 *
 * All commands run as
 *     $KINDLING_WPA_CLI -p $KINDLING_WPA_CTRL -i $KINDLING_WIFI_IFACE <cmd> ...
 * (defaults: wpa_cli, /var/run/wpa_supplicant, wlan0) through kl_run() —
 * argv arrays, no shell — with a 5 s timeout.
 *
 * Import flow (the way to add a WPA network without an on-screen keyboard):
 *   1. The user creates <storage>/kindling/wifi.txt (see wpa_conf.h for the
 *      format: ssid=..., psk=..., hidden=1).
 *   2. On launcher start, and from Settings > WiFi > Import, the file is
 *      parsed. For each network, existing blocks with the same SSID are
 *      removed from kl_wpa_conf_path() ($KINDLING_WPA_CONF, default
 *      <storage>/kindling/wpa_supplicant.conf, the file wpa_supplicant runs
 *      with, so networks survive rootfs updates), and a block with a hex/quoted ssid
 *      and a PBKDF2-derived psk=<64 hex> is appended. The file is written
 *      atomically (mode 0600 is a no-op on vfat).
 *   3. wifi.txt (it holds plaintext passwords) is deleted, `wpa_cli
 *      reconfigure` makes wpa_supplicant reload, and udhcpc is restarted.
 *   On a parse error nothing is changed and the file is kept, so the user
 *   can fix it.
 */
#ifndef KL_WIFI_H
#define KL_WIFI_H

#include <stddef.h>
#include <stdint.h>

#include "wpa_conf.h"

#define KL_WIFI_TIMEOUT_MS 5000
#define KL_WIFI_CONF_MAX 65536

/* Run wpa_cli with the given NULL-terminated extra args. Returns kl_run()'s
 * status; *out holds the output. */
int wifi_cli(char *out, size_t n, const char *const args[]);

/* 0 if wpa_supplicant answered, -1 otherwise (st zeroed). */
int wifi_get_status(kl_wpa_status_t *st);
/* Number of saved networks, or -1 if wpa_supplicant is not reachable. */
int wifi_list_saved(kl_wpa_saved_t *nets, int max);
int wifi_scan_trigger(void);                       /* 0 / -1 */
int wifi_scan_results(kl_wpa_scan_t *res, int max); /* count or -1 */
int wifi_select(int id);                           /* select_network + save */
int wifi_forget(int id);                           /* remove_network + save */
/* add_network + ssid + key_mgmt NONE + select + save. 0 / -1. */
int wifi_connect_open(const uint8_t *ssid, size_t len);
/* Password entry (Settings > Network > WiFi), Review Focus 4: nothing is
 * saved until the network has connected.
 * wifi_add_psk: add_network, set_network ssid, key_mgmt WPA-PSK, psk <64 hex>
 * (PBKDF2 of pass, or pass itself when it is 64 hex digits; the passphrase
 * never reaches wpa_cli), select_network. No save_config. Returns the new id,
 * or -1 (bad input, or any step failed: then the network is removed and the
 * saved config reloaded). */
#define KL_WIFI_CONNECT_MS 20000
int wifi_add_psk(const uint8_t *ssid, size_t len, const char *pass);
/* save_config + wifi_kick_dhcp, after the new network connected. 0 / -1. */
int wifi_commit(void);
/* remove_network id + reconfigure: drop an unsaved network and reload the
 * saved config, which re-enables the networks select_network disabled. */
void wifi_abandon(int id);
/* `sv restart <svdir>/udhcpc` (best effort) so a new network gets a lease
 * right away. */
void wifi_kick_dhcp(void);

/* Path of the import file (<storage>/kindling/wifi.txt). */
const char *wifi_import_path(void);
/* Run the import. Returns the number of networks imported (> 0), 0 if there
 * is no import file, -1 on error. msg gets a user-facing summary. */
int wifi_import(char *msg, size_t n);

#endif
