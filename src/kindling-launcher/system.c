/* system.c — see system.h. */
#define _GNU_SOURCE
#include "system.h"
#include "usbfiles.h"
#include "exec.h"
#include "paths.h"
#include "setconf.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#define BL_SYS "/sys/class/backlight/max77696-bl"
#define SV_TIMEOUT_MS 8000

int sys_frontlight_get(void)
{
    char buf[512], path[512];
    kl_status_t st;
    if (kl_read_file(kl_env("KINDLING_STATUS", "/tmp/kindling-status"), buf, sizeof buf) > 0 &&
        kl_parse_status(buf, &st) > 0 && st.frontlight >= 0)
        return st.frontlight;
    long v;
    if (kl_read_int(kl_env("KINDLING_FRONTLIGHT", "/tmp/kindling-frontlight"), &v) == 0)
        return v < 0 ? 0 : v > 100 ? 100 : (int)v;
    long cur, max;
    if (kl_read_int(kl_sys_path(path, sizeof path, BL_SYS "/brightness"), &cur) == 0 &&
        kl_read_int(kl_sys_path(path, sizeof path, BL_SYS "/max_brightness"), &max) == 0 && max > 0)
        return kl_fl_raw_to_pct(cur, max); /* powerd's curve, inverted */
    return -1;
}

int sys_frontlight_set(int pct)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    char buf[16];
    snprintf(buf, sizeof buf, "%d\n", pct);
    return kl_write_file_atomic(kl_env("KINDLING_FRONTLIGHT", "/tmp/kindling-frontlight"), buf,
                                strlen(buf));
}

const char *sys_settings_path(void)
{
    static char p[PATH_MAX];
    kl_snprintf(p, sizeof p, "%s/settings.conf", kl_kindling_dir());
    return p;
}

long sys_sleep_timeout_get(void)
{
    char buf[4096], v[32];
    if (kl_read_file(sys_settings_path(), buf, sizeof buf) < 0 ||
        kl_conf_get(buf, "KINDLING_IDLE_TIMEOUT", v, sizeof v) < 0)
        return 600;
    char *end;
    long s = strtol(v, &end, 10);
    if (end == v || s < 0)
        return 600;
    return s;
}

int sys_sleep_timeout_set(long seconds)
{
    if (seconds < 0)
        seconds = 0;
    char buf[4096], out[4200], val[32];
    if (kl_read_file(sys_settings_path(), buf, sizeof buf) < 0)
        kl_strlcpy(buf, "# Code Kindling settings (written by kindling-launcher; shell-sourceable)\n",
                   sizeof buf);
    snprintf(val, sizeof val, "%ld", seconds);
    if (kl_conf_set(buf, "KINDLING_IDLE_TIMEOUT", val, out, sizeof out) < 0) {
        errno = EINVAL;
        return -1;
    }
    mkdir(kl_kindling_dir(), 0755);
    if (kl_write_file_atomic(sys_settings_path(), out, strlen(out)) < 0)
        return -1;
    /* powerd reads KINDLING_IDLE_TIMEOUT at start only */
    if (sys_service_status("kindling-powerd") == 1) {
        char svc[PATH_MAX];
        kl_snprintf(svc, sizeof svc, "%s/kindling-powerd", kl_env("KINDLING_SV_DIR", "/etc/sv"));
        const char *argv[] = {kl_env("KINDLING_SV", "sv"), "restart", svc, NULL};
        kl_run(argv, NULL, 0, SV_TIMEOUT_MS);
    }
    return 0;
}

int sys_service_status(const char *name)
{
    char svc[PATH_MAX], out[256];
    kl_snprintf(svc, sizeof svc, "%s/%s", kl_env("KINDLING_SV_DIR", "/etc/sv"), name);
    const char *argv[] = {kl_env("KINDLING_SV", "sv"), "status", svc, NULL};
    int rc = kl_run(argv, out, sizeof out, SV_TIMEOUT_MS);
    if (rc != 0)
        return -1;
    if (!strncmp(out, "run:", 4))
        return 1;
    if (!strncmp(out, "down:", 5) || !strncmp(out, "finish:", 7))
        return 0;
    return -1;
}

const char *sys_ssh_label(int ssh)
{
    if (ssh == 0)
        return "Off";
    if (ssh != 1)
        return "Unavailable";
    char mode[32];
    if (kl_read_file(kl_env("KINDLING_SSH_MODEFILE", "/run/kindling/ssh-mode"), mode, sizeof mode) > 0) {
        if (!strncmp(mode, "key", 3))
            return "On (key-only, WiFi+USB)";
        if (!strncmp(mode, "password", 8))
            return "On (USB only, password)";
    }
    return "On (port 22)";
}

int sys_service_set(const char *name, int up)
{
    char svc[PATH_MAX];
    kl_snprintf(svc, sizeof svc, "%s/%s", kl_env("KINDLING_SV_DIR", "/etc/sv"), name);
    const char *argv[] = {kl_env("KINDLING_SV", "sv"), up ? "up" : "down", svc, NULL};
    return kl_run(argv, NULL, 0, SV_TIMEOUT_MS) == 0 ? 0 : -1;
}

void sys_devname_get(char *out, size_t n)
{
    char raw[256], path[PATH_MAX];
    /* Like kindling-setting: a value with characters outside its safe set
     * (a hand-edited 'My Kindle') counts as missing, so both sides agree. */
    static const char safe[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.,:+<>/-";
    if (kl_setting_get("KINDLING_DEVICE_NAME", raw, sizeof raw) < 0 || !raw[0] ||
        raw[strspn(raw, safe)]) {
        if (kl_read_file(kl_sys_path(path, sizeof path, "/etc/hostname"), raw, sizeof raw) < 0)
            raw[0] = '\0';
        raw[strcspn(raw, "\r\n")] = '\0';
    }
    kl_devname_sanitise(raw, out, n);
}

int sys_devname_set(const char *raw, char *out, size_t n)
{
    kl_devname_sanitise(raw, out, n);
    if (kl_setting_set("KINDLING_DEVICE_NAME", out, KL_VAL_WORD) < 0)
        return -1;
    const char *hn[] = {kl_env("KINDLING_HOSTNAME_CMD", "hostname"), out, NULL};
    if (kl_run(hn, NULL, 0, SV_TIMEOUT_MS) != 0)
        fprintf(stderr, "kindling-launcher: hostname %s failed\n", out);
    if (kl_setting_bool("KINDLING_AIRPLANE", 0))
        return 0; /* udhcpc is down; it sends $(hostname) when it starts again */
    char svc[PATH_MAX];
    kl_snprintf(svc, sizeof svc, "%s/udhcpc", kl_env("KINDLING_SV_DIR", "/etc/sv"));
    const char *argv[] = {kl_env("KINDLING_SV", "sv"), "restart", svc, NULL};
    if (kl_run(argv, NULL, 0, SV_TIMEOUT_MS) != 0)
        fprintf(stderr, "kindling-launcher: sv restart udhcpc failed\n");
    return 0;
}

int sys_ifaddr(const char *iface, char *buf, size_t n)
{
    struct ifaddrs *ifa = NULL;
    buf[0] = '\0';
    if (getifaddrs(&ifa) < 0)
        return -1;
    int found = -1;
    for (struct ifaddrs *p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !p->ifa_name ||
            strcmp(p->ifa_name, iface))
            continue;
        const struct sockaddr_in *sin = (const struct sockaddr_in *)(const void *)p->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, (socklen_t)n)) {
            found = 0;
            break;
        }
    }
    freeifaddrs(ifa);
    return found;
}

int sys_disk_free(const char *path, char *buf, size_t n)
{
    struct statvfs sv;
    if (statvfs(path, &sv) < 0) {
        kl_strlcpy(buf, "unknown", n);
        return -1;
    }
    char f[32], t[32];
    kl_human_size((uint64_t)sv.f_bavail * sv.f_frsize, f, sizeof f);
    kl_human_size((uint64_t)sv.f_blocks * sv.f_frsize, t, sizeof t);
    snprintf(buf, n, "%s free of %s", f, t);
    return 0;
}

long sys_uptime(void)
{
    char path[512], buf[64];
    if (kl_read_file(kl_sys_path(path, sizeof path, "/proc/uptime"), buf, sizeof buf) <= 0)
        return -1;
    return strtol(buf, NULL, 10);
}

static void add(sys_info_row_t *rows, int *n, int max, const char *k, const char *v)
{
    if (*n >= max)
        return;
    kl_strlcpy(rows[*n].key, k, sizeof rows[*n].key);
    kl_strlcpy(rows[*n].value, v, sizeof rows[*n].value);
    (*n)++;
}

int sys_info(sys_info_row_t *rows, int max)
{
    int n = 0;
    char v[160];
    snprintf(v, sizeof v, "Code Kindling %s", kl_version());
    add(rows, &n, max, "Version", v);
    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(v, sizeof v, "Linux %s (%s)", u.release, u.machine);
        add(rows, &n, max, "Kernel", v);
    }
    if (gethostname(v, sizeof v) == 0) {
        v[sizeof v - 1] = '\0';
        add(rows, &n, max, "Hostname", v);
    }
    static const struct {
        const char *iface, *label;
    } ifs[] = {{"usb0", "USB network"}, {"wlan0", "WiFi"}};
    for (size_t i = 0; i < KL_ARRAY_LEN(ifs); i++) {
        char ip[64];
        if (sys_ifaddr(ifs[i].iface, ip, sizeof ip) == 0)
            snprintf(v, sizeof v, "%s (%s)", ip, ifs[i].iface);
        else
            snprintf(v, sizeof v, "not connected (%s)", ifs[i].iface);
        add(rows, &n, max, ifs[i].label, v);
    }
    sys_disk_free(kl_storage_root(), v, sizeof v);
    add(rows, &n, max, "Storage", v);
    long up = sys_uptime();
    if (up >= 0)
        kl_format_uptime(up, v, sizeof v);
    else
        kl_strlcpy(v, "unknown", sizeof v);
    add(rows, &n, max, "Uptime", v);
    add(rows, &n, max, "SSH", sys_ssh_label(sys_service_status("dropbear")));
    kl_docimg_state_t di;
    kl_docimg_state_read(&di);
    kl_docimg_label(&di, v, sizeof v);
    add(rows, &n, max, "Books image", v);
    add(rows, &n, max, "Storage path", kl_storage_root());
    return n;
}

void sys_reboot(void)
{
    /* The system is going down: let runit's SIGTERM end us at once instead
     * of waiting out the sleeps below (the launcher's handler only flags). */
    signal(SIGTERM, SIG_DFL);
    sync();
    if (access("/sbin/kindling-shutdown", X_OK) == 0) {
        /* clean: stops runit services, stage 3 then runs reboot -f */
        kl_run((const char *const[]){"/sbin/reboot", NULL}, NULL, 0, 10000);
        for (int i = 0; i < 30; i++)
            sleep(1);
    }
    sync();
    kl_run((const char *const[]){"reboot", "-f", NULL}, NULL, 0, 10000);
    sleep(2);
    sync();
    reboot(RB_AUTOBOOT);
}

int sys_disable_boot_flag(void)
{
    char p[PATH_MAX];
    kl_snprintf(p, sizeof p, "%s/boot.flag", kl_kindling_dir());
    if (unlink(p) < 0 && errno != ENOENT)
        return -1;
    sync();
    return 0;
}
