/* The range planners' private layouts and the calls their files make into each other. */
#ifndef LITRYN_AUTHORED_EDIT_RANGE_INTERNAL_H
#define LITRYN_AUTHORED_EDIT_RANGE_INTERNAL_H

#include "authored_edit_private.h"
#include "authored_plan_build.h"

typedef struct format_paragraph
{
    litryn_authored_formatted_text current;
    litryn_authored_handle owner;
    size_t start, end, syntax_entry, body_index;
} format_paragraph;

struct litryn_authored_format_range
{
    litryn_allocator allocator;
    litryn_authored_format_range_request request;
    size_t count, allocation_size;
    litryn_authored_handle body;
    size_t first_owner, owner_count;
    litryn_authored_origin edges[2];
    bool edge_marker[2];
    bool persistent_right; /* Scoped native breaks never publish an interior vacancy. */

    litryn_u64 syntax_publication;
    bool paragraph_scope;
    litryn_authored_handle scope_owner;
    litryn_authored_origin paragraph_style; /* Proved existing symbol; zero means new scope. */
    /* A scope only a composition change writes (paragraph_scope_range_create): a paragraph style
     * refuses it. */
    size_t subject_end; /* Where the id of a scope that has one ends, else 0. */
    /* A list item's, a caption's or a cell's scope: its paragraph style is its own `style:`
     * option, which a new style is written as (LANGUAGE §6), not a subject. */
    bool style_option;
    /* A bare table cell's paragraph (paragraph_scope_range_create on its row): its new scope
     * closes before the spaces that part its text from the next `|` (LANGUAGE §8). */
    bool bare_cell;
    format_paragraph paragraphs[];
};

/* Enter in a heading's or a list item's own text (EDITING "Enter in a heading or a list
 * item"). One step of the path from a story's Content down to the edited Text or an empty item's
 * gap. */
typedef struct
{
    litryn_authored_core_form core; /* NONE for a node that is not a call. */
    litryn_authored_kind kind;
    litryn_authored_origin whole;
    size_t interior_start, interior_end; /* A container's or wrapper's body, between its braces. */
} break_step;

enum
{
    BREAK_DEPTH = 64,
    BREAK_HEADER = 256, /* A copied header (an item's, a span's, a list's) longer is refused. */
};

/* The path from `scope`'s Content down to the edited Text (or, `gap`, an empty item's caret line),
 * each call with its body: w->found when it reaches it through Content, paragraphs, fixed scopes,
 * \\block, \\format, lists and their items and headings only. `at` is the Text's start or the gap's
 * position; `single` refuses an item of more than one paragraph (Enter's). */
typedef struct
{
    break_step path[BREAK_DEPTH];
    litryn_authored_handle handles[BREAK_DEPTH];
    size_t index[BREAK_DEPTH];                  /* Each level's index among its owner's children. */
    litryn_authored_handle owners[BREAK_DEPTH]; /* The node each level was found in. */
    litryn_authored_handle owner;               /* The one the Text was found in. */
    size_t depth, container, list;
    bool marker, found;
} break_walk_path;

litryn_result litryn_edit_range_format_child(const litryn_authored_result *result,
                                             litryn_authored_handle body, size_t index,
                                             litryn_authored_handle *child,
                                             litryn_authored_origin *origin,
                                             litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_child_before(const litryn_authored_result *result,
                                             litryn_authored_handle content, size_t count,
                                             size_t start, size_t *out,
                                             litryn_authored_edit_measurement *work);

/* The innermost Content or Paragraph in `content` holding source position `at`. */
litryn_result litryn_edit_range_innermost(const litryn_authored_result *result,
                                          litryn_authored_handle content, size_t at,
                                          litryn_authored_handle *out,
                                          litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_flow_cut(const litryn_authored_text_edit_request *r,
                                         litryn_authored_handle text, size_t at, bool *out,
                                         litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_flow_text(const litryn_authored_result *result,
                                          litryn_authored_handle text, bool *out,
                                          litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_anchored_inline(const litryn_authored_text_edit_request *r,
                                                litryn_authored_handle node, bool *out,
                                                litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_flow_plain_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r, size_t from, size_t to,
    litryn_authored_edit_affinity affinity, litryn_authored_edit_measurement work,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_edit_range_break_interior(const litryn_authored_text_edit_request *r,
                                               litryn_authored_content_scope scope,
                                               litryn_authored_handle node, break_step *step,
                                               bool *ok, litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_break_header(const litryn_authored_text_edit_request *r,
                                             size_t from, size_t to, bool *ok,
                                             litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_list_split(const litryn_authored_text_edit_request *r,
                                           const break_step *list, size_t *opening, size_t *closing,
                                           litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_break_indent(const litryn_authored_text_edit_request *r, size_t at,
                                             size_t *out, litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_heading_separation(const litryn_authored_text_edit_request *r,
                                                   size_t start, size_t end, size_t *before,
                                                   size_t *after,
                                                   litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_break_walk(const litryn_authored_text_edit_request *r,
                                           litryn_authored_content_scope scope, size_t at, bool gap,
                                           bool single, break_walk_path *w,
                                           litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_join_body(const litryn_authored_result *result,
                                          litryn_authored_handle call, litryn_authored_handle *out,
                                          litryn_authored_edit_measurement *work);

litryn_result litryn_edit_range_format_map_endpoint(const litryn_authored_plan_edit *edits,
                                                    size_t count, size_t position, bool start,
                                                    size_t *out);

litryn_result litryn_edit_range_format_fragment_valid(
    const litryn_authored_paragraph_text_request *request, litryn_authored_text_fragment fragment,
    size_t start, size_t end, bool *out_valid, litryn_authored_edit_measurement *work);

/* One byte of a flow's source, counted as inspected and copied. */
static inline litryn_result flow_byte(const litryn_authored_text_edit_request *r, size_t at,
                                      unsigned char *out, litryn_authored_edit_measurement *work)
{
    ++work->context_bytes_inspected;
    ++work->source_bytes_copied;
    return litryn_source_copy(r->source, r->expected_revision, at, 1, out);
}

static inline bool flow_space(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

/* Whether [from, to) holds whitespace only. */
static inline litryn_result flow_blank(const litryn_authored_text_edit_request *r, size_t from,
                                       size_t to, bool *out, litryn_authored_edit_measurement *work)
{
    *out = true;
    for (size_t at = from; at < to && *out; ++at)
    {
        unsigned char byte;
        const litryn_result status = flow_byte(r, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out = flow_space(byte);
    }
    return LITRYN_OK;
}

/* A body written on lines of its own: *text is where its text starts on the line after `box`'s
 * opener, *closer the line ending before the line its closer stands on. Where text stands on the
 * opener's line, or on the closer's, *text is the body's start, or *closer its end. */
litryn_result litryn_edit_range_own_lines(const litryn_authored_text_edit_request *r,
                                          const break_step *box, size_t *text, size_t *closer,
                                          litryn_authored_edit_measurement *work);

/* Enter, or Backspace, on an empty paragraph that stands alone in an item, or after the objects
 * standing free in it: the item leaves its list with them, as an empty item ends the list. */
litryn_result litryn_edit_range_empty_item(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

#endif
