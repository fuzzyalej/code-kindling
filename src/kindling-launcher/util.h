/*
 * util.h — pure helpers of kindling-launcher (no display, no FreeType).
 * Everything here is unit-tested on the host (tests/launcher).
 */
#ifndef KL_UTIL_H
#define KL_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev" /* set by the Makefile from git describe */
#endif

#define KL_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* ---- strings ---------------------------------------------------------- */

/* Copy src into dst (size n > 0), always NUL-terminated. Returns 1 if src was
 * truncated, else 0. */
int kl_strlcpy(char *dst, const char *src, size_t n);
/* snprintf that returns 0 on success and -1 if the output was truncated. */
int kl_snprintf(char *dst, size_t n, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
/* ASCII case-insensitive comparison (locale independent; bytes >= 0x80 are
 * compared as-is). */
int kl_strcasecmp(const char *a, const char *b);
/* Strip trailing '\n', '\r', ' ', '\t' in place. */
void kl_rstrip(char *s);

/* ---- small files ------------------------------------------------------ */

/* Read up to n-1 bytes of path into buf (NUL-terminated). Returns bytes read
 * or -1 (buf = "") on error. */
ssize_t kl_read_file(const char *path, char *buf, size_t n);
/* Read the first integer of a file. Returns 0 on success, -1 on error. */
int kl_read_int(const char *path, long *out);
/* Write data atomically: <path>.tmp + fsync + rename. 0 / -1 (errno). */
int kl_write_file_atomic(const char *path, const char *data, size_t len);

/* ---- formatting --------------------------------------------------------- */

/* "0 B", "999 B", "1.0 KB", "12.3 MB", "1.2 GB" (1024-based, one decimal
 * below 100, none above). */
void kl_human_size(uint64_t bytes, char *buf, size_t n);
/* "3d 4h 5m", "4h 5m", "5m" (seconds >= 0). */
void kl_format_uptime(long seconds, char *buf, size_t n);

/* ---- pagination ---------------------------------------------------------- */

/* Number of pages for n items at per_page per page (at least 1). */
int kl_page_count(int n, int per_page);
/* page clamped into [0, page_count-1]. */
int kl_page_clamp(int page, int n, int per_page);

/* ---- readable formats ---------------------------------------------------- */

typedef enum {
    KL_FMT_NONE = 0,
    KL_FMT_EPUB, KL_FMT_PDF, KL_FMT_CBZ, KL_FMT_CBR, KL_FMT_DJVU, KL_FMT_TXT,
    KL_FMT_MOBI, KL_FMT_FB2, KL_FMT_AZW, KL_FMT_AZW3,
    KL_FMT_XPS,
    KL_FMT_COUNT
} kl_format_t;

/* Format of a file name by extension (case-insensitive), KL_FMT_NONE if not
 * a readable book. */
kl_format_t kl_format_of(const char *name);
/* Upper-case badge label ("EPUB"), "" for KL_FMT_NONE. */
const char *kl_format_label(kl_format_t f);

/* ---- powerd status file -------------------------------------------------- */

typedef struct {
    int battery;        /* 0..100, -1 unknown */
    int charging;       /* 0/1, -1 unknown */
    int charger_online; /* 0/1, -1 unknown */
    int frontlight;     /* 0..100, -1 unknown */
    char state[16];     /* "awake", "suspending", "" */
    long updated;       /* epoch, 0 unknown */
} kl_status_t;

/* Parse powerd's key=value status text (unknown keys and junk ignored,
 * out-of-range values -> unknown). Returns number of keys recognised. */
int kl_parse_status(const char *text, kl_status_t *st);

/* ---- frontlight levels (launcher Settings row, reader menu row) --------- */

/* The UIs move in KL_FL_STEP % steps on a bar of KL_FL_SEGS segments of
 * 10 % each; a segment is drawn half filled (left half) for the odd 5 %. */
#define KL_FL_STEP 5
#define KL_FL_SEGS 10
/* −/+ (dir < 0 / > 0): the next multiple of KL_FL_STEP below / above cur,
 * so an off-grid level (37) snaps to 35 / 40. cur < 0 (unknown) counts as
 * 0; the result is clamped to 0..100. */
int kl_fl_step(int cur, int dir);
/* Tap on segment seg (0..KL_FL_SEGS-1): the left half sets seg*10 + 5, the
 * right half (seg+1)*10. Tapping the current level steps one KL_FL_STEP
 * down, so tapping the left half of the first segment at 5 % turns the
 * light off. */
int kl_fl_seg_level(int cur, int seg, int right_half);
/* How segment seg is drawn at level (rounded to the nearest 5 %; < 0 =
 * empty): 0 empty, 1 left half, 2 full. */
int kl_fl_seg_fill(int level, int seg);
/* Last-resort fallback for the level: sysfs brightness raw of max -> 0..100
 * along kindling-powerd's perceptual curve (src/kindling-powerd/fl_curve.h,
 * KINDLING_FL_MIN / KINDLING_FL_GAMMA). -1 if max <= 0. */
int kl_fl_raw_to_pct(long raw, long max);

/* /proc/net/wireless: link "level" (dBm, negative) of iface. Returns 0 and
 * sets *dbm, or -1 if iface is not listed. Values > 0 (old drivers report
 * 256+dBm or a 0..100 quality) are normalised to dBm. */
int kl_parse_wireless_level(const char *text, const char *iface, int *dbm);
/* dBm -> 0..4 bars. */
int kl_signal_bars(int dbm);

/* ---- settings.conf (shell-sourceable KEY=VALUE) ------------------------- */

/* Value kinds. WORD: [A-Za-z0-9_./-]*, written unquoted. TZ:
 * [A-Za-z0-9,.:+<>/-], <= 63 bytes. TEXT: printable UTF-8 (no control bytes),
 * <= 127 bytes. TZ and TEXT are written single-quoted (KEY='v', ' -> '\''),
 * so the file stays valid shell (run scripts still never source it: they use
 * /usr/sbin/kindling-setting). */
typedef enum { KL_VAL_WORD = 0, KL_VAL_TZ, KL_VAL_TEXT } kl_val_kind_t;
int kl_conf_value_ok(const char *value, kl_val_kind_t kind); /* 1 / 0 */

/* Look up KEY in conf text. Copies the value to out (truncated to n-1): a
 * value starting with ' is decoded as shell single-quote concatenation
 * ('a'\''b' -> a'b), one wrapped in "" is unwrapped, others are copied as-is.
 * Returns 0 if found, -1 otherwise. */
int kl_conf_get(const char *text, const char *key, char *out, size_t n);
/* Produce new conf text with KEY=VALUE replaced (first occurrence; later
 * duplicates dropped) or appended; other lines are preserved. value must
 * be valid for kind (kl_conf_value_ok). Returns 0 or -1 (invalid key/value
 * or out too small). */
int kl_conf_set_kind(const char *text, const char *key, const char *value, kl_val_kind_t kind,
                     char *out, size_t n);
/* kl_conf_set_kind(..., KL_VAL_WORD, ...). */
int kl_conf_set(const char *text, const char *key, const char *value,
                char *out, size_t n);
/* kl_conf_get on a file (missing file = not found). 0 / -1. */
int kl_conf_file_get(const char *path, const char *key, char *out, size_t n);
/* Read (missing file = ""), kl_conf_set_kind, kl_write_file_atomic. Does not
 * mkdir. 0 / -1 (errno EINVAL for a bad key/value, else the I/O errno). */
int kl_conf_file_set(const char *path, const char *key, const char *value, kl_val_kind_t kind);

/* Sleep timeout cycle: 300 -> 600 -> 1800 -> 0 (never) -> 300. Unknown values
 * go to 600. */
long kl_sleep_next(long seconds);
/* "5 min", "10 min", "30 min", "Never", "N s". */
void kl_sleep_label(long seconds, char *buf, size_t n);

/* Device name (Settings > Device, KINDLING_DEVICE_NAME): the same rule as
 * /usr/sbin/kindling-devname -s (shared cases: tests/devname-cases.txt).
 * Lowercase; ' ' and '_' -> '-'; bytes not [a-z0-9-] dropped; '-' runs
 * collapsed; no leading/trailing '-'; at most 63 bytes (and n - 1); empty ->
 * "kindling". out must hold KL_DEVNAME_MAX bytes for a full-length name. */
#define KL_DEVNAME_MAX 64
void kl_devname_sanitise(const char *raw, char *out, size_t n);

/* ---- book identity, ordering, search, cover metadata --------------------- */

#define KL_COVER_W 150 /* cover PGM written by kindling-reader --cover */
#define KL_COVER_H 200

/* FNV-1a 64; start with h = 0xcbf29ce484222325. */
uint64_t kl_fnv1a64(uint64_t h, const void *p, size_t n);
/* Stable book key: 16 hex digits of FNV-1a over "<size>:" + first 64 KiB.
 * 0 / -1 (unreadable or not a regular file). */
int kl_book_key(const char *path, char hex[17]);
/* Natural order, ASCII case-insensitive: digit runs compare by value. */
int kl_natcmp(const char *a, const char *b);
/* 1 if needle occurs in hay (ASCII case-insensitive; "" matches), else 0. */
int kl_icontains(const char *hay, const char *needle);

typedef struct {
    char title[256], author[256];
    int cover;
} kl_meta_t;
/* "v=1\ntitle=...\nauthor=...\ncover=0|1\n". 0 / -1 (buffer too small). */
int kl_meta_format(const kl_meta_t *m, char *buf, size_t n);
/* Parse the above (unknown keys ignored). 0 / -1 (no "v=1" line). */
int kl_meta_parse(const char *text, kl_meta_t *m);
/* Bytes < 0x20 -> ' ', collapse space runs, trim. */
void kl_field_clean(char *s);

#endif
