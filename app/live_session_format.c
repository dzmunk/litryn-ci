/* Formatting and paragraph styles applied to a visual selection (EDITING "Formatting"). */
#include "authored_plan.h"
#include "command_names.h"
#include "editor_range.h"
#include "live_session_internal.h"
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
    size_t at = 0;
    size_t probes = 0;
    const size_t low = litryn_text_item_search(&view->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                               start, SIZE_MAX, &probes);
    size_t previous = SIZE_MAX;
    *external = false;
    *all_on = true;
    *any_on = false;
    size_t mapped = 0;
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
            const litryn_typography_values *values = view->contexts[context].values;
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
                const litryn_typography_context *c = &view->contexts[context];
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
                if (c->parent != SIZE_MAX && c->parent >= context)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                context = c->parent;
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
            s->post = post;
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
    const litryn_text_paragraph *p = &proof->view.paragraphs[index];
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
        const size_t scope = proof->view.contexts[p->context].paragraph_scope;
        size_t cursor = 0;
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

/* A paragraph's composition change: among its own scope's options, or a new scope round it
 * holding the one field, `\\block(field:value){…}`, or for a bare table cell's paragraph the
 * \\cell holding its text, `\\cell(field:value){…}` (`cell`, LANGUAGE §8: a cell that is
 * exactly one \\cell(…){…} takes options). */
static litryn_result paragraph_composition_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    const litryn_live_composition_change *change, bool cell, litryn_authored_text_edit_plan **out,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_authored_paragraph_header header = {0};
    char bytes[640];
    litryn_result r;
    if (litryn_authored_handle_is_valid(scope))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_scope_plan(s->allocator, s->source, source_id, document_authored(s),
                                          s->state.revision, scope, change->field, change->value,
                                          change->inherit, bytes, sizeof(bytes), &plan);
        if (r != LITRYN_OK)
        {
            return r;
        }
        memcpy(header.edits, plan.edits, sizeof(header.edits));
        header.count = plan.count;
    }
    else
    {
        if (change->inherit)
        {
            return litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                               disposition, capability, work);
        }
        char record[192];
        size_t length;
        r = litryn_composition_field_record(change->field, change->value, record, sizeof(record),
                                            &length);
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* `(field:value)` becomes the block's own flat option:
         * `\\block(field:value){`, or the cell's. */
        const char *prefix = cell ? "\\cell" : "\\block";
        const size_t prefix_length = strlen(prefix);
        memcpy(bytes, prefix, prefix_length);
        memcpy(bytes + prefix_length, record, length);
        memcpy(bytes + prefix_length + length, "{", 1);
        header.opening = (const unsigned char *)bytes;
        header.opening_length = prefix_length + length + 1;
    }
    return litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                       disposition, capability, work);
}

/* A bare table cell's paragraph style: the \\cell holding its text, with the style its own
 * `style:` option, `\\cell(style:name){…}` (LANGUAGE §6, §8). */
static litryn_result cell_style_plan(litryn_live_session *s,
                                     const litryn_authored_format_range *range, const char *named,
                                     litryn_authored_text_edit_plan **out,
                                     litryn_authored_edit_disposition *disposition,
                                     litryn_authored_edit_capability *capability,
                                     litryn_authored_edit_measurement *work)
{
    litryn_spelling opening;
    litryn_spelling_init(&opening, s->allocator);
    litryn_result r = litryn_spelling_add(&opening, "\\cell(style:");
    r = r == LITRYN_OK ? litryn_spelling_add(&opening, named) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&opening, "){") : r;
    const litryn_authored_paragraph_header header = {
        .opening = (const unsigned char *)opening.bytes, .opening_length = opening.length};
    r = r == LITRYN_OK ? litryn_authored_paragraph_header_range_plan(
                             s->allocator, range, &header, out, disposition, capability, work)
                       : r;
    litryn_spelling_destroy(&opening);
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
                                  litryn_vector *out, litryn_source_edit *edit)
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
                                document_authored(s), style->call, NULL, fields, count, out, edit);
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* Whether the options list `list` is written `a:b,c:d` rather than `a: b, c: d`, from its first
 * separator; *compact is kept for a list with none (the document's spacing). */
static litryn_result list_compact(litryn_live_session *s, litryn_authored_origin list,
                                  bool *compact)
{
    litryn_result r = LITRYN_OK;
    bool decided = false;
    unsigned char chunk[256];
    for (size_t at = list.start; r == LITRYN_OK && !decided && at + 1 < list.start + list.length;)
    {
        const size_t left = list.start + list.length - at;
        const size_t take = left < sizeof(chunk) ? left : sizeof(chunk);
        r = litryn_source_copy(s->source, s->state.revision, at, take, chunk);
        for (size_t i = 0; r == LITRYN_OK && !decided && i + 1 < take; ++i)
        {
            decided = chunk[i] == ':' || chunk[i] == ',';
            *compact = decided ? chunk[i + 1] != ' ' : *compact;
        }
        at += take - 1;
    }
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
    bool compact = f->compact;
    r = list_compact(s, list, &compact);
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
                                       const litryn_option_change *changes, size_t count)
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
            r = litryn_vector_append(bytes, ",", 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, changes[i].name, strlen(changes[i].name));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, ":", 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(bytes, changes[i].spelling, changes[i].length);
        }
    }
    return r == LITRYN_OK ? litryn_vector_append(bytes, "){", 2) : r;
}

/* A paragraph's own fields changed (litryn_live_paragraph_fields): among its own scope's options,
 * or in a new scope round it, `\block(field:value){…}` (`\cell(…){…}` for a bare cell's); and,
 * moving them, its style's declaration as `extra`, its bytes in *extra_bytes. */
static litryn_result paragraph_fields_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    const char *scope_style, const litryn_live_paragraph_fields *f, bool cell,
    litryn_authored_text_edit_plan **out, litryn_authored_edit_disposition *disposition,
    litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work,
    litryn_vector *extra_bytes, litryn_source_edit *extra)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_vector options = {0};
    litryn_vector parts = {0};
    litryn_vector values = {0};
    litryn_vector removed = {0};
    litryn_vector styled = {0};
    litryn_vector header_bytes = {0};
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    litryn_vector *bytes[] = {&values, &header_bytes, extra_bytes};
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(bytes) / sizeof(*bytes); ++i)
    {
        r = litryn_vector_init(bytes[i], s->allocator, 1, 1);
    }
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
    litryn_option_change set = {f->name, NULL, f->spelling, f->length};
    litryn_authored_paragraph_header header = {0};
    bool boxed = false;
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->box)
    {
        r = box_scope_edits(s, source_id, scoped ? scope : litryn_authored_handle_null(),
                            scope_style, f, &header_bytes, &header, &boxed);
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
            set = (litryn_option_change){"inset", NULL, sided.data, sided.length};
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
        set = (litryn_option_change){"stroke", NULL, (const unsigned char *)fresh.bytes,
                                     r == LITRYN_OK ? fresh.length : 0};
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
                                        extra_bytes, extra)
                         : LITRYN_ERROR_INVALID_ARGUMENT; /* No style of its own to update. */
    }
    else if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE)
    {
        r = new_style_declaration(s, source_id, f, scoped ? scope_style : "", styled.data,
                                  styled.length, extra_bytes, extra);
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
    const litryn_option_change restyled = {"style", NULL,
                                           unstyled ? NULL : (const unsigned char *)f->style,
                                           !unstyled && f->style ? strlen(f->style) : 0};
    if (r == LITRYN_OK && unstyled && (!scoped || !*scope_style))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* No style of its own to remove. */
    }
    if (r == LITRYN_OK && restyling && !subject)
    {
        r = litryn_vector_append(&removed, &restyled, 1);
    }
    if (r == LITRYN_OK && scoped && !boxed)
    {
        litryn_source_edit edit = {0};
        r = litryn_options_plan(s->allocator, s->source, source_id, s->state.revision,
                                document_authored(s), scope,
                                subject ? (unstyled ? "" : f->style) : NULL, removed.data,
                                removed.length, &header_bytes, &edit);
        header.edits[0] = edit;
        header.count = edit.delete_length || edit.insert_length;
    }
    /* No scope of its own: one is written round it holding what is set, or nothing is. */
    if (r == LITRYN_OK && !scoped &&
        (subject || (f->action != LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE && removed.length &&
                     ((const litryn_option_change *)removed.data)[removed.length - 1].spelling)))
    {
        r = paragraph_opening(&header_bytes, cell, subject ? f->style : NULL, removed.data,
                              removed.length);
        header.opening = header_bytes.data;
        header.opening_length = header_bytes.length;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                        disposition, capability, work);
    }
    litryn_vector *owned[] = {&options, &parts, &values, &removed, &styled, &header_bytes, &sided};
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
static litryn_result heading_plan(litryn_live_session *s, const litryn_authored_format_range *range,
                                  litryn_source_id source_id, unsigned level, bool compact,
                                  bool cell, litryn_authored_text_edit_plan **out,
                                  litryn_authored_edit_disposition *disposition,
                                  litryn_authored_edit_capability *capability,
                                  litryn_authored_edit_measurement *work)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_authored_construct_info construct = {0};
    litryn_result r =
        litryn_authored_handle_is_valid(scope)
            ? litryn_authored_result_construct(document_authored(s), scope, &construct)
            : LITRYN_OK;
    /* A heading changes its level; a paragraph in a \\block takes its heading inside the block,
     * which passes it its properties; an item, a cell or a caption keeps its kind. */
    const bool own = litryn_authored_handle_is_valid(scope) &&
                     construct.core_form == LITRYN_AUTHORED_CORE_HEADING;
    const bool inside =
        litryn_authored_handle_is_valid(scope) && construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
    if (r != LITRYN_OK || cell || (litryn_authored_handle_is_valid(scope) && !own && !inside))
    {
        *disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return r;
    }
    const unsigned char digit = (unsigned char)('0' + level);
    litryn_authored_paragraph_header header = {0};
    char opening[24];
    litryn_vector bytes = {0};
    /* `\\heading(level: 2){`, `level:2` when the source is written compact. */
    static const char spelled[] = "\\heading(level: ";
    size_t length = sizeof(spelled) - (compact ? 2 : 1);
    memcpy(opening, spelled, length);
    opening[length++] = (char)digit;
    opening[length++] = ')';
    const size_t named = strlen("\\heading");
    litryn_authored_origin name = {0};
    bool listed = false;
    litryn_authored_node_info node = {0};
    if (own)
    {
        r = litryn_authored_result_node(document_authored(s), scope, &node);
    }
    for (size_t i = 0; r == LITRYN_OK && i < node.origin_count; ++i)
    {
        litryn_authored_origin origin;
        r = litryn_authored_result_origin(document_authored(s), scope, i, &origin);
        name = r == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_NAME ? origin : name;
        listed |= r == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST;
    }
    if (r == LITRYN_OK && own && listed)
    {
        /* Its list's own spacing followed; level 1, the default, removed. */
        const litryn_option_change change = {"level", NULL, level == 1 ? NULL : &digit,
                                             level == 1 ? 0 : 1};
        litryn_source_edit edit = {0};
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
        r = r == LITRYN_OK
                ? litryn_options_plan(s->allocator, s->source, source_id, s->state.revision,
                                      document_authored(s), scope, NULL, &change, 1, &bytes, &edit)
                : r;
        header.edits[0] = edit;
        header.count = edit.delete_length || edit.insert_length;
    }
    else if (r == LITRYN_OK && own && level > 1)
    {
        /* A list written after its name: `(level: 2)`. */
        r = !name.length || name.source_entry ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        header.edits[0] = (litryn_source_edit){.start = name.start + name.length,
                                               .insert = opening + named,
                                               .insert_length = length - named};
        header.count = 1;
    }
    else if (r == LITRYN_OK && !own)
    {
        length = level == 1 ? named : length;
        opening[length++] = '{';
        header.opening = (const unsigned char *)opening;
        header.opening_length = length;
        header.within = inside;
    }
    if (r == LITRYN_OK && own && !header.count)
    {
        *disposition = LITRYN_AUTHORED_EDIT_NOOP; /* Already a heading of that level. */
        litryn_vector_destroy(&bytes);
        return LITRYN_OK;
    }
    r = r == LITRYN_OK ? litryn_authored_paragraph_header_range_plan(
                             s->allocator, range, &header, out, disposition, capability, work)
                       : r;
    litryn_vector_destroy(&bytes);
    return r;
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
    litryn_authored_handle paragraph_style = litryn_authored_handle_null();
    size_t paragraph_start = 0, paragraph_end = 0; /* A selected paragraph's bytes. */
    bool same_style = false;      /* A shared scope's own style: planned, then a no-op. */
    bool bare_cell = false;       /* A bare table cell's paragraph: its scope is a new \cell. */
    const char *scope_style = ""; /* The style its own scope names, "" for none. */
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
            const size_t context = proof.view.paragraphs[index].context;
            if (context >= proof.view.context_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t scope_context = proof.view.contexts[context].paragraph_scope;
            r = litryn_live_written_scope(s, &proof.view, &scope_context);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (scope_context)
            {
                if (scope_context >= proof.view.context_count ||
                    proof.view.contexts[scope_context].paragraph_scope != scope_context ||
                    proof.view.contexts[scope_context].identity.domain != LITRYN_FLOW_AUTHORED)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                /* A scope holding other paragraphs too (a text's starting \block(style), say) is
                 * not this paragraph's own. A named style inserts a new scope round this paragraph
                 * inside that body, as where there is none, and the siblings keep their style; the
                 * scope's own style is a no-op, as an equal reference is. A local composition
                 * change there refuses. A list item's generated marker, which hangs in its first
                 * paragraph's indent and places nothing of its own, is no other paragraph. A bare
                 * cell's paragraph stands in its row's scope (LANGUAGE §8: the row's text
                 * between `|`s): its own scope is the \cell written round it, so only a paragraph
                 * of the same cell shares it, and it refuses then. */
                if (proof.view.contexts[scope_context].table_kind == 2)
                {
                    litryn_authored_construct_info construct;
                    r = litryn_authored_result_construct(
                        document_authored(s), proof.view.contexts[scope_context].owner, &construct);
                    if (r != LITRYN_OK)
                    {
                        return r;
                    }
                    bare_cell = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
                }
                bool shared = false;
                for (size_t i = 0; i < proof.view.paragraph_count && !shared; ++i)
                {
                    const size_t other = proof.view.paragraphs[i].context;
                    if (other >= proof.view.context_count)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    shared = i != index && !proof.view.paragraphs[i].list_marker &&
                             proof.view.contexts[other].paragraph_scope == scope_context &&
                             (!bare_cell || proof.view.contexts[other].table_ordinal ==
                                                proof.view.contexts[context].table_ordinal);
                }
                if (bare_cell && shared)
                {
                    *out_info = info;
                    *out_update = update;
                    *out_post = post;
                    return LITRYN_OK;
                }
                /* A heading, or a scope round several paragraphs, is written round this one
                 * inside that body, as a named style is. */
                if (shared && !named && !(header && (header->heading || header->extent)))
                {
                    *out_info = info;
                    *out_update = update;
                    *out_post = post;
                    return LITRYN_OK;
                }
                same_style = shared && named &&
                             !strcmp(proof.view.contexts[scope_context].paragraph_style, named);
                if (!shared)
                {
                    /* This copied handle locates the scope; it grants no permission.
                     * The source planner must prove the entire wrapper lies within
                     * the original native forwarding/story authority below. */
                    paragraph_style = proof.view.contexts[scope_context].owner;
                    scope_style = proof.view.contexts[scope_context].paragraph_style;
                    if (!litryn_authored_handle_is_valid(paragraph_style))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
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
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (named)
    {
        litryn_publishing_report graph = {0};
        r = litryn_live_graph_build(s, targets->identity.source_id, &graph);
        if (r == LITRYN_OK)
        {
            size_t style;
            r = graph.outcome == LITRYN_PUBLISHING_READY
                    ? litryn_publishing_named_style(graph.result, s->source,
                                                    targets->identity.source_id,
                                                    document_authored(s), named, &style, NULL)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_report_destroy(&graph);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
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
    const litryn_forward_nearby near = {targets, first};
    /* Wrappers and named formats are written in a cell's, an item's or a caption's own text, a
     * container looked through to its own Paragraph; a paragraph style or composition change
     * reaches such an element's paragraph through its own scope (paragraph_scope_range_create),
     * never by looking through the container that holds it. */
    /* A paragraph's own header; a text property's \\format is written round text as a wrapper. */
    const bool own_header = header && !header->format;
    const litryn_authored_content_scope scope = {.content = authority.content,
                                                 .records = SIZE_MAX,
                                                 .bytes = SIZE_MAX,
                                                 .containers = !paragraph && !own_header,
                                                 .realized = litryn_forward_realized(&near)};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plans[2] = {NULL, NULL};
    /* A paragraph's style declaration changed with its own fields, in the same transaction. */
    litryn_source_edit extra = {0};
    litryn_vector extra_bytes = {0};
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
        r = own_header  ? litryn_authored_paragraph_composition_range_create(
                              s->allocator, &request, authority.text[1], scope, paragraph_style,
                              &range, &capability, &work)
            : paragraph ? litryn_authored_paragraph_style_range_create(
                              s->allocator, &request, authority.text[1], scope, paragraph_style,
                              &range, &capability, &work)
                        : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                      authority.text[1], scope,
                                                                      &range, &capability, &work);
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
            if (paragraph && litryn_authored_handle_is_valid(paragraph_style))
            {
                litryn_authored_origin own;
                r = litryn_edit_node_whole(document_authored(s), paragraph_style, &own);
                if (r == LITRYN_OK &&
                    (own.source_entry || own.start > own_start || own.length < own_end - own.start))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                own_start = own.start;
                own_end = own.start + own.length;
            }
            litryn_authored_content_scope windowed = scope;
            windowed.windowed = true;
            windowed.window_start = selection.start;
            /* A paragraph's window is a caret at its start: it selects the paragraph as the whole
             * one would, and a note's mark or a \ref inside it stays beside the window, an atom,
             * where a window over it would plan in its body. */
            windowed.window_end = paragraph ? selection.start : selection.start + selection.length;
            litryn_authored_edit_measurement again = {0};
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            if (r == LITRYN_OK)
            {
                r = own_header ? litryn_authored_paragraph_composition_range_create(
                                     s->allocator, &request, authority.text[1], windowed,
                                     paragraph_style, &range, &capability, &again)
                    : paragraph
                        ? litryn_authored_paragraph_style_range_create(
                              s->allocator, &request, authority.text[1], windowed, paragraph_style,
                              &range, &capability, &again)
                        : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                      authority.text[1], windowed,
                                                                      &range, &capability, &again);
            }
            if (r == LITRYN_OK && paragraph && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                /* As Enter's retry (structure_plan): only a paragraph holding an atom (an inline
                 * object, a note's mark, a \ref's label) is admitted so; one refused for another
                 * reason keeps the whole projection's refusal. */
                bool atoms = false;
                r = litryn_authored_format_range_atoms(range, &atoms, &again);
                if (r == LITRYN_OK && !atoms)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
                    litryn_authored_format_range_destroy(range);
                    range = NULL;
                }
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
    info.reason = capability;
    litryn_authored_edit_disposition dispositions[2] = {LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                                                        LITRYN_AUTHORED_EDIT_UNSUPPORTED};
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        for (unsigned i = (named || header) ? 1 : 0; r == LITRYN_OK && i < 2; ++i)
        {
            if (header && header->extent)
            {
                r = paragraph_extent(s, range, paragraph_style, bare_cell, collect);
                dispositions[i] = r == LITRYN_OK && collect->core != LITRYN_AUTHORED_CORE_CELL
                                      ? LITRYN_AUTHORED_EDIT_NOOP
                                      : LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            }
            else if (header && header->heading)
            {
                r = heading_plan(s, range, targets->identity.source_id, header->heading,
                                 header->compact, bare_cell, &plans[i], &dispositions[i],
                                 &capability, &work);
            }
            else if (header && header->format)
            {
                r = options_format_plan(s, range, header->fields, &plans[i], &dispositions[i],
                                        &capability, &work);
            }
            else if (header && header->composition)
            {
                r = paragraph_composition_plan(s, range, targets->identity.source_id,
                                               header->composition, bare_cell, &plans[i],
                                               &dispositions[i], &capability, &work);
            }
            else if (header)
            {
                r = paragraph_fields_plan(s, range, targets->identity.source_id, scope_style,
                                          header->fields, bare_cell, &plans[i], &dispositions[i],
                                          &capability, &work, &extra_bytes, &extra);
            }
            else if (paragraph && bare_cell)
            {
                r = cell_style_plan(s, range, named, &plans[i], &dispositions[i], &capability,
                                    &work);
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
                            : apply_source_plan(
                                  s, plans[state], &extra, paragraph || (header && header->format),
                                  header ? header->fields : NULL, &update, &post, &refused);
                if (refused)
                {
                    info.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                }
                else if (r == LITRYN_OK && paragraph)
                {
                    size_t planned = 0;
                    size_t span = 0;
                    if ((extra.delete_length || extra.insert_length) &&
                        litryn_authored_text_edit_plan_footprint(plans[state], &planned, &span) ==
                            LITRYN_OK &&
                        extra.start < planned)
                    {
                        restored.start = restored.start - extra.delete_length + extra.insert_length;
                    }
                    post = restored;
                    s->post = restored;
                }
            }
        }
    }
    litryn_authored_format_range_destroy(range);
    litryn_authored_text_edit_plan_destroy(plans[0]);
    litryn_authored_text_edit_plan_destroy(plans[1]);
    litryn_vector_destroy(&extra_bytes);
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
 * "Select, then apply"). The state is on or off when every part's is, else mixed; a part that
 * refuses refuses the whole, nothing written. *split false, nothing done, for a selection inside
 * one paragraph. */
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
    litryn_live_format_info info = {.set_on = true, .set_off = true};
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
    size_t end = 0;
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
        info.set_on &= got.set_on;
        info.set_off &= got.set_off;
        if (got.state == LITRYN_LIVE_FORMAT_UNKNOWN || !(got.set_on || got.set_off))
        {
            info.set_on = info.set_off = false;
            info.reason = info.reason ? info.reason : got.reason;
        }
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
            parts = true;
        }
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
        info = (litryn_live_format_info){.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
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
                s->post = post;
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

litryn_result litryn_live_paragraph_style(litryn_live_session *s,
                                          litryn_live_format_selection selected, const char *name,
                                          litryn_live_format_info *info, litryn_live_update *update,
                                          litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, name, true, NULL, info, update, post);
}

static litryn_result paragraph_kind(litryn_live_session *, litryn_live_format_selection,
                                    litryn_live_paragraph_kind, unsigned level, bool compact,
                                    const paragraph_header *, bool *several, bool apply,
                                    litryn_live_format_info *, litryn_live_update *,
                                    litryn_authored_edit_post_selection *);

litryn_result litryn_live_paragraph_composition(litryn_live_session *s,
                                                litryn_live_format_selection selected,
                                                litryn_live_composition_change change,
                                                litryn_live_format_info *info,
                                                litryn_live_update *update,
                                                litryn_authored_edit_post_selection *post)
{
    const paragraph_header header = {.composition = &change};
    bool several = false;
    const litryn_result r = paragraph_kind(s, selected, LITRYN_LIVE_KIND_HEADING, 1, false, &header,
                                           &several, true, info, update, post);
    return r != LITRYN_OK || several ? r
                                     : format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG,
                                                        true, LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL,
                                                        true, &header, info, update, post);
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
    bool several = false;
    const litryn_result r = fields->action == LITRYN_LIVE_PARAGRAPH_SET
                                ? paragraph_kind(s, selected, LITRYN_LIVE_KIND_HEADING, 1, false,
                                                 &header, &several, true, info, update, post)
                                : LITRYN_OK;
    return r != LITRYN_OK || several ? r
                                     : format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG,
                                                        true, LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL,
                                                        true, &header, info, update, post);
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

/* What every paragraph a selection touches becomes (litryn_live_paragraph_kind_apply): each part
 * proved and planned through its own paragraph's scope, as a paragraph style is
 * (format_planned's `header`), then one transaction. A heading is planned paragraph by paragraph;
 * a list or a quote is written round the bytes the paragraphs stand in (paragraph_extent), a list's
 * items one to a line, the line endings between them its own. */
static litryn_result paragraph_kind(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_live_paragraph_kind kind, unsigned level, bool compact,
                                    const paragraph_header *given, bool *several, bool apply,
                                    litryn_live_format_info *out_info,
                                    litryn_live_update *out_update,
                                    litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post || kind > LITRYN_LIVE_KIND_QUOTE ||
        (kind == LITRYN_LIVE_KIND_HEADING && (level < 1 || level > 6)))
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
    if (given)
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
    r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&offsets, s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&extents, s->allocator, sizeof(format_collect),
                                            _Alignof(format_collect))
                       : r;
    bool all = true; /* Every paragraph already is what is asked. */
    bool refused = false;
    size_t planned = 0; /* Paragraphs with text. */
    for (size_t p = from; r == LITRYN_OK && !refused && p <= to; ++p)
    {
        /* A paragraph without text of its own (a blank line, an object's line) is passed by. */
        native_selection probe = proof;
        const litryn_result proved = paragraph_selection(&probe, p);
        if (proved == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            continue;
        }
        r = proved;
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
        r = r == LITRYN_OK ? format_planned(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, true, &header,
                                            &collect, NULL, &got, &unused, &left)
                           : r;
        if (r == LITRYN_OK && !got.set_on)
        {
            refused = true;
            info.reason = got.reason ? got.reason : LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
        else if (r == LITRYN_OK)
        {
            ++planned;
            all &=
                given || kind == LITRYN_LIVE_KIND_HEADING
                    ? got.state == LITRYN_LIVE_FORMAT_ON
                    : collect.core == LITRYN_AUTHORED_CORE_ITEM && kind != LITRYN_LIVE_KIND_QUOTE;
            r = given || kind == LITRYN_LIVE_KIND_HEADING
                    ? LITRYN_OK
                    : litryn_vector_append(&extents, &collect, 1);
        }
    }
    const format_collect *e = extents.data;
    const size_t count = extents.length;
    const char *eol = s->policy.line_ending == LITRYN_AUTHORED_EDIT_LINE_CRLF ? "\r\n" : "\n";
    if (r == LITRYN_OK && !refused && !given && kind != LITRYN_LIVE_KIND_HEADING && count && !all)
    {
        /* An item, a cell or a caption takes no list or quote round it alone. */
        for (size_t i = 0; i < count && !refused; ++i)
        {
            refused = e[i].core == LITRYN_AUTHORED_CORE_ITEM ||
                      e[i].core == LITRYN_AUTHORED_CORE_CELL ||
                      e[i].core == LITRYN_AUTHORED_CORE_CAPTION ||
                      (i && e[i].extent[0] < e[i - 1].extent[1]);
        }
        info.reason = refused ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : info.reason;
        const bool list = kind != LITRYN_LIVE_KIND_QUOTE;
        const char *open = kind == LITRYN_LIVE_KIND_QUOTE  ? "\\quote{"
                           : kind == LITRYN_LIVE_KIND_LIST ? "\\list{"
                                                           : "\\list(kind: numbered){";
        for (size_t i = 0; r == LITRYN_OK && !refused && i < count; ++i)
        {
            const char *closer[] = {e[i].comment ? eol : "", "}"};
            if (!i)
            {
                const char *parts[] = {open, list ? eol : "", list ? "\\item{" : ""};
                r = kind_edit(e[0].extent[0], 0, parts, 3, &edits, &bytes, &offsets);
            }
            /* Between two items: the spaces and line endings between their paragraphs become one
             * line ending; anything else there (a comment line) stays, between the items. */
            bool plain = true;
            for (size_t at = e[i].extent[1];
                 r == LITRYN_OK && plain && list && i + 1 < count && at < e[i + 1].extent[0]; ++at)
            {
                unsigned char byte;
                r = litryn_source_copy(s->source, s->state.revision, at, 1, &byte);
                plain = byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
            }
            if (r == LITRYN_OK && list && i + 1 < count && plain)
            {
                const char *parts[] = {closer[0], closer[1], eol, "\\item{"};
                r = kind_edit(e[i].extent[1], e[i + 1].extent[0] - e[i].extent[1], parts, 4, &edits,
                              &bytes, &offsets);
            }
            else if (r == LITRYN_OK && list && i + 1 < count)
            {
                const char *close[] = {closer[0], closer[1]};
                const char *item[] = {"\\item{"};
                r = kind_edit(e[i].extent[1], 0, close, 2, &edits, &bytes, &offsets);
                r = r == LITRYN_OK
                        ? kind_edit(e[i + 1].extent[0], 0, item, 1, &edits, &bytes, &offsets)
                        : r;
            }
            if (r == LITRYN_OK && i + 1 == count)
            {
                const char *parts[] = {closer[0], closer[1], list ? eol : "", list ? "}" : ""};
                r = kind_edit(e[i].extent[1], 0, parts, 4, &edits, &bytes, &offsets);
            }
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
            /* The selection kept on the text it held; a caret in Source stays where it was. */
            const size_t start = probed ? selected.source.start : reach.selection.start;
            const size_t end = start + (probed ? 0 : reach.selection.length);
            const size_t moved = kind_moved(all_edits, edits.length, start, true);
            post = (litryn_authored_edit_post_selection){
                .start = moved,
                .length = kind_moved(all_edits, edits.length, end, false) - moved,
                .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
            r = litryn_live_apply(s, s->state.epoch, s->state.revision, all_edits, edits.length,
                                  &update);
            if (r == LITRYN_OK && update.committed)
            {
                post.source_id = proof.owner->edits.identity.source_id;
                post.revision = s->state.revision;
                s->post = post;
            }
        }
    }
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

litryn_result litryn_live_paragraph_kind_apply(
    litryn_live_session *s, litryn_live_format_selection selected, litryn_live_paragraph_kind kind,
    unsigned level, bool compact, bool apply, litryn_live_format_info *info,
    litryn_live_update *update, litryn_authored_edit_post_selection *post)
{
    return paragraph_kind(s, selected, kind, level, compact, NULL, NULL, apply, info, update, post);
}
