#ifndef LITRYN_AUTHORED_EDIT_PRIVATE_H
#define LITRYN_AUTHORED_EDIT_PRIVATE_H

#include "authored_edit.h"
#include <stdalign.h>

/* Operation-local records, restricted to semantic planner implementations.
 * Text context starts zeroed and owns fragments/bytes, including on partial
 * acquisition or capability refusal. The acquiring caller always destroys it.
 * All coordinates/handles borrow one unchanged source/syntax/result association;
 * none of these records or pointers may escape into a finalized plan. */
typedef struct litryn_edit_text_context
{
    litryn_authored_text_fragment *fragments;
    size_t fragment_count;
    unsigned char *bytes;
    size_t start, end;
    size_t paragraph_start, paragraph_entry;
    bool paragraph_found, hard_break_projection;
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
} litryn_edit_text_context;

typedef struct litryn_edit_paragraph_context
{
    litryn_authored_handle handle;
    litryn_authored_origin origin;
    litryn_authored_node_info info;
    size_t syntax_entry, owner_entry;
    /* Its children may include inline objects (a complete construct that is no scope), which a
     * windowed projection of this paragraph has already admitted as atoms of its flow. */
    bool atoms;
} litryn_edit_paragraph_context;

/* The replaced source range: the selection widened to the maximal adjacent run
 * of ordinary horizontal whitespace, which the paragraph separator absorbs. */
typedef struct litryn_edit_split_analysis
{
    size_t selection_start, selection_end;
} litryn_edit_split_analysis;

typedef struct litryn_edit_visible_separator
{
    bool found;
    size_t start, end;
} litryn_edit_visible_separator;

typedef enum litryn_edit_anchor
{
    LITRYN_EDIT_IN_LINE,
    LITRYN_EDIT_APART,
    LITRYN_EDIT_MARGIN,
    LITRYN_EDIT_FREE
} litryn_edit_anchor;

litryn_result litryn_edit_anchor_placement(const litryn_authored_text_edit_request *,
                                           litryn_authored_handle, size_t entries,
                                           litryn_edit_anchor *,
                                           litryn_authored_edit_measurement *);

/* Small shared overflow/allocation accounting and refusal primitives. */
static inline bool litryn_edit_add_size(size_t left, size_t right, size_t *out)
{
    if (right > SIZE_MAX - left)
    {
        return false;
    }
    *out = left + right;
    return true;
}

static inline litryn_result
litryn_edit_allocate_counted(litryn_allocator allocator, size_t size, size_t alignment, void **out,
                             litryn_authored_edit_measurement *measurement)
{
    litryn_result status = litryn_allocate(allocator, size, alignment, out);
    if (status == LITRYN_OK)
    {
        ++measurement->allocation_calls;
        if (size > SIZE_MAX - measurement->allocated_bytes)
        {
            litryn_deallocate(allocator, *out, size, alignment);
            return LITRYN_ERROR_OVERFLOW;
        }
        measurement->allocated_bytes += size;
    }
    return status;
}

static inline litryn_result litryn_edit_unsupported(
    litryn_authored_edit_capability capability, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    *out_plan = NULL;
    *out_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

#endif
