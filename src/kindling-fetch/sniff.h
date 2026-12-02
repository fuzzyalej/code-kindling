/* kindling-fetch: the real type of a downloaded file, from its bytes (never
 * from the URL or a name). The spec's "Which file to take" check. */
#ifndef FK_SNIFF_H
#define FK_SNIFF_H

typedef enum { FK_T_NONE = 0, FK_T_EPUB, FK_T_PDF, FK_T_CBZ, FK_T_FB2, FK_T_XPS } fk_type_t;

/* Reads fd with pread (the file offset is not used or moved). PDF: "%PDF-" in the
 * first 1024 bytes with no '<' before it. FB2: optional UTF-8 BOM, "<?xml", then a
 * "<FictionBook" element in the first 4 KiB. ZIP ("PK\3\4"): the central directory,
 * every offset bounds-checked: EPUB = a stored "mimetype" holding
 * "application/epub+zip" plus META-INF/container.xml; XPS = [Content_Types].xml
 * plus a *.fdseq entry; CBZ = only images (jpg jpeg png gif webp; ComicInfo.xml
 * and folders ignored), at least one. Anything else (or a cut file) FK_T_NONE. */
fk_type_t fk_sniff_fd(int fd);
/* "epub", "pdf", "cbz", "fb2", "xps"; NULL for FK_T_NONE. */
const char *fk_type_ext(fk_type_t t);

#endif
