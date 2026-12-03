/*
 * fl_curve.h - perceptual frontlight curve, shared by kindling-powerd
 * (powerd_core.c) and the fallbacks of the launcher (system.c) and the
 * reader (light.c), through the launcher's util.c. Header-only so the
 * powerd package (built from src/kindling-powerd alone) and the UI packages
 * (built from src/) use the same code. Needs -lm (pow).
 *
 * The user-facing 0..100 value is "perceived brightness". The hardware
 * value for pct > 0 is
 *
 *     raw = round(min + (max - min) * (pct / 100) ^ gamma)
 *
 * clamped to [1, max]; 0 % is 0 (off). Defaults: min 1, gamma 3.0,
 * picked from a dark-room test on the PW2 (max 4095): raw 1 is the lowest
 * visible light, raw 2 the lowest readable. 5 % -> 2, 10 % -> 5,
 * 25 % -> 65, 50 % -> 513. KINDLING_FL_MIN and KINDLING_FL_GAMMA override
 * them.
 *
 * At the bottom several percentages share a raw value (1..9 % -> raw 1..4
 * with the defaults): the hardware has no finer steps there.
 *
 * fl_raw_to_pct() is the inverse: for a raw value the curve produces, a
 * percentage that maps to it, the multiple of 5 if there is one (so every
 * value the UIs set, 0, 5, .., 100, round-trips), else the lowest; for any
 * other raw value the percentage whose raw value is nearest (lower on
 * ties). At least 1 for any raw > 0.
 */
#ifndef KINDLING_FL_CURVE_H
#define KINDLING_FL_CURVE_H

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>

#define FL_MIN_DEFAULT 1
#define FL_GAMMA_DEFAULT 3.0
#define FL_GAMMA_LO 0.2
#define FL_GAMMA_HI 5.0

static inline int fl_pct_to_raw(int pct, int max, int min, double gamma)
{
	double v;
	long long raw;

	if (pct < 0)
		pct = 0;
	if (pct > 100)
		pct = 100;
	if (max <= 0)
		return pct;
	if (pct == 0)
		return 0;
	if (min < 1)
		min = 1;
	if (min > max)
		min = max;
	if (gamma < FL_GAMMA_LO || gamma > FL_GAMMA_HI || gamma != gamma)
		gamma = FL_GAMMA_DEFAULT;
	v = min + (double)(max - min) * pow(pct / 100.0, gamma);
	raw = (long long)(v + 0.5);
	if (raw > max)
		raw = max;
	if (raw < 1)
		raw = 1;
	return (int)raw;
}

static inline int fl_raw_to_pct(int raw, int max, int min, double gamma)
{
	int lo = 1, hi = 100, r;

	if (max <= 0)
		return raw < 0 ? 0 : raw > 100 ? 100 : raw;
	if (raw <= 0)
		return 0;
	if (raw > max)
		raw = max;
	/* smallest pct with fl_pct_to_raw(pct) >= raw (the curve is monotonic) */
	while (lo < hi) {
		int mid = (lo + hi) / 2;

		if (fl_pct_to_raw(mid, max, min, gamma) >= raw)
			hi = mid;
		else
			lo = mid + 1;
	}
	r = fl_pct_to_raw(lo, max, min, gamma);
	if (r == raw) {
		/* lo..hi all map to raw: prefer a multiple of 5 */
		int p;

		for (p = lo; p <= 100 &&
		     fl_pct_to_raw(p, max, min, gamma) == raw; p++)
			if (p % 5 == 0)
				return p;
		return lo;
	}
	if (lo > 1 && raw - fl_pct_to_raw(lo - 1, max, min, gamma) <= r - raw)
		lo--;
	return lo;
}

/* KINDLING_FL_MIN: an integer >= 1 (clamped to max when used). 0 / -1. */
static inline int fl_parse_min(const char *s, int *out)
{
	char *end;
	long v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtol(s, &end, 10);
	while (isspace((unsigned char)*end))
		end++;
	if (end == s || *end || errno == ERANGE || v < 1 || v > 1000000)
		return -1;
	*out = (int)v;
	return 0;
}

/* KINDLING_FL_GAMMA: a number in [FL_GAMMA_LO, FL_GAMMA_HI]. 0 / -1. */
static inline int fl_parse_gamma(const char *s, double *out)
{
	char *end;
	double v;

	if (!s || !*s)
		return -1;
	errno = 0;
	v = strtod(s, &end);
	while (isspace((unsigned char)*end))
		end++;
	if (end == s || *end || errno == ERANGE || v != v ||
	    v < FL_GAMMA_LO || v > FL_GAMMA_HI)
		return -1;
	*out = v;
	return 0;
}

/*
 * min and gamma from KINDLING_FL_MIN / KINDLING_FL_GAMMA, defaults for
 * unset or invalid values. Returns a bitmask of the invalid ones (1 = min,
 * 2 = gamma) so the caller can log them.
 */
static inline int fl_curve_from_env(int *min, double *gamma)
{
	const char *m = getenv("KINDLING_FL_MIN");
	const char *g = getenv("KINDLING_FL_GAMMA");
	int bad = 0;

	*min = FL_MIN_DEFAULT;
	*gamma = FL_GAMMA_DEFAULT;
	if (m && *m && fl_parse_min(m, min) < 0) {
		*min = FL_MIN_DEFAULT;
		bad |= 1;
	}
	if (g && *g && fl_parse_gamma(g, gamma) < 0) {
		*gamma = FL_GAMMA_DEFAULT;
		bad |= 2;
	}
	return bad;
}

#endif
