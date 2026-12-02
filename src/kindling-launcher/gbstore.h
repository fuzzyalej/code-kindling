/*
 * gbstore.h — Get Books: download records, "another edition", network state,
 * sentences for the owner (pure + small file I/O; host-tested in
 * tests/launcher/test_getbooks.c).
 *
 * Download records: <storage>/kindling/downloads, one line per book saved by
 * Get Books, "source\tid\turl\trelpath" (relpath under the storage root). A
 * result is On shelf when its source+id has a record whose file still exists.
 */
#ifndef KL_GBSTORE_H
#define KL_GBSTORE_H

#include <limits.h>
#include <stddef.h>

#include "library.h"
#include "result.h"

typedef struct { char source[16], id[128], relpath[PATH_MAX]; } gb_record_t;
typedef struct { gb_record_t *v; int n, cap; } gb_records_t;

/* Replace out's contents with path's records: a missing file = 0 records; lines
 * that aren't 4 tab-separated fields, or whose relpath is absolute or has a
 * ".." part, are skipped. 0 / -1 (read error or OOM; out then empty). */
int  gb_records_load(const char *path, gb_records_t *out);
void gb_records_free(gb_records_t *r);
/* One O_APPEND line, fields cleaned (control bytes -> ' '). 0 / -1. */
int  gb_record_append(const char *path, const char *source, const char *id, const char *url,
                      const char *relpath);
/* Add one record in memory (after a successful append). 0 / -1 (OOM). */
int  gb_records_add(gb_records_t *r, const char *source, const char *id, const char *relpath);
/* The absolute path of the recorded file for (source,id) if it still exists
 * (regular file), else NULL. The latest record wins. */
const char *gb_on_shelf(const gb_records_t *r, const char *root, const char *source, const char *id,
                        char *buf, size_t n);

/* Lower case (ASCII), punctuation -> ' ', spaces collapsed and trimmed, a
 * leading "the"/"a"/"an" word dropped (a lone article is kept). */
void gb_norm_title(const char *in, char *out, size_t n);
/* "Austen, Jane" -> "jane austen" (the part after the first comma first, up to
 * a second comma); then lower case, punctuation dropped, spaces collapsed. */
void gb_norm_author(const char *in, char *out, size_t n);
/* 1 if a book of l (title and author both known) has the same normalized title
 * and author; author "" never matches. */
int  gb_have_edition(const kl_booklist_t *l, const char *title, const char *author);

typedef enum { GB_NET_OK = 0, GB_NET_AIRPLANE, GB_NET_WIFI_OFF, GB_NET_NOT_CONNECTED } gb_net_t;
/* A default route (any interface) -> OK; else airplane mode; else WiFi off
 * when wpa_supplicant doesn't answer; else not connected. */
gb_net_t gb_net_state(int has_route, int airplane, int wpa_answers);
const char *gb_net_name(gb_net_t s); /* "ok", "airplane", "wifi-off", "not-connected" */

/* kindling-fetch exit code -> one sentence for the owner (ends with '.'). The
 * fallback "Something went wrong (code N)." lives in a static buffer. */
const char *gb_error_text(int code);
/* "Jane Austen · ES · Gutenberg[ · Article|PDF|CBZ|FB2|XPS]": author and the
 * language tag left out when empty; Article for wikipedia, else the format
 * when it isn't epub. The source label is fk_sources[].label (else the id). */
void gb_row_meta(const fk_result_t *r, char *out, size_t n);
/* The details dialog's text: gb_row_meta, then for a failed download (failed =
 * its exit code, else 0) "Download failed: " + gb_error_text, then the summary;
 * blank lines between. */
void gb_details_text(const fk_result_t *r, int failed, char *out, size_t n);

#endif
