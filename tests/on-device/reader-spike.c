/*
 * reader-spike — throwaway MuPDF measurement program for the Kindle PW2
 * (kindling-reader Task 1, the GATE). Not part of the product.
 *
 *   reader-spike [--show] [--mode gl16|reagl|gc16] [--store-mb N]
 *                [--size PX] [--font-dir DIR] [--css FILE] [--turns N]
 *                [--start-chapter N] [--start-page N] [--pgm DIR] BOOK
 *
 * Prints one key=value per line on stdout; times are CLOCK_MONOTONIC ms.
 * Order of the measurements:
 *   open -> layout(758x1024, size) -> start page {start-chapter,
 *   start-page} (first_page_ms, page_fonts) -> N turns (fz_next_page +
 *   render [+ blit/refresh/wait with --show]) -> fz_count_chapter_pages
 *   for every chapter (chapter_layout_ms_max, paginate_ms = sum,
 *   total_pages) -> bookmark round trip (layout at size+16) -> VmHWM.
 * Chapters already laid out by the turns may be cached by MuPDF, so the
 * chapter pass can under-report for those; the max over a real novel is
 * what matters.
 *
 * refresh_submit_ms = blit + MXCFB_SEND_UPDATE returned (the panel starts
 * changing); refresh_ms = until WAIT_FOR_UPDATE_COMPLETE returned.
 *
 * Fonts: MuPDF 1.22's EPUB engine never calls the system-font callback
 * (html-font.c only knows @font-face and builtin fonts), so use a user CSS
 * with @font-face rules and absolute paths (fontface-*.css). --font-dir
 * still installs the fz_install_load_system_font_funcs callback mapping
 * "Literata"/"Inter" (+bold/italic) to DIR/<Family>-<Style>.ttf and logs
 * every request as font_request= (newer MuPDF versions do call it).
 * page_fonts= lists the fonts actually used on the start page.
 *
 * Only glibc <= 2.20 APIs (device kernel 3.0.35).
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <mupdf/fitz.h>

#include "kindle-eink.h"

#define SCREEN_W 758
#define SCREEN_H 1024
#define MAX_TURNS 1000

static const char *font_dir;

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static long vmhwm_kb(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    if (!f)
        return -1;
    while (fgets(line, sizeof line, f))
        if (strncmp(line, "VmHWM:", 6) == 0) {
            kb = strtol(line + 6, NULL, 10);
            break;
        }
    fclose(f);
    return kb;
}

/* ---- font callback ------------------------------------------------ */

static const char *families[] = {"Literata", "Inter"};
static const char *styles[] = {"Regular", "Bold", "Italic", "BoldItalic"};
static fz_font *font_cache[2][4];

static fz_font *load_system_font(fz_context *ctx, const char *name, int bold,
                                 int italic, int needs_exact_metrics)
{
    int st = (bold ? 1 : 0) + (italic ? 2 : 0);
    volatile int fam = -1;
    char path[4096];
    fz_font *font = NULL;
    size_t i;

    for (i = 0; i < sizeof families / sizeof families[0]; i++)
        if (strcasecmp(name, families[i]) == 0)
            fam = (int)i;
    if (fam < 0 || !font_dir) {
        printf("font_request=%s,bold=%d,italic=%d,exact=%d,result=none\n", name,
               bold, italic, needs_exact_metrics);
        fflush(stdout);
        return NULL;
    }
    if (font_cache[fam][st]) {
        printf("font_request=%s,bold=%d,italic=%d,exact=%d,result=cached\n",
               name, bold, italic, needs_exact_metrics);
        fflush(stdout);
        return fz_keep_font(ctx, font_cache[fam][st]);
    }
    snprintf(path, sizeof path, "%s/%s-%s.ttf", font_dir, families[fam],
             styles[st]);
    fz_var(font);
    fz_try(ctx)
        font = fz_new_font_from_file(ctx, NULL, path, 0, 0);
    fz_catch(ctx)
        font = NULL;
    printf("font_request=%s,bold=%d,italic=%d,exact=%d,result=%s\n", name, bold,
           italic, needs_exact_metrics, font ? path : "load-failed");
    fflush(stdout);
    if (font)
        font_cache[fam][st] = fz_keep_font(ctx, font);
    return font;
}

static fz_font *load_cjk_font(fz_context *ctx, const char *name, int ordering,
                              int serif)
{
    (void)ctx;
    printf("font_request_cjk=%s,ordering=%d,serif=%d,result=none\n", name,
           ordering, serif);
    return NULL;
}

static fz_font *load_fallback_font(fz_context *ctx, int script, int language,
                                   int serif, int bold, int italic)
{
    (void)ctx;
    printf("font_request_fallback=script=%d,language=%d,serif=%d,bold=%d,"
           "italic=%d,result=none\n",
           script, language, serif, bold, italic);
    return NULL;
}

/* ---- rendering ---------------------------------------------------- */

struct spike {
    fz_context *ctx;
    fz_document *doc;
    fz_pixmap *pix;
    kindle_fb_t *fb;
    kindle_refresh_mode_t mode;
    const char *pgm_dir;
    int pgm_written;
};

/* Load + render one page into the 758x1024 gray pixmap. Fixed-layout
 * pages are scaled to fit and centred. */
static void render(struct spike *s, fz_location loc)
{
    fz_context *ctx = s->ctx;
    fz_page *page = NULL;
    fz_device *dev = NULL;

    fz_var(page);
    fz_var(dev);
    fz_try(ctx)
    {
        fz_rect b;
        fz_matrix ctm;
        float sx, sy, sc;

        page = fz_load_chapter_page(ctx, s->doc, loc.chapter, loc.page);
        b = fz_bound_page(ctx, page);
        sx = SCREEN_W / (b.x1 - b.x0);
        sy = SCREEN_H / (b.y1 - b.y0);
        sc = sx < sy ? sx : sy;
        if (sc > 0.999f && sc < 1.001f)
            sc = 1;
        ctm = fz_translate(-b.x0, -b.y0);
        ctm = fz_concat(ctm, fz_scale(sc, sc));
        ctm = fz_concat(ctm, fz_translate((SCREEN_W - (b.x1 - b.x0) * sc) / 2,
                                          (SCREEN_H - (b.y1 - b.y0) * sc) / 2));
        fz_clear_pixmap_with_value(ctx, s->pix, 255);
        dev = fz_new_draw_device(ctx, fz_identity, s->pix);
        fz_run_page(ctx, page, dev, ctm, NULL);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx)
        fz_rethrow(ctx);
}

/* render() that logs instead of throwing; returns 1 on error. */
static int try_render(struct spike *s, fz_location loc)
{
    int failed = 0;
    fz_try(s->ctx)
        render(s, loc);
    fz_catch(s->ctx)
    {
        printf("turn_error=%d,%d:%s\n", loc.chapter, loc.page,
               fz_caught_message(s->ctx));
        failed = 1;
    }
    return failed;
}

static void maybe_pgm(struct spike *s)
{
    char path[4096];
    if (!s->pgm_dir || s->pgm_written >= 3)
        return;
    snprintf(path, sizeof path, "%s/page%d.pgm", s->pgm_dir, s->pgm_written + 1);
    fz_try(s->ctx)
        fz_save_pixmap_as_pnm(s->ctx, s->pix, path);
    fz_catch(s->ctx)
        printf("pgm_error=%s\n", fz_caught_message(s->ctx));
    s->pgm_written++;
}

/* Print the fonts (and char count) used on a page: page_fonts=name:n,...
 * Diagnostic for G5 (is Literata really used?); not timed. */
static void print_page_fonts(struct spike *s, fz_location loc)
{
    fz_context *ctx = s->ctx;
    fz_page *page = NULL;
    fz_stext_page *text = NULL;
    const char *names[16];
    int counts[16], n = 0, i;
    volatile int chars = 0;

    fz_var(page);
    fz_var(text);
    fz_try(ctx)
    {
        fz_stext_block *b;
        fz_stext_line *l;
        fz_stext_char *c;
        page = fz_load_chapter_page(ctx, s->doc, loc.chapter, loc.page);
        text = fz_new_stext_page_from_page(ctx, page, NULL);
        for (b = text->first_block; b; b = b->next) {
            if (b->type != FZ_STEXT_BLOCK_TEXT)
                continue;
            for (l = b->u.t.first_line; l; l = l->next)
                for (c = l->first_char; c; c = c->next) {
                    const char *nm = fz_font_name(ctx, c->font);
                    chars++;
                    for (i = 0; i < n; i++)
                        if (strcmp(names[i], nm) == 0)
                            break;
                    if (i < n)
                        counts[i]++;
                    else if (n < 16) {
                        names[n] = nm;
                        counts[n++] = 1;
                    }
                }
        }
        printf("page_chars=%d\npage_fonts=", chars);
        for (i = 0; i < n; i++)
            printf("%s%s:%d", i ? "," : "", names[i], counts[i]);
        printf("\n");
    }
    fz_always(ctx)
    {
        fz_drop_stext_page(ctx, text);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx)
        printf("page_fonts_error=%s\n", fz_caught_message(ctx));
}

/* 1 if the rendered page is all white. */
static int pixmap_blank(struct spike *s)
{
    const unsigned char *p = fz_pixmap_samples(s->ctx, s->pix);
    size_t i, n = (size_t)fz_pixmap_stride(s->ctx, s->pix) * SCREEN_H;
    for (i = 0; i < n; i++)
        if (p[i] != 255)
            return 0;
    return 1;
}

/* Blit + refresh + wait. *submit_ms = blit start until the
 * MXCFB_SEND_UPDATE ioctl returned (kindle_fb_refresh does not wait);
 * returns blit start until update-complete. */
static double show(struct spike *s, kindle_refresh_mode_t mode, double *submit_ms)
{
    kindle_rect_t r = {0, 0, SCREEN_W, SCREEN_H};
    double t0 = now_ms();
    kindle_fb_blit(s->fb, r, fz_pixmap_samples(s->ctx, s->pix));
    kindle_fb_refresh(s->fb, r, mode);
    *submit_ms = now_ms() - t0;
    kindle_fb_wait(s->fb);
    return now_ms() - t0;
}

static void print_stats(const char *key, double *v, int n)
{
    if (n <= 0)
        return;
    qsort(v, n, sizeof v[0], cmp_double);
    printf("%s_min=%.1f\n%s_median=%.1f\n%s_max=%.1f\n", key, v[0], key,
           v[n / 2], key, v[n - 1]);
}

struct opts {
    int show, size, turns, start_chapter, start_page;
    const char *book;
    const char *css;
};

static double turn_ms[MAX_TURNS], refresh_ms[MAX_TURNS], submit_ms[MAX_TURNS];

/* Every measurement; throws on MuPDF errors (caught in main). */
static void measure(struct spike *sp, const struct opts *o)
{
    int i, nturns = 0, nrefresh = 0, blank = 0, errors = 0;
    double t0, t1, sub;
    int chapters, ch, total_pages = 0, max_ch = -1, most_pages = -1, most_ch = -1;
    double ch_max = 0, paginate = 0;
    fz_location loc;

    fz_register_document_handlers(sp->ctx);
    if (font_dir)
        fz_install_load_system_font_funcs(sp->ctx, load_system_font,
                                          load_cjk_font, load_fallback_font);
    if (o->css)
        fz_set_user_css(sp->ctx, o->css);

    t0 = now_ms();
    sp->doc = fz_open_document(sp->ctx, o->book);
    t1 = now_ms();
    printf("open_ms=%.1f\n", t1 - t0);
    printf("reflowable=%d\n", fz_is_document_reflowable(sp->ctx, sp->doc));
    fflush(stdout);

    t0 = now_ms();
    fz_layout_document(sp->ctx, sp->doc, SCREEN_W, SCREEN_H, o->size);
    t1 = now_ms();
    printf("layout_ms=%.1f\n", t1 - t0);

    chapters = fz_count_chapters(sp->ctx, sp->doc);
    printf("chapters=%d\n", chapters);
    fflush(stdout);

    sp->pix = fz_new_pixmap(sp->ctx, fz_device_gray(sp->ctx), SCREEN_W, SCREEN_H,
                          NULL, 0);

    /* first_page_ms: the start location ({start_chapter, start_page}), i.e. what a
     * reader resuming there would pay. Chapter 0 is often just a cover. */
    if (o->start_chapter >= chapters)
        fz_throw(sp->ctx, FZ_ERROR_GENERIC, "--start-chapter %d >= chapters %d",
                 o->start_chapter, chapters);
    loc = fz_make_location(o->start_chapter, o->start_page);
    printf("start_location=%d,%d\n", o->start_chapter, o->start_page);
    t0 = now_ms();
    render(sp, loc);
    t1 = now_ms();
    printf("first_page_ms=%.1f\n", t1 - t0);
    printf("first_page_blank=%d\n", pixmap_blank(sp));
    print_page_fonts(sp, loc);
    maybe_pgm(sp);
    if (o->show) {
        double full = show(sp, KINDLE_REFRESH_GC16, &sub);
        printf("first_refresh_submit_ms=%.1f\nfirst_refresh_ms=%.1f\n", sub, full);
    }
    fflush(stdout);

    for (i = 0; i < o->turns; i++) {
        fz_location next;
        t0 = now_ms();
        next = fz_next_page(sp->ctx, sp->doc, loc);
        if (next.chapter == loc.chapter && next.page == loc.page)
            break; /* end of document */
        loc = next;
        if (try_render(sp, loc)) {
            errors++;
            continue; /* a broken page: logged, not timed */
        }
        t1 = now_ms();
        turn_ms[nturns++] = t1 - t0;
        blank += pixmap_blank(sp);
        maybe_pgm(sp);
        if (o->show) {
            refresh_ms[nrefresh] = show(sp, sp->mode, &sub);
            submit_ms[nrefresh++] = sub;
        }
    }
    printf("turns_done=%d\nturn_errors=%d\nturn_blank_pages=%d\n"
           "turn_last_location=%d,%d\n",
           nturns, errors, blank, loc.chapter, loc.page);
    print_stats("turn_ms", turn_ms, nturns);
    /* refresh_submit_ms: blit + MXCFB_SEND_UPDATE returned (the panel starts
     * changing); refresh_ms: until WAIT_FOR_UPDATE_COMPLETE returned. */
    print_stats("refresh_submit_ms", submit_ms, nrefresh);
    print_stats("refresh_ms", refresh_ms, nrefresh);
    fflush(stdout);

    for (ch = 0; ch < chapters; ch++) {
        int n;
        t0 = now_ms();
        n = fz_count_chapter_pages(sp->ctx, sp->doc, ch);
        t1 = now_ms();
        paginate += t1 - t0;
        total_pages += n;
        if (ch < 8)
            printf("chapter_pages_%d=%d\n", ch, n);
        if (n > most_pages) {
            most_pages = n;
            most_ch = ch;
        }
        if (t1 - t0 > ch_max) {
            ch_max = t1 - t0;
            max_ch = ch;
        }
    }
    printf("chapter_layout_ms_max=%.1f\nchapter_layout_max_chapter=%d\n"
           "chapter_pages_max=%d\nchapter_pages_max_chapter=%d\n"
           "paginate_ms=%.1f\ntotal_pages=%d\n",
           ch_max, max_ch, most_pages, most_ch, paginate, total_pages);
    fflush(stdout);

    if (fz_is_document_reflowable(sp->ctx, sp->doc) && chapters > 0) {
        fz_location mid, back;
        fz_bookmark mark;
        /* the middle page of the book (a middle *chapter* may be empty) */
        mid = fz_location_from_page_number(sp->ctx, sp->doc, total_pages / 2);
        mark = fz_make_bookmark(sp->ctx, sp->doc, mid);
        back = fz_lookup_bookmark(sp->ctx, sp->doc, mark);
        printf("bookmark_mark=%lld\nbookmark_same_layout=%d,%d\n",
               (long long)mark, back.chapter, back.page);
        t0 = now_ms();
        fz_layout_document(sp->ctx, sp->doc, SCREEN_W, SCREEN_H, o->size + 16);
        back = fz_lookup_bookmark(sp->ctx, sp->doc, mark);
        t1 = now_ms();
        printf("bookmark_from=%d,%d\nbookmark_to=%d,%d\nbookmark_relayout_ms=%.1f\n"
               "bookmark_roundtrip=%s\n",
               mid.chapter, mid.page, back.chapter, back.page, t1 - t0,
               back.chapter == mid.chapter ? "ok" : "FAIL");
    } else {
        printf("bookmark_roundtrip=n/a\n");
    }
}

/* The only setjmp point: keeps main()'s locals out of longjmp's way. */
static int run(struct spike *sp, const struct opts *o)
{
    int rc = 0;
    fz_try(sp->ctx)
        measure(sp, o);
    fz_catch(sp->ctx)
    {
        printf("error=%s\n", fz_caught_message(sp->ctx));
        rc = 1;
    }
    return rc;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: reader-spike [--show] [--mode gl16|reagl|gc16] "
            "[--store-mb N] [--size PX]\n"
            "                    [--font-dir DIR] [--css FILE] [--turns N] "
            "[--start-chapter N] [--start-page N]\n"
            "                    [--pgm DIR] BOOK\n");
    exit(2);
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long n;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    if (buf)
        buf[n] = 0;
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    int do_show = 0, size = 36, turns = 20, start_chapter = 0, start_page = 0, i;
    long store_mb = -1;
    const char *css_file = NULL, *book = NULL, *mode_name = "gl16";
    char *css = NULL;
    struct spike s;
    struct opts o;
    int rc = 0;

    memset(&s, 0, sizeof s);
    s.mode = KINDLE_REFRESH_GL16;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--show") == 0)
            do_show = 1;
        else if (strcmp(a, "--mode") == 0 && i + 1 < argc) {
            mode_name = argv[++i];
            if (strcmp(mode_name, "gl16") == 0)
                s.mode = KINDLE_REFRESH_GL16;
            else if (strcmp(mode_name, "reagl") == 0)
                s.mode = KINDLE_REFRESH_REAGL;
            else if (strcmp(mode_name, "gc16") == 0)
                s.mode = KINDLE_REFRESH_GC16;
            else
                usage();
        } else if (strcmp(a, "--store-mb") == 0 && i + 1 < argc)
            store_mb = atol(argv[++i]);
        else if (strcmp(a, "--size") == 0 && i + 1 < argc)
            size = atoi(argv[++i]);
        else if (strcmp(a, "--font-dir") == 0 && i + 1 < argc)
            font_dir = argv[++i];
        else if (strcmp(a, "--css") == 0 && i + 1 < argc)
            css_file = argv[++i];
        else if (strcmp(a, "--start-chapter") == 0 && i + 1 < argc)
            start_chapter = atoi(argv[++i]);
        else if (strcmp(a, "--start-page") == 0 && i + 1 < argc)
            start_page = atoi(argv[++i]);
        else if (strcmp(a, "--turns") == 0 && i + 1 < argc)
            turns = atoi(argv[++i]);
        else if (strcmp(a, "--pgm") == 0 && i + 1 < argc)
            s.pgm_dir = argv[++i];
        else if (a[0] == '-')
            usage();
        else if (!book)
            book = a;
        else
            usage();
    }
    if (!book || size <= 0 || turns < 0 || start_chapter < 0 ||
        start_page < 0)
        usage();
    if (turns > MAX_TURNS)
        turns = MAX_TURNS;

    printf("book=%s\nmupdf_version=%s\nsize=%d\nmode=%s\nshow=%d\nstore_mb=%ld\n"
           "font_dir=%s\ncss=%s\nturns=%d\nstart_chapter=%d\nstart_page=%d\n",
           book, FZ_VERSION, size, mode_name, do_show, store_mb,
           font_dir ? font_dir : "-", css_file ? css_file : "-", turns,
           start_chapter, start_page);
    fflush(stdout);

    s.ctx = fz_new_context(NULL, NULL,
                           store_mb >= 0 ? (size_t)store_mb << 20
                                         : FZ_STORE_DEFAULT);
    if (!s.ctx) {
        printf("error=cannot create context\n");
        return 1;
    }
    if (css_file) {
        css = read_file(css_file);
        if (!css) {
            printf("error=cannot read css %s: %s\n", css_file, strerror(errno));
            return 1;
        }
    }

    if (do_show) {
        s.fb = kindle_fb_open();
        if (!s.fb) {
            printf("error=kindle_fb_open: %s\n", strerror(errno));
            return 1;
        }
    }

    o.show = do_show;
    o.size = size;
    o.turns = turns;
    o.start_chapter = start_chapter;
    o.start_page = start_page;
    o.book = book;
    o.css = css;
    rc = run(&s, &o);

    printf("vmhwm_kb=%ld\n", vmhwm_kb());
    fflush(stdout);

    fz_drop_pixmap(s.ctx, s.pix);
    fz_drop_document(s.ctx, s.doc);
    for (i = 0; i < 8; i++)
        fz_drop_font(s.ctx, font_cache[i / 4][i % 4]);
    fz_drop_context(s.ctx);
    free(css);
    if (s.fb)
        kindle_fb_close(s.fb);
    return rc;
}
