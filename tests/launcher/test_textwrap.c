/* Host tests: textwrap.c (sanitize, wrap to a width). */
#define _GNU_SOURCE
#include "textwrap.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (strcmp(th_x, th_y) != 0) {                                           \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: \"%s\" vs \"%s\"\n",     \
                    __FILE__, __LINE__, th_x, th_y);                             \
        }                                                                        \
    } while (0)

/* 10 px per byte */
static int width10(void *ctx, const char *s, size_t len)
{
    (void)ctx;
    (void)s;
    return (int)len * 10;
}

static const char *cur;
static kl_lines_t lines;

static const char *L(int i)
{
    static char b[8][256];
    static int k;
    k = (k + 1) % 8;
    if (i < 0 || i >= lines.n)
        return "<none>";
    size_t len = lines.v[i].len < 255 ? lines.v[i].len : 255;
    memcpy(b[k], cur + lines.v[i].off, len);
    b[k][len] = '\0';
    return b[k];
}

static int wrap(const char *s, int max_w)
{
    kl_lines_free(&lines);
    cur = s;
    return kl_wrap_text(s, strlen(s), max_w, width10, NULL, &lines);
}

static void test_wrap_words(void)
{
    CHECK_EQ_INT(wrap("hello world foo", 60), 0);
    CHECK_EQ_INT(lines.n, 3);
    CHECK_EQ_STR(L(0), "hello");
    CHECK_EQ_STR(L(1), "world");
    CHECK_EQ_STR(L(2), "foo");
    CHECK_EQ_INT(wrap("ab cd ef", 50), 0);
    CHECK_EQ_INT(lines.n, 2);
    CHECK_EQ_STR(L(0), "ab cd");
    CHECK_EQ_STR(L(1), "ef");
    /* space runs at a break are dropped from both lines */
    CHECK_EQ_INT(wrap("aaaa    bbbb", 60), 0);
    CHECK_EQ_INT(lines.n, 2);
    CHECK_EQ_STR(L(0), "aaaa");
    CHECK_EQ_STR(L(1), "bbbb");
}

static void test_wrap_long_word(void)
{
    CHECK_EQ_INT(wrap("abcdefghijklmno", 60), 0);
    CHECK_EQ_INT(lines.n, 3);
    CHECK_EQ_STR(L(0), "abcdef");
    CHECK_EQ_STR(L(1), "ghijkl");
    CHECK_EQ_STR(L(2), "mno");
}

static void test_wrap_blank_lines(void)
{
    CHECK_EQ_INT(wrap("a\n\nb", 60), 0);
    CHECK_EQ_INT(lines.n, 3);
    CHECK_EQ_STR(L(0), "a");
    CHECK_EQ_STR(L(1), "");
    CHECK_EQ_STR(L(2), "b");
    CHECK_EQ_INT(wrap("x\n", 60), 0);
    CHECK_EQ_INT(lines.n, 1);
    CHECK_EQ_STR(L(0), "x");
    CHECK_EQ_INT(wrap("", 60), 0);
    CHECK_EQ_INT(lines.n, 0);
}

static void test_wrap_utf8(void)
{
    const char *s = "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"; /* ééééééé */
    CHECK_EQ_INT(wrap(s, 30), 0);
    CHECK(lines.n > 1);
    char joined[64] = "";
    for (int i = 0; i < lines.n; i++) {
        CHECK_EQ_INT(lines.v[i].len % 2, 0);
        CHECK(lines.v[i].len > 0);
        strcat(joined, L(i));
    }
    CHECK_EQ_STR(joined, s);
}

static void test_wrap_tiny_width(void)
{
    CHECK_EQ_INT(wrap("abc", 5), 0);
    CHECK_EQ_INT(lines.n, 3);
    CHECK_EQ_STR(L(0), "a");
    CHECK_EQ_STR(L(2), "c");
}

static void test_sanitize(void)
{
    char s[] = "a\tb\rc\x01\n";
    size_t n = kl_text_sanitize(s, 7);
    CHECK_EQ_INT(n, 6);
    s[n] = '\0';
    CHECK_EQ_STR(s, "a bc?\n");
    char d[] = "x\x7fy";
    CHECK_EQ_INT(kl_text_sanitize(d, 3), 3);
    CHECK_EQ_STR(d, "x?y");
}

static void test_wrap_big(void)
{
    size_t len = 65536;
    char *s = malloc(len + 1);
    for (size_t i = 0; i < len; i++)
        s[i] = "word "[i % 5];
    s[len] = '\0';
    kl_lines_free(&lines);
    cur = s;
    CHECK_EQ_INT(kl_wrap_text(s, len, 60, width10, NULL, &lines), 0);
    CHECK(lines.n * 6 >= 65536 / 5);
    kl_lines_free(&lines);
    CHECK_EQ_INT(lines.n, 0);
    free(s);
}

int main(void)
{
    printf("test_textwrap\n");
    RUN(test_wrap_words);
    RUN(test_wrap_long_word);
    RUN(test_wrap_blank_lines);
    RUN(test_wrap_utf8);
    RUN(test_wrap_tiny_width);
    RUN(test_sanitize);
    RUN(test_wrap_big);
    kl_lines_free(&lines);
    return TEST_SUMMARY("test_textwrap");
}
