/*
 * powerd_core.c - pure helpers for kindling-powerd. See powerd_core.h.
 */
#include "powerd_core.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pd_parse_int(const char *buf, int lo, int hi, int clamp, int *out)
{
	char *end;
	long v;

	if (!buf)
		return -1;
	while (isspace((unsigned char)*buf))
		buf++;
	if (!*buf)
		return -1;
	errno = 0;
	v = strtol(buf, &end, 10);
	if (end == buf || errno == ERANGE)
		return -1;
	while (isspace((unsigned char)*end))
		end++;
	if (*end)
		return -1;
	if (v < lo || v > hi) {
		if (!clamp)
			return -1;
		v = v < lo ? lo : hi;
	}
	*out = (int)v;
	return 0;
}

int pd_parse_capacity(const char *buf)
{
	int v;

	if (pd_parse_int(buf, 0, 100, 1, &v) < 0)
		return -1;
	return v;
}

/* Compare a sysfs word, ignoring surrounding whitespace. */
static int word_eq(const char *buf, const char *word)
{
	size_t n = strlen(word);

	if (!buf)
		return 0;
	while (isspace((unsigned char)*buf))
		buf++;
	if (strncmp(buf, word, n) != 0)
		return 0;
	buf += n;
	while (isspace((unsigned char)*buf))
		buf++;
	return *buf == '\0';
}

int pd_parse_charging(const char *buf)
{
	return word_eq(buf, "Charging");
}

int pd_status_is_full(const char *buf)
{
	return word_eq(buf, "Full");
}

int pd_pct_to_raw(int pct, int max_brightness)
{
	long long raw;

	if (pct < 0)
		pct = 0;
	if (pct > 100)
		pct = 100;
	if (max_brightness <= 0)
		return pct;
	raw = ((long long)pct * max_brightness + 50) / 100;
	if (pct > 0 && raw < 1)
		raw = 1;
	return (int)raw;
}

int pd_raw_to_pct(int raw, int max_brightness)
{
	long long pct;

	if (max_brightness <= 0)
		pct = raw;
	else {
		if (raw < 0)
			raw = 0;
		if (raw > max_brightness)
			raw = max_brightness;
		pct = ((long long)raw * 100 + max_brightness / 2) /
		      max_brightness;
		if (raw > 0 && pct < 1)
			pct = 1;
	}
	if (pct < 0)
		pct = 0;
	if (pct > 100)
		pct = 100;
	return (int)pct;
}

int pd_format_status(char *buf, size_t len, const struct pd_status *st)
{
	int n = snprintf(buf, len,
			 "battery=%d\n"
			 "charging=%d\n"
			 "charger_online=%d\n"
			 "frontlight=%d\n"
			 "state=%s\n"
			 "updated=%lld\n",
			 st->battery, st->charging ? 1 : 0,
			 st->charger_online ? 1 : 0, st->frontlight,
			 st->state == PD_SUSPENDING ? "suspending" : "awake",
			 st->updated);
	if (n < 0 || (size_t)n >= len)
		return -1;
	return n;
}

long long pd_idle_remaining(long long now_ms, long long last_activity_ms,
			    long long timeout_ms)
{
	long long deadline;

	if (timeout_ms <= 0)
		return -1;
	deadline = last_activity_ms + timeout_ms;
	return deadline > now_ms ? deadline - now_ms : 0;
}

long long pd_idle_timeout(long long timeout_ms, int charger_online,
			  int idle_when_plugged)
{
	if (timeout_ms <= 0 || (charger_online && !idle_when_plugged))
		return -1;
	return timeout_ms;
}

int pd_min_timeout(long long a, long long b)
{
	long long r;

	if (a < 0 && b < 0)
		return -1;
	if (a < 0)
		r = b;
	else if (b < 0)
		r = a;
	else
		r = a < b ? a : b;
	return r > INT_MAX ? INT_MAX : (int)r;
}

int pd_parse_seconds_ms(const char *s, long long *out_ms)
{
	char *end;
	double v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtod(s, &end);
	if (end == s || errno == ERANGE)
		return -1;
	while (isspace((unsigned char)*end))
		end++;
	if (*end || v < 0 || v > 1e9 || v != v)
		return -1;
	*out_ms = (long long)(v * 1000.0 + 0.5);
	return 0;
}

const char *pd_suspend_blocked(int nosuspend_present)
{
	return nosuspend_present ? "usb drive attached" : NULL;
}
