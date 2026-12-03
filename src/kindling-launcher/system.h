/*
 * system.h — settings backend: frontlight, sleep timeout, SSH service,
 * system information, reboot and boot-to-stock.
 *
 * Frontlight: written as "N\n" (0..100) to $KINDLING_FRONTLIGHT
 * (/tmp/kindling-frontlight, atomic rename), which kindling-powerd watches.
 * The current level comes from powerd's status file (frontlight=), then
 * the control file, then the backlight sysfs node (inverted along powerd's
 * curve: kl_fl_raw_to_pct, kindling-powerd/fl_curve.h).
 *
 * Sleep timeout: persisted as KINDLING_IDLE_TIMEOUT=<seconds> in
 * <storage>/kindling/settings.conf (shell-sourceable; 0 = never). powerd
 * only reads KINDLING_IDLE_TIMEOUT from its environment at start, so its
 * run script has to source this file (follow-up for the powerd service),
 * and the launcher restarts powerd (`sv restart /etc/sv/kindling-powerd`)
 * after a change.
 *
 * Reboot: Code Kindling runs chrooted under the stock upstart (PID 1), so a
 * plain `reboot` would only signal upstart. If /sbin/kindling-shutdown is
 * installed (the rootfs's reboot wrapper: stops runit services, then
 * stage 3 does `reboot -f`), we run /sbin/reboot; otherwise, or if we are
 * still alive 30 s later, we sync and run `reboot -f`, and finally call
 * reboot(2) directly.
 *
 * Boot to stock: remove <storage>/kindling/boot.flag, sync, reboot. To come
 * back, create the file again (over USB from the stock OS:
 * kindling/boot.flag).
 */
#ifndef KL_SYSTEM_H
#define KL_SYSTEM_H

#include <stddef.h>

/* ---- frontlight ---- */
int sys_frontlight_get(void);     /* 0..100, or -1 if unknown */
int sys_frontlight_set(int pct);  /* clamps; 0 / -1 */

/* ---- settings.conf ---- */
const char *sys_settings_path(void);
long sys_sleep_timeout_get(void); /* seconds, default 600 */
/* Persist and restart powerd. 0 / -1 (errno). */
int sys_sleep_timeout_set(long seconds);

/* ---- runit services ---- */
/* 1 = running, 0 = down, -1 = unknown (no sv / no such service). */
int sys_service_status(const char *name);
int sys_service_set(const char *name, int up); /* sv up|down; 0 / -1 */

/* ---- device name (Settings > Device) ---- */
/* The effective name, as /usr/sbin/kindling-devname prints it:
 * KINDLING_DEVICE_NAME, else the first line of $KINDLING_SYSROOT/etc/hostname,
 * else "kindling"; always sanitised (kl_devname_sanitise). */
void sys_devname_get(char *out, size_t n);
/* Sanitise raw into out and save it as KINDLING_DEVICE_NAME (WORD), then
 * apply it: `hostname NAME` ($KINDLING_HOSTNAME_CMD) and, unless Airplane
 * mode is on, `sv restart /etc/sv/udhcpc` so the next DHCP request carries
 * the new name (udhcpc -x hostname:$(hostname)). The USB product string
 * (g_ether iProduct) is set at boot only. 0 / -1 (not saved, errno); a
 * failure to apply is only logged. */
int sys_devname_set(const char *raw, char *out, size_t n);

/* SSH row label for the dropbear state `ssh` (sys_service_status): when
 * running, the login mode the dropbear run script recorded in
 * $KINDLING_SSH_MODEFILE (/run/kindling/ssh-mode: "key" = key-only, port
 * open on WiFi; "password" = USB only). */
const char *sys_ssh_label(int ssh);

/* ---- information ---- */
/* IPv4 address of iface into buf; -1 if none. */
int sys_ifaddr(const char *iface, char *buf, size_t n);
/* "1.2 GB free of 1.4 GB" for path; -1 on error. */
int sys_disk_free(const char *path, char *buf, size_t n);
long sys_uptime(void); /* seconds, -1 unknown */

typedef struct {
    char key[32];
    char value[160];
} sys_info_row_t;

/* Fill up to max rows of system information. Returns the count. */
int sys_info(sys_info_row_t *rows, int max);

/* ---- power ---- */
/* Never returns on success. */
void sys_reboot(void);
/* Remove the boot flag. 0, or -1 (errno) if it exists but can't be
 * removed. */
int sys_disable_boot_flag(void);

#endif
