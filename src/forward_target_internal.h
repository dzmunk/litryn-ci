#ifndef LITRYN_FORWARD_TARGET_INTERNAL_H
#define LITRYN_FORWARD_TARGET_INTERNAL_H

#include "forward_targets.h"

/* Evidence shared by capture and planning. */
litryn_result litryn_forward_association(const litryn_evaluated_snapshot *v,
                                         const litryn_source *source,
                                         const litryn_authored_result *authored);
litryn_result
litryn_forward_block_content(const litryn_source *source, const litryn_authored_result *a,
                             litryn_authored_handle content, litryn_authored_origin marker,
                             litryn_authored_handle *out, litryn_authored_edit_measurement *work);
litryn_authored_text_edit_request
litryn_forward_edit_request(const litryn_evaluated_snapshot *v, const litryn_source *source,
                            const litryn_syntax_tree *syntax,
                            const litryn_authored_result *authored, litryn_authored_handle text);
bool litryn_forward_realized_object(const void *object, litryn_authored_handle construct);

/* The planner and its evidence for one capture. */
typedef struct litryn_forward_answering
{
    litryn_allocator a;
    const litryn_evaluated_snapshot *v;
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    litryn_forward_limits limits;
    const litryn_visual_admission *admission;
    size_t planner_bytes;
    const void **answers_domain;
    litryn_vector *given; /* Token and answer pairs, for the next capture. */
} litryn_forward_answering;

static inline litryn_result litryn_forward_charge(size_t *value, size_t n, size_t cap)
{
    if (*value > cap || n > cap - *value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *value += n;
    return LITRYN_OK;
}

litryn_result litryn_forward_note_scope(const litryn_evaluated_snapshot *v,
                                        const litryn_authored_result *authored, size_t occurrence,
                                        size_t *visits, size_t cap, litryn_authored_handle *out);

typedef struct litryn_forward_markers
{
    bool checked, capable;
    size_t start, end, taken;
    litryn_authored_handle content;
} litryn_forward_markers;

litryn_result litryn_forward_capture_paragraph(const litryn_forward_answering *c,
                                               litryn_forward_targets *t, size_t i, size_t held,
                                               size_t capacity, bool direct_source,
                                               const litryn_forward_target *previous,
                                               litryn_forward_markers *markers);

#endif
