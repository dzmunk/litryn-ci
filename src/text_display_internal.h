#ifndef LITRYN_TEXT_DISPLAY_INTERNAL_H
#define LITRYN_TEXT_DISPLAY_INTERNAL_H

/* What display capture and its page signer share: the boxes both give a page and a line, and the
 * signer whose signatures and matches capture adopts. */

#include "text_display.h"

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)
#define REQUIRE(x) \
    do \
    { \
        if (!(x)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

/* The same page decision for geometry and display capture. With a set, pending holds
 * page_count cleared flags. sources_exact receives the furthest page the sources need. */
litryn_result litryn_text_display_exact_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g,
                                              size_t *exact_pages, size_t *sources_exact,
                                              bool *pending);

/* The last page box materialized and the trim it was of: a page of the same trim has its box. */
typedef struct page_box_cache
{
    bool held;
    litryn_quantity_length width, height;
    litryn_page_box box;
} page_box_cache;

/* `count` items of `width` bytes at `src` copied into new memory (NULL with none); src NULL:
 * zeroed. */
litryn_result litryn_text_display_copy(litryn_allocator a, const void *src, size_t count,
                                       size_t width, size_t align, const void **out);
/* A page's box without a document model: the request's prototype, else its measure. */
litryn_result litryn_text_display_uniform_box(const litryn_page_box *prototype,
                                              litryn_layout_unit measure,
                                              const litryn_glyph_geometry_page *page,
                                              litryn_page_box *out);
/* Page i's box from its trim in the document model; cache keeps the last trim's. */
litryn_result litryn_text_display_frame_box(const litryn_publishing_view *model, size_t i,
                                            const litryn_glyph_geometry_page *page,
                                            page_box_cache *cache, litryn_page_box *out);
litryn_result litryn_text_display_frame_line_box(const litryn_publishing_flow_view *flow,
                                                 const litryn_glyph_geometry_line *line,
                                                 litryn_line_box *out, litryn_line_box *column_out);

struct litryn_text_display_signer
{
    litryn_allocator allocator;
    const litryn_text_display_request *q;
    const size_t *first_lines;
    bool framed;
    litryn_publishing_flow_view flow;
    litryn_publishing_view model;
    unsigned char *bytes;
    size_t length, capacity;
    size_t *ends, *matches;
    /* Per page, the previous display's page whose lines were named for it (taken or reused), or
     * SIZE_MAX: the display then holds that page's line chunk (litryn_text_display_line_chunk). */
    size_t *lines_from;
    size_t pages, signed_pages, matched;
    size_t *table; /* Over the previous display's signatures: page + 1, zero empty. */
    size_t slots;
    size_t empty; /* First indexed page without lines, plus one. */
    /* Each line's signature, in line order as pages are signed. */
    litryn_vector line_bytes, line_ends;
    size_t taken; /* Pages taken unsigned by the request's `local`. */
    /* Per page, whether it was left unsigned (litryn_text_display_defer_page): its lines are
     * signed, and it is signed when it is decided (litryn_text_display_sign_deferred). */
    bool *deferred;
    /* The previous display is comparable: its signatures say what this one's would. Indexed: the
     * request's `local` holds for it, and a page or line is compared with the one at its index
     * alone, no table made. */
    bool comparable, indexed;
    page_box_cache trims;
    litryn_stage_count counted; /* Signatures made and taken (view.counted). */
};

/* A display's view, read in place. */
const litryn_text_display_view *litryn_text_display_view_of(const litryn_text_display *r);
bool litryn_text_display_line_signable(const litryn_text_display_signer *g,
                                       const litryn_glyph_geometry_line *x);

#endif
