/*
 * wpa_conf.h — wpa_supplicant configuration and wpa_cli output handling
 * (pure, unit-tested).
 *
 * Escaping decision (Review Focus 5)
 * ----------------------------------
 * wpa_supplicant's quoted strings (ssid="...", psk="...") are NOT C strings:
 * wpa_config_parse_string() takes everything between the first and the
 * LAST '"' literally, so there are no backslash escapes. `\"` would become
 * a backslash and a quote in the SSID/passphrase. The P"..." printf-escaped
 * form only exists in newer versions. Instead of depending on parser
 * quirks we write:
 *   - ssid: "quoted" only when every byte is printable ASCII (0x20..0x7e)
 *     and is neither '"' nor '\\'. Anything else (quotes, backslashes,
 *     UTF-8, control bytes) is written as an unquoted hex string
 *     (ssid=4d79...), which every wpa_supplicant version parses exactly.
 *   - psk: never the passphrase. We derive the 256-bit PSK with
 *     PBKDF2-HMAC-SHA1(passphrase, ssid, 4096, 32), like wpa_passphrase, and
 *     write psk=<64 hex digits>. Quoting problems go away, and the
 *     plaintext passphrase never lands in the config file.
 * Passphrases must be 8..63 printable ASCII characters (IEEE 802.11i). A
 * 64-hex-digit value is taken as a raw PSK.
 */
#ifndef KL_WPA_CONF_H
#define KL_WPA_CONF_H

#include <stddef.h>
#include <stdint.h>

#define KL_SSID_MAX 32

typedef struct {
    uint8_t ssid[KL_SSID_MAX];
    size_t ssid_len;      /* 1..32 */
    char psk[65];         /* passphrase (8..63) or 64 hex; "" = open network */
    int hidden;           /* scan_ssid=1 */
} kl_wifi_net_t;

typedef enum { KL_PSK_INVALID = 0, KL_PSK_PASSPHRASE, KL_PSK_HEX } kl_psk_kind_t;

/* Classify a PSK string. */
kl_psk_kind_t kl_wpa_psk_kind(const char *psk);
/* 1 if the SSID must be written in hex form. */
int kl_wpa_ssid_needs_hex(const uint8_t *ssid, size_t len);
/* ssid value for wpa_supplicant.conf / wpa_cli set_network: "name" or hex.
 * Returns 0, or -1 (len 0 / > 32, or out too small; needs 2*32+1 = 65). */
int kl_wpa_format_ssid(const uint8_t *ssid, size_t len, char *out, size_t n);
/* PSK = PBKDF2-HMAC-SHA1(pass, ssid, 4096, 32) as 64 lower-case hex digits.
 * Returns 0 or -1 (invalid passphrase or ssid). */
int kl_wpa_psk_hex(const char *passphrase, const uint8_t *ssid, size_t ssid_len, char out[65]);
/* Render a complete network={...} block (with a leading comment line).
 * Returns 0, or -1 if the network is invalid or out is too small. */
int kl_wpa_network_block(const kl_wifi_net_t *net, char *out, size_t n);

/* Remove network={...} blocks whose ssid= value equals ssid_value (as
 * produced by kl_wpa_format_ssid). The comment line we write right before
 * a block goes too. Returns the number removed, or -1 if out is too
 * small. */
int kl_wpa_conf_remove_ssid(const char *conf, const char *ssid_value, char *out, size_t n);

/* ---- wifi.txt import ----------------------------------------------------- */

/* Parse the import file:
 *     # comment
 *     ssid=My Network
 *     psk=my passphrase
 *     hidden=1
 *     ssid=Cafe (open network: no psk line)
 * Each "ssid=" starts a new network. Values run to the end of the line.
 * Surrounding blanks are trimmed, unless the value is wrapped in double
 * quotes: then the text between the outer quotes is taken literally (no
 * escapes). Keys: ssid, psk (alias password), hidden. A UTF-8 BOM and CRLF
 * line ends are accepted.
 * Returns the number of networks (<= max), or -1 on error with *err_line
 * set to the 1-based line number and err (if non-NULL) to a reason. */
int kl_wifi_import_parse(const char *text, kl_wifi_net_t *nets, int max, int *err_line,
                         char *err, size_t errlen);

/* ---- wpa_cli output -------------------------------------------------------- */

/* Decode wpa_supplicant's printf_encode()d text (\\, \", \e, \n, \r, \t,
 * \xNN) into raw bytes. Returns the length, or -1 on overflow. */
int kl_wpa_printf_decode(const char *in, uint8_t *out, size_t n);

typedef struct {
    char state[32];   /* wpa_state, e.g. COMPLETED, SCANNING, DISCONNECTED */
    char ssid[96];    /* raw (decoded) bytes, NUL-terminated */
    char ip[48];      /* ip_address */
    char key_mgmt[32];
} kl_wpa_status_t;

/* `wpa_cli status` output. Returns the number of keys recognised. */
int kl_wpa_parse_status(const char *text, kl_wpa_status_t *st);

typedef struct {
    int id;
    char ssid[96];    /* decoded */
    int current;      /* [CURRENT] flag */
    int disabled;     /* [DISABLED] flag */
} kl_wpa_saved_t;

/* `wpa_cli list_networks` output. Returns count (<= max). */
int kl_wpa_parse_networks(const char *text, kl_wpa_saved_t *nets, int max);

typedef struct {
    uint8_t ssid[KL_SSID_MAX];
    size_t ssid_len;
    char ssid_text[96]; /* decoded, NUL-terminated (for display) */
    int dbm;
    int secure;         /* WPA/WPA2/WPA3/WEP/EAP flags present */
    char security[24];  /* "WPA2", "WPA", "WEP", "WPA3", "EAP", "Open" */
} kl_wpa_scan_t;

/* `wpa_cli scan_results` output: hidden (empty) SSIDs dropped, duplicate
 * SSIDs merged (strongest kept), sorted by signal (strongest first).
 * Returns count (<= max). */
int kl_wpa_parse_scan(const char *text, kl_wpa_scan_t *res, int max);

/* Signal level as printed by drivers: dBm (negative) or a 0..100 quality /
 * unsigned byte; normalised to dBm. */
int kl_normalize_dbm(int v);

#endif
