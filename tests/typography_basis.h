/* The context a property of `context` (one of a result's contexts, or a copy of one) was resolved
 * against: litryn_typography_basis from its own provenance, so a test holding a copied context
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
        return own->parent_basis ? context->parent : LITRYN_TYPOGRAPHY_NONE;
    }
    size_t count = 0;
    const litryn_typography_context *all =
        litryn_typography_store_contexts(litryn_typography_store_of(result), &count);
    return litryn_typography_basis(all, count, context->parent, property);
}
#endif
