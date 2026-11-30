/*
 * koreader.h — run KOReader on a file and wait for it to exit.
 *
 * We exec KOReader's interpreter directly (`./luajit reader.lua <file>` in
 * /opt/koreader) instead of the release's koreader.sh: that wrapper exists
 * to pause/restore Amazon's stack (stop lab126_gui/framework, lipc-set-prop
 * pillow, SIGSTOP awesome/cvm/volumd, iptables, passcode file), none of which
 * exists in Code Kindling. What we keep from it: the restart loop (exit code
 * 85 = "restart KOReader"), crash.log handling (trimmed to the last 500 KB
 * before every start and after KOReader exits), and the environment
 * (LC_ALL, KOREADER_DIR, STARDICT_DATA_DIR, EXT_FONT_DIR).
 * Additionally:
 *   KO_HOME=<storage>/kindling/koreader  settings/history/cache live on the
 *                                        user partition, so they survive a
 *                                        rootfs reflash
 *   KO_DONT_GRAB_INPUT=1                 don't EVIOCGRAB the touchscreen, so
 *                                        kindling-powerd keeps seeing input
 *                                        (idle timer) while reading
 */
#ifndef KL_KOREADER_H
#define KL_KOREADER_H

#include <stddef.h>

#define KL_KOREADER_RESTART 85   /* reader.lua: "restart me" */
#define KL_KOREADER_MAX_RESTARTS 20
#define KL_KOREADER_LOG_MAX 500000

/* KOReader directory ($KINDLING_KOREADER or /opt/koreader). */
const char *koreader_dir(void);
/* 1 if <dir>/luajit is executable and <dir>/reader.lua exists. */
int koreader_available(const char *dir);

/* Launch KOReader on filepath and block until it exits (restarting it while
 * it exits with 85). Returns:
 *   -1        not installed / fork failed (nothing was started)
 *   0..125    KOReader's exit code (0 = normal exit)
 *   127       exec failed in the child (missing binary/interpreter/library)
 *   128+n     killed by signal n */
int koreader_launch(const char *filepath);
/* Same with an explicit KOReader dir and KO_HOME (used by the tests). */
int koreader_launch_in(const char *dir, const char *ko_home, const char *filepath);

/* Remove what KOReader's OTA updater left behind (the image disables it, see
 * board/kindle/pw2/post-build.sh, but older images let it run): zsync temp
 * files <dir>/rcksum-* (zsync runs in the install dir, i.e. in the rootfs)
 * and every file in <ko_home>/ota (koreader.installed.tar, *.zsync,
 * koreader.updated.tar). Updates are never applied, since koreader.sh isn't
 * used. Only non-directories directly inside are removed. Called by
 * koreader_launch_in() before every launch. Returns the number removed. */
int koreader_cleanup(const char *dir, const char *ko_home);

/* Human-readable reason for a non-zero koreader_launch() result. */
void koreader_strerror(int rc, char *buf, size_t n);

#endif
