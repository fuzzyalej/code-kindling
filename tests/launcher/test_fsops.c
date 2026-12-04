/* Host tests: file manager filesystem operations and path confinement. */
#define _GNU_SOURCE
#include "fsops.h"
#include "util.h"
#include "test-harness.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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

static char base[256];  /* temp dir */
static char root[300];  /* base/storage */
static char outside[300];

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static const char *R(const char *rel)
{
    static char b[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s%s%s", root, *rel ? "/" : "", rel);
    return b[i];
}

static void mkfile(const char *path, size_t size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (size && ftruncate(fd, (off_t)size) < 0)
            perror("ftruncate");
        close(fd);
    }
}

static int exists(const char *p)
{
    struct stat st;
    return lstat(p, &st) == 0;
}

static void test_names_paths(void)
{
    CHECK(kl_name_valid("book.epub"));
    CHECK(kl_name_valid("..hidden-ish"));
    CHECK(!kl_name_valid(""));
    CHECK(!kl_name_valid("."));
    CHECK(!kl_name_valid(".."));
    CHECK(!kl_name_valid("a/b"));
    CHECK(!kl_name_valid(NULL));

    const char *r = "/mnt/storage";
    CHECK(kl_path_within(r, "/mnt/storage"));
    CHECK(kl_path_within(r, "/mnt/storage/a/b"));
    CHECK(!kl_path_within(r, "/mnt/storage2"));
    CHECK(!kl_path_within(r, "/mnt"));
    CHECK(!kl_path_within(r, "/mnt/storage/../etc"));
    CHECK(!kl_path_within(r, "/mnt/storage/a/./b"));
    CHECK(!kl_path_within(r, "/mnt/storage/a/.."));
    CHECK(kl_path_within(r, "/mnt/storage/a/..b"));
    CHECK(!kl_path_within(r, "relative"));
    CHECK(kl_path_within("/", "/etc"));

    char out[PATH_MAX];
    CHECK_EQ_INT(kl_path_child(r, "/mnt/storage", "docs", out, sizeof out), 0);
    CHECK_EQ_STR(out, "/mnt/storage/docs");
    CHECK_EQ_INT(kl_path_child(r, "/mnt/storage/docs", "..", out, sizeof out), -1);
    CHECK_EQ_INT(kl_path_child(r, "/mnt/storage/docs", "../../etc", out, sizeof out), -1);
    CHECK_EQ_INT(kl_path_child(r, "/etc", "passwd", out, sizeof out), -1);
    CHECK_EQ_INT(kl_path_child(r, "/mnt/storage", "x", out, 10), -1);

    CHECK_EQ_INT(kl_path_parent(r, "/mnt/storage/docs/sub", out, sizeof out), 0);
    CHECK_EQ_STR(out, "/mnt/storage/docs");
    CHECK_EQ_INT(kl_path_parent(r, "/mnt/storage/docs", out, sizeof out), 0);
    CHECK_EQ_STR(out, "/mnt/storage");
    CHECK_EQ_INT(kl_path_parent(r, "/mnt/storage", out, sizeof out), -1); /* never above root */
    CHECK_EQ_INT(kl_path_parent(r, "/mnt", out, sizeof out), -1);

    kl_path_display(r, "/mnt/storage", out, sizeof out);
    CHECK_EQ_STR(out, "/");
    kl_path_display(r, "/mnt/storage/documents/x", out, sizeof out);
    CHECK_EQ_STR(out, "/documents/x");

    CHECK(kl_path_protected(r, "/mnt/storage/kindling"));
    CHECK(kl_path_protected(r, "/mnt/storage/kindling/rootfs.ext3"));
    CHECK(!kl_path_protected(r, "/mnt/storage/kindling2"));
    CHECK(!kl_path_protected(r, "/mnt/storage/documents"));
}

static void test_list(void)
{
    mkdir(R("b-dir"), 0755);
    mkdir(R("A-dir"), 0755);
    mkfile(R("zeta.txt"), 5);
    mkfile(R("Alpha.epub"), 1234);
    mkfile(R(".hidden"), 1);
    if (symlink("A-dir", R("link-to-dir")) < 0)
        perror("symlink");
    if (symlink("/nonexistent/target", R("dangling")) < 0)
        perror("symlink");
    kl_entries_t e = {0};
    CHECK_EQ_INT(kl_dir_list(root, &e), 6);
    CHECK_EQ_STR(e.v[0].name, "A-dir");
    CHECK_EQ_STR(e.v[1].name, "b-dir");
    CHECK_EQ_STR(e.v[2].name, "link-to-dir");
    CHECK_EQ_INT(e.v[2].is_dir, 1);
    CHECK_EQ_INT(e.v[2].is_link, 1);
    CHECK_EQ_STR(e.v[3].name, "Alpha.epub");
    CHECK_EQ_INT(e.v[3].size, 1234);
    CHECK_EQ_STR(e.v[4].name, "dangling");
    CHECK_EQ_INT(e.v[4].is_dir, 0);
    CHECK_EQ_STR(e.v[5].name, "zeta.txt");
    kl_entries_free(&e);
    CHECK_EQ_INT(kl_dir_list(R("missing"), &e), -1);
    CHECK_EQ_INT(e.n, 0);
    unlink(R("link-to-dir"));
    unlink(R("dangling"));
}

static void test_confined(void)
{
    if (symlink(outside, R("escape")) < 0)
        perror("symlink");
    if (symlink("A-dir", R("inside-link")) < 0)
        perror("symlink");
    CHECK(kl_path_confined(root, R("A-dir")));
    CHECK(kl_path_confined(root, R("inside-link")));
    CHECK(!kl_path_confined(root, R("escape")));
    CHECK(!kl_path_confined(root, R("does-not-exist")));
    CHECK(!kl_path_confined(root, outside));
}

static void test_folders(void)
{
    char name[64];
    mkdir(R("nf"), 0755);
    CHECK_EQ_INT(kl_next_folder_name(R("nf"), name, sizeof name), 0);
    CHECK_EQ_STR(name, "New Folder");
    CHECK_EQ_INT(kl_make_folder(root, R("nf"), name, sizeof name), 0);
    CHECK_EQ_STR(name, "New Folder");
    CHECK_EQ_INT(kl_make_folder(root, R("nf"), name, sizeof name), 0);
    CHECK_EQ_STR(name, "New Folder 2");
    mkfile(R("nf/New Folder 3"), 1); /* a file with that name also counts */
    CHECK_EQ_INT(kl_make_folder(root, R("nf"), name, sizeof name), 0);
    CHECK_EQ_STR(name, "New Folder 4");
    CHECK(exists(R("nf/New Folder 4")));
    CHECK_EQ_INT(kl_make_folder(root, outside, name, sizeof name), -1);
}

static void test_delete(void)
{
    /* file */
    mkfile(R("del.txt"), 1);
    CHECK_EQ_INT(kl_delete_path(root, R("del.txt")), 0);
    CHECK(!exists(R("del.txt")));
    /* tree */
    mkdir(R("tree"), 0755);
    mkdir(R("tree/sub"), 0755);
    mkfile(R("tree/a"), 1);
    mkfile(R("tree/sub/b"), 1);
    long f, d;
    kl_count_tree(R("tree"), &f, &d);
    CHECK_EQ_INT(f, 2);
    CHECK_EQ_INT(d, 1);
    CHECK_EQ_INT(kl_delete_path(root, R("tree")), 0);
    CHECK(!exists(R("tree")));
    /* a symlink to outside: only the link goes, the target survives */
    char victim[PATH_MAX];
    snprintf(victim, sizeof victim, "%s/victim", outside);
    mkfile(victim, 1);
    mkdir(R("t2"), 0755);
    if (symlink(outside, R("t2/out")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_delete_path(root, R("t2")), 0);
    CHECK(exists(victim));
    if (symlink(outside, R("out2")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_delete_path(root, R("out2")), 0);
    CHECK(exists(victim));
    /* through a symlinked parent: refused */
    if (symlink(outside, R("out3")) < 0)
        perror("symlink");
    errno = 0;
    CHECK_EQ_INT(kl_delete_path(root, R("out3/victim")), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(victim));
    unlink(R("out3"));
    /* refused: root, outside, traversal, protected */
    errno = 0;
    CHECK_EQ_INT(kl_delete_path(root, root), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_delete_path(root, victim), -1);
    CHECK(exists(victim));
    char trav[PATH_MAX];
    snprintf(trav, sizeof trav, "%s/../outside/victim", root);
    CHECK_EQ_INT(kl_delete_path(root, trav), -1);
    CHECK(exists(victim));
    mkdir(R("kindling"), 0755);
    mkfile(R("kindling/rootfs.ext3"), 1);
    errno = 0;
    CHECK_EQ_INT(kl_delete_path(root, R("kindling")), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(kl_delete_path(root, R("kindling/rootfs.ext3")), -1);
    CHECK(exists(R("kindling/rootfs.ext3")));
    CHECK_EQ_INT(kl_delete_path(root, R("missing-file")), -1);
}

/* ---- Organize operations (fresh storage per test) --------------------------- */

static const char *MSG_EMPTY = "Enter a name.";
static const char *MSG_DOTS = "A name can't be . or ..";
static const char *MSG_CHARS = "A name can't contain \\ / : * ? \" < > |";
static const char *MSG_DOT = "A name can't end with a dot.";
static const char *MSG_LONG = "That name is too long.";

/* Point root at a new empty storage <base>/<tag>. */
static void fresh(const char *tag)
{
    snprintf(root, sizeof root, "%s/%s", base, tag);
    mkdir(root, 0755);
}

static void mkdirs(const char *rel)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s", R(rel));
    for (char *s = p + strlen(root) + 1; (s = strchr(s, '/')) != NULL; s++) {
        *s = '\0';
        mkdir(p, 0755);
        *s = '/';
    }
    mkdir(p, 0755);
}

static long fsize(const char *p)
{
    struct stat st;
    return lstat(p, &st) == 0 ? (long)st.st_size : -1;
}

static int is_link(const char *p)
{
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
}

/* 1 if dir has an entry named exactly name (readdir, not lookup: on a
 * case-insensitive FS lstat would find any case). */
static int has_exact(const char *dir, const char *name)
{
    DIR *d = opendir(dir);
    int found = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL)
        if (!strcmp(e->d_name, name))
            found = 1;
    if (d)
        closedir(d);
    return found;
}

static int count_entries(const char *dir)
{
    DIR *d = opendir(dir);
    int n = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            n++;
    if (d)
        closedir(d);
    return n;
}

static void test_name_problem(void)
{
    char s[64];
    snprintf(s, sizeof s, "  \t One Piece \t ");
    kl_name_trim(s);
    CHECK_EQ_STR(s, "One Piece");
    snprintf(s, sizeof s, "   ");
    kl_name_trim(s);
    CHECK_EQ_STR(s, "");
    CHECK_EQ_STR(kl_name_problem(s), MSG_EMPTY);
    CHECK_EQ_STR(kl_name_problem(""), MSG_EMPTY);
    CHECK_EQ_STR(kl_name_problem(NULL), MSG_EMPTY);
    CHECK_EQ_STR(kl_name_problem("."), MSG_DOTS);
    CHECK_EQ_STR(kl_name_problem(".."), MSG_DOTS);
    CHECK_EQ_STR(kl_name_problem("a:b"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a|b"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a\x01"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a/b"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a\\b"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a\"b"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("a\nb"), MSG_CHARS);
    CHECK_EQ_STR(kl_name_problem("name."), MSG_DOT);
    char longn[202];
    memset(longn, 'x', 201);
    longn[201] = '\0';
    CHECK_EQ_STR(kl_name_problem(longn), MSG_LONG);
    longn[200] = '\0';
    CHECK(kl_name_problem(longn) == NULL);
    CHECK(kl_name_problem("One Piece") == NULL);
    CHECK(kl_name_problem("Caf\xc3\xa9") == NULL);
    CHECK(kl_name_problem("kindling") == NULL);
}

static void test_unique_name_sequence(void)
{
    fresh("uniq");
    mkdirs("d/notes");
    mkfile(R("d/Vol 1.epub"), 1);
    mkfile(R("d/vol 1 (2).EPUB"), 1);
    char out[256];
    CHECK_EQ_INT(kl_dir_has_ci(R("d"), "VOL 1.epub", NULL), 1);
    CHECK_EQ_INT(kl_dir_has_ci(R("d"), "VOL 1.epub", "Vol 1.epub"), 0);
    CHECK_EQ_INT(kl_dir_has_ci(R("d"), "Vol 2.epub", NULL), 0);
    CHECK_EQ_INT(kl_unique_name(R("d"), "Vol 1.epub", out, sizeof out), 0);
    CHECK_EQ_STR(out, "Vol 1 (3).epub");
    CHECK_EQ_INT(kl_unique_name(R("d"), "Notes", out, sizeof out), 0);
    CHECK_EQ_STR(out, "Notes (2)");
    CHECK_EQ_INT(kl_unique_name(R("d"), "Free.epub", out, sizeof out), 0);
    CHECK_EQ_STR(out, "Free.epub");
    CHECK_EQ_INT(kl_unique_name(R("d"), "Vol 1.epub", out, 8), -1);
}

static void test_book_move(void)
{
    fresh("move");
    char out[PATH_MAX];
    mkdirs("documents/S");
    mkdirs("documents/a.sdr");
    mkdirs("kindling");
    mkfile(R("documents/a.epub"), 10);
    mkfile(R("documents/a.sdr/x.lua"), 3);
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a.epub"));
    CHECK(exists(R("documents/S/a.epub")));
    CHECK(!exists(R("documents/a.epub")));
    /* a <stem>.sdr folder next to the book is nothing special: it stays */
    CHECK(exists(R("documents/a.sdr/x.lua")));
    CHECK(!exists(R("documents/S/a.sdr")));
    /* clash in S: suffixed, nothing overwritten */
    mkfile(R("documents/a.epub"), 20);
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a (2).epub"));
    CHECK_EQ_INT(fsize(R("documents/S/a (2).epub")), 20);
    CHECK_EQ_INT(fsize(R("documents/S/a.epub")), 10);
    /* into its own directory: nothing happens */
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a.epub"));
    CHECK_EQ_INT(fsize(R("documents/S/a.epub")), 10);
    /* into kindling/, directly or through a symlink: refused */
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("kindling"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    if (symlink(R("kindling"), R("documents/k")) < 0)
        perror("symlink");
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("documents/k"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(count_entries(R("kindling")), 0);
    CHECK(exists(R("documents/S/a.epub")));
    /* out of kindling/: refused */
    mkfile(R("kindling/k.epub"), 1);
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("kindling/k.epub"), R("documents"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(R("kindling/k.epub")));
    /* outside the storage, directly or through a symlink: refused */
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), outside, out, sizeof out), -1);
    if (symlink(outside, R("documents/out")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("documents/out"), out, sizeof out), -1);
    char trav[PATH_MAX];
    snprintf(trav, sizeof trav, "%s/documents/../../outside", root);
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), trav, out, sizeof out), -1);
    CHECK(exists(R("documents/S/a.epub")));
    /* a book symlink: refused, its target untouched */
    char t[PATH_MAX];
    snprintf(t, sizeof t, "%s/t.epub", outside);
    mkfile(t, 5);
    if (symlink(t, R("documents/l.epub")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_book_move(root, R("documents/l.epub"), R("documents/S"), out, sizeof out), -1);
    CHECK(is_link(R("documents/l.epub")));
    CHECK(!exists(R("documents/S/l.epub")));
    CHECK_EQ_INT(fsize(t), 5);
    /* a book reached through a symlinked folder: refused */
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/out/t.epub"), R("documents/S"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(fsize(t), 5);
    CHECK(!exists(R("documents/S/t.epub")));
    /* not a book, or a folder named like one: refused */
    mkfile(R("documents/notes.md"), 1);
    mkdirs("documents/dir.epub");
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/notes.md"), R("documents/S"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_book_move(root, R("documents/dir.epub"), R("documents/S"), out, sizeof out), -1);
    CHECK(exists(R("documents/notes.md")));
    CHECK(exists(R("documents/dir.epub")));
    /* destination is a file: refused */
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("documents/notes.md"), out, sizeof out), -1);
    CHECK_EQ_INT(fsize(R("documents/notes.md")), 1);
    CHECK_EQ_INT(fsize(R("documents/S/a.epub")), 10);
    unlink(t);
}

static void test_book_rename(void)
{
    fresh("rename");
    char out[PATH_MAX];
    mkdirs("documents/a.sdr");
    mkfile(R("documents/a.epub"), 10);
    mkfile(R("documents/a.sdr/x.lua"), 3);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/a.epub"), "  New Name ", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/New Name.epub"));
    CHECK_EQ_INT(fsize(R("documents/New Name.epub")), 10);
    CHECK(!exists(R("documents/a.epub")));
    CHECK(exists(R("documents/a.sdr/x.lua"))); /* not renamed with the book */
    CHECK(!exists(R("documents/New Name.sdr")));
    /* clash: another entry named <stem><ext>, any case */
    mkfile(R("documents/other.pdf"), 2);
    mkfile(R("documents/other.epub"), 4);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/New Name.epub"), "OTHER", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK_EQ_INT(fsize(R("documents/other.epub")), 4);
    CHECK_EQ_INT(fsize(R("documents/New Name.epub")), 10);
    mkfile(R("documents/c.pdf"), 6);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "Other", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK_EQ_INT(fsize(R("documents/other.pdf")), 2);
    CHECK_EQ_INT(fsize(R("documents/c.pdf")), 6);
    /* a folder with that name clashes too (rename(2) would replace an empty one) */
    mkdirs("documents/Empty.pdf");
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "empty", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK(exists(R("documents/c.pdf")));
    /* a different extension is no clash */
    mkfile(R("documents/f.mobi"), 1);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/f.mobi"), "Other", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Other.mobi"));
    /* bad names */
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "bad/name", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "   ", out, sizeof out), -1);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "..", out, sizeof out), -1);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "x:y", out, sizeof out), -1);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/c.pdf"), "end.", out, sizeof out), -1);
    CHECK(exists(R("documents/c.pdf")));
    /* protected: refused */
    mkdirs("kindling");
    mkfile(R("kindling/k.epub"), 1);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("kindling/k.epub"), "z", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(R("kindling/k.epub")));
}

static void test_rename_case_only(void)
{
    fresh("caseonly");
    char out[PATH_MAX];
    mkdirs("documents/strategy");
    mkfile(R("documents/strategy/war.epub"), 3);
    CHECK_EQ_INT(kl_shelf_rename(root, "strategy", "Strategy"), 0);
    CHECK(has_exact(R("documents"), "Strategy"));
    CHECK(!has_exact(R("documents"), "strategy"));
    CHECK_EQ_INT(fsize(R("documents/Strategy/war.epub")), 3);
    CHECK_EQ_INT(count_entries(R("documents")), 1); /* no temp left behind */
    CHECK_EQ_INT(kl_shelf_rename(root, "Strategy", "Strategy"), 0);
    mkfile(R("documents/dune.epub"), 8);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/dune.epub"), "Dune", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Dune.epub"));
    CHECK(has_exact(R("documents"), "Dune.epub"));
    CHECK(!has_exact(R("documents"), "dune.epub"));
    CHECK_EQ_INT(fsize(R("documents/Dune.epub")), 8);
    CHECK_EQ_INT(count_entries(R("documents")), 2);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/Dune.epub"), "Dune", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Dune.epub"));
    /* a case-sensitive FS can hold both spellings: never merged */
    mkfile(R("documents/DUNE.epub"), 2);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/Dune.epub"), "dune", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK_EQ_INT(fsize(R("documents/DUNE.epub")), 2);
    CHECK_EQ_INT(fsize(R("documents/Dune.epub")), 8);
}

static void test_book_delete(void)
{
    fresh("bdel");
    mkdirs("documents/a.sdr");
    mkfile(R("documents/a.epub"), 1);
    mkfile(R("documents/a.sdr/metadata.epub.lua"), 1);
    mkfile(R("documents/ab.pdf"), 1);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/a.epub")), 0);
    CHECK(!exists(R("documents/a.epub")));
    CHECK(exists(R("documents/a.sdr/metadata.epub.lua"))); /* only the book goes */
    CHECK(exists(R("documents/ab.pdf")));
    /* protected */
    mkdirs("kindling");
    mkfile(R("kindling/x.epub"), 1);
    errno = 0;
    CHECK_EQ_INT(kl_book_delete(root, R("kindling/x.epub")), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(R("kindling/x.epub")));
    if (symlink(R("kindling"), R("documents/k")) < 0)
        perror("symlink");
    errno = 0;
    CHECK_EQ_INT(kl_book_delete(root, R("documents/k/x.epub")), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(R("kindling/x.epub")));
    /* symlinked book / folder next to it: the targets survive */
    char t[PATH_MAX], v[PATH_MAX];
    snprintf(t, sizeof t, "%s/t.epub", outside);
    snprintf(v, sizeof v, "%s/victim", outside);
    mkfile(t, 5);
    mkfile(v, 5);
    if (symlink(t, R("documents/l.epub")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_book_delete(root, R("documents/l.epub")), -1);
    CHECK_EQ_INT(fsize(t), 5);
    mkfile(R("documents/b.epub"), 1);
    if (symlink(outside, R("documents/b.sdr")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_book_delete(root, R("documents/b.epub")), 0);
    CHECK(is_link(R("documents/b.sdr")));
    CHECK(!exists(R("documents/b.epub")));
    CHECK_EQ_INT(fsize(v), 5);
    CHECK_EQ_INT(fsize(t), 5);
    /* not a book: refused */
    mkfile(R("documents/notes.md"), 1);
    mkdirs("documents/d.epub/in");
    errno = 0;
    CHECK_EQ_INT(kl_book_delete(root, R("documents/notes.md")), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/d.epub")), -1);
    CHECK_EQ_INT(kl_book_delete(root, R("documents")), -1);
    CHECK_EQ_INT(kl_book_delete(root, root), -1);
    CHECK_EQ_INT(kl_book_delete(root, t), -1);
    CHECK(exists(R("documents/notes.md")));
    CHECK(exists(R("documents/d.epub/in")));
    CHECK_EQ_INT(fsize(t), 5);
    unlink(t);
    unlink(v);
}

static void test_shelf_create_rename(void)
{
    fresh("shelves");
    CHECK(!exists(R("documents")));
    CHECK_EQ_INT(kl_shelf_create(root, "Strategy"), 0);
    CHECK(exists(R("documents/Strategy")));
    errno = 0;
    CHECK_EQ_INT(kl_shelf_create(root, "strategy"), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK_EQ_INT(kl_shelf_create(root, " Accounting "), 0);
    CHECK(has_exact(R("documents"), "Accounting"));
    errno = 0;
    CHECK_EQ_INT(kl_shelf_create(root, "  "), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_shelf_create(root, "a/b"), -1);
    CHECK_EQ_INT(kl_shelf_create(root, ".."), -1);
    CHECK_EQ_INT(kl_shelf_create(root, ".hidden"), -1);
    CHECK_EQ_INT(kl_shelf_create(root, "Notes.sdr"), 0); /* just a name now */
    CHECK(exists(R("documents/Notes.sdr")));
    CHECK_EQ_INT(kl_shelf_create(root, "kindling"), 0); /* documents/kindling: just a shelf */
    CHECK(exists(R("documents/kindling")));
    mkfile(R("documents/book.epub"), 1);
    CHECK_EQ_INT(kl_shelf_create(root, "BOOK.EPUB"), -1);
    /* rename */
    mkfile(R("documents/Strategy/s.epub"), 4);
    errno = 0;
    CHECK_EQ_INT(kl_shelf_rename(root, "Strategy", "accounting"), -1);
    CHECK_EQ_INT(errno, EEXIST);
    mkdirs("documents/Empty");
    errno = 0;
    CHECK_EQ_INT(kl_shelf_rename(root, "Strategy", "Empty"), -1);
    CHECK_EQ_INT(errno, EEXIST);
    CHECK_EQ_INT(fsize(R("documents/Strategy/s.epub")), 4);
    CHECK(exists(R("documents/Empty")));
    CHECK(exists(R("documents/Accounting")));
    CHECK_EQ_INT(kl_shelf_rename(root, "Strategy", "Plans"), 0);
    CHECK_EQ_INT(fsize(R("documents/Plans/s.epub")), 4);
    CHECK(!exists(R("documents/Strategy")));
    CHECK_EQ_INT(kl_shelf_rename(root, "Missing", "Other"), -1);
    CHECK_EQ_INT(kl_shelf_rename(root, "book.epub", "Other"), -1); /* not a folder */
    CHECK_EQ_INT(kl_shelf_rename(root, "..", "Other"), -1);
    CHECK_EQ_INT(kl_shelf_rename(root, "Plans", "x?"), -1);
    CHECK_EQ_INT(kl_shelf_rename(root, "Plans", ".Plans"), -1);
    CHECK(exists(R("documents/Plans")));
    CHECK(exists(R("documents/book.epub")));
    /* a symlinked shelf or documents/: refused */
    if (symlink(outside, R("documents/L")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_shelf_rename(root, "L", "M"), -1);
    CHECK(is_link(R("documents/L")));
    fresh("shelves-link");
    if (symlink(outside, R("documents")) < 0)
        perror("symlink");
    int before = count_entries(outside);
    errno = 0;
    CHECK_EQ_INT(kl_shelf_create(root, "X"), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(count_entries(outside), before);
}

static int moved_n;
static char moved_old[PATH_MAX], moved_new[PATH_MAX];
static void on_moved(const char *o, const char *n, void *ctx)
{
    (void)ctx;
    moved_n++;
    snprintf(moved_old, sizeof moved_old, "%s", o);
    snprintf(moved_new, sizeof moved_new, "%s", n);
}

static int ends_with(const char *s, const char *tail)
{
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && strcmp(s + a - b, tail) == 0;
}

static void test_shelf_delete_keeps_other_files(void)
{
    fresh("sdel");
    kl_shelf_del_t r;
    mkdirs("documents/S/sub/b.sdr");
    mkfile(R("documents/S/a.epub"), 11);
    mkfile(R("documents/S/sub/b.pdf"), 12);
    mkfile(R("documents/S/sub/b.sdr/c.epub"), 13); /* a book in a *.sdr folder moves too */
    mkfile(R("documents/S/cover.jpg"), 14);
    mkfile(R("documents/S/sub/readme.md"), 15);
    mkfile(R("documents/a.epub"), 16);
    CHECK_EQ_INT(kl_shelf_delete(root, "S", &r), 0);
    CHECK_EQ_INT(r.moved, 3);
    CHECK_EQ_INT(r.failed, 0);
    CHECK_EQ_INT(r.kept_files, 2);
    CHECK_EQ_INT(r.removed, 0);
    CHECK_EQ_INT(fsize(R("documents/a.epub")), 16);
    CHECK_EQ_INT(fsize(R("documents/a (2).epub")), 11);
    CHECK_EQ_INT(fsize(R("documents/b.pdf")), 12);
    CHECK_EQ_INT(fsize(R("documents/c.epub")), 13);
    CHECK_EQ_INT(fsize(R("documents/S/cover.jpg")), 14);
    CHECK_EQ_INT(fsize(R("documents/S/sub/readme.md")), 15);
    CHECK(!exists(R("documents/S/sub/b.sdr")));
    /* only books: the emptied folders go */
    mkdirs("documents/T/deep/er");
    mkdirs("documents/T/empty");
    mkfile(R("documents/T/deep/er/c.cbz"), 1);
    moved_n = 0;
    CHECK_EQ_INT(kl_shelf_delete_cb(root, "T", &r, on_moved, NULL), 0);
    CHECK_EQ_INT(moved_n, 1); /* the callback sees every move */
    CHECK(ends_with(moved_old, "/documents/T/deep/er/c.cbz"));
    CHECK(ends_with(moved_new, "/documents/c.cbz"));
    CHECK_EQ_INT(r.moved, 1);
    CHECK_EQ_INT(r.kept_files, 0);
    CHECK_EQ_INT(r.removed, 1);
    CHECK(!exists(R("documents/T")));
    CHECK(exists(R("documents/c.cbz")));
    /* invalid shelves */
    CHECK_EQ_INT(kl_shelf_delete(root, "Missing", &r), -1);
    CHECK_EQ_INT(kl_shelf_delete(root, "..", &r), -1);
    CHECK_EQ_INT(kl_shelf_delete(root, "", &r), -1);
    CHECK_EQ_INT(kl_shelf_delete(root, "a.epub", &r), -1);
    CHECK(exists(R("documents/a.epub")));
}

static void test_shelf_delete_symlink_not_followed(void)
{
    fresh("sdel-link");
    kl_shelf_del_t r;
    char o[PATH_MAX], x[PATH_MAX];
    snprintf(o, sizeof o, "%s/lib", outside);
    snprintf(x, sizeof x, "%s/x.epub", o);
    mkdir(o, 0755);
    mkfile(x, 5);
    mkdirs("documents/S");
    if (symlink(o, R("documents/S/link")) < 0)
        perror("symlink");
    if (symlink(x, R("documents/S/y.epub")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_shelf_delete(root, "S", &r), 0);
    CHECK_EQ_INT(r.moved, 0);
    CHECK_EQ_INT(r.kept_files, 2);
    CHECK_EQ_INT(r.removed, 0);
    CHECK_EQ_INT(fsize(x), 5);
    CHECK(is_link(R("documents/S/link")));
    CHECK(is_link(R("documents/S/y.epub")));
    CHECK(!exists(R("documents/x.epub")));
    CHECK(!exists(R("documents/y.epub")));
    /* a symlinked shelf: refused, the target untouched */
    if (symlink(o, R("documents/L")) < 0)
        perror("symlink");
    CHECK_EQ_INT(kl_shelf_delete(root, "L", &r), -1);
    CHECK_EQ_INT(fsize(x), 5);
    CHECK(is_link(R("documents/L")));
    /* an empty shelf goes */
    mkdirs("documents/E");
    CHECK_EQ_INT(kl_shelf_delete(root, "E", &r), 0);
    CHECK_EQ_INT(r.moved, 0);
    CHECK_EQ_INT(r.kept_files, 0);
    CHECK_EQ_INT(r.removed, 1);
    CHECK(!exists(R("documents/E")));
    unlink(x);
    rmdir(o);
}

static void test_unique_name_folder_clash(void)
{
    /* a folder named like the book in the destination: the book keeps its
     * extension (it would vanish from the library as "a.epub (2)") */
    fresh("uniqdir");
    char out[PATH_MAX];
    kl_shelf_del_t r;
    mkdirs("documents/S/a.epub");
    mkfile(R("documents/a.epub"), 3);
    CHECK_EQ_INT(kl_unique_name(R("documents/S"), "a.epub", out, sizeof out), 0);
    CHECK_EQ_STR(out, "a (2).epub");
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a (2).epub"));
    CHECK_EQ_INT(fsize(R("documents/S/a (2).epub")), 3);
    CHECK(exists(R("documents/S/a.epub")));
    /* same through a shelf delete */
    mkdirs("documents/x.pdf");
    mkdirs("documents/T");
    mkfile(R("documents/T/x.pdf"), 4);
    CHECK_EQ_INT(kl_shelf_delete(root, "T", &r), 0);
    CHECK_EQ_INT(r.moved, 1);
    CHECK_EQ_INT(fsize(R("documents/x (2).pdf")), 4);
}

static void test_kindling_by_identity(void)
{
    /* kindling/ reached under another name (here a symlink to a real folder;
     * on FAT "Kindling" — realpath keeps that spelling): matched by dev+ino,
     * for the folder and everything below it */
    fresh("kident");
    char out[PATH_MAX];
    mkdirs("sys/sub");
    mkdirs("documents");
    if (symlink("sys", R("kindling")) < 0)
        perror("symlink");
    mkfile(R("documents/a.epub"), 1);
    mkfile(R("sys/k.epub"), 2);
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("sys"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("sys/sub"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK(exists(R("documents/a.epub")));
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("sys/k.epub"), R("documents"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("sys/k.epub"), "z", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    errno = 0;
    CHECK_EQ_INT(kl_book_delete(root, R("sys/k.epub")), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(fsize(R("sys/k.epub")), 2);
    CHECK_EQ_INT(count_entries(R("sys/sub")), 0);
}

static void test_kindling_stat_fails_closed(void)
{
    /* <root>/kindling can't be looked at (here a symlink loop: ELOOP): every
     * operation is refused rather than run without the kindling/ guard */
    fresh("kloop");
    char out[PATH_MAX];
    kl_shelf_del_t r;
    mkdirs("documents/S");
    mkfile(R("documents/a.epub"), 1);
    if (symlink("kindling", R("kindling")) < 0)
        perror("symlink");
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EPERM);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/a.epub"), "b", out, sizeof out), -1);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/a.epub")), -1);
    CHECK_EQ_INT(kl_shelf_create(root, "T"), -1);
    CHECK_EQ_INT(kl_shelf_rename(root, "S", "U"), -1);
    CHECK_EQ_INT(kl_shelf_delete(root, "S", &r), -1);
    CHECK(exists(R("documents/a.epub")));
    CHECK(exists(R("documents/S")));
    CHECK(!exists(R("documents/T")));
    /* a kindling that clearly doesn't exist is fine */
    unlink(R("kindling"));
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), 0);
}

/* Final review: a book stem starting with "." would hide the book (the library
 * skips hidden names): refused with a one-line message. */
static void test_book_stem_leading_dot(void)
{
    fresh("stemdot");
    char out[PATH_MAX];
    mkdirs("documents");
    mkfile(R("documents/a.epub"), 10);
    CHECK_EQ_STR(kl_book_stem_problem(".hidden"), "A book name can't start with a dot.");
    CHECK_EQ_STR(kl_book_stem_problem(""), MSG_EMPTY);
    CHECK_EQ_STR(kl_book_stem_problem("x:y"), MSG_CHARS);
    CHECK(kl_book_stem_problem("Vol. 1") == NULL);
    errno = 0;
    CHECK_EQ_INT(kl_book_rename(root, R("documents/a.epub"), ".hidden", out, sizeof out), -1);
    CHECK_EQ_INT(errno, EINVAL);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/a.epub"), "  .x ", out, sizeof out), -1);
    CHECK_EQ_INT(fsize(R("documents/a.epub")), 10);
    CHECK(!exists(R("documents/.hidden.epub")) && !exists(R("documents/.x.epub")));
    CHECK_EQ_INT(kl_book_rename(root, R("documents/a.epub"), "Vol. 1", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Vol. 1.epub"));
}

/* Final review: Move to Unshelved works when documents/ doesn't exist yet (a
 * book at the storage root): documents/ is created like kl_shelf_create does.
 * No other missing folder is ever created, and a non-folder documents is kept. */
static void test_move_creates_documents(void)
{
    fresh("mkdocs");
    char out[PATH_MAX];
    mkfile(R("Root.epub"), 7);
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("Root.epub"), R("Nope"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, ENOENT);
    CHECK(!exists(R("Nope")));
    CHECK_EQ_INT(kl_book_move(root, R("Root.epub"), R("documents"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Root.epub"));
    CHECK_EQ_INT(fsize(R("documents/Root.epub")), 7);
    CHECK(!exists(R("Root.epub")));
    /* documents is a file: refused, nothing touched */
    fresh("mkdocs-file");
    mkfile(R("Root.epub"), 7);
    mkfile(R("documents"), 3);
    CHECK_EQ_INT(kl_book_move(root, R("Root.epub"), R("documents"), out, sizeof out), -1);
    CHECK_EQ_INT(fsize(R("documents")), 3);
    CHECK_EQ_INT(fsize(R("Root.epub")), 7);
    /* not a book: refused before documents/ is made */
    fresh("mkdocs-nobook");
    mkfile(R("notes.jpg"), 1);
    CHECK_EQ_INT(kl_book_move(root, R("notes.jpg"), R("documents"), out, sizeof out), -1);
    CHECK(!exists(R("documents")));
}

/* Regression (delete-fix): on the device documents/ is its own filesystem,
 * the books image (kindling-docimg loop-mounts kindling/documents.img over
 * <storage>/documents, since the USB-files work). Every book and shelf
 * operation demanded the storage root's st_dev, so every book on a shelf
 * failed with EXDEV: "I cannot delete ... the count of monte cristo" in the
 * shelf evil-kindling. A tmpfs over documents/ stands in for the image (a
 * user + mount namespace in a child: no root needed, nothing leaks). */
static int write_file(const char *p, const char *s)
{
    int fd = open(p, O_WRONLY);
    if (fd < 0)
        return -1;
    ssize_t n = write(fd, s, strlen(s));
    close(fd);
    return n == (ssize_t)strlen(s) ? 0 : -1;
}

static int enter_mount_ns(void)
{
    char m[64];
    uid_t uid = getuid();
    gid_t gid = getgid();
    if (unshare(CLONE_NEWUSER | CLONE_NEWNS) < 0)
        return -1;
    write_file("/proc/self/setgroups", "deny");
    snprintf(m, sizeof m, "0 %u 1", (unsigned)uid);
    if (write_file("/proc/self/uid_map", m) < 0)
        return -1;
    snprintf(m, sizeof m, "0 %u 1", (unsigned)gid);
    if (write_file("/proc/self/gid_map", m) < 0)
        return -1;
    return mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
}

static void docs_image_checks(void)
{
    char out[PATH_MAX];
    kl_shelf_del_t r;
    struct stat a, b;
    CHECK(stat(root, &a) == 0 && stat(R("documents"), &b) == 0 && a.st_dev != b.st_dev);
    mkdirs("documents/evil-kindling");
    mkdirs("documents/Phrack");
    mkdirs("kindling");
    mkfile(R("documents/evil-kindling/The Count of Monte Cristo.epub"), 21);
    mkfile(R("documents/evil-kindling/L'\xc3\xa9tranger.epub"), 22);
    mkfile(R("documents/evil-kindling/Dracula.epub"), 23);
    mkfile(R("documents/Unshelved.epub"), 24);
    /* the reported case: delete a book on a shelf */
    CHECK_EQ_INT(kl_book_delete(root, R("documents/evil-kindling/The Count of Monte Cristo.epub")), 0);
    CHECK(!exists(R("documents/evil-kindling/The Count of Monte Cristo.epub")));
    CHECK_EQ_INT(kl_book_delete(root, R("documents/Unshelved.epub")), 0);
    CHECK(!exists(R("documents/Unshelved.epub")));
    /* rename and moves inside the image */
    CHECK_EQ_INT(kl_book_rename(root, R("documents/evil-kindling/Dracula.epub"), "Dracula (1897)",
                                out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/evil-kindling/Dracula (1897).epub"));
    CHECK_EQ_INT(kl_book_move(root, R("documents/evil-kindling/Dracula (1897).epub"), R("documents/Phrack"),
                              out, sizeof out), 0);
    CHECK_EQ_INT(fsize(R("documents/Phrack/Dracula (1897).epub")), 23);
    CHECK_EQ_INT(kl_book_move(root, R("documents/Phrack/Dracula (1897).epub"), R("documents"), out,
                              sizeof out), 0);
    CHECK_EQ_INT(fsize(R("documents/Dracula (1897).epub")), 23);
    /* shelves */
    CHECK_EQ_INT(kl_shelf_create(root, "Zines"), 0);
    CHECK(exists(R("documents/Zines")));
    CHECK_EQ_INT(kl_shelf_rename(root, "Zines", "E-zines"), 0);
    CHECK(exists(R("documents/E-zines")));
    CHECK_EQ_INT(kl_shelf_delete(root, "evil-kindling", &r), 0);
    CHECK_EQ_INT(r.moved, 1);
    CHECK_EQ_INT(r.failed, 0);
    CHECK_EQ_INT(r.removed, 1);
    CHECK(!exists(R("documents/evil-kindling")));
    CHECK_EQ_INT(fsize(R("documents/L'\xc3\xa9tranger.epub")), 22);
    /* a book outside the image can't be renamed into it: EXDEV, untouched */
    mkfile(R("Root.epub"), 25);
    errno = 0;
    CHECK_EQ_INT(kl_book_move(root, R("Root.epub"), R("documents"), out, sizeof out), -1);
    CHECK_EQ_INT(errno, EXDEV);
    CHECK_EQ_INT(fsize(R("Root.epub")), 25);
    CHECK_EQ_INT(kl_book_delete(root, R("Root.epub")), 0); /* on the root's own fs: fine */
    /* yet another filesystem below documents/: still refused */
    mkdirs("documents/Other");
    if (mount("none", R("documents/Other"), "tmpfs", 0, NULL) == 0) {
        mkfile(R("documents/Other/x.epub"), 26);
        errno = 0;
        CHECK_EQ_INT(kl_book_delete(root, R("documents/Other/x.epub")), -1);
        CHECK_EQ_INT(errno, EXDEV);
        CHECK_EQ_INT(fsize(R("documents/Other/x.epub")), 26);
        errno = 0;
        CHECK_EQ_INT(kl_shelf_delete(root, "Other", &r), -1);
        CHECK_EQ_INT(errno, EXDEV);
        CHECK_EQ_INT(fsize(R("documents/Other/x.epub")), 26);
    } else {
        CHECK(0);
    }
    /* kindling/ stays protected */
    mkfile(R("kindling/k.epub"), 1);
    errno = 0;
    CHECK_EQ_INT(kl_book_delete(root, R("kindling/k.epub")), -1);
    CHECK_EQ_INT(errno, EPERM);
}

static void test_documents_own_filesystem(void)
{
    fresh("docimg");
    mkdirs("documents");
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        if (enter_mount_ns() < 0 || mount("none", R("documents"), "tmpfs", 0, NULL) < 0) {
            fprintf(stderr, "  (no user/mount namespace: %s; documents image case skipped)\n",
                    strerror(errno));
            _exit(77);
        }
        docs_image_checks();
        printf("  (documents/ on its own filesystem: %d checks, %d failures)\n", th_checks,
               th_failures);
        fflush(NULL);
        _exit(th_failures ? 1 : 0);
    }
    int st = 0;
    CHECK(pid > 0 && waitpid(pid, &st, 0) == pid);
    CHECK(WIFEXITED(st) && (WEXITSTATUS(st) == 0 || WEXITSTATUS(st) == 77));
}

int main(void)
{
    snprintf(base, sizeof base, "%s/kl-fs-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(base))
        return 1;
    char *rb = realpath(base, NULL);
    snprintf(base, sizeof base, "%s", rb);
    free(rb);
    snprintf(root, sizeof root, "%s/storage", base);
    snprintf(outside, sizeof outside, "%s/outside", base);
    mkdir(root, 0755);
    mkdir(outside, 0755);
    printf("test_fsops\n");
    RUN(test_names_paths);
    RUN(test_list);
    RUN(test_confined);
    RUN(test_folders);
    RUN(test_delete);
    RUN(test_name_problem);
    RUN(test_unique_name_sequence);
    RUN(test_book_move);
    RUN(test_book_rename);
    RUN(test_rename_case_only);
    RUN(test_book_delete);
    RUN(test_shelf_create_rename);
    RUN(test_shelf_delete_keeps_other_files);
    RUN(test_shelf_delete_symlink_not_followed);
    RUN(test_unique_name_folder_clash);
    RUN(test_kindling_by_identity);
    RUN(test_kindling_stat_fails_closed);
    RUN(test_book_stem_leading_dot);
    RUN(test_move_creates_documents);
    RUN(test_documents_own_filesystem);
    nftw(base, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_fsops");
}
