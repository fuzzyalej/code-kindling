/* Host tests: SHA-1 / HMAC / PBKDF2, wpa_supplicant escaping, wifi.txt
 * import, wpa_cli output parsing. */
#define _GNU_SOURCE
#include "sha1.h"
#include "util.h"
#include "wpa_conf.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (strcmp(th_x, th_y) != 0) {                                           \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: %s == %s\n  got:  \"%s\"\n  want: \"%s\"\n", \
                    __FILE__, __LINE__, #a, #b, th_x, th_y);                     \
        }                                                                        \
    } while (0)

static void hex(const uint8_t *d, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++)
        sprintf(out + 2 * i, "%02x", d[i]);
}

static void test_sha1(void)
{
    uint8_t d[20];
    char h[41];
    kl_sha1("abc", 3, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "a9993e364706816aba3e25717850c26c9cd0d89d");
    kl_sha1("", 0, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    kl_sha1(m, strlen(m), d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    /* one million 'a', fed in odd-sized chunks */
    kl_sha1_t c;
    kl_sha1_init(&c);
    char a[997];
    memset(a, 'a', sizeof a);
    size_t left = 1000000;
    while (left) {
        size_t k = left < sizeof a ? left : sizeof a;
        kl_sha1_update(&c, a, k);
        left -= k;
    }
    kl_sha1_final(&c, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

static void test_hmac(void)
{
    /* RFC 2202 */
    uint8_t key[80], d[20];
    char h[41];
    memset(key, 0x0b, 20);
    kl_hmac_sha1(key, 20, (const uint8_t *)"Hi There", 8, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "b617318655057264e28bc0b6fb378c8ef146be00");
    kl_hmac_sha1((const uint8_t *)"Jefe", 4, (const uint8_t *)"what do ya want for nothing?", 28, d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79");
    memset(key, 0xaa, 80);
    const char *msg = "Test Using Larger Than Block-Size Key - Hash Key First";
    kl_hmac_sha1(key, 80, (const uint8_t *)msg, strlen(msg), d);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "aa4ae5e15272d00e95705637ce8a3b55ed402112");
}

static void test_pbkdf2(void)
{
    /* RFC 6070 */
    uint8_t d[25];
    char h[51];
    kl_pbkdf2_sha1((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 1, d, 20);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "0c60c80f961f0e71f3a9b524af6012062fe037a6");
    kl_pbkdf2_sha1((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 4096, d, 20);
    hex(d, 20, h);
    CHECK_EQ_STR(h, "4b007901b765489abead49d926f721d065a429c1");
    kl_pbkdf2_sha1((const uint8_t *)"passwordPASSWORDpassword", 24,
                   (const uint8_t *)"saltSALTsaltSALTsaltSALTsaltSALTsalt", 36, 4096, d, 25);
    hex(d, 25, h);
    CHECK_EQ_STR(h, "3d2eec4fe41c849b80c8d83662c0e44a8b291a964cf2f07038");
}

static void test_wpa_psk(void)
{
    char out[65];
    /* IEEE 802.11i-2004 H.4.1 test vectors */
    CHECK_EQ_INT(kl_wpa_psk_hex("password", (const uint8_t *)"IEEE", 4, out), 0);
    CHECK_EQ_STR(out, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e");
    CHECK_EQ_INT(kl_wpa_psk_hex("ThisIsAPassword", (const uint8_t *)"ThisIsASSID", 11, out), 0);
    CHECK_EQ_STR(out, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af");
    /* 63-char passphrase, 32-byte SSID (cross-checked with python hashlib) */
    CHECK_EQ_INT(kl_wpa_psk_hex("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                                (const uint8_t *)"ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ", 32, out), 0);
    CHECK_EQ_STR(out, "2d43d0dabfdd635377172efa1fc4b4b87dbfc4219193909ded9a7cfb89a3097b");
    /* quotes and backslashes in passphrase and SSID */
    CHECK_EQ_INT(kl_wpa_psk_hex("pa\"ss\\word", (const uint8_t *)"My \"Net\"", 8, out), 0);
    CHECK_EQ_STR(out, "78655c96c9f4255e72901dd7d8b5d7ecad5af7a2d29a536a8180eec76f69b82a");
    /* invalid */
    CHECK_EQ_INT(kl_wpa_psk_hex("short", (const uint8_t *)"x", 1, out), -1);
    CHECK_EQ_INT(kl_wpa_psk_hex("password", (const uint8_t *)"x", 0, out), -1);
    CHECK_EQ_INT(kl_wpa_psk_hex("password", (const uint8_t *)"x", 33, out), -1);
}

static void test_psk_kind(void)
{
    CHECK_EQ_INT(kl_wpa_psk_kind("12345678"), KL_PSK_PASSPHRASE);
    CHECK_EQ_INT(kl_wpa_psk_kind("1234567"), KL_PSK_INVALID);
    CHECK_EQ_INT(kl_wpa_psk_kind("a \"q\" \\ ~ x"), KL_PSK_PASSPHRASE);
    char s[70];
    memset(s, 'a', 63);
    s[63] = '\0';
    CHECK_EQ_INT(kl_wpa_psk_kind(s), KL_PSK_PASSPHRASE);
    memset(s, 'a', 64);
    s[64] = '\0';
    CHECK_EQ_INT(kl_wpa_psk_kind(s), KL_PSK_HEX); /* 64 hex digits */
    s[10] = 'g';
    CHECK_EQ_INT(kl_wpa_psk_kind(s), KL_PSK_INVALID); /* 64 non-hex */
    CHECK_EQ_INT(kl_wpa_psk_kind("caf\xc3\xa9 au lait"), KL_PSK_INVALID); /* non-ASCII */
    CHECK_EQ_INT(kl_wpa_psk_kind("tab\there12"), KL_PSK_INVALID);
    CHECK_EQ_INT(kl_wpa_psk_kind(NULL), KL_PSK_INVALID);
}

static void test_ssid_format(void)
{
    char out[80];
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"Home WiFi", 9, out, sizeof out), 0);
    CHECK_EQ_STR(out, "\"Home WiFi\"");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"a\"b", 3, out, sizeof out), 0);
    CHECK_EQ_STR(out, "612262");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"a\\b", 3, out, sizeof out), 0);
    CHECK_EQ_STR(out, "615c62");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"caf\xc3\xa9", 5, out, sizeof out), 0);
    CHECK_EQ_STR(out, "636166c3a9");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"x\ny", 3, out, sizeof out), 0);
    CHECK_EQ_STR(out, "780a79");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"#not a comment", 14, out, sizeof out), 0);
    CHECK_EQ_STR(out, "\"#not a comment\"");
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"", 0, out, sizeof out), -1);
    uint8_t big[33];
    memset(big, 0xff, sizeof big);
    CHECK_EQ_INT(kl_wpa_format_ssid(big, 33, out, sizeof out), -1);
    CHECK_EQ_INT(kl_wpa_format_ssid(big, 32, out, sizeof out), 0);
    CHECK_EQ_INT((int)strlen(out), 64);
    CHECK_EQ_INT(kl_wpa_format_ssid(big, 32, out, 64), -1); /* no room for NUL */
    CHECK_EQ_INT(kl_wpa_format_ssid((const uint8_t *)"ab", 2, out, 4), -1);
}

static void test_network_block(void)
{
    char out[512];
    kl_wifi_net_t n;
    memset(&n, 0, sizeof n);
    memcpy(n.ssid, "IEEE", 4);
    n.ssid_len = 4;
    strcpy(n.psk, "password");
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), 0);
    CHECK_EQ_STR(out, "# added by kindling-launcher\nnetwork={\n\tssid=\"IEEE\"\n"
                      "\tpsk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e\n}\n");
    CHECK(strstr(out, "password") == NULL); /* plaintext never written */

    /* Review Focus 5: quotes + backslashes everywhere */
    memset(&n, 0, sizeof n);
    memcpy(n.ssid, "My \"Net\"", 8);
    n.ssid_len = 8;
    strcpy(n.psk, "pa\"ss\\word");
    n.hidden = 1;
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), 0);
    CHECK_EQ_STR(out, "# added by kindling-launcher\nnetwork={\n\tssid=4d7920224e657422\n"
                      "\tpsk=78655c96c9f4255e72901dd7d8b5d7ecad5af7a2d29a536a8180eec76f69b82a\n"
                      "\tscan_ssid=1\n}\n");

    /* open network */
    memset(&n, 0, sizeof n);
    memcpy(n.ssid, "Cafe", 4);
    n.ssid_len = 4;
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), 0);
    CHECK_EQ_STR(out, "# added by kindling-launcher\nnetwork={\n\tssid=\"Cafe\"\n\tkey_mgmt=NONE\n}\n");

    /* raw hex PSK is normalised to lower case and used as-is */
    strcpy(n.psk, "F42C6FC52DF0EBEF9EBB4B90B38A5F902E83FE1B135A70E23AED762E9710A12E");
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), 0);
    CHECK(strstr(out, "\tpsk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e\n") != NULL);

    /* invalid */
    strcpy(n.psk, "short");
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), -1);
    strcpy(n.psk, "password");
    n.ssid_len = 0;
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, sizeof out), -1);
    n.ssid_len = 4;
    CHECK_EQ_INT(kl_wpa_network_block(&n, out, 20), -1);
    CHECK_EQ_INT(kl_wpa_network_block(NULL, out, sizeof out), -1);
}

static void test_conf_remove(void)
{
    const char *conf =
        "ctrl_interface=/var/run/wpa_supplicant\n"
        "update_config=1\n"
        "\n"
        "# added by kindling-launcher\n"
        "network={\n"
        "\tssid=\"Home\"\n"
        "\tpsk=abc\n"
        "}\n"
        "network={\n"
        "    ssid=\"Other\"\n"
        "}\n"
        "# added by kindling-launcher\n"
        "network={\n"
        "\tssid=\"Home\"\n"
        "\tkey_mgmt=NONE\n"
        "}\n"
        "network={\n"
        "\tssid=\"Homer\"\n"
        "}\n";
    char out[1024];
    CHECK_EQ_INT(kl_wpa_conf_remove_ssid(conf, "\"Home\"", out, sizeof out), 2);
    CHECK_EQ_STR(out, "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\n"
                      "network={\n    ssid=\"Other\"\n}\n"
                      "network={\n\tssid=\"Homer\"\n}\n");
    CHECK_EQ_INT(kl_wpa_conf_remove_ssid(conf, "\"Nope\"", out, sizeof out), 0);
    CHECK_EQ_STR(out, conf);
    CHECK_EQ_INT(kl_wpa_conf_remove_ssid(conf, "\"Nope\"", out, 10), -1);
    /* unterminated block is kept verbatim */
    CHECK_EQ_INT(kl_wpa_conf_remove_ssid("network={\n\tssid=\"Home\"\n", "\"Home\"", out, sizeof out), 0);
    CHECK_EQ_STR(out, "network={\n\tssid=\"Home\"\n");
}

static void test_import_parse(void)
{
    kl_wifi_net_t n[4];
    int line;
    char err[128];
    const char *t =
        "\xef\xbb\xbf# my networks\r\n"
        "ssid=Home Network  \r\n"
        "psk=  pa\"ss\\word  \r\n"
        "\r\n"
        "ssid=\"  spaced  \"\n"
        "password=\"  12345678 \"\n"
        "hidden=1\n"
        "ssid = Cafe\n";
    CHECK_EQ_INT(kl_wifi_import_parse(t, n, 4, &line, err, sizeof err), 3);
    CHECK_EQ_INT(n[0].ssid_len, 12);
    CHECK(memcmp(n[0].ssid, "Home Network", 12) == 0);
    CHECK_EQ_STR(n[0].psk, "pa\"ss\\word");
    CHECK_EQ_INT(n[0].hidden, 0);
    CHECK_EQ_INT(n[1].ssid_len, 10);
    CHECK(memcmp(n[1].ssid, "  spaced  ", 10) == 0);
    CHECK_EQ_STR(n[1].psk, "  12345678 ");
    CHECK_EQ_INT(n[1].hidden, 1);
    CHECK_EQ_INT(n[2].ssid_len, 4);
    CHECK_EQ_STR(n[2].psk, "");

    CHECK_EQ_INT(kl_wifi_import_parse("", n, 4, &line, err, sizeof err), 0);
    CHECK_EQ_INT(kl_wifi_import_parse("# only comments\n\n", n, 4, &line, err, sizeof err), 0);
    CHECK_EQ_INT(kl_wifi_import_parse(NULL, n, 4, &line, NULL, 0), 0);

    CHECK_EQ_INT(kl_wifi_import_parse("psk=12345678\n", n, 4, &line, err, sizeof err), -1);
    CHECK_EQ_INT(line, 1);
    CHECK(strstr(err, "before ssid") != NULL);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=a\npsk=short\n", n, 4, &line, err, sizeof err), -1);
    CHECK_EQ_INT(line, 2);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=a\npsk=short\nssid=b\n", n, 4, &line, err, sizeof err), -1);
    CHECK_EQ_INT(line, 3); /* detected when the next network starts */
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=\n", n, 4, &line, err, sizeof err), -1);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=123456789012345678901234567890123\n", n, 4, &line, err,
                                      sizeof err),
                 -1);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=a\npass=12345678\n", n, 4, &line, err, sizeof err), -1);
    CHECK(strstr(err, "unknown key") != NULL);
    CHECK_EQ_INT(kl_wifi_import_parse("just text\n", n, 4, &line, err, sizeof err), -1);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=a\nssid=b\nssid=c\n", n, 2, &line, err, sizeof err), -1);
    CHECK_EQ_INT(line, 3);
    CHECK_EQ_INT(kl_wifi_import_parse("ssid=a\npsk=caf\xc3\xa9 caf\xc3\xa9\n", n, 4, &line, err, sizeof err),
                 -1);
}

static void test_printf_decode(void)
{
    uint8_t b[64];
    CHECK_EQ_INT(kl_wpa_printf_decode("plain", b, sizeof b), 5);
    CHECK_EQ_INT(kl_wpa_printf_decode("a\\\"b\\\\c", b, sizeof b), 5);
    CHECK(memcmp(b, "a\"b\\c", 5) == 0);
    CHECK_EQ_INT(kl_wpa_printf_decode("caf\\xc3\\xa9", b, sizeof b), 5);
    CHECK(memcmp(b, "caf\xc3\xa9", 5) == 0);
    CHECK_EQ_INT(kl_wpa_printf_decode("\\n\\r\\t\\e", b, sizeof b), 4);
    CHECK(memcmp(b, "\n\r\t\x1b", 4) == 0);
    CHECK_EQ_INT(kl_wpa_printf_decode("\\xzz", b, sizeof b), 3); /* malformed: literal */
    CHECK_EQ_INT(kl_wpa_printf_decode("trailing\\", b, sizeof b), 9);
    CHECK_EQ_INT(kl_wpa_printf_decode("toolong", b, 3), -1);
}

static void test_parse_status(void)
{
    kl_wpa_status_t st;
    const char *t = "bssid=00:11:22:33:44:55\nfreq=2437\nssid=My \\\"Net\\\"\nid=0\nmode=station\n"
                    "pairwise_cipher=CCMP\nkey_mgmt=WPA2-PSK\nwpa_state=COMPLETED\n"
                    "ip_address=192.168.1.23\naddress=aa:bb:cc:dd:ee:ff\n";
    CHECK_EQ_INT(kl_wpa_parse_status(t, &st), 4);
    CHECK_EQ_STR(st.state, "COMPLETED");
    CHECK_EQ_STR(st.ssid, "My \"Net\"");
    CHECK_EQ_STR(st.ip, "192.168.1.23");
    CHECK_EQ_STR(st.key_mgmt, "WPA2-PSK");
    CHECK_EQ_INT(kl_wpa_parse_status("Failed to connect to non-global ctrl_ifname: wlan0  error: "
                                     "No such file or directory\n",
                                     &st),
                 0);
    CHECK_EQ_STR(st.state, "");
    CHECK_EQ_INT(kl_wpa_parse_status("wpa_state=SCANNING\r\n", &st), 1);
    CHECK_EQ_STR(st.state, "SCANNING");
}

static void test_parse_networks(void)
{
    kl_wpa_saved_t n[4];
    const char *t = "Selected interface 'wlan0'\n"
                    "network id / ssid / bssid / flags\n"
                    "0\tHome\tany\t[CURRENT]\n"
                    "1\tCaf\\xc3\\xa9\tany\t[DISABLED]\n"
                    "2\tTab\\tName\tany\t\n"
                    "x\tbad\tany\n";
    CHECK_EQ_INT(kl_wpa_parse_networks(t, n, 4), 3);
    CHECK_EQ_INT(n[0].id, 0);
    CHECK_EQ_STR(n[0].ssid, "Home");
    CHECK_EQ_INT(n[0].current, 1);
    CHECK_EQ_INT(n[1].disabled, 1);
    CHECK_EQ_STR(n[1].ssid, "Caf\xc3\xa9");
    CHECK_EQ_STR(n[2].ssid, "Tab?Name"); /* control bytes hidden */
    CHECK_EQ_INT(kl_wpa_parse_networks(t, n, 1), 1);
    CHECK_EQ_INT(kl_wpa_parse_networks("", n, 4), 0);
    CHECK_EQ_INT(kl_wpa_parse_networks(NULL, n, 4), 0);
}

static void test_parse_scan(void)
{
    kl_wpa_scan_t r[8];
    const char *t =
        "bssid / frequency / signal level / flags / ssid\n"
        "00:11:22:33:44:55\t2412\t-70\t[WPA2-PSK-CCMP][ESS]\tHome\n"
        "00:11:22:33:44:56\t5180\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n"
        "00:11:22:33:44:57\t2437\t-80\t[ESS]\tFree Cafe\n"
        "00:11:22:33:44:58\t2437\t-60\t[WPA-PSK-TKIP][ESS]\tOld\n"
        "00:11:22:33:44:59\t2437\t-65\t[WEP][ESS]\tAncient\n"
        "00:11:22:33:44:5a\t2437\t-40\t[RSN-SAE-CCMP][ESS]\tNew \\\"3\\\"\n"
        "00:11:22:33:44:5b\t2437\t-45\t[WPA2-EAP-CCMP][ESS]\tCorp\n"
        "00:11:22:33:44:5c\t2437\t-30\t[WPA2-PSK-CCMP][ESS]\t\n"
        "garbage line\n"
        "00:11:22:33:44:5d\t2437\t55\t[ESS]\tQuality\n";
    int n = kl_wpa_parse_scan(t, r, 8);
    CHECK_EQ_INT(n, 7); /* hidden dropped, duplicate Home merged */
    CHECK_EQ_STR(r[0].ssid_text, "New \"3\"");
    CHECK_EQ_STR(r[0].security, "WPA3");
    CHECK_EQ_INT(r[0].ssid_len, 7);
    CHECK(memcmp(r[0].ssid, "New \"3\"", 7) == 0);
    CHECK_EQ_STR(r[1].ssid_text, "Corp");
    CHECK_EQ_STR(r[1].security, "EAP");
    CHECK_EQ_STR(r[2].ssid_text, "Home");
    CHECK_EQ_INT(r[2].dbm, -50);
    CHECK_EQ_STR(r[2].security, "WPA2");
    CHECK_EQ_INT(r[2].secure, 1);
    CHECK_EQ_STR(r[3].ssid_text, "Old");
    CHECK_EQ_STR(r[3].security, "WPA");
    CHECK_EQ_STR(r[4].ssid_text, "Ancient");
    CHECK_EQ_STR(r[4].security, "WEP");
    CHECK_EQ_STR(r[5].ssid_text, "Quality"); /* 55 quality -> -73 dBm */
    CHECK_EQ_INT(r[5].dbm, -73);
    CHECK_EQ_STR(r[6].ssid_text, "Free Cafe");
    CHECK_EQ_INT(r[6].secure, 0);
    CHECK_EQ_STR(r[6].security, "Open");
    for (int i = 1; i < n; i++)
        CHECK(r[i - 1].dbm >= r[i].dbm);
    CHECK_EQ_INT(kl_wpa_parse_scan(t, r, 2), 2);
    CHECK_EQ_INT(kl_wpa_parse_scan(NULL, r, 8), 0);
    CHECK_EQ_INT(kl_normalize_dbm(200), -56);
    CHECK_EQ_INT(kl_normalize_dbm(-60), -60);
}

/* Cross-check against the host's wpa_passphrase(8), when installed. */
static void test_against_wpa_passphrase(void)
{
    if (system("command -v wpa_passphrase >/dev/null 2>&1") != 0) {
        printf("    (wpa_passphrase not installed: skipped)\n");
        return;
    }
    const char *pass = "x\"y\\z 12'$`";
    FILE *f = popen("wpa_passphrase 'Some SSID' 'x\"y\\z 12'\\''$`'", "r");
    char line[256], want[80] = "";
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " psk=%64[0-9a-f]", want) == 1 && strlen(want) == 64)
            break;
    if (f)
        pclose(f);
    char got[65];
    CHECK_EQ_INT(kl_wpa_psk_hex(pass, (const uint8_t *)"Some SSID", 9, got), 0);
    CHECK_EQ_STR(got, want);
}

int main(void)
{
    printf("test_wpa\n");
    RUN(test_sha1);
    RUN(test_hmac);
    RUN(test_pbkdf2);
    RUN(test_wpa_psk);
    RUN(test_psk_kind);
    RUN(test_ssid_format);
    RUN(test_network_block);
    RUN(test_conf_remove);
    RUN(test_import_parse);
    RUN(test_printf_decode);
    RUN(test_parse_status);
    RUN(test_parse_networks);
    RUN(test_parse_scan);
    RUN(test_against_wpa_passphrase);
    return TEST_SUMMARY("test_wpa");
}
