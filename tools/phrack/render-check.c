/* Host check: render EPUB pages the way kindling-reader lays them out
 * (MuPDF 1.22, the reader's own user CSS from style.c, 758x1024 page, given
 * text size) to grayscale PNG, and print the outline (Contents menu).
 *
 * Build (from the repo root, host MuPDF from the buildroot output):
 *   H=~/Code/code-kindling-wt/buildroot/output/host-mupdf
 *   cc -O1 -o /tmp/phrack/render tools/phrack/render-check.c \
 *      src/kindling-reader/style.c src/kindling-launcher/util.c \
 *      -Isrc/kindling-reader -Isrc/kindling-launcher -I$H/include \
 *      $H/lib/libmupdf.a $H/lib/libmupdf-third.a -lm -lpthread
 * Run (KINDLING_READER_FONTS = a dir with Literata-*.ttf):
 *   /tmp/phrack/render "Phrack 01.epub" /tmp/phrack/renders/p01 36 0:0 1:0
 * Pages are "chapter:page" (spine index; 0 is the cover) or a bare page. */
#include <mupdf/fitz.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "style.h"
static void outline(fz_context *ctx, fz_outline *o, int d, int *n) {
    for (; o; o = o->next) { if (*n < 8) printf("%*s- %s\n", d*2, "", o->title); (*n)++; outline(ctx, o->down, d+1, n); }
}
int main(int argc, char **argv) {
    if (argc < 4) return 2;
    fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    fz_register_document_handlers(ctx);
    char css[4096];
    rd_user_css(RD_FACE_LITERATA, rd_font_dir(), css, sizeof css);
    fz_set_user_css(ctx, css);
    fz_document *doc = fz_open_document(ctx, argv[1]);
    fz_layout_document(ctx, doc, 758, 1024, atoi(argv[3]));
    int nch = fz_count_chapters(ctx, doc);
    printf("chapters %d pages %d\n", nch, fz_count_pages(ctx, doc));
    fz_outline *ol = fz_load_outline(ctx, doc); int n = 0; outline(ctx, ol, 0, &n); printf("outline entries %d\n", n);
    for (int i = 4; i < argc; i++) {
        int c = 0, p = 0;
        if (sscanf(argv[i], "%d:%d", &c, &p) != 2) { c = 0; p = atoi(argv[i]); }
        int cp = fz_count_chapter_pages(ctx, doc, c);
        printf("chapter %d has %d pages\n", c, cp);
        fz_page *pg = fz_load_chapter_page(ctx, doc, c, p);
        fz_pixmap *pix = fz_new_pixmap_from_page(ctx, pg, fz_identity, fz_device_gray(ctx), 0);
        char out[512]; snprintf(out, sizeof out, "%s-c%d-p%d.png", argv[2], c, p);
        fz_save_pixmap_as_png(ctx, pix, out);
        printf("wrote %s (%dx%d)\n", out, pix->w, pix->h);
        fz_drop_pixmap(ctx, pix); fz_drop_page(ctx, pg);
    }
    return 0;
}
