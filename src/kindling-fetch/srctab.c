/* kindling-fetch source table, sources.txt and book languages (see srctab.h).
 * Also linked into the launcher (Settings > Reading, Get Books). */
#include "srctab.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Order = search merge order (rougher copies last), then browse-only sources. */
const fk_source_t fk_sources[] = {
    {"gutenberg", "Project Gutenberg", "Gutenberg", 1, 1, {"popular", NULL}, {"Popular", NULL}},
    {"wikisource", "Wikisource", "Wikisource", 1, 1, {NULL, NULL}, {NULL, NULL}},
    {"elejandria", "Elejandría", "Elejandría", 1, 1, {NULL, NULL}, {NULL, NULL}},
    {"wikipedia", "Wikipedia", "Wikipedia", 1, 1, {NULL, NULL}, {NULL, NULL}},
    {"archive", "Internet Archive", "Internet Archive", 1, 1, {NULL, NULL}, {NULL, NULL}},
    {"arxiv", "arXiv", "arXiv", 0, 1, {NULL, NULL}, {NULL, NULL}},
    {"standardebooks", "Standard Ebooks", "Standard Ebooks", 1, 0, {"new", NULL}, {"New", NULL}},
    {"unglueit", "unglue.it", "unglue.it", 1, 0, {"free", NULL}, {"Free books", NULL}},
};
const int fk_nsources = (int)(sizeof fk_sources / sizeof fk_sources[0]);

_Static_assert(sizeof fk_sources / sizeof fk_sources[0] <= FK_SRC_MAX, "FK_SRC_MAX too small");

int fk_source_index(const char *id)
{
    for (int i = 0; id && i < fk_nsources; i++)
        if (!strcmp(fk_sources[i].id, id))
            return i;
    return -1;
}

static void defaults(int on[FK_SRC_MAX])
{
    for (int i = 0; i < FK_SRC_MAX; i++)
        on[i] = i < fk_nsources ? fk_sources[i].on_default : 0;
}

/* One "<id> on|off" line (blanks around and between allowed). */
static void parse_line(char *l, int on[FK_SRC_MAX])
{
    char *tok[3];
    int nt = 0;
    for (char *p = strtok(l, " \t\r\n"); p && nt < 3; p = strtok(NULL, " \t\r\n"))
        tok[nt++] = p;
    if (nt != 2 || tok[0][0] == '#')
        return;
    int i = fk_source_index(tok[0]);
    if (i < 0)
        return;
    if (!strcmp(tok[1], "on"))
        on[i] = 1;
    else if (!strcmp(tok[1], "off"))
        on[i] = 0;
}

int fk_sources_load(const char *path, int on[FK_SRC_MAX])
{
    defaults(on);
    FILE *f = fopen(path, "r");
    if (!f)
        return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    char l[256];
    int skip = 0;               /* inside an over-long line: ignore its rest */
    while (fgets(l, sizeof l, f)) {
        int whole = strchr(l, '\n') != NULL || feof(f);
        if (!skip && whole)
            parse_line(l, on);
        skip = !whole;
    }
    int err = ferror(f);
    fclose(f);
    return err ? -1 : 0;
}

int fk_sources_save(const char *path, const int on[FK_SRC_MAX])
{
    char tmp[4096];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        errno = ENAMETOOLONG;
        return -1;
    }
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fputs("# Get Books sources: \"<id> on|off\", one per line (Settings > Reading > Sources).\n"
          "# Unknown ids and other lines are ignored; a missing id uses its default.\n", f);
    for (int i = 0; i < fk_nsources; i++)
        fprintf(f, "%s %s\n", fk_sources[i].id, on[i] ? "on" : "off");
    int bad = fflush(f) != 0 || ferror(f) || fsync(fileno(f)) != 0;
    int e = errno;
    if (fclose(f) != 0 && !bad) {
        bad = 1;
        e = errno;
    }
    if (bad || rename(tmp, path) != 0) {
        if (!bad)
            e = errno;
        unlink(tmp);
        errno = e;
        return -1;
    }
    return 0;
}

const fk_book_lang_t fk_book_langs[] = {
    {"en", "English"}, {"es", "Spanish"}, {"fr", "French"},
    {"de", "German"},  {"it", "Italian"}, {"pt", "Portuguese"},
};
const int fk_nbook_langs = (int)(sizeof fk_book_langs / sizeof fk_book_langs[0]);

int fk_langs_parse(const char *s, char (*codes)[3], int max)
{
    int n = 0;
    while (s && *s && n < max) {
        size_t len = strcspn(s, ",");
        const char *a = s, *b = s + len;
        while (a < b && (*a == ' ' || *a == '\t'))
            a++;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t'))
            b--;
        if (b - a == 2) {
            for (int i = 0; i < fk_nbook_langs; i++) {
                if (strncmp(a, fk_book_langs[i].code, 2))
                    continue;
                int dup = 0;
                for (int j = 0; j < n; j++)
                    dup |= !strcmp(codes[j], fk_book_langs[i].code);
                if (!dup)
                    memcpy(codes[n++], fk_book_langs[i].code, 3);
                break;
            }
        }
        s += len;
        if (*s == ',')
            s++;
    }
    return n;
}
