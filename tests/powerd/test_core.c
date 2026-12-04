/* Host unit tests for kindling-powerd's pure helpers (powerd_core.c). */
#include "powerd_core.h"
#include "fl_curve.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
	} \
} while (0)

#define CHECK_EQ(a, b) do { \
	long long a_ = (a), b_ = (b); \
	checks++; \
	if (a_ != b_) { \
		failures++; \
		fprintf(stderr, "%s:%d: %s == %lld, expected %lld\n", \
			__FILE__, __LINE__, #a, a_, b_); \
	} \
} while (0)

static void test_battery(void)
{
	CHECK_EQ(pd_parse_capacity("57\n"), 57);
	CHECK_EQ(pd_parse_capacity("  100 \n"), 100);
	CHECK_EQ(pd_parse_capacity("0"), 0);
	CHECK_EQ(pd_parse_capacity("105\n"), 100); /* clamped */
	CHECK_EQ(pd_parse_capacity("-3\n"), 0);
	CHECK_EQ(pd_parse_capacity(""), -1);
	CHECK_EQ(pd_parse_capacity("\n"), -1);
	CHECK_EQ(pd_parse_capacity("abc"), -1);
	CHECK_EQ(pd_parse_capacity("5x"), -1);
	CHECK_EQ(pd_parse_capacity(NULL), -1);

	CHECK_EQ(pd_parse_charging("Charging\n"), 1);
	CHECK_EQ(pd_parse_charging("Charging"), 1);
	CHECK_EQ(pd_parse_charging("Discharging\n"), 0);
	CHECK_EQ(pd_parse_charging("Full\n"), 0);
	CHECK_EQ(pd_parse_charging("Not charging\n"), 0);
	CHECK_EQ(pd_parse_charging("Chargingfoo"), 0);
	CHECK_EQ(pd_parse_charging(""), 0);
	CHECK_EQ(pd_status_is_full("Full\n"), 1);
	CHECK_EQ(pd_status_is_full("Charging\n"), 0);
}

static void test_parse_int(void)
{
	int v = -99;

	CHECK_EQ(pd_parse_int("42", 0, 100, 0, &v), 0);
	CHECK_EQ(v, 42);
	CHECK_EQ(pd_parse_int("142", 0, 100, 0, &v), -1);
	CHECK_EQ(pd_parse_int("142", 0, 100, 1, &v), 0);
	CHECK_EQ(v, 100);
	CHECK_EQ(pd_parse_int("99999999999999999999", 0, 100, 1, &v), -1);
}

#define G 3.0 /* default curve: min 1, gamma 3 */

static void test_brightness(void)
{
	int p, prev;

	/* spot values of the perceptual curve at the PW2's max 4095 */
	CHECK_EQ(pd_pct_to_raw(0, 4095, 1, G), 0);
	CHECK_EQ(pd_pct_to_raw(1, 4095, 1, G), 1);
	CHECK_EQ(pd_pct_to_raw(5, 4095, 1, G), 2);
	CHECK_EQ(pd_pct_to_raw(10, 4095, 1, G), 5);
	CHECK_EQ(pd_pct_to_raw(15, 4095, 1, G), 15);
	CHECK_EQ(pd_pct_to_raw(20, 4095, 1, G), 34);
	CHECK_EQ(pd_pct_to_raw(25, 4095, 1, G), 65);
	CHECK_EQ(pd_pct_to_raw(50, 4095, 1, G), 513);
	CHECK_EQ(pd_pct_to_raw(100, 4095, 1, G), 4095);
	CHECK_EQ(pd_pct_to_raw(150, 4095, 1, G), 4095); /* clamped */
	CHECK_EQ(pd_pct_to_raw(-5, 4095, 1, G), 0);
	/* a higher min lifts the bottom, the top stays max */
	CHECK_EQ(pd_pct_to_raw(1, 4095, 40, G), 40);
	CHECK_EQ(pd_pct_to_raw(100, 4095, 40, G), 4095);
	CHECK_EQ(pd_pct_to_raw(1, 4095, 9999, G), 4095); /* min > max */
	CHECK_EQ(pd_pct_to_raw(1, 4095, 0, G), 1);       /* min < 1 */
	/* gamma 1 is linear between min and max; bad gamma = default */
	CHECK_EQ(pd_pct_to_raw(50, 4095, 1, 1.0), 2048);
	CHECK_EQ(pd_pct_to_raw(50, 4095, 1, 99.0), 513);
	/* small max: never rounds a non-zero to off */
	CHECK_EQ(pd_pct_to_raw(1, 24, 1, G), 1);
	CHECK_EQ(pd_pct_to_raw(50, 24, 1, G), 4);
	CHECK_EQ(pd_pct_to_raw(100, 24, 1, G), 24);
	CHECK_EQ(pd_pct_to_raw(37, 0, 1, G), 37);  /* unknown max: identity */

	CHECK_EQ(pd_raw_to_pct(0, 4095, 1, G), 0);
	CHECK_EQ(pd_raw_to_pct(4095, 4095, 1, G), 100);
	CHECK_EQ(pd_raw_to_pct(513, 4095, 1, G), 50);
	CHECK_EQ(pd_raw_to_pct(2048, 4095, 1, G), 79);
	CHECK_EQ(pd_raw_to_pct(1, 4095, 1, G), 1);  /* 1..4 % share raw 1 */
	CHECK_EQ(pd_raw_to_pct(2, 4095, 1, G), 5);  /* 5..7 %: the 5 % grid */
	CHECK_EQ(pd_raw_to_pct(1, 4095, 40, G), 1); /* below min: still on */
	CHECK_EQ(pd_raw_to_pct(9999, 24, 1, G), 100);
	CHECK_EQ(pd_raw_to_pct(55, -1, 1, G), 55);
	CHECK_EQ(pd_raw_to_pct(155, -1, 1, G), 100);

	/*
	 * Monotonic; pct -> raw -> pct round-trips for every UI value (5 %
	 * grid) and for every percentage with a raw value of its own (all but
	 * the bottom few, which share raw 1..3).
	 */
	prev = -1;
	for (p = 0; p <= 100; p++) {
		int r = pd_pct_to_raw(p, 4095, 1, G);
		int shared = p > 0 && (pd_pct_to_raw(p - 1, 4095, 1, G) == r ||
				       (p < 100 &&
					pd_pct_to_raw(p + 1, 4095, 1, G) == r));

		CHECK(r >= prev);
		prev = r;
		if (p % 5 == 0 || !shared)
			CHECK_EQ(pd_raw_to_pct(r, 4095, 1, G), p);
		else
			CHECK_EQ(pd_pct_to_raw(pd_raw_to_pct(r, 4095, 1, G),
					       4095, 1, G), r);
		if (p >= 8)
			CHECK(!shared);
	}
	for (p = 0; p <= 100; p += 5) {
		CHECK_EQ(pd_raw_to_pct(pd_pct_to_raw(p, 4095, 40, G), 4095, 40,
				       G), p);
		CHECK_EQ(pd_raw_to_pct(pd_pct_to_raw(p, 4095, 1, 2.5), 4095, 1,
				       2.5), p);
	}
	/* every raw value maps to a percentage */
	for (p = 1; p <= 4095; p++) {
		int q = pd_raw_to_pct(p, 4095, 1, G);

		CHECK(q >= 1 && q <= 100);
	}
}

static void test_curve_env(void)
{
	int m;
	double g;

	CHECK_EQ(fl_parse_min("12", &m), 0);
	CHECK_EQ(m, 12);
	CHECK(fl_parse_min(" 7\n", &m) == 0 && m == 7);
	CHECK_EQ(fl_parse_min("0", &m), -1);
	CHECK_EQ(fl_parse_min("x", &m), -1);
	CHECK_EQ(fl_parse_min("", &m), -1);
	CHECK_EQ(fl_parse_gamma("2.2", &g), 0);
	CHECK(g > 2.19 && g < 2.21);
	CHECK_EQ(fl_parse_gamma("1", &g), 0);
	CHECK_EQ(fl_parse_gamma("9", &g), -1);
	CHECK_EQ(fl_parse_gamma("0.1", &g), -1);
	CHECK_EQ(fl_parse_gamma("nan", &g), -1);
	CHECK_EQ(fl_parse_gamma("2.5x", &g), -1);

	setenv("KINDLING_FL_MIN", "30", 1);
	setenv("KINDLING_FL_GAMMA", "2", 1);
	CHECK_EQ(fl_curve_from_env(&m, &g), 0);
	CHECK_EQ(m, 30);
	CHECK(g == 2.0);
	setenv("KINDLING_FL_MIN", "-3", 1);
	setenv("KINDLING_FL_GAMMA", "abc", 1);
	CHECK_EQ(fl_curve_from_env(&m, &g), 3);
	CHECK_EQ(m, FL_MIN_DEFAULT);
	CHECK(g == FL_GAMMA_DEFAULT);
	unsetenv("KINDLING_FL_MIN");
	unsetenv("KINDLING_FL_GAMMA");
	CHECK_EQ(fl_curve_from_env(&m, &g), 0);
	CHECK_EQ(m, 1);
	CHECK(g == 3.0);

	CHECK_EQ(pd_parse_saved_level("35\n"), 35);
	CHECK_EQ(pd_parse_saved_level("250"), 100);
	CHECK_EQ(pd_parse_saved_level("junk"), -1);
	CHECK_EQ(pd_parse_saved_level(""), -1);
}

static void test_status_format(void)
{
	struct pd_status st = {
		.battery = 87, .charging = 1, .charger_online = 1,
		.frontlight = 40, .state = PD_AWAKE, .updated = 1795958246LL,
	};
	char buf[256], tiny[16];
	int n;

	n = pd_format_status(buf, sizeof(buf), &st);
	CHECK(n > 0);
	CHECK(strcmp(buf,
		     "battery=87\n"
		     "charging=1\n"
		     "charger_online=1\n"
		     "frontlight=40\n"
		     "state=awake\n"
		     "updated=1795958246\n") == 0);
	CHECK_EQ(n, (long long)strlen(buf));

	st.state = PD_SUSPENDING;
	st.battery = -1;
	st.charging = 5; /* normalised to 1 */
	st.charger_online = 0;
	pd_format_status(buf, sizeof(buf), &st);
	CHECK(strstr(buf, "state=suspending\n") != NULL);
	CHECK(strstr(buf, "battery=-1\n") != NULL);
	CHECK(strstr(buf, "charging=1\n") != NULL);
	CHECK(strstr(buf, "charger_online=0\n") != NULL);

	CHECK_EQ(pd_format_status(tiny, sizeof(tiny), &st), -1);
}

static void test_idle(void)
{
	CHECK_EQ(pd_idle_remaining(1000, 0, 0), -1);       /* disabled */
	CHECK_EQ(pd_idle_remaining(1000, 0, -5), -1);
	CHECK_EQ(pd_idle_remaining(1000, 0, 600000), 599000);
	CHECK_EQ(pd_idle_remaining(600000, 0, 600000), 0);
	CHECK_EQ(pd_idle_remaining(700000, 0, 600000), 0); /* overdue */
	/* Activity postpones the deadline. */
	CHECK_EQ(pd_idle_remaining(700000, 650000, 600000), 550000);

	/* No idle suspend while plugged in, unless KINDLING_IDLE_WHEN_PLUGGED. */
	CHECK_EQ(pd_idle_timeout(600000, 0, 0), 600000);
	CHECK_EQ(pd_idle_timeout(600000, 1, 0), -1);
	CHECK_EQ(pd_idle_timeout(600000, 1, 1), 600000);
	CHECK_EQ(pd_idle_timeout(600000, 0, 1), 600000);
	CHECK_EQ(pd_idle_timeout(0, 0, 0), -1);
	CHECK_EQ(pd_idle_timeout(0, 1, 1), -1);
	CHECK_EQ(pd_idle_remaining(700000, 0, pd_idle_timeout(600000, 1, 0)), -1);

	CHECK_EQ(pd_min_timeout(-1, -1), -1);
	CHECK_EQ(pd_min_timeout(-1, 500), 500);
	CHECK_EQ(pd_min_timeout(300, -1), 300);
	CHECK_EQ(pd_min_timeout(300, 500), 300);
	CHECK_EQ(pd_min_timeout(0, 500), 0);
	CHECK_EQ(pd_min_timeout(1LL << 40, -1), 2147483647);

	long long ms = -1;
	CHECK_EQ(pd_parse_seconds_ms("600", &ms), 0);
	CHECK_EQ(ms, 600000);
	CHECK_EQ(pd_parse_seconds_ms("0.5", &ms), 0);
	CHECK_EQ(ms, 500);
	CHECK_EQ(pd_parse_seconds_ms("0", &ms), 0);
	CHECK_EQ(ms, 0);
	CHECK_EQ(pd_parse_seconds_ms("-1", &ms), -1);
	CHECK_EQ(pd_parse_seconds_ms("ten", &ms), -1);
	CHECK_EQ(pd_parse_seconds_ms("", &ms), -1);
}

/* /run/kindling-nosuspend (USB drive attached) blocks every suspend. */
static void test_suspend_blocked_by_flag(void)
{
	const char *r = pd_suspend_blocked(1);

	CHECK(pd_suspend_blocked(0) == NULL);
	CHECK(r != NULL);
	CHECK(r && strcmp(r, "usb drive attached") == 0);
}

/* State file of the dark sleep (bl_power, LED manual mode + brightness). */
static void test_dark_state(void)
{
	struct pd_dark d, e;
	char buf[128];
	int n;

	pd_dark_clear(&d);
	CHECK_EQ(pd_dark_any(&d), 0);
	CHECK_EQ(pd_dark_format(buf, sizeof(buf), &d), 0);
	CHECK_EQ(buf[0], '\0');

	d.bl_power = 0;
	d.led_manual[0] = 0;
	d.led_bright[0] = 255;
	d.led_manual[1] = 1;
	d.led_bright[1] = 0;
	CHECK_EQ(pd_dark_any(&d), 1);
	n = pd_dark_format(buf, sizeof(buf), &d);
	CHECK(n > 0);
	CHECK(strcmp(buf, "bl_power=0\nled0=0 255\nled1=1 0\n") == 0);
	CHECK_EQ(pd_dark_parse(buf, &e), 3);
	CHECK_EQ(e.bl_power, 0);
	CHECK_EQ(e.led_manual[0], 0);
	CHECK_EQ(e.led_bright[0], 255);
	CHECK_EQ(e.led_manual[1], 1);
	CHECK_EQ(e.led_bright[1], 0);
	CHECK_EQ(pd_dark_format(buf, 8, &d), -1); /* does not fit */

	/* only an LED, no trailing newline, junk lines skipped */
	CHECK_EQ(pd_dark_parse("junk\nled1=0 3\nled7=0 1\nbl_power=x", &e), 1);
	CHECK_EQ(e.bl_power, -1);
	CHECK_EQ(e.led_manual[0], -1);
	CHECK_EQ(e.led_manual[1], 0);
	CHECK_EQ(e.led_bright[1], 3);
	CHECK_EQ(pd_dark_parse("", &e), 0);
	CHECK_EQ(pd_dark_any(&e), 0);
	CHECK_EQ(pd_dark_parse("led0=1 2 3\nbl_power=-1\n", &e), 0);
}

int main(void)
{
	test_battery();
	test_parse_int();
	test_brightness();
	test_curve_env();
	test_status_format();
	test_idle();
	test_suspend_blocked_by_flag();
	test_dark_state();
	if (failures) {
		fprintf(stderr, "test_core: %d/%d checks FAILED\n", failures,
			checks);
		return 1;
	}
	printf("test_core: all %d checks passed\n", checks);
	return 0;
}
