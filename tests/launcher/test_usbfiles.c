/* Host tests: USB file transfer state files and predicates (usbfiles.c). */
#define _GNU_SOURCE
#include "usbfiles.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static char tmp[256];

static const char *P(const char *rel)
{
    static char b[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s/%s", tmp, rel);
    return b[i];
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

static void test_state_missing_defaults(void)
{
    setenv("KINDLING_USB_STATE", P("no-such-usb"), 1);
    kl_usb_state_t st;
    memset(&st, 'x', sizeof st);
    CHECK_EQ_INT(kl_usb_state_read(&st), 0);
    CHECK_EQ_STR(st.mode, "network");
    CHECK_EQ_STR(st.link, "none");
    CHECK_EQ_INT(st.attached, 0);
    setenv("KINDLING_DOCIMG_STATE", P("no-such-docimg"), 1);
    kl_docimg_state_t d;
    CHECK_EQ_INT(kl_docimg_state_read(&d), 0);
    CHECK_EQ_STR(d.state, "folder");
    CHECK_EQ_STR(d.reason, "");
    /* a directory can't be read: -1, defaults kept */
    setenv("KINDLING_USB_STATE", tmp, 1);
    CHECK_EQ_INT(kl_usb_state_read(&st), -1);
    CHECK_EQ_STR(st.mode, "network");
}

static void test_state_parse_files_host(void)
{
    put(P("usb"), "mode=files\nlink=host\nmedium=attached\n");
    setenv("KINDLING_USB_STATE", P("usb"), 1);
    kl_usb_state_t st;
    CHECK_EQ_INT(kl_usb_state_read(&st), 0);
    CHECK_EQ_STR(st.mode, "files");
    CHECK_EQ_STR(st.link, "host");
    CHECK_EQ_INT(st.attached, 1);
    /* junk and unknown values are ignored, the rest still counts */
    kl_usb_state_parse("garbage\nmode=bogus\nlink=charger\r\nmedium=none\nx=y", &st);
    CHECK_EQ_STR(st.mode, "network");
    CHECK_EQ_STR(st.link, "charger");
    CHECK_EQ_INT(st.attached, 0);
    kl_usb_state_parse("mode=none", &st);
    CHECK_EQ_STR(st.mode, "none");
}

static kl_usb_state_t S(const char *mode, const char *link, int attached)
{
    kl_usb_state_t st;
    kl_usb_state_parse("", &st);
    snprintf(st.mode, sizeof st.mode, "%s", mode);
    snprintf(st.link, sizeof st.link, "%s", link);
    st.attached = attached;
    return st;
}

static kl_usb_edge_t fresh = {"", 0};

static void test_wants_screen_host(void)
{
    kl_usb_state_t st = S("files", "host", 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 1);
    st = S("files", "none", 1); /* attached: the screen until detached */
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 1);
    st = S("network", "host", 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 0);
    st = S("none", "host", 1);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 0);
}

static void test_wants_screen_charger_no(void)
{
    kl_usb_state_t st = S("files", "charger", 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 0);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &fresh), 0); /* auto detection: no button either */
    st = S("files", "none", 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 0);
    st = S("files", "unknown", 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 0);
}

static void test_wants_button_manual(void)
{
    kl_usb_state_t st = S("files", "unknown", 0);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &fresh), 1);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 0, &fresh), 0);
    st = S("network", "unknown", 0);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &fresh), 0);
    /* powerd's status file says whether a charger is plugged in */
    setenv("KINDLING_STATUS", P("status"), 1);
    put(P("status"), "battery=80\ncharging=1\ncharger_online=1\n");
    CHECK_EQ_INT(kl_usb_charger_online(), 1);
    put(P("status"), "battery=80\ncharging=0\ncharger_online=0\n");
    CHECK_EQ_INT(kl_usb_charger_online(), 0);
    unlink(P("status"));
    CHECK_EQ_INT(kl_usb_charger_online(), 0);
}

static void test_wants_button_attached_no(void)
{
    kl_usb_state_t st = S("files", "unknown", 1);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &fresh), 0);
    CHECK_EQ_INT(kl_usb_wants_screen(&st), 1);
}

/* host comes -> attach once; eject with the cable in -> no second attach;
 * unplug and plug again -> attach again */
static void test_no_reattach_after_eject(void)
{
    kl_usb_edge_t e;
    kl_usb_edge_init(&e);
    kl_usb_state_t st = S("files", "none", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
    st = S("files", "host", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 1); /* the edge */
    kl_usb_edge_used(&e);                          /* the screen ran */
    st = S("files", "host", 1);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0); /* stale "attached" after Stop */
    st = S("files", "host", 0);                   /* ejected, cable in */
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
    st = S("files", "none", 0);                   /* unplugged */
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
    st = S("files", "host", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 1); /* plugged in again */
    /* the first read after a start counts as an edge */
    kl_usb_edge_init(&e);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 1);
    /* a restart while attached: back to the screen */
    kl_usb_edge_init(&e);
    st = S("files", "host", 1);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 1);
    /* Network mode never attaches */
    kl_usb_edge_init(&e);
    st = S("network", "host", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
    /* switching to Files with the cable in: link was already host, no edge */
    st = S("files", "host", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 0);
}

static void test_button_after_eject(void)
{
    kl_usb_edge_t e;
    kl_usb_edge_init(&e);
    kl_usb_state_t st = S("files", "host", 0);
    CHECK_EQ_INT(kl_usb_edge_update(&e, &st), 1);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 0, &e), 0); /* the screen comes, not the button */
    kl_usb_edge_used(&e);
    kl_usb_edge_update(&e, &st);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 0, &e), 1); /* ejected, cable in */
    st = S("files", "host", 1);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 0, &e), 0); /* attached: no button */
    st = S("files", "none", 0);
    kl_usb_edge_update(&e, &st);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &e), 0); /* unplugged */
    st = S("files", "charger", 0);
    kl_usb_edge_update(&e, &st);
    CHECK_EQ_INT(kl_usb_wants_button(&st, 1, &e), 0); /* wall charger: nothing */
}

static void test_docimg_unavailable_reason(void)
{
    put(P("docimg"), "state=unavailable\nreason=not enough free space (600 MB, needs 720 MB)\n"
                     "imported=0\n");
    setenv("KINDLING_DOCIMG_STATE", P("docimg"), 1);
    kl_docimg_state_t d;
    CHECK_EQ_INT(kl_docimg_state_read(&d), 0);
    CHECK_EQ_STR(d.state, "unavailable");
    CHECK_EQ_STR(d.reason, "not enough free space (600 MB, needs 720 MB)");
    char b[200];
    kl_docimg_label(&d, b, sizeof b);
    CHECK_EQ_STR(b, "not in use \xe2\x80\x94 not enough free space (600 MB, needs 720 MB)");
    kl_docimg_state_parse("state=folder\n", &d);
    kl_docimg_label(&d, b, sizeof b);
    CHECK_EQ_STR(b, "not in use");
    kl_docimg_state_parse("state=mounted\nsize_mb=2536\nfree_mb=1200\nimported=2\n", &d);
    CHECK_EQ_INT(d.size_mb, 2536);
    CHECK_EQ_INT(d.free_mb, 1200);
    kl_docimg_label(&d, b, sizeof b);
    CHECK_EQ_STR(b, "2536 MB, 1200 MB free");
}

static void test_busy_list(void)
{
    char b[128];
    CHECK_EQ_INT(kl_usb_busy_list("busy: 123 kindling-cover, 77 sh\n", b, sizeof b), 0);
    CHECK_EQ_STR(b, "123 kindling-cover, 77 sh");
    CHECK_EQ_INT(kl_usb_busy_list("kindling-usbfiles: x\nbusy: 9 cat", b, sizeof b), 0);
    CHECK_EQ_STR(b, "9 cat");
    CHECK_EQ_INT(kl_usb_busy_list("no image mounted\nmore\n", b, sizeof b), -1);
    CHECK_EQ_STR(b, "no image mounted");
    CHECK_EQ_INT(kl_usb_busy_list("", b, sizeof b), -1);
    CHECK_EQ_STR(b, "");
    char m[256];
    usbfiles_busy_msg("123 kindling-cover", m, sizeof m);
    CHECK_EQ_STR(m, "Something is still using your books (123 kindling-cover). Try again in a "
                    "moment.");
}

static void test_stop_rect(void)
{
    kindle_rect_t r = kl_usb_stop_rect(758, 1024);
    CHECK(r.h >= 60 && r.w >= 60);
    CHECK(r.x > 0 && r.x + r.w < 758 && r.y + r.h < 1024);
}

int main(void)
{
    printf("test_usbfiles\n");
    snprintf(tmp, sizeof tmp, "/tmp/kl-usbfiles.XXXXXX");
    if (!mkdtemp(tmp)) {
        perror("mkdtemp");
        return 1;
    }
    RUN(test_state_missing_defaults);
    RUN(test_state_parse_files_host);
    RUN(test_wants_screen_host);
    RUN(test_wants_screen_charger_no);
    RUN(test_wants_button_manual);
    RUN(test_wants_button_attached_no);
    RUN(test_no_reattach_after_eject);
    RUN(test_button_after_eject);
    RUN(test_docimg_unavailable_reason);
    RUN(test_busy_list);
    RUN(test_stop_rect);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmp);
    if (system(cmd) != 0)
        fprintf(stderr, "cleanup failed\n");
    return TEST_SUMMARY("test_usbfiles");
}
