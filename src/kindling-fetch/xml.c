/* kindling-fetch XML: SAX over expat, DOCTYPE refused, depth limit. */
#include "xml.h"

#include "fetch.h"

#include <expat.h>
#include <string.h>

typedef struct {
    XML_Parser p;
    const fk_xml_cb_t *cb;
    int depth;
    int bad;
} xs_t;

/* "uri local" -> "local" (names without a namespace have no space). */
static const char *local(const char *name)
{
    const char *sp = strrchr(name, ' ');
    return sp ? sp + 1 : name;
}

static void stop(xs_t *x)
{
    x->bad = 1;
    XML_StopParser(x->p, XML_FALSE);
}

static void on_start(void *ud, const XML_Char *name, const XML_Char **attrs)
{
    xs_t *x = ud;
    if (x->bad)
        return;
    if (++x->depth > FK_XML_DEPTH) {
        stop(x);
        return;
    }
    /* a copy of the pointer list with attribute names cut to their local part
     * (at most 31 attributes passed on) */
    const char *loc[64];
    int n = 0;
    for (int i = 0; attrs[i] && attrs[i + 1] && n < 62; i += 2) {
        loc[n++] = local(attrs[i]);
        loc[n++] = attrs[i + 1];
    }
    loc[n] = NULL;
    if (x->cb->start)
        x->cb->start(x->cb->ctx, local(name), loc, x->depth);
}

static void on_end(void *ud, const XML_Char *name)
{
    xs_t *x = ud;
    if (x->bad)
        return;
    if (x->cb->end)
        x->cb->end(x->cb->ctx, local(name), x->depth);
    x->depth--;
}

static void on_text(void *ud, const XML_Char *s, int len)
{
    xs_t *x = ud;
    if (!x->bad && x->cb->text)
        x->cb->text(x->cb->ctx, s, len);
}

static void on_doctype(void *ud, const XML_Char *name, const XML_Char *sysid,
                       const XML_Char *pubid, int has_internal)
{
    (void)name;
    (void)sysid;
    (void)pubid;
    (void)has_internal;
    stop(ud);
}

/* Belt and braces: never reached once DOCTYPE stops the parse. */
static void on_entity_decl(void *ud, const XML_Char *name, int is_param, const XML_Char *value,
                           int value_len, const XML_Char *base, const XML_Char *sysid,
                           const XML_Char *pubid, const XML_Char *notation)
{
    (void)name; (void)is_param; (void)value; (void)value_len;
    (void)base; (void)sysid; (void)pubid; (void)notation;
    stop(ud);
}

static int on_ext_entity(XML_Parser p, const XML_Char *context, const XML_Char *base,
                         const XML_Char *sysid, const XML_Char *pubid)
{
    (void)p; (void)context; (void)base; (void)sysid; (void)pubid;
    return XML_STATUS_ERROR;
}

const char *fk_xml_attr(const char **attrs, const char *name)
{
    for (int i = 0; attrs && attrs[i] && attrs[i + 1]; i += 2)
        if (!strcmp(attrs[i], name))
            return attrs[i + 1];
    return NULL;
}

int fk_xml_parse(const char *body, size_t len, const fk_xml_cb_t *cb)
{
    if (!body || !cb || len == 0 || len > FK_XML_MAX)
        return -1;
    XML_Parser p = XML_ParserCreateNS(NULL, ' ');
    if (!p)
        return -1;
    xs_t x = {p, cb, 0, 0};
    XML_SetUserData(p, &x);
    XML_SetElementHandler(p, on_start, on_end);
    XML_SetCharacterDataHandler(p, on_text);
    XML_SetStartDoctypeDeclHandler(p, on_doctype);
    XML_SetEntityDeclHandler(p, on_entity_decl);
    XML_SetExternalEntityRefHandler(p, on_ext_entity);
    XML_SetParamEntityParsing(p, XML_PARAM_ENTITY_PARSING_NEVER);
    enum XML_Status st = XML_Parse(p, body, (int)len, XML_TRUE);
    XML_ParserFree(p);
    return (st == XML_STATUS_OK && !x.bad) ? 0 : -1;
}
