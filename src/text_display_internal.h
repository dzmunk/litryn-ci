#ifndef LITRYN_TEXT_DISPLAY_INTERNAL_H
#define LITRYN_TEXT_DISPLAY_INTERNAL_H

/* Paper, line boxes and the exact pages chosen at the placement stop. */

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

/* The pages needed at the stop and at capture. Only the stop has prior
 * placements to add. The capture reads the pages already built. */
litryn_result litryn_text_display_exact_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g,
                                              const litryn_glyph_geometry_page *const *prior,
                                              size_t *exact_pages, bool *pending, bool *sourced);

/* A page's box without a document model: the request's prototype, else its measure. */
litryn_result litryn_text_display_uniform_box(const litryn_page_box *prototype,
                                              litryn_layout_unit measure,
                                              const litryn_glyph_geometry_page *page,
                                              litryn_page_box *out);
/* Page i's box from the rounded trim in the document model. */
litryn_result litryn_text_display_frame_box(const litryn_publishing_view *model, size_t i,
                                            const litryn_glyph_geometry_page *page,
                                            litryn_page_box *out);
litryn_result litryn_text_display_frame_line_box(const litryn_publishing_flow_view *flow,
                                                 litryn_publishing_flow_lines *lines,
                                                 const litryn_glyph_geometry_line *line,
                                                 litryn_line_box *out, litryn_line_box *column_out);

/* Same-page placements proved by the unchanged ranges in the composition and flow, on pages whose
 * paragraphs show the digits they showed. */
litryn_result litryn_text_display_prior_pages(const litryn_text_display_request *,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *,
                                              const litryn_glyph_geometry_view *,
                                              litryn_glyph_geometry_prior *prior);

/* A display's view, read in place. */
const litryn_text_display_view *litryn_text_display_view_of(const litryn_text_display *r);

#endif
