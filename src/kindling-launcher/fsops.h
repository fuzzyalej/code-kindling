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

#endif
