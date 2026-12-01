#include "style.h"

#include <stdlib.h>
#include <string.h>

#include "util.h"

const int rd_size_px[RD_SIZE_COUNT] = {28, 32, 36, 40, 46, 52};

static const char *const face_names[RD_FACE_COUNT] = {"Literata", "Inter"};
static const char *const face_keys[RD_FACE_COUNT] = {"literata", "inter"};

const char *rd_face_name(rd_face_t f)
{
    return (f >= 0 && f < RD_FACE_COUNT) ? face_names[f] : face_names[0];
}

const char *rd_face_key(rd_face_t f)
{
    return (f >= 0 && f < RD_FACE_COUNT) ? face_keys[f] : face_keys[0];
}

int rd_face_from_key(const char *s, rd_face_t *out)
{
    if (!s)
        return -1;
    for (int i = 0; i < RD_FACE_COUNT; i++) {
        if (strcmp(s, face_keys[i]) == 0) {
            *out = (rd_face_t)i;
            return 0;
        }
    }
    return -1;
}

int rd_size_clamp(int idx)
{
    if (idx < 0)
        return 0;
    if (idx > RD_SIZE_COUNT - 1)
        return RD_SIZE_COUNT - 1;
    return idx;
}

const char *rd_font_dir(void)
{
    const char *e = getenv("KINDLING_READER_FONTS");
    return (e && *e) ? e : RD_FONT_DIR;
}

int rd_user_css(rd_face_t face, const char *font_dir, char *buf, size_t n)
{
    const char *F = rd_face_name(face);
    return kl_snprintf(buf, n,
        "@font-face { font-family: \"%1$s\"; src: url(%2$s/%1$s-Regular.ttf); }\n"
        "@font-face { font-family: \"%1$s\"; font-weight: bold; src: url(%2$s/%1$s-Bold.ttf); }\n"
        "@font-face { font-family: \"%1$s\"; font-style: italic; src: url(%2$s/%1$s-Italic.ttf); }\n"
        "@font-face { font-family: \"%1$s\"; font-weight: bold; font-style: italic; src: url(%2$s/%1$s-BoldItalic.ttf); }\n"
        "@page { margin: %3$dpx %4$dpx %5$dpx %4$dpx }\n"
        "body, p, div, span, li, blockquote, dd, dt, td { font-family: \"%1$s\" !important; font-size: 1em !important; }\n"
        "html, body { margin: 0 !important; padding: 0 !important; }\n"
        "body { line-height: 1.4 !important; }\n"
        "p { text-align: left; hyphens: none; margin: 0 !important; text-indent: 1.3em; }\n"
        "h1, h2, h3, h4 { font-family: \"%1$s\" !important; text-align: center; hyphens: none; }\n",
        F, font_dir, RD_MARGIN_TOP, RD_MARGIN_X, RD_MARGIN_BOTTOM);
}
