/*
 * netcfg.h — pure logic for Settings > Network and Get Books (no I/O): WiFi
 * password validation, the default route. Host-tested in
 * tests/launcher/test_network.c.
 */
#ifndef KL_NETCFG_H
#define KL_NETCFG_H

/* Why pw can't be a WPA-PSK password, or NULL if it can: a passphrase of 8
 * to 63 printable ASCII characters, or a raw key of 64 hex digits.
 * Usable as a ui_validate_fn message. */
const char *kl_psk_problem(const char *pw);

/* 1 if the /proc/net/route text has a line with Destination 00000000 and
 * RTF_UP in its Flags (any interface: WiFi or Internet over USB), else 0. */
int kl_default_route(const char *proc_net_route_text);

#endif
