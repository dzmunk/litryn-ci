#ifndef LITRYN_AUTHORED_EDIT_FORMAT_H
#define LITRYN_AUTHORED_EDIT_FORMAT_H

#include "authored_edit.h"
#include "authored_wrapper.h"

/* Fixed-scope mechanics used only by the checked range planners.
 * Values borrow the current source/projection; spelling points to static grammar
 * bytes. Selected/content are caller-owned scratch flags, never persistent state.
 * No allocator, ownership transfer, source commit or publication is introduced. */
typedef struct litryn_edit_format_scope
{
    size_t entry, start, open_end, close, end;
    litryn_authored_wrapper_facts spelling;
    bool selected, content;
    /* A heading, list, item, figure, caption, table, row or cell around it, or a \\link span:
     * text no paragraph break goes inside. */
    bool container;
    /* A span (litryn_edit_span_scope_header): its opening is its own header, the source bytes
     * [start, open_end), spelling.opening_length their count, and spelling.opening NULL, or those
     * bytes copied where a planner reopens the span. */
    bool source_header;
} litryn_edit_format_scope;

/* Raw-boundary checks borrow an already acquired Text context, without copying
 * it. Projection storage has one slot per context; path storage has the same
 * capacity and is filled innermost first. Outputs on error/refusal are not facts.
 * No pointer returned here escapes planning. */

static inline bool litryn_edit_format_whitespace(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

bool litryn_edit_format_joined_punctuation(unsigned char left, unsigned char right);

litryn_result
litryn_edit_format_projection_path(const litryn_authored_profile_projection *projection,
                                   const litryn_edit_format_scope *all, size_t context,
                                   litryn_edit_format_scope *path, size_t *out_count);

/* Whether a \\verb can be parted at `at`, inside its literal text: each half, in delimiters of its
 * own like the ones it has, reads as its bytes (its braces nest there, its group closes only at its
 * closer, and neither half has a line ending at the parting, which a literal group would drop). */
litryn_result litryn_edit_format_code_parts(const litryn_authored_paragraph_text_request *r,
                                            const litryn_authored_profile_piece *code, size_t at,
                                            bool *out, litryn_authored_edit_measurement *work);

/* A span the range crosses or holds is a scope of its own source header (source_header), closed
 * and reopened as a fixed scope is, a \\link too (a container: never split by a break). A `\\block`
 * or `\\format` round the range is its container; one the range crosses is a boundary it refuses.
 */
litryn_result litryn_edit_format_projection_scopes(
    const litryn_authored_paragraph_text_request *r,
    const litryn_authored_profile_projection *projection, litryn_edit_format_scope *scopes,
    litryn_authored_edit_measurement *work, litryn_authored_edit_capability *capability);

#endif
