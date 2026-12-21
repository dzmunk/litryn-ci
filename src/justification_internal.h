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
    /* This build's records when it is not kept (a kept build's are copied into its chunk a
     * paragraph at a time, these its scratch), then its segments by paragraph, each with one
     * reference on its chunk if it has one. */
    litryn_vector lines, opportunities, adjustments;
    /* The segments: `one` when there is a single one (most builds are a candidate's line or
     * two), else the vector. */
    litryn_vector segments;
    litryn_justification_segment one;
    size_t segment_count;
    bool flat; /* Every segment is this build's own, numbered as it is here. */
    size_t kept_lines;
    size_t adjusted_spaces; /* See litryn_justification_adjusted_spaces. */
};

static inline const litryn_justification_segment *
litryn_spacing_segments(const litryn_justification_result *r)
{
    return r->segment_count == 1 && !r->segments.length ? &r->one : r->segments.data;
}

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
