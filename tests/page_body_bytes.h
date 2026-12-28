/* The pages the editor's document shows of a scene (page_paint.h) as one run of bytes. */
#ifndef LITRYN_PAGE_BODY_BYTES_H
#define LITRYN_PAGE_BODY_BYTES_H
#include "page_paint.h"

/* A body's segments one after another, in a vector of allocator `a`. */
static litryn_result page_body_bytes(const litryn_page_body *b, litryn_allocator a,
                                     litryn_vector *out)
{
    litryn_vector bytes;
    litryn_result r = litryn_vector_init(&bytes, a, 1, 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_section_segment *const *s = b->segments.data;
    for (size_t j = 0; j < b->segments.length; ++j)
    {
        for (size_t k = 0; r == LITRYN_OK && k < s[j]->count; ++k)
        {
            r = litryn_vector_append(&bytes, litryn_section_entry_bytes(s[j], k),
                                     s[j]->entries[k].length);
        }
    }
    r = r == LITRYN_OK && bytes.length != b->length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return r;
    }
    *out = bytes;
    return LITRYN_OK;
}

/* Those of a scene, each page painted anew, and what the painter counted. A failure leaves *out
 * and *work as they were. */
static litryn_result scene_svg(const litryn_native_scene *scene, litryn_allocator a,
                               litryn_text_svg_limits limits, litryn_vector *out,
                               litryn_text_svg_work *work)
{
    const litryn_page_body_request request = {
        .scratch = a, .store = a, .scene = scene, .limits = limits};
    litryn_page_body_work made;
    litryn_page_body *body = NULL;
    litryn_result r = litryn_page_body_make(&request, &made, &body);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = page_body_bytes(body, a, out);
    litryn_page_body_drop(body);
    *work = r == LITRYN_OK ? made.svg : *work;
    return r;
}

#endif
