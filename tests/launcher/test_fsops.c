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
#include <sys/stat.h>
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

/* stderr capture: expected fsops log lines go to a file, not the test output. */
static char cap_buf[4096];
static int cap_fd = -1;

static void cap_begin(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/stderr.txt", base);
    fflush(stderr);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    cap_fd = dup(2);
    if (fd >= 0) {
        dup2(fd, 2);
        close(fd);
    }
}

/* Restore stderr; the captured text is in cap_buf. */
static const char *cap_end(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/stderr.txt", base);
    fflush(stderr);
    if (cap_fd >= 0) {
        dup2(cap_fd, 2);
        close(cap_fd);
        cap_fd = -1;
    }
    if (kl_read_file(p, cap_buf, sizeof cap_buf) < 0)
        cap_buf[0] = '\0';
    unlink(p);
    return cap_buf;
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
    CHECK_EQ_INT(kl_sdr_path("/s/documents/A b.epub", out, sizeof out), 0);
    CHECK_EQ_STR(out, "/s/documents/A b.sdr");
    CHECK_EQ_INT(kl_sdr_path("/s/documents/x.y.pdf", out, sizeof out), 0);
    CHECK_EQ_STR(out, "/s/documents/x.y.sdr");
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
    CHECK(exists(R("documents/S/a.sdr/x.lua")));
    CHECK(!exists(R("documents/a.epub")));
    CHECK(!exists(R("documents/a.sdr")));
    /* clash in S: suffixed, nothing overwritten */
    mkdirs("documents/a.sdr");
    mkfile(R("documents/a.epub"), 20);
    mkfile(R("documents/a.sdr/y.lua"), 4);
    CHECK_EQ_INT(kl_book_move(root, R("documents/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a (2).epub"));
    CHECK_EQ_INT(fsize(R("documents/S/a (2).epub")), 20);
    CHECK(exists(R("documents/S/a (2).sdr/y.lua")));
    CHECK_EQ_INT(fsize(R("documents/S/a.epub")), 10);
    CHECK(exists(R("documents/S/a.sdr/x.lua")));
    CHECK(!exists(R("documents/S/a.sdr/y.lua")));
    /* into its own directory: nothing happens */
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/a.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/a.epub"));
    CHECK_EQ_INT(fsize(R("documents/S/a.epub")), 10);
    CHECK(exists(R("documents/S/a.sdr/x.lua")));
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

static void test_move_sdr_target_taken(void)
{
    fresh("sdrtaken");
    char out[PATH_MAX];
    mkdirs("documents/b.sdr");
    mkdirs("documents/S/b (2).sdr");
    mkfile(R("documents/b.epub"), 30);
    mkfile(R("documents/b.sdr/m.lua"), 3);
    mkfile(R("documents/S/b.epub"), 7);
    mkfile(R("documents/S/b (2).sdr/keep.lua"), 9);
    /* the suffix is chosen free for both the book and its sidecar: the
     * orphan "b (2).sdr" is neither adopted nor touched */
    CHECK_EQ_INT(kl_book_move(root, R("documents/b.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/b (3).epub"));
    CHECK_EQ_INT(fsize(R("documents/S/b (3).epub")), 30);
    CHECK_EQ_INT(fsize(R("documents/S/b (3).sdr/m.lua")), 3);
    CHECK_EQ_INT(fsize(R("documents/S/b.epub")), 7);
    CHECK(!exists(R("documents/S/b (2).epub")));
    CHECK(!exists(R("documents/b.sdr")));
    CHECK_EQ_INT(fsize(R("documents/S/b (2).sdr/keep.lua")), 9);
    CHECK_EQ_INT(count_entries(R("documents/S/b (2).sdr")), 1);
    /* a book without a sidecar takes the first free book name */
    mkfile(R("documents/c.epub"), 2);
    mkdirs("documents/S/c (2).sdr");
    mkfile(R("documents/S/c.epub"), 1);
    CHECK_EQ_INT(kl_book_move(root, R("documents/c.epub"), R("documents/S"), out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/S/c (2).epub"));
    /* the sidecar's target taken at rename time: the book goes, the sidecar
     * stays (logged) */
    mkdirs("documents/g.sdr");
    mkdirs("documents/H.sdr");
    mkfile(R("documents/g.epub"), 1);
    mkfile(R("documents/g.sdr/g.lua"), 1);
    mkfile(R("documents/H.sdr/h.lua"), 1);
    cap_begin();
    int rc = kl_book_rename(root, R("documents/g.epub"), "H", out, sizeof out);
    CHECK(strstr(cap_end(), "g.sdr left in place") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(exists(R("documents/H.epub")));
    CHECK(exists(R("documents/g.sdr/g.lua")));
    CHECK(exists(R("documents/H.sdr/h.lua")));
    CHECK(!exists(R("documents/H.sdr/g.lua")));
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
    CHECK(exists(R("documents/New Name.sdr/x.lua")));
    CHECK(!exists(R("documents/a.epub")));
    CHECK(!exists(R("documents/a.sdr")));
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
    mkdirs("documents/dune.sdr");
    mkfile(R("documents/dune.epub"), 8);
    mkfile(R("documents/dune.sdr/x.lua"), 1);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/dune.epub"), "Dune", out, sizeof out), 0);
    CHECK_EQ_STR(out, R("documents/Dune.epub"));
    CHECK(has_exact(R("documents"), "Dune.epub"));
    CHECK(has_exact(R("documents"), "Dune.sdr"));
    CHECK(!has_exact(R("documents"), "dune.epub"));
    CHECK(!has_exact(R("documents"), "dune.sdr"));
    CHECK_EQ_INT(fsize(R("documents/Dune.epub")), 8);
    CHECK(exists(R("documents/Dune.sdr/x.lua")));
    CHECK_EQ_INT(count_entries(R("documents")), 3);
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
    mkfile(R("documents/a.sdr/x.lua"), 1);
    mkfile(R("documents/ab.pdf"), 1);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/a.epub")), 0);
    CHECK(!exists(R("documents/a.epub")));
    CHECK(!exists(R("documents/a.sdr")));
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
    /* symlinked book / sidecar: the targets survive */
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
    cap_begin();
    int rc = kl_book_delete(root, R("documents/b.epub"));
    CHECK(strstr(cap_end(), "b.sdr kept") != NULL);
    CHECK_EQ_INT(rc, 0);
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
    CHECK_EQ_INT(kl_shelf_create(root, "Notes.sdr"), -1);
    CHECK_EQ_INT(kl_shelf_create(root, "Notes.SDR"), -1);
    CHECK(!exists(R("documents/Notes.sdr")));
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
    CHECK_EQ_INT(kl_shelf_rename(root, "Plans", "Plans.sdr"), -1);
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
    mkfile(R("documents/S/sub/b.sdr/m.lua"), 13);
    mkfile(R("documents/S/cover.jpg"), 14);
    mkfile(R("documents/S/sub/readme.md"), 15);
    mkfile(R("documents/a.epub"), 16);
    CHECK_EQ_INT(kl_shelf_delete(root, "S", &r), 0);
    CHECK_EQ_INT(r.moved, 2);
    CHECK_EQ_INT(r.failed, 0);
    CHECK_EQ_INT(r.kept_files, 2);
    CHECK_EQ_INT(r.removed, 0);
    CHECK_EQ_INT(fsize(R("documents/a.epub")), 16);
    CHECK_EQ_INT(fsize(R("documents/a (2).epub")), 11);
    CHECK_EQ_INT(fsize(R("documents/b.pdf")), 12);
    CHECK_EQ_INT(fsize(R("documents/b.sdr/m.lua")), 13);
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

static void test_shared_sidecar(void)
{
    /* KOReader: Dune.epub and Dune.pdf share Dune.sdr (metadata.<ext>.lua each) */
    fresh("shared");
    char out[PATH_MAX];
    mkdirs("documents/Dune.sdr");
    mkdirs("documents/S");
    mkfile(R("documents/Dune.epub"), 1);
    mkfile(R("documents/Dune.PDF"), 2);
    mkfile(R("documents/Dune.sdr/metadata.epub.lua"), 3);
    mkfile(R("documents/Dune.sdr/metadata.epub.lua.old"), 3);
    mkfile(R("documents/Dune.sdr/metadata.PDF.lua"), 4);
    /* move and rename leave a shared sidecar in place */
    cap_begin();
    int rc = kl_book_move(root, R("documents/Dune.epub"), R("documents/S"), out, sizeof out);
    CHECK(strstr(cap_end(), "shared with another book") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(exists(R("documents/S/Dune.epub")));
    CHECK(!exists(R("documents/S/Dune.sdr")));
    CHECK_EQ_INT(count_entries(R("documents/Dune.sdr")), 3);
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/Dune.epub"), R("documents"), out, sizeof out), 0);
    cap_begin();
    rc = kl_book_rename(root, R("documents/Dune.epub"), "Arrakis", out, sizeof out);
    CHECK(strstr(cap_end(), "shared with another book") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(!exists(R("documents/Arrakis.sdr")));
    CHECK_EQ_INT(count_entries(R("documents/Dune.sdr")), 3);
    CHECK_EQ_INT(kl_book_rename(root, R("documents/Arrakis.epub"), "Dune", out, sizeof out), 0);
    /* delete removes only the book's own metadata files */
    CHECK_EQ_INT(kl_book_delete(root, R("documents/Dune.epub")), 0);
    CHECK(!exists(R("documents/Dune.epub")));
    CHECK(!exists(R("documents/Dune.sdr/metadata.epub.lua")));
    CHECK(!exists(R("documents/Dune.sdr/metadata.epub.lua.old")));
    CHECK_EQ_INT(fsize(R("documents/Dune.sdr/metadata.PDF.lua")), 4);
    CHECK_EQ_INT(fsize(R("documents/Dune.PDF")), 2);
    /* now alone: the sidecar is the PDF's own and goes with it */
    CHECK_EQ_INT(kl_book_delete(root, R("documents/Dune.PDF")), 0);
    CHECK(!exists(R("documents/Dune.sdr")));
}

static void test_sdr_named_folder_safe(void)
{
    /* a folder that only looks like a sidecar (made over scp) is never
     * deleted or carried away with a book */
    fresh("sdrfolder");
    char out[PATH_MAX];
    CHECK_EQ_STR(kl_shelf_name_problem("Notes.sdr"), "A shelf name can't end with .sdr.");
    CHECK_EQ_STR(kl_shelf_name_problem("x.SdR"), "A shelf name can't end with .sdr.");
    CHECK_EQ_STR(kl_shelf_name_problem(".shelf"), "A shelf name can't start with a dot.");
    CHECK_EQ_STR(kl_shelf_name_problem(""), MSG_EMPTY);
    CHECK_EQ_STR(kl_shelf_name_problem("a:b"), MSG_CHARS);
    CHECK(kl_shelf_name_problem("sdr") == NULL);
    CHECK(kl_shelf_name_problem("Notes.sdrx") == NULL);
    mkdirs("documents/Notes.sdr");
    mkdirs("documents/Sub.sdr/inner");
    mkdirs("documents/S");
    mkfile(R("documents/Notes.epub"), 1);
    mkfile(R("documents/Notes.sdr/other.epub"), 5);
    mkfile(R("documents/Sub.epub"), 1);
    mkfile(R("documents/Sub.sdr/inner/n.txt"), 6);
    cap_begin();
    int rc = kl_book_delete(root, R("documents/Notes.epub"));
    CHECK(strstr(cap_end(), "holds folders or books") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(!exists(R("documents/Notes.epub")));
    CHECK_EQ_INT(fsize(R("documents/Notes.sdr/other.epub")), 5);
    cap_begin();
    rc = kl_book_move(root, R("documents/Sub.epub"), R("documents/S"), out, sizeof out);
    CHECK(strstr(cap_end(), "holds folders or books") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(exists(R("documents/S/Sub.epub")));
    CHECK_EQ_INT(fsize(R("documents/Sub.sdr/inner/n.txt")), 6);
    cap_begin();
    rc = kl_book_delete(root, R("documents/S/Sub.epub"));
    cap_end();
    CHECK_EQ_INT(rc, 0);
    CHECK_EQ_INT(fsize(R("documents/Sub.sdr/inner/n.txt")), 6);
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

static void test_sidecar_foreign_metadata(void)
{
    /* Dune.html is no launcher book, but KOReader reads it and keeps its
     * state in the same Dune.sdr: never deleted or carried away */
    fresh("foreignmeta");
    char out[PATH_MAX];
    mkdirs("documents/Dune.sdr");
    mkdirs("documents/S");
    mkfile(R("documents/Dune.epub"), 1);
    mkfile(R("documents/Dune.html"), 2);
    mkfile(R("documents/Dune.sdr/metadata.EPUB.lua"), 3);
    mkfile(R("documents/Dune.sdr/metadata.html.lua"), 4);
    cap_begin();
    int rc = kl_book_move(root, R("documents/Dune.epub"), R("documents/S"), out, sizeof out);
    CHECK(strstr(cap_end(), "shared with another book") != NULL);
    CHECK_EQ_INT(rc, 0);
    CHECK(!exists(R("documents/S/Dune.sdr")));
    CHECK_EQ_INT(count_entries(R("documents/Dune.sdr")), 2);
    CHECK_EQ_INT(kl_book_move(root, R("documents/S/Dune.epub"), R("documents"), out, sizeof out), 0);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/Dune.epub")), 0);
    CHECK(!exists(R("documents/Dune.sdr/metadata.EPUB.lua")));
    CHECK_EQ_INT(fsize(R("documents/Dune.sdr/metadata.html.lua")), 4);
    /* even with the other file gone (only its .lua.old left) */
    mkdirs("documents/X.sdr");
    mkfile(R("documents/X.epub"), 1);
    mkfile(R("documents/X.sdr/metadata.epub.lua"), 1);
    mkfile(R("documents/X.sdr/metadata.rtf.lua.old"), 5);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/X.epub")), 0);
    CHECK(!exists(R("documents/X.sdr/metadata.epub.lua")));
    CHECK_EQ_INT(fsize(R("documents/X.sdr/metadata.rtf.lua.old")), 5);
    /* only its own metadata (+ .old, any case): the sidecar is its own */
    mkdirs("documents/Y.sdr");
    mkfile(R("documents/Y.epub"), 1);
    mkfile(R("documents/Y.sdr/metadata.Epub.lua"), 1);
    mkfile(R("documents/Y.sdr/metadata.epub.lua.old"), 1);
    mkfile(R("documents/Y.sdr/notes.txt.bak"), 1);
    CHECK_EQ_INT(kl_book_delete(root, R("documents/Y.epub")), 0);
    CHECK(!exists(R("documents/Y.sdr")));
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
    RUN(test_move_sdr_target_taken);
    RUN(test_book_rename);
    RUN(test_rename_case_only);
    RUN(test_book_delete);
    RUN(test_shelf_create_rename);
    RUN(test_shelf_delete_keeps_other_files);
    RUN(test_shelf_delete_symlink_not_followed);
    RUN(test_unique_name_folder_clash);
    RUN(test_shared_sidecar);
    RUN(test_sdr_named_folder_safe);
    RUN(test_kindling_by_identity);
    RUN(test_sidecar_foreign_metadata);
    RUN(test_kindling_stat_fails_closed);
    RUN(test_book_stem_leading_dot);
    RUN(test_move_creates_documents);
    nftw(base, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_fsops");
}
