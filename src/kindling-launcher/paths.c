/* paths.c — see paths.h. */
#define _GNU_SOURCE
#include "paths.h"
#include "util.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const char *kl_env(const char *name, const char *def)
{
    const char *v = getenv(name);
    return (v && *v) ? v : def;
}

const char *kl_storage_root(void)
{
    static char root[PATH_MAX];
    if (!root[0]) {
        const char *s = kl_env("KINDLING_STORAGE", "/mnt/storage");
        char *r = realpath(s, NULL);
        kl_strlcpy(root, r ? r : s, sizeof root);
        free(r);
        /* no trailing slash (except for "/") */
        size_t n = 0;
        while (root[n])
            n++;
        while (n > 1 && root[n - 1] == '/')
            root[--n] = '\0';
    }
    return root;
}

const char *kl_kindling_dir(void)
{
    static char dir[PATH_MAX];
    if (!dir[0])
        kl_snprintf(dir, sizeof dir, "%s/kindling", kl_storage_root());
    return dir;
}

const char *kl_sys_path(char *buf, size_t n, const char *path)
{
    snprintf(buf, n, "%s%s", kl_env("KINDLING_SYSROOT", ""), path);
    return buf;
}

const char *kl_wpa_conf_path(void)
{
    static char p[PATH_MAX];
    static int warned;
    const char *env = getenv("KINDLING_WPA_CONF");
    if (env && *env)
        return env;
    struct stat st;
    if (stat(kl_kindling_dir(), &st) < 0 || !S_ISDIR(st.st_mode)) {
        if (!warned++)
            fprintf(stderr, "kindling-launcher: %s missing (storage not mounted?): "
                            "using %s for WiFi networks\n",
                    kl_kindling_dir(), KL_WPA_CONF_ROOTFS);
        return KL_WPA_CONF_ROOTFS;
    }
    kl_snprintf(p, sizeof p, "%s/wpa_supplicant.conf", kl_kindling_dir());
    return p;
}

const char *kl_version(void)
{
    static char v[64];
    if (v[0])
        return v;
    kl_strlcpy(v, KINDLING_VERSION, sizeof v);
    FILE *f = fopen(kl_env("KINDLING_RELEASE", "/etc/kindling-release"), "r");
    if (!f)
        return v;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "git: ", 5) == 0) {
            line[strcspn(line, "\r\n")] = '\0';
            if (line[5] && strcmp(line + 5, "unknown") != 0)
                kl_strlcpy(v, line + 5, sizeof v);
            break;
        }
    }
    fclose(f);
    return v;
}
