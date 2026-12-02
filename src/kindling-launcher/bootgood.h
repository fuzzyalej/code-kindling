/*
 * bootgood.h — "this boot is good": clears the dual-boot switcher's
 * boot-loop counter.
 *
 * scripts/emergency.sh increments <storage>/kindling/boot.attempts before it
 * stops the stock services; after 3 failed boots it falls back to stock.
 * Only the launcher clears it, and only once the boot is proven usable:
 *
 *   - this launcher process has run for >= KL_BOOTGOOD_MIN_MS (monotonic),
 *   - it has completed at least one full-screen refresh, and
 *   - it has received at least one touch gesture.
 *
 * Then it deletes boot.attempts and update.trial (a just-installed update
 * is kept) and syncs. Crash loops, a dead display or dead touch input
 * therefore count as failed boots. The storage root comes from
 * KINDLING_STORAGE (paths.h).
 *
 * After that (the update is kept), a leftover kindling/rootfs.ext3.old is
 * deleted if the storage has less free space than rootfs.ext3 + 64 MB, so
 * the next update can be uploaded. It is never touched while update.trial
 * exists (then it is the rollback target) or when there is room.
 */
#ifndef KL_BOOTGOOD_H
#define KL_BOOTGOOD_H

#define KL_BOOTGOOD_MIN_MS 60000LL
#define KL_BOOTGOOD_ROOM_KB (64LL * 1024) /* slack beyond one image */

typedef struct {
    long long start_ms; /* monotonic ms at launcher start */
    long long min_ms;   /* required uptime (KL_BOOTGOOD_MIN_MS) */
    int refreshed;      /* a full refresh completed */
    int touched;        /* a touch gesture arrived */
    int done;           /* markers deleted (or nothing to do) */
} kl_bootgood_t;

void kl_bootgood_init(kl_bootgood_t *b, long long now_ms);
void kl_bootgood_refreshed(kl_bootgood_t *b);
void kl_bootgood_touched(kl_bootgood_t *b);

/* ms until the uptime condition is met if the other two already are
 * (0 = now), -1 when there is nothing to wait for (done, or still missing
 * a refresh/touch). Use as an event-loop timeout. */
long long kl_bootgood_wait_ms(const kl_bootgood_t *b, long long now_ms);

/* If all conditions hold, delete the markers. Returns 1 when it cleared them
 * in this call, 0 otherwise. Failed deletions (other than ENOENT) are
 * retried on the next call. */
int kl_bootgood_check(kl_bootgood_t *b, long long now_ms);

/* Delete <kindling>/rootfs.ext3.old when space is short (see above). Called
 * by kl_bootgood_check after the markers are cleared. */
void kl_bootgood_trim_old(void);

/* Free KiB on the filesystem holding a path (-1 = unknown). statvfs by
 * default; tests replace it. */
extern long long (*kl_bootgood_free_kb)(const char *path);

#endif
