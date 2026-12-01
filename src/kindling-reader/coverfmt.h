/* Pure helpers for making covers: EPUB container/OPF parsing, zip path
 * joining, gray fitting, PGM output. No MuPDF. */
#ifndef KINDLING_READER_COVERFMT_H
#define KINDLING_READER_COVERFMT_H

#include <stddef.h>
#include <stdint.h>

/* META-INF/container.xml -> first rootfile full-path. 0 / -1. */
int rd_container_opf(const char *xml, char *out, size_t n);
/* OPF -> href of the cover image: the manifest item with properties containing
 * "cover-image", else <meta name="cover" content="ID"> -> item ID; the item's
 * media-type must start with "image/". 0 / -1. */
int rd_opf_cover_href(const char *opf, char *out, size_t n);
/* First dc:title and dc:creator text (entities decoded, whitespace
 * collapsed); "" when absent. 0 / -1 (not an OPF). */
int rd_opf_meta(const char *opf, char *title, size_t tn, char *author, size_t an);
/* Zip entry for href relative to the OPF's directory: "../" resolved, %XX
 * decoded, "#fragment" dropped. 0 / -1 (escapes the archive root, too long). */
int rd_zip_join(const char *opf_path, const char *href, char *out, size_t n);
/* Fit src into dw x dh keeping the aspect ratio (area average), centred on white. */
void rd_gray_fit(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh);
int rd_gray_blank(const uint8_t *px, size_t n); /* 1 if every byte >= 0xF0 */
int rd_pgm_save(const char *path, const uint8_t *px, int w, int h); /* atomic; 0 / -1 */

#endif
