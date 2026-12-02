/* setconf.c — settings.conf accessors (see setconf.h). */
#define _GNU_SOURCE
#include "setconf.h"

#include "paths.h"
#include "system.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int kl_setting_get(const char *key, char *out, size_t n)
{
    return kl_conf_file_get(sys_settings_path(), key, out, n);
}

long kl_setting_int(const char *key, long def, long min, long max)
{
    char v[32];
    if (kl_setting_get(key, v, sizeof v) < 0)
        return def;
    char *end;
    errno = 0;
    long x = strtol(v, &end, 10);
    if (end == v || *end || errno || x < min || x > max)
        return def;
    return x;
}

int kl_setting_bool(const char *key, int def)
{
    char v[8];
    if (kl_setting_get(key, v, sizeof v) < 0)
        return def;
    if (!strcmp(v, "1"))
        return 1;
    if (!strcmp(v, "0"))
        return 0;
    return def;
}

int kl_setting_set(const char *key, const char *value, kl_val_kind_t kind)
{
    if (mkdir(kl_kindling_dir(), 0755) < 0 && errno != EEXIST)
        return -1;
    return kl_conf_file_set(sys_settings_path(), key, value, kind);
}

const char *kl_reader_settings_path(void)
{
    static char p[PATH_MAX];
    kl_snprintf(p, sizeof p, "%s/reader/settings.conf", kl_kindling_dir());
    return p;
}
