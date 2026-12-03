/* Frontlight level of kindling-reader (see light.h). */
#include "light.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

#define BL_SYS "/sys/class/backlight/max77696-bl"

static const char *env(const char *name, const char *def)
{
    const char *v = getenv(name);
    return v && *v ? v : def;
}

static int sys_int(const char *file, long *out)
{
    char path[512];
    if (kl_snprintf(path, sizeof path, "%s%s/%s", env("KINDLING_SYSROOT", ""), BL_SYS, file) != 0)
        return -1;
    return kl_read_int(path, out);
}

int rd_light_get(void)
{
    char buf[512];
    kl_status_t st;
    if (kl_read_file(env("KINDLING_STATUS", "/tmp/kindling-status"), buf, sizeof buf) > 0 &&
        kl_parse_status(buf, &st) > 0 && st.frontlight >= 0)
        return st.frontlight > 100 ? 100 : st.frontlight;
    long v;
    if (kl_read_int(env("KINDLING_FRONTLIGHT", "/tmp/kindling-frontlight"), &v) == 0)
        return v < 0 ? 0 : v > 100 ? 100 : (int)v;
    long cur, max;
    if (sys_int("brightness", &cur) == 0 && sys_int("max_brightness", &max) == 0 && max > 0 &&
        cur >= 0)
        return kl_fl_raw_to_pct(cur, max); /* powerd's curve, inverted */
    return -1;
}

int rd_light_set(int pct)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    char buf[16];
    snprintf(buf, sizeof buf, "%d\n", pct);
    return kl_write_file_atomic(env("KINDLING_FRONTLIGHT", "/tmp/kindling-frontlight"), buf,
                                strlen(buf));
}
