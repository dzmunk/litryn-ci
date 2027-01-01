#include "typesetting_run_text.h"

#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

static size_t body_of(const litryn_typography_result *typography,
                      litryn_typography_cursor *contexts, size_t context)
{
    litryn_u64 raised;
    return litryn_typography_script_body(typography, contexts, context, &raised);
}

static litryn_result keys_same(const litryn_typography_result *typography,
                               const litryn_typesetting_key *a, const litryn_typesetting_key *c,
                               bool *out)
{
    *out = false;
    if (a->weight != c->weight || a->width != c->width || a->style != c->style ||
        a->family.length != c->family.length || a->language.length != c->language.length ||
        a->features_on != c->features_on || a->features_off != c->features_off ||
        a->features.length != c->features.length || !litryn_typesetting_same_tracking(a, c) ||
        !litryn_typesetting_same_position(a, c) || !litryn_typesetting_same_transform(a, c))
    {
        return LITRYN_OK;
    }
    bool equal;
    TRY(litryn_quantity_equal(
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = a->size},
        (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = c->size}, &equal));
    const litryn_typography_text ours[] = {a->family, a->language, a->features};
    const litryn_typography_text theirs[] = {c->family, c->language, c->features};
    for (size_t i = 0; equal && i < sizeof(ours) / sizeof(*ours); ++i)
    {
        const char *x;
        const char *y;
        if (ours[i].length)
        {
            TRY(litryn_typography_get_text(typography, ours[i], &x));
            TRY(litryn_typography_get_text(typography, theirs[i], &y));
            equal = memcmp(x, y, ours[i].length) == 0;
        }
    }
    *out = equal;
    return LITRYN_OK;
}

litryn_result litryn_run_keys_go_on(const litryn_typography_result *typography,
                                    litryn_typography_cursor *contexts,
                                    const litryn_run_text *before, const litryn_run_text *text,
                                    bool *out)
{
    TRY(keys_same(typography, before->key, text->key, out));
    *out = *out && (text->key->position == LITRYN_TYPOGRAPHY_POSITION_NORMAL ||
                    body_of(typography, contexts, before->context) ==
                        body_of(typography, contexts, text->context));
    return LITRYN_OK;
}

litryn_result litryn_run_font(litryn_typesetting_resolve_font_fn resolve, void *user,
                              const litryn_typesetting_shape_request *text,
                              const unsigned char *utf8, const litryn_typesetting_scalar *scalars,
                              size_t count, litryn_typesetting_face before,
                              litryn_typesetting_font *out)
{
    const litryn_typesetting_scalar *last = &scalars[count - 1];
    const size_t start = scalars->logical_start;
    const litryn_typesetting_font_request q = {.key = text->key,
                                               .family = text->family,
                                               .language = text->language,
                                               .utf8 = utf8,
                                               .logical_start = start,
                                               .logical_length = last->logical_start +
                                                                 last->logical_length - start,
                                               .scalars = scalars,
                                               .scalar_count = count,
                                               .prefer = before};
    *out = (litryn_typesetting_font){0};
    return resolve(user, &q, out);
}

/* Takes item i's text into the script where it goes on with it. */
static litryn_result script_take(const litryn_typography_result *typography,
                                 litryn_typography_cursor *contexts, const litryn_run_items *items,
                                 size_t i, litryn_run_script *script, bool *on)
{
    const litryn_text_item item = items->read(items->user, i);
    *on = item.kind != LITRYN_TEXT_ITEM_HARD_BREAK &&
          body_of(typography, contexts, item.context) == script->body;
    if (*on)
    {
        const litryn_typography_context *c = litryn_typography_context_in(
            litryn_typography_store_of(typography), contexts, item.context);
        if (!c)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t end = item.logical_start + item.logical_length;
        script->start = item.logical_start < script->start ? item.logical_start : script->start;
        script->end = end > script->end ? end : script->end;
        script->nested |= c->script_depth > 1;
        script->objects |= item.kind == LITRYN_TEXT_ITEM_OBJECT;
    }
    return LITRYN_OK;
}

litryn_result litryn_run_script_of(const litryn_typography_result *typography,
                                   litryn_typography_cursor *contexts,
                                   const litryn_run_items *items, size_t i, litryn_run_script *out)
{
    const size_t context = items->read(items->user, i).context;
    *out = (litryn_run_script){.body = body_of(typography, contexts, context), .start = SIZE_MAX};
    bool on = true;
    for (size_t k = i + 1; on && k > items->first; --k)
    {
        TRY(script_take(typography, contexts, items, k - 1, out, &on));
    }
    on = true;
    for (size_t k = i + 1; on && k < items->end; ++k)
    {
        TRY(script_take(typography, contexts, items, k, out, &on));
    }
    return LITRYN_OK;
}

litryn_result litryn_run_script_feature(litryn_typesetting_script_glyphs_fn glyphs, void *user,
                                        litryn_typesetting_face face, unsigned position,
                                        const unsigned char *utf8, size_t length, unsigned *out)
{
    TRY(glyphs(user, face, position, utf8, length, out));
    const bool own =
        position == LITRYN_TYPOGRAPHY_POSITION_SUPERSCRIPT
            ? *out == LITRYN_TYPOGRAPHY_FEATURE_SUPS
            : *out == LITRYN_TYPOGRAPHY_FEATURE_SUBS || *out == LITRYN_TYPOGRAPHY_FEATURE_SINF;
    return own || *out == LITRYN_TYPOGRAPHY_FEATURE_COUNT ? LITRYN_OK
                                                          : LITRYN_ERROR_INVALID_ARGUMENT;
}
