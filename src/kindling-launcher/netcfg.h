/*
 * netcfg.h — pure logic for Settings > Network (no I/O): WiFi password
 * validation. Host-tested in tests/launcher/test_network.c.
 */
#ifndef KL_NETCFG_H
#define KL_NETCFG_H

/* Why pw can't be a WPA-PSK password, or NULL if it can: a passphrase of 8
 * to 63 printable ASCII characters, or a raw key of 64 hex digits.
 * Usable as a ui_validate_fn message. */
const char *kl_psk_problem(const char *pw);

#endif
