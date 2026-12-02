/*
 * wifiscreen.h — Settings > Network > WiFi (wifiscreen.c): status, saved
 * networks, scan results. Owned by stream N (moved out of ui.h).
 */
#ifndef KL_WIFISCREEN_H
#define KL_WIFISCREEN_H

#include "ui.h"
#include "wpa_conf.h"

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
/* KL_ACT_BACK: leave the WiFi screen. */
kl_action_t wifiscreen_handle(wifiscreen_t *w, kl_ui_t *ui, const kindle_event_t *ev);
/* Render mode: the "Couldn't connect — check the password" dialog (Cancel /
 * Retype) shown after a failed password entry, over the current screen. */
void wifiscreen_connect_failed_draw(kl_ui_t *ui, const char *ssid);

#endif
