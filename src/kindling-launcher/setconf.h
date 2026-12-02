/*
 * setconf.h — the launcher's settings.conf (<storage>/kindling/settings.conf):
 * typed reads and validated, quoted writes (see kl_val_kind_t in util.h).
 *
 * A setting is written here before it is applied, so a crash between the two
 * leaves the persisted choice. Run scripts read the file only through
 * /usr/sbin/kindling-setting.
 */
#ifndef KL_SETCONF_H
#define KL_SETCONF_H

#include <stddef.h>

#include "util.h"

int  kl_setting_get(const char *key, char *out, size_t n);          /* settings.conf; 0 / -1 */
long kl_setting_int(const char *key, long def, long min, long max); /* def if missing/garbage/out of range */
int  kl_setting_bool(const char *key, int def);                     /* "1" -> 1, "0" -> 0, else def */
/* mkdir <storage>/kindling, then kl_conf_file_set(sys_settings_path(), ...). 0 / -1 (errno). */
int  kl_setting_set(const char *key, const char *value, kl_val_kind_t kind);
const char *kl_reader_settings_path(void);  /* <storage>/kindling/reader/settings.conf */

#endif
