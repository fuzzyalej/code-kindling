/* Cover helper of kindling-reader: `kindling-reader --cover BOOK OUTDIR`.
 *
 * The launcher runs it in the background, one book per process (a book
 * that crashes or hangs MuPDF takes only its own helper down). It lowers
 * its own priority to nice 19, silences MuPDF's chatter, and never touches
 * the display, the touchscreen or the events FIFO.
 *
 * It writes, for the book's key (rd_book_key, 16 hex digits):
 *   OUTDIR/<key>.pgm   the cover, KL_COVER_W x KL_COVER_H 8-bit PGM (P5),
 *                      only when one could be made;
 *   OUTDIR/<key>.meta  kl_meta_format: title, author, cover=0|1. Written
 *                      last (both atomically): it marks the book done.
 * Title/author: EPUB from the OPF's dc:title / dc:creator (MuPDF's
 * info:Title / info:Author when the OPF has none), other formats from
 * info:Title / info:Author; "" when unknown (the launcher shows the file name).
 * Cover: EPUB -> the OPF cover image (rd_opf_cover_href), decoded to at most
 * RD_COVER_RENDER_W x _H; otherwise, or when that fails, the first page laid
 * out and rendered at RD_COVER_RENDER_W x _H (blank pages skipped, up to
 * RD_COVER_SKIP_BLANK; all blank -> no cover). Either is fitted into the
 * cover size (aspect kept, centred on white).
 * Memory: every MuPDF allocation of the helper counts against a cap
 * ($KINDLING_READER_COVER_MB, 16..1024, default RD_COVER_MEM_MB;
 * rd_doc_mem_limit). A page or image that needs more fails like a broken
 * one: no cover (cover=0, exit RD_COVER_OK), or RD_COVER_OPEN when the book
 * can't even be opened. A run without a cover removes a stale <key>.pgm
 * before writing the .meta.
 * On failure one line "kindling-reader: cover: ..." goes to stderr (doc.c's
 * own error lines are silenced, rd_doc_quiet_errors); also one line when the
 * memory cap cost the book its cover. */
#ifndef KINDLING_READER_COVER_H
#define KINDLING_READER_COVER_H

#define RD_COVER_OK 0     /* <key>.meta written (with or without <key>.pgm) */
#define RD_COVER_FAIL 1   /* bad arguments or OUTDIR not writable */
#define RD_COVER_OPEN 2   /* no key / the book can't be opened */

#define RD_COVER_RENDER_W 600
#define RD_COVER_RENDER_H 800
#define RD_COVER_SKIP_BLANK 3 /* blank first pages skipped at most */
#define RD_COVER_MEM_MB 96    /* MuPDF allocation cap of the helper */

int rd_cover_run(const char *book, const char *outdir);

/* Sleep cover helper: `kindling-reader --sleep-cover BOOK OUTDIR`, started by
 * the reader itself (view.c) for the open book when OUTDIR/<key>-sleep.pgm
 * is missing. Same nice 19, quiet MuPDF and memory cap as --cover; writes
 * OUTDIR/<key>-sleep.pgm (atomic), the cover (EPUB cover image, else the
 * first page with ink) fitted to RD_SLEEP_COVER_W x _H (aspect kept,
 * centred, white letterbox), read by the sleep screen
 * (src/kindling-launcher/sleepscreen.c). No cover: no file, RD_COVER_OK.
 * RD_COVER_FAIL (arguments, OUTDIR, write) / RD_COVER_OPEN as above. */
#define RD_SLEEP_COVER_W 758
#define RD_SLEEP_COVER_H 1024
int rd_sleep_cover_run(const char *book, const char *outdir);

#endif
