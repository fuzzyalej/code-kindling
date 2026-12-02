/* sleepscreen.c — compose the sleep screen (see sleepscreen.h). */
#define _GNU_SOURCE
#include "sleepscreen.h"

#include "sleepprefs.h"
#include "util.h"

#include <limits.h>
#include <stdio.h>

static const char *read_small(const char *dir, const char *name, char *buf, size_t n)
{
    char p[PATH_MAX];
    if (!dir || kl_snprintf(p, sizeof p, "%s/%s", dir, name) < 0 || kl_read_file(p, buf, n) < 0)
        return NULL;
    return buf;
}

void kl_sleep_draw(kindle_fb_t *fb, kindle_font_t *band_font, const char *kindling_dir,
                   const char *open_key)
{
    static char conf[8192];
    char last[PATH_MAX + 32];
    static kl_sleep_plan_t plan;
    kl_sleep_plan(kindling_dir, read_small(kindling_dir, "settings.conf", conf, sizeof conf),
                  open_key, read_small(kindling_dir, "last-book", last, sizeof last), &plan);
    kl_sleep_draw_plan(fb, band_font, &plan);
}

void kl_sleep_draw_plan(kindle_fb_t *fb, kindle_font_t *band_font, const kl_sleep_plan_t *plan)
{
    fprintf(stderr, "sleep: %s%s\n", kl_sleep_style_key(plan->style),
            plan->owner[0] ? " + owner" : "");
    switch (plan->style) {
    case KL_SLEEP_COVER:
        if (kindle_sleep_draw_pgm(fb, plan->cover) == 0)
            break;
        fprintf(stderr, "sleep: cannot draw %s, graffiti instead\n", plan->cover);
        kindle_sleep_draw(fb, kindle_sleep_next(NULL));
        break;
    case KL_SLEEP_BLANK:
        kindle_fb_clear(fb, KINDLE_WHITE);
        break;
    default:
        kindle_sleep_draw(fb, kindle_sleep_next(NULL));
        break;
    }
    if (plan->owner[0])
        kindle_sleep_owner_band(fb, band_font, plan->owner);
}
