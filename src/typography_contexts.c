/* Contexts of the current typography store, including retained ranges. */
#include "typography_build.h"

/* The value record may later acquire a script position, which leaves paint
 * unchanged. Fresh contexts finish their own semantic role and script
 * depth after insertion. A retained context already has both. */
litryn_result litryn_typography_context_append(litryn_typography_store *s,
                                               const litryn_typography_context *c)
{
    const litryn_result r = litryn_vector_push(&s->contexts, c, sizeof(*c));
    if (r == LITRYN_OK)
    {
        s->summary.decorations |= c->values->decoration;
        s->summary.colored |= c->values->color || c->values->overprint;
        s->summary.stroked |= c->values->stroked;
        s->summary.nested_scripts |= c->script_depth > 1;
        s->summary.footnote_marks |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    }
    return r;
}

litryn_typography_summary litryn_typography_summary_of(const litryn_typography_result *result)
{
    return result ? result->store->summary : (litryn_typography_summary){0};
}

bool litryn_typography_summary_matches(const litryn_typography_result *result)
{
    const litryn_typography_summary held = litryn_typography_summary_of(result);
    litryn_typography_summary found = {0};
    for (size_t i = 0; i < litryn_typography_context_count(result); ++i)
    {
        const litryn_typography_context *c = litryn_typography_context_at(result, i);
        found.decorations |= c->values->decoration;
        found.colored |= c->values->color || c->values->overprint;
        found.stroked |= c->values->stroked;
        found.nested_scripts |= c->script_depth > 1;
        found.footnote_marks |= c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    }
    return found.decorations == held.decorations && found.colored == held.colored &&
           found.stroked == held.stroked && found.nested_scripts == held.nested_scripts &&
           found.footnote_marks == held.footnote_marks;
}

size_t litryn_typography_context_count(const litryn_typography_result *result)
{
    return result == NULL ? 0 : result->store->contexts.length;
}

litryn_result litryn_typography_get_context(const litryn_typography_result *result, size_t index,
                                            litryn_typography_context *out)
{
    if (result == NULL || out == NULL || index >= result->store->contexts.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_typography_context *)result->store->contexts.data)[index];
    return LITRYN_OK;
}

const litryn_typography_context *
litryn_typography_context_at(const litryn_typography_result *result, size_t index)
{
    return result && index < result->store->contexts.length
               ? &((const litryn_typography_context *)result->store->contexts.data)[index]
               : NULL;
}
