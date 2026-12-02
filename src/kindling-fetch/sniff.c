/* kindling-fetch: the real type of a downloaded file (see sniff.h). Reads
 * only with pread and bounds-checks every offset a ZIP claims against the
 * file size, so a cut or hostile file is FK_T_NONE, never a read past it. */
#define _GNU_SOURCE
#include "sniff.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define HEAD_MAX 4096
#define EOCD_LEN 22
#define CDH_LEN 46          /* central directory file header */
#define LFH_LEN 30          /* local file header */
#define ZIP_NAME_MAX 1024
#define CD_MAX (16u << 20)  /* a central directory bigger than this is not a book */

static const char EPUB_MT[] = "application/epub+zip";

static unsigned u16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Exactly len bytes at off, or -1. */
static int read_at(int fd, void *buf, size_t len, off_t off)
{
    size_t got = 0;
    while (got < len) {
        ssize_t r = pread(fd, (char *)buf + got, len - got, off + (off_t)got);
        if (r <= 0)
            return -1;
        got += (size_t)r;
    }
    return 0;
}

static int ends_with_ci(const char *s, size_t n, const char *suf)
{
    size_t k = strlen(suf);
    return n >= k && !strncasecmp(s + n - k, suf, k);
}

static int is_image(const char *s, size_t n)
{
    return ends_with_ci(s, n, ".jpg") || ends_with_ci(s, n, ".jpeg") || ends_with_ci(s, n, ".png") ||
           ends_with_ci(s, n, ".gif") || ends_with_ci(s, n, ".webp");
}

static int name_is(const char *s, size_t n, const char *want)
{
    return n == strlen(want) && !memcmp(s, want, n);
}

/* The stored (method 0) "mimetype" entry holds exactly application/epub+zip. */
static int mimetype_ok(int fd, off_t size, off_t cd_off, const unsigned char *h)
{
    if (u16(h + 10) != 0 || u32(h + 20) != sizeof EPUB_MT - 1 || u32(h + 24) != sizeof EPUB_MT - 1)
        return 0;
    off_t lo = (off_t)u32(h + 42);
    unsigned char l[LFH_LEN];
    if (lo + LFH_LEN > cd_off || read_at(fd, l, sizeof l, lo) < 0 || memcmp(l, "PK\3\4", 4) ||
        u16(l + 8) != 0)
        return 0;
    off_t data = lo + LFH_LEN + (off_t)u16(l + 26) + (off_t)u16(l + 28);
    char mt[sizeof EPUB_MT - 1];
    if (data + (off_t)sizeof mt > cd_off || data + (off_t)sizeof mt > size ||
        read_at(fd, mt, sizeof mt, data) < 0)
        return 0;
    return !memcmp(mt, EPUB_MT, sizeof mt);
}

static fk_type_t sniff_zip(int fd, off_t size)
{
    if (size < EOCD_LEN + LFH_LEN)
        return FK_T_NONE;
    /* the end record: in the last 64 KiB + 22 bytes (a comment is at most 65535) */
    size_t tail = (size_t)(size < 65535 + EOCD_LEN ? size : 65535 + EOCD_LEN);
    unsigned char *t = malloc(tail);
    if (!t || read_at(fd, t, tail, size - (off_t)tail) < 0) {
        free(t);
        return FK_T_NONE;
    }
    long e = -1;
    for (long i = (long)tail - EOCD_LEN; i >= 0; i--)
        if (!memcmp(t + i, "PK\5\6", 4) && (size_t)i + EOCD_LEN + u16(t + i + 20) <= tail) {
            e = i;
            break;
        }
    unsigned char eocd[EOCD_LEN];
    if (e >= 0)
        memcpy(eocd, t + e, EOCD_LEN);
    free(t);
    if (e < 0)
        return FK_T_NONE;
    off_t eocd_off = size - (off_t)tail + e;
    unsigned entries = u16(eocd + 10);
    uint32_t cd_size = u32(eocd + 12), cd_off32 = u32(eocd + 16);
    /* one disk only; 0xffff / 0xffffffff mean ZIP64: not for us */
    if (u16(eocd + 4) || u16(eocd + 6) || u16(eocd + 8) != entries || entries == 0 ||
        entries == 0xffff || cd_off32 == 0xffffffffu || cd_size > CD_MAX)
        return FK_T_NONE;
    off_t cd_off = (off_t)cd_off32;
    if (cd_off + (off_t)cd_size > eocd_off || (size_t)cd_size < (size_t)entries * CDH_LEN)
        return FK_T_NONE;
    unsigned char *cd = malloc(cd_size ? cd_size : 1);
    if (!cd || read_at(fd, cd, cd_size, cd_off) < 0) {
        free(cd);
        return FK_T_NONE;
    }
    int has_mt = 0, has_container = 0, has_ct = 0, has_fdseq = 0, images = 0, others = 0, bad = 0;
    size_t p = 0;
    for (unsigned i = 0; i < entries && !bad; i++) {
        if (p + CDH_LEN > cd_size || memcmp(cd + p, "PK\1\2", 4)) {
            bad = 1;
            break;
        }
        const unsigned char *h = cd + p;
        size_t nl = u16(h + 28), xl = u16(h + 30), cl = u16(h + 32);
        if (nl == 0 || nl > ZIP_NAME_MAX || p + CDH_LEN + nl + xl + cl > cd_size ||
            (off_t)u32(h + 42) + LFH_LEN > cd_off) {
            bad = 1;
            break;
        }
        const char *name = (const char *)h + CDH_LEN;
        if (name_is(name, nl, "mimetype"))
            has_mt = mimetype_ok(fd, size, cd_off, h);
        else if (name_is(name, nl, "META-INF/container.xml"))
            has_container = 1;
        if (name_is(name, nl, "[Content_Types].xml"))
            has_ct = 1;
        if (ends_with_ci(name, nl, ".fdseq"))
            has_fdseq = 1;
        if (name[nl - 1] == '/' || (nl == 13 && !strncasecmp(name, "ComicInfo.xml", 13)))
            ; /* folders and comic metadata don't count */
        else if (is_image(name, nl))
            images++;
        else
            others++;
        p += CDH_LEN + nl + xl + cl;
    }
    free(cd);
    if (bad)
        return FK_T_NONE;
    if (has_mt && has_container)
        return FK_T_EPUB;
    if (has_ct && has_fdseq)
        return FK_T_XPS;
    if (images > 0 && others == 0)
        return FK_T_CBZ;
    return FK_T_NONE;
}

fk_type_t fk_sniff_fd(int fd)
{
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
        return FK_T_NONE;
    unsigned char h[HEAD_MAX + 1];
    size_t n = (size_t)(st.st_size < HEAD_MAX ? st.st_size : HEAD_MAX);
    if (read_at(fd, h, n, 0) < 0)
        return FK_T_NONE;
    h[n] = 0;
    if (n >= 4 && !memcmp(h, "PK\3\4", 4))
        return sniff_zip(fd, st.st_size);
    /* PDF: "%PDF-" early, with nothing markup-like before it (a login page
     * that mentions %PDF- is not a PDF) */
    const unsigned char *pdf = memmem(h, n < 1024 ? n : 1024, "%PDF-", 5);
    if (pdf && !memchr(h, '<', (size_t)(pdf - h)))
        return FK_T_PDF;
    /* FB2: [BOM] [blanks] <?xml ... <FictionBook */
    const unsigned char *x = h;
    if (n >= 3 && !memcmp(x, "\xef\xbb\xbf", 3))
        x += 3;
    while (x < h + n && (*x == ' ' || *x == '\t' || *x == '\r' || *x == '\n'))
        x++;
    if ((size_t)(h + n - x) >= 5 && !memcmp(x, "<?xml", 5)) {
        const unsigned char *fb = memmem(x, (size_t)(h + n - x), "<FictionBook", 12);
        if (fb && fb + 12 < h + n && strchr(" \t\r\n>/", fb[12]))
            return FK_T_FB2;
    }
    return FK_T_NONE;
}

const char *fk_type_ext(fk_type_t t)
{
    switch (t) {
    case FK_T_EPUB: return "epub";
    case FK_T_PDF: return "pdf";
    case FK_T_CBZ: return "cbz";
    case FK_T_FB2: return "fb2";
    case FK_T_XPS: return "xps";
    default: return NULL;
    }
}
