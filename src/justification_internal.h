#ifndef LITRYN_JUSTIFICATION_INTERNAL_H
#define LITRYN_JUSTIFICATION_INTERNAL_H
#include "justification.h"
#include "litryn/vector.h"

struct litryn_justification_result
{
    size_t references;
    bool keepable;
    litryn_u64 stamp; /* Composition numbering used by the retained segments. */
    litryn_allocator allocator;
    const litryn_line_compose_result *composition;
    /* A flat build's records, or one paragraph's scratch for a kept build. */
    litryn_vector lines, opportunities, adjustments;
    litryn_line_directory directory;
    size_t kept_lines;
};

size_t litryn_spacing_share_count(const litryn_justification_request *request,
                                  const litryn_line_compose_view *input, size_t pi, size_t run,
                                  size_t ordinal, const litryn_line_segment *g, size_t line,
                                  const litryn_line_compose_patch *patch, litryn_line_piece *piece);

/* Owner and optimizer only. A transient composed view needs no persistent object.
 * A temporary result with request.composition=NULL owns only derived data and
 * must be destroyed before its input view expires. */
litryn_result litryn_spacing_build_view(litryn_allocator allocator,
                                        const litryn_justification_request *request,
                                        const litryn_line_compose_view *view,
                                        litryn_justification_report *out);
/* Shared ORIGINAL U+0020 authority and policy-value validation. */
litryn_result litryn_spacing_original_kind(const litryn_typesetting_scalar *scalar, size_t start,
                                           size_t length, litryn_spacing_space *out);
bool litryn_spacing_capacity_valid(litryn_spacing_capacity capacity);
#endif
