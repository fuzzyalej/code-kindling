/* Host tests: the pure Network settings logic (netcfg.c). */
#define _GNU_SOURCE
#include "netcfg.h"
#include "wpa_conf.h"
#include "test-harness.h"

#include <stdio.h>
#include <string.h>

static int is_msg(const char *got, const char *want)
{
    return got && !strcmp(got, want);
}

static void test_psk_problem(void)
{
    char a63[64], a64[65], h64[65];
    memset(a63, 'a', 63);
    a63[63] = '\0';
    memset(a64, 'a', 64);
    a64[64] = '\0';
    a64[0] = 'g'; /* not hex */
    for (int i = 0; i < 64; i++)
        h64[i] = "0123456789abcdef"[i % 16];
    h64[64] = '\0';
    CHECK(is_msg(kl_psk_problem("1234567"), "8 to 63 characters"));
    CHECK(kl_psk_problem("12345678") == NULL);
    CHECK(kl_psk_problem(a63) == NULL);
    CHECK(is_msg(kl_psk_problem(a64), "8 to 63 characters"));
    memset(a64, 'a', 64); /* 64 x 'a' is hex: a raw PSK */
    CHECK(kl_psk_problem(a64) == NULL);
    CHECK(kl_psk_problem(h64) == NULL);
    CHECK(is_msg(kl_psk_problem(""), "8 to 63 characters"));
    CHECK(kl_psk_problem(NULL) != NULL);
    CHECK(kl_psk_problem("pass word with spaces") == NULL);
    CHECK(kl_psk_problem("caf\xc3\xa9 1234") != NULL); /* WPA passphrases are ASCII */
    CHECK(kl_psk_problem("tab\there12") != NULL);
}

/* WPA2/WPA3 transition networks take a WPA-PSK password; SAE-only don't. */
static void test_scan_transition_is_wpa2(void)
{
    kl_wpa_scan_t r[4];
    const char *text = "bssid / frequency / signal level / flags / ssid\n"
                       "00:11:22:33:44:01\t2437\t-40\t[WPA2-PSK+SAE-CCMP][ESS]\tMixed\n"
                       "00:11:22:33:44:02\t2437\t-50\t[RSN-SAE-CCMP][ESS]\tSaeOnly\n";
    CHECK_EQ_INT(kl_wpa_parse_scan(text, r, 4), 2);
    CHECK(!strcmp(r[0].security, "WPA2"));
    CHECK(!strcmp(r[1].security, "WPA3"));
}

int main(void)
{
    printf("test_network\n");
    RUN(test_psk_problem);
    RUN(test_scan_transition_is_wpa2);
    return TEST_SUMMARY("test_network");
}
