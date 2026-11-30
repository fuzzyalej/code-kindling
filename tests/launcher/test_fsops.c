/* Host tests: file manager filesystem operations and path confinement. */
#define _GNU_SOURCE
#include "fsops.h"
#include "util.h"
#include "test-harness.h"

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
    nftw(base, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_fsops");
}
