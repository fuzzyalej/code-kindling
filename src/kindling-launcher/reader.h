/*
 * reader.h — run kindling-reader (our own reader) on a book and wait.
 *
 * Handles EPUB, PDF, CBZ, FB2 and XPS. The other library formats (CBR, DJVU,
 * MOBI, AZW, AZW3, TXT) can't be opened yet: the launcher shows a message
 * instead (docs/BACKLOG.md).
 */
#ifndef KL_READER_H
#define KL_READER_H

#include "util.h"

#include <stddef.h>

#define KL_READER_EXIT_OPEN 2    /* can't open the document */
#define KL_READER_EXIT_DISPLAY 3 /* display / touch / font missing */

/* $KINDLING_READER or /usr/bin/kindling-reader. */
const char *reader_bin(void);
/* 1 if bin is an executable regular file. */
int reader_available(const char *bin);
/* 1 if the reader opens this format. */
int reader_handles(kl_format_t f);
/* Run bin on path and block. Returns -1 (not available / fork failed),
 * 0..125 (exit code), 127 (exec failed), 128+n (killed by signal n). */
int reader_launch(const char *bin, const char *path);
/* Human-readable reason for a non-zero reader_launch() result. */
void reader_strerror(int rc, char *buf, size_t n);

#endif
