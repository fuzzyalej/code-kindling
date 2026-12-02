/* netcfg.c — see netcfg.h. */
#include "netcfg.h"
#include "wpa_conf.h"

#include <stdio.h>
#include <string.h>

const char *kl_psk_problem(const char *pw)
{
    if (!pw)
        return "8 to 63 characters";
    if (kl_wpa_psk_kind(pw) != KL_PSK_INVALID)
        return NULL;
    size_t n = strlen(pw);
    if (n < 8 || n > 63)
        return "8 to 63 characters";
    return "Only letters, digits, spaces and symbols (no accents)";
}

int kl_default_route(const char *text)
{
    if (!text)
        return 0;
    for (const char *l = text; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t)(e - l) : strlen(l);
        char line[256], iface[32], dest[32], gw[32];
        unsigned flags;
        if (len < sizeof line) {
            memcpy(line, l, len);
            line[len] = '\0';
            if (sscanf(line, "%31s %31s %31s %x", iface, dest, gw, &flags) == 4 &&
                !strcmp(dest, "00000000") && (flags & 0x1u) /* RTF_UP */)
                return 1;
        }
        l += len + (e ? 1 : 0);
    }
    return 0;
}
