/*
 * fsops.h — file-manager filesystem operations, confined to the storage
 * root (pure filesystem code, unit-tested).
 *
 * Confinement rules:
 *   - Paths are absolute and normalised (no trailing '/', no "." / ".."
 *     components); the root itself has no trailing '/'.
 *   - Entry names coming from the UI must be plain names: not "", ".",
 *     "..", and without '/'.
 *   - Lexical check: path == root or starts with root + "/".
 *   - Symlink check before entering/opening: realpath(path) must lie inside
 *     realpath(root), so a symlink can't lead out of the storage.
 *   - <root>/kindling (Code Kindling's rootfs image, boot flag, logs) is
 *     protected: it can be browsed but not deleted (nor anything in it).
 */
#ifndef KL_FSOPS_H
#define KL_FSOPS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *name;      /* malloc'd */
    int is_dir;      /* directory, or symlink to one */
    int is_link;
    uint64_t size;   /* files only */
} kl_entry_t;

typedef struct {
    kl_entry_t *v;
    int n, cap;
} kl_entries_t;

/* 1 if name is a plain entry name. */
int kl_name_valid(const char *name);
/* 1 if path is root or inside it (lexical). */
int kl_path_within(const char *root, const char *path);
/* out = dir/name; 0, or -1 if name is invalid, dir is outside root, or the
 * result doesn't fit. */
int kl_path_child(const char *root, const char *dir, const char *name, char *out, size_t n);
/* Parent of dir; -1 if dir is the root (or outside it). */
int kl_path_parent(const char *root, const char *dir, char *out, size_t n);
/* 1 if realpath(path) is inside realpath(root) (path must exist). */
int kl_path_confined(const char *root, const char *path);
/* Relative display path: "/" for the root, "/documents/x" below it. */
void kl_path_display(const char *root, const char *path, char *out, size_t n);
/* 1 if path is <root>/kindling or below it. */
int kl_path_protected(const char *root, const char *path);

/* List dir (hidden entries skipped): directories first, then files, each
 * case-insensitively sorted. Returns the count or -1 (errno). */
int kl_dir_list(const char *dir, kl_entries_t *out);
void kl_entries_free(kl_entries_t *e);

/* First of "New Folder", "New Folder 2", ... that doesn't exist in dir. */
int kl_next_folder_name(const char *dir, char *out, size_t n);
/* Create it; out gets the new name. 0 / -1 (errno). */
int kl_make_folder(const char *root, const char *dir, char *out, size_t n);

/* Count regular files and directories below path (not following
 * symlinks). */
void kl_count_tree(const char *path, long *files, long *dirs);
/* Delete a file, symlink (the link itself) or directory tree (depth-first,
 * never following symlinks, never crossing filesystems). Refuses the root,
 * protected paths and anything outside root: -1 with errno EPERM/EINVAL.
 * Returns 0 or -1. */
int kl_delete_path(const char *root, const char *path);

/* ---- Organize: books and shelves ----------------------------------------
 *
 * Every operation re-checks on resolved paths (realpath) that it stays inside
 * the storage root, never in <root>/kindling, never through a symlink, never
 * on another filesystem. Nothing is ever overwritten: rename(2) would replace
 * an existing file or empty folder silently, so the target is checked
 * (case-insensitively, as FAT matches names) right before every rename and
 * the operation fails with EEXIST instead. */

/* Strip leading/trailing blanks (space, tab, CR, LF, VT, FF) in place. */
void kl_name_trim(char *s);
/* NULL if name is acceptable, else the one-line message:
 * "Enter a name." / "A name can't be . or .." / "A name can't contain \ / : * ? \" < > |"
 * (also for bytes < 0x20) / "A name can't end with a dot." / "That name is too long." (> 200 bytes) */
const char *kl_name_problem(const char *name);
/* kl_name_problem, then for shelves (folders in documents/): "A shelf name can't start
 * with a dot." (hidden, never listed) / "A shelf name can't end with .sdr." (looks like
 * a KOReader sidecar: skipped by the library, and a book of that stem would claim it). */
const char *kl_shelf_name_problem(const char *name);
/* kl_name_problem, then for a book's new stem: "A book name can't start with a dot."
 * (a hidden file: the library would no longer list the book). */
const char *kl_book_stem_problem(const char *stem);
/* 1 if dir has an entry whose name equals name ignoring ASCII case, other than `except`
 * (exact name, may be NULL); 0 if not; -1 if dir can't be read (callers treat
 * any non-zero as taken). */
int kl_dir_has_ci(const char *dir, const char *name, const char *except);
/* For a file name: name, else "<stem> (2)<.ext>", "(3)", … — the first with no
 * case-insensitive clash in dir (whatever kind of entry clashes). The suffix goes before
 * the last '.'; names without one (or with only a leading '.') get it at the end. Folders
 * are never suffixed by these operations (shelf create/rename refuse a clash). 0 / -1. */
int kl_unique_name(const char *dir, const char *name, char *out, size_t n);
int kl_sdr_path(const char *book, char *out, size_t n);   /* "<dir>/<stem>.sdr" */
/* Every book operation: book is a regular file (lstat) with a book extension inside root, not
 * protected (and <root>/kindling must exist or clearly not exist: any other stat failure
 * refuses with EPERM); the destination is a confined directory on the same filesystem (st_dev), else -1
 * with errno EINVAL / EPERM / EXDEV. kindling/ is recognised by name and by identity (dev+ino
 * of every folder up to the root: FAT matches "Kindling" too). out (may be NULL) gets the
 * book's new path.
 * KOReader sidecar <stem>.sdr: it follows the book (to the new stem; a move picks a suffix
 * free for both the book and its .sdr) only if it is a real folder holding only non-book
 * files, no other book in the folder has the same stem (Dune.epub + Dune.pdf share
 * Dune.sdr), and it holds no metadata.<x>.lua(.old) of another extension (KOReader opens
 * formats the launcher doesn't list: html, rtf, md, ...). Otherwise, or if its target is taken, it stays in place (logged). */
int kl_book_move(const char *root, const char *book, const char *dest_dir, char *out, size_t n);
/* stem is trimmed, the extension kept; a case-only change is allowed. EEXIST if another entry
 * is named <stem><ext> (any case), EINVAL if kl_book_stem_problem refuses the stem or
 * kl_name_problem the name. */
int kl_book_rename(const char *root, const char *book, const char *stem, char *out, size_t n);
/* Unlinks the book, then its sidecar: an own one is deleted (never following symlinks); a
 * shared one loses only the book's metadata.<ext>.lua (+ .old); any other (holding folders or
 * books, or not a folder) is kept and logged. */
int kl_book_delete(const char *root, const char *book);
/* Shelves = folders directly in <root>/documents (created by kl_shelf_create if missing).
 * Names are trimmed and checked with kl_shelf_name_problem (EINVAL). */
int kl_shelf_create(const char *root, const char *name);              /* EEXIST, EINVAL */
int kl_shelf_rename(const char *root, const char *old, const char *name); /* case-only change allowed */
typedef struct { int moved, failed, kept_files, removed; } kl_shelf_del_t;
/* Move every book below the shelf (any depth, symlinks not followed, no other
 * filesystem; not inside hidden or *.sdr folders) with its .sdr into documents/
 * (suffixed like a move, free for the book and its .sdr), then rmdir the emptied folders bottom-up. Non-book files are
 * never deleted: kept_files counts what is left (symlinks included) and removed = 1
 * only if the shelf folder itself went. 0, or -1 if the shelf is invalid. */
int kl_shelf_delete(const char *root, const char *name, kl_shelf_del_t *res);
/* The same, calling moved(old, new, ctx) after each book moved (resolved paths). */
typedef void (*kl_moved_fn)(const char *oldpath, const char *newpath, void *ctx);
int kl_shelf_delete_cb(const char *root, const char *name, kl_shelf_del_t *res,
                       kl_moved_fn moved, void *ctx);

#endif
