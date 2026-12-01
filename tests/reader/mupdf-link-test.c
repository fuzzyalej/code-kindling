/*
 * mupdf-link-test — proves the reader's link line: libkindle-eink (FreeType
 * text) + MuPDF's libmupdf/libmupdf-third, which carries MuPDF's bundled
 * FreeType. No -lfreetype: libkindle-eink's FT_* calls resolve to the
 * bundled FreeType, so the program contains exactly one FreeType.
 *
 *   mupdf-link-test FONT.ttf BOOK.epub [DOC.pdf]
 *
 * Host: `make test-mupdf-link` (host-mupdf). Target: cross-compiled with the
 * flags in package/kindling-mupdf/README.md (link check only, not run).
 * Prints key=value lines and "mupdf-link-test: ok"; exit 1 on any failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <mupdf/ucdn.h>

#include "kindle-eink.h"

#define W 758
#define H 1024

static int failures;

static void check(int ok, const char *what)
{
    printf("%s=%s\n", what, ok ? "ok" : "FAIL");
    if (!ok)
        failures++;
}

static int dark_pixels(const unsigned char *p, int w, int h, int stride)
{
    int n = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (p[y * stride + x] < 128)
                n++;
    return n;
}

/* FreeType as linked into this program (bundled 2.13.0 vs system 2.13.3). */
static void freetype_version(void)
{
    FT_Library lib;
    FT_Int a, b, c;
    if (FT_Init_FreeType(&lib)) {
        check(0, "ft_init");
        return;
    }
    FT_Library_Version(lib, &a, &b, &c);
    printf("freetype_runtime=%d.%d.%d\n", a, b, c);
    FT_Done_FreeType(lib);
}

static void kindle_text(const char *font_path)
{
    static uint8_t buf[W * H];
    memset(buf, 0xff, sizeof buf);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, W, buf);
    kindle_font_t *font = kindle_font_load(font_path, 32);
    check(fb && font, "kindle_font_load");
    if (fb && font) {
        kindle_fb_text(fb, 10, 10, "Kindling reader", font, 0);
        int n = dark_pixels(buf, W, H, W);
        printf("kindle_text_dark_pixels=%d\n", n);
        check(n > 100, "kindle_fb_text");
    }
    if (font)
        kindle_font_free(font);
    if (fb)
        kindle_fb_close(fb);
}

static void mupdf_fonts(fz_context *ctx)
{
    int len = 0, index = 0;
    check(fz_lookup_builtin_font(ctx, "Times", 0, 0, &len) != NULL, "base14_times");
    check(fz_lookup_builtin_font(ctx, "Charis SIL", 0, 0, &len) != NULL, "sil_charis");
    check(fz_lookup_cjk_font(ctx, FZ_ADOBE_JAPAN, &len, &index) == NULL, "cjk_dropped");
    check(fz_lookup_noto_font(ctx, UCDN_SCRIPT_ARABIC, 0, &len, &index) == NULL, "noto_dropped");
}

static void mupdf_epub(fz_context *ctx, const char *path)
{
    fz_document *doc = NULL;
    fz_pixmap *pix = NULL;
    fz_var(doc);
    fz_var(pix);
    fz_try(ctx) {
        doc = fz_open_document(ctx, path);
        fz_layout_document(ctx, doc, W, H, 12);
        int pages = fz_count_pages(ctx, doc);
        printf("epub_pages=%d\n", pages);
        check(pages > 1, "fz_open_document");
        /* First page with text (Gutenberg-style blank chapter openings). */
        int best = 0;
        for (int i = 0; i < pages && i < 4 && best < 1000; i++) {
            fz_drop_pixmap(ctx, pix);
            pix = NULL;
            pix = fz_new_pixmap_from_page_number(ctx, doc, i, fz_identity,
                                                 fz_device_gray(ctx), 0);
            int n = dark_pixels(fz_pixmap_samples(ctx, pix), fz_pixmap_width(ctx, pix),
                                fz_pixmap_height(ctx, pix), fz_pixmap_stride(ctx, pix));
            if (n > best)
                best = n;
        }
        printf("epub_dark_pixels=%d\n", best);
        check(best > 1000, "epub_render");
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
        fz_drop_document(ctx, doc);
    }
    fz_catch(ctx) {
        printf("epub_error=%s\n", fz_caught_message(ctx));
        check(0, "fz_open_document");
    }
}

static void mupdf_pdf(fz_context *ctx, const char *path)
{
    fz_document *doc = NULL;
    fz_var(doc);
    fz_try(ctx) {
        doc = fz_open_document(ctx, path);
        pdf_document *pdf = pdf_specifics(ctx, doc);
        check(pdf != NULL, "pdf_open");
        if (pdf) {
            pdf_enable_js(ctx, pdf);
            check(!pdf_js_supported(ctx, pdf), "js_disabled");
        }
    }
    fz_always(ctx)
        fz_drop_document(ctx, doc);
    fz_catch(ctx) {
        printf("pdf_error=%s\n", fz_caught_message(ctx));
        check(0, "pdf_open");
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s FONT.ttf BOOK.epub [DOC.pdf]\n", argv[0]);
        return 2;
    }
    printf("mupdf_version=%s\n", FZ_VERSION);
    freetype_version();
    kindle_text(argv[1]);

    fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    if (!ctx) {
        fprintf(stderr, "cannot create MuPDF context\n");
        return 1;
    }
    fz_register_document_handlers(ctx);
    mupdf_fonts(ctx);
    mupdf_epub(ctx, argv[2]);
    if (argc > 3)
        mupdf_pdf(ctx, argv[3]);
    fz_drop_context(ctx);

    /* kindle_text again: the bundled FreeType still works after MuPDF used it. */
    kindle_text(argv[1]);

    if (failures) {
        printf("mupdf-link-test: %d FAILED\n", failures);
        return 1;
    }
    printf("mupdf-link-test: ok\n");
    return 0;
}
