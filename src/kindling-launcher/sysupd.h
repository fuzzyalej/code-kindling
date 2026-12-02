/*
 * sysupd.h — the file logic of Settings > System (no drawing): installing an
 * update from <storage>/kindling/update/, listing the scripts in
 * <storage>/kindling/scripts/, reading the tail of a log.
 *
 * Install update never touches the running image: it only renames
 * update/rootfs.ext3 to kindling/rootfs.ext3.new, which emergency.sh applies
 * at the next boot with a trial boot and rollback. Every check runs before
 * anything moves, so a refused update leaves every file where it was.
 *
 * Commands and files, overridable for host tests:
 *   $KINDLING_MD5SUM   md5sum                           (120 s)
 *   $KINDLING_SH       sh (syntax check: sh -n)
 *   $KINDLING_BOOTLOG  /run/kindling/boot.log
 *   $KINDLING_SVLOG    /run/kindling/runsvdir.log
 *   $KINDLING_LOGREAD  logread
 *   $KINDLING_CREDITS  /usr/share/kindling/CREDITS.txt
 */
#ifndef KL_SYSUPD_H
#define KL_SYSUPD_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define KL_UPDATE_MIN_BYTES (1 << 20)
#define KL_UPDATE_MD5_MS 120000
#define KL_SCRIPT_TIMEOUT_MS 60000
#define KL_SCRIPT_OUT_MAX (64 * 1024)
#define KL_LOG_MAX (256 * 1024)

typedef struct {
    int present;        /* update/rootfs.ext3 is a regular file */
    uint64_t size;
    time_t mtime;
    int has_md5;        /* update/rootfs.ext3.md5 exists */
    char md5[33];       /* its checksum, "" if unreadable */
    int has_emergency;  /* update/emergency.sh exists */
} kl_update_t;

/* Look at <kindling_dir>/update/ (rootfs.ext3, rootfs.ext3.md5, emergency.sh).
 * 0 (also when nothing is there: present = 0) / -1 (stat error). */
int  kl_update_probe(const char *kindling_dir, kl_update_t *u);
/* The first 32 hex digits of text (leading blanks skipped; must be followed by
 * the end, a blank or a newline), lower-cased into hex. 0 / -1. */
int  kl_md5_parse(const char *text, char hex[33]);
/* The ext2/3/4 superblock magic 0xEF53 (little endian) at byte 1080. 1 / 0. */
int  kl_ext_magic_ok(const char *path);
/* The whole install minus the reboot: size (>= KL_UPDATE_MIN_BYTES) and
 * magic; the md5 (when a .md5 is there) via $KINDLING_MD5SUM; emergency.sh
 * (when there): $KINDLING_SH -n, copied to <root>/emergency.sh.new, fsync,
 * chmod 755, renamed over <root>/emergency.sh; then update/rootfs.ext3 ->
 * kindling/rootfs.ext3.new; the .md5 and update/emergency.sh deleted; sync.
 * Any failure before the image rename leaves update/ untouched. 0, or -1
 * with a sentence for the owner in msg. */
int  kl_update_stage(const char *storage_root, char *msg, size_t n);

/* <kindling_dir>/scripts/NAME.sh that are regular files, natural order, at most
 * max. *names (malloc'd array of malloc'd names; free with kl_names_free) is
 * set when the count is > 0. Count (0 if the folder is missing) / -1. */
int  kl_scripts_list(const char *kindling_dir, char ***names, int max);
void kl_names_free(char **names, int n);

/* The last max bytes of path, starting at a line start (the first partial
 * line is dropped unless the whole file fits), malloc'd and NUL-terminated;
 * *len set. NULL on error (missing file). */
char *kl_read_tail(const char *path, size_t max, size_t *len);

#endif
