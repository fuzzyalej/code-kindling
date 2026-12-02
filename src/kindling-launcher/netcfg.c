/* netcfg.c — see netcfg.h. */
#include "netcfg.h"
#include "wpa_conf.h"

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
