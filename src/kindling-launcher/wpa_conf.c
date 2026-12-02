/* wpa_conf.c — see wpa_conf.h. */
#define _GNU_SOURCE
#include "wpa_conf.h"
#include "sha1.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char hexd[] = "0123456789abcdef";

static int is_hex(int c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

kl_psk_kind_t kl_wpa_psk_kind(const char *psk)
{
    if (!psk)
        return KL_PSK_INVALID;
    size_t n = strlen(psk);
    if (n == 64) {
        size_t i;
        for (i = 0; i < 64 && is_hex((unsigned char)psk[i]); i++) {
        }
        if (i == 64)
            return KL_PSK_HEX;
    }
    if (n < 8 || n > 63)
        return KL_PSK_INVALID;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)psk[i];
        if (c < 0x20 || c > 0x7e)
            return KL_PSK_INVALID;
    }
    return KL_PSK_PASSPHRASE;
}

int kl_wpa_ssid_needs_hex(const uint8_t *ssid, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (ssid[i] < 0x20 || ssid[i] > 0x7e || ssid[i] == '"' || ssid[i] == '\\')
            return 1;
    return 0;
}

int kl_wpa_format_ssid(const uint8_t *ssid, size_t len, char *out, size_t n)
{
    if (!ssid || len == 0 || len > KL_SSID_MAX || !out)
        return -1;
    if (kl_wpa_ssid_needs_hex(ssid, len)) {
        if (n < 2 * len + 1)
            return -1;
        for (size_t i = 0; i < len; i++) {
            out[2 * i] = hexd[ssid[i] >> 4];
            out[2 * i + 1] = hexd[ssid[i] & 15];
        }
        out[2 * len] = '\0';
        return 0;
    }
    if (n < len + 3)
        return -1;
    out[0] = '"';
    memcpy(out + 1, ssid, len);
    out[len + 1] = '"';
    out[len + 2] = '\0';
    return 0;
}

int kl_wpa_psk_hex(const char *pass, const uint8_t *ssid, size_t ssid_len, char out[65])
{
    if (kl_wpa_psk_kind(pass) != KL_PSK_PASSPHRASE || !ssid || ssid_len == 0 ||
        ssid_len > KL_SSID_MAX)
        return -1;
    uint8_t psk[32];
    kl_pbkdf2_sha1((const uint8_t *)pass, strlen(pass), ssid, ssid_len, 4096, psk, sizeof psk);
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[psk[i] >> 4];
        out[2 * i + 1] = hexd[psk[i] & 15];
    }
    out[64] = '\0';
    memset(psk, 0, sizeof psk);
    return 0;
}

int kl_wpa_network_block(const kl_wifi_net_t *net, char *out, size_t n)
{
    char ssid[2 * KL_SSID_MAX + 3], psk[65];
    if (!net || kl_wpa_format_ssid(net->ssid, net->ssid_len, ssid, sizeof ssid) < 0)
        return -1;
    const char *keyline;
    char keybuf[96];
    if (!net->psk[0]) {
        keyline = "\tkey_mgmt=NONE\n";
    } else {
        switch (kl_wpa_psk_kind(net->psk)) {
        case KL_PSK_PASSPHRASE:
            if (kl_wpa_psk_hex(net->psk, net->ssid, net->ssid_len, psk) < 0)
                return -1;
            break;
        case KL_PSK_HEX:
            for (int i = 0; i < 64; i++) {
                char c = net->psk[i];
                psk[i] = (c >= 'A' && c <= 'F') ? (char)(c - 'A' + 'a') : c;
            }
            psk[64] = '\0';
            break;
        default:
            return -1;
        }
        snprintf(keybuf, sizeof keybuf, "\tpsk=%s\n", psk);
        keyline = keybuf;
    }
    int r = kl_snprintf(out, n,
                        "# added by kindling-launcher\n"
                        "network={\n"
                        "\tssid=%s\n"
                        "%s"
                        "%s"
                        "}\n",
                        ssid, keyline, net->hidden ? "\tscan_ssid=1\n" : "");
    memset(psk, 0, sizeof psk);
    memset(keybuf, 0, sizeof keybuf);
    return r;
}

/* Trim leading/trailing blanks of [s, s+len) -> returns start, sets *len. */
static const char *trim(const char *s, size_t *len)
{
    while (*len && (*s == ' ' || *s == '\t')) {
        s++;
        (*len)--;
    }
    while (*len && (s[*len - 1] == ' ' || s[*len - 1] == '\t' || s[*len - 1] == '\r'))
        (*len)--;
    return s;
}

#define MARKER "# added by kindling-launcher"

int kl_wpa_conf_remove_ssid(const char *conf, const char *ssid_value, char *out, size_t n)
{
    if (!conf || !ssid_value || !out || !n)
        return -1;
    size_t o = 0, marker_off = (size_t)-1;
    int removed = 0;
    const char *p = conf;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p + 1) : strlen(p);
        size_t tl = eol ? (size_t)(eol - p) : len;
        const char *t = trim(p, &tl);
        if (tl >= 9 && !strncmp(t, "network={", 9)) {
            /* find the end of the block */
            const char *q = p + len;
            int match = 0;
            const char *bend = NULL;
            while (*q) {
                const char *e2 = strchr(q, '\n');
                size_t l2 = e2 ? (size_t)(e2 - q) : strlen(q);
                size_t tl2 = l2;
                const char *t2 = trim(q, &tl2);
                if (tl2 == 1 && *t2 == '}') {
                    bend = e2 ? e2 + 1 : q + l2;
                    break;
                }
                if (tl2 > 5 && !strncmp(t2, "ssid=", 5) && tl2 - 5 == strlen(ssid_value) &&
                    !strncmp(t2 + 5, ssid_value, tl2 - 5))
                    match = 1;
                q = e2 ? e2 + 1 : q + l2;
            }
            if (match && bend) {
                if (marker_off != (size_t)-1)
                    o = marker_off; /* drop our comment line too */
                removed++;
                marker_off = (size_t)-1;
                p = bend;
                continue;
            }
        }
        marker_off = (tl == strlen(MARKER) && !strncmp(t, MARKER, tl)) ? o : (size_t)-1;
        if (o + len >= n)
            return -1;
        memcpy(out + o, p, len);
        o += len;
        p += len;
    }
    out[o] = '\0';
    return removed;
}

int kl_wifi_import_parse(const char *text, kl_wifi_net_t *nets, int max, int *err_line,
                         char *err, size_t errlen)
{
    int count = 0, line = 0, cur = -1;
    char dummy[8];
    if (!err) {
        err = dummy;
        errlen = sizeof dummy;
    }
    err[0] = '\0';
    *err_line = 0;
    if (!text)
        return 0;
    if (!strncmp(text, "\xef\xbb\xbf", 3))
        text += 3;

#define FAIL(...)                                  \
    do {                                           \
        *err_line = line;                          \
        snprintf(err, errlen, __VA_ARGS__);        \
        return -1;                                 \
    } while (0)
#define FINISH()                                                                              \
    do {                                                                                      \
        if (cur >= 0 && nets[cur].psk[0] && kl_wpa_psk_kind(nets[cur].psk) == KL_PSK_INVALID) \
            FAIL("password must be 8-63 plain ASCII characters (or 64 hex digits)");          \
    } while (0)

    const char *p = text;
    while (*p) {
        line++;
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        size_t tl = len;
        const char *t = trim(p, &tl);
        if (tl && *t != '#') {
            const char *eq = memchr(t, '=', tl);
            if (!eq)
                FAIL("expected key=value");
            size_t kl = (size_t)(eq - t);
            const char *k = trim(t, &kl);
            size_t vl = tl - (size_t)(eq + 1 - t);
            const char *v = trim(eq + 1, &vl);
            if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') {
                v++;
                vl -= 2;
            }
            if (kl == 4 && !strncmp(k, "ssid", 4)) {
                FINISH();
                if (count >= max)
                    FAIL("too many networks (max %d)", max);
                if (vl == 0 || vl > KL_SSID_MAX)
                    FAIL("network name must be 1-32 bytes");
                cur = count++;
                memset(&nets[cur], 0, sizeof nets[cur]);
                memcpy(nets[cur].ssid, v, vl);
                nets[cur].ssid_len = vl;
            } else if ((kl == 3 && !strncmp(k, "psk", 3)) || (kl == 8 && !strncmp(k, "password", 8))) {
                if (cur < 0)
                    FAIL("psk= before ssid=");
                if (vl >= sizeof nets[cur].psk)
                    FAIL("password too long");
                memcpy(nets[cur].psk, v, vl);
                nets[cur].psk[vl] = '\0';
            } else if (kl == 6 && !strncmp(k, "hidden", 6)) {
                if (cur < 0)
                    FAIL("hidden= before ssid=");
                nets[cur].hidden = (vl == 1 && v[0] == '1') || (vl == 3 && !strncmp(v, "yes", 3)) ||
                                   (vl == 4 && !strncmp(v, "true", 4));
            } else {
                FAIL("unknown key (use ssid=, psk=, hidden=)");
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    FINISH();
#undef FAIL
#undef FINISH
    return count;
}

int kl_wpa_printf_decode(const char *in, uint8_t *out, size_t n)
{
    size_t o = 0;
    for (const char *p = in; *p;) {
        uint8_t c;
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case '\\': c = '\\'; p++; break;
            case '"': c = '"'; p++; break;
            case 'n': c = '\n'; p++; break;
            case 'r': c = '\r'; p++; break;
            case 't': c = '\t'; p++; break;
            case 'e': c = 0x1b; p++; break;
            case 'x':
                if (is_hex((unsigned char)p[1]) && is_hex((unsigned char)p[2])) {
                    c = (uint8_t)(hexval(p[1]) << 4 | hexval(p[2]));
                    p += 3;
                } else {
                    c = 'x';
                    p++;
                }
                break;
            default: c = (uint8_t)*p++; break;
            }
        } else {
            c = (uint8_t)*p++;
        }
        if (o >= n)
            return -1;
        out[o++] = c;
    }
    return (int)o;
}

/* Decode into a NUL-terminated display string (truncated if needed). */
static void decode_text(const char *in, char *out, size_t n)
{
    uint8_t tmp[256];
    int l = kl_wpa_printf_decode(in, tmp, sizeof tmp);
    if (l < 0)
        l = 0;
    size_t m = (size_t)l < n - 1 ? (size_t)l : n - 1;
    memcpy(out, tmp, m);
    out[m] = '\0';
    for (size_t i = 0; i < m; i++)
        if ((unsigned char)out[i] < 0x20)
            out[i] = '?'; /* keep control bytes off the screen */
}

int kl_wpa_parse_status(const char *text, kl_wpa_status_t *st)
{
    memset(st, 0, sizeof *st);
    if (!text)
        return 0;
    int found = 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (len < sizeof line) {
            memcpy(line, p, len);
            line[len] = '\0';
            kl_rstrip(line);
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = '\0';
                const char *v = eq + 1;
                if (!strcmp(line, "wpa_state")) {
                    kl_strlcpy(st->state, v, sizeof st->state);
                    found++;
                } else if (!strcmp(line, "ssid")) {
                    decode_text(v, st->ssid, sizeof st->ssid);
                    found++;
                } else if (!strcmp(line, "ip_address")) {
                    kl_strlcpy(st->ip, v, sizeof st->ip);
                    found++;
                } else if (!strcmp(line, "key_mgmt")) {
                    kl_strlcpy(st->key_mgmt, v, sizeof st->key_mgmt);
                    found++;
                }
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return found;
}

/* Split a line in place on tabs. Returns field count (<= max). */
static int split_tabs(char *line, char **f, int max)
{
    int n = 0;
    char *p = line;
    while (n < max) {
        f[n++] = p;
        char *t = strchr(p, '\t');
        if (!t)
            break;
        *t = '\0';
        p = t + 1;
    }
    return n;
}

static int is_mac(const char *s)
{
    if (strlen(s) != 17)
        return 0;
    for (int i = 0; i < 17; i++) {
        if (i % 3 == 2) {
            if (s[i] != ':')
                return 0;
        } else if (!is_hex((unsigned char)s[i])) {
            return 0;
        }
    }
    return 1;
}

int kl_wpa_parse_networks(const char *text, kl_wpa_saved_t *nets, int max)
{
    int n = 0;
    if (!text)
        return 0;
    const char *p = text;
    while (*p && n < max) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (len < sizeof line) {
            memcpy(line, p, len);
            line[len] = '\0';
            kl_rstrip(line);
            char *f[4];
            int nf = split_tabs(line, f, 4);
            char *end;
            long id = nf >= 2 ? strtol(f[0], &end, 10) : -1;
            if (nf >= 2 && end != f[0] && !*end && id >= 0 && id < 100000) {
                kl_wpa_saved_t *s = &nets[n++];
                memset(s, 0, sizeof *s);
                s->id = (int)id;
                decode_text(f[1], s->ssid, sizeof s->ssid);
                if (nf >= 4) {
                    s->current = strstr(f[3], "[CURRENT]") != NULL;
                    s->disabled = strstr(f[3], "[DISABLED]") != NULL;
                }
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return n;
}

int kl_normalize_dbm(int v)
{
    if (v > 0 && v >= 128)
        return v - 256;
    if (v > 0)
        return v / 2 - 100;
    return v;
}

static void classify(const char *flags, kl_wpa_scan_t *r)
{
    const char *sec = "Open";
    if (strstr(flags, "WEP"))
        sec = "WEP";
    if (strstr(flags, "WPA-"))
        sec = "WPA";
    if (strstr(flags, "WPA2") || strstr(flags, "RSN"))
        sec = "WPA2";
    if (strstr(flags, "SAE") && !strstr(flags, "PSK")) /* WPA2/WPA3 transition: PSK works */
        sec = "WPA3";
    if (strstr(flags, "OWE"))
        sec = "OWE";
    if (strstr(flags, "EAP"))
        sec = "EAP";
    kl_strlcpy(r->security, sec, sizeof r->security);
    r->secure = strcmp(sec, "Open") != 0;
}

static int scan_cmp(const void *a, const void *b)
{
    const kl_wpa_scan_t *x = a, *y = b;
    if (x->dbm != y->dbm)
        return y->dbm - x->dbm;
    return strcmp(x->ssid_text, y->ssid_text);
}

int kl_wpa_parse_scan(const char *text, kl_wpa_scan_t *res, int max)
{
    int n = 0;
    if (!text || max <= 0)
        return 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (len < sizeof line) {
            memcpy(line, p, len);
            line[len] = '\0';
            kl_rstrip(line);
            char *f[5];
            int nf = split_tabs(line, f, 5);
            if (nf == 5 && is_mac(f[0])) {
                kl_wpa_scan_t r;
                memset(&r, 0, sizeof r);
                int l = kl_wpa_printf_decode(f[4], r.ssid, sizeof r.ssid);
                if (l > 0) {
                    r.ssid_len = (size_t)l;
                    decode_text(f[4], r.ssid_text, sizeof r.ssid_text);
                    r.dbm = kl_normalize_dbm(atoi(f[2]));
                    classify(f[3], &r);
                    int dup = -1;
                    for (int i = 0; i < n; i++)
                        if (res[i].ssid_len == r.ssid_len && !memcmp(res[i].ssid, r.ssid, r.ssid_len) &&
                            res[i].secure == r.secure) {
                            dup = i;
                            break;
                        }
                    if (dup >= 0) {
                        if (r.dbm > res[dup].dbm)
                            res[dup] = r;
                    } else if (n < max) {
                        res[n++] = r;
                    }
                }
            }
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    qsort(res, (size_t)n, sizeof *res, scan_cmp);
    return n;
}
