/* Frontlight level for the reader's menu: the same sources and control file
 * as the launcher's Settings (kindling-launcher/system.c sys_frontlight_*),
 * applied by kindling-powerd.
 *
 * Get: frontlight= of powerd's status file $KINDLING_STATUS
 * (/tmp/kindling-status), else the control file $KINDLING_FRONTLIGHT
 * (/tmp/kindling-frontlight), else $KINDLING_SYSROOT
 * /sys/class/backlight/max77696-bl/{brightness,max_brightness}, inverted
 * along powerd's curve (kl_fl_raw_to_pct, kindling-powerd/fl_curve.h).
 * Set: "<pct>\n" written atomically (tmp + rename) to $KINDLING_FRONTLIGHT;
 * powerd watches its directory with inotify and applies it at once. */
#ifndef KINDLING_READER_LIGHT_H
#define KINDLING_READER_LIGHT_H

int rd_light_get(void);     /* 0..100, or -1 if unknown */
int rd_light_set(int pct);  /* clamps to 0..100; 0 / -1 */

#endif
