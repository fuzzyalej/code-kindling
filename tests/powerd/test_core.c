/* Host unit tests for kindling-powerd's pure helpers (powerd_core.c). */
#include "powerd_core.h"

#include <stdio.h>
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

static void test_brightness(void)
{
	CHECK_EQ(pd_pct_to_raw(0, 4095), 0);
	CHECK_EQ(pd_pct_to_raw(100, 4095), 4095);
	CHECK_EQ(pd_pct_to_raw(50, 4095), 2048);
	CHECK_EQ(pd_pct_to_raw(50, 200), 100);
	CHECK_EQ(pd_pct_to_raw(1, 24), 1);   /* never rounds a non-zero to off */
	CHECK_EQ(pd_pct_to_raw(50, 24), 12);
	CHECK_EQ(pd_pct_to_raw(150, 24), 24); /* clamped */
	CHECK_EQ(pd_pct_to_raw(-5, 24), 0);
	CHECK_EQ(pd_pct_to_raw(37, 0), 37);  /* unknown max: identity */

	CHECK_EQ(pd_raw_to_pct(0, 4095), 0);
	CHECK_EQ(pd_raw_to_pct(4095, 4095), 100);
	CHECK_EQ(pd_raw_to_pct(2048, 4095), 50);
	CHECK_EQ(pd_raw_to_pct(1, 4095), 1);
	CHECK_EQ(pd_raw_to_pct(9999, 24), 100);
	CHECK_EQ(pd_raw_to_pct(55, -1), 55);

	/* Round trip for every percentage with a typical max. */
	for (int p = 0; p <= 100; p++) {
		CHECK_EQ(pd_raw_to_pct(pd_pct_to_raw(p, 4095), 4095), p);
		CHECK_EQ(pd_raw_to_pct(pd_pct_to_raw(p, 200), 200), p);
	}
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

int main(void)
{
	test_battery();
	test_parse_int();
	test_brightness();
	test_status_format();
	test_idle();
	test_suspend_blocked_by_flag();
	if (failures) {
		fprintf(stderr, "test_core: %d/%d checks FAILED\n", failures,
			checks);
		return 1;
	}
	printf("test_core: all %d checks passed\n", checks);
	return 0;
}
