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

/* One immutable block for a page. Its line ends index the bytes after the
 * last end, followed by the page signature (empty while undecided). */
typedef struct litryn_display_signatures
{
    litryn_allocator allocator;
    size_t references, count, line_bytes, page_bytes;
    bool complete;
    size_t ends[];
} litryn_display_signatures;

static inline const unsigned char *litryn_signature_lines(const litryn_display_signatures *s)
{
    return (const unsigned char *)(s->ends + s->count);
}

static inline const unsigned char *litryn_signature_page(const litryn_display_signatures *s)
{
    return litryn_signature_lines(s) + s->line_bytes;
}

litryn_result litryn_signatures_pack(litryn_allocator, const size_t *, size_t, const void *, size_t,
                                     bool, const void *, size_t, litryn_display_signatures **);
litryn_result litryn_signatures_hold(litryn_allocator, litryn_display_signatures *,
                                     litryn_display_signatures **, litryn_stage_count *);
void litryn_signatures_drop(litryn_display_signatures *);
void litryn_signatures_clear(litryn_allocator, litryn_display_signatures *const *, size_t);
litryn_result litryn_signatures_adopt(litryn_allocator, litryn_allocator,
                                      litryn_text_display_view *,
                                      const litryn_text_display_signer *, size_t);

struct litryn_text_display_signer
{
    litryn_allocator allocator, records;
    const litryn_text_display_request *q;
    bool framed;
    litryn_publishing_flow_view flow;
    litryn_publishing_view model;
    unsigned char *bytes;
    size_t length, capacity;
    size_t *matches;
    /* Per page, the previous display's page whose lines were named for it (taken or reused), or
     * SIZE_MAX: the display then holds that page's line chunk (litryn_text_display_line_chunk). */
    size_t *lines_from;
    size_t pages, signed_pages, matched;
    size_t *table; /* Over the previous display's signatures: page + 1, zero empty. */
    size_t slots;
    size_t empty; /* First indexed page without lines, plus one. */
    /* Scratch for one page and the completed pages in order. */
    litryn_vector line_bytes, line_ends;
    litryn_display_signatures **signatures;
    size_t signed_lines;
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
