#ifndef LITRYN_TYPESETTING_HARFBUZZ_H
#define LITRYN_TYPESETTING_HARFBUZZ_H
#include "typesetting.h"

/* Optional adapter context supplied as shape_user. Font resolver tokens must be
 * borrowed hb_font_t objects; the generic interface never exposes that type.
 * Litryn staging uses this allocator. HarfBuzz objects use its internal allocator. */
typedef struct litryn_typesetting_harfbuzz_context
{
    litryn_allocator allocator;
    /* `kerning: optical`'s glyph profiles (optical_kerning.h), kept across this context's calls;
     * NULL keeps them for one call. Answers never depend on it. */
    struct litryn_optical_cache *optical;
    /* HarfBuzz buffers, what a face's GPOS says of its kerning and the glyphs of short texts, kept
     * across this context's calls (litryn_typesetting_harfbuzz_cache_create); NULL makes them for
     * each call. Answers never depend on it. */
    struct litryn_typesetting_harfbuzz_cache *cache;
} litryn_typesetting_harfbuzz_context;

typedef struct litryn_typesetting_harfbuzz_cache litryn_typesetting_harfbuzz_cache;
litryn_result litryn_typesetting_harfbuzz_cache_create(litryn_allocator,
                                                       litryn_typesetting_harfbuzz_cache **);
/* Releases its buffers, its texts and the faces it holds. */
void litryn_typesetting_harfbuzz_cache_destroy(litryn_typesetting_harfbuzz_cache *);

litryn_result litryn_typesetting_harfbuzz_shape(void *user,
                                                const litryn_typesetting_shape_request *request,
                                                litryn_typesetting_emit_fn emit, void *sink,
                                                bool *accepted);

/* Whether a scalar is a combining mark (general category Mn, Mc or Me) in the pinned HarfBuzz's
 * Unicode data: one that stands with the base before it. */
bool litryn_typesetting_harfbuzz_mark(litryn_u32 scalar);
#endif
