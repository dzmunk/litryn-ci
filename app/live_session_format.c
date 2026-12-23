/* Formatting and paragraph styles applied to a visual selection (EDITING "Formatting"). */
#include "authored_plan.h"
#include "authored_wrapper.h"
#include "command_names.h"
#include "edit_general.h"
#include "editor_range.h"
#include "live_session_internal.h"
#include "source_form.h"
#include <stdlib.h>
#include <string.h>

/* Source selection endpoints do not require a shaped stop. The current admitted
 * Text owners only narrow candidates; scoped acquisition certifies exact source
 * boundaries and the complete intervening structure. */
static litryn_result format_source_targets(litryn_live_session *s,
                                           const litryn_native_presentation *owner,
                                           litryn_authored_edit_selection selection, size_t *first,
                                           size_t *last)
{
    const litryn_forward_targets *targets = &owner->edits;
    size_t hint = 0;
    size_t found[2] = {SIZE_MAX, SIZE_MAX};
    if (!selection.length || selection.start > s->state.source_length ||
        selection.length > s->state.source_length - selection.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = selection.start + selection.length;
    for (size_t i = 0; i < litryn_forward_target_count(targets); ++i)
    {
        const litryn_forward_target t = litryn_forward_target_at(targets, &hint, i);
        if (t.kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        litryn_authored_origin origin;
        litryn_result r = litryn_edit_node_whole(document_authored(s), t.owner, &origin);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (origin.source_entry != 0)
        {
            continue; /* Another file of the book: not in this Source's selection. */
        }
        const bool contains[2] = {selection.start >= origin.start &&
                                  selection.start - origin.start<origin.length, end> origin.start &&
                                  end - origin.start <= origin.length};
        for (size_t side = 0; side < 2; ++side)
        {
            if (contains[side])
            {
                if (found[side] != SIZE_MAX)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                found[side] = i;
            }
        }
    }
    if (found[0] == SIZE_MAX || found[1] == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *first = found[0];
    *last = found[1];
    return LITRYN_OK;
}

/* Whether the selection's mark of `kind` comes, anywhere in [first, last]'s text, from outside
 * what the planner's profile reads (*external): a named style's, a document's or the host's, a
 * `strike` or `underline` property's, or a `\\format`'s or `\\block`'s outside the body; or where
 * a named style takes away a mark a wrapper or property around it sets. *all_on: every selected
 * character shows the mark, as the evaluated text has it. A prose script is the profile's alone:
 * never external. */
/* Ascending source ranges by start. */
static int shown_order(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a, y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* `shown` receives the source ranges, as [start, end) pairs, of the selected text the mark shows
 * on, ascending and merged. */
static litryn_result format_external_style(const litryn_evaluated_snapshot *view,
                                           const litryn_authored_result *authored,
                                           const litryn_forward_targets *targets, size_t first,
                                           size_t last, size_t body_start, size_t body_end,
                                           litryn_authored_wrapper_kind kind, bool *external,
                                           bool *all_on, bool *any_on, litryn_vector *shown)
{
    const size_t start = litryn_forward_target_at(targets, NULL, first).logical_start;
    const litryn_forward_target closing = litryn_forward_target_at(targets, NULL, last);
    const size_t end = closing.logical_start + closing.logical_length;
    litryn_text_cursor at = {0};
    size_t probes = 0;
    const size_t low = litryn_text_item_search(&view->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                               start, SIZE_MAX, &probes);
    size_t previous = SIZE_MAX;
    *external = false;
    *all_on = true;
    *any_on = false;
    litryn_text_cursor mapped = {0};
    if (kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT || kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT)
    {
        *all_on = false;
        return LITRYN_OK;
    }
    /* The property the mark's provenance is recorded on, the contribution of its own wrapper,
     * and whether a `\\format`'s or `\\block`'s property in the body is read as the mark too
     * (font-weight and italic; a `strike` or `underline` property is not). */
    const litryn_typography_property field =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG      ? LITRYN_TYPOGRAPHY_FONT_WEIGHT
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS  ? LITRYN_TYPOGRAPHY_FONT_STYLE
        : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE_LINE
                                                    : LITRYN_TYPOGRAPHY_TEXT_DECORATION;
    const litryn_typography_contribution fixed =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG      ? LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS  ? LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION
        : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION
                                                    : LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION;
    const bool property_mark =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG || kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS;
    const litryn_u32 line = kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE
                                                                      : LITRYN_TYPOGRAPHY_STRIKE;
    for (size_t i = low; i < view->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(view, &at, i);
        if (item.logical_start >= end)
        {
            break;
        }
        for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
        {
            const litryn_text_mapping mapping = litryn_text_mapping_at(&view->records, &mapped, j);
            /* Only the selected text's: a scope beside it is a neighbour. */
            if (!mapping.logical_length || mapping.logical_start >= end ||
                mapping.logical_start + mapping.logical_length <= start)
            {
                continue;
            }
            size_t context = mapping.context;
            if (context >= view->context_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_typography_values *values =
                litryn_evaluated_context(view, context)->values;
            const bool marked = kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                    ? values->weight >= LITRYN_TYPOGRAPHY_BOLD
                                : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                    ? values->style == LITRYN_TYPOGRAPHY_ITALIC
                                    : (values->decoration & line) != 0;
            if (marked && !mapping.origin.source_entry && mapping.origin.length)
            {
                const size_t range[2] = {mapping.origin.start,
                                         mapping.origin.start + mapping.origin.length};
                litryn_result r = litryn_vector_append(shown, range, 1);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
            if (context == previous)
            {
                continue;
            }
            previous = context;
            /* Each walk is its context chain; a chain longer than the contexts is a cycle. Any
             * selection may be walked (DEVELOPMENT "No artificial limits"). */
            size_t visits = 0;
            bool leaf = true, taken = false;
            while (context != SIZE_MAX)
            {
                if (++visits > view->context_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (context >= view->context_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_typography_context *c = litryn_evaluated_context(view, context);
                /* Bold from 700 up, as the planner's profile reads a weight (LANGUAGE §6). */
                const bool on = kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                    ? c->values->weight >= LITRYN_TYPOGRAPHY_BOLD
                                : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                    ? c->values->style == LITRYN_TYPOGRAPHY_ITALIC
                                    : (c->values->decoration & line) != 0;
                const litryn_typography_provenance property = c->properties[field];
                if (leaf)
                {
                    *all_on = *all_on && on;
                    *any_on = *any_on || on;
                    /* A named style taking the mark away inside a wrapper or property that sets
                     * it: the profile would read the mark as on. */
                    taken = !on && property.contribution == LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION;
                }
                else if (on && taken)
                {
                    *external = true;
                }
                leaf = false;
                if (on)
                {
                    /* The wrapper's own mark, or a `\\format`'s or `\\block`'s `font-weight` or
                     * `italic` in the body, which the planner's profile reads as the mark too (ON
                     * is then a no-op and OFF refuses there); a `strike` or `underline` property,
                     * a named style's, a document's or the host's is not. */
                    bool outside =
                        property.owner.domain != LITRYN_FLOW_AUTHORED ||
                        (property.contribution != fixed &&
                         (property.contribution != LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION ||
                          !property_mark)) ||
                        !litryn_authored_handle_is_valid(property.supplier);
                    if (!outside)
                    {
                        litryn_authored_origin origin;
                        litryn_result r =
                            litryn_edit_node_whole(authored, property.supplier, &origin);
                        if (r != LITRYN_OK)
                        {
                            return r;
                        }
                        outside = origin.source_entry || origin.start < body_start ||
                                  origin.start > body_end ||
                                  origin.length > body_end - origin.start;
                    }
                    *external = *external || outside;
                }
                const size_t parent = litryn_typography_parent(c, context);
                if (parent != SIZE_MAX && parent >= context)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                context = parent;
            }
        }
    }
    /* Sorted and merged, as the planner reads them. */
    size_t *ranges = shown->data;
    if (shown->length > 1)
    {
        qsort(ranges, shown->length, 2 * sizeof(size_t), shown_order);
    }
    size_t merged = 0;
    for (size_t i = 0; i < shown->length; ++i)
    {
        if (merged && ranges[2 * i] <= ranges[2 * merged - 1])
        {
            if (ranges[2 * i + 1] > ranges[2 * merged - 1])
            {
                ranges[2 * merged - 1] = ranges[2 * i + 1];
            }
        }
        else
        {
            ranges[2 * merged] = ranges[2 * i];
            ranges[2 * merged + 1] = ranges[2 * i + 1];
            ++merged;
        }
    }
    shown->length = merged;
    return LITRYN_OK;
}

/* The selection a format leaves is the one it was given, the same end moving. */
static litryn_authored_edit_post_selection keep_selection(litryn_live_session *s,
                                                          litryn_authored_edit_post_selection post)
{
    post.backward = post.length && s->before.backward;
    s->post = post;
    return post;
}

/* With `checked`, `*out_refused` when the plan's bytes would not parse (planned_source_parses):
 * nothing commits. `extra`, when it changes anything, is one more edit outside the plan's (a
 * paragraph's style declaration), committed in the same transaction. */
static litryn_result apply_source_plan(litryn_live_session *s, litryn_authored_text_edit_plan *plan,
                                       const litryn_source_edit *extra, bool checked,
                                       const litryn_live_paragraph_fields *fields,
                                       litryn_live_update *out,
                                       litryn_authored_edit_post_selection *out_post,
                                       bool *out_refused)
{
    *out_refused = false;
    const bool more = extra && (extra->delete_length || extra->insert_length);
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    if (count + more > s->policy.edits || count > SIZE_MAX / sizeof(litryn_source_edit) - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&edits, count + more);
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit;
        r = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&edits, &edit, 1);
        }
    }
    litryn_authored_edit_post_selection post;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_text_edit_plan_post_selection(plan, &post);
    }
    if (r == LITRYN_OK && more)
    {
        /* In order among the plan's, overlapping none; a selection after it moves with it. */
        litryn_source_edit *all = edits.data;
        size_t at = 0;
        while (at < edits.length && all[at].start < extra->start)
        {
            ++at;
        }
        if ((at && all[at - 1].start + all[at - 1].delete_length > extra->start) ||
            (at < edits.length && extra->start + extra->delete_length > all[at].start))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            r = litryn_vector_append(&edits, extra, 1);
            all = edits.data;
            memmove(all + at + 1, all + at, (edits.length - 1 - at) * sizeof(*all));
            all[at] = *extra;
            if (r == LITRYN_OK && !at) /* Before the paragraph, and so before its selection. */
            {
                post.start = post.start - extra->delete_length + extra->insert_length;
            }
        }
    }
    bool parses = !checked;
    if (r == LITRYN_OK && checked)
    {
        r = litryn_live_planned_source_parses(s, edits.data, edits.length, &parses);
        *out_refused = r == LITRYN_OK && !parses;
    }
    if (r == LITRYN_OK && parses && fields && fields->admits)
    {
        r = fields->admits(fields->context, edits.data, edits.length, &parses);
        *out_refused = r == LITRYN_OK && !parses;
    }
    if (r == LITRYN_OK && parses)
    {
        r = litryn_live_apply(s, s->state.epoch, s->state.revision, edits.data, edits.length, out);
        if (r == LITRYN_OK)
        {
            post = keep_selection(s, post);
            *out_post = post;
        }
    }
    litryn_vector_destroy(&edits);
    return r;
}

/* A paragraph intention may begin at a caret. Current native stops locate its
 * endpoints; the forwarding authority and source range planner below independently
 * prove the entire editable paragraph. Missing/ambiguous boundaries refuse. */
static litryn_result paragraph_selection(native_selection *proof, size_t index)
{
    if (index >= proof->view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_paragraph p_at = litryn_text_paragraph_get(&proof->view.records, index);
    const litryn_text_paragraph *p = &p_at;
    const litryn_native_edit_capture *capture = &proof->owner->interaction;
    litryn_native_edit_view descriptors;
    litryn_result status = litryn_native_edit_get(capture->geometry, &descriptors);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (descriptors.count > SIZE_MAX / 2 || capture->stop_count != descriptors.count * 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_edit_source_reader sources = {.capture = capture};
    size_t left = SIZE_MAX;
    size_t right = SIZE_MAX;
    size_t left_position = 0;
    size_t right_position = 0;
    size_t left_logical = 0;
    size_t right_logical = 0;
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    /* A paragraph starting or ending with an inline object (a field, say) is selected by its
     * Texts: from its first Text's first stop to its last Text's last (the style or composition
     * change is the whole paragraph's either way). */
    size_t first_text = SIZE_MAX;
    size_t last_text = SIZE_MAX;
    size_t first_text_position = 0;
    size_t last_text_position = 0;
    litryn_native_edit_reader cells = {.index = capture->geometry};
    for (size_t i = 0; i < capture->stop_count; ++i)
    {
        litryn_native_edit_cell value;
        status = litryn_native_edit_read(&cells, i / 2, &value);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_native_edit_cell *cell = &value;
        /* Suppressed wrap spaces and source breaks cover bytes but deliberately
         * have no caret stops. Singleton markers expose just their proved side, a broken
         * formula's pieces its start where it starts. */
        if (!litryn_native_edit_has_stop(cell, i % 2 != 0))
        {
            continue;
        }
        litryn_native_edit_stop stop;
        status = litryn_native_edit_stop_get(capture->geometry, descriptors.identity, i, &stop);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (stop.target >= litryn_forward_target_count(&proof->owner->edits) ||
            litryn_live_selection_paragraph(proof, stop.target) != index)
        {
            continue;
        }
        litryn_native_edit_source source;
        status = litryn_native_edit_source_read(&sources, i, &source);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (litryn_forward_target_at(&proof->owner->edits, NULL, stop.target).kind ==
            LITRYN_FORWARD_TARGET_TEXT)
        {
            if (first_text == SIZE_MAX || source.position < first_text_position)
            {
                first_text = stop.target;
                first_text_position = source.position;
            }
            if (last_text == SIZE_MAX || source.position > last_text_position)
            {
                last_text = stop.target;
                last_text_position = source.position;
            }
        }
        /* The paragraph's first and last stops; they must lie at its logical edges (below). */
        if (left == SIZE_MAX || stop.logical < left_logical ||
            (stop.logical == left_logical && source.position < left_position))
        {
            left = i;
            left_logical = stop.logical;
            left_position = source.position;
            first = stop.target;
        }
        if (right == SIZE_MAX || stop.logical > right_logical ||
            (stop.logical == right_logical && source.position > right_position))
        {
            right = i;
            right_logical = stop.logical;
            right_position = source.position;
            last = stop.target;
        }
    }
    if (left == SIZE_MAX || right == SIZE_MAX || right_position <= left_position ||
        right_logical != p->logical_start + p->logical_length ||
        p->context >= proof->view.context_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its first stop is at its logical start, or after the label its own scope generates there,
     * which takes no caret: a caption's or a numbered heading's, mapped to that scope itself.
     * Other generated text before it (a script's, round forwarded text) leaves the paragraph
     * unproved. */
    if (left_logical != p->logical_start)
    {
        const size_t scope = litryn_evaluated_scope(&proof->view, p->context);
        litryn_text_cursor cursor = {0};
        for (size_t j = p->first_mapping; j < p->first_mapping + p->mapping_count; ++j)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&proof->view.records, &cursor, j);
            if (m.logical_length && m.logical_start < left_logical &&
                (!scope || m.context != scope))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    proof->paragraph_start = left_position;
    proof->paragraph_end = right_position;
    if (first_text != SIZE_MAX && last_text_position > first_text_position)
    {
        left_position = first_text_position;
        right_position = last_text_position;
        first = first_text;
        last = last_text;
    }
    proof->source = (litryn_authored_edit_selection){left_position, right_position - left_position,
                                                     LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                     LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    proof->first_target = first;
    proof->last_target = last;
    proof->logical = p->logical_start;
    proof->logical_length = p->logical_length;
    proof->cross_target = first != last;
    return LITRYN_OK;
}

/* What a change of a paragraph writes by its own scope, or by one it is given (scope_plan_make):
 * the edits of that scope's options or a new one's opening, their bytes in `bytes`; a style's
 * declaration changed with it (`extra`, its bytes in `extra_bytes`); or, `decided`, why nothing is
 * written. */
typedef struct scope_plan
{
    litryn_authored_paragraph_header header;
    litryn_vector bytes;
    litryn_source_edit extra;
    litryn_vector extra_bytes;
    bool decided;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
} scope_plan;

static void scope_plan_decide(scope_plan *plan, litryn_authored_edit_disposition disposition,
                              litryn_authored_edit_capability capability)
{
    plan->decided = true;
    plan->disposition = disposition;
    plan->capability = capability;
}

/* The options of `scope` changed (litryn_options_plan), as the plan's one edit. */
static litryn_result scope_options(litryn_live_session *s, litryn_source_id id,
                                   litryn_authored_handle scope, const char *subject,
                                   const litryn_option_change *changes, size_t count, bool compact,
                                   scope_plan *out)
{
    litryn_source_edit edit = {0};
    const litryn_result r =
        litryn_options_plan(s->allocator, s->source, id, s->state.revision, document_authored(s),
                            scope, subject, changes, count, &out->bytes, &edit, compact);
    out->header.edits[0] = edit;
    out->header.count = edit.delete_length || edit.insert_length;
    return r;
}

/* The bytes written so far as the opening of a new scope. */
static void scope_opening(scope_plan *plan)
{
    plan->header.opening = plan->bytes.data;
    plan->header.opening_length = plan->bytes.length;
}

/* A paragraph's composition change: among its own scope's options, or a new scope round it
 * holding the one field, `\\block(field: value){…}`, or for a bare table cell's paragraph the
 * \\cell holding its text, `\\cell(field: value){…}` (`cell`, LANGUAGE §8: a cell that is
 * exactly one \\cell(…){…} takes options). */
static litryn_result composition_scope_plan(litryn_live_session *s, litryn_source_id id,
                                            litryn_authored_handle scope,
                                            const litryn_live_composition_change *change, bool cell,
                                            scope_plan *out)
{
    char record[640];
    litryn_result r = litryn_vector_reserve(&out->bytes, sizeof(record));
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(scope))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_scope_plan(s->allocator, s->source, id, document_authored(s),
                                          s->state.revision, scope, change->field, change->value,
                                          change->inherit, change->compact, out->bytes.data,
                                          sizeof(record), &plan);
        if (r == LITRYN_OK)
        {
            memcpy(out->header.edits, plan.edits, sizeof(out->header.edits));
            out->header.count = plan.count;
        }
        return r;
    }
    if (r != LITRYN_OK || change->inherit)
    {
        return r;
    }
    /* `(field: value)` becomes the block's own flat option: `\\block(field: value){`, or the
     * cell's. */
    size_t length;
    r = litryn_composition_field_record(change->field, change->value, change->compact, record,
                                        sizeof(record), &length);
    const char *prefix = cell ? "\\cell" : "\\block";
    r = r == LITRYN_OK ? litryn_form_put(&out->bytes, prefix, strlen(prefix)) : r;
    r = r == LITRYN_OK ? litryn_form_put(&out->bytes, record, length) : r;
    r = r == LITRYN_OK ? litryn_form_put(&out->bytes, "{", 1) : r;
    scope_opening(out);
    return r;
}

/* A change of a paragraph's own scope's options: one composition field, or its own fields; or what
 * the paragraph becomes, a heading of level `heading`; or, `extent`, only the bytes it stands in
 * (paragraph_kind). */
typedef struct paragraph_header
{
    const litryn_live_composition_change *composition;
    const litryn_live_paragraph_fields *fields;
    unsigned heading;
    bool extent;
    bool compact; /* A heading's new option spelled `level:2`, else `level: 2`. */
    bool format;  /* `fields`' text property as a \\format round the selected text. */
} paragraph_header;

bool litryn_live_paragraph_field(const char *name, bool cell)
{
    const size_t n = strlen(name);
    const litryn_property_class kind = litryn_property_class_of((const unsigned char *)name, n);
    return (kind == LITRYN_PROPERTY_TEXT || kind == LITRYN_PROPERTY_PARAGRAPH ||
            kind == LITRYN_PROPERTY_COMPOSITION || (kind == LITRYN_PROPERTY_BOX && !cell)) &&
           litryn_option_class_of((const unsigned char *)name, n) == LITRYN_OPTION_OTHER &&
           !(cell && !strcmp(name, "span"));
}

/* The bytes an option's value is written with. */
static litryn_result written_value(const litryn_live_session *s, litryn_authored_origin value,
                                   litryn_vector *out, size_t *at)
{
    *at = out->length;
    litryn_result r = litryn_vector_reserve(out, out->length + value.length);
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(s->source, s->state.revision, value.start, value.length,
                               (unsigned char *)out->data + out->length);
    }
    if (r == LITRYN_OK)
    {
        out->length += value.length;
    }
    return r;
}

/* A paragraph's own fields as changes of its scope, each removed, in *removed and, with
 * `to_style`, as changes of a style, each written as the paragraph writes it, in *styled: with
 * `by_part`, a composition record by its parts, which merge by name. `options` and `parts` hold
 * what the changes name, `values` their bytes. */
static litryn_result own_field_changes(litryn_live_session *s, litryn_source_id id,
                                       litryn_authored_handle scope, bool cell, bool to_style,
                                       bool by_part, litryn_vector *options, litryn_vector *parts,
                                       litryn_vector *values, litryn_vector *removed,
                                       litryn_vector *styled)
{
    litryn_result r = litryn_options_read(s->source, id, document_authored(s), scope, options);
    const litryn_option_written *own = options->data;
    /* Every record's parts first: the changes then point into vectors that no longer grow. */
    for (size_t i = 0; r == LITRYN_OK && by_part && i < options->length; ++i)
    {
        litryn_authored_node_info value;
        r = litryn_authored_result_node(document_authored(s), own[i].value_node, &value);
        if (r == LITRYN_OK && litryn_live_paragraph_field(own[i].name, cell) &&
            value.kind == LITRYN_AUTHORED_RECORD &&
            litryn_property_class_of((const unsigned char *)own[i].name, strlen(own[i].name)) ==
                LITRYN_PROPERTY_COMPOSITION)
        {
            const size_t first = parts->length;
            r = litryn_options_read(s->source, id, document_authored(s), own[i].value_node, parts);
            /* Each part remembers its record by the binding it was written in. */
            litryn_option_written *read = parts->data;
            for (size_t k = first; r == LITRYN_OK && k < parts->length; ++k)
            {
                read[k].binding = own[i].binding;
            }
        }
    }
    const litryn_option_written *part = parts->data;
    size_t *at = NULL;
    const size_t spelled = options->length + parts->length;
    if (r != LITRYN_OK || !spelled)
    {
        return r; /* No option, so no field. */
    }
    r = litryn_allocate(s->allocator, spelled * sizeof(*at), _Alignof(size_t), (void **)&at);
    if (r != LITRYN_OK)
    {
        return r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < options->length; ++i)
    {
        r = written_value(s, own[i].value, values, &at[i]);
    }
    for (size_t k = 0; r == LITRYN_OK && k < parts->length; ++k)
    {
        r = written_value(s, part[k].value, values, &at[options->length + k]);
    }
    const unsigned char *bytes = values->data;
    for (size_t i = 0; r == LITRYN_OK && i < options->length; ++i)
    {
        if (!litryn_live_paragraph_field(own[i].name, cell))
        {
            continue;
        }
        const litryn_option_change gone = {.name = own[i].name};
        r = litryn_vector_append(removed, &gone, 1);
        bool split = false;
        for (size_t k = 0; r == LITRYN_OK && to_style && k < parts->length; ++k)
        {
            if (part[k].binding.start != own[i].binding.start)
            {
                continue;
            }
            split = true;
            const litryn_option_change change = {
                own[i].name, part[k].name, bytes + at[options->length + k], part[k].value.length};
            r = part[k].name[0] ? litryn_vector_append(styled, &change, 1)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && to_style && !split)
        {
            const litryn_option_change change = {own[i].name, NULL, bytes + at[i],
                                                 own[i].value.length};
            r = litryn_vector_append(styled, &change, 1);
        }
    }
    litryn_deallocate(s->allocator, at, spelled * sizeof(*at), _Alignof(size_t));
    return r;
}

/* A new style's declaration holding the paragraph's own fields as it writes them, based on its
 * style: `\style(name, base: style, field: value, …)`, placed by litryn_publishing_style_declare
 * with its bytes in *out. */
static litryn_result new_style_declaration(litryn_live_session *s, litryn_source_id id,
                                           const litryn_live_paragraph_fields *f, const char *base,
                                           const litryn_option_change *fields, size_t count,
                                           litryn_vector *out, litryn_source_edit *edit)
{
    litryn_vector spelled = {0};
    litryn_result r = litryn_vector_init(&spelled, s->allocator, 1, 1);
    const char *sep = f->compact ? "," : ", ";
    const char *colon = f->compact ? ":" : ": ";

    const struct
    {
        const void *bytes;
        size_t length;
    } head[] = {
        {"\\style(", 7},         {f->style, strlen(f->style)},       {sep, *base ? strlen(sep) : 0},
        {"base", *base ? 4 : 0}, {colon, *base ? strlen(colon) : 0}, {base, strlen(base)}};

    for (size_t i = 0; r == LITRYN_OK && i < sizeof(head) / sizeof(*head); ++i)
    {
        r = head[i].length ? litryn_vector_append(&spelled, head[i].bytes, head[i].length) : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(&spelled, sep, strlen(sep));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, fields[i].name, strlen(fields[i].name));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, colon, strlen(colon));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, fields[i].spelling, fields[i].length);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&spelled, ")", 1);
    }
    /* Room for the line endings round it, at most two bytes each. */
    out->length = 0;
    if (r == LITRYN_OK)
    {
        r = spelled.length > SIZE_MAX - 8 ? LITRYN_ERROR_OVERFLOW
                                          : litryn_vector_reserve(out, spelled.length + 8);
    }
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_live_graph_build(s, id, &graph);
    }
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_publishing_style_declare(graph.result, s->source, id, s->state.revision,
                                                  f->style, spelled.data, spelled.length, out->data,
                                                  spelled.length + 8, edit)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_vector_destroy(&spelled);
    return r;
}

/* The paragraph's style declaration with its own fields written into it, merged by name. */
static litryn_result style_update(litryn_live_session *s, litryn_source_id id, const char *named,
                                  const litryn_option_change *fields, size_t count,
                                  litryn_vector *out, litryn_source_edit *edit, bool compact)
{
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_live_graph_build(s, id, &graph);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *style = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !style; ++i)
    {
        style = !strcmp(view.styles[i].id, named) ? &view.styles[i] : NULL;
    }
    /* A library's style is edited in its library, another file's in that file. */
    if (r == LITRYN_OK && (!style || style->library || style->whole.source_entry ||
                           !litryn_authored_handle_is_valid(style->call)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_options_plan(s->allocator, s->source, id, s->state.revision,
                                document_authored(s), style->call, NULL, fields, count, out, edit,
                                compact);
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* The options list of `scope`, a zero length when it has none. */
static litryn_result scope_list(litryn_live_session *s, litryn_authored_handle scope,
                                litryn_authored_origin *list)
{
    *list = (litryn_authored_origin){0};
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(document_authored(s), scope, &n);
    for (size_t i = 0; r == LITRYN_OK && i < n.origin_count && !list->length; ++i)
    {
        litryn_authored_origin o;
        r = litryn_authored_result_origin(document_authored(s), scope, i, &o);
        *list = r == LITRYN_OK && o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? o : *list;
    }
    return r;
}

/* A part of a paragraph's box stroke on its own scope (litryn_publishing_scope_box_edit), as
 * the header's one edit, its bytes in *bytes: *boxed when the scope has an options list to write
 * it in, else false and nothing planned. */
static litryn_result box_scope_edits(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle scope, const char *style,
                                     const litryn_live_paragraph_fields *f, litryn_vector *bytes,
                                     litryn_authored_paragraph_header *header, bool *boxed)
{
    *boxed = false;
    if (!litryn_authored_handle_is_valid(scope))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin list;
    litryn_result r = scope_list(s, scope, &list);
    if (r != LITRYN_OK || !list.length)
    {
        return r;
    }
    /* The list's own spacing is followed; a list with no separator takes the document's. */
    const bool compact = litryn_form_compact(s->source, s->state.revision, list, f->compact);
    /* Empty takes the scope's own part away (litryn_publishing_scope_box_edit). */
    if (f->length > SIZE_MAX / 8 || (f->length && memchr(f->spelling, 0, f->length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The value whole, and the plan's bytes sized to it (DEVELOPMENT "No artificial limits"). */
    litryn_spelling value, planned;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&planned, s->allocator);
    char *room = NULL;
    const size_t capacity = 4 * f->length + 2048;
    r = f->length ? litryn_spelling_append(&value, f->spelling, f->length) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_spelling_extend(&planned, capacity, &room) : r;
    litryn_publishing_report graph = {0};
    r = r == LITRYN_OK ? litryn_live_graph_build(s, id, &graph) : r;
    if (r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_scope_box_edit(
            graph.result, s->source, id, s->state.revision, scope, style && *style ? style : NULL,
            f->box, value.length ? value.bytes : "", room, capacity, &plan, compact);
    }
    /* The plan's edits, in order, as one: what lies between them kept. */
    const size_t start = plan.count ? plan.edits[0].start : 0;
    const size_t end =
        plan.count ? plan.edits[plan.count - 1].start + plan.edits[plan.count - 1].delete_length
                   : 0;
    for (size_t i = 0, at = start; r == LITRYN_OK && i < plan.count; ++i)
    {
        const litryn_source_edit *e = &plan.edits[i];
        const size_t kept = e->start - at;
        r = e->start < at || kept > SIZE_MAX - bytes->length
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_vector_reserve(bytes, bytes->length + kept);
        if (r == LITRYN_OK && kept)
        {
            r = litryn_source_copy(s->source, s->state.revision, at, kept,
                                   (unsigned char *)bytes->data + bytes->length);
            bytes->length += r == LITRYN_OK ? kept : 0;
        }
        if (r == LITRYN_OK && e->insert_length)
        {
            r = litryn_vector_append(bytes, e->insert, e->insert_length);
        }
        at = e->start + e->delete_length;
    }
    if (r == LITRYN_OK)
    {
        header->edits[0] = (litryn_source_edit){.start = start,
                                                .delete_length = end - start,
                                                .insert = bytes->data,
                                                .insert_length = bytes->length};
        header->count = plan.count != 0;
        *boxed = true;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_spelling_destroy(&planned);
    litryn_spelling_destroy(&value);
    return r;
}

/* Whether the command of `scope` takes its style as its subject (`\block(name){…}`), as
 * litryn_command_subject names it; a command whose subject is not `style:` takes the option. */
static litryn_result style_is_subject(litryn_live_session *s, litryn_source_id source_id,
                                      litryn_authored_handle scope, bool *out)
{
    *out = false;
    const litryn_authored_result *authored = document_authored(s);
    litryn_authored_name name;
    size_t segments = 0;
    litryn_authored_origin spelled = {0};
    litryn_result r = litryn_authored_result_name(authored, scope, &name);
    r = r == LITRYN_OK ? litryn_authored_result_name_segment_count(authored, name, &segments) : r;
    r = r == LITRYN_OK && segments == 1
            ? litryn_authored_result_name_segment(authored, name, 0, &spelled)
            : r;
    /* Room for any built-in command's name: every name's length summed, from the one table. */
#define NAME_ROOM(name, subject) +sizeof(name)
    char bytes[1 LITRYN_BUILT_IN_COMMANDS(NAME_ROOM)];
#undef NAME_ROOM
    if (r != LITRYN_OK || segments != 1 || !spelled.length || spelled.length >= sizeof(bytes))
    {
        return r; /* A qualified name, or one longer than every built-in name: none of them. */
    }
    r = litryn_authored_result_copy_origin(authored, &spelled, source_id, s->source, bytes);
    const char *subject = r == LITRYN_OK
                              ? litryn_command_subject((const unsigned char *)bytes, spelled.length)
                              : NULL;
    *out = subject && !strcmp(subject, "style");
    return r;
}

/* A paragraph with no scope takes a new one. The changes here are whole options,
 * including the two paints a box switch sets together. */
static litryn_result paragraph_opening(litryn_vector *bytes, bool cell, const char *style,
                                       const litryn_option_change *changes, size_t count,
                                       bool compact)
{
    const char *prefix = cell ? "\\cell(" : "\\block(";
    litryn_result r = litryn_vector_append(bytes, prefix, strlen(prefix));
    if (r == LITRYN_OK && style)
    {
        r = litryn_vector_append(bytes, style, strlen(style));
    }
    for (size_t i = 0; r == LITRYN_OK && !style && i < count; ++i)
    {
        if (i)
        {
            r = litryn_vector_append(bytes, compact ? "," : ", ", compact ? 1 : 2);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, changes[i].name, strlen(changes[i].name));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, compact ? ":" : ": ", compact ? 1 : 2);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, changes[i].spelling, changes[i].length);
        }
    }
    return r == LITRYN_OK ? litryn_vector_append(bytes, "){", 2) : r;
}

/* From `at`, `step` 1 forward or -1 back but not past `limit`: past the spaces and line endings
 * there, and the line endings among them, counted to two. */
static litryn_result kind_spaces(const litryn_live_session *s, size_t at, int step, size_t limit,
                                 size_t *out, unsigned *endings)
{
    unsigned lf = 0, cr = 0;
    litryn_result r = LITRYN_OK;
    while (at != limit)
    {
        unsigned char byte;
        r = litryn_source_copy(s->source, s->state.revision, step > 0 ? at : at - 1, 1, &byte);
        if (r != LITRYN_OK || (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r'))
        {
            break;
        }
        lf += byte == '\n';
        cr += byte == '\r';
        at = step > 0 ? at + 1 : at - 1;
    }
    *out = at;
    const unsigned most = lf > cr ? lf : cr;
    *endings = most > 2 ? 2 : most;
    return r;
}

/* A paragraph's style `named`: its own scope's, in place of the one that scope names, or a new
 * scope's, `\\block(name){…}`, for a bare cell's paragraph the \\cell holding its text,
 * `\\cell(style: name){…}` (LANGUAGE §6, §8). */
static litryn_result style_scope_plan(litryn_live_session *s, litryn_source_id id,
                                      litryn_authored_handle scope, const char *named, bool cell,
                                      scope_plan *out)
{
    const litryn_option_change style = {
        .name = "style", .spelling = (const unsigned char *)named, .length = strlen(named)};
    if (!litryn_authored_handle_is_valid(scope))
    {
        const litryn_result opened =
            paragraph_opening(&out->bytes, cell, cell ? NULL : named, &style, 1, false);
        scope_opening(out);
        return opened;
    }
    bool subject = false;
    litryn_vector options = {0};
    litryn_authored_origin list = {0};
    litryn_result r = style_is_subject(s, id, scope, &subject);
    r = r == LITRYN_OK ? litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                            _Alignof(litryn_option_written))
                       : r;
    r = r == LITRYN_OK ? litryn_options_read(s->source, id, document_authored(s), scope, &options)
                       : r;
    r = r == LITRYN_OK ? scope_list(s, scope, &list) : r;
    const litryn_option_written *own = options.data;
    bool first = !subject && options.length;
    for (size_t i = 0; r == LITRYN_OK && i < options.length; ++i)
    {
        first = first && strcmp(own[i].name, "style") != 0;
    }
    if (r == LITRYN_OK && !first)
    {
        r = scope_options(s, id, scope, subject ? named : NULL, &style, subject ? 0 : 1, false,
                          out);
    }
    else if (r == LITRYN_OK)
    {
        /* A new one goes first among the options, as litryn_authored_paragraph_style_range_plan
         * writes text's. */
        size_t at;
        unsigned endings;
        r = kind_spaces(s, own[0].binding.start, -1, list.start + 1, &at, &endings);
        const bool compact = litryn_form_compact(s->source, s->state.revision, list, false);
        const litryn_form_place place =
            litryn_form_option(s->source, s->state.revision, list, at, compact);
        const char *pieces[] = {place.before, "style", litryn_form_colon(compact), named,
                                place.after};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(pieces) / sizeof(*pieces); ++i)
        {
            r = litryn_form_put(&out->bytes, pieces[i], strlen(pieces[i]));
        }
        out->header.edits[0] = (litryn_source_edit){
            .start = place.start, .insert = out->bytes.data, .insert_length = out->bytes.length};
        out->header.count = 1;
    }
    litryn_vector_destroy(&options);
    return r;
}

/* A paragraph's own fields changed (litryn_live_paragraph_fields): among its own scope's options,
 * or in a new scope round it, `\block(field: value){…}` (`\cell(…){…}` for a bare cell's); and,
 * moving them, its style's declaration as the plan's `extra`. */
static litryn_result fields_scope_plan(litryn_live_session *s, litryn_source_id source_id,
                                       litryn_authored_handle scope, const char *scope_style,
                                       const litryn_live_paragraph_fields *f, bool cell,
                                       scope_plan *out)
{
    litryn_vector options = {0};
    litryn_vector parts = {0};
    litryn_vector values = {0};
    litryn_vector removed = {0};
    litryn_vector styled = {0};
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    r = r == LITRYN_OK ? litryn_vector_init(&values, s->allocator, 1, 1) : r;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&parts, s->allocator, sizeof(litryn_option_written),
                               _Alignof(litryn_option_written));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&removed, s->allocator, sizeof(litryn_option_change),
                               _Alignof(litryn_option_change));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&styled, s->allocator, sizeof(litryn_option_change),
                               _Alignof(litryn_option_change));
    }
    const bool scoped = litryn_authored_handle_is_valid(scope);
    litryn_authored_construct_info construct = {0};
    if (r == LITRYN_OK && scoped)
    {
        r = litryn_authored_result_construct(document_authored(s), scope, &construct);
    }
    const bool box_switch =
        f->action == LITRYN_LIVE_PARAGRAPH_BOX_ON || f->action == LITRYN_LIVE_PARAGRAPH_BOX_OFF;
    if (r == LITRYN_OK && box_switch)
    {
        /* A cell's own paints belong to the table. */
        const bool on = f->action == LITRYN_LIVE_PARAGRAPH_BOX_ON;
        const litryn_option_change paints[] = {
            {"stroke", NULL, (const unsigned char *)(on ? "black" : "none"), on ? 5u : 4u},
            {"fill", NULL, (const unsigned char *)"none", 4}};
        r = cell || construct.core_form == LITRYN_AUTHORED_CORE_CELL
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_vector_append(&removed, paints, on ? 1 : 2);
    }
    else if (r == LITRYN_OK && scoped && f->action != LITRYN_LIVE_PARAGRAPH_SET &&
             f->action != LITRYN_LIVE_PARAGRAPH_NO_STYLE)
    {
        r = own_field_changes(s, source_id, scope, construct.core_form == LITRYN_AUTHORED_CORE_CELL,
                              f->action != LITRYN_LIVE_PARAGRAPH_CLEAR,
                              f->action == LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE, &options, &parts,
                              &values, &removed, &styled);
    }
    /* A part of the box's stroke: the stroke written on the paragraph's scope, or the one its style
     * writes, changed as a frame's is (box_scope_edits); else, with none written, the new stroke's
     * spelling, `rust` or `(top: rust)`. */
    litryn_spelling fresh;
    litryn_spelling_init(&fresh, s->allocator);
    litryn_option_change set = {.name = f->name, .spelling = f->spelling, .length = f->length};
    bool boxed = false;
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->box)
    {
        r = box_scope_edits(s, source_id, scoped ? scope : litryn_authored_handle_null(),
                            scope_style, f, &out->bytes, &out->header, &boxed);
    }
    /* One side of its inset: a part of the record the scope writes, or a scope round it written
     * with the record of that side. */
    litryn_vector sided = {0};
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->side)
    {
        r = litryn_vector_init(&sided, s->allocator, 1, 1);
        r = r == LITRYN_OK && (f->side > 4 || f->box || strcmp(f->name, "inset") ||
                               (f->length && memchr(f->spelling, 0, f->length)))
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
        r = r == LITRYN_OK ? litryn_spelling_append(&fresh, f->spelling, f->length) : r;
        if (r == LITRYN_OK && scoped)
        {
            r = litryn_options_edge_side(s->source, source_id, s->state.revision,
                                         document_authored(s), scope, "inset", f->side - 1,
                                         f->length ? fresh.bytes : NULL, f->compact, &sided, &set);
        }
        else if (r == LITRYN_OK)
        {
            static const char *const sides[] = {"top", "right", "bottom", "left"};
            const char *const pieces[] = {"(", sides[f->side - 1], f->compact ? ":" : ": "};
            for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
            {
                r = litryn_vector_append(&sided, pieces[i], strlen(pieces[i]));
            }
            r = r == LITRYN_OK && !f->length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
            r = r == LITRYN_OK ? litryn_vector_append(&sided, f->spelling, f->length) : r;
            r = r == LITRYN_OK ? litryn_vector_append(&sided, ")", 1) : r;
            set = (litryn_option_change){
                .name = "inset", .spelling = sided.data, .length = sided.length};
        }
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->box && !boxed)
    {
        static const char *const edges[] = {"top", "right", "bottom", "left"};
        /* A width needs its line painted; `none` hides nothing drawn, and empty takes away
         * nothing written. */
        const bool edge = f->box >= 4 && f->box < 8;
        const char *name = edge ? edges[f->box - 4] : "";
        const size_t named = strlen(name);
        /* `:` or `: ` as the document writes them: the paragraph has no list of its own. */
        const size_t gap = f->compact ? 1 : 2;
        const bool none = f->length == 4 && !memcmp(f->spelling, "none", 4);
        if ((f->box != 1 && !edge) || none || !f->length)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (edge)
        {
            /* `(top: rust)` */
            r = litryn_spelling_add(&fresh, "(");
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, name, named) : r;
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, ": ", gap) : r;
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, f->spelling, f->length) : r;
            r = r == LITRYN_OK ? litryn_spelling_add(&fresh, ")") : r;
        }
        else
        {
            r = litryn_spelling_append(&fresh, f->spelling, f->length);
        }
        set = (litryn_option_change){.name = "stroke",
                                     .spelling = (const unsigned char *)fresh.bytes,
                                     .length = r == LITRYN_OK ? fresh.length : 0};
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET &&
        !litryn_live_paragraph_field(f->name,
                                     construct.core_form == LITRYN_AUTHORED_CORE_CELL || cell))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && !boxed && set.name)
    {
        r = litryn_vector_append(&removed, &set, 1);
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE)
    {
        r = *scope_style ? style_update(s, source_id, scope_style, styled.data, styled.length,
                                        &out->extra_bytes, &out->extra, f->compact)
                         : LITRYN_ERROR_INVALID_ARGUMENT; /* No style of its own to update. */
    }
    else if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE)
    {
        r = new_style_declaration(s, source_id, f, scoped ? scope_style : "", styled.data,
                                  styled.length, &out->extra_bytes, &out->extra);
    }
    /* A \block's style is its subject; a quote's, a heading's, an item's, a caption's or a cell's
     * its own `style:` option (LANGUAGE §6), as litryn_command_subject names each command's
     * subject. Removed, the subject goes (an empty one), and only a scope that takes a style
     * itself has one to remove. */
    const bool unstyled = f->action == LITRYN_LIVE_PARAGRAPH_NO_STYLE;
    const bool restyling = f->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE || unstyled;
    bool styled_subject = !scoped;
    if (r == LITRYN_OK && restyling && scoped && !cell)
    {
        r = style_is_subject(s, source_id, scope, &styled_subject);
    }
    const bool subject = restyling && styled_subject && !cell;
    const litryn_option_change restyled = {.name = "style",
                                           .spelling =
                                               unstyled ? NULL : (const unsigned char *)f->style,
                                           .length = !unstyled && f->style ? strlen(f->style) : 0};
    const bool none = unstyled && (!scoped || !*scope_style); /* No style of its own to remove. */
    if (r == LITRYN_OK && restyling && !subject)
    {
        r = litryn_vector_append(&removed, &restyled, 1);
    }
    if (r == LITRYN_OK && scoped && !boxed && !none)
    {
        r = scope_options(s, source_id, scope, subject ? (unstyled ? "" : f->style) : NULL,
                          removed.data, removed.length, f->compact, out);
    }
    /* No scope of its own: one is written round it holding what is set, or nothing is. */
    if (r == LITRYN_OK && !scoped && !none &&
        (subject || (f->action != LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE && removed.length &&
                     ((const litryn_option_change *)removed.data)[removed.length - 1].spelling)))
    {
        r = paragraph_opening(&out->bytes, cell, subject ? f->style : NULL, removed.data,
                              removed.length, f->compact);
        scope_opening(out);
    }
    if (r == LITRYN_OK && none)
    {
        scope_plan_decide(out, LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                          LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION);
    }
    litryn_vector *owned[] = {&options, &parts, &values, &removed, &styled, &sided};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    litryn_spelling_destroy(&fresh);
    return r;
}

/* One paragraph's part of a selection across paragraphs (format_split), in `owner`'s text: its
 * plan's edits appended to `edits` instead of applied, their inserted bytes copied to `bytes` (the
 * plan and its payload are gone before the edits are made) and each one's offset there in
 * `offsets`, and the selection they leave in `post`, `planned` once they are. */
typedef struct format_collect
{
    const litryn_native_presentation *owner;
    litryn_vector *edits;
    litryn_vector *bytes;
    litryn_vector *offsets;
    litryn_authored_edit_post_selection post;
    bool planned;
    /* A paragraph's part (paragraph_kind): its story's evaluated text and the paragraph's index
     * there; with an `extent` header, the bytes it stands in and its own scope's kind. */
    const native_selection *proof;
    size_t paragraph;
    size_t extent[2];
    bool comment;
    bool apart;  /* A paragraph passed over stands between it and the one before. */
    bool parted; /* It stands in another flow than the one before (kind_flows). */
    litryn_authored_core_form core;
} format_collect;

/* Where a selection's text stands: its story and its first and last Text targets; `only` to find
 * them and plan nothing. */
typedef struct format_reach
{
    const litryn_native_presentation *owner;
    size_t first;
    size_t last;
    litryn_authored_edit_selection selection;
    bool only;
} format_reach;

/* A part's plan collected (format_collect): its edits, in order after those before, and the
 * selection it leaves. */
static litryn_result collect_plan(litryn_authored_text_edit_plan *plan, format_collect *collect)
{
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    litryn_result r = litryn_vector_reserve(collect->edits, collect->edits->length + count);
    r = r == LITRYN_OK ? litryn_vector_reserve(collect->offsets, collect->offsets->length + count)
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit;
        r = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        const size_t at = collect->bytes->length;
        if (r == LITRYN_OK && edit.insert_length)
        {
            r = litryn_vector_append(collect->bytes, edit.insert, edit.insert_length);
        }
        edit.insert = NULL; /* Pointed into the copy once every part is planned. */
        r = r == LITRYN_OK ? litryn_vector_append(collect->edits, &edit, 1) : r;
        r = r == LITRYN_OK ? litryn_vector_append(collect->offsets, &at, 1) : r;
    }
    r = r == LITRYN_OK ? litryn_authored_text_edit_plan_post_selection(plan, &collect->post) : r;
    collect->planned = r == LITRYN_OK;
    return r;
}

/* A paragraph made a heading of `level` (paragraph_kind): a heading's `level:` changed (level 1,
 * the default, removed), or `\\heading{…}` written round a paragraph with no scope of its own; a
 * paragraph whose own scope is of another kind, and a bare cell's, refuse. NOOP where it already
 * is one of that level. */
static litryn_result heading_scope_plan(litryn_live_session *s, litryn_source_id id,
                                        litryn_authored_handle scope, unsigned level, bool compact,
                                        bool cell, scope_plan *out)
{
    const bool scoped = litryn_authored_handle_is_valid(scope);
    litryn_authored_construct_info construct = {0};
    litryn_result r =
        scoped ? litryn_authored_result_construct(document_authored(s), scope, &construct)
               : LITRYN_OK;
    /* A heading changes its level; a paragraph in a \\block takes its heading inside the block,
     * which passes it its properties; an item, a cell or a caption keeps its kind. */
    const bool own = scoped && construct.core_form == LITRYN_AUTHORED_CORE_HEADING;
    const bool inside = scoped && construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
    if (r != LITRYN_OK || cell || (scoped && !own && !inside))
    {
        scope_plan_decide(out, LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                          LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY);
        return r;
    }
    const unsigned char digit = (unsigned char)('0' + level);
    const litryn_option_change change = {
        .name = "level", .spelling = level == 1 ? NULL : &digit, .length = level == 1 ? 0 : 1};
    if (own)
    {
        r = scope_options(s, id, scope, NULL, &change, 1, compact, out);
        if (r == LITRYN_OK && !out->header.count)
        {
            scope_plan_decide(out, LITRYN_AUTHORED_EDIT_NOOP, LITRYN_AUTHORED_EDIT_CAPABLE);
        }
        return r;
    }
    /* `\\heading(level: 2){`, `level:2` when the source is written compact. */
    const char spelled[] = {(char)digit, 0};
    const char *pieces[] = {"\\heading(level", litryn_form_colon(compact), spelled, "){"};
    r = level == 1 ? litryn_form_put(&out->bytes, "\\heading{", 9) : r;
    for (size_t i = 0; r == LITRYN_OK && level > 1 && i < sizeof(pieces) / sizeof(*pieces); ++i)
    {
        r = litryn_form_put(&out->bytes, pieces[i], strlen(pieces[i]));
    }
    scope_opening(out);
    out->header.within = inside;
    return r;
}

/* The change asked of a paragraph by the scope its own changes are written in, null for none:
 * `named` a style, else what `header` asks; `cell`: a bare cell's paragraph, `style` the style
 * its own scope names. Released by scope_plan_release, whatever it returns. */
static litryn_result scope_plan_make(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle scope, const char *style, bool cell,
                                     const char *named, const paragraph_header *header,
                                     scope_plan *out)
{
    *out = (scope_plan){.capability = LITRYN_AUTHORED_EDIT_CAPABLE};
    litryn_result r = litryn_vector_init(&out->bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&out->extra_bytes, s->allocator, 1, 1) : r;
    return r != LITRYN_OK ? r
           : !header      ? style_scope_plan(s, id, scope, named, cell, out)
           : header->heading
               ? heading_scope_plan(s, id, scope, header->heading, header->compact, cell, out)
           : header->composition
               ? composition_scope_plan(s, id, scope, header->composition, cell, out)
               : fields_scope_plan(s, id, scope, style, header->fields, cell, out);
}

static void scope_plan_release(scope_plan *plan)
{
    litryn_vector_destroy(&plan->extra_bytes);
    litryn_vector_destroy(&plan->bytes);
}

/* The bytes a paragraph stands in and its own scope's kind (paragraph_kind), in `collect`: a bare
 * cell's paragraph is a cell's. */
static litryn_result paragraph_extent(litryn_live_session *s,
                                      const litryn_authored_format_range *range,
                                      litryn_authored_handle scope, bool cell,
                                      format_collect *collect)
{
    collect->core = cell ? LITRYN_AUTHORED_CORE_CELL : LITRYN_AUTHORED_CORE_NONE;
    litryn_result r = LITRYN_OK;
    if (!cell && litryn_authored_handle_is_valid(scope))
    {
        litryn_authored_construct_info construct;
        r = litryn_authored_result_construct(document_authored(s), scope, &construct);
        collect->core = r == LITRYN_OK ? construct.core_form : collect->core;
    }
    return r == LITRYN_OK ? litryn_authored_paragraph_extent(range, &collect->extent[0],
                                                             &collect->extent[1], &collect->comment)
                          : r;
}

/* A text property set on the selected text: `\\format(name: value){…}`, `name:value` when the
 * source is written compact. */
static litryn_result options_format_plan(litryn_live_session *s,
                                         const litryn_authored_format_range *range,
                                         const litryn_live_paragraph_fields *fields,
                                         litryn_authored_text_edit_plan **out,
                                         litryn_authored_edit_disposition *disposition,
                                         litryn_authored_edit_capability *capability,
                                         litryn_authored_edit_measurement *work)
{
    litryn_spelling options;
    litryn_spelling_init(&options, s->allocator);
    litryn_result r = litryn_spelling_add(&options, fields->name);
    r = r == LITRYN_OK ? litryn_spelling_add(&options, fields->compact ? ":" : ": ") : r;
    r = r == LITRYN_OK ? litryn_spelling_append(&options, fields->spelling, fields->length) : r;
    r = r == LITRYN_OK ? litryn_authored_options_format_range_plan(
                             s->allocator, range, (const unsigned char *)options.bytes,
                             options.length, out, disposition, capability, work)
                       : r;
    litryn_spelling_destroy(&options);
    return r;
}

/* The \\verbatim whose whole text a selection from `first` to `last` takes, in *out; null where it
 * takes a part of one, or other text. */
static litryn_result whole_listing(litryn_live_session *s, const litryn_native_presentation *owner,
                                   const litryn_evaluated_snapshot *view, size_t first, size_t last,
                                   litryn_authored_edit_selection selection,
                                   litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    native_selection proof = {.owner = owner, .view = *view};
    const size_t index = litryn_live_selection_paragraph(&proof, first);
    if (index == SIZE_MAX || litryn_live_selection_paragraph(&proof, last) != index)
    {
        return LITRYN_OK;
    }
    const size_t scope =
        litryn_evaluated_scope(view, litryn_text_paragraph_get(&view->records, index).context);
    const litryn_typography_context *own = scope ? litryn_evaluated_context(view, scope) : NULL;
    if (!own || own->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_is_valid(own->owner))
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    litryn_authored_node_info node;
    litryn_result r = litryn_authored_result_node(document_authored(s), own->owner, &node);
    if (r != LITRYN_OK || node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return r;
    }
    r = litryn_authored_result_construct(document_authored(s), own->owner, &construct);
    if (r != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_LISTING)
    {
        return r;
    }
    r = paragraph_selection(&proof, index);
    if (r == LITRYN_OK && selection.start <= proof.source.start &&
        selection.start + selection.length >= proof.source.start + proof.source.length)
    {
        *out = own->owner;
    }
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* A format of a \\verbatim's whole text, among its own options: a mark by its property (taken off
 * by taking the option away, or by its other value where a style sets it), a text style as its
 * `style:`, a text property as itself. `shown`: the mark shows on all of its text, on any. */
static litryn_result listing_format_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    litryn_authored_wrapper_kind kind, bool on, const bool shown[2], const char *named,
    const litryn_live_paragraph_fields *fields, litryn_authored_text_edit_plan **out,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work, bool compact)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_option_change change = {.name = "style",
                                   .spelling = (const unsigned char *)named,
                                   .length = named ? strlen(named) : 0};
    litryn_vector options = {0};
    litryn_vector bytes = {0};
    litryn_result r = LITRYN_OK;
    if (fields)
    {
        change = (litryn_option_change){
            .name = fields->name, .spelling = fields->spelling, .length = fields->length};
    }
    else if (!named)
    {
        const char *values[2];
        if (!litryn_authored_wrapper_property(kind, &change.name, &values[1], &values[0]))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            return LITRYN_OK;
        }
        if (on ? shown[0] : !shown[1])
        {
            *disposition = LITRYN_AUTHORED_EDIT_NOOP;
            return LITRYN_OK;
        }
        change.spelling = (const unsigned char *)values[on];
        change.length = strlen(values[on]);
        r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                               _Alignof(litryn_option_written));
        r = r == LITRYN_OK
                ? litryn_options_read(s->source, source_id, document_authored(s), scope, &options)
                : r;
        const litryn_option_written *own = options.data;
        for (size_t i = 0; r == LITRYN_OK && !on && i < options.length; ++i)
        {
            if (!strcmp(own[i].name, change.name))
            {
                change.spelling = NULL;
                change.length = 0;
            }
        }
    }
    litryn_authored_paragraph_header header = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_options_plan(s->allocator, s->source, source_id, s->state.revision,
                                             document_authored(s), scope, NULL, &change, 1, &bytes,
                                             &header.edits[0], compact)
                       : r;
    header.count = header.edits[0].delete_length || header.edits[0].insert_length;
    if (r == LITRYN_OK && !header.count)
    {
        *disposition = LITRYN_AUTHORED_EDIT_NOOP;
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                        disposition, capability, work);
    }
    litryn_vector_destroy(&options);
    litryn_vector_destroy(&bytes);
    return r;
}

/* Whether a paragraph command changes a \\verbatim: its style and its text properties are its own
 * options (LANGUAGE "\\verb, \\verbatim"), and a list or a quote is written round it; it is no
 * heading, and its place in the column is its style's. */
static bool listing_takes(const paragraph_header *header)
{
    const litryn_live_paragraph_fields *f = header ? header->fields : NULL;
    return !header || header->extent ||
           (f && f->action != LITRYN_LIVE_PARAGRAPH_BOX_ON &&
            f->action != LITRYN_LIVE_PARAGRAPH_BOX_OFF &&
            (f->action != LITRYN_LIVE_PARAGRAPH_SET ||
             (!f->box && !f->side &&
              litryn_property_class_of((const unsigned char *)f->name, strlen(f->name)) ==
                  LITRYN_PROPERTY_TEXT)));
}

/* The scope one paragraph's changes are written in: `call`, the command whose body is its own, and
 * the `style` that one names, null and "" for none; else `around`, the style of the scope it
 * stands in with others. `bare_cell`: a bare table cell's, whose scope is a new \\cell; `crowded`:
 * another paragraph shares that cell, which takes no scope then. */
typedef struct own_scope
{
    litryn_authored_handle call;
    const char *style, *around;
    bool bare_cell, crowded;
} own_scope;

/* The built-in construct a node is, if one. */
static litryn_result kind_core(const litryn_live_session *s, litryn_authored_handle node,
                               litryn_authored_core_form *core)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info construct = {0};
    litryn_result r = litryn_authored_result_node(document_authored(s), node, &info);
    if (r == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        r = litryn_authored_result_construct(document_authored(s), node, &construct);
    }
    *core = construct.core_form;
    return r;
}

static litryn_result own_scope_get(litryn_live_session *s, const litryn_evaluated_snapshot *view,
                                   size_t index, own_scope *out)
{
    *out = (own_scope){.call = litryn_authored_handle_null(), .style = "", .around = ""};
    const litryn_text_paragraph own = litryn_text_paragraph_get(&view->records, index);
    const litryn_typography_context *const c = litryn_evaluated_context(view, own.context);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned ordinal = c->table_ordinal;
    size_t scope = litryn_typography_scope(c, own.context);
    litryn_result r = litryn_live_written_scope(s, view, &scope);
    if (r != LITRYN_OK || !scope)
    {
        return r;
    }
    const litryn_typography_context *const written = litryn_evaluated_context(view, scope);
    if (!written || litryn_typography_scope(written, scope) != scope ||
        written->identity.domain != LITRYN_FLOW_AUTHORED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A scope holding other paragraphs too (a text's starting \\block(style), say) is
     * not this paragraph's own. A change inserts a new scope round this paragraph
     * inside that body, as where there is none, and the siblings keep theirs; the
     * scope's own style is a no-op, as an equal reference is. A list item's generated
     * marker, which hangs in its first paragraph's indent and places nothing of its
     * own, is no other paragraph. A bare cell's paragraph stands in its row's scope
     * (LANGUAGE §8: the row's text between `|`s): its own scope is the \\cell written
     * round it, so only a paragraph of the same cell shares it, and it refuses then. */
    if (written->table_kind == 2)
    {
        litryn_authored_construct_info construct;
        r = litryn_authored_result_construct(document_authored(s), written->owner, &construct);
        if (r != LITRYN_OK)
        {
            return r;
        }
        out->bare_cell = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
    }
    bool shared = false;
    litryn_text_cursor placed = {0};
    litryn_typography_cursor contexts = {0};
    for (size_t i = 0; i < view->paragraph_count && !shared; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_at(&view->records, &placed, i);
        const litryn_typography_context *const other =
            litryn_typography_context_in(view->contexts, &contexts, p.context);
        if (!other)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        shared = i != index && !p.record->list_marker &&
                 litryn_typography_scope(other, p.context) == scope &&
                 (!out->bare_cell || other->table_ordinal == ordinal);
    }
    out->crowded = out->bare_cell && shared;
    litryn_authored_core_form core;
    r = kind_core(s, written->owner, &core);
    /* A note's options are the note's: its paragraphs take theirs in its body. */
    if (r != LITRYN_OK || shared || litryn_authored_core_note(core))
    {
        out->around = written->paragraph_style;
        return r;
    }
    /* This copied handle locates the scope; it grants no permission. The source planner must prove
     * the entire wrapper lies within the original native forwarding/story authority. */
    out->call = written->owner;
    out->style = written->paragraph_style;
    return litryn_authored_handle_is_valid(out->call) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A scope round the call in whose body, `content`, the text is written is not one of that body's:
 * the change is written inside the body, where the text's authority reaches. */
static litryn_result own_scope_within(const litryn_live_session *s, litryn_authored_handle content,
                                      own_scope *scope)
{
    if (!litryn_authored_handle_is_valid(scope->call))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin own, body;
    litryn_result r = litryn_edit_node_whole(document_authored(s), scope->call, &own);
    r = r == LITRYN_OK ? litryn_edit_node_whole(document_authored(s), content, &body) : r;
    if (r == LITRYN_OK && !own.source_entry && !body.source_entry && own.start < body.start)
    {
        *scope =
            (own_scope){.call = litryn_authored_handle_null(), .style = "", .around = scope->style};
    }
    return r;
}

/* Whether a change draws a paragraph's box: one of its options written, or its box turned on. */
static bool draws_box(const paragraph_header *header)
{
    const litryn_live_paragraph_fields *const f = header ? header->fields : NULL;
    return f && (f->action == LITRYN_LIVE_PARAGRAPH_BOX_ON ||
                 (f->action == LITRYN_LIVE_PARAGRAPH_SET && f->length &&
                  litryn_property_class_of((const unsigned char *)f->name, strlen(f->name)) ==
                      LITRYN_PROPERTY_BOX));
}

/* Whether `scope` draws a box already: one of its own options is a box's. */
static litryn_result scope_boxed(litryn_live_session *s, litryn_source_id id,
                                 litryn_authored_handle scope, bool *boxed)
{
    litryn_vector options;
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    r = r == LITRYN_OK ? litryn_options_read(s->source, id, document_authored(s), scope, &options)
                       : r;
    const litryn_option_written *const own = options.data;
    *boxed = false;
    for (size_t i = 0; r == LITRYN_OK && i < options.length; ++i)
    {
        *boxed = *boxed || litryn_property_class_of((const unsigned char *)own[i].name,
                                                    strlen(own[i].name)) == LITRYN_PROPERTY_BOX;
    }
    litryn_vector_destroy(&options);
    return r;
}

/* The problem a box on paragraph `index`, written in its scope `own` or a new one, would be: a
 * footnote takes none, and one inside another box is not drawn (LANGUAGE "Where blocks stand");
 * zero where it is drawn, as a cell's always is. */
static litryn_result box_problem(const litryn_live_session *s,
                                 const litryn_evaluated_snapshot *view, size_t index,
                                 const own_scope *own, unsigned *problem)
{
    const bool scoped = litryn_authored_handle_is_valid(own->call);
    litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
    const litryn_result r = scoped ? kind_core(s, own->call, &core) : LITRYN_OK;
    size_t at = litryn_text_paragraph_get(&view->records, index).context;
    *problem = 0;
    if (r != LITRYN_OK || own->bare_cell || core == LITRYN_AUTHORED_CORE_CELL)
    {
        return r;
    }
    /* The context that scope stands in: the paragraph's own for a new one. */
    const litryn_typography_context *c = litryn_evaluated_context(view, at);
    for (bool within = !scoped; c && at && !within; c = litryn_evaluated_context(view, at))
    {
        within = litryn_authored_handle_equal(c->owner, own->call);
        at = litryn_typography_parent(c, at);
    }
    const bool boxed = c && c->paragraph_defaults->box != 0;
    while (c && at && c->semantic != LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
    {
        at = litryn_typography_parent(c, at);
        c = litryn_evaluated_context(view, at);
    }
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *problem = at      ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_NOTE_BOX
               : boxed ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MISPLACED
                       : 0;
    return LITRYN_OK;
}

/* Whether the current source's graph has the style `named` for text: LITRYN_OK, else why not. */
static litryn_result style_named(litryn_live_session *s, litryn_source_id id, const char *named)
{
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_live_graph_build(s, id, &graph);
    if (r == LITRYN_OK)
    {
        size_t style;
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_publishing_named_style(graph.result, s->source, id, document_authored(s),
                                                named, &style, NULL)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

static litryn_result format_planned(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_authored_wrapper_kind kind, bool apply,
                                    litryn_authored_edit_wrapper_state state, const char *named,
                                    bool paragraph, const paragraph_header *header,
                                    format_collect *collect, format_reach *reach,
                                    litryn_live_format_info *out_info,
                                    litryn_live_update *out_update,
                                    litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post || !s->policy.editable || !s->policy.native ||
        !s->state.derived ||
        (paragraph && ((!named && !header) || !(selected.visual || (collect && collect->proof)))) ||
        kind > LITRYN_AUTHORED_WRAPPER_UNDERLINE || kind < LITRYN_AUTHORED_WRAPPER_STRONG ||
        state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF || state > LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = association(s, selected.target.epoch, selected.target.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!s->good.info.publication || s->good.info.revision != s->state.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    litryn_authored_edit_selection selection = selected.source;
    litryn_authored_edit_selection retained = selection;
    const litryn_native_presentation *owner = &s->good.native;
    own_scope own = {.call = litryn_authored_handle_null(), .style = "", .around = ""};
    size_t paragraph_start = 0, paragraph_end = 0;               /* A selected paragraph's bytes. */
    litryn_authored_handle flow = litryn_authored_handle_null(); /* The node it is written in. */
    size_t first = 0;
    size_t last = 0;
    /* A paragraph of a selection across paragraphs (paragraph_kind) is given with its story. */
    const bool given = collect && collect->proof;
    if (selected.visual || given)
    {
        native_selection proof;
        if (given)
        {
            proof = *collect->proof;
        }
        else
        {
            r = litryn_live_selection_get(s, selected.target, &proof);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        owner = proof.owner;
        selection = proof.source;
        retained = selection;
        first = proof.first_target;
        last = proof.last_target;
        if (paragraph)
        {
            const size_t index =
                given ? collect->paragraph : litryn_live_selection_paragraph(&proof, first);
            if (index == SIZE_MAX ||
                (!given && litryn_live_selection_paragraph(&proof, last) != index))
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
                return LITRYN_OK;
            }
            r = paragraph_selection(&proof, index);
            if (r != LITRYN_OK)
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
                return r;
            }
            selection = proof.source;
            retained = given ? selection : retained;
            first = proof.first_target;
            last = proof.last_target;
            paragraph_start = proof.paragraph_start;
            paragraph_end = proof.paragraph_end;
            flow = litryn_text_paragraph_get(&proof.view.records, index).owner;
            r = own_scope_get(s, &proof.view, index, &own);
            r = r == LITRYN_OK && draws_box(header)
                    ? box_problem(s, &proof.view, index, &own, &info.problem)
                    : r;
            if (r == LITRYN_OK && (own.crowded || info.problem))
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
            }
            if (r != LITRYN_OK || own.crowded || info.problem)
            {
                return r;
            }
        }
    }
    else if (collect)
    {
        owner = collect->owner;
        r = format_source_targets(s, owner, selection, &first, &last);
    }
    else
    {
        const litryn_native_scene *scene = snapshot_scene(&s->good);
        if (!scene)
        {
            r = format_source_targets(s, owner, selection, &first, &last);
        }
        else
        {
            litryn_native_scene_view current;
            r = litryn_native_scene_get(scene, &current);
            size_t matches = 0;
            for (size_t i = 0; r == LITRYN_OK && i < current.story_count; ++i)
            {
                const litryn_native_presentation *child;
                /* A story elsewhere holds no target, and a retained one need not become current. */
                if (litryn_native_publication_story_retained(s->good.complete, i) &&
                    !litryn_native_publication_story_holds(s->good.complete, i, selection.start))
                {
                    continue;
                }
                r = litryn_live_story_current(s, i);
                if (r == LITRYN_OK)
                {
                    r = litryn_native_scene_child(scene, i, &child);
                }
                if (r != LITRYN_OK)
                {
                    break;
                }
                size_t a;
                size_t b;
                const litryn_result found = format_source_targets(s, child, selection, &a, &b);
                if (found == LITRYN_OK)
                {
                    ++matches;
                    owner = child;
                    first = a;
                    last = b;
                }
                else if (found != LITRYN_ERROR_INVALID_ARGUMENT)
                {
                    r = found;
                }
            }
            if (r == LITRYN_OK && matches != 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (r == LITRYN_OK && reach)
    {
        *reach = (format_reach){owner, first, last, selection, reach->only};
        if (reach->only)
        {
            return LITRYN_OK;
        }
    }
    if (r != LITRYN_OK || !selection.length)
    {
        if (r != LITRYN_OK && r != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            return r;
        }
        *out_info = info;
        *out_update = update;
        *out_post = post;
        return LITRYN_OK;
    }
    selection.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    const litryn_forward_targets *targets = &owner->edits;
    litryn_forward_range_authority authority;
    r = litryn_forward_range_authority_get(targets, litryn_render_frame_semantics(owner->frame),
                                           s->source, document_authored(s), first, last,
                                           &authority);
    r = r == LITRYN_OK && paragraph ? own_scope_within(s, authority.content, &own) : r;
    r = r == LITRYN_OK && named ? style_named(s, targets->identity.source_id, named) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The style of a scope round the paragraph, not its own: planned, then a no-op. */
    const bool same_style = paragraph && named && !strcmp(own.around, named);
    const litryn_authored_text_edit_request request = {.source = s->source,
                                                       .syntax = s->syntax,
                                                       .result = document_authored(s),
                                                       .source_id = targets->identity.source_id,
                                                       .expected_revision = s->state.revision,
                                                       .expected_length = s->state.source_length,
                                                       .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                                       .target = authority.text[0],
                                                       .selection = selection};
    /* An artwork's use the publication realized as one object of its line is formatted around
     * as an inline group is. */
    litryn_evaluated_snapshot near_view;
    r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &near_view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_forward_nearby near = {.targets = targets, .at = first, .view = &near_view};
    /* A \\verbatim taken whole, whose own options hold what other text has written round it. */
    litryn_authored_handle listing;
    r = whole_listing(s, owner, &near_view, first, last, selection, &listing);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool listed = litryn_authored_handle_is_valid(listing);
    /* Wrappers and named formats are written in a cell's, an item's or a caption's own text, a
     * container looked through to its own Paragraph, as a paragraph's new scope is where that
     * container holds other paragraphs too. The one paragraph of such an element is reached by its
     * own scope (paragraph_scope_range_create), never by looking through what holds it. */
    const litryn_authored_content_scope scope = {
        .content = authority.content,
        .records = SIZE_MAX,
        .bytes = SIZE_MAX,
        .containers = !listed && !litryn_authored_handle_is_valid(own.call),
        .realized = litryn_forward_realized(&near)};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plans[2] = {NULL, NULL};
    /* Its `extra`: a paragraph's style declaration changed with its own fields, in the same
     * transaction. */
    scope_plan change = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t body_start = 0;
    size_t body_end = 0;
    /* Where a windowed paragraph style or composition change may write: the paragraph's own
     * bytes, or its own scope's. */
    bool windowed_paragraph = false;
    size_t own_start = paragraph_end ? paragraph_start : selection.start;
    size_t own_end = paragraph_end ? paragraph_end : selection.start + selection.length;
    /* A mark from outside the profile on the selection: both directions write a `\\format`
     * override where the mark differs, from what the evaluated text shows (`shown`). */
    bool override = false, override_off = false, all_on = false, any_on = false;
    litryn_vector shown = {0};
    r = litryn_edit_content_interior(&request, scope, &body_start, &body_end, &work, &capability);
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        r = paragraph || listed
                ? litryn_authored_paragraph_style_range_create(
                      s->allocator, &request, authority.text[1], scope, listed ? listing : own.call,
                      &range, &capability, &work)
                : litryn_authored_content_format_range_create(
                      s->allocator, &request, authority.text[1], scope, &range, &capability, &work);
        if (r == LITRYN_OK && (scope.containers || paragraph) &&
            capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
        {
            /* A caption's text stands in its figure's Paragraph beside the picture, which a whole
             * projection refuses: a window at the selection reads the caption as the text's scope
             * and leaves the picture out, as a deletion's does (authored_profile.c
             * read_profile_shape). A paragraph holding an inline object (LANGUAGE §5) is
             * refused likewise, and a window reads the object as one atom of its flow: a
             * paragraph style or composition change planned so writes only the paragraph's own
             * bytes or its own scope's (below), never round the table or list a cell's or an
             * item's paragraph stands in. Taken only after the whole projection refused. */
            windowed_paragraph = paragraph;
            if (paragraph && litryn_authored_handle_is_valid(own.call))
            {
                litryn_authored_origin whole;
                r = litryn_edit_node_whole(document_authored(s), own.call, &whole);
                if (r == LITRYN_OK && (whole.source_entry || whole.start > own_start ||
                                       whole.length < own_end - whole.start))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                own_start = whole.start;
                own_end = whole.start + whole.length;
            }
            else if (paragraph && litryn_authored_handle_is_valid(flow))
            {
                /* The objects anchored free after its text are written in it. */
                r = litryn_authored_free_run(&request, flow, body_end, &own_end, &work);
            }
            litryn_authored_content_scope windowed = scope;
            windowed.windowed = true;
            windowed.pieces = true;
            windowed.window_start = selection.start;
            /* A paragraph's window is a caret at its start: it selects the paragraph as the whole
             * one would, and a note's mark or a \ref inside it stays beside the window, an atom,
             * where a window over it would plan in its body. */
            windowed.window_end = paragraph ? selection.start : selection.start + selection.length;
            litryn_authored_edit_measurement again = {0};
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            if (r == LITRYN_OK)
            {
                r = paragraph
                        ? litryn_authored_paragraph_style_range_create(
                              s->allocator, &request, authority.text[1], windowed, own.call, &range,
                              &capability, &again)
                        : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                      authority.text[1], windowed,
                                                                      &range, &capability, &again);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_edit_include_edit_measurement(&work, again);
            }
        }
    }
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_editor_range_measurement unicode;
        r = litryn_editor_range_certify(
            s->source, s->state.revision, document_authored(s), authority.text[0], range,
            litryn_authored_format_range_count(range) > 1, LITRYN_EDITOR_RANGE_CERTIFY, NULL, 0,
            &capability, &unicode);
    }
    if (!named && !header && r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_evaluated_snapshot view;
        bool external = false;
        r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
        r = r == LITRYN_OK
                ? litryn_vector_init(&shown, s->allocator, 2 * sizeof(size_t), _Alignof(size_t))
                : r;
        if (r == LITRYN_OK)
        {
            r = format_external_style(&view, document_authored(s), targets, first, last, body_start,
                                      body_end, kind, &external, &all_on, &any_on, &shown);
        }
        /* A mark from outside the profile (a named style's, a `strike` property's, a named style
         * taking a wrapper's away): the wrappers alone cannot set or clear it, so each direction
         * writes the property itself where the shown mark differs (EDITING "Formatting"). */
        override = r == LITRYN_OK && external;
    }
    if (listed && paragraph && !listing_takes(header))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
    }
    info.reason = capability;
    litryn_authored_edit_disposition dispositions[2] = {LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                                                        LITRYN_AUTHORED_EDIT_UNSUPPORTED};
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        for (unsigned i = (named || header) ? 1 : 0; r == LITRYN_OK && i < 2; ++i)
        {
            if (header && header->extent)
            {
                r = paragraph_extent(s, range, own.call, own.bare_cell, collect);
                dispositions[i] = r == LITRYN_OK && collect->core != LITRYN_AUTHORED_CORE_CELL
                                      ? LITRYN_AUTHORED_EDIT_NOOP
                                      : LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            }
            else if (listed && !paragraph)
            {
                r = listing_format_plan(s, range, targets->identity.source_id, kind, i != 0,
                                        (const bool[]){all_on, any_on}, named,
                                        header ? header->fields : NULL, &plans[i], &dispositions[i],
                                        &capability, &work,
                                        header && header->fields && header->fields->compact);
            }
            else if (header && header->format)
            {
                r = options_format_plan(s, range, header->fields, &plans[i], &dispositions[i],
                                        &capability, &work);
            }
            else if (header || (paragraph && own.bare_cell))
            {
                r = scope_plan_make(s, targets->identity.source_id,
                                    litryn_authored_paragraph_scope(range), own.style,
                                    own.bare_cell, named, header, &change);
                if (r == LITRYN_OK && change.decided)
                {
                    dispositions[i] = change.disposition;
                    capability = change.capability;
                }
                else if (r == LITRYN_OK)
                {
                    r = litryn_authored_paragraph_header_range_plan(
                        s->allocator, range, &change.header, &plans[i], &dispositions[i],
                        &capability, &work);
                }
            }
            else if (paragraph)
            {
                r = litryn_authored_paragraph_style_range_plan(
                    s->allocator, range, (const unsigned char *)named, strlen(named), &plans[i],
                    &dispositions[i], &capability, &work);
            }
            else if (named)
            {
                r = litryn_authored_named_style_range_plan(
                    s->allocator, range, (const unsigned char *)named, strlen(named), &plans[i],
                    &dispositions[i], &capability, &work);
            }
            else if (override && (i ? all_on : !any_on))
            {
                dispositions[i] = LITRYN_AUTHORED_EDIT_NOOP;
            }
            else
            {
                if (!override)
                {
                    r = litryn_authored_format_range_plan(
                        s->allocator, range, kind, (litryn_authored_edit_wrapper_state)i, &plans[i],
                        &dispositions[i], &capability, &work);
                }
                /* OFF where a `\\format`'s or `\\block`'s own property sets the mark, which no
                 * wrapper's removal clears: written over as a mark from outside is. */
                if (r == LITRYN_OK && !i && !override &&
                    capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
                {
                    litryn_authored_text_edit_plan_destroy(plans[0]);
                    plans[0] = NULL;
                    capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                    override_off = true;
                }
                if (r == LITRYN_OK && (override || override_off))
                {
                    const litryn_authored_format_shown marks = {
                        .ranges = shown.data, .count = shown.length, .on = i != 0};
                    r = litryn_authored_format_override_range_plan(
                        s->allocator, range, kind, &marks, &plans[i], &dispositions[i], &capability,
                        &work);
                    override_off = false;
                }
            }
            if (r == LITRYN_OK && plans[i])
            {
                size_t start;
                size_t length;
                r = litryn_authored_text_edit_plan_footprint(plans[i], &start, &length);
                if (r == LITRYN_OK &&
                    (start < body_start || start > body_end || length > body_end - start ||
                     (windowed_paragraph &&
                      (start < own_start || start > own_end || length > own_end - start))))
                {
                    dispositions[i] = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                }
            }
            if (same_style && dispositions[i] != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            {
                dispositions[i] = LITRYN_AUTHORED_EDIT_NOOP;
            }
            if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                info.reason = capability;
            }
        }
        info.set_off = dispositions[0] != LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        info.set_on = dispositions[1] != LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        info.state = dispositions[1] == LITRYN_AUTHORED_EDIT_NOOP   ? LITRYN_LIVE_FORMAT_ON
                     : dispositions[0] == LITRYN_AUTHORED_EDIT_NOOP ? LITRYN_LIVE_FORMAT_OFF
                     /* A property's \\format, planned only to be written, is not there yet. */
                     : header && header->format && info.set_on ? LITRYN_LIVE_FORMAT_OFF
                     : info.set_off && info.set_on             ? LITRYN_LIVE_FORMAT_MIXED
                                                               : LITRYN_LIVE_FORMAT_UNKNOWN;
        if (r == LITRYN_OK && apply && dispositions[state] != LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
            dispositions[state] != LITRYN_AUTHORED_EDIT_NOOP)
        {
            litryn_authored_edit_post_selection restored;
            if (paragraph)
            {
                /* The caret or selection kept, within the paragraph's bytes (an object at its
                 * edge included), at its place relative to the planned selection's start. */
                const size_t from = paragraph_end ? paragraph_start : selection.start;
                const size_t to =
                    paragraph_end ? paragraph_end : selection.start + selection.length;
                r = litryn_authored_text_edit_plan_post_selection(plans[state], &restored);
                if (r == LITRYN_OK &&
                    (retained.start < from || retained.start > to ||
                     retained.length > to - retained.start ||
                     (retained.start >= selection.start &&
                      retained.start - selection.start > SIZE_MAX - restored.start) ||
                     (retained.start < selection.start &&
                      selection.start - retained.start > restored.start)))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (r == LITRYN_OK)
                {
                    restored.start = retained.start >= selection.start
                                         ? restored.start + (retained.start - selection.start)
                                         : restored.start - (selection.start - retained.start);
                    restored.length = retained.length;
                    restored.start_affinity = retained.start_affinity;
                    restored.end_affinity = retained.end_affinity;
                }
            }
            if (r == LITRYN_OK)
            {
                bool refused = false;
                /* A paragraph's new or changed scope is checked to parse; a wrapper or named
                 * format inside one paragraph is proved by its planner's own boundary checks
                 * and is not reparsed (a whole front end per click on a large document). */
                r = collect ? collect_plan(plans[state], collect)
                            : apply_source_plan(s, plans[state], &change.extra,
                                                paragraph || (header && header->format),
                                                header ? header->fields : NULL, &update, &post,
                                                &refused);
                if (refused)
                {
                    info.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                }
                else if (r == LITRYN_OK && paragraph)
                {
                    size_t planned = 0;
                    size_t span = 0;
                    const litryn_source_edit *extra = &change.extra;
                    if ((extra->delete_length || extra->insert_length) &&
                        litryn_authored_text_edit_plan_footprint(plans[state], &planned, &span) ==
                            LITRYN_OK &&
                        extra->start < planned)
                    {
                        restored.start =
                            restored.start - extra->delete_length + extra->insert_length;
                    }
                    post = keep_selection(s, restored);
                }
            }
        }
    }
    litryn_authored_format_range_destroy(range);
    litryn_authored_text_edit_plan_destroy(plans[0]);
    litryn_authored_text_edit_plan_destroy(plans[1]);
    scope_plan_release(&change);
    litryn_vector_destroy(&shown);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* The source bytes from the first to the end of the last Text stop of each paragraph `from`…`to`
 * of `proof`'s story, in `bounds` (one pair each; start SIZE_MAX for a paragraph with none), read
 * in one pass over the story's stops. */
static litryn_result paragraph_text_bounds(const native_selection *proof, size_t from, size_t to,
                                           size_t (*bounds)[2])
{
    const litryn_native_edit_capture *capture = &proof->owner->interaction;
    const litryn_forward_targets *targets = &proof->owner->edits;
    size_t hint = 0;
    litryn_native_edit_view descriptors;
    litryn_result r = litryn_native_edit_get(capture->geometry, &descriptors);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (descriptors.count > SIZE_MAX / 2 || capture->stop_count != descriptors.count * 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = from; p <= to; ++p)
    {
        bounds[p - from][0] = SIZE_MAX;
        bounds[p - from][1] = 0;
    }
    litryn_native_edit_source_reader sources = {.capture = capture};
    litryn_native_edit_reader cells = {.index = capture->geometry};
    for (size_t i = 0; i < capture->stop_count; ++i)
    {
        litryn_native_edit_cell cell;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (!litryn_native_edit_has_stop(&cell, i % 2 != 0))
        {
            continue;
        }
        litryn_native_edit_stop stop;
        r = litryn_native_edit_stop_get(capture->geometry, descriptors.identity, i, &stop);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (stop.target >= litryn_forward_target_count(targets) ||
            litryn_forward_target_at(targets, &hint, stop.target).kind !=
                LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        const size_t p = litryn_live_selection_paragraph(proof, stop.target);
        if (p < from || p > to)
        {
            continue;
        }
        litryn_native_edit_source source;
        r = litryn_native_edit_source_read(&sources, i, &source);
        if (r != LITRYN_OK)
        {
            return r;
        }
        size_t *b = bounds[p - from];
        b[0] = source.position < b[0] ? source.position : b[0];
        b[1] = source.position > b[1] ? source.position : b[1];
    }
    return LITRYN_OK;
}

/* A selection across paragraphs of one story (`reach`), its ends in different ones: each
 * paragraph's part of it planned alone, as a selection inside that paragraph is, a mark a style or
 * property sets written over as there (a heading's Strong cleared by `\\format(font-weight: 400)`),
 * and every part's edits committed together, one transaction and one Undo step (EDITOR_APP
 * "Select, then apply"). A part that cannot take the format is passed over, its bytes kept: each
 * direction is there when some part can take it, and the state is on or off when every such part's
 * is, else mixed. *split false, nothing done, for a selection inside one paragraph. */
static litryn_result format_split(litryn_live_session *s, litryn_live_format_selection selected,
                                  const format_reach *reach, litryn_authored_wrapper_kind kind,
                                  bool apply, litryn_authored_edit_wrapper_state state,
                                  const char *named, const paragraph_header *header, bool *split,
                                  litryn_live_format_info *out_info, litryn_live_update *out_update,
                                  litryn_authored_edit_post_selection *out_post)
{
    native_selection proof = {.owner = reach->owner};
    litryn_result r =
        litryn_evaluated_get(litryn_render_frame_semantics(reach->owner->frame), &proof.view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t from = litryn_live_selection_paragraph(&proof, reach->first);
    const size_t to = litryn_live_selection_paragraph(&proof, reach->last);
    if (from == SIZE_MAX || to == SIZE_MAX || from >= to)
    {
        return LITRYN_OK;
    }
    *split = true;
    litryn_live_format_info info = {0};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    litryn_vector edits = {0};
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    litryn_vector bounds = {0};
    r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&offsets, s->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bounds, s->allocator, sizeof(size_t[2]), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&bounds, to - from + 1);
    }
    if (r == LITRYN_OK)
    {
        r = paragraph_text_bounds(&proof, from, to, bounds.data);
    }
    bool on = false, off = false, parts = false;
    size_t end = 0, part_start = 0, part_end = 0; /* The first part's start, the last one's end. */
    long long moved = 0; /* What the parts planned so far add to the bytes after them. */
    const litryn_authored_edit_selection selection = reach->selection;
    const size_t selection_end = selection.start + selection.length;
    for (size_t p = from; r == LITRYN_OK && p <= to; ++p)
    {
        const size_t *b = ((const size_t (*)[2])bounds.data)[p - from];
        const size_t start = b[0] > selection.start ? b[0] : selection.start;
        const size_t stop = b[1] < selection_end ? b[1] : selection_end;
        if (b[0] == SIZE_MAX || start >= stop)
        {
            continue; /* No text of its own selected: a blank line, an object's line. */
        }
        const litryn_live_format_selection part = {
            .target = selected.target, .source = {.start = start, .length = stop - start}};
        const size_t before = edits.length;
        format_collect collect = {
            .owner = reach->owner, .edits = &edits, .bytes = &bytes, .offsets = &offsets};
        litryn_live_format_info got = {0};
        litryn_live_update unused = {0};
        litryn_authored_edit_post_selection left = {0};
        r = format_planned(s, part, kind, apply, state, named, false, header, &collect, NULL, &got,
                           &unused, &left);
        if (r != LITRYN_OK)
        {
            break;
        }
        on |= got.state == LITRYN_LIVE_FORMAT_ON || got.state == LITRYN_LIVE_FORMAT_MIXED;
        off |= got.state == LITRYN_LIVE_FORMAT_OFF || got.state == LITRYN_LIVE_FORMAT_MIXED;
        info.set_on |= got.set_on;
        info.set_off |= got.set_off;
        info.reason = info.reason ? info.reason : got.reason; /* Shown when no part can take it. */
        /* The part as it stands once every edit before it is made: the whole selection runs
         * from the first part's start to the last part's end. */
        litryn_authored_edit_post_selection now = {
            .start = start,
            .length = stop - start,
            .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        if (collect.planned)
        {
            now = collect.post;
            post.source_id = now.source_id;
            post.revision = now.revision;
        }
        const size_t at = (size_t)((long long)now.start + moved);
        if (!parts)
        {
            post.start = at;
            post.start_affinity = now.start_affinity;
            post.kind = now.kind;
            part_start = start;
            parts = true;
        }
        part_end = stop;
        end = at + now.length;
        post.end_affinity = now.end_affinity;
        for (size_t i = before; i < edits.length; ++i)
        {
            const litryn_source_edit *e = &((const litryn_source_edit *)edits.data)[i];
            moved += (long long)e->insert_length - (long long)e->delete_length;
        }
    }
    if (r == LITRYN_OK && !parts)
    {
        info = (litryn_live_format_info){.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET};
    }
    else if (r == LITRYN_OK)
    {
        info.state = on && off ? LITRYN_LIVE_FORMAT_MIXED
                     : on      ? LITRYN_LIVE_FORMAT_ON
                     : off     ? LITRYN_LIVE_FORMAT_OFF
                               : LITRYN_LIVE_FORMAT_UNKNOWN;
        if (info.set_on || info.set_off)
        {
            info.reason = LITRYN_AUTHORED_EDIT_CAPABLE;
        }
        const bool allowed = state == LITRYN_AUTHORED_EDIT_WRAPPER_ON ? info.set_on : info.set_off;
        if (apply && allowed && edits.length)
        {
            /* The selection as it was made: an end on a line with no part (a blank line, an
             * object's) stays there. */
            if (part_start != selection.start)
            {
                post.start = selection.start;
                post.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                post.kind = litryn_live_target_post_kind(&reach->owner->edits, reach->first);
            }
            if (part_end != selection_end)
            {
                end = (size_t)((long long)selection_end + moved);
                post.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                post.end_kind = litryn_live_target_post_kind(&reach->owner->edits, reach->last);
            }
            post.length = end - post.start;
            litryn_source_edit *all = edits.data;
            const unsigned char *copied = bytes.data;
            for (size_t i = 0; i < edits.length; ++i)
            {
                all[i].insert =
                    all[i].insert_length ? copied + ((const size_t *)offsets.data)[i] : NULL;
            }
            /* A property's value is checked by its parse, with its field's own check. */
            bool parses = !header;
            if (header)
            {
                r = litryn_live_planned_source_parses(s, all, edits.length, &parses);
            }
            if (r == LITRYN_OK && parses && header && header->fields->admits)
            {
                r = header->fields->admits(header->fields->context, all, edits.length, &parses);
            }
            if (r == LITRYN_OK && !parses)
            {
                info = (litryn_live_format_info){
                    .reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY};
            }
            r = r == LITRYN_OK && parses ? litryn_live_apply(s, s->state.epoch, s->state.revision,
                                                             edits.data, edits.length, &update)
                                         : r;
            if (r == LITRYN_OK && parses)
            {
                post = keep_selection(s, post);
            }
        }
    }
    litryn_vector_destroy(&bounds);
    litryn_vector_destroy(&offsets);
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* A selection's formats: one across paragraphs planned per paragraph (format_split), one inside a
 * paragraph as one range. */
static litryn_result format_selection(litryn_live_session *s, litryn_live_format_selection selected,
                                      litryn_authored_wrapper_kind kind, bool apply,
                                      litryn_authored_edit_wrapper_state state, const char *named,
                                      bool paragraph, const paragraph_header *header,
                                      litryn_live_format_info *out_info,
                                      litryn_live_update *out_update,
                                      litryn_authored_edit_post_selection *out_post)
{
    if (!paragraph && (!header || header->format))
    {
        format_reach reach = {.only = true};
        litryn_live_format_info info = {0};
        litryn_live_update update = {0};
        litryn_authored_edit_post_selection post = {0};
        litryn_result r = format_planned(s, selected, kind, apply, state, named, false, header,
                                         NULL, &reach, &info, &update, &post);
        bool split = false;
        if (r == LITRYN_OK && reach.owner && reach.selection.length)
        {
            r = format_split(s, selected, &reach, kind, apply, state, named, header, &split, &info,
                             &update, &post);
        }
        if (r != LITRYN_OK || split)
        {
            if (r == LITRYN_OK)
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
            }
            return r;
        }
    }
    return format_planned(s, selected, kind, apply, state, named, paragraph, header, NULL, NULL,
                          out_info, out_update, out_post);
}

litryn_result litryn_live_format(litryn_live_session *s, litryn_live_format_selection selected,
                                 litryn_authored_wrapper_kind kind, bool apply,
                                 litryn_authored_edit_wrapper_state state,
                                 litryn_live_format_info *info, litryn_live_update *update,
                                 litryn_authored_edit_post_selection *post)
{
    const bool keep = s && s->keep_style;
    if (s)
    {
        s->keep_style = false;
    }
    if (s && info && update && post && !apply && selected.visual &&
        selected.target.anchor == selected.target.focus &&
        kind <= LITRYN_AUTHORED_WRAPPER_UNDERLINE && s->policy.editable && s->policy.native &&
        s->state.derived)
    {
        /* A caret: the mark text typed there takes, which can always be turned on or off for it
         * (litryn_live_typing_style). */
        native_selection proof;
        unsigned marks = 0;
        litryn_result r = litryn_live_selection_get(s, selected.target, &proof);
        r = r == LITRYN_OK ? litryn_live_typing_marks(s, &proof, keep, &marks) : r;
        if (r == LITRYN_OK)
        {
            *info = (litryn_live_format_info){
                .state = marks & (1u << kind) ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF,
                .set_on = true,
                .set_off = true};
            *update = (litryn_live_update){.revision = s->state.revision};
            *post = (litryn_authored_edit_post_selection){0};
        }
        return r;
    }
    return format_selection(s, selected, kind, apply, state, NULL, false, NULL, info, update, post);
}

litryn_result litryn_live_named_style(litryn_live_session *s, litryn_live_format_selection selected,
                                      const char *name, litryn_live_format_info *info,
                                      litryn_live_update *update,
                                      litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, name, false, NULL, info, update, post);
}

/* One planned edit of paragraph_kind, its inserted bytes appended to `bytes` and their offset
 * there to `offsets` (the edits point into the copy once all are planned). */
static litryn_result kind_edit(size_t start, size_t length, const char *const *parts, size_t count,
                               litryn_vector *edits, litryn_vector *bytes, litryn_vector *offsets)
{
    const size_t at = bytes->length;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(bytes, parts[i], strlen(parts[i]));
    }
    const litryn_source_edit edit = {
        .start = start, .delete_length = length, .insert_length = bytes->length - at};
    r = r == LITRYN_OK ? litryn_vector_append(edits, &edit, 1) : r;
    return r == LITRYN_OK ? litryn_vector_append(offsets, &at, 1) : r;
}

/* Where a position of the source stands once `edits` (ascending, disjoint) are made: after what
 * they insert at it when `after`, else before. */
static size_t kind_moved(const litryn_source_edit *edits, size_t count, size_t at, bool after)
{
    long long moved = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit *e = &edits[i];
        if (e->start > at || (e->start == at && !after))
        {
            break;
        }
        if (e->delete_length > at - e->start)
        {
            /* Inside what it replaces: at its start, past what it writes when `after`. */
            return (size_t)((long long)e->start + moved) + (after ? e->insert_length : 0);
        }
        moved += (long long)e->insert_length - (long long)e->delete_length;
    }
    return (size_t)((long long)at + moved);
}

/* A list item whose text a selection reaches (paragraph_kind), and its \\list. */
typedef struct kind_item
{
    litryn_authored_handle item, list;
    bool ordered;
} kind_item;

/* What the planners read a call through. */
static litryn_authored_text_edit_request kind_request(const litryn_live_session *s,
                                                      litryn_source_id id)
{
    return (litryn_authored_text_edit_request){.source = s->source,
                                               .syntax = s->syntax,
                                               .result = document_authored(s),
                                               .source_id = id,
                                               .expected_revision = s->state.revision,
                                               .expected_length = litryn_source_length(s->source)};
}

static litryn_result kind_call(litryn_live_session *s, litryn_source_id id,
                               litryn_authored_handle call, size_t whole[2], size_t body[2],
                               bool *own)
{
    const litryn_authored_text_edit_request request = kind_request(s, id);
    return litryn_authored_call_extent(&request, call, whole, body, own);
}

/* Whether `list` is written `kind: numbered`, which names it (LANGUAGE "Lists"). */
static litryn_result kind_numbered(litryn_live_session *s, litryn_source_id id,
                                   litryn_authored_handle list, bool *out)
{
    litryn_vector options = {0};
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    r = r == LITRYN_OK ? litryn_options_read(s->source, id, document_authored(s), list, &options)
                       : r;
    const litryn_option_written *o = options.data;
    static const char numbered[] = "numbered";
    *out = false;
    for (size_t i = 0; r == LITRYN_OK && i < options.length; ++i)
    {
        char value[sizeof(numbered) - 1];
        if (!strcmp(o[i].name, "kind") && o[i].value.length == sizeof(value))
        {
            r = litryn_source_copy(s->source, s->state.revision, o[i].value.start, sizeof(value),
                                   value);
            *out = r == LITRYN_OK && !memcmp(value, numbered, sizeof(value));
        }
    }
    litryn_vector_destroy(&options);
    return r;
}

/* The list item paragraph `index` stands directly in, no heading or \\block of the item's between
 * them; `item` null when it is no list item's. */
static litryn_result kind_item_of(litryn_live_session *s, litryn_source_id id,
                                  const litryn_evaluated_snapshot *view, size_t index,
                                  kind_item *out)
{
    *out = (kind_item){litryn_authored_handle_null(), litryn_authored_handle_null(), false};
    const size_t context = litryn_text_paragraph_get(&view->records, index).context;
    size_t scope = litryn_evaluated_scope(view, context);
    litryn_result r = litryn_live_written_scope(s, view, &scope);
    if (r != LITRYN_OK || !scope || scope >= view->context_count)
    {
        return r;
    }
    const litryn_typography_context *c = litryn_evaluated_context(view, scope);
    litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
    if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
    {
        r = kind_core(s, c->owner, &core);
    }
    if (r != LITRYN_OK || core != LITRYN_AUTHORED_CORE_ITEM)
    {
        return r;
    }
    const litryn_typography_context *list = NULL;
    for (size_t up = litryn_typography_parent(c, scope);
         r == LITRYN_OK && up && up < view->context_count; up = litryn_typography_parent(list, up))
    {
        list = litryn_evaluated_context(view, up);
        if (list->identity.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(list->owner))
        {
            break;
        }
        r = kind_core(s, list->owner, &core);
        if (r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_LIST)
        {
            *out = (kind_item){c->owner, list->owner, false};
            return kind_numbered(s, id, list->owner, &out->ordered);
        }
    }
    return r;
}

/* The bytes [from, to) of the source, appended. */
static litryn_result kind_copy(const litryn_live_session *s, size_t from, size_t to,
                               litryn_spelling *out)
{
    char *room = NULL;
    const litryn_result r = to > from ? litryn_spelling_extend(out, to - from, &room) : LITRYN_OK;
    return r == LITRYN_OK && to > from
               ? litryn_source_copy(s->source, s->state.revision, from, to - from, room)
               : r;
}

/* The content holding source position `at`: the innermost body there, else the root's. */
static litryn_result content_at(const litryn_live_session *s, size_t at,
                                litryn_authored_handle *out)
{
    litryn_vector held = {0};
    litryn_result r = litryn_authored_result_root_content(document_authored(s), out);
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_held_bodies(document_authored(s), *out, at, &held) : r;
    if (r == LITRYN_OK && held.length)
    {
        *out = ((const litryn_authored_held_body *)held.data)[held.length - 1].body;
    }
    litryn_vector_destroy(&held);
    return r;
}

/* The line endings text at `at` needs to stand apart from what is written before it (`step` -1)
 * or after it (1): none at its body's brace or the source's edge, else up to a blank line. */
static litryn_result apart_from(const litryn_live_session *s, size_t at, int step, unsigned *out)
{
    const size_t limit = step > 0 ? litryn_source_length(s->source) : 0;
    size_t to;
    unsigned endings;
    unsigned char byte = 0;
    litryn_result r = kind_spaces(s, at, step, limit, &to, &endings);
    if (r == LITRYN_OK && to != limit)
    {
        r = litryn_source_copy(s->source, s->state.revision, step > 0 ? to : to - 1, 1, &byte);
    }
    *out = to == limit || byte == (step > 0 ? '}' : '{') ? 0 : 2 - endings;
    return r;
}

/* apart_from, objects placed free before `at` on lines of their own taking no room: none after
 * them where they stand apart themselves. */
static litryn_result kind_apart(const litryn_live_session *s, litryn_source_id id, size_t at,
                                int step, unsigned *out)
{
    litryn_result r = apart_from(s, at, step, out);
    if (r == LITRYN_OK && *out && step < 0)
    {
        const litryn_authored_text_edit_request request = kind_request(s, id);
        litryn_authored_edit_measurement work = {0};
        litryn_authored_handle content;
        size_t from = at;
        unsigned before = 1;
        r = content_at(s, at, &content);
        r = r == LITRYN_OK ? litryn_authored_free_before(&request, content, at, &from, &work) : r;
        r = r == LITRYN_OK && from != at ? apart_from(s, from, -1, &before) : r;
        *out = before ? *out : 0;
    }
    return r;
}

/* An item's own options as a \\block round its text, `\\block(lead, align: end){`: nothing where it
 * has none but its id and its marker's, which are the item's. */
static litryn_result kind_item_scope(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle item, litryn_spelling *out)
{
    litryn_vector options = {0};
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    r = r == LITRYN_OK ? litryn_options_read(s->source, id, document_authored(s), item, &options)
                       : r;
    const litryn_option_written *o = options.data;
    bool any = false;
    /* The style first, a \\block's subject, then the others as they are written. */
    for (unsigned pass = 0; r == LITRYN_OK && pass < 2; ++pass)
    {
        for (size_t i = 0; r == LITRYN_OK && i < options.length; ++i)
        {
            const bool style = !strcmp(o[i].name, "style");
            if (style != !pass || !strcmp(o[i].name, "marker") || !strcmp(o[i].name, "marker-gap"))
            {
                continue;
            }
            const litryn_authored_origin written = style ? o[i].value : o[i].binding;
            r = litryn_spelling_add(out, any ? ", " : "\\block(");
            r = r == LITRYN_OK ? kind_copy(s, written.start, written.start + written.length, out)
                               : r;
            any = true;
        }
    }
    r = r == LITRYN_OK && any ? litryn_spelling_add(out, "){") : r;
    litryn_vector_destroy(&options);
    return r;
}

/* What keeps a paragraph's place with nothing written in it. */
static const char blankline[] = "\\blankline";

/* A child of a list being changed: whether the selection takes it out, its bytes and its body's. */
typedef struct kind_child
{
    size_t whole[2], body[2];
    bool out;
    bool scoped; /* Its text goes into a \\block of its own options. */
    bool empty;  /* It has no text: a \\blankline keeps its paragraph's place. */
} kind_child;

/* The bytes between two items of a list, before its first or after its last, once the items on
 * the sides taken out are paragraphs: the list closes before a paragraph and opens again after it,
 * its header and closing as written, a blank line between. A comment there stays. */
static litryn_result kind_list_gap(litryn_live_session *s, litryn_source_id id,
                                   const kind_child *items, const litryn_authored_handle *calls,
                                   size_t count, size_t i, const size_t whole[2],
                                   const size_t body[2], const char *eol, litryn_vector *edits,
                                   litryn_vector *bytes, litryn_vector *offsets)
{
    const kind_child *left = i ? &items[i - 1] : NULL;
    const kind_child *right = i < count ? &items[i] : NULL;
    const bool leaves = left && left->out, enters = right && right->out;
    if (!leaves && !enters)
    {
        return LITRYN_OK;
    }
    size_t gap[2] = {left ? left->whole[1] : body[0], right ? right->whole[0] : body[1]};
    size_t at[2] = {leaves ? left->body[1]
                    : left ? gap[0]
                           : whole[0],
                    enters  ? right->body[0]
                    : right ? gap[1]
                            : whole[1]};
    size_t plain, skipped;
    unsigned endings;
    litryn_spelling first, second;
    litryn_spelling_init(&first, s->allocator);
    litryn_spelling_init(&second, s->allocator);
    litryn_result r = kind_spaces(s, gap[0], 1, gap[1], &plain, &endings);
    const bool comment = plain != gap[1];
    /* The line endings before a comment and after it: a blank line there keeps two paragraphs
     * apart. */
    const unsigned before = endings;
    unsigned after = 0;
    r = r == LITRYN_OK && comment ? kind_spaces(s, gap[1], -1, plain, &skipped, &after) : r;
    /* Spaces inside an item at its text's edges are the item's layout, not its text's. */
    if (r == LITRYN_OK && leaves && !left->scoped && !left->empty && right)
    {
        r = kind_spaces(s, at[0], -1, left->body[0], &at[0], &endings);
    }
    if (r == LITRYN_OK && enters && !right->scoped)
    {
        r = kind_spaces(s, at[1], 1, right->body[1], &at[1], &endings);
    }
    unsigned blank = 2;
    if (r == LITRYN_OK && comment)
    {
        /* Its lines stay; the item after it stood deeper than the paragraph it becomes. */
        size_t width[2];
        bool alone[2];
        r = litryn_form_indent_width(s->source, s->state.revision, gap[1], &width[0], &alone[0]);
        r = r == LITRYN_OK ? litryn_form_indent_width(s->source, s->state.revision, whole[0],
                                                      &width[1], &alone[1])
                           : r;
        blank = before > 1 || after > 1 ? 0 : before ? 1 : 2;
        gap[1] -= r == LITRYN_OK && enters && alone[0] && alone[1] && width[0] > width[1]
                      ? width[0] - width[1]
                      : 0;
    }
    if (r == LITRYN_OK && !(left && right))
    {
        r = kind_apart(s, id, left ? whole[1] : whole[0], left ? 1 : -1, &blank);
        blank -= comment && blank ? 1 : 0;
        if (r == LITRYN_OK && comment)
        {
            /* The comment beside the list's own brace takes the place of the brace's line. */
            size_t width, rest;
            bool alone;
            r = kind_spaces(s, left ? gap[1] : gap[0], left ? -1 : 1, plain, &skipped, &endings);
            r = r == LITRYN_OK ? kind_spaces(s, whole[1], 1, s->state.source_length, &rest, &after)
                               : r;
            r = r == LITRYN_OK ? litryn_form_indent_width(s->source, s->state.revision,
                                                          left ? whole[0] : skipped, &width, &alone)
                               : r;
            if (left && (after || rest == s->state.source_length))
            {
                gap[1] = skipped;
            }
            else if (right && alone)
            {
                r = litryn_form_indent_width(s->source, s->state.revision, whole[0], &rest, &alone);
                gap[0] = alone ? skipped - width : gap[0];
            }
        }
    }
    if (r == LITRYN_OK && leaves && left->scoped)
    {
        r = litryn_spelling_add(&first, "}");
    }
    if (r == LITRYN_OK && left && !leaves)
    {
        /* The list's own closing, on a line of its own where it is. */
        r = kind_spaces(s, items[count - 1].whole[1], 1, body[1], &skipped, &endings);
        r = r == LITRYN_OK ? kind_copy(s, skipped == body[1] ? items[count - 1].whole[1] : body[1],
                                       whole[1], &first)
                           : r;
    }
    for (unsigned k = 0; r == LITRYN_OK && k < blank; ++k)
    {
        r = litryn_spelling_add(&first, eol);
    }
    if (r == LITRYN_OK && left && right && !comment)
    {
        /* The list's own indent, for what now stands on a line of its own. */
        size_t indent;
        r = kind_spaces(s, whole[0], -1, 0, &indent, &endings);
        for (size_t k = whole[0]; r == LITRYN_OK && endings && k > indent; --k)
        {
            unsigned char byte;
            r = litryn_source_copy(s->source, s->state.revision, k - 1, 1, &byte);
            if (r == LITRYN_OK && (byte == '\n' || byte == '\r'))
            {
                r = kind_copy(s, k, whole[0], &second);
                break;
            }
        }
    }
    if (r == LITRYN_OK && right && !enters)
    {
        r = kind_spaces(s, body[0], 1, items[0].whole[0], &skipped, &endings);
        r = r == LITRYN_OK
                ? kind_copy(s, whole[0], skipped == items[0].whole[0] ? skipped : body[0], &second)
                : r;
    }
    if (r == LITRYN_OK && enters && right->scoped)
    {
        r = kind_item_scope(s, id, calls[i], &second);
    }
    else if (r == LITRYN_OK && enters && right->empty)
    {
        r = litryn_spelling_add(&second, blankline);
    }
    const char *text[] = {first.length ? first.bytes : "", second.length ? second.bytes : ""};
    if (r == LITRYN_OK && comment)
    {
        r = kind_edit(at[0], gap[0] - at[0], text, 1, edits, bytes, offsets);
        r = r == LITRYN_OK ? kind_edit(gap[1], at[1] - gap[1], text + 1, 1, edits, bytes, offsets)
                           : r;
    }
    else if (r == LITRYN_OK)
    {
        r = kind_edit(at[0], at[1] - at[0], text, 2, edits, bytes, offsets);
    }
    litryn_spelling_destroy(&second);
    litryn_spelling_destroy(&first);
    return r;
}

/* The items of `list` among `taken` made paragraphs, as Backspace at an item's start makes one
 * (EDITING "Paragraph kinds"); *own false where the list is not written so. */
static litryn_result kind_list_leave(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle list, const kind_item *taken,
                                     size_t taken_count, const char *eol, litryn_vector *edits,
                                     litryn_vector *bytes, litryn_vector *offsets, bool *own)
{
    size_t whole[2], body[2];
    litryn_result r = kind_call(s, id, list, whole, body, own);
    litryn_authored_node_info node = {0};
    litryn_authored_handle content = litryn_authored_handle_null();
    r = r == LITRYN_OK && *own ? litryn_authored_result_node(document_authored(s), list, &node) : r;
    for (size_t i = 0; r == LITRYN_OK && *own && i < node.entry_count; ++i)
    {
        litryn_authored_entry entry;
        r = litryn_authored_result_entry(document_authored(s), list, i, &entry);
        content = r == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT
                      ? entry.target
                      : content;
    }
    if (r != LITRYN_OK || !*own)
    {
        return r;
    }
    litryn_vector items = {0}, calls = {0};
    r = litryn_vector_init(&items, s->allocator, sizeof(kind_child), _Alignof(kind_child));
    r = r == LITRYN_OK ? litryn_vector_init(&calls, s->allocator, sizeof(litryn_authored_handle),
                                            _Alignof(litryn_authored_handle))
                       : r;
    r = r == LITRYN_OK ? litryn_authored_result_node(document_authored(s), content, &node) : r;
    /* Items on one line stand in a paragraph of the list's body, others in the body itself. */
    for (size_t i = 0; r == LITRYN_OK && i < node.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info held;
        r = litryn_authored_result_child(document_authored(s), content, i, &child);
        r = r == LITRYN_OK ? litryn_authored_result_node(document_authored(s), child, &held) : r;
        const bool line = r == LITRYN_OK && held.kind == LITRYN_AUTHORED_PARAGRAPH;
        for (size_t k = 0; r == LITRYN_OK && k < (line ? held.child_count : 1); ++k)
        {
            litryn_authored_handle call = child;
            litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
            r = line ? litryn_authored_result_child(document_authored(s), child, k, &call) : r;
            r = r == LITRYN_OK ? kind_core(s, call, &core) : r;
            r = r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_ITEM
                    ? litryn_vector_append(&calls, &call, 1)
                    : r;
        }
    }
    for (size_t i = 0; r == LITRYN_OK && *own && i < calls.length; ++i)
    {
        const litryn_authored_handle call = ((const litryn_authored_handle *)calls.data)[i];
        kind_child child = {0};
        r = kind_call(s, id, call, child.whole, child.body, own);
        for (size_t k = 0; k < taken_count; ++k)
        {
            child.out |= litryn_authored_handle_equal(taken[k].item, call);
        }
        if (r == LITRYN_OK && *own && child.out)
        {
            litryn_spelling scope;
            litryn_spelling_init(&scope, s->allocator);
            r = kind_item_scope(s, id, call, &scope);
            child.scoped = scope.length != 0;
            litryn_spelling_destroy(&scope);
            r = r == LITRYN_OK && !child.scoped
                    ? litryn_live_blank_source(s, child.body[0], child.body[1], &child.empty)
                    : r;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&items, &child, 1) : r;
    }
    *own = *own && items.length;
    for (size_t i = 0; r == LITRYN_OK && *own && i <= items.length; ++i)
    {
        r = kind_list_gap(s, id, items.data, calls.data, items.length, i, whole, body, eol, edits,
                          bytes, offsets);
    }
    litryn_vector_destroy(&calls);
    litryn_vector_destroy(&items);
    return r;
}

/* What becomes one list's part (paragraph_kind): a paragraph's bytes, an item of its own; or a
 * whole \\list, its bytes, those of its items and its header in the asked kind. */
typedef struct kind_unit
{
    size_t whole[2];
    size_t items[2];           /* A list's: from its first item to its last one's end. */
    size_t header, header_end; /* A list's, `\\list(…){`, in the headers' bytes. */
    litryn_source_edit change; /* A list's header's own edit, `insert` null, its bytes there. */
    size_t change_at;
    size_t next; /* The unit joined after it, else SIZE_MAX. */
    bool list, comment, apart, joined;
} kind_unit;

/* `list` as a unit, its header in the kind asked for: its `kind:`, and none of the options that
 * kind does not take. *own false where the list is not written so. */
static litryn_result kind_list_unit(litryn_live_session *s, litryn_source_id id,
                                    litryn_authored_handle list, bool change, bool numbered,
                                    litryn_vector *headers, kind_unit *unit, bool *own)
{
    static const litryn_option_change to_numbered[] = {
        {"kind", NULL, (const unsigned char *)"numbered", 8}, {"marker", NULL, NULL, 0}};
    static const litryn_option_change to_bulleted[] = {
        {"kind", NULL, NULL, 0}, {"numbering", NULL, NULL, 0}, {"start", NULL, NULL, 0}};
    *unit = (kind_unit){.list = true, .next = SIZE_MAX};
    size_t body[2];
    unsigned endings;
    litryn_result r = kind_call(s, id, list, unit->whole, body, own);
    if (r != LITRYN_OK || !*own)
    {
        return r;
    }
    r = kind_spaces(s, body[0], 1, body[1], &unit->items[0], &endings);
    r = r == LITRYN_OK ? kind_spaces(s, body[1], -1, unit->items[0], &unit->items[1], &endings) : r;
    litryn_vector written = {0};
    litryn_source_edit edit = {.start = body[0]};
    r = r == LITRYN_OK ? litryn_vector_init(&written, s->allocator, 1, 1) : r;
    if (r == LITRYN_OK && change)
    {
        r = litryn_options_plan(
            s->allocator, s->source, id, s->state.revision, document_authored(s), list, NULL,
            numbered ? to_numbered : to_bulleted, numbered ? 2 : 3, &written, &edit, false);
        edit.start = edit.delete_length || edit.insert_length ? edit.start : body[0];
    }
    litryn_spelling header;
    litryn_spelling_init(&header, s->allocator);
    r = r == LITRYN_OK ? kind_copy(s, unit->whole[0], edit.start, &header) : r;
    unit->header = headers->length;
    unit->change_at = unit->header + (edit.start - unit->whole[0]);
    r = r == LITRYN_OK && edit.insert_length
            ? litryn_spelling_append(&header, edit.insert, edit.insert_length)
            : r;
    r = r == LITRYN_OK ? kind_copy(s, edit.start + edit.delete_length, body[0], &header) : r;
    r = r == LITRYN_OK ? litryn_vector_append(headers, header.bytes, header.length) : r;
    unit->header_end = headers->length;
    edit.insert = NULL;
    unit->change = edit;
    litryn_spelling_destroy(&header);
    litryn_vector_destroy(&written);
    return r;
}

/* The indentation of a list opened where `first` stands, and of its items: that of the lines the
 * items of `named` stand on, else two spaces deeper. */
static litryn_result kind_list_indents(litryn_live_session *s, const kind_unit *first,
                                       const kind_unit *named, litryn_spelling *list,
                                       litryn_spelling *item)
{
    char *indent = NULL;
    size_t width = 0;
    bool alone = false;
    litryn_result r = named ? litryn_form_indent(s->source, s->state.revision, s->allocator,
                                                 named->items[0], &indent, &width, &alone)
                            : LITRYN_OK;
    r = r == LITRYN_OK && alone ? litryn_spelling_append(item, indent, width) : r;
    litryn_form_indent_release(s->allocator, indent, width);
    indent = NULL;
    const bool written = alone;
    r = r == LITRYN_OK ? litryn_form_line_indent(s->source, s->state.revision, s->allocator,
                                                 first->whole[0], &indent, &width, &alone)
                       : r;
    r = r == LITRYN_OK ? litryn_spelling_append(list, indent, width) : r;
    r = r == LITRYN_OK && !written ? litryn_spelling_add(item, indent) : r;
    litryn_form_indent_release(s->allocator, indent, width);
    return r;
}

/* Paragraphs and lists written as one list wherever they follow each other (EDITING "Paragraph
 * kinds"), each item on a line of its own (kind_list_indents): `open` is a new list's header; where
 * a list is among them, its own is. Lists of different headers stay apart. */
static litryn_result kind_lists(litryn_live_session *s, kind_unit *units, size_t count,
                                const char *open, const char *eol, const litryn_vector *headers,
                                litryn_vector *edits, litryn_vector *bytes, litryn_vector *offsets)
{
    const char *spelled = headers->data;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (units[i].joined)
        {
            continue;
        }
        /* The list's run: each unit after the last with only spaces between, or what lies between
         * two paragraphs (a comment line), and no list of another header. */
        const kind_unit *named = units[i].list ? &units[i] : NULL;
        size_t last = i;
        for (size_t k = i + 1; r == LITRYN_OK && k < count; ++k)
        {
            kind_unit *u = &units[k];
            if (u->whole[0] < units[last].whole[1])
            {
                continue; /* Inside it. */
            }
            size_t to;
            unsigned endings;
            r = kind_spaces(s, units[last].whole[1], 1, u->whole[0], &to, &endings);
            const bool plain = to == u->whole[0];
            const bool both = !u->list && !units[last].list && !u->apart;
            const bool same =
                !u->list || !named ||
                (u->header_end - u->header == named->header_end - named->header &&
                 !memcmp(spelled + u->header, spelled + named->header, u->header_end - u->header));
            if (r != LITRYN_OK || !(plain || both) || !same)
            {
                break;
            }
            named = u->list && !named ? u : named;
            u->joined = true;
            units[last].next = k;
            last = k;
        }
        litryn_spelling header;
        litryn_spelling_init(&header, s->allocator);
        if (r == LITRYN_OK)
        {
            r = named ? litryn_spelling_append(&header, spelled + named->header,
                                               named->header_end - named->header)
                      : litryn_spelling_add(&header, open);
        }
        litryn_spelling outer, inner;
        litryn_spelling_init(&outer, s->allocator);
        litryn_spelling_init(&inner, s->allocator);
        r = r == LITRYN_OK ? kind_list_indents(s, &units[i], named, &outer, &inner) : r;
        const char *const deep = inner.length ? inner.bytes : "";
        if (r == LITRYN_OK && !units[i].list)
        {
            const char *parts[] = {header.bytes, eol, deep, "\\item{"};
            r = kind_edit(units[i].whole[0], 0, parts, 4, edits, bytes, offsets);
        }
        else if (r == LITRYN_OK && (units[i].change.delete_length || units[i].change.insert_length))
        {
            const size_t at = bytes->length;
            r = litryn_vector_append(bytes, spelled + units[i].change_at,
                                     units[i].change.insert_length);
            r = r == LITRYN_OK ? litryn_vector_append(edits, &units[i].change, 1) : r;
            r = r == LITRYN_OK ? litryn_vector_append(offsets, &at, 1) : r;
        }
        litryn_spelling_destroy(&header);
        for (size_t k = i; r == LITRYN_OK; k = units[k].next)
        {
            const kind_unit *u = &units[k];
            const kind_unit *v = u->next == SIZE_MAX ? NULL : &units[u->next];
            const bool below = !u->list && u->comment; /* A comment ends the item's last line. */
            const char *close[] = {below ? eol : "",
                                   below ? deep : "",
                                   u->list ? "" : "}",
                                   eol,
                                   v              ? deep
                                   : outer.length ? outer.bytes
                                                  : "",
                                   v ? v->list ? "" : "\\item{" : "}"};
            if (!v)
            {
                r = u->list ? r : kind_edit(u->whole[1], 0, close, 6, edits, bytes, offsets);
                break;
            }
            size_t to;
            unsigned endings;
            r = kind_spaces(s, u->whole[1], 1, v->whole[0], &to, &endings);
            const size_t from = u->list ? u->items[1] : u->whole[1];
            const size_t until = v->list ? v->items[0] : v->whole[0];
            if (r == LITRYN_OK && to == v->whole[0])
            {
                /* The spaces and line endings between them become one line ending. */
                r = kind_edit(from, until - from, close, 6, edits, bytes, offsets);
            }
            else if (r == LITRYN_OK)
            {
                /* A comment line between two paragraphs stays, between their items, the second
                 * indented as far as the others. */
                size_t width = 0;
                bool alone = false;
                r = kind_edit(from, 0, close, 3, edits, bytes, offsets);
                r = r == LITRYN_OK ? litryn_form_indent_width(s->source, s->state.revision, until,
                                                              &width, &alone)
                                   : r;
                close[4] = alone && width < inner.length ? deep + width : "";
                r = r == LITRYN_OK ? kind_edit(until, 0, close + 4, 2, edits, bytes, offsets) : r;
            }
        }
        litryn_spelling_destroy(&inner);
        litryn_spelling_destroy(&outer);
    }
    return r;
}

/* The outermost list of the asked kind that paragraph `index` stands in and `edge` does not: one
 * ending before it, or with `after` one starting past it. */
static litryn_result kind_list_beside(litryn_live_session *s, litryn_source_id id,
                                      const litryn_evaluated_snapshot *view, size_t index,
                                      size_t edge, bool after, bool numbered,
                                      litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_result r = LITRYN_OK;
    const litryn_typography_context *c = NULL;
    for (size_t up = litryn_text_paragraph_get(&view->records, index).context;
         r == LITRYN_OK && up && up < view->context_count; up = litryn_typography_parent(c, up))
    {
        c = litryn_evaluated_context(view, up);
        litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            r = kind_core(s, c->owner, &core);
        }
        if (r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_LIST)
        {
            size_t whole[2], body[2];
            bool own = false, ordered = false;
            r = kind_call(s, id, c->owner, whole, body, &own);
            r = r == LITRYN_OK && own ? kind_numbered(s, id, c->owner, &ordered) : r;
            if (r == LITRYN_OK && own && ordered == numbered &&
                (after ? whole[0] >= edge : whole[1] <= edge))
            {
                *out = c->owner;
            }
        }
    }
    return r;
}

/* List over a selection (EDITING "Paragraph kinds"): with `leave`, every paragraph an item of the
 * asked kind, the items leave their lists; else the paragraphs of `extents` and the lists of
 * `items` become lists of that kind, a list of it standing beside the first of paragraphs
 * [reached[0], reached[1]] or the last among them. *own false where a list is not written so. */
static litryn_result kind_list_edits(litryn_live_session *s, litryn_source_id id,
                                     const litryn_evaluated_snapshot *view, const size_t reached[2],
                                     const litryn_vector *items, const litryn_vector *extents,
                                     bool leave, bool numbered, const char *eol,
                                     litryn_vector *edits, litryn_vector *bytes,
                                     litryn_vector *offsets, bool *own)
{
    const kind_item *item = items->data;
    const format_collect *e = extents->data;
    litryn_vector units = {0}, headers = {0};
    litryn_result r =
        litryn_vector_init(&units, s->allocator, sizeof(kind_unit), _Alignof(kind_unit));
    r = r == LITRYN_OK ? litryn_vector_init(&headers, s->allocator, 1, 1) : r;
    for (size_t i = 0; r == LITRYN_OK && *own && i < items->length; ++i)
    {
        bool done = false;
        for (size_t k = 0; k < i && !done; ++k)
        {
            done = litryn_authored_handle_equal(item[k].list, item[i].list);
        }
        if (!done && leave)
        {
            r = kind_list_leave(s, id, item[i].list, item, items->length, eol, edits, bytes,
                                offsets, own);
        }
        else if (!done)
        {
            kind_unit unit;
            r = kind_list_unit(s, id, item[i].list, item[i].ordered != numbered, numbered, &headers,
                               &unit, own);
            r = r == LITRYN_OK ? litryn_vector_append(&units, &unit, 1) : r;
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < extents->length; ++i)
    {
        /* The spaces round it are its lines' and its body's, not its text's. */
        size_t text[2];
        unsigned endings;
        r = kind_spaces(s, e[i].extent[0], 1, e[i].extent[1], &text[0], &endings);
        r = r == LITRYN_OK ? kind_spaces(s, e[i].extent[1], -1, text[0], &text[1], &endings) : r;
        if (r != LITRYN_OK)
        {
            break;
        }
        const kind_unit unit = {.whole = {text[0], text[1]},
                                .comment = e[i].comment,
                                .apart = e[i].apart,
                                .next = SIZE_MAX};
        r = litryn_vector_append(&units, &unit, 1);
    }
    for (unsigned side = 0; r == LITRYN_OK && side < 2 && extents->length; ++side)
    {
        const size_t index = side ? reached[1] + 1 : reached[0] - 1; /* Wraps past the count. */
        litryn_authored_handle beside = litryn_authored_handle_null();
        if (index < view->paragraph_count)
        {
            r = kind_list_beside(s, id, view, index,
                                 side ? e[extents->length - 1].extent[1] : e[0].extent[0], side,
                                 numbered, &beside);
        }
        bool taken = !litryn_authored_handle_is_valid(beside);
        for (size_t i = 0; i < items->length && !taken; ++i)
        {
            taken = litryn_authored_handle_equal(item[i].list, beside);
        }
        kind_unit unit;
        bool written = false;
        if (r == LITRYN_OK && !taken)
        {
            r = kind_list_unit(s, id, beside, false, numbered, &headers, &unit, &written);
        }
        r = r == LITRYN_OK && written ? litryn_vector_append(&units, &unit, 1) : r;
    }
    kind_unit *u = units.data;
    for (size_t i = 1; r == LITRYN_OK && i < units.length; ++i)
    {
        const kind_unit unit = u[i];
        size_t k = i;
        for (; k && u[k - 1].whole[0] > unit.whole[0]; --k)
        {
            u[k] = u[k - 1];
        }
        u[k] = unit;
    }
    if (r == LITRYN_OK && *own)
    {
        r = kind_lists(s, u, units.length, numbered ? "\\list(kind: numbered){" : "\\list{", eol,
                       &headers, edits, bytes, offsets);
    }
    /* In the source's order: a nested list's edits lie between those of the list round it. */
    litryn_source_edit *made = edits->data;
    size_t *at = offsets->data;
    for (size_t i = 1; r == LITRYN_OK && i < edits->length; ++i)
    {
        const litryn_source_edit edit = made[i];
        const size_t offset = at[i];
        size_t k = i;
        for (; k && made[k - 1].start > edit.start; --k)
        {
            made[k] = made[k - 1];
            at[k] = at[k - 1];
        }
        made[k] = edit;
        at[k] = offset;
    }
    litryn_vector_destroy(&headers);
    litryn_vector_destroy(&units);
    return r;
}

/* The bytes a list or a quote is written round, each paragraph of `e` as one of the flow all of
 * them share: one that is all a call's body holds, the call standing apart in its own flow, is the
 * call's bytes. Two left in different flows stand `parted`. */
static litryn_result kind_flows(litryn_live_session *s, litryn_source_id id, format_collect *e,
                                size_t count)
{
    litryn_authored_handle root;
    litryn_result r = litryn_authored_result_root_content(document_authored(s), &root);
    litryn_vector held = {0}, first = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&first, s->allocator, sizeof(litryn_authored_held_body),
                                            _Alignof(litryn_authored_held_body))
                       : r;
    /* The flow they share: as many bodies as the first one's and each other's have in common. */
    size_t shared = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_vector *const into = i ? &held : &first;
        into->length = 0;
        r = litryn_authored_held_bodies(document_authored(s), root, e[i].extent[0], into);
        const litryn_authored_held_body *a = first.data, *b = into->data;
        size_t same = 0;
        while (same < first.length && same < into->length && same < shared &&
               litryn_authored_handle_equal(a[same].body, b[same].body))
        {
            ++same;
        }
        shared = same;
    }
    litryn_authored_handle before = litryn_authored_handle_null();
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        held.length = 0;
        r = litryn_authored_held_bodies(document_authored(s), root, e[i].extent[0], &held);
        const litryn_authored_held_body *b = held.data;
        size_t depth = held.length;
        for (; r == LITRYN_OK && depth > shared; --depth)
        {
            size_t whole[2], body[2], ends[2];
            unsigned endings, room[2];
            bool own = false;
            r = kind_call(s, id, b[depth - 1].call, whole, body, &own);
            if (r != LITRYN_OK || !own)
            {
                break;
            }
            r = kind_spaces(s, body[0], 1, body[1], &ends[0], &endings);
            r = r == LITRYN_OK ? kind_spaces(s, body[1], -1, body[0], &ends[1], &endings) : r;
            r = r == LITRYN_OK ? kind_apart(s, id, whole[0], -1, &room[0]) : r;
            r = r == LITRYN_OK ? kind_apart(s, id, whole[1], 1, &room[1]) : r;
            if (r != LITRYN_OK || ends[0] != e[i].extent[0] || ends[1] != e[i].extent[1] ||
                room[0] || room[1])
            {
                break;
            }
            e[i].extent[0] = whole[0];
            e[i].extent[1] = whole[1];
            e[i].comment = false;
        }
        const litryn_authored_handle flow = depth ? b[depth - 1].body : root;
        e[i].parted = i && !litryn_authored_handle_equal(flow, before);
        e[i].apart |= e[i].parted;
        before = flow;
    }
    litryn_vector_destroy(&first);
    litryn_vector_destroy(&held);
    return r;
}

/* The place of a paragraph with nothing typed in it yet: a caret at an empty body's one stop, or
 * on the \\blankline that keeps a blank paragraph's place. */
typedef struct empty_place
{
    litryn_live_edit_target target;
    native_selection proof;
    own_scope own;
    size_t index;
    litryn_authored_origin marker; /* That \\blankline's bytes, none at an empty body's stop. */
    size_t at;                     /* Where its text goes: there, or on a line holding nothing. */
} empty_place;

/* `selected`'s, where it is a caret there: a page's, or with `source` one in Source, on a
 * construct's header (`\\heading(level: 2){`) that of its body. */
static litryn_result empty_place_get(litryn_live_session *s, litryn_live_format_selection selected,
                                     bool source, empty_place *out, bool *found)
{
    *found = false;
    *out = (empty_place){.target = selected.target};
    if (selected.visual ? selected.target.anchor != selected.target.focus
                        : !source || selected.source.length)
    {
        return LITRYN_OK;
    }
    litryn_result r = selected.visual ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    const size_t body =
        selected.visual ? SIZE_MAX : litryn_authored_header_body(s->syntax, selected.source.start);
    selected.source.start = body == SIZE_MAX ? selected.source.start : body;
    for (unsigned after = 0; r == LITRYN_ERROR_INVALID_ARGUMENT && after < 2; ++after)
    {
        litryn_authored_edit_selection at;
        selected.source.start_affinity = selected.source.end_affinity =
            after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        r = litryn_live_reveal_at(s, selected, &at, &out->target, NULL);
    }
    r = r == LITRYN_OK ? litryn_live_selection_get(s, out->target, &out->proof) : r;
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r; /* Nowhere in a text. */
    }
    const litryn_forward_targets *targets = &out->proof.owner->edits;
    const litryn_forward_target at = litryn_forward_target_at(targets, NULL, out->proof.target);
    out->index = litryn_live_selection_paragraph(&out->proof, out->proof.target);
    if ((at.kind != LITRYN_FORWARD_TARGET_BLANKLINE &&
         at.kind != LITRYN_FORWARD_TARGET_EMPTY_STORY) ||
        out->index == SIZE_MAX || at.marker_origin.source_entry)
    {
        return LITRYN_OK;
    }
    const bool blank = at.kind == LITRYN_FORWARD_TARGET_BLANKLINE;
    bool own;
    out->marker = blank ? at.marker_origin : out->marker;
    out->at = blank ? at.marker_origin.start : out->proof.source.start;
    r = blank ? LITRYN_OK
              : litryn_general_edit_vacant(s->source, s->state.revision, s->syntax, out->at, true,
                                           &out->at, &own);
    litryn_authored_handle content = at.scope;
    r = r != LITRYN_OK || at.scoped
            ? r
            : litryn_visual_authority_content(targets, &out->proof.view, document_authored(s),
                                              at.authority, &content);
    r = r == LITRYN_OK ? own_scope_get(s, &out->proof.view, out->index, &out->own) : r;
    r = r == LITRYN_OK ? own_scope_within(s, content, &out->own) : r;
    *found = r == LITRYN_OK;
    return r;
}

/* The edits an empty paragraph's change makes, in order, and the caret they leave. */
typedef struct empty_change
{
    litryn_vector edits;                /* litryn_source_edit */
    litryn_vector bytes, offsets, text; /* What a list's or a quote's insert (kind_edit). */
    scope_plan scope;                   /* What its own scope's do. */
    unsigned char *line;                /* An empty body's first text. */
    size_t line_size;
    bool emptied; /* Nothing is left in its body but objects placed free. */
    litryn_authored_edit_post_selection post;
} empty_change;

/* `edit` written where the paragraph's text goes, the caret `caret` bytes into what it inserts: in
 * place of the paragraph's marker, or as an empty body's first text (litryn_live_first_text). */
static litryn_result empty_written(litryn_live_session *s, const empty_place *place,
                                   litryn_source_edit edit, size_t caret, empty_change *out)
{
    size_t lead;
    edit.start = place->marker.length ? edit.start : place->proof.source.start;
    out->post.start = edit.start + caret;
    out->post.kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    const litryn_result r = place->marker.length
                                ? LITRYN_OK
                                : litryn_live_first_text(s, true, &edit, &out->post, &out->line,
                                                         &out->line_size, &lead);
    return r == LITRYN_OK ? litryn_vector_append(&out->edits, &edit, 1) : r;
}

/* The one place a caret has in the body holding `at`, nothing written in it but objects placed
 * free, as the next composition finds it. */
static litryn_result empty_stop(const litryn_live_session *s, litryn_source_id id, size_t at,
                                size_t *out)
{
    litryn_authored_text_edit_request request = kind_request(s, id);
    request.target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    litryn_authored_content_scope scope = {.records = SIZE_MAX, .bytes = SIZE_MAX};
    litryn_authored_paragraph_gap gap = {.position = at};
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    litryn_result r = content_at(s, at, &scope.content);
    r = r == LITRYN_OK
            ? litryn_authored_content_gap_query(&request, scope, 0, &gap, &capability, &work)
            : r;
    *out = gap.position;
    return r;
}

/* An empty paragraph's own scope changed, or a new one written where it stands with the caret in
 * it, `\\block(font-size: 18pt){}` (scope_plan_make). A \\block whose last option goes, goes with
 * it: nothing stands in its place where it is all its body holds, else a blank paragraph does. */
static litryn_result empty_scoped(litryn_live_session *s, litryn_source_id id,
                                  const empty_place *place, const char *named,
                                  const paragraph_header *header, empty_change *out,
                                  litryn_live_format_info *info)
{
    scope_plan *const plan = &out->scope;
    const size_t caret = place->proof.source.start;
    litryn_result r = scope_plan_make(s, id, place->own.call, place->own.style,
                                      place->own.bare_cell, named, header, plan);
    if (r != LITRYN_OK || plan->decided)
    {
        info->set_on = plan->disposition == LITRYN_AUTHORED_EDIT_NOOP;
        info->state = info->set_on ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_UNKNOWN;
        info->reason = plan->capability;
        return r;
    }
    const litryn_source_edit *const own = plan->header.edits;
    bool boxed = draws_box(header), bare = false;
    if (litryn_authored_handle_is_valid(place->own.call) && !boxed)
    {
        r = scope_boxed(s, id, place->own.call, &boxed);
    }
    if (r == LITRYN_OK && plan->header.opening_length)
    {
        const size_t opened = plan->header.opening_length;
        r = litryn_form_put(&plan->bytes, "}", 1);
        const litryn_source_edit edit = {.start = place->at,
                                         .delete_length = place->marker.length,
                                         .insert = plan->bytes.data,
                                         .insert_length = plan->bytes.length};
        r = r == LITRYN_OK ? empty_written(s, place, edit, opened, out) : r;
    }
    else if (r == LITRYN_OK && plan->header.count)
    {
        litryn_authored_core_form core;
        litryn_authored_origin list = {0};
        litryn_source_edit gone[2] = {*own};
        size_t count = 0;
        bool alone = false, plain = false; /* A \\block, not a \\quote, \\title or \\author. */
        r = kind_core(s, place->own.call, &core);
        r = r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_BLOCK
                ? style_is_subject(s, id, place->own.call, &plain)
                : r;
        r = r == LITRYN_OK ? scope_list(s, place->own.call, &list) : r;
        if (r == LITRYN_OK && plain && own->start == list.start &&
            own->delete_length == list.length && !own->insert_length)
        {
            const litryn_authored_text_edit_request request = kind_request(s, id);
            r = litryn_authored_call_unwrap(&request, place->own.call, gone, &count, &alone);
            bare = count != 0;
        }
        out->post.start =
            kind_moved(count ? gone : own, count ? count : plan->header.count, caret, true);
        if (r == LITRYN_OK && count == 1)
        {
            out->emptied = alone;
            gone->insert = alone ? NULL : (const unsigned char *)blankline;
            gone->insert_length = alone ? 0 : sizeof(blankline) - 1;
            out->post.start = gone->start;
            out->post.kind = alone ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                   : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&out->edits, count ? gone : own,
                                                  count ? count : plan->header.count)
                           : r;
    }
    /* Its style's declaration, in the source's order. */
    const litryn_source_edit *const extra = &plan->extra;
    if (r == LITRYN_OK && (extra->delete_length || extra->insert_length))
    {
        const bool before =
            extra->start <
            (out->edits.length ? ((const litryn_source_edit *)out->edits.data)->start : caret);
        r = litryn_vector_append(&out->edits, extra, 1);
        litryn_source_edit *const edits = out->edits.data;
        for (size_t i = out->edits.length; r == LITRYN_OK && before && i-- > 1;)
        {
            edits[i] = edits[i - 1];
            edits[i - 1] = *extra;
        }
        out->post.start += before ? extra->insert_length - extra->delete_length : 0;
    }
    info->set_on = r == LITRYN_OK;
    info->state = out->edits.length ? LITRYN_LIVE_FORMAT_OFF : LITRYN_LIVE_FORMAT_ON;
    /* A box is seen with no text in it, and a style is no setting of this paragraph alone. */
    info->empty = extra->delete_length || extra->insert_length ? LITRYN_LIVE_EMPTY_NONE
                  : boxed || bare                              ? LITRYN_LIVE_EMPTY_LASTING
                                                               : LITRYN_LIVE_EMPTY_HELD;
    return r;
}

/* A list's and a quote's edits at an empty paragraph with no scope of its own, which meet where it
 * stands, as one: its marker gives way to what they open and close, the caret between the two. */
static litryn_result empty_joined(litryn_live_session *s, const empty_place *place, size_t from,
                                  size_t to, empty_change *out)
{
    const litryn_source_edit *const edits = out->edits.data;
    litryn_source_edit whole = {.start = from};
    size_t end = to, opened = 0;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < out->edits.length; ++i)
    {
        const litryn_source_edit *const e = &edits[i];
        const size_t stop = e->start + e->delete_length;
        if (stop < from || e->start > to)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        whole.start = e->start < whole.start ? e->start : whole.start;
        end = stop > end ? stop : end;
        r = litryn_form_put(&out->text, (const char *)e->insert, e->insert_length);
        opened = !i || (e->start < to && to > from) ? out->text.length : opened;
    }
    whole.delete_length = end - whole.start;
    whole.insert = out->text.data;
    whole.insert_length = out->text.length;
    out->edits.length = 0;
    return r == LITRYN_OK ? empty_written(s, place, whole, opened, out) : r;
}

/* Whether `item`, whose bytes are `whole`, is all its list holds; *list that list's bytes. */
static litryn_result sole_item(litryn_live_session *s, litryn_source_id id, const kind_item *item,
                               const size_t whole[2], size_t list[2], bool *sole)
{
    size_t body[2];
    bool own = false, blank = false;
    litryn_result r = kind_call(s, id, item->list, list, body, &own);
    r = r == LITRYN_OK && own ? litryn_live_blank_source(s, body[0], whole[0], &blank) : r;
    r = r == LITRYN_OK && blank ? litryn_live_blank_source(s, whole[1], body[1], &blank) : r;
    *sole = r == LITRYN_OK && blank;
    return r;
}

/* An empty paragraph that is all `item` holds, leaving the item's list: with the list, where that
 * holds nothing more and stands alone in its body; else as one with text does (kind_list_edits), in
 * a \\block of the item's options or on a \\blankline. */
static litryn_result empty_leaves(litryn_live_session *s, litryn_source_id id,
                                  const kind_item *item, const size_t list[2], bool sole,
                                  empty_change *out)
{
    litryn_spelling scope;
    litryn_spelling_init(&scope, s->allocator);
    litryn_result r = kind_item_scope(s, id, item->item, &scope);
    const bool scoped = scope.length != 0;
    litryn_spelling_destroy(&scope);
    if (r != LITRYN_OK || scoped)
    {
        return r;
    }
    out->post.kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    const litryn_authored_text_edit_request request = kind_request(s, id);
    litryn_source_edit unwrapped[2], gone = {.start = list[0], .delete_length = list[1] - list[0]};
    size_t count;
    bool alone = false;
    r = sole ? litryn_authored_call_unwrap(&request, item->list, unwrapped, &count, &alone) : r;
    if (r == LITRYN_OK && alone)
    {
        out->emptied = true;
        out->post.start = list[0];
        out->post.kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        r = litryn_vector_append(&out->edits, &gone, 1);
    }
    return r;
}

/* A list or a quote asked for at an empty paragraph, as for one with text (paragraph_kind): written
 * round its own scope, or in the place of its marker; a list of the kind it is an item of, taken
 * away. */
static litryn_result empty_listed(litryn_live_session *s, litryn_source_id id,
                                  const empty_place *place, litryn_live_paragraph_kind kind,
                                  empty_change *out, litryn_live_format_info *info)
{
    const bool list = kind != LITRYN_LIVE_KIND_QUOTE;
    const bool numbered = kind == LITRYN_LIVE_KIND_NUMBERED;
    const bool scoped = litryn_authored_handle_is_valid(place->own.call);
    const size_t caret = place->proof.source.start;
    const size_t at = place->at;
    const char *const eol = litryn_form_line_ending(s->source, s->state.revision);
    format_collect text = {.extent = {at, at + place->marker.length}};
    kind_item item = {litryn_authored_handle_null(), litryn_authored_handle_null(), false};
    size_t whole[2], body[2] = {0}, of[2] = {0};
    litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
    litryn_result r =
        list ? kind_item_of(s, id, &place->proof.view, place->index, &item) : LITRYN_OK;
    r = r == LITRYN_OK && scoped ? kind_core(s, place->own.call, &core) : r;
    const bool held = r == LITRYN_OK && litryn_authored_handle_is_valid(item.item);
    const bool on = held && item.ordered == numbered;
    bool sole = false, boxed = false;
    r = r == LITRYN_OK && scoped ? scope_boxed(s, id, place->own.call, &boxed) : r;
    /* An item, a cell or a caption takes no list or quote round it alone. */
    bool own = held || !(place->own.bare_cell || core == LITRYN_AUTHORED_CORE_ITEM ||
                         core == LITRYN_AUTHORED_CORE_CELL || core == LITRYN_AUTHORED_CORE_CAPTION);
    if (r == LITRYN_OK && own && (held || scoped))
    {
        r = kind_call(s, id, held ? item.item : place->own.call, whole, body, &own);
        text.extent[0] = held ? text.extent[0] : whole[0];
        text.extent[1] = held ? text.extent[1] : whole[1];
        bool blank = false; /* This paragraph is all the item holds. */
        r = r == LITRYN_OK && own && held ? litryn_live_blank_source(s, body[0], at, &blank) : r;
        r = r == LITRYN_OK && blank
                ? litryn_live_blank_source(s, at + place->marker.length, body[1], &blank)
                : r;
        r = r == LITRYN_OK && blank ? sole_item(s, id, &item, whole, of, &sole) : r;
        r = r == LITRYN_OK && blank && on ? empty_leaves(s, id, &item, of, sole, out) : r;
    }
    if (r == LITRYN_OK && own && !out->emptied && list)
    {
        litryn_vector items = {0}, extents = {0};
        r = litryn_vector_init(&items, s->allocator, sizeof(kind_item), _Alignof(kind_item));
        r = r == LITRYN_OK ? litryn_vector_init(&extents, s->allocator, sizeof(format_collect),
                                                _Alignof(format_collect))
                           : r;
        r = r == LITRYN_OK && held ? litryn_vector_append(&items, &item, 1) : r;
        r = r == LITRYN_OK && !held ? litryn_vector_append(&extents, &text, 1) : r;
        r = r == LITRYN_OK
                ? kind_list_edits(s, id, &place->proof.view,
                                  (const size_t[]){place->index, place->index}, &items, &extents,
                                  on, numbered, eol, &out->edits, &out->bytes, &out->offsets, &own)
                : r;
        litryn_vector_destroy(&extents);
        litryn_vector_destroy(&items);
    }
    else if (r == LITRYN_OK && own && !list)
    {
        const char *open[] = {"\\quote{"}, *close[] = {"}"};
        r = kind_edit(text.extent[0], 0, open, 1, &out->edits, &out->bytes, &out->offsets);
        r = r == LITRYN_OK
                ? kind_edit(text.extent[1], 0, close, 1, &out->edits, &out->bytes, &out->offsets)
                : r;
    }
    if (r != LITRYN_OK || !own)
    {
        info->reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return r;
    }
    litryn_source_edit *const edits = out->edits.data;
    const unsigned char *const copied = out->bytes.data;
    for (size_t i = 0; i < out->edits.length; ++i)
    {
        edits[i].insert =
            edits[i].insert_length ? copied + ((const size_t *)out->offsets.data)[i] : NULL;
    }
    info->set_on = true;
    info->state = on ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF;
    /* Its box shows in its list or quote too; what takes it out of its list leaves it bare; and a
     * list's kind is that of all it holds. */
    info->empty =
        boxed || on || (held && !sole) ? LITRYN_LIVE_EMPTY_LASTING : LITRYN_LIVE_EMPTY_HELD;
    if (out->emptied)
    {
        return LITRYN_OK;
    }
    if (!held && !scoped)
    {
        return empty_joined(s, place, text.extent[0], text.extent[1], out);
    }
    /* Between what opens before it and what closes after it, on the \\blankline written there in
     * place of the spaces its item held. */
    const bool written =
        !place->marker.length && out->post.kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    out->post.start = kind_moved(edits, out->edits.length, written ? body[1] : caret, false) -
                      (written ? sizeof(blankline) - 1 : 0);
    return LITRYN_OK;
}

/* A change asked at a paragraph with nothing typed in it yet (EDITING "Settings before any text"):
 * a `kind`, else the style `named` or what `header` asks. What is typed there next has it. *taken
 * false where the selection is no caret at such a place, which the paths for text answer. */
static litryn_result empty_paragraph(litryn_live_session *s, litryn_live_format_selection selected,
                                     const litryn_live_paragraph_kind *kind, const char *named,
                                     const paragraph_header *header, bool apply, bool *taken,
                                     litryn_live_format_info *out_info,
                                     litryn_live_update *out_update,
                                     litryn_authored_edit_post_selection *out_post)
{
    *taken = false;
    if (!s || !out_info || !out_update || !out_post || !s->policy.editable || !s->policy.native ||
        !s->state.derived ||
        association(s, selected.target.epoch, selected.target.revision) != LITRYN_OK ||
        !s->good.info.publication || s->good.info.revision != s->state.revision)
    {
        return LITRYN_OK;
    }
    empty_place place;
    litryn_result r = empty_place_get(s, selected, kind != NULL, &place, taken);
    if (r != LITRYN_OK || !*taken)
    {
        return r;
    }
    const litryn_source_id id = place.proof.owner->edits.identity.source_id;
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_CAPABLE};
    litryn_live_update update = {.revision = s->state.revision};
    empty_change change = {.post = {.kind = place.marker.length
                                                ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                                : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START,
                                    .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                    .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    r = named ? style_named(s, id, named)
        : draws_box(header)
            ? box_problem(s, &place.proof.view, place.index, &place.own, &info.problem)
            : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_vector_init(&change.edits, s->allocator, sizeof(litryn_source_edit),
                                            _Alignof(litryn_source_edit))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&change.bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&change.text, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&change.offsets, s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    if (r == LITRYN_OK && place.own.crowded)
    {
        info.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    }
    else if (r == LITRYN_OK && named && !strcmp(place.own.around, named))
    {
        info.set_on = true; /* The scope it stands in with others gives it that style. */
        info.state = LITRYN_LIVE_FORMAT_ON;
    }
    else if (r == LITRYN_OK && info.problem)
    {
        info.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
    }
    else if (r == LITRYN_OK)
    {
        r = kind && *kind != LITRYN_LIVE_KIND_HEADING
                ? empty_listed(s, id, &place, *kind, &change, &info)
                : empty_scoped(s, id, &place, named, header, &change, &info);
    }
    litryn_authored_edit_post_selection post = {0};
    if (r == LITRYN_OK && info.set_on && apply && change.edits.length)
    {
        const litryn_live_paragraph_fields *const fields = header ? header->fields : NULL;
        const litryn_source_edit *const edits = change.edits.data;
        bool parses = false;
        r = litryn_live_planned_source_parses(s, edits, change.edits.length, &parses);
        r = r == LITRYN_OK && parses && fields && fields->admits
                ? fields->admits(fields->context, edits, change.edits.length, &parses)
                : r;
        if (r == LITRYN_OK && !parses)
        {
            info = (litryn_live_format_info){
                .reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY};
        }
        r = r == LITRYN_OK && parses ? litryn_live_apply(s, s->state.epoch, s->state.revision,
                                                         edits, change.edits.length, &update)
                                     : r;
        if (r == LITRYN_OK && update.committed)
        {
            post = change.post;
            r = change.emptied ? empty_stop(s, id, post.start, &post.start) : r;
            post.source_id = id;
            post.revision = s->state.revision;
            post = keep_selection(s, post);
        }
    }
    if (change.line)
    {
        litryn_deallocate(s->allocator, change.line, change.line_size, 1);
    }
    scope_plan_release(&change.scope);
    litryn_vector *owned[] = {&change.offsets, &change.text, &change.bytes, &change.edits};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* What every paragraph a selection touches becomes (litryn_live_paragraph_kind_apply), or the style
 * `named` or the change `given` to each when it touches several: each part
 * proved and planned through its own paragraph's scope, as a paragraph style is
 * (format_planned's `header`), then one transaction. A heading is planned paragraph by paragraph;
 * a list or a quote is written round the bytes the paragraphs stand in (paragraph_extent), a list's
 * items one to a line, the line endings between them its own. */
static litryn_result paragraph_kind(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_live_paragraph_kind kind, unsigned level, bool compact,
                                    const char *named, const paragraph_header *given, bool *several,
                                    bool apply, litryn_live_format_info *out_info,
                                    litryn_live_update *out_update,
                                    litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    /* A caret in Source reaches its story's text through the character after it, or before it at
     * a paragraph's end; on a construct's header (`\\heading(level: 2){`), through its body. */
    format_reach reach = {.only = true};
    litryn_result r = LITRYN_OK;
    bool probed = false;
    bool ending = false; /* A caret after its text: at its paragraph's end, or beside it. */
    const size_t body = selected.visual || selected.source.length
                            ? SIZE_MAX
                            : litryn_authored_header_body(s->syntax, selected.source.start);
    for (unsigned probe = 0; r == LITRYN_OK && !reach.owner && probe < 3; ++probe)
    {
        litryn_live_format_selection tried = selected;
        tried.source.start = body == SIZE_MAX ? tried.source.start : body;
        if (probe &&
            (selected.visual || selected.source.length || (probe == 2 && !tried.source.start)))
        {
            break;
        }
        tried.source.start -= probe == 2 ? 1 : 0;
        tried.source.length = probe ? 1 : tried.source.length;
        probed = probe != 0;
        ending = probe == 2;
        litryn_live_format_info unused = {0};
        r = format_planned(s, tried, LITRYN_AUTHORED_WRAPPER_STRONG, false,
                           LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, false, NULL, NULL, &reach,
                           &unused, &update, &post);
    }
    native_selection proof = {.owner = reach.owner};
    if (r == LITRYN_OK && reach.owner)
    {
        r = litryn_evaluated_get(litryn_render_frame_semantics(reach.owner->frame), &proof.view);
    }
    const size_t from =
        r == LITRYN_OK && reach.owner ? litryn_live_selection_paragraph(&proof, reach.first) : 0;
    const size_t to =
        r == LITRYN_OK && reach.owner ? litryn_live_selection_paragraph(&proof, reach.last) : 0;
    /* Written paragraph by paragraph, not round their bytes. */
    const bool each = named || given || kind == LITRYN_LIVE_KIND_HEADING;
    if (named || given)
    {
        /* One paragraph's own change is the single-paragraph path's, with its own checks. */
        *several = r == LITRYN_OK && reach.owner && from != SIZE_MAX && to != SIZE_MAX && from < to;
        if (!*several)
        {
            return r;
        }
    }
    if (r != LITRYN_OK || !reach.owner || from == SIZE_MAX || to == SIZE_MAX || from > to)
    {
        if (r == LITRYN_OK)
        {
            *out_info = info;
            *out_update = (litryn_live_update){.revision = s->state.revision};
            *out_post = (litryn_authored_edit_post_selection){0};
        }
        return r;
    }
    litryn_vector edits = {0};
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    litryn_vector extents = {0}; /* format_collect, one a paragraph with text. */
    litryn_vector items = {0};   /* kind_item, one a list item's paragraph. */
    r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&offsets, s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&extents, s->allocator, sizeof(format_collect),
                                            _Alignof(format_collect))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&items, s->allocator, sizeof(kind_item), _Alignof(kind_item))
            : r;
    const bool list = kind == LITRYN_LIVE_KIND_LIST || kind == LITRYN_LIVE_KIND_NUMBERED;
    bool all = true; /* Every paragraph already is what is asked. */
    bool refused = false;
    bool reasoned = false; /* `info` holds the first refused paragraph's reason. */
    bool apart = false;    /* A paragraph passed over stands before the next one. */
    size_t planned = 0;    /* Paragraphs with text. */
    for (size_t p = from; r == LITRYN_OK && p <= to; ++p)
    {
        /* A paragraph without text of its own (a blank line, an object's line) is passed by. */
        native_selection probe = proof;
        const litryn_result proved = paragraph_selection(&probe, p);
        if (proved == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            continue;
        }
        r = proved;
        kind_item item = {litryn_authored_handle_null(), litryn_authored_handle_null(), false};
        if (r == LITRYN_OK && list && !each)
        {
            r = kind_item_of(s, proof.owner->edits.identity.source_id, &proof.view, p, &item);
        }
        if (r == LITRYN_OK && litryn_authored_handle_is_valid(item.item))
        {
            /* Already a list's: the list changes, or the item leaves it. */
            all &= item.ordered == (kind == LITRYN_LIVE_KIND_NUMBERED);
            apart = true;
            ++planned;
            r = litryn_vector_append(&items, &item, 1);
            continue;
        }
        format_collect collect = {.owner = reach.owner,
                                  .edits = &edits,
                                  .bytes = &bytes,
                                  .offsets = &offsets,
                                  .proof = &proof,
                                  .paragraph = p};
        const paragraph_header header =
            given ? *given
                  : (paragraph_header){.heading = kind == LITRYN_LIVE_KIND_HEADING ? level : 0,
                                       .extent = kind != LITRYN_LIVE_KIND_HEADING,
                                       .compact = compact};
        litryn_live_format_info got = {0};
        litryn_live_update unused = {0};
        litryn_authored_edit_post_selection left = {0};
        r = r == LITRYN_OK
                ? format_planned(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                                 LITRYN_AUTHORED_EDIT_WRAPPER_ON, named, true,
                                 named ? NULL : &header, &collect, NULL, &got, &unused, &left)
                : r;
        if (r == LITRYN_OK && !got.set_on)
        {
            /* Passed over, as a part of the text is by a format (EDITING "Formatting"). */
            info.problem = reasoned ? info.problem : got.problem;
            info.reason = reasoned || !got.reason ? info.reason : got.reason;
            reasoned = apart = true;
        }
        else if (r == LITRYN_OK)
        {
            /* An item, a cell or a caption takes no list or quote round it alone. */
            const bool held = !each && (collect.core == LITRYN_AUTHORED_CORE_ITEM ||
                                        collect.core == LITRYN_AUTHORED_CORE_CELL ||
                                        collect.core == LITRYN_AUTHORED_CORE_CAPTION);
            if (held)
            {
                info.reason =
                    reasoned ? info.reason : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                reasoned = apart = true;
                continue;
            }
            ++planned;
            all &= each && got.state == LITRYN_LIVE_FORMAT_ON;
            collect.apart = apart;
            apart = false;
            r = each ? LITRYN_OK : litryn_vector_append(&extents, &collect, 1);
        }
    }
    format_collect *e = extents.data;
    const size_t count = extents.length;
    const char *eol = litryn_form_line_ending(s->source, s->state.revision);
    if (r == LITRYN_OK && !each && planned)
    {
        r = kind_flows(s, proof.owner->edits.identity.source_id, e, count);
        for (size_t i = 1; i < count && !refused; ++i)
        {
            refused = e[i].extent[0] < e[i - 1].extent[1];
        }
        info.reason = refused ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : info.reason;
        if (r == LITRYN_OK && !refused && count && !list)
        {
            for (size_t i = 0, last; r == LITRYN_OK && i < count; i = last + 1)
            {
                for (last = i; last + 1 < count && !e[last + 1].parted; ++last)
                {
                }
                const char *open[] = {"\\quote{"};
                const char *close[] = {e[last].comment ? eol : "", "}"};
                r = kind_edit(e[i].extent[0], 0, open, 1, &edits, &bytes, &offsets);
                r = r == LITRYN_OK
                        ? kind_edit(e[last].extent[1], 0, close, 2, &edits, &bytes, &offsets)
                        : r;
            }
        }
        else if (r == LITRYN_OK && !refused && list)
        {
            bool own = true;
            r = kind_list_edits(s, proof.owner->edits.identity.source_id, &proof.view,
                                (const size_t[]){from, to}, &items, &extents, all,
                                kind == LITRYN_LIVE_KIND_NUMBERED, eol, &edits, &bytes, &offsets,
                                &own);
            refused = !own;
            info.reason =
                refused ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : info.reason;
        }
    }
    if (r == LITRYN_OK && !refused && planned)
    {
        info =
            (litryn_live_format_info){.state = all ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF,
                                      .set_on = true,
                                      .reason = LITRYN_AUTHORED_EDIT_CAPABLE};
    }
    if (r == LITRYN_OK && info.set_on && apply && edits.length)
    {
        litryn_source_edit *all_edits = edits.data;
        const unsigned char *copied = bytes.data;
        for (size_t i = 0; i < edits.length; ++i)
        {
            all_edits[i].insert =
                all_edits[i].insert_length ? copied + ((const size_t *)offsets.data)[i] : NULL;
        }
        bool parses = false;
        r = litryn_live_planned_source_parses(s, all_edits, edits.length, &parses);
        /* A field's own check (a bound value's kind, say) asked of all the edits together. */
        const litryn_live_paragraph_fields *fields = given ? given->fields : NULL;
        if (r == LITRYN_OK && parses && fields && fields->admits)
        {
            r = fields->admits(fields->context, all_edits, edits.length, &parses);
        }
        if (r == LITRYN_OK && !parses)
        {
            info = (litryn_live_format_info){
                .reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY};
        }
        else if (r == LITRYN_OK)
        {
            /* The selection kept on the text it held; a caret in Source stays where it was. A
             * caret stands on its text's side of what is written there: after what opens the
             * paragraph's braces at its start, before what closes them at its end. */
            const size_t start = probed ? selected.source.start : reach.selection.start;
            const size_t length = probed ? 0 : reach.selection.length;
            ending = !length && (probed ? ending
                                        : reach.selection.start_affinity ==
                                              LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
            const size_t moved = kind_moved(all_edits, edits.length, start, !ending);
            post = (litryn_authored_edit_post_selection){
                .start = moved,
                .length =
                    length ? kind_moved(all_edits, edits.length, start + length, false) - moved : 0,
                .start_affinity =
                    ending ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                .end_affinity = length || ending ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                 : LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
            r = litryn_live_apply(s, s->state.epoch, s->state.revision, all_edits, edits.length,
                                  &update);
            if (r == LITRYN_OK && update.committed)
            {
                post.source_id = proof.owner->edits.identity.source_id;
                post.revision = s->state.revision;
                post = keep_selection(s, post);
            }
        }
    }
    litryn_vector_destroy(&items);
    litryn_vector_destroy(&extents);
    litryn_vector_destroy(&offsets);
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* The style `named` or what `header` asks of the paragraphs a selection touches: of the empty one a
 * caret stands in, with `each` of every one of several, else of its one paragraph. */
static litryn_result paragraphs_change(litryn_live_session *s,
                                       litryn_live_format_selection selected, bool each,
                                       const char *named, const paragraph_header *header,
                                       litryn_live_format_info *info, litryn_live_update *update,
                                       litryn_authored_edit_post_selection *post)
{
    bool done = false;
    litryn_result r =
        empty_paragraph(s, selected, NULL, named, header, true, &done, info, update, post);
    if (r == LITRYN_OK && !done && each)
    {
        r = paragraph_kind(s, selected, LITRYN_LIVE_KIND_HEADING, 1, false, named, header, &done,
                           true, info, update, post);
    }
    return r != LITRYN_OK || done ? r
                                  : format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG,
                                                     true, LITRYN_AUTHORED_EDIT_WRAPPER_ON, named,
                                                     true, header, info, update, post);
}

litryn_result litryn_live_paragraph_style(litryn_live_session *s,
                                          litryn_live_format_selection selected, const char *name,
                                          litryn_live_format_info *info, litryn_live_update *update,
                                          litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return paragraphs_change(s, selected, true, name, NULL, info, update, post);
}

litryn_result litryn_live_paragraph_composition(litryn_live_session *s,
                                                litryn_live_format_selection selected,
                                                litryn_live_composition_change change,
                                                litryn_live_format_info *info,
                                                litryn_live_update *update,
                                                litryn_authored_edit_post_selection *post)
{
    const paragraph_header header = {.composition = &change};
    return paragraphs_change(s, selected, true, NULL, &header, info, update, post);
}

litryn_result litryn_live_paragraph_fields_apply(litryn_live_session *s,
                                                 litryn_live_format_selection selected,
                                                 const litryn_live_paragraph_fields *fields,
                                                 litryn_live_format_info *info,
                                                 litryn_live_update *update,
                                                 litryn_authored_edit_post_selection *post)
{
    if (!fields || fields->action > LITRYN_LIVE_PARAGRAPH_BOX_OFF ||
        (fields->action == LITRYN_LIVE_PARAGRAPH_SET &&
         (!fields->name || !*fields->name || (fields->length && !fields->spelling) ||
          (fields->spelling && !fields->length))) ||
        (fields->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE && (!fields->style || !*fields->style)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (fields->action == LITRYN_LIVE_PARAGRAPH_BOX_ON ||
        fields->action == LITRYN_LIVE_PARAGRAPH_BOX_OFF)
    {
        if (!selected.visual)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_live_paragraph_values values;
        const litryn_result read = litryn_live_paragraph_resolve(s, selected.target, &values);
        if (read != LITRYN_OK)
        {
            return read;
        }
        if (!values.known || values.box_painted == (fields->action == LITRYN_LIVE_PARAGRAPH_BOX_ON))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* A text property set on selected text is its \\format; anything else is the paragraphs'. */
    const bool range = selected.visual ? selected.target.anchor != selected.target.focus
                                       : selected.source.length != 0;
    if (fields->action == LITRYN_LIVE_PARAGRAPH_SET && range && fields->length && !fields->box &&
        litryn_property_class_of((const unsigned char *)fields->name, strlen(fields->name)) ==
            LITRYN_PROPERTY_TEXT)
    {
        const paragraph_header format = {.fields = fields, .format = true};
        return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                                LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, false, &format, info, update,
                                post);
    }
    const paragraph_header header = {.fields = fields};
    const bool each = fields->action == LITRYN_LIVE_PARAGRAPH_SET ||
                      fields->action == LITRYN_LIVE_PARAGRAPH_CLEAR ||
                      fields->action == LITRYN_LIVE_PARAGRAPH_NO_STYLE;
    return paragraphs_change(s, selected, each, NULL, &header, info, update, post);
}

litryn_result litryn_live_paragraph_kind_apply(
    litryn_live_session *s, litryn_live_format_selection selected, litryn_live_paragraph_kind kind,
    unsigned level, bool compact, bool apply, litryn_live_format_info *info,
    litryn_live_update *update, litryn_authored_edit_post_selection *post)
{
    if (kind > LITRYN_LIVE_KIND_QUOTE ||
        (kind == LITRYN_LIVE_KIND_HEADING && (level < 1 || level > 6)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const paragraph_header header = {.heading = level, .compact = compact};
    bool taken = false;
    const litryn_result r =
        empty_paragraph(s, selected, &kind, NULL, &header, apply, &taken, info, update, post);
    return r != LITRYN_OK || taken ? r
                                   : paragraph_kind(s, selected, kind, level, compact, NULL, NULL,
                                                    NULL, apply, info, update, post);
}
