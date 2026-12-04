/*
 * powerd_core.h - pure (I/O-free) helpers for kindling-powerd.
 *
 * Everything in here is deterministic and side-effect free so it can be
 * unit-tested on the build host (tests/powerd/test_core.c).
 */
#ifndef KINDLING_POWERD_CORE_H
#define KINDLING_POWERD_CORE_H

#include <stddef.h>

enum pd_state { PD_AWAKE = 0, PD_SUSPENDING = 1 };

/* Snapshot of everything the status file reports. */
struct pd_status {
	int battery;        /* 0..100, or -1 if unknown */
	int charging;       /* 1 if power_supply status == "Charging" */
	int charger_online; /* 1 if a charger/USB host supplies power */
	int frontlight;     /* desired frontlight level 0..100 */
	enum pd_state state;
	long long updated;  /* wall-clock epoch seconds */
};

/*
 * Parse an integer in [lo, hi] from a sysfs-style buffer ("57\n").
 * Leading/trailing whitespace is accepted; anything else is rejected.
 * Values outside the range are clamped when clamp != 0, rejected otherwise.
 * Returns 0 and stores into *out on success, -1 on failure.
 */
int pd_parse_int(const char *buf, int lo, int hi, int clamp, int *out);

/* Battery capacity ("0".."100"); returns -1 if unparsable. Clamped. */
int pd_parse_capacity(const char *buf);

/*
 * Battery status string from power_supply "status".
 * Returns 1 for "Charging", 0 for anything else ("Discharging", "Full",
 * "Not charging", "Unknown", garbage).
 */
int pd_parse_charging(const char *buf);

/* 1 if the status string is "Full" (used as a charger_online fallback). */
int pd_status_is_full(const char *buf);

/*
 * Frontlight scaling between the user-facing 0..100 % ("perceived
 * brightness") and the raw 0..max_brightness sysfs range, along the curve
 * in fl_curve.h: raw = round(min + (max - min) * (pct/100)^gamma) for
 * pct > 0 (at least min + pct - 1, clamped to [1, max]), 0 for 0 %.
 * pd_raw_to_pct is its inverse (nearest percentage; >= 1 for raw > 0).
 * max_brightness <= 0 is treated as "raw == percent".
 */
int pd_pct_to_raw(int pct, int max_brightness, int min, double gamma);
int pd_raw_to_pct(int raw, int max_brightness, int min, double gamma);

/*
 * Parse the saved frontlight level (the "NN\n" file powerd keeps on
 * storage). Same rules as the control file: whitespace allowed, clamped to
 * 0..100. Returns 0..100, or -1 if unparsable.
 */
int pd_parse_saved_level(const char *buf);

/*
 * Format the status file body into buf (see powerd.c for the format).
 * Returns the number of bytes written (excluding NUL) or -1 if it did not fit.
 */
int pd_format_status(char *buf, size_t len, const struct pd_status *st);

/*
 * Idle timer. Times are monotonic milliseconds.
 * Returns -1 if idle suspend is disabled (timeout_ms <= 0), otherwise the
 * number of ms until the idle deadline (0 if it has already passed).
 */
long long pd_idle_remaining(long long now_ms, long long last_activity_ms,
			    long long timeout_ms);

/*
 * Idle timeout in effect given the charger state: timeout_ms normally, -1
 * (idle suspend off) while a charger / USB host is online, so an idle
 * suspend never kills a USB-network (SSH) session. idle_when_plugged != 0
 * (KINDLING_IDLE_WHEN_PLUGGED=1) keeps idle suspend on while plugged in.
 * The power key is not affected.
 */
long long pd_idle_timeout(long long timeout_ms, int charger_online,
			  int idle_when_plugged);

/*
 * Combine poll timeouts: returns the smallest non-negative of a and b,
 * or -1 if both are negative (= wait forever). Result is clamped to INT_MAX.
 */
int pd_min_timeout(long long a, long long b);

/*
 * Parse a duration in (possibly fractional) seconds, e.g. "600" or "0.5",
 * into milliseconds. Returns 0 on success, -1 on garbage or negative input.
 */
int pd_parse_seconds_ms(const char *s, long long *out_ms);

/*
 * Suspend guard. nosuspend_present: the flag file $KINDLING_NOSUSPEND
 * (default /run/kindling-nosuspend, created by `kindling-usbfiles attach`,
 * removed by `detach`) exists. Returns the reason to log ("usb drive
 * attached") when neither the power key nor the idle timeout may suspend,
 * NULL when suspend may go ahead.
 */
const char *pd_suspend_blocked(int nosuspend_present);

/*
 * Dark sleep: what powerd changed for a suspend besides the frontlight
 * brightness, so the wake (or the next start, after a crash mid-sleep) can
 * put it back. -1 = not touched.
 *   bl_power        backlight bl_power before it was set to 4 (powerdown)
 *   led_manual[i]   max77696-leds.<i>/manual_mode before it was set to 1
 *                   (0 = the charger drives the LED, the boot default)
 *   led_bright[i]   the LED's brightness before it was set to 0
 * Kept in a small state file under /run:
 *     bl_power=N\n  led0=MANUAL BRIGHT\n  led1=MANUAL BRIGHT\n
 * (lines only for what was touched).
 */
#define PD_LEDS 2

struct pd_dark {
	int bl_power;
	int led_manual[PD_LEDS];
	int led_bright[PD_LEDS];
};

/* Everything untouched (-1). */
void pd_dark_clear(struct pd_dark *d);

/* 1 if anything is recorded. */
int pd_dark_any(const struct pd_dark *d);

/*
 * Format d as the state file body. Returns bytes written (excluding NUL)
 * or -1 if it did not fit.
 */
int pd_dark_format(char *buf, size_t len, const struct pd_dark *d);

/*
 * Parse a state file body into d (cleared first). Unknown or malformed
 * lines are skipped. Returns the number of entries recovered.
 */
int pd_dark_parse(const char *buf, struct pd_dark *d);

#endif
