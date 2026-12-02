/* kindling-fetch XML: a small SAX wrapper over expat. Any DOCTYPE aborts the
 * parse (no entity expansion, no external entities), nesting is capped. */
#ifndef FK_XML_H
#define FK_XML_H

#include <stddef.h>

#define FK_XML_DEPTH 32

/* Element names arrive without namespace prefixes resolved: "atom:link" and
 * "link" both as "link" (namespace processing on, separator ' ', local part
 * passed). Attribute names likewise; attrs is NULL-terminated name/value pairs.
 * depth is 1 for the root element. Any callback may be NULL. */
typedef struct {
    void (*start)(void *ctx, const char *name, const char **attrs, int depth);
    void (*end)(void *ctx, const char *name, int depth);
    void (*text)(void *ctx, const char *s, int len);
    void *ctx;
} fk_xml_cb_t;

/* 0, or -1: malformed, DOCTYPE present (any), depth > FK_XML_DEPTH, len > FK_XML_MAX. */
int fk_xml_parse(const char *body, size_t len, const fk_xml_cb_t *cb);

/* Value of attribute name (local part) in attrs, or NULL. */
const char *fk_xml_attr(const char **attrs, const char *name);

#endif
