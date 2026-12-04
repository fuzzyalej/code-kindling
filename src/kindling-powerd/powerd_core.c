/*
 * powerd_core.c - pure helpers for kindling-powerd. See powerd_core.h.
 */
#include "powerd_core.h"
#include "fl_curve.h"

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

int pd_pct_to_raw(int pct, int max_brightness, int min, double gamma)
{
	return fl_pct_to_raw(pct, max_brightness, min, gamma);
}

int pd_raw_to_pct(int raw, int max_brightness, int min, double gamma)
{
	return fl_raw_to_pct(raw, max_brightness, min, gamma);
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

int pd_parse_saved_level(const char *buf)
{
	int v;

	if (pd_parse_int(buf, 0, 100, 1, &v) < 0)
		return -1;
	return v;
}

void pd_dark_clear(struct pd_dark *d)
{
	int i;

	d->bl_power = -1;
	for (i = 0; i < PD_LEDS; i++)
		d->led_manual[i] = d->led_bright[i] = -1;
}

int pd_dark_any(const struct pd_dark *d)
{
	int i;

	if (d->bl_power >= 0)
		return 1;
	for (i = 0; i < PD_LEDS; i++)
		if (d->led_manual[i] >= 0)
			return 1;
	return 0;
}

int pd_dark_format(char *buf, size_t len, const struct pd_dark *d)
{
	size_t off = 0;
	int i, n;

	if (!len)
		return -1;
	buf[0] = '\0';
	if (d->bl_power >= 0) {
		n = snprintf(buf, len, "bl_power=%d\n", d->bl_power);
		if (n < 0 || (size_t)n >= len)
			return -1;
		off = (size_t)n;
	}
	for (i = 0; i < PD_LEDS; i++) {
		if (d->led_manual[i] < 0)
			continue;
		n = snprintf(buf + off, len - off, "led%d=%d %d\n", i,
			     d->led_manual[i],
			     d->led_bright[i] < 0 ? 0 : d->led_bright[i]);
		if (n < 0 || (size_t)n >= len - off)
			return -1;
		off += (size_t)n;
	}
	return (int)off;
}

int pd_dark_parse(const char *buf, struct pd_dark *d)
{
	int found = 0;

	pd_dark_clear(d);
	while (buf && *buf) {
		const char *eol = strchr(buf, '\n');
		size_t n = eol ? (size_t)(eol - buf) : strlen(buf);
		char line[64], tail;
		int i, a, b;

		if (n < sizeof(line)) {
			memcpy(line, buf, n);
			line[n] = '\0';
			if (sscanf(line, "bl_power=%d %c", &a, &tail) == 1 &&
			    a >= 0) {
				d->bl_power = a;
				found++;
			} else if (sscanf(line, "led%d=%d %d %c", &i, &a, &b,
					  &tail) == 3 &&
				   i >= 0 && i < PD_LEDS && a >= 0 && b >= 0) {
				d->led_manual[i] = a;
				d->led_bright[i] = b;
				found++;
			}
		}
		buf += n;
		if (*buf == '\n')
			buf++;
	}
	return found;
}
