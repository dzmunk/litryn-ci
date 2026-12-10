#ifndef LITRYN_TYPESETTING_HARFBUZZ_H
#define LITRYN_TYPESETTING_HARFBUZZ_H
#include "typesetting.h"

/* Optional adapter context supplied as shape_user. Font resolver tokens must be
 * borrowed hb_font_t objects; the generic interface never exposes that type.
 * Litryn staging uses this allocator. HarfBuzz objects use its internal allocator. */
typedef struct litryn_typesetting_harfbuzz_context
{
    litryn_allocator allocator;
} litryn_typesetting_harfbuzz_context;

litryn_result litryn_typesetting_harfbuzz_shape(void *user,
                                                const litryn_typesetting_shape_request *request,
                                                litryn_typesetting_emit_fn emit, void *sink,
                                                bool *accepted);
#endif
