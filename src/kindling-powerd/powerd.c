/*
 * kindling-powerd - power management daemon for Code Kindling
 *                   (Kindle Paperwhite 2, stock 3.0.35-lab126 kernel,
 *                    Maxim MAX77696 PMIC).
 *
 * Responsibilities
 * ----------------
 *   - Battery / charger monitoring  -> status file (for the launcher)
 *   - Frontlight control            <- control file (written by settings)
 *   - Suspend-to-RAM on power key release or idle timeout, and resume handling
 *   - Dark sleep: while suspended the frontlight is raw 0 with the backlight
 *     powered down (bl_power 4) and the indicator LED is off (max77696-leds
 *     manual_mode 1, brightness 0); the wake puts all of it back (saved
 *     frontlight level, old bl_power, LED mode + brightness). The old values
 *     are kept in $KINDLING_DARK_STATE meanwhile, so a powerd that dies
 *     asleep is undone by the next start. The saved level is not touched.
 *
 * ===========================================================================
 * Status file  ($KINDLING_STATUS, default /tmp/kindling-status)
 * ===========================================================================
 * Rewritten atomically (write "<path>.tmp", then rename()) so readers never
 * see a torn file. One key=value pair per line, '\n'-terminated, fixed order:
 *
 *     battery=NN            battery capacity 0..100, or -1 if unreadable
 *     charging=0|1          1 iff power_supply status reads "Charging"
 *     charger_online=0|1    max77696-charger/online (fallback: charging or
 *                           status "Full" if that file does not exist)
 *     frontlight=NN         desired/remembered frontlight level, 0..100 %
 *     state=awake|suspending
 *     updated=<epoch>       wall-clock time of this write (seconds)
 *
 * Readers must ignore unknown keys (new keys may be appended later).
 * Updated every KINDLING_POLL_INTERVAL seconds, and immediately on frontlight
 * changes and state transitions.
 *
 * ===========================================================================
 * Frontlight control file  ($KINDLING_FRONTLIGHT, default /tmp/kindling-frontlight)
 * ===========================================================================
 * Written by the settings UI: a single integer 0..100 (percent), optional
 * surrounding whitespace. Out-of-range values are clamped, garbage ignored.
 * Watched with inotify on its directory (falls back to re-reading every
 * second if inotify is unavailable). Writers should write a temp file and
 * rename() it over, or just `echo 50 > file`; both are picked up.
 * The percentage is "perceived brightness": it is mapped to
 * 0..max_brightness of the backlight class device along a gamma curve
 * (fl_curve.h; KINDLING_FL_MIN, KINDLING_FL_GAMMA). Every level read from
 * the control file is also saved to $KINDLING_FL_SAVE when it changed. At
 * startup without a control file the saved level is restored; without
 * either, the current hardware brightness is adopted as the remembered level.
 *
 * ===========================================================================
 * Events FIFO  ($KINDLING_EVENTS, default /run/kindling-events)
 * ===========================================================================
 * Created with mkfifo(0666) if missing. powerd writes one line per event,
 * opening the FIFO O_WRONLY|O_NONBLOCK for each event; if nobody is reading
 * (ENXIO) the event is dropped. Lines:
 *
 *     suspend\n   about to suspend (informational, no acknowledgement);
 *                 /sys/power/state is written KINDLING_SUSPEND_DELAY_MS
 *                 later so the UI's sleep screen refresh can finish.
 *     wake\n      resumed (or a suspend attempt returned); the launcher
 *                 should do a full e-ink refresh.
 *
 * Readers should ignore unknown lines, and either open the FIFO O_RDWR or
 * re-open it after EOF (each event is a separate open/close by powerd).
 *
 * ===========================================================================
 * Activity file  ($KINDLING_ACTIVITY, default /run/kindling-activity)
 * ===========================================================================
 * Idle timer is reset by (a) any event from any opened input device (touch
 * screen, keys) and (b) any change of this file's mtime (or its appearance /
 * disappearance). The launcher simply `touch`es it (utimensat) whenever the
 * user interacts in a way powerd cannot see (e.g. long-running "keep awake"
 * tasks can touch it periodically). Contents are ignored.
 *
 * ===========================================================================
 * Environment
 * ===========================================================================
 *   KINDLING_SYSROOT        prefix for /sys paths (default "")
 *   KINDLING_STATUS         status file          (/tmp/kindling-status)
 *   KINDLING_FRONTLIGHT     frontlight control   (/tmp/kindling-frontlight)
 *   KINDLING_FL_SAVE        saved frontlight level, restored at startup
 *                           (default $KINDLING_STORAGE/kindling/frontlight,
 *                           storage /mnt/storage; empty = don't save)
 *   KINDLING_FL_MIN         lowest raw brightness for 1 % (1)
 *   KINDLING_FL_GAMMA       curve exponent, 0.2..5 (3)
 *   KINDLING_DARK_STATE     what the dark sleep changed, while suspended
 *                           (/run/kindling-powerd-dark; empty = don't keep)
 *   KINDLING_EVENTS         events FIFO          (/run/kindling-events)
 *   KINDLING_ACTIVITY       activity file        (/run/kindling-activity)
 *   KINDLING_IDLE_TIMEOUT   idle suspend seconds (600; 0 disables; fractional ok)
 *   KINDLING_IDLE_WHEN_PLUGGED  1 = idle-suspend even while charger_online=1
 *                           (default 0: no idle suspend while plugged in, so
 *                           USB networking / SSH stays up; power key still
 *                           suspends)
 *   KINDLING_NOSUSPEND      suspend guard flag   (/run/kindling-nosuspend):
 *                           while it exists neither the power key nor the
 *                           idle timeout suspends (the USB drive is
 *                           attached; a suspend makes the computer lose it)
 *   KINDLING_POLL_INTERVAL  battery refresh secs (60; fractional ok)
 *   KINDLING_SUSPEND_STATE  string written to /sys/power/state ("mem")
 *   KINDLING_SUSPEND_DELAY_MS  settle time between the "suspend" event and
 *                           the /sys/power/state write, so the UI's sleep
 *                           screen refresh finishes first (1000; 0..5000)
 *   KINDLING_INPUT_DIR      input device dir     (/dev/input)
 *   KINDLING_POWER_DEV      explicit power-key event device; opened in
 *                           addition to the scan, without capability checks
 *                           (may be a FIFO carrying struct input_event, used
 *                           by the host tests)
 *
 * Signals: SIGTERM/SIGINT restore the frontlight and exit 0. SIGHUP rescans
 * input devices. Logs go to stderr; -v enables verbose logging.
 */
#define _GNU_SOURCE
#include "powerd_core.h"
#include "fl_curve.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_INPUTS 16
#define POWER_DEBOUNCE_MS 2000
/* Released after a longer hold: not a "sleep" tap (long hold = reboot). */
#define POWER_LONG_HOLD_MS 3000
/* Max wait for the key to come up before writing /sys/power/state. */
#define POWER_UP_WAIT_MS 3000
#define SUSPEND_DELAY_DEFAULT_MS 1000
#define SUSPEND_DELAY_MAX_MS 5000
#define FALLBACK_REREAD_MS 1000
/* Fuel-gauge values can be stale right after resume: re-read soon. */
#define RESUME_REFRESH_MS(poll) ((poll) < 5000 ? (poll) : 5000)

#define BATTERY_DIR "/sys/class/power_supply/max77696-battery"
#define CHARGER_DIR "/sys/class/power_supply/max77696-charger"
/* Lab126 "wario" platform driver (PW2) - fallback only. */
#define WARIO_CAPACITY "/sys/devices/system/wario_battery/wario_battery0/battery_capacity"
#define BL_PLATFORM \
	"/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-bl.0/backlight/max77696-bl"
#define BL_CLASS "/sys/class/backlight/max77696-bl"
#define FL_MISC "/sys/devices/virtual/misc/frontlight"
/* FB_BLANK_POWERDOWN: bl_power value that switches the backlight off. */
#define BL_POWER_OFF 4
/*
 * Indicator LED (amber charge / green full): two MAX77696 LED cells. With
 * manual_mode 0 (boot default) the charger drives them; manual_mode 1
 * hands them to the brightness attribute.
 */
#define LED_DEV "/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.%d"
#define LED_CLASSDEV "leds/max77696-leds.%d"

/* ------------------------------------------------------------------------ */

struct input_dev {
	int fd;
	int is_power; /* reports KEY_POWER */
	char path[PATH_MAX];
};

struct config {
	char sysroot[PATH_MAX];
	char status[PATH_MAX];
	char frontlight_ctl[PATH_MAX];
	char events[PATH_MAX];
	char activity[PATH_MAX];
	char nosuspend[PATH_MAX];
	char input_dir[PATH_MAX];
	char power_dev[PATH_MAX];
	char fl_save[PATH_MAX];
	char dark_state[PATH_MAX];
	char suspend_state[32];
	int fl_min;
	double fl_gamma;
	long long idle_ms;
	long long poll_ms;
	long long suspend_delay_ms;
	int idle_when_plugged;
};

static struct config cfg;
static int verbose;

static struct input_dev inputs[MAX_INPUTS];
static int n_inputs;

static struct pd_status st = { .battery = -1 };
static int fl_known;            /* st.frontlight holds a real value */
static int fl_applied = -1;     /* last percentage written to sysfs */
static int fl_saved = -1;       /* level in cfg.fl_save (-1 none/unknown) */
static struct pd_dark dark;     /* what dark_enter() changed, to undo */
static int inotify_fd = -1;
static char fl_ctl_name[NAME_MAX + 1];
static int sig_fd = -1;

static long long last_activity_ms;
static long long power_ignore_until_ms;
/*
 * Power key pressed (outside the debounce window) and not yet released.
 * The suspend starts on the release: the PMIC's onkey-release interrupt is
 * a wake source, so a release landing inside the kernel's suspend would
 * abort it or wake the device straight away.
 */
static int power_armed;
static long long power_down_ms;
static struct timespec activity_mtime;
static int activity_exists;

/* ------------------------------------------------------------------------ */

static void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logmsg(const char *fmt, ...)
{
	va_list ap;

	fputs("kindling-powerd: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/*
 * snprintf wrapper: always NUL-terminates, logs and returns -1 on
 * truncation (paths come from the environment and may be arbitrarily long).
 */
static int fmt(char *dst, size_t len, const char *f, ...)
	__attribute__((format(printf, 3, 4)));
static int fmt(char *dst, size_t len, const char *f, ...)
{
	va_list ap;
	int n;

	va_start(ap, f);
	n = vsnprintf(dst, len, f, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= len) {
		logmsg("string too long, truncated: %s", dst);
		return -1;
	}
	return n;
}

#define vlog(...) do { if (verbose) logmsg(__VA_ARGS__); } while (0)

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void env_str(char *dst, size_t len, const char *name, const char *def)
{
	const char *v = getenv(name);

	fmt(dst, len, "%s", v ? v : def);
}

static void env_secs(long long *dst, const char *name, long long def_ms)
{
	const char *v = getenv(name);

	*dst = def_ms;
	if (v && pd_parse_seconds_ms(v, dst) < 0) {
		logmsg("ignoring invalid %s=%s", name, v);
		*dst = def_ms;
	}
}

/* Build "$SYSROOT<path>" (+ optional "/<leaf>"). */
static void sys_path(char *dst, size_t len, const char *path, const char *leaf)
{
	if (leaf)
		fmt(dst, len, "%s%s/%s", cfg.sysroot, path, leaf);
	else
		fmt(dst, len, "%s%s", cfg.sysroot, path);
}

/* Read a small file into buf (NUL-terminated). Returns bytes or -1. */
static int read_file(const char *path, char *buf, size_t len)
{
	int fd, n;

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	do {
		n = (int)read(fd, buf, len - 1);
	} while (n < 0 && errno == EINTR);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return n;
}

/*
 * Write a string to an existing file (sysfs-style, no create). O_TRUNC
 * mirrors `echo val > file`; it is harmless on sysfs and keeps regular-file
 * stand-ins (host tests) clean.
 */
static int write_file(const char *path, const char *s)
{
	size_t len = strlen(s);
	ssize_t n;
	int fd, err;

	fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0)
		return -1;
	do {
		n = write(fd, s, len);
	} while (n < 0 && errno == EINTR);
	err = errno;
	close(fd);
	errno = err;
	return n == (ssize_t)len ? 0 : -1;
}

static int read_int_file(const char *path, int *out)
{
	char buf[64];

	if (read_file(path, buf, sizeof(buf)) < 0)
		return -1;
	return pd_parse_int(buf, INT_MIN, INT_MAX, 0, out);
}

/* ------------------------------------------------------------------------ */
/* Battery                                                                   */

static void refresh_battery(void)
{
	char path[PATH_MAX], buf[64];
	int status_ok, v;

	sys_path(path, sizeof(path), BATTERY_DIR, "capacity");
	st.battery = -1;
	if (read_file(path, buf, sizeof(buf)) >= 0)
		st.battery = pd_parse_capacity(buf);
	if (st.battery < 0) {
		sys_path(path, sizeof(path), WARIO_CAPACITY, NULL);
		if (read_file(path, buf, sizeof(buf)) >= 0)
			st.battery = pd_parse_capacity(buf);
	}

	sys_path(path, sizeof(path), BATTERY_DIR, "status");
	status_ok = read_file(path, buf, sizeof(buf)) >= 0;
	st.charging = status_ok && pd_parse_charging(buf);

	sys_path(path, sizeof(path), CHARGER_DIR, "online");
	if (read_int_file(path, &v) == 0)
		st.charger_online = v != 0;
	else
		st.charger_online = st.charging ||
				    (status_ok && pd_status_is_full(buf));
	vlog("battery=%d charging=%d charger_online=%d", st.battery,
	     st.charging, st.charger_online);
}

/* ------------------------------------------------------------------------ */
/* Status file                                                               */

static void write_status(void)
{
	char buf[256], tmp[PATH_MAX + 8];
	int n, fd;
	ssize_t w;

	st.updated = (long long)time(NULL);
	n = pd_format_status(buf, sizeof(buf), &st);
	if (n < 0)
		return;
	fmt(tmp, sizeof(tmp), "%s.tmp", cfg.status);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		logmsg("cannot create %s: %s", tmp, strerror(errno));
		return;
	}
	do {
		w = write(fd, buf, (size_t)n);
	} while (w < 0 && errno == EINTR);
	if (w != n) {
		logmsg("short write to %s", tmp);
		close(fd);
		unlink(tmp);
		return;
	}
	close(fd);
	if (rename(tmp, cfg.status) < 0) {
		logmsg("rename %s: %s", cfg.status, strerror(errno));
		unlink(tmp);
	}
}

/* ------------------------------------------------------------------------ */
/* Frontlight                                                                */

/*
 * Locate the hardware brightness file. Fills path and *max (max_brightness,
 * or -1 if unknown => raw value written is the percentage). Returns 0/-1.
 */
static int fl_locate(char *path, size_t len, int *max)
{
	static const char *const bl_dirs[] = { BL_PLATFORM, BL_CLASS };
	char p[PATH_MAX];
	struct stat sb;
	size_t i;

	for (i = 0; i < sizeof(bl_dirs) / sizeof(bl_dirs[0]); i++) {
		sys_path(p, sizeof(p), bl_dirs[i], "brightness");
		if (access(p, F_OK) != 0)
			continue;
		fmt(path, len, "%s", p);
		sys_path(p, sizeof(p), bl_dirs[i], "max_brightness");
		if (read_int_file(p, max) < 0 || *max <= 0)
			*max = -1;
		return 0;
	}
	/*
	 * Fallback: the "frontlight" misc device. Its sysfs layout/format is
	 * unverified (see README): if it is a directory use a "brightness"
	 * attribute inside it, else write to the node itself; value = percent.
	 */
	sys_path(p, sizeof(p), FL_MISC, NULL);
	if (stat(p, &sb) == 0) {
		if (S_ISDIR(sb.st_mode)) {
			sys_path(p, sizeof(p), FL_MISC, "brightness");
			if (access(p, F_OK) != 0)
				return -1;
		}
		fmt(path, len, "%s", p);
		*max = -1;
		return 0;
	}
	return -1;
}

/* Write a percentage to the hardware. Returns 0 on success. */
static int fl_set_hw(int pct)
{
	char path[PATH_MAX], val[16];
	int max, raw;

	if (fl_locate(path, sizeof(path), &max) < 0) {
		vlog("no frontlight device found");
		return -1;
	}
	raw = pd_pct_to_raw(pct, max, cfg.fl_min, cfg.fl_gamma);
	fmt(val, sizeof(val), "%d\n", raw);
	if (write_file(path, val) < 0) {
		logmsg("frontlight write %s: %s", path, strerror(errno));
		return -1;
	}
	vlog("frontlight %d%% -> raw %d (%s)", pct, raw, path);
	return 0;
}

static int fl_get_hw(void)
{
	char path[PATH_MAX];
	int max, raw;

	if (fl_locate(path, sizeof(path), &max) < 0)
		return -1;
	if (read_int_file(path, &raw) < 0)
		return -1;
	return pd_raw_to_pct(raw, max, cfg.fl_min, cfg.fl_gamma);
}

/* The saved level from cfg.fl_save, or -1 (off, missing, garbage). */
static int fl_load_saved(void)
{
	char buf[64];

	if (!cfg.fl_save[0] || read_file(cfg.fl_save, buf, sizeof(buf)) < 0)
		return -1;
	return pd_parse_saved_level(buf);
}

/*
 * Remember pct across reboots: "<pct>\n" to cfg.fl_save via
 * "<path>.tmp" + fsync + rename, only when it differs from what is there.
 * Called on user changes only, so the flash sees one small write per tap.
 */
static void fl_save_level(int pct)
{
	char tmp[PATH_MAX + 8], val[16];
	int fd, n, ok;

	if (!cfg.fl_save[0] || pct == fl_saved)
		return;
	n = fmt(val, sizeof(val), "%d\n", pct);
	if (n < 0 || fmt(tmp, sizeof(tmp), "%s.tmp", cfg.fl_save) < 0)
		return;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		logmsg("cannot save frontlight level to %s: %s", tmp,
		       strerror(errno));
		return;
	}
	do {
		ok = (int)write(fd, val, (size_t)n);
	} while (ok < 0 && errno == EINTR);
	ok = ok == n && fsync(fd) == 0;
	close(fd);
	if (!ok || rename(tmp, cfg.fl_save) < 0) {
		logmsg("cannot save frontlight level to %s: %s", cfg.fl_save,
		       strerror(errno));
		unlink(tmp);
		return;
	}
	fl_saved = pct;
	vlog("frontlight level %d%% saved to %s", pct, cfg.fl_save);
}

/* Re-read the control file; apply if the requested level changed. */
static void fl_check_control(int force)
{
	char buf[64];
	int pct;

	if (read_file(cfg.frontlight_ctl, buf, sizeof(buf)) < 0)
		return;
	if (pd_parse_int(buf, 0, 100, 1, &pct) < 0) {
		vlog("ignoring invalid frontlight value in %s",
		     cfg.frontlight_ctl);
		return;
	}
	if (!force && pct == fl_applied)
		return;
	st.frontlight = pct;
	fl_known = 1;
	if (fl_set_hw(pct) == 0)
		fl_applied = pct;
	fl_save_level(pct);
	if (st.state == PD_AWAKE)
		write_status();
}

static void fl_init(void)
{
	char dir[PATH_MAX];
	const char *slash;

	/*
	 * Level at startup: the control file (powerd restarted, /tmp kept),
	 * else the saved level (reboot), else whatever the hardware has.
	 */
	fl_saved = fl_load_saved();
	if (access(cfg.frontlight_ctl, F_OK) == 0) {
		fl_check_control(1);
	} else if (fl_saved >= 0) {
		logmsg("frontlight: restoring saved level %d%%", fl_saved);
		st.frontlight = fl_saved;
		fl_known = 1;
		if (fl_set_hw(fl_saved) == 0)
			fl_applied = fl_saved;
	} else {
		int pct = fl_get_hw();

		if (pct >= 0) {
			st.frontlight = pct;
			fl_applied = pct;
			fl_known = 1;
		}
	}

	slash = strrchr(cfg.frontlight_ctl, '/');
	if (slash) {
		size_t dl = (size_t)(slash - cfg.frontlight_ctl);

		fmt(dir, sizeof(dir), "%.*s", (int)(dl ? dl : 1),
			 cfg.frontlight_ctl);
		fmt(fl_ctl_name, sizeof(fl_ctl_name), "%s", slash + 1);
	} else {
		fmt(dir, sizeof(dir), ".");
		fmt(fl_ctl_name, sizeof(fl_ctl_name), "%s",
			 cfg.frontlight_ctl);
	}
	inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (inotify_fd < 0) {
		logmsg("inotify unavailable (%s), polling frontlight control",
		       strerror(errno));
		return;
	}
	if (inotify_add_watch(inotify_fd, dir,
			      IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE) < 0) {
		logmsg("cannot watch %s (%s), polling frontlight control", dir,
		       strerror(errno));
		close(inotify_fd);
		inotify_fd = -1;
	}
}

/* ------------------------------------------------------------------------ */
/* Dark sleep: backlight powered down, indicator LED off                     */

/* The backlight class dir that has bl_power, or -1. */
static int bl_power_path(char *path, size_t len)
{
	static const char *const bl_dirs[] = { BL_PLATFORM, BL_CLASS };
	size_t i;

	for (i = 0; i < sizeof(bl_dirs) / sizeof(bl_dirs[0]); i++) {
		sys_path(path, len, bl_dirs[i], "bl_power");
		if (access(path, F_OK) == 0)
			return 0;
	}
	return -1;
}

/* manual_mode and brightness files of LED cell i; -1 if it is missing. */
static int led_paths(int i, char *manual, char *bright, size_t len)
{
	char dev[PATH_MAX], leaf[64];

	fmt(dev, sizeof(dev), LED_DEV, i);
	sys_path(manual, len, dev, "manual_mode");
	fmt(leaf, sizeof(leaf), LED_CLASSDEV "/brightness", i);
	sys_path(bright, len, dev, leaf);
	return access(manual, F_OK) == 0 && access(bright, F_OK) == 0 ? 0 : -1;
}

static void write_int(const char *path, int v)
{
	char val[16];

	fmt(val, sizeof(val), "%d\n", v);
	if (write_file(path, val) < 0)
		logmsg("write %s: %s", path, strerror(errno));
}

/* Record what dark_enter() changed in cfg.dark_state (or remove it). */
static void dark_store(void)
{
	char buf[128];

	if (!cfg.dark_state[0])
		return;
	if (!pd_dark_any(&dark)) {
		unlink(cfg.dark_state);
		return;
	}
	if (pd_dark_format(buf, sizeof(buf), &dark) < 0)
		return;
	{
		int fd = open(cfg.dark_state,
			      O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

		if (fd < 0) {
			vlog("cannot write %s: %s", cfg.dark_state,
			     strerror(errno));
			return;
		}
		if (write(fd, buf, strlen(buf)) < 0)
			vlog("write %s: %s", cfg.dark_state, strerror(errno));
		close(fd);
	}
}

/*
 * Before a suspend: power the backlight down (bl_power, on top of the raw
 * 0 brightness) and take the indicator LED off the charger and switch it
 * off. Old values go to `dark` and cfg.dark_state first.
 */
static void dark_enter(void)
{
	char manual[PATH_MAX], bright[PATH_MAX];
	int i, v;

	pd_dark_clear(&dark);
	if (bl_power_path(manual, sizeof(manual)) == 0 &&
	    read_int_file(manual, &v) == 0 && v != BL_POWER_OFF)
		dark.bl_power = v < 0 ? 0 : v;
	for (i = 0; i < PD_LEDS; i++) {
		if (led_paths(i, manual, bright, sizeof(manual)) < 0)
			continue;
		/* Unreadable: assume the boot default (charger-driven). */
		if (read_int_file(manual, &v) < 0 || v < 0)
			v = 0;
		dark.led_manual[i] = v ? 1 : 0;
		if (read_int_file(bright, &v) < 0 || v < 0)
			v = 0;
		dark.led_bright[i] = v;
	}
	dark_store();

	if (dark.bl_power >= 0 && bl_power_path(manual, sizeof(manual)) == 0)
		write_int(manual, BL_POWER_OFF);
	for (i = 0; i < PD_LEDS; i++) {
		if (dark.led_manual[i] < 0 ||
		    led_paths(i, manual, bright, sizeof(manual)) < 0)
			continue;
		write_int(manual, 1);
		write_int(bright, 0);
	}
	vlog("dark: bl_power %d -> %d, led0 manual %d bright %d, led1 manual %d bright %d -> off",
	     dark.bl_power, BL_POWER_OFF, dark.led_manual[0],
	     dark.led_bright[0], dark.led_manual[1], dark.led_bright[1]);
}

/*
 * Undo dark_enter(): the LED gets its brightness back while still manual,
 * then its old mode (0 = the charger drives it again); bl_power goes back
 * before the caller restores the frontlight brightness.
 */
static void dark_leave(void)
{
	char manual[PATH_MAX], bright[PATH_MAX];
	int i;

	for (i = 0; i < PD_LEDS; i++) {
		if (dark.led_manual[i] < 0 ||
		    led_paths(i, manual, bright, sizeof(manual)) < 0)
			continue;
		write_int(bright, dark.led_bright[i] < 0 ? 0 : dark.led_bright[i]);
		write_int(manual, dark.led_manual[i]);
	}
	if (dark.bl_power >= 0 && bl_power_path(manual, sizeof(manual)) == 0)
		write_int(manual, dark.bl_power);
	pd_dark_clear(&dark);
	dark_store();
}

/* At startup: a previous powerd died asleep or mid-suspend; undo its dark. */
static void dark_recover(void)
{
	char buf[256];

	pd_dark_clear(&dark);
	if (!cfg.dark_state[0] ||
	    read_file(cfg.dark_state, buf, sizeof(buf)) < 0)
		return;
	if (pd_dark_parse(buf, &dark) > 0)
		logmsg("restoring backlight power / LED left dark by a previous run");
	dark_leave();
}

static void handle_inotify(void)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t n;
	int hit = 0;

	for (;;) {
		char *p;

		n = read(inotify_fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (p = buf; p < buf + n;) {
			struct inotify_event *ev = (struct inotify_event *)p;

			if (ev->len && strcmp(ev->name, fl_ctl_name) == 0)
				hit = 1;
			if (ev->mask & IN_Q_OVERFLOW)
				hit = 1;
			p += sizeof(*ev) + ev->len;
		}
	}
	if (hit)
		fl_check_control(0);
}

/* ------------------------------------------------------------------------ */
/* Input devices                                                             */

#define BITS_PER_LONG_ (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG_ - 1) / BITS_PER_LONG_)
#define TEST_BIT(b, arr) (((arr)[(b) / BITS_PER_LONG_] >> ((b) % BITS_PER_LONG_)) & 1UL)

static void close_inputs(void)
{
	int i;

	for (i = 0; i < n_inputs; i++)
		close(inputs[i].fd);
	n_inputs = 0;
}

static void add_input(int fd, int is_power, const char *path)
{
	if (n_inputs >= MAX_INPUTS) {
		close(fd);
		return;
	}
	inputs[n_inputs].fd = fd;
	inputs[n_inputs].is_power = is_power;
	fmt(inputs[n_inputs].path, sizeof(inputs[n_inputs].path), "%s",
		 path);
	n_inputs++;
	logmsg("input %s%s", path, is_power ? " (power key)" : "");
}

static void scan_inputs(void)
{
	DIR *d;
	struct dirent *de;
	char path[PATH_MAX];
	struct stat sb;

	close_inputs();

	if (cfg.power_dev[0]) {
		int fd, flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC;

		/* FIFO stand-in: O_RDWR so we never see EOF/POLLHUP. */
		if (stat(cfg.power_dev, &sb) == 0 && S_ISFIFO(sb.st_mode))
			flags = O_RDWR | O_NONBLOCK | O_CLOEXEC;
		fd = open(cfg.power_dev, flags);
		if (fd < 0)
			logmsg("cannot open %s: %s", cfg.power_dev,
			       strerror(errno));
		else
			add_input(fd, 1, cfg.power_dev);
	}

	d = opendir(cfg.input_dir);
	if (!d) {
		vlog("cannot open %s: %s", cfg.input_dir, strerror(errno));
		return;
	}
	while ((de = readdir(d)) != NULL) {
		unsigned long evbits[NLONGS(EV_MAX + 1)];
		unsigned long keybits[NLONGS(KEY_MAX + 1)];
		int fd, is_power = 0, wanted = 0;

		if (strncmp(de->d_name, "event", 5) != 0)
			continue;
		fmt(path, sizeof(path), "%s/%s", cfg.input_dir,
			 de->d_name);
		if (cfg.power_dev[0] && strcmp(path, cfg.power_dev) == 0)
			continue;
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			vlog("cannot open %s: %s", path, strerror(errno));
			continue;
		}
		memset(evbits, 0, sizeof(evbits));
		memset(keybits, 0, sizeof(keybits));
		if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), evbits) < 0) {
			close(fd);
			continue;
		}
		if (TEST_BIT(EV_KEY, evbits)) {
			wanted = 1;
			if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)),
				  keybits) >= 0 &&
			    TEST_BIT(KEY_POWER, keybits))
				is_power = 1;
		}
		if (TEST_BIT(EV_ABS, evbits))
			wanted = 1; /* touch screen: activity only */
		if (!wanted) {
			close(fd);
			continue;
		}
		add_input(fd, is_power, path);
	}
	closedir(d);
}

/*
 * Discard everything pending on all inputs (used after resume). Also
 * disarms the power key, so the release of the wake press never suspends.
 */
static void drain_inputs(void)
{
	struct input_event ev[32];
	int i;

	for (i = 0; i < n_inputs; i++)
		while (read(inputs[i].fd, ev, sizeof(ev)) > 0)
			;
	power_armed = 0;
}

/*
 * 1 if EVIOCGKEY reports KEY_POWER down on any power-key device. 0 if it is
 * up, or if no device answers the ioctl (e.g. the FIFO stand-in of the host
 * tests): then we cannot tell and go ahead.
 */
static int power_key_down(void)
{
	unsigned long keys[NLONGS(KEY_MAX + 1)];
	int i;

	for (i = 0; i < n_inputs; i++) {
		if (!inputs[i].is_power)
			continue;
		memset(keys, 0, sizeof(keys));
		if (ioctl(inputs[i].fd, EVIOCGKEY(sizeof(keys)), keys) < 0)
			continue;
		if (TEST_BIT(KEY_POWER, keys))
			return 1;
	}
	return 0;
}

/*
 * Read events from one device. Returns 1 if a power-key release completed a
 * suspend request (press outside the debounce window, released within
 * POWER_LONG_HOLD_MS), -1 if the device went away, 0 otherwise. Any event
 * counts as activity.
 */
static int handle_input(struct input_dev *in)
{
	struct input_event ev[64];
	int power = 0;

	for (;;) {
		ssize_t n = read(in->fd, ev, sizeof(ev));
		size_t i, cnt;

		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN)
				break;
			logmsg("read %s: %s", in->path, strerror(errno));
			return -1;
		}
		if (n == 0)
			return -1;
		cnt = (size_t)n / sizeof(ev[0]);
		if (cnt)
			last_activity_ms = now_ms();
		for (i = 0; i < cnt; i++) {
			long long t;

			if (!in->is_power || ev[i].type != EV_KEY ||
			    ev[i].code != KEY_POWER)
				continue;
			t = now_ms();
			if (ev[i].value == 1) {
				if (t < power_ignore_until_ms) {
					vlog("power key debounced");
				} else {
					vlog("power key down");
					power_armed = 1;
					power_down_ms = t;
				}
			} else if (ev[i].value == 0 && power_armed) {
				power_armed = 0;
				if (t - power_down_ms > POWER_LONG_HOLD_MS)
					logmsg("power key held %lld ms, not suspending",
					       t - power_down_ms);
				else
					power = 1;
			}
		}
		if ((size_t)n < sizeof(ev))
			break;
	}
	return power;
}

/* ------------------------------------------------------------------------ */
/* Activity file                                                             */

/* Returns 1 if the activity file changed since the last call. */
static int check_activity_file(void)
{
	struct stat sb;
	int exists = stat(cfg.activity, &sb) == 0;
	int changed = 0;

	if (exists != activity_exists)
		changed = 1;
	else if (exists && (sb.st_mtim.tv_sec != activity_mtime.tv_sec ||
			    sb.st_mtim.tv_nsec != activity_mtime.tv_nsec))
		changed = 1;
	activity_exists = exists;
	if (exists)
		activity_mtime = sb.st_mtim;
	return changed;
}

/* ------------------------------------------------------------------------ */
/* Events FIFO                                                               */

static void ensure_events_fifo(void)
{
	struct stat sb;

	if (stat(cfg.events, &sb) == 0) {
		if (!S_ISFIFO(sb.st_mode))
			logmsg("%s exists but is not a FIFO", cfg.events);
		return;
	}
	if (mkfifo(cfg.events, 0666) < 0 && errno != EEXIST)
		vlog("mkfifo %s: %s", cfg.events, strerror(errno));
	else
		chmod(cfg.events, 0666); /* undo umask: any UI may read */
}

static void send_event(const char *line)
{
	int fd;
	ssize_t n;

	ensure_events_fifo();
	fd = open(cfg.events, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		if (errno != ENXIO)
			vlog("open %s: %s", cfg.events, strerror(errno));
		else
			vlog("no reader for event '%s'", line);
		return;
	}
	do {
		n = write(fd, line, strlen(line));
	} while (n < 0 && errno == EINTR);
	if (n < 0)
		vlog("write %s: %s", cfg.events, strerror(errno));
	close(fd);
}

/* ------------------------------------------------------------------------ */
/* Suspend / resume                                                          */

static void sleep_ms(long long ms)
{
	struct timespec ts;

	if (ms <= 0)
		return;
	ts.tv_sec = (time_t)(ms / 1000);
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
		;
}

/*
 * Wait until the power key is up (bounded). Returns 0 if it is up (or its
 * state is unknown), -1 if it was still held after POWER_UP_WAIT_MS.
 */
static int wait_power_key_up(void)
{
	long long deadline = now_ms() + POWER_UP_WAIT_MS;

	if (!power_key_down())
		return 0;
	vlog("power key down, waiting for release before suspend");
	while (now_ms() < deadline) {
		sleep_ms(50);
		if (!power_key_down())
			return 0;
	}
	return -1;
}

static void do_suspend(const char *why)
{
	char path[PATH_MAX], val[40];
	int remembered = st.frontlight;
	long long settle_until;

	power_armed = 0;
	logmsg("suspending (%s)", why);
	st.state = PD_SUSPENDING;
	write_status();
	send_event("suspend\n");
	settle_until = now_ms() + cfg.suspend_delay_ms;

	if (fl_known)
		fl_set_hw(0);
	dark_enter();
	sync();

	/*
	 * Let the UI's sleep screen refresh finish: the EPDC driver's suspend
	 * waits for an update in flight, which stretches the kernel's device
	 * suspend phase (and its window for wakeup interrupts) to ~0.45 s.
	 */
	sleep_ms(settle_until - now_ms());

	sys_path(path, sizeof(path), "/sys/power/state", NULL);
	fmt(val, sizeof(val), "%s\n", cfg.suspend_state);
	if (wait_power_key_up() < 0) {
		/* Long hold: reboot territory, never suspend mid-hold. */
		logmsg("power key held, suspend cancelled");
	} else if (write_file(path, val) < 0) {
		/* Blocks until the system resumes (or the kernel aborts). */
		logmsg("suspend via %s failed: %s", path, strerror(errno));
	} else {
		logmsg("resumed");
	}

	/* Restore and reset. Pick up any frontlight change made meanwhile. */
	dark_leave();
	if (fl_known) {
		st.frontlight = remembered;
		if (fl_set_hw(remembered) == 0)
			fl_applied = remembered;
	}
	drain_inputs();
	power_ignore_until_ms = now_ms() + POWER_DEBOUNCE_MS;
	last_activity_ms = now_ms();
	check_activity_file();
	st.state = PD_AWAKE;
	refresh_battery();
	fl_check_control(0);
	write_status();
	send_event("wake\n");
}

/* ------------------------------------------------------------------------ */

static void load_config(void)
{
	env_str(cfg.sysroot, sizeof(cfg.sysroot), "KINDLING_SYSROOT", "");
	env_str(cfg.status, sizeof(cfg.status), "KINDLING_STATUS",
		"/tmp/kindling-status");
	env_str(cfg.frontlight_ctl, sizeof(cfg.frontlight_ctl),
		"KINDLING_FRONTLIGHT", "/tmp/kindling-frontlight");
	{
		const char *v = getenv("KINDLING_FL_SAVE");
		const char *s = getenv("KINDLING_STORAGE");

		if (v)
			fmt(cfg.fl_save, sizeof(cfg.fl_save), "%s", v);
		else
			fmt(cfg.fl_save, sizeof(cfg.fl_save),
			    "%s/kindling/frontlight",
			    s && *s ? s : "/mnt/storage");
	}
	{
		int bad = fl_curve_from_env(&cfg.fl_min, &cfg.fl_gamma);

		if (bad & 1)
			logmsg("ignoring invalid KINDLING_FL_MIN=%s",
			       getenv("KINDLING_FL_MIN"));
		if (bad & 2)
			logmsg("ignoring invalid KINDLING_FL_GAMMA=%s",
			       getenv("KINDLING_FL_GAMMA"));
	}
	env_str(cfg.dark_state, sizeof(cfg.dark_state), "KINDLING_DARK_STATE",
		"/run/kindling-powerd-dark");
	env_str(cfg.events, sizeof(cfg.events), "KINDLING_EVENTS",
		"/run/kindling-events");
	env_str(cfg.activity, sizeof(cfg.activity), "KINDLING_ACTIVITY",
		"/run/kindling-activity");
	env_str(cfg.nosuspend, sizeof(cfg.nosuspend), "KINDLING_NOSUSPEND",
		"/run/kindling-nosuspend");
	env_str(cfg.input_dir, sizeof(cfg.input_dir), "KINDLING_INPUT_DIR",
		"/dev/input");
	env_str(cfg.power_dev, sizeof(cfg.power_dev), "KINDLING_POWER_DEV",
		"");
	env_str(cfg.suspend_state, sizeof(cfg.suspend_state),
		"KINDLING_SUSPEND_STATE", "mem");
	env_secs(&cfg.idle_ms, "KINDLING_IDLE_TIMEOUT", 600 * 1000LL);
	env_secs(&cfg.poll_ms, "KINDLING_POLL_INTERVAL", 60 * 1000LL);
	{
		const char *v = getenv("KINDLING_SUSPEND_DELAY_MS");
		int ms;

		cfg.suspend_delay_ms = SUSPEND_DELAY_DEFAULT_MS;
		if (v && pd_parse_int(v, 0, SUSPEND_DELAY_MAX_MS, 1, &ms) == 0)
			cfg.suspend_delay_ms = ms;
		else if (v)
			logmsg("ignoring invalid KINDLING_SUSPEND_DELAY_MS=%s", v);
	}
	{
		const char *v = getenv("KINDLING_IDLE_WHEN_PLUGGED");

		cfg.idle_when_plugged = v && *v && strcmp(v, "0") != 0;
	}
	if (cfg.poll_ms <= 0)
		cfg.poll_ms = 1000;
}

static void usage(void)
{
	fputs("usage: kindling-powerd [-v]\n"
	      "  Power management daemon for Code Kindling. Configuration via\n"
	      "  KINDLING_* environment variables (see README.md).\n",
	      stderr);
}

static int setup_signals(void)
{
	sigset_t set;

	signal(SIGPIPE, SIG_IGN);
	sigemptyset(&set);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGHUP);
	if (sigprocmask(SIG_BLOCK, &set, NULL) < 0)
		return -1;
	sig_fd = signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
	return sig_fd < 0 ? -1 : 0;
}

/* Returns 1 if we should exit. */
static int handle_signals(void)
{
	struct signalfd_siginfo si;
	int quit = 0;

	while (read(sig_fd, &si, sizeof(si)) == (ssize_t)sizeof(si)) {
		if (si.ssi_signo == SIGHUP) {
			logmsg("SIGHUP: rescanning inputs");
			scan_inputs();
			fl_check_control(1);
		} else {
			quit = 1;
		}
	}
	return quit;
}

/* ------------------------------------------------------------------------ */
/* Idle suspend vs. charger                                                  */

/* Idle timeout in effect now (-1 = none: plugged in, see pd_idle_timeout). */
static long long idle_timeout(void)
{
	return pd_idle_timeout(cfg.idle_ms, st.charger_online,
			       cfg.idle_when_plugged);
}

/*
 * refresh_battery() + charger transitions: unplugging counts as activity, so
 * a device left idle while plugged in does not suspend the moment the cable
 * comes out; it gets a full idle timeout from then on.
 */
static void refresh_battery_tracked(void)
{
	int was_online = st.charger_online;

	refresh_battery();
	if (was_online != st.charger_online) {
		logmsg("charger %s", st.charger_online ? "connected" :
		       "disconnected");
		if (!st.charger_online)
			last_activity_ms = now_ms();
	}
}

/*
 * Called when the idle deadline passed. The charger state can be up to one
 * poll interval old, so re-read it before suspending. Returns 1 if the idle
 * suspend should go ahead.
 */
static int idle_recheck_charger(void)
{
	int was_online = st.charger_online;

	if (cfg.idle_when_plugged)
		return 1;
	refresh_battery_tracked();
	if (was_online != st.charger_online)
		write_status();
	return idle_timeout() >= 0 &&
	       pd_idle_remaining(now_ms(), last_activity_ms,
				 idle_timeout()) == 0;
}

/*
 * Suspend guard (see pd_suspend_blocked): 1, logged, when the flag file
 * exists. The request is dropped, not deferred: no "suspend" event, no
 * frontlight change; the idle timer restarts so an idle deadline does not
 * fire again on every loop pass.
 */
static int suspend_blocked(const char *why)
{
	const char *reason = pd_suspend_blocked(access(cfg.nosuspend, F_OK) == 0);

	if (!reason)
		return 0;
	logmsg("suspend blocked (%s), %s ignored", reason, why);
	last_activity_ms = now_ms();
	return 1;
}

int main(int argc, char **argv)
{
	struct pollfd pfd[MAX_INPUTS + 2];
	long long next_refresh;
	int i, opt;

	while ((opt = getopt(argc, argv, "vh")) != -1) {
		switch (opt) {
		case 'v':
			verbose = 1;
			break;
		case 'h':
			usage();
			return 0;
		default:
			usage();
			return 2;
		}
	}

	setvbuf(stderr, NULL, _IOLBF, 0);
	load_config();
	if (setup_signals() < 0) {
		logmsg("signal setup failed: %s", strerror(errno));
		return 1;
	}
	logmsg("starting (idle %llds%s, poll %llds, suspend '%s' after %lld ms, sysroot '%s')",
	       cfg.idle_ms / 1000,
	       cfg.idle_when_plugged ? "" : " on battery only",
	       cfg.poll_ms / 1000, cfg.suspend_state, cfg.suspend_delay_ms,
	       cfg.sysroot);

	ensure_events_fifo();
	scan_inputs();
	if (n_inputs == 0)
		logmsg("no input devices found; power key unavailable");
	dark_recover();
	fl_init();
	check_activity_file();
	refresh_battery();
	st.state = PD_AWAKE;
	write_status();

	last_activity_ms = now_ms();
	next_refresh = now_ms() + cfg.poll_ms;

	for (;;) {
		int nfds = 0, idx_inotify = -1, idx_inputs, timeout, r;
		int power = 0, rescan = 0;
		long long now = now_ms(), idle_rem;

		pfd[nfds].fd = sig_fd;
		pfd[nfds++].events = POLLIN;
		if (inotify_fd >= 0) {
			idx_inotify = nfds;
			pfd[nfds].fd = inotify_fd;
			pfd[nfds++].events = POLLIN;
		}
		idx_inputs = nfds;
		for (i = 0; i < n_inputs; i++) {
			pfd[nfds].fd = inputs[i].fd;
			pfd[nfds++].events = POLLIN;
		}

		idle_rem = pd_idle_remaining(now, last_activity_ms,
					     idle_timeout());
		timeout = pd_min_timeout(next_refresh > now ?
					 next_refresh - now : 0, idle_rem);
		if (inotify_fd < 0)
			timeout = pd_min_timeout(timeout, FALLBACK_REREAD_MS);

		r = poll(pfd, (nfds_t)nfds, timeout);
		if (r < 0 && errno != EINTR) {
			logmsg("poll: %s", strerror(errno));
			sleep(1); /* never spin, never exit */
			continue;
		}

		if (r > 0 && (pfd[0].revents & POLLIN) && handle_signals())
			break;
		if (r > 0 && idx_inotify >= 0 && pfd[idx_inotify].revents)
			handle_inotify();
		if (inotify_fd < 0)
			fl_check_control(0);

		for (i = 0; r > 0 && i < n_inputs; i++) {
			short re = pfd[idx_inputs + i].revents;
			int h;

			if (!re)
				continue;
			if (re & (POLLERR | POLLNVAL)) {
				rescan = 1;
				continue;
			}
			h = handle_input(&inputs[i]);
			if (h < 0)
				rescan = 1;
			else if (h > 0 && inputs[i].is_power)
				power = 1;
		}
		if (rescan) {
			logmsg("input device lost, rescanning");
			scan_inputs();
		}

		if (check_activity_file()) {
			vlog("activity file touched");
			last_activity_ms = now_ms();
		}

		now = now_ms();
		if (now >= next_refresh) {
			refresh_battery_tracked();
			write_status();
			next_refresh = now + cfg.poll_ms;
			if (n_inputs == 0)
				scan_inputs();
		}

		if (power) {
			if (suspend_blocked("power key"))
				continue;
			do_suspend("power key");
			next_refresh = now_ms() + RESUME_REFRESH_MS(cfg.poll_ms);
		} else if (pd_idle_remaining(now, last_activity_ms,
					     idle_timeout()) == 0 &&
			   idle_recheck_charger() &&
			   !suspend_blocked("idle timeout")) {
			do_suspend("idle timeout");
			next_refresh = now_ms() + RESUME_REFRESH_MS(cfg.poll_ms);
		}
	}

	logmsg("exiting");
	if (fl_known)
		fl_set_hw(st.frontlight);
	close_inputs();
	return 0;
}
