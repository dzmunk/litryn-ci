#ifndef LITRYN_AUTHORED_EDIT_FORMAT_H
#define LITRYN_AUTHORED_EDIT_FORMAT_H

#include "authored_edit.h"
#include "authored_wrapper.h"

struct litryn_edit_text_context;
struct litryn_authored_plan_edit;

/* Fixed-scope mechanics used only by direct formatting and checked range planners.
 * Values borrow the current source/projection; spelling points to static grammar
 * bytes. Selected/content are caller-owned scratch flags, never persistent state.
 * No allocator, ownership transfer, source commit or publication is introduced. */
typedef struct litryn_edit_format_scope
{
    size_t entry, start, open_end, close, end;
    litryn_authored_wrapper_facts spelling;
    litryn_authored_wrapper_kind kind;
    bool selected, content;
    bool container; /* A heading, list, item, figure, caption, table, row or cell around it. */
} litryn_edit_format_scope;

/* Raw-boundary checks borrow an already acquired Text context, without copying
 * it. Projection storage has one slot per context; path storage has the same
 * capacity and is filled innermost first. Outputs on error/refusal are not facts.
 * Boundary splitting writes caller-owned payload/edit storage (capacity at least
 * twice the canonical path spelling); it does not finalize or authorize a plan.
 * The plan-edit type is deliberately incomplete here: only owning planners may
 * include its construction definition. No pointer returned here escapes planning. */

static inline bool litryn_edit_format_whitespace(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

bool litryn_edit_format_joined_punctuation(unsigned char left, unsigned char right);

void litryn_edit_format_split_boundary(const litryn_edit_format_scope *scopes, size_t count,
                                       litryn_authored_wrapper_kind kind, size_t position,
                                       bool left, unsigned char *payload,
                                       struct litryn_authored_plan_edit *edit);

litryn_result
litryn_edit_format_projection_path(const litryn_authored_profile_projection *projection,
                                   const litryn_edit_format_scope *all, size_t context,
                                   litryn_edit_format_scope *path, size_t *out_count);

bool litryn_edit_format_effective(litryn_authored_profile_context context,
                                  litryn_authored_wrapper_kind kind);

litryn_result litryn_edit_format_projection_scopes(
    const litryn_authored_paragraph_text_request *r,
    const litryn_authored_profile_projection *projection, litryn_edit_format_scope *scopes,
    litryn_authored_edit_measurement *work, litryn_authored_edit_capability *capability);

#endif
