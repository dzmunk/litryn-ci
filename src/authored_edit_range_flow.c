/* Deletes and joins across a flow: paragraphs removed, nested and blank ones, an anchored object's
 * place in its line, and joins across scopes and seams.
 *
 * Deletion across a block's paragraphs. A \block body's paragraphs are transparent flow in the
 * root Paragraph holding the block: Text and ParagraphSeparator children of one Content, not
 * Paragraph nodes, so the format range (one projected segment per Paragraph) cannot hold them. */
#include "authored_edit.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include <string.h>

/* A flow and the scopes around it, down from the root Paragraph: level 0 is that Paragraph, each
 * further level the body of a scope written in the level above. A \block's body is a paragraph
 * scope, its braces paragraph edges; a \format family scope's body and a fixed wrapper's (\strong,
 * \emph, \strike, a prose script: its own children) are inline, the paragraph they are in going
 * on outside them. */
typedef struct flow_level
{
    litryn_authored_handle owner;
    size_t index;                  /* The child holding the next level, or the Text sought. */
    size_t start, end;             /* Between the scope's delimiters (level 0: its whole). */
    size_t whole_start, whole_end; /* The scope's whole construct in the level above. */
    bool inline_scope;
} flow_level;

enum
{
    FLOW_LEVELS = 32
};

typedef struct flow_path
{
    flow_level level[FLOW_LEVELS];
    size_t count;
} flow_path;

/* Whether child `node` is a scope flow goes into: *out_body its body (a fixed wrapper's is its own
 * children), null for any other child, and whether that body is inline. */
static litryn_result flow_scope(const litryn_authored_result *result, litryn_authored_handle node,
                                litryn_authored_handle *out_body, bool *out_inline,
                                litryn_authored_edit_measurement *work)
{
    *out_body = litryn_authored_handle_null();
    *out_inline = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind == LITRYN_AUTHORED_STRONG || info.kind == LITRYN_AUTHORED_EMPHASIS ||
        info.kind == LITRYN_AUTHORED_STRIKE || info.kind == LITRYN_AUTHORED_UNDERLINE ||
        info.kind == LITRYN_AUTHORED_SUPERSCRIPT || info.kind == LITRYN_AUTHORED_SUBSCRIPT)
    {
        if (!info.flags && !info.issue_count)
        {
            *out_body = node;
            *out_inline = true;
        }
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct = {0};
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        status = litryn_authored_result_construct(result, node, &construct);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_BLOCK &&
         construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
         construct.core_form != LITRYN_AUTHORED_CORE_LINK))
    {
        return status;
    }
    for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out_body = entry.target;
        }
    }
    *out_inline = construct.core_form != LITRYN_AUTHORED_CORE_BLOCK;
    return status;
}

/* Scope body `owner`'s interior, between its open and close delimiters; *found false where it has
 * no such clean pair. */
static litryn_result flow_interior(const litryn_authored_result *result,
                                   litryn_authored_handle owner, size_t *out_start, size_t *out_end,
                                   bool *found, litryn_authored_edit_measurement *work)
{
    *found = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.flags || info.issue_count)
    {
        return status;
    }
    litryn_authored_origin open = {0}, close = {0}, body = {0};
    size_t roles = 0;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, owner, i, &origin);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || origin.source_entry)
        {
            return status;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER)
        {
            open = origin;
            ++roles;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER)
        {
            close = origin;
            ++roles;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            body = origin;
            ++roles;
        }
    }
    *found = roles == 3 && open.length && close.length && open.start + open.length == body.start &&
             body.start + body.length == close.start;
    *out_start = body.start;
    *out_end = close.start;
    return LITRYN_OK;
}

/* The flow down from `scope`'s child holding `first` to the deepest level whose children hold
 * `first` and `last` apart, or hold `node` itself (*found); *out_last is the child holding `last`
 * there. */
static litryn_result flow_locate(const litryn_authored_text_edit_request *r,
                                 litryn_authored_content_scope scope, size_t first, size_t last,
                                 litryn_authored_handle node, flow_path *path, size_t *out_last,
                                 bool *found, litryn_authored_edit_measurement *work)
{
    *found = false;
    path->count = 0;
    litryn_authored_handle owner;
    size_t index = 0;
    litryn_authored_origin whole = {0};
    litryn_result status =
        litryn_edit_range_flow_child(r->result, scope.content, first, &owner, &index, work);
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(owner))
    {
        status = litryn_edit_node_whole(r->result, owner, &whole);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(owner) || whole.source_entry)
    {
        return status;
    }
    path->level[0] = (flow_level){.owner = owner,
                                  .start = whole.start,
                                  .end = whole.start + whole.length,
                                  .whole_start = whole.start,
                                  .whole_end = whole.start + whole.length};
    path->count = 1;
    for (;;)
    {
        flow_level *level = &path->level[path->count - 1];
        litryn_authored_handle a, b;
        status =
            litryn_edit_range_flow_child(r->result, level->owner, first, &a, &level->index, work);
        if (status == LITRYN_OK)
        {
            status =
                litryn_edit_range_flow_child(r->result, level->owner, last, &b, out_last, work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(a) ||
            !litryn_authored_handle_is_valid(b))
        {
            return status;
        }
        if (!litryn_authored_handle_equal(a, b) || litryn_authored_handle_equal(a, node))
        {
            *found = true;
            return LITRYN_OK;
        }
        if (path->count == FLOW_LEVELS)
        {
            return LITRYN_OK;
        }
        flow_level next = {.owner = litryn_authored_handle_null()};
        bool interior = false;
        status = flow_scope(r->result, a, &next.owner, &next.inline_scope, work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner))
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, work);
        }
        if (status == LITRYN_OK && interior)
        {
            status = litryn_edit_node_whole(r->result, a, &whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || whole.source_entry)
        {
            return status;
        }
        next.whole_start = whole.start;
        next.whole_end = whole.start + whole.length;
        path->level[path->count++] = next;
    }
}

/* Whether only whitespace lies between `at`, in level `k`, and its paragraph's edge on one side
 * (`backward`: before it): a ParagraphSeparator child (*separated), else the level's interior
 * edge, past which an inline level's paragraph goes on in the level above. */
static litryn_result flow_bound_blank(const litryn_authored_text_edit_request *r,
                                      const flow_path *path, size_t k, size_t at, bool backward,
                                      bool *blank, bool *separated,
                                      litryn_authored_edit_measurement *work)
{
    *blank = true;
    *separated = false;
    for (;;)
    {
        const flow_level *level = &path->level[k];
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(r->result, level->owner, &info);
        ++work->authored_records_inspected;
        size_t low = 0;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_child_before(r->result, level->owner, info.child_count, at,
                                                    &low, work);
        }
        size_t edge = backward ? level->start : level->end;
        /* Nearest first: a separator bounds the paragraph; anything but blank Text is its text. */
        const size_t first = backward ? low : (low ? low - 1 : 0);
        for (size_t step = 0; status == LITRYN_OK && step < info.child_count; ++step)
        {
            if (backward ? step >= first : first + step >= info.child_count)
            {
                break;
            }
            const size_t c = backward ? first - 1 - step : first + step;
            litryn_authored_handle child;
            litryn_authored_origin whole;
            litryn_authored_node_info kind;
            status =
                litryn_edit_range_format_child(r->result, level->owner, c, &child, &whole, work);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &kind);
                ++work->authored_records_inspected;
            }
            if (status != LITRYN_OK || whole.source_entry)
            {
                *blank = false;
                return status;
            }
            const size_t end = whole.start + whole.length;
            if (backward ? whole.start >= at : end <= at)
            {
                continue;
            }
            if (kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                /* Only a body of paragraphs holds a clean one: a blank line in an inline body is a
                 * lowering error (LANGUAGE §12), bounding nothing here. */
                if (kind.flags || kind.issue_count || level->inline_scope)
                {
                    *blank = false;
                    return LITRYN_OK;
                }
                edge = backward ? end : whole.start;
                *separated = true;
                break;
            }
            if (kind.kind != LITRYN_AUTHORED_TEXT)
            {
                *blank = false;
                return LITRYN_OK;
            }
            status = backward
                         ? flow_blank(r, whole.start, at < end ? at : end, blank, work)
                         : flow_blank(r, at > whole.start ? at : whole.start, end, blank, work);
            if (status != LITRYN_OK || !*blank)
            {
                return status;
            }
        }
        if (status == LITRYN_OK)
        {
            status = backward ? flow_blank(r, edge, at, blank, work)
                              : flow_blank(r, at, edge, blank, work);
        }
        if (status != LITRYN_OK || !*blank || *separated || !level->inline_scope || !k)
        {
            return status;
        }
        at = backward ? level->whole_start : level->whole_end;
        --k;
    }
}

/* The byte beside `at`, in level `k`, on one side (`backward`: before it), out of an inline
 * level's interior into the level above; *edge at a paragraph scope's edge, where it is 0. */
static litryn_result flow_beside(const litryn_authored_text_edit_request *r, const flow_path *path,
                                 size_t k, size_t at, bool backward, unsigned char *byte,
                                 bool *edge, litryn_authored_edit_measurement *work)
{
    *byte = 0;
    *edge = false;
    for (;;)
    {
        const flow_level *level = &path->level[k];
        if (backward ? at > level->start : at < level->end)
        {
            return flow_byte(r, backward ? at - 1 : at, byte, work);
        }
        if (!level->inline_scope || !k)
        {
            *edge = true;
            return LITRYN_OK;
        }
        at = backward ? level->whole_start : level->whole_end;
        --k;
    }
}

/* The deletion [from, to) in level `k` of `path`, as written, or its replacement by the request's
 * typed text. A deletion of all of an inline scope's text deletes the scope (a whole paragraph in
 * one is all its text, as it holds no break); one is refused where it would leave a scope only
 * spaces inside a paragraph, two ordinary spaces collapsing, an ordinary space at a paragraph's
 * edge or `-` beside
 * `-`; a `join` refuses a space either side too (hidden at its paragraph's edge before). A `whole`
 * paragraph leaves `\blankline`. The caret stays at the deletion, beside what it touches: after
 * the kept text before it, else before the text after it, past a scope's delimiters to that text.
 * Typed text is encoded as typing writes it (explicit spaces where an ordinary one would merge or
 * hide at an edge), the caret after it. A join keeping two inline scopes apart puts the caret at
 * `kept`, the end of the earlier paragraph's text before the deletion (SIZE_MAX: none such). The
 * Unicode seams are the caller's to prove: the session reads them in the displayed text
 * (litryn_editor_delete_validate_text_seam). */
static litryn_result flow_remove(litryn_allocator allocator,
                                 const litryn_authored_text_edit_request *r, const flow_path *path,
                                 size_t k, size_t from, size_t to, bool whole, bool join,
                                 size_t kept, litryn_authored_content_scope scope,
                                 litryn_authored_edit_measurement work,
                                 litryn_authored_text_edit_plan **out_plan,
                                 litryn_authored_edit_disposition *out_disposition,
                                 litryn_authored_edit_capability *out_capability,
                                 litryn_authored_edit_measurement *out_measurement)
{
    const flow_level *level = &path->level[k];
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status = LITRYN_OK;
    const unsigned char *typed = r->replacement;
    const size_t typed_length = r->replacement_length;
    bool horizontal = false;
    if (typed_length && (join || !litryn_edit_replacement_valid(typed, typed_length, &horizontal)))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    /* Deleting all of an inline scope's text deletes the scope, and an enclosing one it leaves
     * empty in turn (EDITING "Inside fixed formatting"), with spaces it holds at
     * a whole paragraph's edges; one it would leave only spaces inside a paragraph refuses. */
    while (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && k &&
           level->inline_scope && !typed_length)
    {
        bool before = false, after = false;
        status = flow_blank(r, level->start, from, &before, &work);
        if (status == LITRYN_OK)
        {
            status = flow_blank(r, to, level->end, &after, &work);
        }
        if (status != LITRYN_OK || !before || !after)
        {
            break;
        }
        if (!whole && (from != level->start || to != level->end))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK;
            break;
        }
        from = level->whole_start;
        to = level->whole_end;
        level = &path->level[--k];
    }
    unsigned char left = 0, right = 0;
    bool left_edge = false, right_edge = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (!whole || typed_length))
    {
        status = flow_beside(r, path, k, from, true, &left, &left_edge, &work);
        if (status == LITRYN_OK)
        {
            status = flow_beside(r, path, k, to, false, &right, &right_edge, &work);
        }
        left_edge = left_edge || flow_space(left);
        right_edge = right_edge || flow_space(right);
        if (status == LITRYN_OK && !typed_length &&
            ((flow_space(right) && left_edge) || (flow_space(left) && right_edge) ||
             (left == '-' && right == '-') || (join && (flow_space(left) || flow_space(right)))))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        /* As typing over a range in one paragraph: a space typed after `-`, or text before an
         * opening brace, has no proof of its spelling here. */
        if (status == LITRYN_OK && typed_length &&
            ((litryn_edit_format_whitespace(typed[0]) && left == '-') || right == '{'))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    /* Typed text, encoded as typing writes it: explicit spaces where an ordinary one would merge
     * with a kept space or hide at a paragraph's edge, `\\|` in a row's body. */
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t encoded_capacity = 0, used = 0;
    bool pipe = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && typed_length)
    {
        status = litryn_edit_pipe(r->syntax, from, typed, typed_length, &pipe, &work);
        if (status == LITRYN_OK &&
            !litryn_edit_encode_literal(NULL, &encoded_capacity, typed, typed_length, left_edge,
                                        right_edge, pipe))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status == LITRYN_OK && encoded_capacity > sizeof(local))
        {
            status = litryn_edit_allocate_counted(allocator, encoded_capacity, 1, (void **)&encoded,
                                                  &work);
            if (status != LITRYN_OK)
            {
                encoded = local;
            }
        }
        if (status == LITRYN_OK)
        {
            (void)litryn_edit_encode_literal(encoded, &used, typed, typed_length, left_edge,
                                             right_edge, pipe);
            work.replacement_bytes_inspected = typed_length;
        }
    }
    static const unsigned char blank[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const bool blanked = whole && !typed_length;
    litryn_authored_plan_edit edit = {.start = from,
                                      .delete_length = to - from,
                                      .insert = typed_length ? encoded
                                                : blanked    ? blank
                                                             : NULL,
                                      .insert_length = typed_length ? used
                                                       : blanked    ? sizeof(blank) - 1
                                                                    : 0};
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && typed_length)
    {
        size_t typed_end = used;
        status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                               &edit, 1, 0, encoded, 0, &typed_end, NULL, &work);
        used = edit.insert_length;
    }
    else if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && blanked)
    {
        status = litryn_edit_end_planned_atom(r->source, r->expected_revision, r->expected_length,
                                              &edit, 1, 0, &work);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.text_fragments_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (encoded != local)
        {
            litryn_deallocate(allocator, encoded, encoded_capacity, 1);
        }
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    const litryn_authored_edit_affinity affinity =
        typed_length || kept != SIZE_MAX ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
        : whole || left_edge             ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    size_t post = from;
    if (kept != SIZE_MAX)
    {
        post = kept; /* Before the deletion: unmoved by it. */
    }
    else if (typed_length)
    {
        post = from + used; /* After the typed text, inside the scope it was typed in. */
    }
    else if (!whole && affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        for (size_t j = k; j && path->level[j].inline_scope && post == path->level[j].start; --j)
        {
            post = path->level[j].whole_start;
        }
    }
    else if (!whole)
    {
        size_t at = to;
        for (size_t j = k; j && path->level[j].inline_scope && at == path->level[j].end; --j)
        {
            at = path->level[j].whole_end;
        }
        post = from + (at - to);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, encoded_capacity, 1);
    }
    if (status == LITRYN_OK && plan && blanked)
    {
        litryn_authored_plan_draft_get(plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* The inline scopes from `child`, a child of a flow, down to Text `text` at byte `at`, outermost
 * first (each a level as flow_locate makes them); *found false where another child stands between
 * (a block, a note, a literal group), and empty where `child` is `text`. */
static litryn_result flow_chain(const litryn_authored_text_edit_request *r,
                                litryn_authored_handle child, size_t at,
                                litryn_authored_handle text, flow_path *chain, bool *found,
                                litryn_authored_edit_measurement *work)
{
    *found = false;
    chain->count = 0;
    litryn_result status = LITRYN_OK;
    while (status == LITRYN_OK && litryn_authored_handle_is_valid(child))
    {
        if (litryn_authored_handle_equal(child, text))
        {
            *found = true;
            return LITRYN_OK;
        }
        if (chain->count == FLOW_LEVELS)
        {
            return LITRYN_OK;
        }
        flow_level next = {.owner = litryn_authored_handle_null()};
        bool interior = false;
        litryn_authored_origin whole = {0};
        status = flow_scope(r->result, child, &next.owner, &next.inline_scope, work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner) && next.inline_scope)
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, work);
        }
        if (status == LITRYN_OK && interior)
        {
            status = litryn_edit_node_whole(r->result, child, &whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || whole.source_entry)
        {
            return status;
        }
        next.whole_start = whole.start;
        next.whole_end = whole.start + whole.length;
        chain->level[chain->count] = next;
        status = litryn_edit_range_flow_child(r->result, next.owner, at, &child,
                                              &chain->level[chain->count].index, work);
        ++chain->count;
    }
    return status;
}

/* Whether `node` may be deleted whole in a flow: clean Text (litryn_edit_range_flow_text), or an
 * inline scope (flow_scope) holding only such children, `depth` levels down at most. */
static litryn_result flow_clean(const litryn_authored_text_edit_request *r,
                                litryn_authored_handle node, size_t depth, bool *clean,
                                litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind == LITRYN_AUTHORED_TEXT)
    {
        return status == LITRYN_OK ? litryn_edit_range_flow_text(r->result, node, clean, work)
                                   : status;
    }
    *clean = false;
    litryn_authored_handle body = litryn_authored_handle_null();
    bool inline_body = false;
    status = flow_scope(r->result, node, &body, &inline_body, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body) || !inline_body || !depth)
    {
        return status;
    }
    status = litryn_authored_result_node(r->result, body, &info);
    ++work->authored_records_inspected;
    *clean = true;
    for (size_t c = 0; status == LITRYN_OK && *clean && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        status = litryn_edit_range_format_child(r->result, body, c, &child, &whole, work);
        if (status == LITRYN_OK)
        {
            status = flow_clean(r, child, depth - 1, clean, work);
        }
    }
    return status;
}

/* Whether every child of `owner` wholly inside [from, to) may be deleted whole (flow_clean). */
static litryn_result flow_clean_span(const litryn_authored_text_edit_request *r,
                                     litryn_authored_handle owner, size_t from, size_t to,
                                     bool *clean, litryn_authored_edit_measurement *work)
{
    *clean = true;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, owner, &info);
    ++work->authored_records_inspected;
    for (size_t c = 0; status == LITRYN_OK && *clean && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        status = litryn_edit_range_format_child(r->result, owner, c, &child, &whole, work);
        if (status == LITRYN_OK && !whole.source_entry && whole.start >= from &&
            whole.start + whole.length <= to)
        {
            status = flow_clean(r, child, FLOW_LEVELS, clean, work);
        }
    }
    return status;
}

/* A deletion, or its replacement by typed text, from Text inside inline scopes of a flow's child
 * across one or more separators into another child (`left` and `right`: the scopes from each
 * child down to its Text, outermost first; one may be empty, the child the Text). Each side keeps
 * its scopes and their remaining text, apart (`\\strong{a[b}⏎⏎\\emph{c]d}` leaves
 * `\\strong{a}\\emph{d}`, as across root paragraphs); a scope left no text goes, and an enclosing
 * one it empties, as in one paragraph, while one left only spaces refuses; typed text keeps the
 * scope it is typed in (all of `\\strong{[ab}…` typed over leaves `\\strong{x}`). Its edits: the
 * text after the start in each scope on the left, the children between the two at level `k`, the
 * text before the end in each scope on the right; braces and headers between stay as written. Typed
 * text goes where the deletion starts. With neither side keeping scoped text, *handled is false
 * and [*from, *to) at level k is the caller's plain flow deletion. Spaces as flow_remove. */
static litryn_result
flow_remove_nested(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                   const flow_path *path, size_t k, const flow_path *left, const flow_path *right,
                   size_t *from, size_t *to, bool *handled, litryn_authored_content_scope scope,
                   litryn_authored_edit_measurement work, litryn_authored_text_edit_plan **out_plan,
                   litryn_authored_edit_disposition *out_disposition,
                   litryn_authored_edit_capability *out_capability,
                   litryn_authored_edit_measurement *out_measurement)
{
    *handled = false;
    litryn_authored_plan_edit edits[2 * FLOW_LEVELS + 1];
    litryn_authored_plan_edit tail[FLOW_LEVELS];
    size_t count = 0, tails = 0;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status = LITRYN_OK;
    /* Typed text keeps the scope it is typed in, as typing over all of a wrapper's text does. */
    bool kept[2] = {r->replacement_length != 0, false};
    size_t at[2] = {*from, *to};
    for (size_t side = 0; side < 2; ++side)
    {
        const flow_path *chain = side ? right : left;
        for (size_t m = chain->count; status == LITRYN_OK && m-- > 0;)
        {
            const flow_level *level = &chain->level[m];
            const size_t a = side ? level->start : at[0];
            const size_t b = side ? at[1] : level->end;
            if (!kept[side])
            {
                bool blank = false;
                status = side ? flow_blank(r, b, level->end, &blank, &work)
                              : flow_blank(r, level->start, a, &blank, &work);
                if (status == LITRYN_OK && blank)
                {
                    if (side ? b != level->end : a != level->start)
                    {
                        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK;
                        break;
                    }
                    at[side] = side ? level->whole_end : level->whole_start;
                    continue;
                }
                kept[side] = true;
            }
            bool clean = false;
            if (status == LITRYN_OK)
            {
                status = flow_clean_span(r, level->owner, a, b, &clean, &work);
            }
            if (status == LITRYN_OK && !clean)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                break;
            }
            if (a < b)
            {
                const litryn_authored_plan_edit edit = {.start = a, .delete_length = b - a};
                if (side)
                {
                    tail[tails++] = edit;
                }
                else
                {
                    edits[count++] = edit;
                }
            }
            at[side] = side ? level->whole_start : level->whole_end;
        }
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *handled = true;
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    *from = at[0];
    *to = at[1];
    if (!kept[0] && !kept[1])
    {
        return LITRYN_OK;
    }
    *handled = true;
    edits[count++] = (litryn_authored_plan_edit){.start = at[0], .delete_length = at[1] - at[0]};
    while (tails)
    {
        edits[count++] = tail[--tails];
    }
    /* The kept bytes the edits bring together: a kept side's text beside its first or last edit,
     * else the byte beside the flow child's place, past an inline level's braces. */
    const size_t first = edits[0].start;
    const size_t last = edits[count - 1].start + edits[count - 1].delete_length;
    unsigned char before = 0, after = 0;
    bool left_edge = false, right_edge = false;
    status = kept[0] ? flow_byte(r, first - 1, &before, &work)
                     : flow_beside(r, path, k, at[0], true, &before, &left_edge, &work);
    if (status == LITRYN_OK)
    {
        status = kept[1] ? flow_byte(r, last, &after, &work)
                         : flow_beside(r, path, k, at[1], false, &after, &right_edge, &work);
    }
    left_edge = left_edge || flow_space(before);
    right_edge = right_edge || flow_space(after);
    const unsigned char *typed = r->replacement;
    const size_t typed_length = r->replacement_length;
    bool horizontal = false;
    if (status == LITRYN_OK && typed_length &&
        !litryn_edit_replacement_valid(typed, typed_length, &horizontal))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT;
    }
    if (status == LITRYN_OK && !typed_length &&
        ((flow_space(after) && left_edge) || (flow_space(before) && right_edge)))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    if (status == LITRYN_OK && typed_length &&
        ((litryn_edit_format_whitespace(typed[0]) && before == '-') || after == '{'))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t encoded_capacity = 0, used = 0;
    bool pipe = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && typed_length)
    {
        status = litryn_edit_pipe(r->syntax, first, typed, typed_length, &pipe, &work);
        if (status == LITRYN_OK &&
            !litryn_edit_encode_literal(NULL, &encoded_capacity, typed, typed_length, left_edge,
                                        right_edge, pipe))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status == LITRYN_OK && encoded_capacity > sizeof(local))
        {
            status = litryn_edit_allocate_counted(allocator, encoded_capacity, 1, (void **)&encoded,
                                                  &work);
            if (status != LITRYN_OK)
            {
                encoded = local;
            }
        }
        if (status == LITRYN_OK)
        {
            (void)litryn_edit_encode_literal(encoded, &used, typed, typed_length, left_edge,
                                             right_edge, pipe);
            work.replacement_bytes_inspected = typed_length;
            edits[0].insert = encoded;
            edits[0].insert_length = used;
            size_t typed_end = used;
            status =
                litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                              edits, count, 0, encoded, 0, &typed_end, NULL, &work);
            used = edits[0].insert_length;
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status =
            litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.text_fragments_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (encoded != local)
        {
            litryn_deallocate(allocator, encoded, encoded_capacity, 1);
        }
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    /* The caret after the kept text before the deletion (and the typed text), else before the kept
     * text after it, inside its scope. */
    size_t post = first + used;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    if (!kept[0] && !typed_length)
    {
        post = last;
        for (size_t i = 0; i < count; ++i)
        {
            post -= edits[i].delete_length;
        }
        affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, first, last, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, encoded_capacity, 1);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_flow_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scope.records || !scope.bytes || r->expected_length > scope.bytes ||
        r->selection.start > r->expected_length ||
        r->selection.length > r->expected_length - r->selection.start)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    size_t from = r->selection.start, to = from + r->selection.length;
    litryn_authored_origin a, b;
    status = litryn_edit_node_whole(r->result, r->target, &a);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(r->result, last_text, &b);
    }
    work.authored_records_inspected += 2;
    if (status != LITRYN_OK || a.source_entry || b.source_entry)
    {
        return status;
    }
    /* Down from the scope's Paragraph through \block, \format and fixed wrapper bodies to the flow
     * whose children hold the two Texts apart (or one Text, for a whole paragraph). */
    flow_path path;
    size_t j = 0;
    bool found = false;
    status = flow_locate(r, scope, a.start, b.start, r->target, &path, &j, &found, &work);
    if (status != LITRYN_OK || !found || path.count < 2)
    {
        return status; /* Root text: the format range plans it. */
    }
    const size_t k = path.count - 1;
    const flow_level *level = &path.level[k];
    const size_t i = level->index;
    litryn_authored_handle ci, cj;
    litryn_authored_origin unused;
    status = litryn_edit_range_format_child(r->result, level->owner, i, &ci, &unused, &work);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_format_child(r->result, level->owner, j, &cj, &unused, &work);
    }
    /* Each end's Text, or the inline scopes around it in its child of the flow. */
    flow_path left, right;
    bool left_found = false, right_found = false;
    if (status == LITRYN_OK)
    {
        status = flow_chain(r, ci, a.start, r->target, &left, &left_found, &work);
    }
    if (status == LITRYN_OK)
    {
        status = flow_chain(r, cj, b.start, last_text, &right, &right_found, &work);
    }
    if (status != LITRYN_OK || !left_found || !right_found)
    {
        return status; /* Other structure around an end: the format range's. */
    }
    /* Between the ends only separators and what may be deleted whole (flow_clean). */
    size_t separators = 0;
    for (size_t c = i; c <= j; ++c)
    {
        if ((c == i && left.count) || (c == j && right.count))
        {
            continue;
        }
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info info;
        status = litryn_edit_range_format_child(r->result, level->owner, c, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
        }
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR && !info.flags && !info.issue_count)
        {
            ++separators;
            continue;
        }
        bool clean;
        status = flow_clean(r, child, FLOW_LEVELS, &clean, &work);
        if (status != LITRYN_OK || !clean)
        {
            return status;
        }
    }
    if (!separators && (left.count || right.count))
    {
        return LITRYN_OK; /* One paragraph's scopes: the format range's. */
    }
    if (left.count || right.count)
    {
        /* An end inside inline scopes of its flow child: each side keeps its scopes' remaining
         * text, or the deletion reaches past a scope it empties to the plain flow below. */
        bool cut_start = false, cut_end = false, handled = false;
        status = litryn_edit_range_flow_cut(r, r->target, from, &cut_start, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_flow_cut(r, last_text, to, &cut_end, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out_applies = true;
        if (!cut_start || !cut_end)
        {
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work,
                                           out_plan, out_disposition, out_capability,
                                           out_measurement);
        }
        status =
            flow_remove_nested(allocator, r, &path, k, &left, &right, &from, &to, &handled, scope,
                               work, out_plan, out_disposition, out_capability, out_measurement);
        if (status != LITRYN_OK || handled)
        {
            return status;
        }
        *out_applies = false;
    }
    /* The paragraphs' edges: the separators around the ends, or the scope's braces, past an
     * inline scope's to the paragraph it is in. */
    bool whole_start = false, whole_end = false, separated_start = false, separated_end = false;
    bool cut_start = false, cut_end = false;
    status = flow_bound_blank(r, &path, k, from, true, &whole_start, &separated_start, &work);
    if (status == LITRYN_OK)
    {
        status = flow_bound_blank(r, &path, k, to, false, &whole_end, &separated_end, &work);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_flow_cut(r, r->target, r->selection.start, &cut_start, &work);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_flow_cut(r, last_text, r->selection.start + r->selection.length,
                                            &cut_end, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool whole = whole_start && whole_end;
    if (!separators && (r->replacement_length || !whole || (!separated_start && !separated_end)))
    {
        return LITRYN_OK; /* Inside one paragraph, or its only one: the format range's. */
    }
    *out_applies = true;
    if (from < level->start || to > level->end || !cut_start || !cut_end)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    return flow_remove(allocator, r, &path, k, from, to, whole, false, SIZE_MAX, scope, work,
                       out_plan, out_disposition, out_capability, out_measurement);
}

/* Whether `node` is an inline object (LANGUAGE §5): a complete anchored visual whose `anchor`
 * does not set it on lines of its own, as lowering and the windowed profile read it, a margin note
 * or a construct its publication realized as one (a note in its line, a figure's or a group's, an
 * artwork's use), or inline maths (§12). */
litryn_result litryn_edit_range_anchored_inline(const litryn_authored_text_edit_request *r,
                                                litryn_authored_handle node, bool *out,
                                                litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_MATH && !info.flags &&
        !info.issue_count)
    {
        *out = true; /* Inline maths (LANGUAGE §12): one object of its line. */
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags ||
        info.issue_count)
    {
        return status;
    }
    status = litryn_authored_result_construct(r->result, node, &construct);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && construct.complete &&
        (construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
         construct.core_form == LITRYN_AUTHORED_CORE_REF ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
         construct.core_form == LITRYN_AUTHORED_CORE_TODAY))
    {
        /* A field in text (a note's mark, a \\ref, a page number or count, a date): its generated
         * label
         * is one object of its line. */
        *out = true;
        return LITRYN_OK;
    }
    if (status == LITRYN_OK && construct.complete &&
        construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
    {
        /* A captionless figure in a page margin written in its line, which the publication
         * realized as an object of that line; any other figure stands on lines of its own. */
        *out = litryn_authored_realized_object(r->realized, node);
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
         (construct.core_form != LITRYN_AUTHORED_CORE_NONE ||
          !litryn_authored_realized_object(r->realized, node))))
    {
        return status;
    }
    bool above = false, margin = false;
    for (size_t e = 0; status == LITRYN_OK && !above && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info binding;
        status = litryn_authored_result_entry(r->result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        status = litryn_authored_result_node(r->result, entry.target, &binding);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || binding.kind != LITRYN_AUTHORED_BINDING ||
            binding.entry_count != 1)
        {
            continue;
        }
        litryn_authored_name name;
        size_t segments = 0;
        litryn_authored_origin spelled;
        status = litryn_authored_result_name(r->result, entry.target, &name);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_name_segment_count(r->result, name, &segments);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || segments != 1)
        {
            continue;
        }
        status = litryn_authored_result_name_segment(r->result, name, 0, &spelled);
        ++work->authored_records_inspected;
        char word[7] = {0};
        if (status != LITRYN_OK || spelled.length != 6)
        {
            continue;
        }
        status =
            litryn_authored_result_copy_origin(r->result, &spelled, r->source_id, r->source, word);
        work->context_bytes_inspected += 6;
        if (status != LITRYN_OK || memcmp(word, "anchor", 6))
        {
            continue;
        }
        litryn_authored_entry value;
        status = litryn_authored_result_entry(r->result, entry.target, 0, &value);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, value.target, &spelled);
            ++work->authored_records_inspected;
        }
        /* On its own lines: above, at its column's top or bottom, in a margin or free
         * (LANGUAGE §5). */
        if (status == LITRYN_OK && spelled.length == 5)
        {
            status = litryn_authored_result_copy_origin(r->result, &spelled, r->source_id,
                                                        r->source, word);
            work->context_bytes_inspected += 5;
            above = status == LITRYN_OK && !memcmp(word, "above", 5);
        }
        else if (status == LITRYN_OK && (spelled.length == 3 || spelled.length == 4 ||
                                         spelled.length == 6 || spelled.length == 7))
        {
            status = litryn_authored_result_copy_origin(r->result, &spelled, r->source_id,
                                                        r->source, word);
            work->context_bytes_inspected += spelled.length;
            margin = status == LITRYN_OK &&
                     (spelled.length == 7   ? !memcmp(word, "outside", 7)
                      : spelled.length == 6 ? !memcmp(word, "inside", 6)
                                            : spelled.length == 4 && !memcmp(word, "free", 4));
            above = status == LITRYN_OK &&
                    (margin ||
                     (spelled.length == 3 ? !memcmp(word, "top", 3)
                                          : spelled.length == 6 && !memcmp(word, "bottom", 6)));
        }
    }
    /* A margin note or a free object written in its line (`outside`, `inside` or `free` after
     * text in its paragraph) is one the publication realized as an object of its line. */
    *out = status == LITRYN_OK &&
           (!above || (margin && litryn_authored_realized_object(r->realized, node)));
    return status;
}

/* The flow holding `node`: down from its root Paragraph in `scope` through scope bodies to the
 * level of which `node` is a child (*index). *flow false: none such. */
static litryn_result flow_find(const litryn_authored_text_edit_request *r,
                               litryn_authored_content_scope scope, litryn_authored_handle node,
                               size_t start, litryn_authored_handle *out_owner, size_t *out_index,
                               bool *out_flow, litryn_authored_edit_measurement *work)
{
    *out_flow = false;
    flow_path path;
    size_t unused = 0;
    bool found = false;
    const litryn_result status =
        flow_locate(r, scope, start, start, node, &path, &unused, &found, work);
    if (status == LITRYN_OK && found && path.count > 1)
    {
        *out_owner = path.level[path.count - 1].owner;
        *out_index = path.level[path.count - 1].index;
        *out_flow = true;
    }
    return status;
}

/* Whether child `index` of `owner` is a clean Text of whitespace only (the line end after an
 * inline object ending its paragraph is one). */
static litryn_result flow_blank_child(const litryn_authored_text_edit_request *r,
                                      litryn_authored_handle owner, size_t index, bool *out,
                                      litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_handle child;
    litryn_authored_origin whole;
    bool clean = false;
    litryn_result status =
        litryn_edit_range_format_child(r->result, owner, index, &child, &whole, work);
    if (status == LITRYN_OK && !whole.source_entry)
    {
        status = litryn_edit_range_flow_text(r->result, child, &clean, work);
    }
    if (status == LITRYN_OK && clean)
    {
        status = flow_blank(r, whole.start, whole.start + whole.length, out, work);
    }
    return status;
}

/* Child `index`'s neighbour of `owner` towards `backward`, if any (*out). */
static bool flow_step(size_t index, bool backward, size_t count, size_t *out)
{
    if (backward ? index == 0 : index + 1 >= count)
    {
        return false;
    }
    *out = backward ? index - 1 : index + 1;
    return true;
}

/* A neighbouring paragraph's visible edge in `owner`'s flow, across the separator beside child
 * `index` (before it when `backward`): *out_edge, with *out_text its Text, an inline object at
 * that edge (*out_object, *out_edge the construct's edge towards the separator), or a clean empty
 * paragraph's marker (*out_marker, *out_edge its far edge). *found false: none of these. Beside
 * an object (child `index` when `near_object`, or the neighbour), the line end after one ending
 * its paragraph is a blank Text of its own between it and the separator. */
static litryn_result flow_neighbour(const litryn_authored_text_edit_request *r,
                                    litryn_authored_handle owner, size_t index, bool backward,
                                    bool near_object, bool *found, bool *out_marker,
                                    bool *out_object, litryn_authored_handle *out_text,
                                    size_t *out_separator, size_t *out_edge,
                                    litryn_authored_edit_measurement *work)
{
    *found = false;
    *out_object = false;
    litryn_authored_node_info owner_info;
    litryn_result status = litryn_authored_result_node(r->result, owner, &owner_info);
    ++work->authored_records_inspected;
    size_t at = 0, beyond = 0;
    if (status != LITRYN_OK || !flow_step(index, backward, owner_info.child_count, &at))
    {
        return status;
    }
    bool blank = false;
    if (near_object)
    {
        status = flow_blank_child(r, owner, at, &blank, work);
        if (status != LITRYN_OK || (blank && !flow_step(at, backward, owner_info.child_count, &at)))
        {
            return status;
        }
    }
    if (!flow_step(at, backward, owner_info.child_count, &beyond))
    {
        return LITRYN_OK;
    }
    litryn_authored_handle separator, neighbour;
    litryn_authored_origin separator_origin, neighbour_origin;
    litryn_authored_node_info separator_info, neighbour_info;
    status =
        litryn_edit_range_format_child(r->result, owner, at, &separator, &separator_origin, work);
    if (status == LITRYN_OK)
    {
        status = flow_blank_child(r, owner, beyond, &blank, work);
    }
    if (status == LITRYN_OK && blank)
    {
        /* A blank Text with an object beyond it: the object is the neighbour's edge. */
        size_t object_at = 0;
        bool object = false;
        if (flow_step(beyond, backward, owner_info.child_count, &object_at))
        {
            status = litryn_edit_range_format_child(r->result, owner, object_at, &neighbour,
                                                    &neighbour_origin, work);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_range_anchored_inline(r, neighbour, &object, work);
            }
        }
        if (status == LITRYN_OK && object)
        {
            beyond = object_at;
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_format_child(r->result, owner, beyond, &neighbour,
                                                &neighbour_origin, work);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(r->result, separator, &separator_info);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(r->result, neighbour, &neighbour_info);
    }
    work->authored_records_inspected += 2;
    if (status != LITRYN_OK || separator_info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
        separator_info.flags || separator_info.issue_count || neighbour_origin.source_entry ||
        separator_origin.source_entry)
    {
        return status;
    }
    /* The separator's edge on the caret's side. */
    *out_separator =
        backward ? separator_origin.start + separator_origin.length : separator_origin.start;
    *out_text = neighbour;
    bool object = false;
    status = litryn_edit_range_anchored_inline(r, neighbour, &object, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (object)
    {
        /* An inline object (a field, a picture, inline maths) at the neighbour's edge: one atom
         * of its flow, the join's seam at the construct's edge (EDITING "Stops");
         * whitespace between it and the separator is a Text of its own, not this. */
        *out_marker = false;
        *out_object = true;
        *out_edge =
            backward ? neighbour_origin.start + neighbour_origin.length : neighbour_origin.start;
        *found = true;
        return LITRYN_OK;
    }
    if (neighbour_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, neighbour, &construct);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE ||
            !construct.complete || neighbour_info.flags || neighbour_info.issue_count ||
            neighbour_info.child_count || neighbour_info.entry_count)
        {
            return status;
        }
        *out_marker = true;
        *out_edge =
            backward ? neighbour_origin.start : neighbour_origin.start + neighbour_origin.length;
        *found = true;
        return LITRYN_OK;
    }
    bool clean;
    status = litryn_edit_range_flow_text(r->result, neighbour, &clean, work);
    if (status != LITRYN_OK || !clean)
    {
        return status;
    }
    size_t edge =
        backward ? separator_origin.start : separator_origin.start + separator_origin.length;
    for (;;)
    {
        unsigned char byte = 0;
        if (backward ? edge <= neighbour_origin.start
                     : edge >= neighbour_origin.start + neighbour_origin.length)
        {
            return LITRYN_OK;
        }
        status = flow_byte(r, backward ? edge - 1 : edge, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
        edge = backward ? edge - 1 : edge + 1;
    }
    *out_marker = false;
    *out_edge = edge;
    *found = true;
    return LITRYN_OK;
}

/* One deletion [from, to) with a TEXT post caret at `from`. */
litryn_result litryn_edit_range_flow_plain_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r, size_t from, size_t to,
    litryn_authored_edit_affinity affinity, litryn_authored_edit_measurement work,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_plan_edit edit = {.start = from, .delete_length = to - from};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_result status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, from, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* Whether the inline scopes `far` (a node of the level above) and `near` (a path level) pair for a
 * join: fixed wrappers of one kind, or spans whose headers are the same bytes (Enter copies a
 * span's header to split it, LANGUAGE §12). *far_body is `far`'s body. */
static litryn_result flow_same_scope(const litryn_authored_text_edit_request *r,
                                     litryn_authored_handle far, const flow_level *near,
                                     litryn_authored_handle *far_body, bool *same,
                                     litryn_authored_edit_measurement *work)
{
    *same = false;
    bool inline_body = false;
    litryn_result status = flow_scope(r->result, far, far_body, &inline_body, work);
    litryn_authored_node_info a, b;
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(*far_body) && inline_body)
    {
        status = litryn_authored_result_node(r->result, far, &a);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, near->owner, &b);
        }
        work->authored_records_inspected += 2;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(*far_body) || !inline_body)
    {
        return status;
    }
    if (a.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        *same = a.kind == b.kind; /* A fixed wrapper is its own body. */
        return LITRYN_OK;
    }
    /* A link pairs with none: links at a seam stay apart, as at the root (join_same_span). */
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(r->result, far, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || construct.core_form == LITRYN_AUTHORED_CORE_LINK)
    {
        return status;
    }
    /* A span: the near level is its body, past its header [whole_start, start). */
    litryn_authored_origin whole;
    status = litryn_edit_node_whole(r->result, far, &whole);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || whole.source_entry || b.kind != LITRYN_AUTHORED_CONTENT)
    {
        return status;
    }
    size_t start = 0, end = 0;
    bool interior = false;
    status = flow_interior(r->result, *far_body, &start, &end, &interior, work);
    if (status != LITRYN_OK || !interior || start < whole.start ||
        start - whole.start != near->start - near->whole_start)
    {
        return status;
    }
    for (size_t k = 0; k < start - whole.start; ++k)
    {
        unsigned char x, y;
        status = flow_byte(r, whole.start + k, &x, work);
        if (status == LITRYN_OK)
        {
            status = flow_byte(r, near->whole_start + k, &y, work);
        }
        if (status != LITRYN_OK || x != y)
        {
            return status;
        }
    }
    *same = true;
    return LITRYN_OK;
}

/* The inline scope `far` across a separator at level `k` from the scope the caret's path left at
 * level k + 1, paired while they match (flow_same_scope), then the far one's child at that edge
 * with level k + 2, and so on, outermost first: *far_edge becomes the innermost paired far scope's
 * interior edge towards the separator, *far_body that scope's body, *near_edge the near one's
 * edge; *paired is false where the first pair does not match. */
static litryn_result flow_pair(const litryn_authored_text_edit_request *r, const flow_path *path,
                               size_t k, litryn_authored_handle far, bool backward,
                               size_t *far_edge, litryn_authored_handle *far_body,
                               size_t *near_edge, bool *paired,
                               litryn_authored_edit_measurement *work)
{
    *paired = false;
    const size_t n = k + 1;
    if (n >= path->count || !path->level[n].inline_scope)
    {
        return LITRYN_OK;
    }
    const flow_level *near = &path->level[n];
    litryn_authored_handle body = litryn_authored_handle_null();
    bool same = false;
    litryn_result status = flow_same_scope(r, far, near, &body, &same, work);
    if (status != LITRYN_OK || !same)
    {
        return status;
    }
    litryn_authored_origin whole;
    size_t start = 0, end = 0;
    bool interior = false;
    status = litryn_edit_node_whole(r->result, far, &whole);
    if (status == LITRYN_OK)
    {
        status = flow_interior(r->result, body, &start, &end, &interior, work);
    }
    if (status != LITRYN_OK || !interior || whole.source_entry ||
        (backward ? whole.start + whole.length != *far_edge : whole.start != *far_edge))
    {
        return status;
    }
    *far_edge = backward ? end : start;
    *far_body = body;
    *near_edge = backward ? near->start : near->end;
    *paired = true;
    /* The far scope's child at that edge pairs with the next near level, if one matches. */
    if (start == end)
    {
        return LITRYN_OK;
    }
    size_t index = 0;
    litryn_authored_handle child;
    status = litryn_edit_range_flow_child(r->result, body, backward ? end - 1 : start, &child,
                                          &index, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
    {
        return status;
    }
    size_t far_next = *far_edge, near_next = *near_edge;
    litryn_authored_handle body_next = body;
    bool deeper = false;
    status =
        flow_pair(r, path, n, child, backward, &far_next, &body_next, &near_next, &deeper, work);
    if (status == LITRYN_OK && deeper)
    {
        *far_edge = far_next;
        *far_body = body_next;
        *near_edge = near_next;
    }
    return status;
}

/* Whether `node`, an inline scope (flow_scope) across a separator, keeps its text at the edge
 * towards it (its end, `backward`) as shown once the paragraphs join: neither it nor a scope
 * nested at that edge is empty or holds whitespace there, hidden at its paragraph's edge now.
 * *inner is the innermost such scope's interior edge there. */
static litryn_result flow_scope_shows(const litryn_authored_text_edit_request *r,
                                      litryn_authored_handle node, bool backward, bool *out,
                                      size_t *inner, litryn_authored_edit_measurement *work)
{
    *out = false;
    for (size_t depth = 0; depth < FLOW_LEVELS; ++depth)
    {
        litryn_authored_handle body;
        bool inline_body = false;
        litryn_result status = flow_scope(r->result, node, &body, &inline_body, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!litryn_authored_handle_is_valid(body) || !inline_body)
        {
            *out = depth != 0; /* Past the outermost: its text, the byte already read. */
            return LITRYN_OK;
        }
        size_t start = 0, end = 0;
        bool interior = false;
        unsigned char byte = 0;
        status = flow_interior(r->result, body, &start, &end, &interior, work);
        if (status == LITRYN_OK && interior && start < end)
        {
            status = flow_byte(r, backward ? end - 1 : start, &byte, work);
        }
        if (status != LITRYN_OK || !interior || start == end || flow_space(byte))
        {
            return status;
        }
        *inner = backward ? end : start;
        size_t index = 0;
        status = litryn_edit_range_flow_child(r->result, body, backward ? end - 1 : start, &node,
                                              &index, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!litryn_authored_handle_is_valid(node))
        {
            *out = true;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The end of one blank line from `at` towards `limit` (forward, or backward before `at`): two line
 * endings, CR LF one, and the whitespace between, as Enter writes with an empty paragraph's
 * marker; line endings past it stay as written. */
static litryn_result blank_line_cut(const litryn_authored_text_edit_request *r, size_t at,
                                    size_t limit, bool forward, size_t *out,
                                    litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    for (size_t endings = 0; status == LITRYN_OK && endings < 2 && at != limit;)
    {
        unsigned char byte = 0, pair = 0;
        status = flow_byte(r, forward ? at : at - 1, &byte, work);
        at = forward ? at + 1 : at - 1;
        const unsigned char first = forward ? '\r' : '\n';
        if (status == LITRYN_OK && byte == first && at != limit)
        {
            status = flow_byte(r, forward ? at : at - 1, &pair, work);
            if (status == LITRYN_OK && pair == (forward ? '\n' : '\r'))
            {
                at = forward ? at + 1 : at - 1; /* CR LF is one line ending. */
            }
        }
        endings += byte == '\n' || byte == '\r';
    }
    *out = at;
    return status;
}

/* Whether `node` is an empty paragraph's clean marker, `\\blankline`: *out_whole its bytes. */
static litryn_result flow_blank_marker(const litryn_authored_result *result,
                                       litryn_authored_handle node, bool *out,
                                       litryn_authored_origin *out_whole,
                                       litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags ||
        info.issue_count || info.child_count || info.entry_count)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(result, node, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE ||
        !construct.complete)
    {
        return status;
    }
    status = litryn_edit_node_whole(result, node, out_whole);
    *out = status == LITRYN_OK && !out_whole->source_entry;
    return status;
}

/* Backspace at a paragraph's start, or Delete at its end, whose separator is not beside its Text
 * `text` in one flow: it is first or last in a wrapper's body, the paragraph going on outside the
 * wrapper, or inside a wrapper written beside the Text. It is reached out of an inline scope at its
 * edge, or into one beside at its far edge, past blank Text in its own flow alone; the separator
 * and the whitespace around it there go, every delimiter stays. */
static litryn_result flow_join_across(litryn_allocator allocator,
                                      const litryn_authored_text_edit_request *r,
                                      litryn_authored_content_scope scope, flow_path *path,
                                      bool backward, litryn_authored_origin text,
                                      litryn_authored_edit_measurement work, bool *out_applies,
                                      litryn_authored_text_edit_plan **out_plan,
                                      litryn_authored_edit_disposition *out_disposition,
                                      litryn_authored_edit_capability *out_capability,
                                      litryn_authored_edit_measurement *out_measurement)
{
    const size_t caret = r->selection.start;
    size_t k = path->count - 1;
    size_t slot = backward ? path->level[k].index : path->level[k].index + 1;
    size_t kept = SIZE_MAX, inner = 0;
    /* Blank Text passed outside the separator's flow would be left, its hidden space shown. */
    bool moved = false, found = false, skipped = false;
    size_t skipped_level = SIZE_MAX; /* Where blank Text was passed, if at one level only. */
    litryn_authored_origin separator = {0};
    litryn_result status = LITRYN_OK;
    for (size_t step = 0; !found && step < 4 * FLOW_LEVELS; ++step)
    {
        flow_level *level = &path->level[k];
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, level->owner, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (backward ? slot == 0 : slot >= info.child_count)
        {
            if (!level->inline_scope || !k || skipped)
            {
                return LITRYN_OK;
            }
            --k;
            slot = backward ? path->level[k].index : path->level[k].index + 1;
            moved = true;
            continue;
        }
        const size_t c = backward ? slot - 1 : slot;
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info kind;
        status = litryn_edit_range_format_child(r->result, level->owner, c, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &kind);
            ++work.authored_records_inspected;
        }
        if (status != LITRYN_OK || whole.source_entry)
        {
            return status;
        }
        if (kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            if (kind.flags || kind.issue_count)
            {
                return LITRYN_OK;
            }
            separator = whole;
            found = true;
            break;
        }
        if (kind.kind == LITRYN_AUTHORED_TEXT)
        {
            bool clean = false, blank = false;
            status = litryn_edit_range_flow_text(r->result, child, &clean, &work);
            if (status == LITRYN_OK && clean)
            {
                status = flow_blank(r, whole.start, whole.start + whole.length, &blank, &work);
            }
            if (status != LITRYN_OK || !blank)
            {
                return status; /* Text there: no paragraph edge. */
            }
            slot = backward ? slot - 1 : slot + 1;
            skipped_level = skipped && skipped_level != k ? SIZE_MAX - 1 : k;
            moved = skipped = true;
            continue;
        }
        flow_level next = {.owner = litryn_authored_handle_null(),
                           .whole_start = whole.start,
                           .whole_end = whole.start + whole.length};
        bool interior = false;
        status = flow_scope(r->result, child, &next.owner, &next.inline_scope, &work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner) &&
            next.inline_scope && k + 1 < FLOW_LEVELS)
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, &work);
        }
        litryn_authored_node_info body;
        if (status == LITRYN_OK && interior)
        {
            status = litryn_authored_result_node(r->result, next.owner, &body);
            ++work.authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || skipped)
        {
            return status;
        }
        level->index = c;
        path->level[++k] = next;
        path->count = k + 1;
        slot = backward ? body.child_count : 0;
        moved = true;
    }
    if (!found)
    {
        return status;
    }
    const flow_level *level = &path->level[k];
    /* The far side: whitespace, then the neighbouring paragraph's Text in this flow. The flow is a
     * body of paragraphs, never an inline scope's (a clean separator lies in none): at its edge
     * there is no neighbouring paragraph. */
    size_t edge = backward ? separator.start : separator.start + separator.length;
    while (backward ? edge > level->start : edge < level->end)
    {
        unsigned char byte;
        status = flow_byte(r, backward ? edge - 1 : edge, &byte, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
        edge = backward ? edge - 1 : edge + 1;
    }
    if (backward ? edge == level->start : edge == level->end)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle far;
    size_t index = 0;
    bool clean = false;
    status = litryn_edit_range_flow_child(r->result, level->owner, backward ? edge - 1 : edge, &far,
                                          &index, &work);
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(far))
    {
        status = litryn_edit_range_flow_text(r->result, far, &clean, &work);
    }
    /* An empty paragraph there: its marker and the blank line between go (EDITING "Joins"). */
    bool marker = false;
    litryn_authored_origin marked = {0};
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far))
    {
        status = flow_blank_marker(r->result, far, &marker, &marked, &work);
        clean = marker;
    }
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far) && moved &&
        (!skipped || skipped_level == k) &&
        caret == (backward ? text.start : text.start + text.length))
    {
        /* Fixed wrappers of one kind, or spans of one header, on both sides of the
         * separator, as Enter splits one (LANGUAGE §12): the join removes the far one's
         * closing and the near one's opening too, so they become one, and the blank Text in
         * the separator's own flow between them goes with it. */
        size_t far_edge = edge, near_edge = 0;
        litryn_authored_handle body = litryn_authored_handle_null();
        bool paired = false;
        status = flow_pair(r, path, k, far, backward, &far_edge, &body, &near_edge, &paired, &work);
        /* Inside the innermost pair, a scope there of another kind stays apart; its text at
         * the edge must show, the caret at the earlier paragraph's text. */
        litryn_authored_handle child = litryn_authored_handle_null();
        size_t at_child = 0;
        if (status == LITRYN_OK && paired)
        {
            status = litryn_edit_range_flow_child(
                r->result, body, backward ? far_edge - 1 : far_edge, &child, &at_child, &work);
        }
        bool apart = false;
        if (status == LITRYN_OK && paired && litryn_authored_handle_is_valid(child))
        {
            litryn_authored_handle unused;
            status = flow_scope(r->result, child, &unused, &apart, &work);
            apart = apart && litryn_authored_handle_is_valid(unused);
        }
        if (status == LITRYN_OK && apart)
        {
            bool shows = false;
            status = flow_scope_shows(r, child, backward, &shows, &inner, &work);
            if (status != LITRYN_OK || !shows)
            {
                return status;
            }
            kept = backward ? inner : caret;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (paired)
        {
            *out_applies = true;
            return flow_remove(allocator, r, path, k, backward ? far_edge : near_edge,
                               backward ? near_edge : far_edge, false, true, kept, scope, work,
                               out_plan, out_disposition, out_capability, out_measurement);
        }
    }
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far))
    {
        /* An inline scope of another kind, or a span of another header, stays apart, as at
         * the root (EDITING "Joins"): only the separator and the whitespace beside it go. */
        status = flow_scope_shows(r, far, backward, &clean, &inner, &work);
        /* The caret at the earlier paragraph's text: the far scope's (Backspace), else the
         * caret's own (Delete), never between the two constructs. */
        kept = backward ? inner : caret;
    }
    if (status != LITRYN_OK || !clean)
    {
        return status;
    }
    /* The near side: whitespace up to the caret in its own flow, else up to the scope's edge,
     * nothing but delimiters lying between that and the caret. */
    size_t near = backward ? separator.start + separator.length : separator.start;
    bool blank = false;
    if (!moved)
    {
        status = backward ? flow_blank(r, near, caret, &blank, &work)
                          : flow_blank(r, caret, near, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        near = caret;
    }
    else
    {
        while (backward ? near < level->end : near > level->start)
        {
            unsigned char byte;
            status = flow_byte(r, backward ? near : near - 1, &byte, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!flow_space(byte))
            {
                break;
            }
            near = backward ? near + 1 : near - 1;
        }
        if (caret != (backward ? text.start : text.start + text.length))
        {
            return LITRYN_OK; /* Whitespace hidden at the Text's edge would show. */
        }
    }
    if (marker)
    {
        /* The marker and one blank line towards the caret, as Enter wrote them. */
        size_t cut = 0;
        status = blank_line_cut(r, backward ? marked.start + marked.length : marked.start, near,
                                backward, &cut, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out_applies = true;
        return backward ? litryn_edit_range_flow_plain_plan(
                              allocator, r, marked.start, cut, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                              work, out_plan, out_disposition, out_capability, out_measurement)
                        : litryn_edit_range_flow_plain_plan(
                              allocator, r, cut, marked.start + marked.length,
                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan, out_disposition,
                              out_capability, out_measurement);
    }
    /* A line ending past the blank line, between the two texts and nothing else, is a space
     * written as one, as Enter beside one leaves it: the last stays (EDITING "Joins"). */
    size_t from = backward ? edge : near, to = backward ? near : edge;
    size_t endings = 0, last = to;
    unsigned char beside[2] = {' ', ' '};
    status = flow_byte(r, from - 1, &beside[0], &work);
    if (status == LITRYN_OK)
    {
        status = flow_byte(r, to, &beside[1], &work);
    }
    for (size_t at = from;
         status == LITRYN_OK && !flow_space(beside[0]) && !flow_space(beside[1]) && at < to; ++at)
    {
        unsigned char byte;
        status = flow_byte(r, at, &byte, &work);
        if (status != LITRYN_OK || (byte != '\n' && byte != '\r'))
        {
            endings = 0;
            break;
        }
        unsigned char next = 0;
        if (byte == '\r' && at + 1 < to)
        {
            status = flow_byte(r, at + 1, &next, &work);
        }
        last = at;
        at += next == '\n';
        ++endings;
    }
    /* The spaces and tabs written at the seam's edge stay as Enter left them, the left run, else
     * the right (EDITING "Joins"): Backspace's caret goes after them, Delete's stays before. */
    size_t left_run = 0, right_run = 0;
    for (unsigned char byte = ' '; status == LITRYN_OK && !endings && from + left_run < to;
         ++left_run)
    {
        status = flow_byte(r, from + left_run, &byte, &work);
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
    }
    for (unsigned char byte = ' ';
         status == LITRYN_OK && !endings && !left_run && to - right_run > from; ++right_run)
    {
        status = flow_byte(r, to - right_run - 1, &byte, &work);
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    if ((left_run || right_run) && from + left_run + right_run < to)
    {
        const size_t caret_after = left_run ? SIZE_MAX : from + right_run;
        return flow_remove(allocator, r, path, k, from + left_run, to - right_run, false, false,
                           backward ? caret_after : from, scope, work, out_plan, out_disposition,
                           out_capability, out_measurement);
    }
    return flow_remove(allocator, r, path, k, from, endings > 2 ? last : to, false, endings <= 2,
                       kept, scope, work, out_plan, out_disposition, out_capability,
                       out_measurement);
}

/* A join whose seam has an inline object on a side: [from, to), the separator and the whitespace
 * around it, goes; a bare name the joined text would continue (`\\page-number` then `Next`) ends
 * with an empty option list `()` (LANGUAGE §12 "Tokens"), as at the root (edge_join). The caret is
 * at the seam, after it, with `affinity`. */
static litryn_result flow_seam_plan(litryn_allocator allocator,
                                    const litryn_authored_text_edit_request *r, size_t from,
                                    size_t to, litryn_authored_edit_affinity affinity,
                                    litryn_authored_content_scope scope,
                                    litryn_authored_edit_measurement work,
                                    litryn_authored_text_edit_plan **out_plan,
                                    litryn_authored_edit_disposition *out_disposition,
                                    litryn_authored_edit_capability *out_capability,
                                    litryn_authored_edit_measurement *out_measurement)
{
    /* The name end, and the dot it goes before, which the edit then takes in. */
    static const unsigned char body[] = LITRYN_EDIT_NAME_END ".";
    litryn_authored_plan_edit edit = {.start = from, .delete_length = to - from};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    bool terminate = false;
    bool dot = false;
    litryn_result status = litryn_edit_command_join(r->source, r->syntax, &edit, 1, 0, &terminate,
                                                    &dot, &work, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && terminate)
    {
        edit.insert = body;
        edit.insert_length = sizeof(body) - 2 + dot;
        edit.start -= dot;
        edit.delete_length += dot;
        bool shield = false;
        status = litryn_edit_comment_join(r->source, r->syntax, &edit, 1, 0, &shield, &work,
                                          &capability);
        if (status == LITRYN_OK && shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status =
            terminate
                ? litryn_edit_join_delimiter_check(r->source, &edit, 1, &work, &capability)
                : litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, edit.start, to, edit.start + edit.insert_length, 0, affinity, affinity,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition,
        &capability, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* Moves *at over the spaces and tabs from it towards `limit` (forward, or backward before it). */
static litryn_result seam_run(const litryn_authored_text_edit_request *r, size_t *at, size_t limit,
                              bool forward, litryn_authored_edit_measurement *work)
{
    while (forward ? *at < limit : *at > limit)
    {
        unsigned char byte;
        const litryn_result status =
            litryn_source_copy(r->source, r->expected_revision, forward ? *at : *at - 1, 1, &byte);
        ++work->source_bytes_copied;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        *at = forward ? *at + 1 : *at - 1;
    }
    return LITRYN_OK;
}

/* Backspace at a block paragraph's start, or Delete at its end: the paragraph joins its
 * neighbour across their blank line, or the empty paragraph (`\blankline`) there goes. The
 * caret's side is a Text at its visible edge or an inline object (`r->target`) at its edge
 * there; either side may be an inline object, whose construct's edge is the seam. */
litryn_result litryn_authored_flow_join_plan(litryn_allocator allocator,
                                             const litryn_authored_text_edit_request *r,
                                             litryn_authored_content_scope scope, bool backward,
                                             bool *out_applies,
                                             litryn_authored_text_edit_plan **out_plan,
                                             litryn_authored_edit_disposition *out_disposition,
                                             litryn_authored_edit_capability *out_capability,
                                             litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry)
    {
        return status;
    }
    /* The caret beside an inline object: at the construct's edge towards the separator. */
    bool near_object = false;
    status = litryn_edit_range_anchored_inline(r, r->target, &near_object, &work);
    const size_t caret = r->selection.start;
    if (status != LITRYN_OK || (near_object && caret != (backward ? a.start : a.start + a.length)))
    {
        return status;
    }
    flow_path path;
    size_t unused = 0;
    bool located = false;
    status = flow_locate(r, scope, a.start, a.start, r->target, &path, &unused, &located, &work);
    if (status != LITRYN_OK || !located)
    {
        return status;
    }
    bool found = false, marker = false, far_object = false;
    litryn_authored_handle neighbour;
    size_t separator = 0, edge = 0;
    if (path.count > 1)
    {
        const flow_level *level = &path.level[path.count - 1];
        status = flow_neighbour(r, level->owner, level->index, backward, near_object, &found,
                                &marker, &far_object, &neighbour, &separator, &edge, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (!found)
    {
        if (near_object)
        {
            return LITRYN_OK; /* An object inside an inline scope, or beside no separator. */
        }
        return flow_join_across(allocator, r, scope, &path, backward, a, work, out_applies,
                                out_plan, out_disposition, out_capability, out_measurement);
    }
    if (near_object || far_object)
    {
        /* The caret's side ends at the separator (whitespace between), the far side's edge is
         * `edge`: both go; the caret stays at an object's edge it was at (EDITING "Stops"). */
        bool blank;
        status = backward ? flow_blank(r, separator, caret, &blank, &work)
                          : flow_blank(r, caret, separator, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        *out_applies = true;
        if (marker)
        {
            return litryn_edit_range_flow_plain_plan(
                allocator, r, backward ? edge : caret, backward ? caret : edge,
                backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                work, out_plan, out_disposition, out_capability, out_measurement);
        }
        return flow_seam_plan(allocator, r, backward ? edge : caret, backward ? caret : edge,
                              near_object && backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                      : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              scope, work, out_plan, out_disposition, out_capability,
                              out_measurement);
    }
    if (marker)
    {
        /* The caret at its paragraph's visible edge: the marker and the blank line between go. */
        bool blank;
        status = backward ? flow_blank(r, separator, caret, &blank, &work)
                          : flow_blank(r, caret, separator, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        *out_applies = true;
        return litryn_edit_range_flow_plain_plan(
            allocator, r, backward ? edge : caret, backward ? caret : edge,
            backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work,
            out_plan, out_disposition, out_capability, out_measurement);
    }
    litryn_authored_text_edit_request join = *r;
    join.target = backward ? neighbour : r->target;
    join.selection = (litryn_authored_edit_selection){
        backward ? edge : caret, backward ? caret - edge : edge - caret,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    if (!join.selection.length)
    {
        return LITRYN_OK;
    }
    /* The spaces and tabs written at the seam's edge stay as they are, as Enter left them, the
     * left paragraph's when both have some (EDITING "Joins"): the join takes the rest between. */
    const size_t lo = join.selection.start, hi = lo + join.selection.length;
    size_t from = lo, to = hi;
    status = seam_run(r, &from, hi, true, &work);
    if (status == LITRYN_OK && from == lo)
    {
        status = seam_run(r, &to, lo, false, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    join.selection.start = from;
    join.selection.length = to > from ? to - from : 0;
    return litryn_authored_flow_delete_plan(allocator, &join, backward ? r->target : neighbour,
                                            scope, out_applies, out_plan, out_disposition,
                                            out_capability, out_measurement);
}

/* Backspace or Delete on an empty paragraph's marker in a \block's body: the marker and the
 * blank line towards the neighbouring paragraph go, the caret at that paragraph's edge. */
litryn_result litryn_authored_flow_blank_plan(litryn_allocator allocator,
                                              const litryn_authored_text_edit_request *r,
                                              litryn_authored_content_scope scope, bool backward,
                                              bool *out_applies,
                                              litryn_authored_text_edit_plan **out_plan,
                                              litryn_authored_edit_disposition *out_disposition,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin marker;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &marker);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || marker.source_entry)
    {
        return status;
    }
    litryn_authored_handle owner, neighbour;
    size_t index = 0, separator = 0, edge = 0;
    bool flow = false, found = false, blank = false, object = false;
    status = flow_find(r, scope, r->target, marker.start, &owner, &index, &flow, &work);
    if (status == LITRYN_OK && flow)
    {
        /* An object beside: the marker goes up to its edge, as up to a Text's. */
        status = flow_neighbour(r, owner, index, backward, false, &found, &blank, &object,
                                &neighbour, &separator, &edge, &work);
    }
    if (status != LITRYN_OK || !found || blank)
    {
        return status; /* Beside no paragraph, or another marker: the root planner's. */
    }
    /* The marker and one blank line towards the neighbour, as Enter wrote them. */
    size_t cut = 0;
    status = blank_line_cut(r, backward ? marker.start : marker.start + marker.length, edge,
                            !backward, &cut, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    return backward
               ? litryn_edit_range_flow_plain_plan(allocator, r, cut, marker.start + marker.length,
                                                   LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work,
                                                   out_plan, out_disposition, out_capability,
                                                   out_measurement)
               : litryn_edit_range_flow_plain_plan(
                     allocator, r, marker.start, cut, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work,
                     out_plan, out_disposition, out_capability, out_measurement);
}
