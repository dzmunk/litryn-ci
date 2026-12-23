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
    /* A heading, list, item, figure, caption, table, row or cell around it, or a \\link span:
     * text no paragraph break goes inside. */
    bool container;
    /* A span (litryn_edit_span_scope_header): its opening is its own header, the source bytes
     * [start, open_end), spelling.opening_length their count, and spelling.opening NULL, or those
     * bytes copied where a planner reopens the span with the boundary splitter. It marks nothing.
     */
    bool source_header;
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

/* Whether `scope` is a fixed wrapper of `kind`. A `\\format`, `\\block` or container scope has
 * no spelling of its own and marks nothing, whatever its `kind` field holds. */
static inline bool litryn_edit_format_marks(const litryn_edit_format_scope *scope,
                                            litryn_authored_wrapper_kind kind)
{
    return scope->spelling.opening != NULL && !scope->source_header && scope->kind == kind;
}

/* Whether the boundary splitter can close and reopen `scopes` (innermost first) for `kind` at
 * `position` (the range's start when `left`, its end otherwise): no scope it would write again
 * lacks a spelling (a span's copied header is one) inside the outermost wrapper of `kind`. At the
 * range's end, a scope ending there with the scopes inside it (a `\\link` whose text the range
 * ends with) is closed by its own `}` and never reopened, so it needs none. */
bool litryn_edit_format_split_supported(const litryn_edit_format_scope *scopes, size_t count,
                                        litryn_authored_wrapper_kind kind, size_t position,
                                        bool left);

void litryn_edit_format_split_boundary(const litryn_edit_format_scope *scopes, size_t count,
                                       litryn_authored_wrapper_kind kind, size_t position,
                                       bool left, unsigned char *payload,
                                       struct litryn_authored_plan_edit *edit);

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

/* Widens `edit` over the closer and the header between two \\verb it brings together, taking away
 * the wrapper ends between them: written alike, they are one \\verb again
 * (`\\verb{a}\\strong{\\verb{b}}` without its Strong is `\\verb{ab}`), unless their text would then
 * close it early or the range ends between them. */
litryn_result litryn_edit_format_rejoin_code(const litryn_authored_paragraph_text_request *r,
                                             const litryn_authored_profile_projection *projection,
                                             struct litryn_authored_plan_edit *edit,
                                             litryn_authored_edit_measurement *work);

/* Wraps `edit`, planned at a place inside a \\verb's text (code; NULL for none), in the \\verb's
 * closer and, after it, its header and opener again: the code is parted there. The whole is written
 * to payload + *used. */
litryn_result litryn_edit_format_part_code(const litryn_authored_paragraph_text_request *r,
                                           const litryn_authored_profile_piece *code,
                                           unsigned char *payload, size_t *used,
                                           struct litryn_authored_plan_edit *edit,
                                           litryn_authored_edit_measurement *work);

bool litryn_edit_format_effective(litryn_authored_profile_context context,
                                  litryn_authored_wrapper_kind kind);

/* With `spans`, a span the range crosses or holds is a scope of its own source header
 * (source_header), closed and reopened as a fixed scope is, a \\link too (a container: never
 * split by a break); without, it is a container the range stays within. Only a planner that
 * copies those headers from the source passes `spans`. With `crossing`, a `\\block` or
 * `\\format` the range crosses is no boundary: its delimiters' places are kept without a
 * spelling, so formatting set on wraps each side in its own context, and formatting taken off
 * splits it at the range's edge with its copied header (or keeps it whole where the range ends
 * with it) before unformatting inside. */
litryn_result
litryn_edit_format_projection_scopes(const litryn_authored_paragraph_text_request *r,
                                     const litryn_authored_profile_projection *projection,
                                     bool spans, bool crossing, litryn_edit_format_scope *scopes,
                                     litryn_authored_edit_measurement *work,
                                     litryn_authored_edit_capability *capability);

#endif
