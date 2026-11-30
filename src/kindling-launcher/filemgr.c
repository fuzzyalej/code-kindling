/*
 * filemgr.c — the Files screen: browse the storage, open books, create
 * folders, delete (long-press). Confined to the storage root (fsops.h).
 *
 *   /documents/Comics            12 items  [+ Folder]
 *   ..  up one level
 *   [dir]  Folder name                       >
 *   [EPUB] Book.epub   1.2 MB
 *   pager
 *
 * Tap a folder = enter, tap a book = open with KOReader, tap another file =
 * explanation; long-press anything = delete (confirm dialog). The kindling/
 * system folder can be browsed but not deleted.
 */
#define _GNU_SOURCE
#include "fsops.h"
#include "paths.h"
#include "ui.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define NEWDIR_W 170

void filemgr_init(filemgr_t *f)
{
    memset(f, 0, sizeof *f);
}

void filemgr_free(filemgr_t *f)
{
    kl_entries_free(&f->entries);
}

static int at_root(const filemgr_t *f)
{
    return !strcmp(f->cwd, kl_storage_root());
}

void filemgr_load(filemgr_t *f)
{
    const char *root = kl_storage_root();
    if (!f->cwd[0] || !kl_path_within(root, f->cwd) ||
        (!at_root(f) && !kl_path_confined(root, f->cwd)))
        kl_strlcpy(f->cwd, root, sizeof f->cwd);
    f->error = 0;
    if (kl_dir_list(f->cwd, &f->entries) < 0) {
        f->error = errno ? errno : EIO;
        /* directory vanished (deleted over scp?): fall back to the root */
        if (!at_root(f)) {
            kl_strlcpy(f->cwd, root, sizeof f->cwd);
            f->error = kl_dir_list(f->cwd, &f->entries) < 0 ? (errno ? errno : EIO) : 0;
        }
    }
    f->loaded = 1;
}

/* Row index -> entry index; -1 for the ".." row. */
static int nitems(const filemgr_t *f)
{
    return f->entries.n + (at_root(f) ? 0 : 1);
}

static int entry_of(const filemgr_t *f, int item)
{
    return at_root(f) ? item : item - 1;
}

static kl_list_layout_t layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, KL_PAGER_H, KL_ROW_H);
}

static kindle_rect_t newdir_rect(const kl_list_layout_t *l)
{
    kindle_rect_t h = kl_list_header(l);
    return (kindle_rect_t){h.x + h.w - KL_MARGIN - NEWDIR_W, h.y + 6, NEWDIR_W, h.h - 12};
}

static void draw_folder_icon(kl_ui_t *ui, int x, int y)
{
    /* 36x28 folder: tab + body */
    kindle_fb_rect(ui->fb, (kindle_rect_t){x, y, 15, 6}, KINDLE_GRAY(4));
    kindle_fb_rect(ui->fb, (kindle_rect_t){x, y + 4, 36, 24}, KINDLE_GRAY(4));
    kindle_fb_rect(ui->fb, (kindle_rect_t){x + 3, y + 9, 30, 16}, KINDLE_GRAY(12));
}

static void draw_file_icon(kl_ui_t *ui, int x, int y, int book)
{
    /* 26x32 page with a folded corner; books get three text lines */
    kindle_rect_t r = {x + 5, y, 26, 32};
    kindle_fb_rect_outline(ui->fb, r, 2, KINDLE_GRAY(4));
    kindle_fb_rect(ui->fb, (kindle_rect_t){r.x + r.w - 8, r.y, 8, 8}, KINDLE_WHITE);
    kindle_fb_vline(ui->fb, r.x + r.w - 8, r.y, 8, KINDLE_GRAY(4));
    kindle_fb_hline(ui->fb, r.x + r.w - 8, r.y + 8, 8, KINDLE_GRAY(4));
    kindle_fb_vline(ui->fb, r.x + r.w - 1, r.y + 8, r.h - 8, KINDLE_GRAY(4));
    if (book)
        for (int i = 0; i < 3; i++)
            kindle_fb_hline(ui->fb, r.x + 5, r.y + 13 + 5 * i, r.w - 10, KINDLE_GRAY(6));
}

static void draw_row(filemgr_t *f, kl_ui_t *ui, kindle_rect_t r, int item)
{
    int lh_m = ui_line_h(ui->font_m), lh_s = ui_line_h(ui->font_s);
    int tx = r.x + KL_MARGIN + 52, tw = r.w - (tx - r.x) - KL_MARGIN - 40;
    int e = entry_of(f, item);
    if (e < 0) {
        ui_text_in(ui, ui->font_l, (kindle_rect_t){r.x + KL_MARGIN, r.y, 50, r.h}, 0, KL_ALIGN_LEFT,
                   "\xe2\x86\xb0", KINDLE_GRAY(3)); /* ↰ */
        kindle_rect_t tr = {tx, r.y, tw, r.h};
        ui_text_in(ui, ui->font_m, tr, 0, KL_ALIGN_LEFT, "..   (up one level)", KINDLE_BLACK);
    } else {
        const kl_entry_t *en = &f->entries.v[e];
        int top = r.y + (r.h - lh_m - lh_s) / 2;
        char meta[96];
        if (en->is_dir) {
            draw_folder_icon(ui, r.x + KL_MARGIN, r.y + (r.h - 28) / 2);
            snprintf(meta, sizeof meta, "Folder%s", en->is_link ? " (link)" : "");
            ui_text_in(ui, ui->font_l, (kindle_rect_t){r.x + r.w - KL_MARGIN - 30, r.y, 30, r.h}, 0,
                       KL_ALIGN_RIGHT, "\xe2\x80\xba", KINDLE_GRAY(3));
        } else {
            kl_format_t fmt = kl_format_of(en->name);
            char size[32];
            kl_human_size(en->size, size, sizeof size);
            draw_file_icon(ui, r.x + KL_MARGIN, r.y + (r.h - 32) / 2, fmt != KL_FMT_NONE);
            snprintf(meta, sizeof meta, "%s%s%s%s", size, fmt ? "  \xc2\xb7  " : "",
                     fmt ? kl_format_label(fmt) : "", en->is_link ? "  \xc2\xb7  link" : "");
        }
        ui_text_at(ui, ui->font_m, tx, top, tw, en->name, KINDLE_BLACK);
        ui_text_at(ui, ui->font_s, tx, top + lh_m, tw, meta, KINDLE_GRAY(5));
    }
    kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
}

void filemgr_draw(filemgr_t *f, kl_ui_t *ui)
{
    if (!f->loaded)
        filemgr_load(f);
    kl_list_layout_t l = layout(ui);
    ui_clear(ui, l.area);
    int rows = kl_list_rows(&l), n = nitems(f);
    f->page = kl_page_clamp(f->page, n, rows);

    char disp[PATH_MAX], sub[48];
    kl_path_display(kl_storage_root(), f->cwd, disp, sizeof disp);
    snprintf(sub, sizeof sub, "%d item%s", f->entries.n, f->entries.n == 1 ? "" : "s");
    kindle_rect_t hr = kl_list_header(&l);
    kindle_rect_t tr = {hr.x, hr.y, hr.w - NEWDIR_W - KL_MARGIN, hr.h};
    ui_header(ui, tr, at_root(f) ? "Storage" : disp, sub);
    kindle_fb_hline(ui->fb, hr.x, hr.y + hr.h - 2, hr.w, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, hr.x, hr.y + hr.h - 1, hr.w, KINDLE_BLACK);
    ui_button(ui, newdir_rect(&l), "+ Folder", 0);

    if (f->error) {
        char m[160];
        snprintf(m, sizeof m, "Cannot read this folder: %s", strerror(f->error));
        ui_text_wrap(ui, ui->font_m, kl_inset(kl_list_row(&l, 1), KL_MARGIN), m, KINDLE_GRAY(3));
    } else if (n == 0) {
        ui_text_in(ui, ui->font_m, kl_list_row(&l, 1), KL_MARGIN, KL_ALIGN_CENTER, "This folder is empty",
                   KINDLE_GRAY(5));
    }
    for (int i = 0; i < rows; i++) {
        int item = f->page * rows + i;
        if (item >= n)
            break;
        draw_row(f, ui, kl_list_row(&l, i), item);
    }
    ui_pager(ui, kl_list_pager(&l), f->page, kl_page_count(n, rows));
}

static kl_action_t act(kl_act_type_t t)
{
    kl_action_t a;
    a.type = t;
    a.path[0] = '\0';
    return a;
}

static void go_to(filemgr_t *f, const char *path)
{
    kl_strlcpy(f->cwd, path, sizeof f->cwd);
    f->page = 0;
    filemgr_load(f);
}

static void confirm_delete(filemgr_t *f, kl_ui_t *ui, const kl_entry_t *en, const char *path)
{
    const char *root = kl_storage_root();
    char msg[PATH_MAX + 200];
    if (kl_path_protected(root, path)) {
        ui_message(ui, "Protected", "The kindling folder holds Code Kindling's own system files "
                                    "(rootfs image, boot flag, logs) and can't be deleted here.",
                   10000);
        return;
    }
    if (en->is_dir && !en->is_link) {
        long files, dirs;
        kl_count_tree(path, &files, &dirs);
        snprintf(msg, sizeof msg, "Delete the folder \"%s\" and everything in it (%ld file%s, %ld folder%s)?",
                 en->name, files, files == 1 ? "" : "s", dirs, dirs == 1 ? "" : "s");
    } else if (en->is_link) {
        snprintf(msg, sizeof msg, "Delete the link \"%s\"? (Its target is not touched.)", en->name);
    } else {
        char size[32];
        kl_human_size(en->size, size, sizeof size);
        snprintf(msg, sizeof msg, "Delete \"%s\" (%s)? This cannot be undone.", en->name, size);
    }
    if (ui_confirm(ui, "Delete", msg, "Cancel", "Delete") != 1)
        return;
    if (kl_delete_path(root, path) < 0) {
        snprintf(msg, sizeof msg, "Could not delete \"%s\": %s", en->name, strerror(errno));
        ui_message(ui, "Delete failed", msg, 10000);
    }
    f->changed = 1;
}

kl_action_t filemgr_handle(filemgr_t *f, kl_ui_t *ui, const kindle_event_t *ev)
{
    const char *root = kl_storage_root();
    kl_list_layout_t l = layout(ui);
    int rows = kl_list_rows(&l), n = nitems(f);

    if (ev->type == KINDLE_EVENT_SWIPE) {
        int d = (ev->swipe.dir == KINDLE_SWIPE_LEFT || ev->swipe.dir == KINDLE_SWIPE_UP) ? 1 : -1;
        int np = kl_page_clamp(f->page + d, n, rows);
        if (np == f->page)
            return act(KL_ACT_NONE);
        f->page = np;
        return act(KL_ACT_REDRAW);
    }
    int lp = ev->type == KINDLE_EVENT_LONG_PRESS;
    if (ev->type != KINDLE_EVENT_TAP && !lp)
        return act(KL_ACT_NONE);
    int x = lp ? ev->long_press.x : ev->tap.x, y = lp ? ev->long_press.y : ev->tap.y;

    if (!lp && kindle_rect_contains(newdir_rect(&l), x, y)) {
        ui_flash(ui, newdir_rect(&l));
        char name[64];
        if (kl_make_folder(root, f->cwd, name, sizeof name) < 0) {
            char m[160];
            snprintf(m, sizeof m, "Could not create a folder here: %s", strerror(errno));
            ui_message(ui, "New folder", m, 8000);
        } else {
            char m[200];
            snprintf(m, sizeof m, "Created \"%s\". Rename it over scp/SFTP (no keyboard yet).", name);
            ui_message(ui, "New folder", m, 5000);
            f->changed = 1;
        }
        filemgr_load(f);
        return act(KL_ACT_REDRAW);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph != KL_PAGER_NONE && !lp) {
        int np = kl_page_clamp(f->page + (ph == KL_PAGER_NEXT ? 1 : -1), n, rows);
        if (np == f->page)
            return act(KL_ACT_NONE);
        f->page = np;
        return act(KL_ACT_REDRAW);
    }
    int row = kl_list_row_hit(&l, x, y);
    int item = row >= 0 ? f->page * rows + row : -1;
    if (item < 0 || item >= n)
        return act(KL_ACT_NONE);
    int e = entry_of(f, item);
    ui_flash(ui, kl_list_row(&l, row));
    char path[PATH_MAX];
    if (e < 0) { /* ".." */
        if (kl_path_parent(root, f->cwd, path, sizeof path) == 0)
            go_to(f, path);
        return act(KL_ACT_REDRAW);
    }
    kl_entry_t en = f->entries.v[e]; /* copy: reload frees names */
    if (kl_path_child(root, f->cwd, en.name, path, sizeof path) < 0) {
        ui_message(ui, "Files", "This name can't be handled (path too long).", 6000);
        return act(KL_ACT_REDRAW);
    }
    if (lp) {
        confirm_delete(f, ui, &en, path);
        filemgr_load(f);
        return act(KL_ACT_REDRAW);
    }
    if (en.is_dir) {
        if (!kl_path_confined(root, path)) {
            ui_message(ui, "Files", "This link points outside the Kindle storage and can't be opened.",
                       8000);
            return act(KL_ACT_REDRAW);
        }
        go_to(f, path);
        return act(KL_ACT_REDRAW);
    }
    if (kl_format_of(en.name) == KL_FMT_NONE) {
        char m[PATH_MAX + 160];
        snprintf(m, sizeof m, "\"%s\" is not a book format KOReader opens here "
                              "(EPUB, PDF, CBZ, CBR, DJVU, MOBI, AZW, FB2, TXT).\n"
                              "Long-press it to delete.", en.name);
        ui_message(ui, "Files", m, 10000);
        return act(KL_ACT_REDRAW);
    }
    if (!kl_path_confined(root, path)) {
        ui_message(ui, "Files", "This link points outside the Kindle storage and can't be opened.", 8000);
        return act(KL_ACT_REDRAW);
    }
    kl_action_t a = act(KL_ACT_OPEN_FILE);
    kl_strlcpy(a.path, path, sizeof a.path);
    return a;
}
