/*
 * paths.h — filesystem locations, each overridable from the environment
 * (used for host testing and the --render-screens mode).
 *
 *   KINDLING_STORAGE     user storage root            (/mnt/storage)
 *   KINDLING_SYSROOT     prefix for /sys and /proc    ("")
 *   KINDLING_STATUS      powerd status file           (/tmp/kindling-status)
 *   KINDLING_FRONTLIGHT  powerd frontlight control    (/tmp/kindling-frontlight)
 *   KINDLING_EVENTS      powerd events FIFO           (/run/kindling-events)
 *   KINDLING_ACTIVITY    powerd activity file         (/run/kindling-activity)
 *   KINDLING_FONT        UI font (TTF)
 *   KINDLING_WPA_CONF    wpa_supplicant.conf          (<storage>/kindling/wpa_supplicant.conf,
 *                                                     see kl_wpa_conf_path())
 *   KINDLING_RELEASE     release stamp                (/etc/kindling-release)
 *   KINDLING_WPA_CLI     wpa_cli binary               (wpa_cli)
 *   KINDLING_WPA_CTRL    wpa_supplicant ctrl dir      (/var/run/wpa_supplicant)
 *   KINDLING_WIFI_IFACE  WiFi interface               (wlan0)
 *   KINDLING_SV          runit sv binary              (sv)
 *   KINDLING_SV_DIR      runit service directory      (/etc/sv)
 */
#ifndef KL_PATHS_H
#define KL_PATHS_H

#include <stddef.h>

/* getenv(name) if set and non-empty, else def. */
const char *kl_env(const char *name, const char *def);

/* Storage root, resolved with realpath() once (falls back to the literal
 * value if it does not exist). */
const char *kl_storage_root(void);
/* <storage>/kindling */
const char *kl_kindling_dir(void);
/* The wpa_supplicant.conf that wpa_supplicant uses and the wifi.txt import
 * writes: $KINDLING_WPA_CONF if set, else <storage>/kindling/
 * wpa_supplicant.conf (on the user partition, so saved networks survive
 * rootfs updates). If <storage>/kindling does not exist (storage not
 * mounted) it falls back to KL_WPA_CONF_ROOTFS, like
 * /etc/sv/wpa_supplicant/run does, and logs that once. */
const char *kl_wpa_conf_path(void);
#define KL_WPA_CONF_ROOTFS "/etc/wpa_supplicant/wpa_supplicant.conf"

/* Code Kindling version: the "git:" line of $KINDLING_RELEASE
 * (/etc/kindling-release, rewritten by post-build.sh on every image build),
 * else the compile-time KINDLING_VERSION. Read once. */
const char *kl_version(void);

/* <sysroot><path> into buf. Returns buf. */
const char *kl_sys_path(char *buf, size_t n, const char *path);

#define KL_DEFAULT_FONT "/usr/share/kindling/fonts/DejaVuSans.ttf"
#define KL_FALLBACK_FONT "/usr/share/fonts/dejavu/DejaVuSans.ttf"
#define KL_MONO_FONT "/usr/share/fonts/dejavu/DejaVuSansMono.ttf" /* text view, mono */

#endif
