/* Host tests: kindling-fetch's shared pieces (result lines, field cleaning,
 * source table and sources.txt, book languages, URL helpers, User-Agent,
 * adapter registry). Never touches the network. */
#define _GNU_SOURCE
#include "adapter.h"
#include "fetch.h"
#include "result.h"
#include "srctab.h"
#include "url.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_result_roundtrip(void)
{
    char line[2048];
    fk_result_t q;
    fk_result_t r = {"gutenberg", "Pride and Prejudice", "Austen, Jane", "en", "epub",
                     "https://www.gutenberg.org/cache/epub/1342/pg1342.epub", "A novel.", "1342"};
    CHECK(fk_result_format(&r, line, sizeof line) == 0);
    CHECK(!strcmp(line, "gutenberg\tPride and Prejudice\tAusten, Jane\ten\tepub\t"
                        "https://www.gutenberg.org/cache/epub/1342/pg1342.epub\tA novel.\t1342\n"));
    CHECK(fk_result_parse(line, &q) == 0 && !strcmp(q.author, "Austen, Jane") && !strcmp(q.id, "1342"));
    CHECK(!strcmp(q.source, "gutenberg") && !strcmp(q.url, r.url) && !strcmp(q.summary, "A novel."));
    CHECK(fk_result_parse("a\tb\tc\n", &q) == -1);                      /* 3 fields */
    CHECK(fk_result_parse("a\tb\tc\td\te\tf\tg\th\ti\n", &q) == -1);    /* 9 fields */
    /* no trailing newline, empty fields */
    CHECK(fk_result_parse("wikisource\tT\t\tes\tepub\thttps://x/\t\tes:T", &q) == 0 &&
          !strcmp(q.author, "") && !strcmp(q.id, "es:T") && !strcmp(q.lang, "es"));
    /* a field longer than its buffer: refused, not cut */
    char lng[400];
    memset(lng, 'x', sizeof lng - 1);
    lng[sizeof lng - 1] = 0;
    snprintf(line, sizeof line, "gutenberg\t%s\ta\ten\tepub\tu\ts\t1\n", lng);
    CHECK(fk_result_parse(line, &q) == -1);
    /* format: too small a buffer */
    CHECK(fk_result_format(&r, line, 20) == -1);
}

static void test_result_fields_cleaned(void)
{
    fk_result_t r;
    memset(&r, 0, sizeof r);
    fk_field_set(r.title, sizeof r.title, "Tab\there\r\nnew  line\x01", 20);
    CHECK(!strcmp(r.title, "Tab here new line"));
    char big[600];
    memset(big, 0, sizeof big);
    for (int i = 0; i < 299; i++)
        memcpy(big + 2 * i, "\xc3\xa9", 2);
    fk_field_set(r.title, sizeof r.title, big, strlen(big));
    CHECK(strlen(r.title) < 256 && strlen(r.title) % 2 == 0); /* cut between é's */
    CHECK(strlen(r.title) >= 254);
    fk_field_set(r.author, sizeof r.author, "bad \xff byte", 10);
    CHECK(!strcmp(r.author, "bad ? byte"));
    /* leading/trailing blanks, DEL, a truncated sequence at the end */
    fk_field_set(r.author, sizeof r.author, "  a\x7f b \xc3", 8);
    CHECK(!strcmp(r.author, "a b ?"));
    /* overlong encoding and a surrogate are invalid */
    fk_field_set(r.author, sizeof r.author, "\xc0\xaf|\xed\xa0\x80", 6);
    CHECK(strchr(r.author, '/') == NULL && strstr(r.author, "\xed\xa0") == NULL);
    /* in place on a NUL-terminated string; 4-byte sequence kept */
    char s[32] = " x\ty \xf0\x9f\x93\x9a ";
    fk_field_clean(s, sizeof s);
    CHECK(!strcmp(s, "x y \xf0\x9f\x93\x9a"));
    /* cut does not split a 4-byte sequence: max 6 -> "ab" + nothing */
    char t[16] = "ab\xf0\x9f\x93\x9a";
    fk_field_clean(t, 6);
    CHECK(!strcmp(t, "ab"));
    /* a hostile title survives the line format */
    fk_result_t h = {"gutenberg", "", "", "", "epub", "https://x/a.epub", "", "1"};
    fk_field_set(h.title, sizeof h.title, "../a\tb\nc", 8);
    char line[2048];
    fk_result_t q;
    CHECK(fk_result_format(&h, line, sizeof line) == 0 && fk_result_parse(line, &q) == 0);
    CHECK(!strcmp(q.title, "../a b c"));
}

static void test_line_kind(void)
{
    char src[16];
    int v = -1;
    CHECK(fk_line_kind("#done\twikisource\t7\n", src, &v) == FK_LINE_DONE && !strcmp(src, "wikisource") && v == 7);
    CHECK(fk_line_kind("#fail\tarchive\t11\n", src, &v) == FK_LINE_FAIL && v == 11);
    CHECK(!strcmp(src, "archive"));
    CHECK(fk_line_kind("#progress 5\n", src, &v) == FK_LINE_OTHER);
    CHECK(fk_line_kind("#done\tarchive\n", src, &v) == FK_LINE_OTHER);
    CHECK(fk_line_kind("#done\tarchive\tx\n", src, &v) == FK_LINE_OTHER);
    CHECK(fk_line_kind("#fail\taveryveryverylongsourceid\t10\n", src, &v) == FK_LINE_OTHER);
    CHECK(fk_line_kind("gutenberg\tT\tA\ten\tepub\tu\ts\t1\n", src, &v) == FK_LINE_RESULT);
    CHECK(fk_line_kind("gutenberg\tT\n", src, &v) == FK_LINE_OTHER);
    CHECK(fk_line_kind("", src, &v) == FK_LINE_OTHER);
}

static void test_lang_wanted(void)
{
    const char codes[2][3] = {"en", "es"};
    CHECK(fk_lang_wanted("es", codes, 2) && fk_lang_wanted("", codes, 2) && !fk_lang_wanted("de", codes, 2));
    CHECK(!fk_lang_wanted("e", codes, 2) && !fk_lang_wanted("esp", codes, 2));
}

static void test_format_rank(void)
{
    CHECK(fk_format_rank("epub") < fk_format_rank("fb2") && fk_format_rank("fb2") < fk_format_rank("pdf")
          && fk_format_rank("pdf") < fk_format_rank("cbz") && fk_format_rank("mobi") == -1);
    CHECK(fk_format_rank("epub") == 0 && fk_format_rank("xps") == 4 && fk_format_rank("") == -1);
}

static void test_sources_table(void)
{
    CHECK(fk_nsources == 8 && !strcmp(fk_sources[0].id, "gutenberg") && !strcmp(fk_sources[2].id, "elejandria"));
    CHECK(fk_nsources <= FK_SRC_MAX);
    CHECK(fk_sources[fk_source_index("arxiv")].on_default == 0);
    CHECK(fk_sources[fk_source_index("standardebooks")].can_search == 0);
    CHECK(fk_sources[fk_source_index("unglueit")].can_search == 0);
    CHECK(fk_source_index("nope") == -1 && fk_source_index("") == -1);
    static const char *order[] = {"gutenberg", "wikisource", "elejandria", "wikipedia",
                                  "archive", "arxiv", "standardebooks", "unglueit"};
    for (int i = 0; i < 8; i++)
        CHECK(!strcmp(fk_sources[i].id, order[i]) && fk_source_index(order[i]) == i);
    CHECK(!strcmp(fk_sources[0].label, "Gutenberg") && !strcmp(fk_sources[0].list_ids[0], "popular")
          && fk_sources[0].list_ids[1] == NULL);
    CHECK(!strcmp(fk_sources[6].list_ids[0], "new") && !strcmp(fk_sources[7].list_names[0], "Free books"));
    CHECK(fk_sources[1].list_ids[0] == NULL);
    /* every source has an adapter (placeholders until streams A/B) */
    for (int i = 0; i < fk_nsources; i++) {
        const fk_adapter_t *a = fk_adapter_find(fk_sources[i].id);
        CHECK(a != NULL && a && !strcmp(a->id, fk_sources[i].id));
    }
    CHECK(fk_adapter_find("nope") == NULL);
}

static char dir[256];

static void test_sources_file(void)
{
    char path[300], tmp[320];
    int on[FK_SRC_MAX], on2[FK_SRC_MAX];
    snprintf(path, sizeof path, "%s/sources.txt", dir);
    CHECK(fk_sources_load(path, on) == 0);                  /* missing -> defaults */
    for (int i = 0; i < fk_nsources; i++)
        CHECK(on[i] == fk_sources[i].on_default);
    FILE *f = fopen(path, "w");
    if (!f) {
        CHECK(0);
        return;
    }
    fputs("elejandria off\n# x\nbogus on\ngarbage\narxiv on\n  wikipedia   off  \n\ngutenberg maybe\n", f);
    fclose(f);
    CHECK(fk_sources_load(path, on) == 0);
    CHECK(on[fk_source_index("elejandria")] == 0 && on[fk_source_index("arxiv")] == 1 &&
          on[fk_source_index("gutenberg")] == 1 && on[fk_source_index("wikipedia")] == 0);
    CHECK(fk_sources_save(path, on) == 0);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    CHECK(access(tmp, F_OK) != 0);
    CHECK(fk_sources_load(path, on2) == 0 && !memcmp(on, on2, sizeof(int) * (size_t)fk_nsources));
    /* the saved file lists all 8 ids in table order */
    f = fopen(path, "r");
    char line[128];
    int k = 0, hdr = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (line[0] == '#') {
            hdr = 1;
            continue;
        }
        char id[32], st[8];
        if (sscanf(line, "%31s %7s", id, st) == 2) {
            CHECK(k < fk_nsources && !strcmp(id, fk_sources[k].id));
            CHECK(!strcmp(st, on[k] ? "on" : "off"));
            k++;
        }
    }
    if (f)
        fclose(f);
    CHECK(k == 8 && hdr);
    /* save into a missing directory: -1 */
    char bad[320];
    snprintf(bad, sizeof bad, "%s/nodir/sources.txt", dir);
    CHECK(fk_sources_save(bad, on) == -1);
    unlink(path);
}

static void test_langs_parse(void)
{
    char c[8][3];
    CHECK(fk_langs_parse("en,es", c, 8) == 2 && !strcmp(c[1], "es"));
    CHECK(fk_langs_parse("es,xx,es,FR", c, 8) == 1); /* unknown, duplicate, upper case dropped */
    CHECK(!strcmp(c[0], "es"));
    CHECK(fk_langs_parse("", c, 8) == 0);
    CHECK(fk_langs_parse("en,es,fr,de,it,pt", c, 3) == 3 && !strcmp(c[2], "fr"));
    CHECK(fk_langs_parse(" pt , de,", c, 8) == 2 && !strcmp(c[0], "pt") && !strcmp(c[1], "de"));
    CHECK(fk_langs_parse(FK_LANGS_DEFAULT, c, 8) == 2);
    CHECK(fk_nbook_langs == 6 && !strcmp(fk_book_langs[0].code, "en") && !strcmp(fk_book_langs[5].name, "Portuguese"));
}

static void test_url(void)
{
    char o[256];
    CHECK(fk_url_encode("jane austen & co/é", o, sizeof o) == 0 && !strcmp(o, "jane%20austen%20%26%20co%2F%C3%A9"));
    CHECK(fk_url_encode("A-z_0.9~", o, sizeof o) == 0 && !strcmp(o, "A-z_0.9~"));
    CHECK(fk_url_encode("é", o, 6) == -1 && fk_url_encode("é", o, 7) == 0);
    CHECK(fk_url_host("https://en.wikisource.org/w/api.php?x=1", o, sizeof o) == 0 && !strcmp(o, "en.wikisource.org"));
    CHECK(fk_url_host("https://archive.org", o, sizeof o) == 0 && !strcmp(o, "archive.org"));
    CHECK(fk_url_host("https://user@h.org:443/x", o, sizeof o) == 0 && !strcmp(o, "h.org"));
    CHECK(fk_url_host("no scheme", o, sizeof o) == -1 && fk_url_host("https:///x", o, sizeof o) == -1);
    CHECK(fk_url_title("Don Quijote de la Mancha", o, sizeof o) == 0 && !strcmp(o, "Don_Quijote_de_la_Mancha"));
    CHECK(fk_url_title("Niebla (Unamuno)/1", o, sizeof o) == 0 && !strcmp(o, "Niebla_%28Unamuno%29%2F1"));
}

static void test_user_agent(void)
{
    CHECK(!strncmp(fk_user_agent(), "CodeKindling/", 13) && strstr(fk_user_agent(), "(+https://github.com/fuzzyalej/code-kindling)"));
    CHECK(strchr(fk_user_agent(), '\n') == NULL);
}

int main(void)
{
    snprintf(dir, sizeof dir, "%s/fk-core-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(dir))
        return 1;
    printf("test_core\n");
    RUN(test_result_roundtrip);
    RUN(test_result_fields_cleaned);
    RUN(test_line_kind);
    RUN(test_lang_wanted);
    RUN(test_format_rank);
    RUN(test_sources_table);
    RUN(test_sources_file);
    RUN(test_langs_parse);
    RUN(test_url);
    RUN(test_user_agent);
    rmdir(dir);
    return TEST_SUMMARY("test_core");
}
