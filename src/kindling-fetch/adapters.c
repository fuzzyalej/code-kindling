/* kindling-fetch adapter registry: fk_sources[].id -> adapter. */
#include "adapter.h"

#include <string.h>

static const fk_adapter_t *const registry[] = {
    &fk_ad_gutenberg, &fk_ad_wikisource, &fk_ad_elejandria, &fk_ad_wikipedia,
    &fk_ad_archive,   &fk_ad_arxiv,      &fk_ad_standardebooks, &fk_ad_unglueit,
};

const fk_adapter_t *fk_adapter_find(const char *id)
{
    for (size_t i = 0; id && i < sizeof registry / sizeof registry[0]; i++)
        if (!strcmp(registry[i]->id, id))
            return registry[i];
    return NULL;
}
