/* kindling-fetch source table, sources.txt and book languages.
 * Pure + small file I/O; also compiled into the launcher (fk_srctab.o). */
#ifndef FK_SRCTAB_H
#define FK_SRCTAB_H

#define FK_SRC_MAX 8
#define FK_LANG_MAX 8

typedef struct {
    const char *id, *name;      /* "gutenberg", "Project Gutenberg" */
    const char *label;          /* short, in result rows: "Gutenberg" */
    int on_default, can_search;
    const char *list_ids[2], *list_names[2]; /* browse lists, NULL-terminated: {"popular"}, {"Popular"} */
} fk_source_t;

extern const fk_source_t fk_sources[]; /* merge order: gutenberg, wikisource, elejandria, wikipedia,
                                          archive, arxiv, standardebooks, unglueit */
extern const int fk_nsources;
int fk_source_index(const char *id);   /* or -1 */

/* on[i] per fk_sources[i]: lines "<id> on|off"; '#' comments, blanks, unknown ids and bad
 * lines ignored; anything not set (or no file) = on_default. 0 (read or missing) / -1 (I/O error). */
int fk_sources_load(const char *path, int on[FK_SRC_MAX]);
/* All ids, a header comment, written to path.tmp then renamed. 0 / -1 (errno). */
int fk_sources_save(const char *path, const int on[FK_SRC_MAX]);

typedef struct { const char *code, *name; } fk_book_lang_t;
extern const fk_book_lang_t fk_book_langs[];  /* en English, es Spanish, fr French, de German,
                                                 it Italian, pt Portuguese */
extern const int fk_nbook_langs;
/* "en,es" -> codes (only entries of fk_book_langs, duplicates dropped). Count (0 if none). */
int fk_langs_parse(const char *s, char (*codes)[3], int max);
#define FK_LANGS_DEFAULT "en,es"

#endif
