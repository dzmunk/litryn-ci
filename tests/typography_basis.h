/* The context a property of `context` (litryn_typography_get_context's copy) was resolved
 * against: litryn_typography_bases from its own provenance, so a test holding a copied context
 * reads the font size's basis without knowing its index. */
#ifndef LITRYN_TEST_TYPOGRAPHY_BASIS_H
#define LITRYN_TEST_TYPOGRAPHY_BASIS_H

#include "typography.h"

static inline size_t test_context_basis(const litryn_typography_result *result,
                                        const litryn_typography_context *context,
                                        litryn_typography_property property)
{
    const litryn_typography_provenance *own = &context->properties[property];
    if (own->route != LITRYN_TYPOGRAPHY_INHERITED)
    {
        return own->parent_basis ? context->parent.held : LITRYN_TYPOGRAPHY_NONE;
    }
    litryn_typography_cursor at = {0};
    size_t bases[LITRYN_TYPOGRAPHY_PROPERTY_COUNT];
    litryn_typography_bases(litryn_typography_store_of(result), &at, context->parent.held, bases);
    return bases[property];
}
#endif
