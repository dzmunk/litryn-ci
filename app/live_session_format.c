/* Formatting and paragraph styles applied to a visual selection (EDITING "Formatting"). */
#include "authored_plan.h"
#include "command_names.h"
#include "edit_general.h"
#include "list_level.h"
#include "live_session_opened.h"
#include "live_session_text_formats.h"
#include "source_change.h"
#include "source_form.h"
#include <stdlib.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

/* The stop furthest to one side of those read, `id` SIZE_MAX before the first. */
typedef struct end_stop
{
    size_t id, target, logical, position;
} end_stop;

/* A paragraph's first and last stops, and those of its Texts alone. */
typedef struct paragraph_ends
{
    end_stop any[2], text[2];
} paragraph_ends;

/* Reads a stop into the end of `side`, 0 the first and 1 the last: by its logical position and then
 * its source's, or by its source's alone; of two at one place the one first in the index. */
static void end_read(end_stop *ends, size_t side, const end_stop *stop, bool logical)
{
    end_stop *const end = &ends[side];
    const bool level = !logical || stop->logical == end->logical;
    const bool further = level && stop->position == end->position ? stop->id < end->id
                         : level ? (stop->position > end->position) == (side != 0)
                                 : (stop->logical > end->logical) == (side != 0);
    if (end->id == SIZE_MAX || further)
    {
        *end = *stop;
    }
}

/* Reads the stops of one of paragraph `index`'s targets. */
static litryn_result target_ends(const native_selection *proof, size_t index, size_t target,
                                 litryn_native_edit_source_reader *sources, paragraph_ends *ends)
{
    const litryn_native_edit *const geometry = proof->index;
    if (litryn_live_selection_paragraph(proof, target) != index)
    {
        return LITRYN_OK;
    }
    const bool text = litryn_forward_target_at(&proof->owner->edits, NULL, target).kind ==
                      LITRYN_FORWARD_TARGET_TEXT;
    litryn_native_edit_view descriptors;
    TRY(litryn_native_edit_get(geometry, &descriptors));
    size_t place;
    size_t past;
    litryn_native_edit_target_cells(geometry, proof->index_target + target, &place, &past);
    for (; place < past; ++place)
    {
        const size_t at = litryn_native_edit_target_cell(geometry, place);
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read_cell(geometry, at, &cell));
        for (size_t right = 0; right < 2; ++right)
        {
            /* Suppressed wrap spaces and source breaks cover bytes but deliberately
             * have no caret stops. Singleton markers expose just their proved side, a broken
             * formula's pieces its start where it starts. */
            if (!litryn_native_edit_has_stop(&cell, right != 0))
            {
                continue;
            }
            litryn_native_scene_ref own = {.local = 2 * at + right};
            litryn_native_edit_stop stop;
            litryn_native_edit_source source;
            TRY(litryn_native_edit_stop_get(geometry, descriptors.identity, own.local, &stop));
            if (proof->scene)
            {
                TRY(litryn_native_scene_stop(proof->scene, descriptors.identity, own.local, &own));
            }
            TRY(litryn_native_edit_source_read(sources, own.local, &source));
            const end_stop read = {own.local, target, stop.logical, source.position};
            for (size_t side = 0; side < 2; ++side)
            {
                end_read(ends->any, side, &read, true);
                if (text)
                {
                    end_read(ends->text, side, &read, false);
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Whether paragraph `index` stands in a note a command makes of what it is given. */
static bool note_made(const litryn_evaluated_snapshot *view, size_t index)
{
    litryn_typography_cursor contexts = {0};
    const size_t note = litryn_typography_note_round(
        view->contexts, &contexts, litryn_text_paragraph_get(&view->records, index).context, false);
    return note != LITRYN_TYPOGRAPHY_NONE && litryn_evaluated_context(view, note)->note.held;
}

/* The bytes `whole` of the document's call that wrote what `m` shows, where that makes it a part of
 * the call's line; INVALID_ARGUMENT for any other text. */
static litryn_result written_call(litryn_live_session *s, const litryn_evaluated_snapshot *view,
                                  const litryn_evaluated_mapping *m, size_t whole[2])
{
    litryn_content_cursor at = {0};
    if (m->source.owner.domain != LITRYN_FLOW_GENERATED || m->placed.component == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t number =
        litryn_content_component_at(view->records.chunks, &at, m->placed.component).call;
    const litryn_content_call call = litryn_content_call_at(view->records.chunks, &at, number);
    bool in_line = false;
    TRY(call.whole.source_entry ? LITRYN_OK
                                : litryn_live_call_in_line(s, call.invocation, &in_line));
    whole[0] = call.whole.start;
    whole[1] = call.whole.start + call.whole.length;
    return in_line ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A paragraph intention may begin at a caret. The current native stops of the paragraph's own
 * targets locate its endpoints, or the calls that wrote text before or after them; the forwarding
 * authority and what plans the change independently prove the entire editable paragraph.
 * Missing/ambiguous boundaries refuse. */
static litryn_result paragraph_selection(litryn_live_session *s, native_selection *proof,
                                         size_t index)
{
    if (index >= proof->view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&proof->view.records, index);
    const litryn_forward_targets *const targets = &proof->owner->edits;
    const litryn_native_edit_capture *const capture = &proof->owner->interaction;
    litryn_native_edit_view descriptors;
    TRY(litryn_native_edit_get(capture->geometry, &descriptors));
    if (descriptors.count > SIZE_MAX / 2 || capture->stop_count != descriptors.count * 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_edit_source_reader sources = {.capture = capture};
    const end_stop none = {.id = SIZE_MAX, .target = SIZE_MAX};
    paragraph_ends ends = {{none, none}, {none, none}};
    size_t held[2];
    if (litryn_live_targets_within(targets, p.logical_start, p.logical_start + p.logical_length,
                                   held))
    {
        for (size_t target = held[0]; target <= held[1]; ++target)
        {
            TRY(target_ends(proof, index, target, &sources, &ends));
        }
    }
    const size_t blank = litryn_forward_paragraph_target(targets, NULL, index);
    if (blank != SIZE_MAX)
    {
        TRY(target_ends(proof, index, blank, &sources, &ends));
    }
    /* The paragraph's first and last stops, if it has any. */
    const end_stop *left = &ends.any[0];
    const end_stop *right = &ends.any[1];
    const bool stops = left->id != SIZE_MAX;
    if ((stops && right->position <= left->position) || p.context >= proof->view.context_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t start = stops ? left->position : SIZE_MAX;
    size_t end = stops ? right->position : 0;
    /* They lie at its logical edges, but for the label its own scope generates at its start, which
     * takes no caret (a caption's or a numbered heading's, mapped to that scope itself), and for
     * what commands wrote there: its text starts and ends with their calls then. */
    const size_t scope = litryn_evaluated_scope(&proof->view, p.context);
    const size_t past = p.logical_start + p.logical_length;
    const size_t reached[2] = {stops ? left->logical : past,
                               stops ? right->logical : p.logical_start};
    litryn_evaluated_mapping_cursor mappings = {0};
    for (size_t j = 0; (reached[0] != p.logical_start || reached[1] != past) && j < p.mapping_count;
         ++j)
    {
        const litryn_evaluated_mapping m =
            litryn_evaluated_mapping_at(&proof->view, &mappings, p.first_mapping + j);
        const bool before = m.source.logical_start < reached[0];
        const bool after = m.source.logical_start + m.source.logical_length > reached[1];
        if (m.source.logical_length && (before ? !scope || m.source.context != scope : after))
        {
            size_t whole[2];
            TRY(note_made(&proof->view, index) ? LITRYN_ERROR_INVALID_ARGUMENT
                                               : written_call(s, &proof->view, &m, whole));
            start = before && whole[0] < start ? whole[0] : start;
            end = after && whole[1] > end ? whole[1] : end;
        }
    }
    if (start >= end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (ends.text[1].id == SIZE_MAX || ends.text[1].position != end)
    {
        /* What follows an object or a call on a line of its own is past that line's ending. */
        unsigned endings;
        TRY(litryn_form_blanks(s->source, s->state.revision, end, -1, start, &end, &endings));
    }
    proof->paragraph_start = start;
    proof->paragraph_end = end;
    /* A paragraph starting or ending with an inline object (a field, say) is selected by its
     * Texts: from its first Text's first stop to its last Text's last (the style or composition
     * change is the whole paragraph's either way). */
    if (ends.text[0].id != SIZE_MAX && ends.text[1].position > ends.text[0].position)
    {
        left = &ends.text[0];
        right = &ends.text[1];
    }
    proof->source = (litryn_authored_edit_selection){
        stops ? left->position : start, stops ? right->position - left->position : 0,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    proof->first_target = left->target;
    proof->last_target = right->target;
    proof->logical = p.logical_start;
    proof->logical_length = p.logical_length;
    proof->cross_target = left->target != right->target;
    return LITRYN_OK;
}

/* The scope one paragraph's changes are written in: `call`, the command whose body is its own, and
 * the `style` that one names, null and "" for none; else `around`, the style of the scope it
 * stands in with others. `bare_cell`: all a bare table cell's text, whose scope is a new \\cell.
 * `core`, the construct that is: a cell for a bare one, none for no scope of its own. */
typedef struct own_scope
{
    litryn_authored_handle call;
    litryn_authored_core_form core;
    const char *style, *around;
    bool bare_cell;
} own_scope;

/* What a change of a paragraph writes by its own scope, or by one it is given (scope_plan_make):
 * the edits of that scope's options, their bytes in `bytes`, or what `opens` a new one there; a
 * style's declaration changed with it (`extra`, its bytes in `extra_bytes`); or, `decided`, why
 * nothing is written. */
typedef struct scope_plan
{
    litryn_authored_paragraph_header header;
    litryn_vector bytes;
    const char *closes; /* What closes it again. */
    bool opens;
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
        litryn_authored_core_form core;
        r = kind_core(s, scope, &core);
        if (r != LITRYN_OK || !litryn_composition_scope_takes(core))
        {
            scope_plan_decide(out, LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                              LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE);
            return r;
        }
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
    out->opens = true;
    return r == LITRYN_OK ? litryn_form_put(&out->bytes, "{", 1) : r;
}

/* A change of a paragraph's own scope's options: one composition field, or its own fields; or what
 * the paragraph becomes, a heading of level `heading`, or, `extent`, only the bytes that a quote is
 * written round, or a `list` (paragraph_kind). */
typedef struct paragraph_header
{
    const litryn_live_composition_change *composition;
    const litryn_live_paragraph_fields *fields;
    unsigned heading;
    bool extent, list;
    bool compact; /* A heading's new option spelled `level:2`, else `level: 2`. */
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
            const litryn_option_change change = {.name = own[i].name,
                                                 .part = part[k].name,
                                                 .spelling = bytes + at[options->length + k],
                                                 .length = part[k].value.length};
            r = part[k].name[0] ? litryn_vector_append(styled, &change, 1)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && to_style && !split)
        {
            const litryn_option_change change = {
                .name = own[i].name, .spelling = bytes + at[i], .length = own[i].value.length};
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
        r = litryn_live_publishing(s, &graph);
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
    litryn_result r = litryn_live_publishing(s, &graph);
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
    litryn_result r = litryn_form_list(document_authored(s), scope, &list);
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
    litryn_spelling value;
    litryn_spelling planned;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&planned, s->allocator);
    char *room = NULL;
    const size_t capacity = 4 * f->length + 2048;
    r = f->length ? litryn_spelling_append(&value, f->spelling, f->length) : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_spelling_extend(&planned, capacity, &room) : r;
    litryn_publishing_report graph = {0};
    r = r == LITRYN_OK ? litryn_live_publishing(s, &graph) : r;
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

/* Room for any built-in command's name: every name's length summed, from the one table. */
#define NAME_ROOM(name, subject) name "\0"

enum
{
    COMMAND_ROOM = sizeof("" LITRYN_BUILT_IN_COMMANDS(NAME_ROOM))
};

#undef NAME_ROOM

/* The name the command `call` is written with; "" for a qualified one, or one longer than every
 * built-in name: none of them. */
static litryn_result command_name(const litryn_live_session *s, litryn_source_id source_id,
                                  litryn_authored_handle call, char out[COMMAND_ROOM])
{
    const litryn_authored_result *authored = document_authored(s);
    litryn_authored_name name;
    litryn_authored_origin spelled;
    size_t segments;
    *out = 0;
    TRY(litryn_authored_result_name(authored, call, &name));
    TRY(litryn_authored_result_name_segment_count(authored, name, &segments));
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(authored, name, 0, &spelled));
    if (spelled.length < COMMAND_ROOM)
    {
        TRY(litryn_authored_result_copy_origin(authored, &spelled, source_id, s->source, out));
        out[spelled.length] = 0;
    }
    return LITRYN_OK;
}

/* Whether the command of `scope` takes its style as its subject (`\\block(name){…}`), as
 * litryn_command_subject names it; a command whose subject is not `style:` takes the option. */
static litryn_result style_is_subject(litryn_live_session *s, litryn_source_id source_id,
                                      litryn_authored_handle scope, bool *out)
{
    char name[COMMAND_ROOM];
    *out = false;
    TRY(command_name(s, source_id, scope, name));
    const char *const subject =
        *name ? litryn_command_subject((const unsigned char *)name, strlen(name)) : NULL;
    *out = subject && !strcmp(subject, "style");
    return LITRYN_OK;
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

/* litryn_form_blanks in the session's source. */
static litryn_result kind_spaces(const litryn_live_session *s, size_t at, int step, size_t limit,
                                 size_t *out, unsigned *endings)
{
    return litryn_form_blanks(s->source, s->state.revision, at, step, limit, out, endings);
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
        out->opens = true;
        return paragraph_opening(&out->bytes, cell, cell ? NULL : named, &style, 1, false);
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
    r = r == LITRYN_OK ? litryn_form_list(document_authored(s), scope, &list) : r;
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
        /* A new one goes first among the options. */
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
            {.name = "stroke",
             .spelling = (const unsigned char *)(on ? "black" : "none"),
             .length = on ? 5u : 4u},
            {.name = "fill", .spelling = (const unsigned char *)"none", .length = 4}};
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
        if (r == LITRYN_OK && scoped)
        {
            r = litryn_options_edge_side(
                s->source, source_id, s->state.revision, document_authored(s), scope, "inset",
                f->side - 1, f->length ? f->spelling : NULL, f->length, f->compact, &sided, &set);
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
        out->opens = true;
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

/* One paragraph's part of a change (paragraph_planned), its edits collected in `into`. */
typedef struct format_collect
{
    litryn_source_change *into;
    /* The paragraph's index in its story's evaluated text; with an `extent` header, what is written
     * round it goes round these bytes, another paragraph going on right up to them on the sides it
     * is `beside`, and its own scope's kind (collect_placed). */
    size_t paragraph;
    size_t extent[2];
    bool beside[2];
    bool apart; /* What is written round it cannot go on from the one before. */
    bool bare;  /* It is a bare cell's: a \\cell is written round it first. */
    litryn_authored_core_form core;
} format_collect;

static void collect_placed(const litryn_general_paragraph *place, format_collect *out)
{
    out->extent[0] = place->start;
    out->extent[1] = place->end;
    out->beside[0] = place->beside[0] >= LITRYN_GENERAL_BESIDE_WITHIN;
    out->beside[1] = place->beside[1] >= LITRYN_GENERAL_BESIDE_WITHIN;
}

/* An edit inserting `parts`, one after another, collected. */
static litryn_result kind_edit(size_t start, size_t length, const char *const *parts, size_t count,
                               litryn_source_change *out)
{
    const size_t at = out->bytes.length;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(&out->bytes, parts[i], strlen(parts[i]));
    }
    return r == LITRYN_OK ? litryn_source_change_add_written(
                                out,
                                (litryn_source_edit){.start = start,
                                                     .delete_length = length,
                                                     .insert_length = out->bytes.length - at},
                                at)
                          : r;
}

/* The paragraph at `at`, a block's call, kept one of its own beside the text right before it
 * (`step` -1) or after it (1) once what may stand inside a paragraph is written round it there. */
static litryn_result kind_parting(const litryn_live_session *s, size_t at, int step,
                                  litryn_source_change *out)
{
    litryn_vector lines;
    size_t from = at;
    size_t until = at;
    litryn_result r = litryn_vector_init(&lines, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_parting(s->source, s->state.revision, s->allocator, at, step,
                                             2, &lines, &from, &until)
                       : r;
    if (r == LITRYN_OK && lines.length)
    {
        r = litryn_source_change_add(out, (litryn_source_edit){.start = from,
                                                               .delete_length = until - from,
                                                               .insert = lines.data,
                                                               .insert_length = lines.length});
    }
    litryn_vector_destroy(&lines);
    return r;
}

/* Where a position of the source stands once `edits` (ascending, disjoint) are made: after what
 * they insert at it when `after`, but before a backslash written there for the text it begins, else
 * before it. */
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
        const unsigned char *const insert = e->insert;
        const bool escape = e->start + e->delete_length == at && e->insert_length && insert &&
                            insert[e->insert_length - 1] == '\\';
        moved += (long long)e->insert_length - (long long)e->delete_length - escape;
    }
    return (size_t)((long long)at + moved);
}

/* The collected edits complete, in the source's order: a nested list's lie between those of the
 * list round it, and a style's declaration may stand before the paragraph or after it. */
static litryn_result change_finished(const litryn_live_session *s, litryn_source_change *change)
{
    litryn_source_change_order(change);
    return litryn_source_change_finish(change, s->allocator, s->source, s->state.revision,
                                       s->syntax, document_authored(s));
}

/* Collected edits made in one transaction, the selection `kept` on the text it held: its start
 * after what is written there, or, `ending`, before it as a caret at its paragraph's end stands.
 * With `opened` they are the general edit's, complete, and open the groups of prose they write in.
 * Nothing is made, and `info` says so, where the source they make does not parse or `fields` does
 * not admit it. */
static litryn_result change_made(litryn_live_session *s, litryn_source_id id,
                                 const litryn_live_paragraph_fields *fields,
                                 litryn_source_change *change, bool opened,
                                 litryn_authored_edit_selection kept, bool ending,
                                 litryn_live_format_info *info, litryn_live_update *update,
                                 litryn_authored_edit_post_selection *post)
{
    litryn_result r = opened ? LITRYN_OK : change_finished(s, change);
    const litryn_source_edit *const edits = change->edits.data;
    const size_t count = change->edits.length;
    const size_t start = kind_moved(edits, count, kept.start, !ending);
    const size_t end =
        kept.length ? kind_moved(edits, count, kept.start + kept.length, false) : start;
    litryn_authored_edit_post_selection held = {.source_id = id,
                                                .start = start,
                                                .length = end - start,
                                                .start_affinity = kept.start_affinity,
                                                .end_affinity = kept.end_affinity};
    bool admitted = false;
    r = r == LITRYN_OK
            ? litryn_live_change_apply(s, fields, edits, count, opened, &admitted, update, &held)
            : r;
    if (r != LITRYN_OK || !admitted)
    {
        *info = (litryn_live_format_info){.reason =
                                              LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY};
    }
    *post = update->committed ? held : *post;
    return r;
}

/* Whether a paragraph whose own scope is a `core` (own_scope) can be made `kind`, which the change
 * and the reading of what it can be made both ask: a caption stays one, and code and an equation
 * are no headings. */
static bool kind_takes(litryn_live_paragraph_kind kind, litryn_authored_core_form core)
{
    return core != LITRYN_AUTHORED_CORE_CAPTION &&
           (kind != LITRYN_LIVE_KIND_HEADING ||
            (core != LITRYN_AUTHORED_CORE_LISTING && core != LITRYN_AUTHORED_CORE_EQUATION));
}

/* Whether a list or a quote is written inside a paragraph's own scope, a `core`, as a heading
 * always is, which its \\block passes its properties: an item and a cell stay what they are. */
static bool kind_inside(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_CELL;
}

/* A paragraph made a heading of `level` (paragraph_kind): a heading's `level:` changed (level 1,
 * the default, removed), or `\\heading{…}` written round one that is none and can be one
 * (kind_takes). NOOP where it already is one of that level. */
static litryn_result heading_scope_plan(litryn_live_session *s, litryn_source_id id,
                                        const own_scope *own, unsigned level, bool compact,
                                        scope_plan *out)
{
    if (!kind_takes(LITRYN_LIVE_KIND_HEADING, own->core))
    {
        scope_plan_decide(out, LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                          LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY);
        return LITRYN_OK;
    }
    const unsigned char digit = (unsigned char)('0' + level);
    const litryn_option_change change = {
        .name = "level", .spelling = level == 1 ? NULL : &digit, .length = level == 1 ? 0 : 1};
    litryn_result r = LITRYN_OK;
    if (own->core == LITRYN_AUTHORED_CORE_HEADING)
    {
        r = scope_options(s, id, own->call, NULL, &change, 1, compact, out);
        if (r == LITRYN_OK && !out->header.count)
        {
            scope_plan_decide(out, LITRYN_AUTHORED_EDIT_NOOP, LITRYN_AUTHORED_EDIT_CAPABLE);
        }
        return r;
    }
    /* `\\heading(level: 2){`, `level:2` when the source is written compact; in a \\cell of its own
     * for a bare cell. */
    const char spelled[] = {(char)digit, 0};
    const char *pieces[] = {own->bare_cell ? "\\cell{" : "",
                            "\\heading",
                            "(level",
                            litryn_form_colon(compact),
                            spelled,
                            ")",
                            "{"};
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(pieces) / sizeof(*pieces); ++i)
    {
        const bool option = i > 1 && i < 6;
        r = option && level == 1 ? r : litryn_form_put(&out->bytes, pieces[i], strlen(pieces[i]));
    }
    out->opens = true;
    out->closes = own->bare_cell ? "}}" : "}";
    return r;
}

/* The change asked of a paragraph by its `own` scope: `named` a style, else what `header` asks.
 * Released by scope_plan_release, whatever it returns. */
static litryn_result scope_plan_make(litryn_live_session *s, litryn_source_id id,
                                     const own_scope *own, const char *named,
                                     const paragraph_header *header, scope_plan *out)
{
    const litryn_authored_handle scope = own->call;
    const bool cell = own->bare_cell;
    *out = (scope_plan){.closes = "}", .capability = LITRYN_AUTHORED_EDIT_CAPABLE};
    litryn_result r = litryn_vector_init(&out->bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&out->extra_bytes, s->allocator, 1, 1) : r;
    return r != LITRYN_OK    ? r
           : !header         ? style_scope_plan(s, id, scope, named, cell, out)
           : header->heading ? heading_scope_plan(s, id, own, header->heading, header->compact, out)
           : header->composition
               ? composition_scope_plan(s, id, scope, header->composition, cell, out)
               : fields_scope_plan(s, id, scope, own->style, header->fields, cell, out);
}

static void scope_plan_release(scope_plan *plan)
{
    litryn_vector_destroy(&plan->extra_bytes);
    litryn_vector_destroy(&plan->bytes);
}

/* Where what is written round paragraph `index` opens and closes: round the call `scope` it is all
 * the text of, if one is given, else round its text [text[0], text[1]) in the body that holds it.
 * Text is `beside` it only where that call ends the paragraph it stands in, as a heading does: one
 * goes on after a \\quote (LANGUAGE "Blocks inside a paragraph"). */
static litryn_result paragraph_place(const litryn_live_session *s,
                                     const litryn_evaluated_snapshot *view, size_t index,
                                     litryn_authored_handle scope, const size_t text[2],
                                     litryn_general_paragraph *out)
{
    litryn_authored_origin whole = {.start = text[0], .length = text[1] - text[0]};
    const bool scoped = litryn_authored_handle_is_valid(scope);
    TRY(scoped ? litryn_edit_node_whole(document_authored(s), scope, &whole) : LITRYN_OK);
    TRY(whole.source_entry ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK);
    TRY(litryn_general_edit_paragraph(s->source, s->state.revision, s->syntax, whole.start,
                                      whole.start + whole.length, out));
    size_t at = scoped ? litryn_text_paragraph_get(&view->records, index).context : 0;
    const litryn_typography_context *c = litryn_evaluated_context(view, at);
    while (c && at && !litryn_authored_handle_equal(c->owner, scope))
    {
        at = litryn_typography_parent(view->contexts, c, at);
        c = litryn_evaluated_context(view, at);
    }
    for (unsigned side = 0; side < 2 && c && at && c->inner_block; ++side)
    {
        out->beside[side] = LITRYN_GENERAL_BESIDE_NONE;
    }
    return LITRYN_OK;
}

/* The \\verbatim whose whole text `selection` takes, `proved` the text it stands in, in *out; null
 * where it takes a part of one, or other text. */
static litryn_result whole_listing(litryn_live_session *s, const native_selection *proved,
                                   litryn_authored_edit_selection selection,
                                   litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    native_selection proof = *proved;
    const litryn_evaluated_snapshot *const view = &proof.view;
    const size_t index = litryn_live_selection_paragraph(&proof, proof.first_target);
    if (index == SIZE_MAX || litryn_live_selection_paragraph(&proof, proof.last_target) != index)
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
    r = paragraph_selection(s, &proof, index);
    if (r == LITRYN_OK && selection.start <= proof.source.start &&
        selection.start + selection.length >= proof.source.start + proof.source.length)
    {
        *out = own->owner;
    }
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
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

litryn_result litryn_live_own_scope_get(litryn_live_session *s, const native_selection *proof,
                                        size_t index, litryn_live_own_scope *out)
{
    const litryn_evaluated_snapshot *const view = &proof->view;
    *out = (litryn_live_own_scope){0};
    const size_t context = litryn_text_paragraph_get(&view->records, index).context;
    const litryn_typography_context *const c = litryn_evaluated_context(view, context);
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t scope = litryn_typography_scope(view->contexts, c, context);
    litryn_result r = litryn_live_written_scope(s, view, &scope);
    const litryn_typography_context *const written =
        r == LITRYN_OK && scope ? litryn_evaluated_context(view, scope) : NULL;
    out->scope = scope;
    if (!written || written->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_is_valid(written->owner))
    {
        return r; /* The text's own, or a scope a script made. */
    }
    bool shared = false;
    r = kind_core(s, written->owner, &out->core);
    r = r == LITRYN_OK
            ? litryn_live_scope_shared(s, proof->owner->edits.identity.source_id, view, index,
                                       scope, out->core == LITRYN_AUTHORED_CORE_ROW, &shared)
            : r;
    out->own = !shared && !litryn_authored_core_note(out->core);
    return r;
}

/* The own scope of paragraph `index`, whose text `content` holds the changes of: a scope round that
 * Content is not the text's, and what is written for the text is written inside it. */
static litryn_result own_scope_get(litryn_live_session *s, const native_selection *proof,
                                   size_t index, litryn_authored_handle content, own_scope *out)
{
    const litryn_evaluated_snapshot *const view = &proof->view;
    *out = (own_scope){.call = litryn_authored_handle_null(), .style = "", .around = ""};
    litryn_live_own_scope nearest;
    TRY(litryn_live_own_scope_get(s, proof, index, &nearest));
    if (!nearest.scope)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *const written = litryn_evaluated_context(view, nearest.scope);
    if (!written ||
        litryn_typography_scope(view->contexts, written, nearest.scope) != nearest.scope ||
        written->identity.domain != LITRYN_FLOW_AUTHORED ||
        !litryn_authored_handle_is_valid(written->owner))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool own = nearest.own;
    if (own)
    {
        litryn_authored_origin whole;
        litryn_authored_origin body;
        TRY(litryn_edit_node_whole(document_authored(s), written->owner, &whole));
        TRY(litryn_edit_node_whole(document_authored(s), content, &body));
        own = whole.source_entry || body.source_entry || whole.start >= body.start;
    }
    if (!own)
    {
        /* A change inserts a new scope round this paragraph inside that body, as where there is
         * none, and the rest there keeps its settings; the scope's own style is a no-op, as an
         * equal reference is. */
        out->around = written->paragraph_style;
        return LITRYN_OK;
    }
    /* A bare cell's paragraph stands in its row's scope (LANGUAGE §8: the row's text between
     * `|`s): its own is the \\cell written round it. */
    out->bare_cell = nearest.core == LITRYN_AUTHORED_CORE_ROW;
    /* This copied handle locates the scope; it grants no permission. The source planner must prove
     * the entire wrapper lies within the original native forwarding/story authority. */
    out->call = out->bare_cell ? out->call : written->owner;
    out->core = out->bare_cell ? LITRYN_AUTHORED_CORE_CELL : nearest.core;
    out->style = written->paragraph_style;
    return LITRYN_OK;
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
static litryn_result box_problem(const litryn_evaluated_snapshot *view, size_t index,
                                 const own_scope *own, unsigned *problem)
{
    const bool scoped = litryn_authored_handle_is_valid(own->call);
    size_t at = litryn_text_paragraph_get(&view->records, index).context;
    *problem = 0;
    if (own->core == LITRYN_AUTHORED_CORE_CELL)
    {
        return LITRYN_OK;
    }
    /* The context that scope stands in: the paragraph's own for a new one. */
    const litryn_typography_context *c = litryn_evaluated_context(view, at);
    for (bool within = !scoped; c && at && !within; c = litryn_evaluated_context(view, at))
    {
        within = litryn_authored_handle_equal(c->owner, own->call);
        at = litryn_typography_parent(view->contexts, c, at);
    }
    if (!c)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_typography_cursor contexts = {0};
    const bool noted =
        litryn_typography_note_round(view->contexts, &contexts, at, true) != LITRYN_TYPOGRAPHY_NONE;
    *problem = noted ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_NOTE_BOX
               : c->paragraph_defaults->box
                   ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_MISPLACED
                   : 0;
    return LITRYN_OK;
}

/* The problem what `header` asks of paragraph `index`, its scope `own`, would be, zero for none: a
 * box's (box_problem), or, in a turned table cell, that of a list, and of a drop cap in one turned
 * a quarter (LANGUAGE "Turned cells"). */
static litryn_result header_problem(const litryn_evaluated_snapshot *view, size_t index,
                                    const own_scope *own, const paragraph_header *header,
                                    unsigned *problem)
{
    const litryn_live_paragraph_fields *const f = header ? header->fields : NULL;
    const bool cap =
        f && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->length && !strcmp(f->name, "drop-cap");
    const bool list = header && header->list;
    litryn_typography_cursor contexts = {0};
    const unsigned turn = cap || list ? litryn_live_cell_turn(view, &contexts, index) : 0;
    *problem = litryn_cell_turns(turn, list, cap)
                   ? 0
                   : LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_CELL_TURN;
    return draws_box(header) ? box_problem(view, index, own, problem) : LITRYN_OK;
}

litryn_result litryn_live_style_named(litryn_live_session *s, litryn_source_id id,
                                      const char *named)
{
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_live_publishing(s, &graph);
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

/* One paragraph whose text may be changed, whatever is asked of it: its Texts selected
 * (paragraph_selection), the bytes its changes stay in and those of its text, with the objects at
 * its edges and the calls its words are given to, and the scope its own changes are written in, for
 * a \\verbatim taken whole (`listed`) that command's own options. Not `found`: it has no text of
 * its own, or it starts or ends in one a declared command wrote. */
typedef struct paragraph_proved
{
    native_selection proof;
    litryn_authored_origin held;
    size_t text[2];
    own_scope own;
    bool listed, found;
} paragraph_proved;

/* The Content paragraph `index` is changed in at one end of its text, *text, which is moved out of
 * the calls its words there are given to (litryn_live_words_round), but for a note's. */
static litryn_result paragraph_end(litryn_live_session *s, const native_selection *proof,
                                   size_t index, bool after, size_t *text,
                                   litryn_authored_handle *content)
{
    const litryn_authored_result *const authored = document_authored(s);
    const litryn_forward_targets *const targets = &proof->owner->edits;
    const size_t target = after ? proof->last_target : proof->first_target;
    *content = litryn_authored_handle_null();
    if (target != SIZE_MAX)
    {
        litryn_forward_range_authority authority = {0};
        litryn_authored_origin whole;
        TRY(litryn_forward_range_authority_get(targets,
                                               litryn_render_frame_semantics(proof->owner->frame),
                                               s->source, authored, target, target, &authority));
        TRY(litryn_edit_node_whole(authored, authority.content, &whole));
        TRY(whole.source_entry ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK);
        *content = authority.content;
    }
    return note_made(&proof->view, index)
               ? LITRYN_OK
               : litryn_live_words_round(s, targets->identity.source_id, targets->story_content,
                                         after, text, content);
}

/* That of paragraph `index`, whose Texts are `selected`. */
static litryn_result paragraph_prove(litryn_live_session *s, const native_selection *selected,
                                     size_t index, paragraph_proved *out)
{
    *out = (paragraph_proved){.proof = *selected};
    const native_selection *const proof = &out->proof;
    litryn_authored_handle content[2] = {{0}};
    litryn_authored_handle listing;
    out->text[0] = proof->paragraph_start;
    out->text[1] = proof->paragraph_end;
    litryn_result r = LITRYN_OK;
    for (unsigned side = 0; r == LITRYN_OK && side < 2; ++side)
    {
        r = paragraph_end(s, proof, index, side, &out->text[side], &content[side]);
    }
    r = r == LITRYN_OK && !litryn_authored_handle_equal(content[0], content[1])
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : r;
    r = r == LITRYN_OK ? litryn_edit_node_whole(document_authored(s), content[0], &out->held) : r;
    r = r == LITRYN_OK ? own_scope_get(s, proof, index, content[0], &out->own) : r;
    r = r == LITRYN_OK ? whole_listing(s, proof, proof->source, &listing) : r;
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    out->listed = litryn_authored_handle_is_valid(listing);
    if (out->listed)
    {
        out->own.call = listing;
        out->own.core = LITRYN_AUTHORED_CORE_LISTING;
    }
    out->found = true;
    return LITRYN_OK;
}

/* paragraph_place for one proved: round the command of its own scope, if it is asked `outside`
 * that. *capability says why it is nowhere: a command of its line holds the text only in part, it
 * is literal text, or it stands outside the Content its changes stay in. */
static litryn_result paragraph_round(const litryn_live_session *s, const paragraph_proved *p,
                                     size_t index, bool outside, litryn_general_paragraph *out,
                                     litryn_authored_edit_capability *capability)
{
    TRY(paragraph_place(s, &p->proof.view, index,
                        outside ? p->own.call : litryn_authored_handle_null(), p->text, out));
    *capability = out->start == SIZE_MAX ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY
                  : out->start < p->held.start || out->end > p->held.start + p->held.length
                      ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY
                      : LITRYN_AUTHORED_EDIT_CAPABLE;
    return LITRYN_OK;
}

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

/* What `plan` writes in the options of the scope `own`: its edits, or, where they leave a \\block
 * no options, what takes that away round what it holds (litryn_authored_call_unwrap), `unwrapped`;
 * one edit then where it holds no text, `alone` where nothing else stands in the body round it. */
static litryn_result scope_edits(litryn_live_session *s, litryn_source_id id, const own_scope *own,
                                 const scope_plan *plan, litryn_source_edit edits[2], size_t *count,
                                 bool *unwrapped, bool *alone)
{
    const litryn_source_edit *const first = plan->header.edits;
    litryn_authored_origin list = {0};
    bool plain = false; /* A \\block, not a \\quote, \\title or \\author. */
    *count = 0;
    *alone = false;
    TRY(own->core == LITRYN_AUTHORED_CORE_BLOCK ? style_is_subject(s, id, own->call, &plain)
                                                : LITRYN_OK);
    TRY(litryn_form_list(document_authored(s), own->call, &list));
    if (plain && first->start == list.start && first->delete_length == list.length &&
        !first->insert_length)
    {
        const litryn_authored_text_edit_request request = kind_request(s, id);
        TRY(litryn_authored_call_unwrap(&request, own->call, edits, count, alone));
    }
    *unwrapped = *count != 0;
    for (; !*unwrapped && *count < plan->header.count; ++*count)
    {
        edits[*count] = first[*count];
    }
    return LITRYN_OK;
}

/* One paragraph's change (`collect`), its Texts `selected`, `named` a style, else what `header`
 * asks: its own scope's, or a new one's written round its text; an `extent` header asks only where
 * what is written round it goes. The edits are collected after those before. */
static litryn_result paragraph_planned(litryn_live_session *s, const native_selection *selected,
                                       const char *named, const paragraph_header *header,
                                       format_collect *collect, litryn_live_format_info *out_info)
{
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    paragraph_proved p;
    litryn_result r = paragraph_prove(s, selected, collect->paragraph, &p);
    r = r == LITRYN_OK && p.found
            ? header_problem(&p.proof.view, collect->paragraph, &p.own, header, &info.problem)
            : r;
    if (r != LITRYN_OK || info.problem || !p.found)
    {
        *out_info = info;
        return r;
    }
    const litryn_source_id id = p.proof.owner->edits.identity.source_id;
    r = named ? litryn_live_style_named(s, id, named) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t first = collect->into->edits.length;
    /* Maths takes what is written round it alone. */
    const bool refused = p.own.core == LITRYN_AUTHORED_CORE_EQUATION
                             ? !header || !header->extent
                             : p.listed && !listing_takes(header);
    litryn_authored_edit_capability capability =
        refused ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE : LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
    litryn_general_paragraph place;
    scope_plan change = {0};
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE && header && header->extent)
    {
        collect->core = p.own.core;
        collect->bare = p.own.bare_cell;
        r = paragraph_round(s, &p, collect->paragraph, !kind_inside(p.own.core), &place,
                            &capability);
        if (r == LITRYN_OK)
        {
            collect_placed(&place, collect);
        }
    }
    else if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        r = scope_plan_make(s, id, &p.own, named, header, &change);
        if (r == LITRYN_OK && change.decided)
        {
            disposition = change.disposition;
            capability = change.capability;
        }
        else if (r == LITRYN_OK && change.opens)
        {
            r = paragraph_round(s, &p, collect->paragraph, false, &place, &capability);
            if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                const litryn_source_edit open = {.start = place.start,
                                                 .insert = change.bytes.data,
                                                 .insert_length = change.bytes.length};
                r = litryn_source_change_add(collect->into, open);
                r = r == LITRYN_OK ? kind_edit(place.end, 0, &change.closes, 1, collect->into) : r;
            }
            disposition = LITRYN_AUTHORED_EDIT_PREPARED;
        }
        else if (r == LITRYN_OK && change.header.count)
        {
            litryn_source_edit edits[2];
            size_t count;
            bool unwrapped, alone;
            r = scope_edits(s, id, &p.own, &change, edits, &count, &unwrapped, &alone);
            for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
            {
                r = litryn_source_change_add(collect->into, edits[i]);
            }
            disposition = LITRYN_AUTHORED_EDIT_PREPARED;
        }
    }
    disposition =
        capability == LITRYN_AUTHORED_EDIT_CAPABLE ? disposition : LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    /* The style of a scope round the paragraph, not its own, is its style already. */
    if (named && !strcmp(p.own.around, named) && disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        disposition = LITRYN_AUTHORED_EDIT_NOOP;
    }
    if (r == LITRYN_OK && disposition != LITRYN_AUTHORED_EDIT_PREPARED)
    {
        collect->into->edits.length = collect->into->edits_at.length = first;
    }
    else if (r == LITRYN_OK && (change.extra.delete_length || change.extra.insert_length))
    {
        /* Its style's declaration changed with it, in the same transaction. */
        r = litryn_source_change_add(collect->into, change.extra);
    }
    scope_plan_release(&change);
    info.reason = capability;
    info.set_on = disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    info.state = disposition == LITRYN_AUTHORED_EDIT_NOOP ? LITRYN_LIVE_FORMAT_ON
                                                          : LITRYN_LIVE_FORMAT_UNKNOWN;
    if (r == LITRYN_OK)
    {
        *out_info = info;
    }
    return r;
}

litryn_result litryn_live_format(litryn_live_session *s, litryn_live_format_selection selected,
                                 litryn_authored_wrapper_kind kind, bool apply,
                                 litryn_authored_edit_wrapper_state state, bool compact,
                                 litryn_live_format_info *info, litryn_live_update *update,
                                 litryn_authored_edit_post_selection *post)
{
    if (kind > LITRYN_AUTHORED_WRAPPER_UNDERLINE || kind < LITRYN_AUTHORED_WRAPPER_STRONG ||
        state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF || state > LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A question is whether the mark shows. */
    const litryn_format_change change =
        litryn_live_mark_change(kind, !apply || state == LITRYN_AUTHORED_EDIT_WRAPPER_ON);
    return litryn_live_text_format(s, selected, &change, apply, compact, NULL, info, update, post);
}

litryn_result litryn_live_named_style(litryn_live_session *s, litryn_live_format_selection selected,
                                      const char *name, bool compact, litryn_live_format_info *info,
                                      litryn_live_update *update,
                                      litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_format_change change = {.property = "style",
                                         .value = (const unsigned char *)name,
                                         .length = strlen(name),
                                         .mark = LITRYN_FORMAT_FORMAT,
                                         .on = true};
    return litryn_live_text_format(s, selected, &change, true, compact, NULL, info, update, post);
}

/* A list item whose text a selection reaches (paragraph_kind), and its \\list. */
typedef struct kind_item
{
    litryn_authored_handle item, list;
    size_t scope; /* The item's context in the text's view. */
    bool ordered;
} kind_item;

static kind_item no_item(void)
{
    return (kind_item){.item = litryn_authored_handle_null(),
                       .list = litryn_authored_handle_null()};
}

litryn_result litryn_live_call_extent(const litryn_live_session *s, litryn_source_id id,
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

/* Context `at`, and in *core the construct whose command made it: none for text of its own, and
 * *written false where no command of this source did (a story's, a page's, a script's). */
static litryn_result kind_context(const litryn_live_session *s,
                                  const litryn_evaluated_snapshot *view, size_t at,
                                  const litryn_typography_context **out, bool *written,
                                  litryn_authored_core_form *core)
{
    const litryn_typography_context *const c = at ? litryn_evaluated_context(view, at) : NULL;
    *out = c;
    *core = LITRYN_AUTHORED_CORE_NONE;
    *written = c && c->identity.domain == LITRYN_FLOW_AUTHORED &&
               litryn_authored_handle_is_valid(c->owner);
    return *written ? kind_core(s, c->owner, core) : LITRYN_OK;
}

/* Whether a paragraph's own scope, a `core`, or one round it is no list item's and no quote's own:
 * what holds it too is looked for further out. */
static bool kind_passes(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_BLOCK || core == LITRYN_AUTHORED_CORE_HEADING ||
           core == LITRYN_AUTHORED_CORE_LISTING || core == LITRYN_AUTHORED_CORE_EQUATION;
}

/* The list item paragraph `index` stands in, itself or in a heading, a quote, a \\block, code or
 * an equation of the item's; `item` null where it stands in none, or in a table, a figure or a note
 * there. *out holds the one read before it, whose list's kind is known. */
static litryn_result kind_item_of(litryn_live_session *s, litryn_source_id id,
                                  const litryn_evaluated_snapshot *view, size_t index,
                                  kind_item *out)
{
    const kind_item before = *out;
    *out = no_item();
    size_t at =
        litryn_evaluated_scope(view, litryn_text_paragraph_get(&view->records, index).context);
    const litryn_typography_context *c;
    litryn_authored_core_form core;
    bool written;
    TRY(litryn_live_written_scope(s, view, &at));
    TRY(kind_context(s, view, at, &c, &written, &core));
    while (kind_passes(core))
    {
        at = litryn_evaluated_scope(view, litryn_typography_parent(view->contexts, c, at));
        TRY(kind_context(s, view, at, &c, &written, &core));
    }
    if (core != LITRYN_AUTHORED_CORE_ITEM)
    {
        return LITRYN_OK;
    }
    const kind_item item = {.item = c->owner, .scope = at};
    while (written && core != LITRYN_AUTHORED_CORE_LIST)
    {
        at = litryn_typography_parent(view->contexts, c, at);
        TRY(kind_context(s, view, at, &c, &written, &core));
    }
    if (core != LITRYN_AUTHORED_CORE_LIST)
    {
        return LITRYN_OK;
    }
    *out = item;
    out->list = c->owner;
    out->ordered = before.ordered;
    return litryn_authored_handle_equal(before.list, c->owner)
               ? LITRYN_OK
               : kind_numbered(s, id, c->owner, &out->ordered);
}

/* The innermost \\quote paragraph `index` stands in, through its headings, blocks and lists, itself
 * code or an equation too, or for BODY its heading, \\title or \\author, if it is one; null for
 * none, or where a table, a figure or a note stands between. *form, where asked, is LISTING or
 * EQUATION for code or an equation, else what was found, or for none what ends the search. */
static litryn_result kind_call_of(const litryn_live_session *s, litryn_source_id id,
                                  const litryn_evaluated_snapshot *view, size_t index,
                                  litryn_live_paragraph_kind kind, litryn_authored_handle *out,
                                  litryn_authored_core_form *form)
{
    size_t at = litryn_text_paragraph_get(&view->records, index).context;
    litryn_authored_core_form core;
    litryn_authored_core_form held = LITRYN_AUTHORED_CORE_NONE;
    *out = litryn_authored_handle_null();
    do
    {
        const litryn_typography_context *c;
        bool written;
        at = litryn_evaluated_scope(view, at);
        TRY(kind_context(s, view, at, &c, &written, &core));
        if (held != LITRYN_AUTHORED_CORE_LISTING && held != LITRYN_AUTHORED_CORE_EQUATION)
        {
            held = core;
        }
        if (!written)
        {
            break;
        }
        char name[COMMAND_ROOM] = "";
        TRY(core == LITRYN_AUTHORED_CORE_BLOCK ? command_name(s, id, c->owner, name) : LITRYN_OK);
        const bool one = core == LITRYN_AUTHORED_CORE_HEADING || !strcmp(name, "title") ||
                         !strcmp(name, "author");
        if (!strcmp(name, "quote") || (kind == LITRYN_LIVE_KIND_BODY && one))
        {
            *out = c->owner;
            break;
        }
        at = litryn_typography_parent(view->contexts, c, at);
    } while (kind_passes(core) || core == LITRYN_AUTHORED_CORE_ITEM ||
             core == LITRYN_AUTHORED_CORE_LIST);
    if (form)
    {
        *form = held;
    }
    return LITRYN_OK;
}

/* What stands between a paragraph and body text. */
typedef struct body_text
{
    litryn_authored_handle call; /* What makes it none (kind_call_of), null for none. */
    bool named;                  /* A heading with a name, which references may use. */
    bool is;
} body_text;

/* Of paragraph `index`: a caption, code, an equation and a heading that a command makes are no body
 * text; only a quote round them can go. */
static litryn_result body_text_of(const litryn_live_session *s, litryn_source_id id,
                                  const litryn_evaluated_snapshot *view, size_t index,
                                  body_text *out)
{
    litryn_authored_core_form form;
    litryn_authored_handle name = litryn_authored_handle_null();
    *out = (body_text){0};
    TRY(kind_call_of(s, id, view, index, LITRYN_LIVE_KIND_BODY, &out->call, &form));
    TRY(form == LITRYN_AUTHORED_CORE_HEADING
            ? litryn_semantic_option_value(s->source, id, document_authored(s), out->call, "id",
                                           &name)
            : LITRYN_OK);
    out->named = litryn_authored_handle_is_valid(name);
    out->is = !litryn_authored_handle_is_valid(out->call) &&
              kind_takes(LITRYN_LIVE_KIND_HEADING, form) &&
              !litryn_text_paragraph_of(&view->records, index)->heading_level;
    return LITRYN_OK;
}

/* Body text refused at the source's bytes [start, start + length), for the names of the headings
 * there where they are `named`. */
static void body_refused(litryn_live_session *s, bool named, size_t start, size_t length)
{
    s->refusal = named ? LITRYN_LIVE_EDIT_REFUSAL_HEADING_NAMED : LITRYN_LIVE_EDIT_REFUSAL_NONE;
    s->refusal_start = start;
    s->refusal_length = length;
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

/* What keeps a paragraph's place with nothing written in it. */
static const char blankline[] = "\\blankline";

/* What becomes one list's part (paragraph_kind): a paragraph's bytes, an item of its own; or a
 * whole \\list, its bytes, those of its items and its header in the asked kind. */
typedef struct kind_unit
{
    size_t whole[2];
    size_t items[2];           /* A list's: from its first item to its last one's end. */
    size_t header, header_end; /* A list's, `\\list(…){`, in the headers' bytes. */
    litryn_source_edit change; /* A list's header's own edit, `insert` null, its bytes there. */
    size_t change_at;
    size_t next;    /* The unit joined after it, else SIZE_MAX. */
    bool beside[2]; /* Text of another paragraph stands right before a paragraph, or after it. */
    bool list, apart, joined;
    bool bare; /* A paragraph's: all a bare cell's text (format_collect). */
} kind_unit;

/* `list` as a unit, its header in the kind asked for: its `kind:`, and none of the options that
 * kind does not take. *own false where the list is not written so. */
static litryn_result kind_list_unit(litryn_live_session *s, litryn_source_id id,
                                    litryn_authored_handle list, bool change, bool numbered,
                                    litryn_vector *headers, kind_unit *unit, bool *own)
{
    static const litryn_option_change to_numbered[] = {
        {.name = "kind", .spelling = (const unsigned char *)"numbered", .length = 8},
        {.name = "marker"}};
    static const litryn_option_change to_bulleted[] = {
        {.name = "kind"}, {.name = "numbering"}, {.name = "start"}};
    *unit = (kind_unit){.list = true, .next = SIZE_MAX};
    size_t body[2];
    unsigned endings;
    litryn_result r = litryn_live_call_extent(s, id, list, unit->whole, body, own);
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
                                litryn_source_change *out)
{
    const char *spelled = headers->data;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (units[i].joined)
        {
            continue;
        }
        /* The list's run: each unit after the last with only spaces between, or between two
         * paragraphs comments, and no list of another header. */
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
            bool comments = false;
            if (r == LITRYN_OK && !plain && !u->list && !units[last].list && !u->apart)
            {
                r = litryn_general_edit_comments_only(s->source, s->state.revision, s->syntax, to,
                                                      u->whole[0], &comments);
            }
            const bool same =
                !u->list || !named ||
                (u->header_end - u->header == named->header_end - named->header &&
                 !memcmp(spelled + u->header, spelled + named->header, u->header_end - u->header));
            if (r != LITRYN_OK || !(plain || comments) || !same)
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
        litryn_spelling outer;
        litryn_spelling inner;
        litryn_spelling_init(&outer, s->allocator);
        litryn_spelling_init(&inner, s->allocator);
        r = r == LITRYN_OK ? kind_list_indents(s, &units[i], named, &outer, &inner) : r;
        const char *const deep = inner.length ? inner.bytes : "";
        if (r == LITRYN_OK && !units[i].list)
        {
            const char *parts[] = {units[i].bare ? "\\cell{" : "", header.bytes, eol, deep,
                                   "\\item{"};
            r = units[i].beside[0] ? kind_parting(s, units[i].whole[0], -1, out) : r;
            r = r == LITRYN_OK ? kind_edit(units[i].whole[0], 0, parts, 5, out) : r;
        }
        else if (r == LITRYN_OK && (units[i].change.delete_length || units[i].change.insert_length))
        {
            litryn_source_edit change = units[i].change;
            change.insert = (const unsigned char *)spelled + units[i].change_at;
            r = litryn_source_change_add(out, change);
        }
        litryn_spelling_destroy(&header);
        for (size_t k = i; r == LITRYN_OK; k = units[k].next)
        {
            const kind_unit *u = &units[k];
            const kind_unit *v = u->next == SIZE_MAX ? NULL : &units[u->next];
            const char *close[] = {u->list ? "" : "}", eol,
                                   v              ? deep
                                   : outer.length ? outer.bytes
                                                  : "",
                                   !v        ? u->bare ? "}}" : "}"
                                   : v->list ? ""
                                             : "\\item{"};
            if (!v)
            {
                r = u->list ? r : kind_edit(u->whole[1], 0, close, 4, out);
                r = r == LITRYN_OK && u->beside[1] ? kind_parting(s, u->whole[1], 1, out) : r;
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
                r = kind_edit(from, until - from, close, 4, out);
            }
            else if (r == LITRYN_OK)
            {
                /* A comment line between two paragraphs stays, between their items, the second
                 * indented as far as the others. */
                size_t width = 0;
                bool alone = false;
                r = kind_edit(from, 0, close, 1, out);
                r = r == LITRYN_OK ? litryn_form_indent_width(s->source, s->state.revision, until,
                                                              &width, &alone)
                                   : r;
                close[2] = alone && width < inner.length ? deep + width : "";
                r = r == LITRYN_OK ? kind_edit(until, 0, close + 2, 2, out) : r;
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
         r == LITRYN_OK && up && up < view->context_count;
         up = litryn_typography_parent(view->contexts, c, up))
    {
        litryn_authored_core_form core;
        bool written;
        r = kind_context(s, view, up, &c, &written, &core);
        if (r == LITRYN_OK && core == LITRYN_AUTHORED_CORE_LIST)
        {
            size_t whole[2];
            size_t body[2];
            bool own = false, ordered = false;
            r = litryn_live_call_extent(s, id, c->owner, whole, body, &own);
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

static int place_order(const void *a, const void *b)
{
    const size_t left = *(const size_t *)a;
    const size_t right = *(const size_t *)b;
    return (left > right) - (left < right);
}

/* The items of `items` out of their lists (litryn_live_items_left). *post is then the caret, which
 * stood at `caret` in the one item; SIZE_MAX for a selection. *own false where one is not written
 * so. */
static litryn_result kind_items_leave(litryn_live_session *s, litryn_source_id id,
                                      const litryn_vector *items, size_t caret,
                                      litryn_source_change *out,
                                      litryn_authored_edit_post_selection *post, bool *own)
{
    const kind_item *const item = items->data;
    litryn_vector places = {0};
    bool opens = false;
    *own = true;
    litryn_result r = litryn_vector_init(&places, s->allocator, sizeof(size_t), _Alignof(size_t));
    for (size_t i = 0; r == LITRYN_OK && *own && i < items->length; ++i)
    {
        size_t whole[2];
        size_t body[2];
        r = litryn_live_call_extent(s, id, item[i].item, whole, body, own);
        r = r == LITRYN_OK && *own
                ? litryn_vector_append(&places, caret == SIZE_MAX ? &body[0] : &caret, 1)
                : r;
    }
    if (r == LITRYN_OK && *own)
    {
        /* Behind a list in it an item's text goes on. */
        qsort(places.data, places.length, sizeof(size_t), place_order);
        r = litryn_live_items_left(s, places.data, places.length, false, &out->edits, &out->bytes,
                                   post, own, &opens);
    }
    litryn_vector_destroy(&places);
    return r;
}

/* List over a selection (EDITING "Paragraph kinds"): the paragraphs of `extents` and the lists of
 * `items` become lists of the asked kind, a list of it standing beside the first of paragraphs
 * [reached[0], reached[1]] or the last among them. *own false where a list is not written so. */
static litryn_result kind_list_edits(litryn_live_session *s, litryn_source_id id,
                                     const litryn_evaluated_snapshot *view, const size_t reached[2],
                                     const litryn_vector *items, const litryn_vector *extents,
                                     bool numbered, const char *eol, litryn_source_change *out,
                                     bool *own)
{
    const kind_item *item = items->data;
    const format_collect *e = extents->data;
    litryn_vector units = {0};
    litryn_vector headers = {0};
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
        if (!done)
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
                                .beside = {e[i].beside[0], e[i].beside[1]},
                                .apart = e[i].apart,
                                .bare = e[i].bare,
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
    kind_unit *u = units.data; /* In the source's order. */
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
                       &headers, out);
    }
    litryn_vector_destroy(&headers);
    litryn_vector_destroy(&units);
    return r;
}

/* From *at, where the text of the paragraph `index` starts or, `after`, ends, out of `call`, whose
 * body starts or ends there, to that side of the call: of an item, or of one that is a paragraph or
 * a block of the body round it by itself. *out false for another. */
static litryn_result call_climb(litryn_live_session *s, litryn_source_id id,
                                const litryn_evaluated_snapshot *view, size_t index,
                                litryn_authored_handle call, bool after, size_t *at, bool *beside,
                                bool *out)
{
    litryn_authored_core_form core;
    litryn_general_paragraph place;
    size_t whole[2];
    size_t body[2];
    size_t text;
    unsigned endings;
    bool own;
    *out = false;
    TRY(kind_core(s, call, &core));
    const bool item = core == LITRYN_AUTHORED_CORE_ITEM;
    const bool list = core == LITRYN_AUTHORED_CORE_LIST;
    if (!item && !list && core != LITRYN_AUTHORED_CORE_NONE && core != LITRYN_AUTHORED_CORE_BLOCK &&
        core != LITRYN_AUTHORED_CORE_HEADING)
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_call_extent(s, id, call, whole, body, &own));
    if (!own)
    {
        return LITRYN_OK;
    }
    TRY(kind_spaces(s, body[after], after ? -1 : 1, body[!after], &text, &endings));
    if (text != *at)
    {
        return LITRYN_OK;
    }
    if (!item)
    {
        TRY(paragraph_place(s, view, index, call, whole, &place));
        if (place.start != whole[0] || place.end != whole[1])
        {
            return LITRYN_OK;
        }
    }
    /* A list stands among a paragraph's lines as what is written round it will. */
    *beside = !item && !list && place.beside[after] >= LITRYN_GENERAL_BESIDE_WITHIN;
    *at = whole[after];
    *out = true;
    return LITRYN_OK;
}

/* The bytes a list is written round, each paragraph of `e` as one of the flow all of them share:
 * one that is all the text of a call that is a paragraph there itself, no item, cell, caption or
 * note, is that call's bytes, but in a bare cell, which holds no block. Two left in different flows
 * stand `apart`. */
static litryn_result kind_flows(litryn_live_session *s, litryn_source_id id,
                                const litryn_evaluated_snapshot *view, format_collect *e,
                                size_t count)
{
    const litryn_authored_handle root = view->story_content;
    litryn_vector held = {0};
    litryn_vector first = {0};
    litryn_result r = litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                         _Alignof(litryn_authored_held_body));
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
        const litryn_authored_held_body *a = first.data;
        const litryn_authored_held_body *b = into->data;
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
        for (bool up = true; r == LITRYN_OK && up && depth > shared; depth -= up)
        {
            size_t at[2] = {e[i].extent[0], e[i].extent[1]};
            bool beside[2] = {false, false};
            litryn_authored_core_form around = LITRYN_AUTHORED_CORE_NONE;
            r = depth > 1 ? kind_core(s, b[depth - 2].call, &around) : r;
            up = r == LITRYN_OK && around != LITRYN_AUTHORED_CORE_ROW;
            for (unsigned side = 0; r == LITRYN_OK && up && side < 2; ++side)
            {
                r = call_climb(s, id, view, e[i].paragraph, b[depth - 1].call, side, &at[side],
                               &beside[side], &up);
            }
            for (unsigned side = 0; r == LITRYN_OK && up && side < 2; ++side)
            {
                e[i].extent[side] = at[side];
                e[i].beside[side] = beside[side];
            }
        }
        const litryn_authored_handle flow = depth ? b[depth - 1].body : root;
        e[i].apart |= i && !litryn_authored_handle_equal(flow, before);
        before = flow;
    }
    litryn_vector_destroy(&first);
    litryn_vector_destroy(&held);
    return r;
}

/* One `\\quote{…}`, round `extent`, another paragraph going on right up to it on the sides it is
 * `beside`; with a `bare` cell's \\cell round it. */
typedef struct quote_run
{
    size_t extent[2];
    bool beside[2], bare;
    size_t last; /* The last paragraph it holds (kind_quotes). */
} quote_run;

static litryn_result kind_quoted(const litryn_live_session *s, const quote_run *run,
                                 litryn_source_change *out)
{
    const char *const open = run->bare ? "\\cell{\\quote{" : "\\quote{";
    const char *const close = run->bare ? "}}" : "}";
    const size_t from = run->extent[0];
    const size_t to = run->extent[1];
    TRY(run->beside[0] ? kind_parting(s, from, -1, out) : LITRYN_OK);
    TRY(kind_edit(from, 0, &open, 1, out));
    TRY(kind_edit(to, 0, &close, 1, out));
    return run->beside[1] ? kind_parting(s, to, 1, out) : LITRYN_OK;
}

/* What is known of a body round the paragraphs read (kind_quotes): the furthest of them that a
 * quote in it can close after, SIZE_MAX for none, and that place, `beside` another paragraph. */
typedef struct quote_level
{
    litryn_authored_handle body;
    size_t last, end;
    bool beside;
    bool holds; /* It holds blocks, as a list's, a table's and a row's do not. */
} quote_level;

/* Level zero is the selected story's own Content, including a header or footer written as
 * a value. The calls whose bodies hold the paragraph stand below it. A quote cannot climb past
 * that text into the document, even on a page inside a paginate. */
static litryn_result quote_levels(const litryn_live_session *s, litryn_authored_handle root,
                                  const litryn_vector *held, bool apart, litryn_vector *levels)
{
    const litryn_authored_held_body *const body = held->data;
    const quote_level *const previous = levels->data;
    size_t same = 0;
    while (!apart && same < levels->length && same <= held->length &&
           litryn_authored_handle_equal(previous[same].body, same ? body[same - 1].body : root))
    {
        ++same;
    }
    levels->length = same;
    for (; same <= held->length; ++same)
    {
        litryn_authored_core_form core = LITRYN_AUTHORED_CORE_NONE;
        if (same)
        {
            TRY(kind_core(s, body[same - 1].call, &core));
        }
        const quote_level level = {.body = same ? body[same - 1].body : root,
                                   .last = SIZE_MAX,
                                   .holds = core != LITRYN_AUTHORED_CORE_LIST &&
                                            core != LITRYN_AUTHORED_CORE_TABLE &&
                                            core != LITRYN_AUTHORED_CORE_ROW};
        TRY(litryn_vector_append(levels, &level, 1));
    }
    return LITRYN_OK;
}

/* The quote opened at paragraph `i` of `e`, in *out: of the bodies round it that its text starts,
 * in the one where it holds the most of those after it, the innermost of these. `levels` holds
 * what those after it leave (quote_level). */
static litryn_result quote_opened(litryn_live_session *s, litryn_source_id id,
                                  const litryn_evaluated_snapshot *view, const format_collect *e,
                                  size_t i, const litryn_vector *held, litryn_vector *levels,
                                  quote_run *out)
{
    const litryn_authored_held_body *const body = held->data;
    quote_level *const level = levels->data;
    size_t at[2] = {e[i].extent[0], e[i].extent[1]};
    bool beside[2] = {e[i].beside[0], e[i].beside[1]};
    *out = (quote_run){
        .extent = {at[0], at[1]}, .beside = {beside[0], beside[1]}, .bare = e[i].bare, .last = i};
    bool up = !e[i].bare;
    for (size_t k = levels->length; up && k-- > 0;)
    {
        if (level[k].last == SIZE_MAX)
        {
            level[k].last = i;
            level[k].end = at[1];
            level[k].beside = beside[1];
        }
        if (k)
        {
            TRY(call_climb(s, id, view, e[i].paragraph, body[k - 1].call, true, &at[1], &beside[1],
                           &up));
        }
    }
    up = !e[i].bare;
    for (size_t k = levels->length; up && k-- > 0;)
    {
        if (level[k].holds && level[k].last != SIZE_MAX && level[k].last > out->last)
        {
            *out = (quote_run){.extent = {at[0], level[k].end},
                               .beside = {beside[0], level[k].beside},
                               .last = level[k].last};
        }
        if (k)
        {
            TRY(call_climb(s, id, view, e[i].paragraph, body[k - 1].call, false, &at[0], &beside[0],
                           &up));
        }
    }
    return LITRYN_OK;
}

/* A quote over the paragraphs of `e` (EDITING "Paragraph kinds"): as few `\\quote{…}` as hold them
 * all, each in one body, what lies between them kept in it. A list goes in whole where all its
 * items are among them and more than one is; an item's own text, and a cell's, takes its quote
 * inside. */
static litryn_result kind_quotes(litryn_live_session *s, litryn_source_id id,
                                 const litryn_evaluated_snapshot *view, const format_collect *e,
                                 size_t count, litryn_source_change *out)
{
    const litryn_authored_handle root = view->story_content;
    litryn_vector held = {0};
    litryn_vector levels = {0};
    litryn_vector runs = {0};
    litryn_result r = litryn_vector_init(&held, s->allocator, sizeof(litryn_authored_held_body),
                                         _Alignof(litryn_authored_held_body));
    r = r == LITRYN_OK
            ? litryn_vector_init(&levels, s->allocator, sizeof(quote_level), _Alignof(quote_level))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&runs, s->allocator, sizeof(quote_run), _Alignof(quote_run))
            : r;
    for (size_t i = count; r == LITRYN_OK && i-- > 0;)
    {
        quote_run run;
        held.length = 0;
        r = litryn_authored_held_bodies(document_authored(s), root, e[i].extent[0], &held);
        r = r == LITRYN_OK ? quote_levels(s, root, &held, i + 1 < count && e[i + 1].apart, &levels)
                           : r;
        r = r == LITRYN_OK ? quote_opened(s, id, view, e, i, &held, &levels, &run) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&runs, &run, 1) : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < count;)
    {
        const quote_run *const run = (const quote_run *)runs.data + (count - 1 - i);
        r = kind_quoted(s, run, out);
        i = run->last + 1;
    }
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&levels);
    litryn_vector_destroy(&held);
    return r;
}

/* A call to be taken away from round its text (kind_unwrapped). */
typedef struct kind_call
{
    size_t whole[2], text[2]; /* Its bytes, and what its body holds, blanks at its ends left out. */
    size_t round;             /* The one of them it stands in, SIZE_MAX for none. */
    size_t was, width, kept; /* The indentation of its lines, and what stays (litryn_form_lines). */
} kind_call;

/* What goes of one at one end, or, where its body is blank, all of it. */
typedef struct kind_brace
{
    size_t from, to, call;
    bool opens, closes;
} kind_brace;

/* The calls `given`, each once, in the source's order (kind_call). *own false where one is not
 * written as a call with a body of its own. */
static litryn_result calls_read(litryn_live_session *s, litryn_source_id id,
                                const litryn_vector *given, litryn_vector *out, bool *own)
{
    const litryn_authored_handle *const handle = given->data;
    for (size_t i = 0; i < given->length; ++i)
    {
        kind_call call = {.round = SIZE_MAX};
        size_t body[2];
        unsigned endings;
        TRY(litryn_live_call_extent(s, id, handle[i], call.whole, body, own));
        if (!*own)
        {
            return LITRYN_OK;
        }
        TRY(kind_spaces(s, body[0], 1, body[1], &call.text[0], &endings));
        TRY(kind_spaces(s, body[1], -1, call.text[0], &call.text[1], &endings));
        kind_call *made = out->data;
        size_t at = out->length;
        while (at && made[at - 1].whole[0] > call.whole[0])
        {
            --at;
        }
        if (at && made[at - 1].whole[0] == call.whole[0])
        {
            continue;
        }
        TRY(litryn_vector_append(out, &call, 1));
        made = out->data;
        memmove(made + at + 1, made + at, (out->length - 1 - at) * sizeof(*made));
        made[at] = call;
    }
    return LITRYN_OK;
}

/* The indentation of the lines of call `i`, `round` it known already: they go out as far as it
 * stands in, where its text starts on a line of its own, else with the lines round it. */
static litryn_result call_indents(const litryn_live_session *s, kind_call *calls, size_t i)
{
    kind_call *const c = &calls[i];
    const kind_call none = {.whole = {0, 0}};
    const kind_call *const round = c->round == SIZE_MAX ? &none : &calls[c->round];
    char *indent = NULL;
    size_t own = 0;
    bool alone = false;
    TRY(litryn_form_line_indent(s->source, s->state.revision, s->allocator, c->whole[0], &indent,
                                &own, &alone));
    litryn_form_indent_release(s->allocator, indent, own);
    c->kept = own < round->width ? own : own - (round->width - round->kept);
    TRY(litryn_form_indent_width(s->source, s->state.revision, c->text[0], &c->width, &alone));
    c->was = c->text[0] - c->width;
    if (!alone || c->width <= c->kept)
    {
        c->was = round->was;
        c->width = round->width;
        c->kept = round->kept;
    }
    return LITRYN_OK;
}

/* Where the braces from `b` up to `end` go, only blanks between them, a paragraph that ended or
 * began at one is kept apart from what stands right beside it there. */
static litryn_result braces_parted(const litryn_live_session *s, const kind_brace *b,
                                   const kind_brace *end, litryn_source_change *out)
{
    const kind_brace *const last = end - 1;
    litryn_general_beside before;
    litryn_general_beside after;
    TRY(litryn_general_edit_beside(s->source, s->state.revision, s->syntax, b->from, false,
                                   &before));
    TRY(litryn_general_edit_beside(s->source, s->state.revision, s->syntax, last->to, true,
                                   &after));
    const bool text = (b->closes && before >= LITRYN_GENERAL_BESIDE_WITHIN) ||
                      (last->opens && after >= LITRYN_GENERAL_BESIDE_WITHIN);
    if (!before || !after || !text)
    {
        return LITRYN_OK;
    }
    while (b < end && !b->opens)
    {
        ++b;
    }
    return b < end ? kind_parting(s, b->from, -1, out) : kind_parting(s, last->to, 1, out);
}

/* The braces of `calls` (kind_call) in the source's order, each call's `round` and its lines'
 * indentation read on the way. */
static litryn_result calls_braces(const litryn_live_session *s, litryn_vector *calls,
                                  litryn_vector *out)
{
    kind_call *const c = calls->data;
    size_t open = SIZE_MAX;
    for (size_t i = 0; i <= calls->length; ++i)
    {
        while (open != SIZE_MAX && (i == calls->length || c[open].whole[1] <= c[i].whole[0]))
        {
            const kind_brace closing = {
                .from = c[open].text[1], .to = c[open].whole[1], .call = open, .closes = true};
            TRY(c[open].text[0] < c[open].text[1] ? litryn_vector_append(out, &closing, 1)
                                                  : LITRYN_OK);
            open = c[open].round;
        }
        if (i < calls->length)
        {
            const bool blank = c[i].text[0] == c[i].text[1];
            const kind_brace opening = {.from = c[i].whole[0],
                                        .to = blank ? c[i].whole[1] : c[i].text[0],
                                        .call = i,
                                        .opens = true,
                                        .closes = blank};
            TRY(litryn_vector_append(out, &opening, 1));
            c[i].round = open;
            TRY(call_indents(s, c, i));
            open = i;
        }
    }
    return LITRYN_OK;
}

/* The calls `given` taken away from round their text, which stays as it is written, its paragraphs
 * apart from what stands beside them, its lines as far in as the call stood: a call with no text
 * leaves a \\blankline, or nothing where it is all its body holds. *own as calls_read says it. */
static litryn_result kind_unwrapped(litryn_live_session *s, litryn_source_id id,
                                    const litryn_vector *given, litryn_source_change *out,
                                    bool *own)
{
    litryn_vector calls = {0};
    litryn_vector braces = {0};
    litryn_result r =
        litryn_vector_init(&calls, s->allocator, sizeof(kind_call), _Alignof(kind_call));
    r = r == LITRYN_OK
            ? litryn_vector_init(&braces, s->allocator, sizeof(kind_brace), _Alignof(kind_brace))
            : r;
    r = r == LITRYN_OK ? calls_read(s, id, given, &calls, own) : r;
    r = r == LITRYN_OK && *own ? calls_braces(s, &calls, &braces) : r;
    const kind_call *const c = calls.data;
    const kind_brace *const b = braces.data;
    for (size_t i = 0, end; r == LITRYN_OK && i < braces.length; i = end)
    {
        const bool blank = b[i].opens && b[i].closes;
        bool joined = !blank;
        for (end = i + 1; r == LITRYN_OK && joined && end < braces.length; end += joined)
        {
            size_t to;
            unsigned endings;
            r = kind_spaces(s, b[end - 1].to, 1, b[end].from, &to, &endings);
            joined = r == LITRYN_OK && to == b[end].from && !(b[end].opens && b[end].closes);
        }
        litryn_general_paragraph place = {.alone = true};
        r = r != LITRYN_OK ? r
            : blank        ? litryn_general_edit_paragraph(s->source, s->state.revision, s->syntax,
                                                           b[i].from, b[i].to, &place)
                           : braces_parted(s, b + i, b + end, out);
        const char *const left = place.alone ? "" : blankline;
        for (size_t k = i; r == LITRYN_OK && k < end; ++k)
        {
            r = kind_edit(b[k].from, b[k].to - b[k].from, &left, 1, out);
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < braces.length; ++i)
    {
        /* The lines from one brace to the next stand in the innermost call there. */
        const size_t in = b[i].closes ? c[b[i].call].round : b[i].call;
        if (r == LITRYN_OK && i + 1 < braces.length && in != SIZE_MAX && c[in].kept < c[in].width)
        {
            /* The line a call opens on goes with those round it. */
            const litryn_form_lines lines = {.from = b[i].to,
                                             .until = b[i + 1].from + b[i + 1].opens,
                                             .was = c[in].was,
                                             .width = c[in].width,
                                             .kept = c[in].kept};
            r = litryn_source_change_move(out, lines);
        }
    }
    litryn_vector_destroy(&braces);
    litryn_vector_destroy(&calls);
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
    litryn_authored_origin marker;  /* That \\blankline's bytes, none at an empty body's stop. */
    size_t at;                      /* Where its text goes. */
    litryn_general_paragraph round; /* Where what is written round it goes. */
} empty_place;

/* Whether a page's selection is a caret, *target, which it is made where all it takes is the empty
 * paragraph it starts in. */
static litryn_result empty_caret(litryn_live_session *s, litryn_live_edit_target *target,
                                 bool *caret)
{
    native_selection proof;
    litryn_live_paragraphs_taken taken;
    *caret = target->anchor == target->focus;
    if (*caret)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_live_selection_get(s, *target, &proof);
    r = r == LITRYN_OK ? litryn_live_paragraphs_taken_get(&proof, &taken) : r;
    if (r == LITRYN_OK && taken.first == taken.last &&
        !litryn_text_paragraph_get(&proof.view.records, taken.first).logical_length)
    {
        *caret = true;
        r = litryn_live_selection_edge(s, *target, false, target);
    }
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* `selected`'s, where it is a caret there or a range that takes only it: a page's, or with `source`
 * a caret in Source, on a construct's header (`\\heading(level: 2){`) that of its body. */
static litryn_result empty_place_get(litryn_live_session *s, litryn_live_format_selection selected,
                                     bool source, empty_place *out, bool *found)
{
    bool caret = source && !selected.source.length;
    *found = false;
    *out = (empty_place){.target = selected.target};
    TRY(selected.visual ? empty_caret(s, &out->target, &caret) : LITRYN_OK);
    if (!caret)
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
    out->marker = blank ? at.marker_origin : out->marker;
    out->at = blank ? at.marker_origin.start : out->proof.source.start;
    litryn_authored_handle content = at.scope;
    r = at.scoped ? r
                  : litryn_visual_authority_content(targets, &out->proof.view, document_authored(s),
                                                    at.authority, &content);
    r = r == LITRYN_OK ? own_scope_get(s, &out->proof, out->index, content, &out->own) : r;
    r = r == LITRYN_OK
            ? litryn_general_edit_paragraph(s->source, s->state.revision, s->syntax, out->at,
                                            out->at + out->marker.length, &out->round)
            : r;
    if (r == LITRYN_OK && !blank && out->round.start != SIZE_MAX &&
        out->round.start == out->round.end)
    {
        out->at = out->round.start;
    }
    *found = r == LITRYN_OK;
    return r;
}

/* The edits an empty paragraph's change makes, in order, and the caret they leave. */
typedef struct empty_change
{
    litryn_source_change made;
    bool opened;        /* As change_made takes it. */
    litryn_vector text; /* What a list's or a quote's insert, as one (empty_joined). */
    scope_plan scope;   /* What its own scope's do. */
    bool emptied;       /* Nothing is left in its body but objects placed free. */
    litryn_authored_edit_post_selection post;
} empty_change;

/* `edit` written where the paragraph's text goes, the caret `caret` bytes into what it inserts
 * (litryn_general_edit_stand_alone). */
static litryn_result empty_written(litryn_live_session *s, const empty_place *place,
                                   litryn_source_edit edit, size_t caret, empty_change *out)
{
    litryn_general_edit *plan = NULL;
    const size_t at = place->marker.length ? place->at : place->proof.source.start;
    litryn_result r = litryn_general_edit_stand_alone(s->allocator, s->source, s->state.revision,
                                                      s->syntax, at, at + place->marker.length,
                                                      edit, caret, s->policy.line_ending, &plan);
    const litryn_source_edit *planned;
    size_t count;
    r = r == LITRYN_OK ? litryn_general_edit_batch(plan, s->source, &planned, &count) : r;
    out->made.edits_at.length = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_source_change_add(&out->made, planned[i]);
    }
    if (r == LITRYN_OK)
    {
        out->post.kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        out->post.start = litryn_general_edit_post(plan).start;
        r = change_finished(s, &out->made);
    }
    litryn_general_edit_destroy(plan);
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
    litryn_result r = scope_plan_make(s, id, &place->own, named, header, plan);
    if (r != LITRYN_OK || plan->decided)
    {
        info->set_on = plan->disposition == LITRYN_AUTHORED_EDIT_NOOP;
        info->state = info->set_on ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_UNKNOWN;
        info->reason = plan->capability;
        return r;
    }
    bool boxed = draws_box(header), bare = false;
    if (litryn_authored_handle_is_valid(place->own.call) && !boxed)
    {
        r = scope_boxed(s, id, place->own.call, &boxed);
    }
    if (r == LITRYN_OK && plan->opens)
    {
        const size_t opened = plan->bytes.length;
        r = litryn_form_put(&plan->bytes, plan->closes, strlen(plan->closes));
        const litryn_source_edit edit = {.start = place->at,
                                         .delete_length = place->marker.length,
                                         .insert = plan->bytes.data,
                                         .insert_length = plan->bytes.length};
        r = r == LITRYN_OK ? empty_written(s, place, edit, opened, out) : r;
    }
    else if (r == LITRYN_OK && plan->header.count)
    {
        litryn_source_edit edits[2];
        size_t count;
        bool alone;
        r = scope_edits(s, id, &place->own, plan, edits, &count, &bare, &alone);
        if (r == LITRYN_OK && bare && count == 1)
        {
            out->emptied = alone;
            edits->insert = alone ? NULL : (const unsigned char *)blankline;
            edits->insert_length = alone ? 0 : sizeof(blankline) - 1;
            out->post.kind = alone ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                   : LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&out->made.edits, edits, count) : r;
        r = r == LITRYN_OK ? litryn_general_edit_lines(s->source, s->state.revision, s->syntax,
                                                       &out->made.edits, &out->made.lines)
                           : r;
        out->post.start = bare && count == 1 ? edits->start
                                             : kind_moved(out->made.edits.data,
                                                          out->made.edits.length, caret, true);
    }
    /* Its style's declaration, in the source's order. */
    const litryn_source_edit *const extra = &plan->extra;
    if (r == LITRYN_OK && (extra->delete_length || extra->insert_length))
    {
        const bool before =
            extra->start < (out->made.edits.length
                                ? ((const litryn_source_edit *)out->made.edits.data)->start
                                : caret);
        r = litryn_vector_append(&out->made.edits, extra, 1);
        litryn_source_edit *const edits = out->made.edits.data;
        for (size_t i = out->made.edits.length; r == LITRYN_OK && before && i-- > 1;)
        {
            edits[i] = edits[i - 1];
            edits[i - 1] = *extra;
        }
        out->post.start += before ? extra->insert_length - extra->delete_length : 0;
    }
    info->set_on = r == LITRYN_OK;
    info->state = out->made.edits.length ? LITRYN_LIVE_FORMAT_OFF : LITRYN_LIVE_FORMAT_ON;
    /* A box is seen with no text in it, and a style is no setting of this paragraph alone. */
    info->empty = extra->delete_length || extra->insert_length ? LITRYN_LIVE_EMPTY_NONE
                  : boxed || bare                              ? LITRYN_LIVE_EMPTY_LASTING
                                                               : LITRYN_LIVE_EMPTY_HELD;
    return r;
}

/* A list's and a quote's edits at an empty paragraph with no scope of its own, which meet where it
 * stands, as one: its marker gives way to what they open and close, the caret between the two. */
static litryn_result empty_joined(litryn_live_session *s, const empty_place *place,
                                  empty_change *out)
{
    const size_t from = place->at;
    const size_t to = from + place->marker.length;
    const litryn_source_edit *const edits = out->made.edits.data;
    const char *const copied = out->made.bytes.data;
    litryn_source_edit whole = {.start = from};
    size_t end = to;
    size_t opened = 0;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < out->made.edits.length; ++i)
    {
        const litryn_source_edit *const e = &edits[i];
        const size_t stop = e->start + e->delete_length;
        if (stop < from || e->start > to)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        whole.start = e->start < whole.start ? e->start : whole.start;
        end = stop > end ? stop : end;
        r = litryn_form_put(&out->text, copied + ((const size_t *)out->made.edits_at.data)[i],
                            e->insert_length);
        opened = !i || (e->start < to && to > from) ? out->text.length : opened;
    }
    whole.delete_length = end - whole.start;
    whole.insert = out->text.data;
    whole.insert_length = out->text.length;
    out->made.edits.length = 0;
    return r == LITRYN_OK ? empty_written(s, place, whole, opened, out) : r;
}

/* Whether `item`, whose bytes are `whole`, is all its list holds; *list that list's bytes. */
static litryn_result sole_item(litryn_live_session *s, litryn_source_id id, const kind_item *item,
                               const size_t whole[2], size_t list[2], bool *sole)
{
    size_t body[2];
    bool own = false, blank = false;
    litryn_result r = litryn_live_call_extent(s, id, item->list, list, body, &own);
    r = r == LITRYN_OK && own ? litryn_live_blank_source(s, body[0], whole[0], &blank) : r;
    r = r == LITRYN_OK && blank ? litryn_live_blank_source(s, whole[1], body[1], &blank) : r;
    *sole = r == LITRYN_OK && blank;
    return r;
}

/* A call round an empty paragraph taken away (kind_unwrapped): with nothing else in it, the caret
 * on the \\blankline that keeps its place, or at its body's one stop. */
static litryn_result empty_unwrapped(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle call, size_t caret, empty_change *out,
                                     bool *own)
{
    size_t whole[2];
    size_t body[2];
    bool blank = false;
    litryn_vector calls;
    litryn_result r = litryn_vector_init(&calls, s->allocator, sizeof(litryn_authored_handle),
                                         _Alignof(litryn_authored_handle));
    r = r == LITRYN_OK ? litryn_vector_append(&calls, &call, 1) : r;
    r = r == LITRYN_OK ? kind_unwrapped(s, id, &calls, &out->made, own) : r;
    litryn_vector_destroy(&calls);
    r = r == LITRYN_OK && *own ? litryn_live_call_extent(s, id, call, whole, body, own) : r;
    r = r == LITRYN_OK && *own ? litryn_live_blank_source(s, body[0], body[1], &blank) : r;
    if (r != LITRYN_OK || !*own)
    {
        return r;
    }
    out->emptied = blank && !out->made.bytes.length;
    r = change_finished(s, &out->made);
    out->post.start =
        blank ? whole[0] : kind_moved(out->made.edits.data, out->made.edits.length, caret, true);
    out->post.kind = blank && !out->emptied ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                     : out->emptied         ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                                            : out->post.kind;
    return r;
}

/* A list or a quote asked for at an empty paragraph, as for one with text (paragraph_kind): written
 * round its own scope, or in the place of its marker; a list of the kind it is an item of, or the
 * quote it stands in, taken away. */
static litryn_result empty_listed(litryn_live_session *s, litryn_source_id id,
                                  const empty_place *place, litryn_live_paragraph_kind kind,
                                  empty_change *out, litryn_live_format_info *info)
{
    const bool list = kind != LITRYN_LIVE_KIND_QUOTE;
    const bool numbered = kind == LITRYN_LIVE_KIND_NUMBERED;
    const litryn_evaluated_snapshot *const view = &place->proof.view;
    const size_t caret = place->proof.source.start;
    const size_t at = place->at;
    const size_t end = at + place->marker.length;
    const char *const eol = litryn_form_line_ending(s->source, s->state.revision);
    format_collect text = {.extent = {at, end}, .bare = place->own.bare_cell};
    kind_item item = no_item();
    litryn_authored_handle quote = litryn_authored_handle_null();
    size_t whole[2];
    size_t body[2];
    size_t of[2];
    litryn_result r = list ? kind_item_of(s, id, view, place->index, &item)
                           : kind_call_of(s, id, view, place->index, kind, &quote, NULL);
    const bool held = r == LITRYN_OK && litryn_authored_handle_is_valid(item.item);
    const bool quoted = r == LITRYN_OK && litryn_authored_handle_is_valid(quote);
    const bool on = quoted || (held && item.ordered == numbered);
    /* In a scope of its own that what is asked for goes round, not one it is written in. */
    const bool scoped =
        litryn_authored_handle_is_valid(place->own.call) && !kind_inside(place->own.core);
    bool sole = false, boxed = false;
    r = r == LITRYN_OK && litryn_authored_handle_is_valid(place->own.call)
            ? scope_boxed(s, id, place->own.call, &boxed)
            : r;
    bool own = held || quoted || kind_takes(kind, place->own.core);
    if (r == LITRYN_OK && list && !held)
    {
        const paragraph_header header = {.list = true};
        r = header_problem(view, place->index, &place->own, &header, &info->problem);
        if (r != LITRYN_OK || info->problem)
        {
            info->reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            return r;
        }
    }
    if (r == LITRYN_OK && quoted)
    {
        r = empty_unwrapped(s, id, quote, caret, out, &own);
    }
    else if (r == LITRYN_OK && own && held)
    {
        bool shared = true; /* Whether the item holds more. */
        r = litryn_live_call_extent(s, id, item.item, whole, body, &own);
        r = r == LITRYN_OK && own
                ? litryn_live_scope_shared(s, id, view, place->index, item.scope, false, &shared)
                : r;
        r = r == LITRYN_OK && !shared ? sole_item(s, id, &item, whole, of, &sole) : r;
    }
    else if (r == LITRYN_OK && own && scoped)
    {
        litryn_general_paragraph round = {.start = SIZE_MAX, .end = SIZE_MAX};
        r = paragraph_place(s, view, place->index, place->own.call, text.extent, &round);
        own = round.start != SIZE_MAX;
        collect_placed(&round, &text);
    }
    else
    {
        own = own && place->round.start != SIZE_MAX;
    }
    if (r == LITRYN_OK && own && list)
    {
        litryn_vector items = {0};
        litryn_vector extents = {0};
        r = litryn_vector_init(&items, s->allocator, sizeof(kind_item), _Alignof(kind_item));
        r = r == LITRYN_OK ? litryn_vector_init(&extents, s->allocator, sizeof(format_collect),
                                                _Alignof(format_collect))
                           : r;
        r = r == LITRYN_OK && held ? litryn_vector_append(&items, &item, 1) : r;
        r = r == LITRYN_OK && !held ? litryn_vector_append(&extents, &text, 1) : r;
        r = r != LITRYN_OK ? r
            : on ? kind_items_leave(s, id, &items, caret, &out->made, &out->post, &own)
                 : kind_list_edits(s, id, view, (const size_t[]){place->index, place->index},
                                   &items, &extents, numbered, eol, &out->made, &own);
        out->opened = on;
        out->emptied = on && out->post.kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        litryn_vector_destroy(&extents);
        litryn_vector_destroy(&items);
    }
    else if (r == LITRYN_OK && own && !list && !quoted)
    {
        const quote_run round = {.extent = {text.extent[0], text.extent[1]},
                                 .beside = {text.beside[0], text.beside[1]},
                                 .bare = text.bare};
        r = kind_quoted(s, &round, &out->made);
    }
    if (r != LITRYN_OK || !own)
    {
        info->reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return r;
    }
    info->set_on = true;
    info->state = on ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF;
    /* Its box shows in its list or quote too; what takes it out of its list or quote leaves it
     * bare; and a list's kind is that of all it holds. */
    info->empty =
        boxed || on || (held && !sole) ? LITRYN_LIVE_EMPTY_LASTING : LITRYN_LIVE_EMPTY_HELD;
    if (on)
    {
        return LITRYN_OK;
    }
    if (!held && !scoped)
    {
        return empty_joined(s, place, out);
    }
    r = change_finished(s, &out->made);
    /* Between what opens before it and what closes after it. */
    out->post.start = kind_moved(out->made.edits.data, out->made.edits.length, caret, false);
    return r;
}

/* Body text asked for at an empty paragraph: what makes it none taken away. */
static litryn_result empty_body(litryn_live_session *s, litryn_source_id id,
                                const empty_place *place, empty_change *out,
                                litryn_live_format_info *info)
{
    body_text body;
    TRY(body_text_of(s, id, &place->proof.view, place->index, &body));
    const bool goes = litryn_authored_handle_is_valid(body.call) && !body.named;
    bool own = body.is;
    TRY(goes ? empty_unwrapped(s, id, body.call, place->proof.source.start, out, &own) : LITRYN_OK);
    if (!own)
    {
        body_refused(s, body.named, place->proof.source.start, 0);
        info->reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    info->set_on = true;
    info->state = goes ? LITRYN_LIVE_FORMAT_OFF : LITRYN_LIVE_FORMAT_ON;
    info->empty = LITRYN_LIVE_EMPTY_LASTING;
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
    r = named ? litryn_live_style_named(s, id, named)
              : header_problem(&place.proof.view, place.index, &place.own, header, &info.problem);
    r = r == LITRYN_OK ? litryn_source_change_init(s->allocator, &change.made) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&change.text, s->allocator, 1, 1) : r;
    if (r == LITRYN_OK && named && !strcmp(place.own.around, named))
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
        r = !kind || *kind == LITRYN_LIVE_KIND_HEADING
                ? empty_scoped(s, id, &place, named, header, &change, &info)
            : *kind == LITRYN_LIVE_KIND_BODY ? empty_body(s, id, &place, &change, &info)
                                             : empty_listed(s, id, &place, *kind, &change, &info);
    }
    litryn_authored_edit_post_selection post = {0};
    if (r == LITRYN_OK && info.set_on && apply && change.made.edits.length)
    {
        bool parses = false;
        post = change.post;
        post.source_id = id;
        r = litryn_live_change_apply(s, header ? header->fields : NULL, change.made.edits.data,
                                     change.made.edits.length, change.opened, &parses, &update,
                                     &post);
        if (r == LITRYN_OK && !parses)
        {
            info = (litryn_live_format_info){
                .reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY};
        }
        if (r == LITRYN_OK && update.committed && change.emptied && s->state.derived)
        {
            /* The edit is committed. Move its caret past any free objects and comments
             * only when this revision proves the place where it stands. */
            size_t line;
            bool stands;
            if (litryn_general_edit_empty_stop(s->source, s->state.revision, s->syntax, post.start,
                                               post.start, &line, &stands, NULL) == LITRYN_OK &&
                stands)
            {
                post.start = line;
                post = litryn_live_selection_kept(s, post);
            }
        }
        post = update.committed ? post : (litryn_authored_edit_post_selection){0};
    }
    scope_plan_release(&change.scope);
    litryn_vector_destroy(&change.text);
    litryn_source_change_destroy(&change.made);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* A paragraph command's selection: `proof`, the paragraphs it takes, which read that, and what
 * stays selected. */
typedef struct paragraph_range
{
    native_selection proof;
    litryn_live_paragraphs_taken taken;
    litryn_authored_edit_selection kept;
    bool found;
} paragraph_range;

/* A caret in Source reaches its story's text through the character after it, or before it at a
 * paragraph's end; on a construct's header (`\\heading(level: 2){`), through its body. */
static litryn_result paragraph_range_get(litryn_live_session *s,
                                         litryn_live_format_selection selected,
                                         paragraph_range *out)
{
    litryn_authored_edit_selection probe = selected.source;
    const bool caret = !selected.visual && !probe.length;
    const size_t body = caret ? litryn_authored_header_body(s->syntax, probe.start) : SIZE_MAX;
    probe.start = body == SIZE_MAX ? probe.start : body;
    *out = (paragraph_range){.found = false};
    TRY(litryn_live_text_ready(s, selected));
    TRY(selected.visual ? litryn_live_selection_get(s, selected.target, &out->proof)
                        : litryn_live_source_reach(s, probe, &out->proof));
    out->kept = selected.visual ? out->proof.source : probe;
    for (unsigned after = 0; caret && !out->proof.owner && after < 2; ++after)
    {
        if (after && !probe.start)
        {
            break;
        }
        probe.start -= after;
        probe.length = 1;
        TRY(litryn_live_source_reach(s, probe, &out->proof));
        out->kept = selected.source;
        out->kept.start_affinity = out->kept.end_affinity =
            after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    const litryn_result r = out->proof.owner
                                ? litryn_live_paragraphs_taken_get(&out->proof, &out->taken)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
    out->found = r == LITRYN_OK;
    return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
}

/* `kept` with its end where a paragraph's text ends, `end`, if only blanks on its own lines stand
 * between: a command written round that text closes there. */
static litryn_result kept_within(const litryn_live_session *s, size_t end,
                                 litryn_authored_edit_selection *kept)
{
    const size_t until = kept->start + kept->length;
    size_t text = end;
    unsigned endings = 0;
    TRY(until > end ? kind_spaces(s, until, -1, end, &text, &endings) : LITRYN_OK);
    if (until > end && text == end && endings < 2)
    {
        kept->start = kept->start < end ? kept->start : end;
        kept->length = end - kept->start;
    }
    return LITRYN_OK;
}

/* What a selection's paragraphs stand in already of a list or a quote asked for, or what makes them
 * no body text: their items (kind_item), or the handles of their calls (kind_call_of). */
typedef struct kind_held
{
    litryn_vector items, calls;
    kind_item last; /* The item read last (kind_item_of). */
    bool named;     /* One is a heading with a name, which stays. */
} kind_held;

/* Paragraph `index`'s, collected: *held whether it stands in a list, or for QUOTE in a quote, and
 * clears *all where its list is not of the kind asked for. For BODY *held is whether it is that or
 * can be, and *all is cleared where it is not but can be. */
static litryn_result kind_holds(litryn_live_session *s, litryn_source_id id,
                                const litryn_evaluated_snapshot *view, size_t index,
                                litryn_live_paragraph_kind kind, kind_held *out, bool *held,
                                bool *all)
{
    if (kind == LITRYN_LIVE_KIND_QUOTE)
    {
        litryn_authored_handle quote;
        TRY(kind_call_of(s, id, view, index, kind, &quote, NULL));
        *held = litryn_authored_handle_is_valid(quote);
        return *held ? litryn_vector_append(&out->calls, &quote, 1) : LITRYN_OK;
    }
    if (kind == LITRYN_LIVE_KIND_BODY)
    {
        body_text body;
        TRY(body_text_of(s, id, view, index, &body));
        const bool goes = litryn_authored_handle_is_valid(body.call) && !body.named;
        out->named |= body.named;
        *held = body.is || goes;
        *all &= !goes;
        return goes ? litryn_vector_append(&out->calls, &body.call, 1) : LITRYN_OK;
    }
    TRY(kind_item_of(s, id, view, index, &out->last));
    *held = litryn_authored_handle_is_valid(out->last.item);
    *all &= !*held || out->last.ordered == (kind == LITRYN_LIVE_KIND_NUMBERED);
    return *held ? litryn_vector_append(&out->items, &out->last, 1) : LITRYN_OK;
}

/* What every paragraph a selection touches becomes (litryn_live_paragraph_kind_apply), or the style
 * `named` or the change `given` to each, `alone` where that is asked of one paragraph only: each
 * part is proved and planned through its own paragraph (paragraph_planned), then all are one
 * transaction. A list or a quote is written round the bytes the paragraphs stand in, a list's items
 * one to a line, the line endings between them its own; asked of paragraphs that all stand in one,
 * it goes. */
static litryn_result paragraph_kind(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_live_paragraph_kind kind, unsigned level, bool compact,
                                    const char *named, const paragraph_header *given, bool alone,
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
    paragraph_range at;
    litryn_result r = paragraph_range_get(s, selected, &at);
    if (r != LITRYN_OK || !at.found || (alone && at.taken.first != at.taken.last))
    {
        if (r == LITRYN_OK)
        {
            *out_info = info;
            *out_update = update;
            *out_post = post;
        }
        return r;
    }
    const native_selection *const proof = &at.proof;
    const litryn_source_id id = proof->owner->edits.identity.source_id;
    /* Written paragraph by paragraph, not round their bytes. */
    const bool each = named || given || kind == LITRYN_LIVE_KIND_HEADING;
    litryn_source_change change;
    litryn_vector extents = {0}; /* format_collect, one a paragraph with text. */
    kind_held held = {.last = no_item()};
    r = litryn_source_change_init(s->allocator, &change);
    r = r == LITRYN_OK ? litryn_vector_init(&extents, s->allocator, sizeof(format_collect),
                                            _Alignof(format_collect))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&held.items, s->allocator, sizeof(kind_item), _Alignof(kind_item))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&held.calls, s->allocator, sizeof(litryn_authored_handle),
                                 _Alignof(litryn_authored_handle))
            : r;
    const bool list = kind == LITRYN_LIVE_KIND_LIST || kind == LITRYN_LIVE_KIND_NUMBERED;
    bool all = true; /* Every paragraph already is what is asked. */
    bool refused = false;
    bool reasoned = false; /* `info` holds the first refused paragraph's reason. */
    bool apart = false;    /* One passed over parts the next one from those before. */
    size_t planned = 0;    /* Paragraphs that are what is asked, or are made it. */
    bool ending = false;   /* What stays selected starts at the end of a paragraph's text. */
    size_t next = at.taken.first;
    for (size_t p = next; r == LITRYN_OK && p <= at.taken.last;
         p = litryn_live_paragraphs_taken_next(&at.taken, p))
    {
        native_selection probe = *proof;
        apart |= list && p != next; /* Endnotes set between two of them part them too. */
        next = p + 1;
        const litryn_result proved = paragraph_selection(s, &probe, p);
        const bool text = proved == LITRYN_OK;
        r = proved == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : proved;
        r = text ? kept_within(s, probe.paragraph_end, &at.kept) : r;
        ending |= text && at.kept.start == probe.paragraph_end;
        bool is = false;
        r = r == LITRYN_OK && !each ? kind_holds(s, id, &proof->view, p, kind, &held, &is, &all)
                                    : r;
        if (is)
        {
            /* The list changes or stays, or the item leaves it; the quote stays, or goes. */
            apart = true;
            ++planned;
        }
        if (is || !text || kind == LITRYN_LIVE_KIND_BODY)
        {
            continue; /* One without text of its own (a blank line, an object's) is passed by. */
        }
        format_collect collect = {.into = &change, .paragraph = p};
        const paragraph_header header =
            given ? *given
                  : (paragraph_header){.heading = kind == LITRYN_LIVE_KIND_HEADING ? level : 0,
                                       .extent = kind != LITRYN_LIVE_KIND_HEADING,
                                       .list = list,
                                       .compact = compact};
        litryn_live_format_info got = {0};
        r = r == LITRYN_OK
                ? paragraph_planned(s, &probe, named, named ? NULL : &header, &collect, &got)
                : r;
        const bool takes = got.set_on && (each || kind_takes(kind, collect.core));
        if (r == LITRYN_OK && !takes)
        {
            /* Passed over, as a part of the text is by a format (EDITING "Formatting"). */
            const litryn_authored_edit_capability reason =
                got.set_on ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : got.reason;
            info.problem = reasoned ? info.problem : got.problem;
            info.reason = reasoned || !reason ? info.reason : reason;
            reasoned = true;
            apart |= list; /* A quote round the others holds it too. */
        }
        else if (r == LITRYN_OK)
        {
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
        bool own = true;
        if (count && !litryn_authored_handle_is_valid(proof->view.story_content))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = r == LITRYN_OK && list ? kind_flows(s, id, &proof->view, e, count) : r;
        for (size_t i = 1; i < count && !refused; ++i)
        {
            refused = e[i].extent[0] < e[i - 1].extent[1];
        }
        if (r == LITRYN_OK && !refused)
        {
            r = !list ? all || kind == LITRYN_LIVE_KIND_BODY
                            ? kind_unwrapped(s, id, &held.calls, &change, &own)
                            : kind_quotes(s, id, &proof->view, e, count, &change)
                : all ? kind_items_leave(s, id, &held.items, SIZE_MAX, &change, &post, &own)
                      : kind_list_edits(s, id, &proof->view,
                                        (const size_t[]){at.taken.first, at.taken.last},
                                        &held.items, &extents, kind == LITRYN_LIVE_KIND_NUMBERED,
                                        eol, &change, &own);
        }
        refused = refused || !own;
        info.reason = refused ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : info.reason;
    }
    if (r == LITRYN_OK && held.named && all)
    {
        refused = true;
        body_refused(s, true, at.kept.start, at.kept.length);
    }
    if (r == LITRYN_OK && !refused && planned)
    {
        info =
            (litryn_live_format_info){.state = all ? LITRYN_LIVE_FORMAT_ON : LITRYN_LIVE_FORMAT_OFF,
                                      .set_on = true,
                                      .reason = LITRYN_AUTHORED_EDIT_CAPABLE};
    }
    if (r == LITRYN_OK && info.set_on && apply && change.edits.length)
    {
        /* A field's own check (a bound value's kind, say) is asked of all the edits together. */
        r = change_made(s, id, given ? given->fields : NULL, &change, list && all, at.kept, ending,
                        &info, &update, &post);
    }
    litryn_vector_destroy(&held.calls);
    litryn_vector_destroy(&held.items);
    litryn_vector_destroy(&extents);
    litryn_source_change_destroy(&change);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* A kind as a bit of a set of them. */
#define KIND(name) (1u << LITRYN_LIVE_KIND_##name)
#define LISTS (KIND(LIST) | KIND(NUMBERED))
#define KINDS (KIND(HEADING) | LISTS | KIND(QUOTE))

/* What the paragraphs read so far are and can be made (litryn_live_paragraph_kinds_get): the kinds
 * one of them is, those one can be made, and those one can be made and is not. */
typedef struct kinds_read
{
    unsigned is, can, other;
    unsigned level;   /* Its headings', */
    bool levels;      /* which differ. */
    unsigned problem; /* What a list of the first that can be none would be (header_problem). */
    kind_item item;   /* The one read last (kind_item_of). */
    size_t context;   /* That of the paragraph read last for BODY, which all of it are alike in. */
    bool named;       /* One is a heading with a name (body_text). */
} kinds_read;

/* Whether paragraph `index`, proved in `p` or `empty`, can be made `kind`, as the change of it
 * plans that (paragraph_planned, empty_listed). */
static litryn_result kind_written(const litryn_live_session *s, const paragraph_proved *p,
                                  const empty_place *empty, size_t index,
                                  litryn_live_paragraph_kind kind, bool *out)
{
    const own_scope *const own = empty ? &empty->own : &p->own;
    const bool heading = kind == LITRYN_LIVE_KIND_HEADING;
    const bool outside = !heading && !kind_inside(own->core);
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_general_paragraph place;
    *out = (empty || p->found) && kind_takes(kind, own->core);
    if (!*out || (heading && (empty || own->core == LITRYN_AUTHORED_CORE_HEADING)))
    {
        return LITRYN_OK;
    }
    if (!empty)
    {
        TRY(paragraph_round(s, p, index, outside, &place, &capability));
        *out = capability == LITRYN_AUTHORED_EDIT_CAPABLE;
        return LITRYN_OK;
    }
    place = empty->round;
    if (outside && litryn_authored_handle_is_valid(own->call))
    {
        const size_t text[2] = {empty->at, empty->at + empty->marker.length};
        TRY(paragraph_place(s, &empty->proof.view, index, own->call, text, &place));
    }
    *out = place.start != SIZE_MAX;
    return LITRYN_OK;
}

/* Reads paragraph `index` of `story`, `empty` the place of one with nothing typed in it yet: what
 * it is, and of what it can be made what the ones before leave open. One without text of its own is
 * only what it stands in, as the change passes it by (paragraph_kind). */
static litryn_result kinds_add(litryn_live_session *s, const native_selection *story, size_t index,
                               const empty_place *empty, kinds_read *read)
{
    const litryn_source_id id = story->owner->edits.identity.source_id;
    const litryn_evaluated_snapshot *const view = &story->view;
    const bool holds =
        empty || litryn_text_paragraph_get(&view->records, index).logical_length != 0;
    const unsigned level =
        holds ? litryn_text_paragraph_of(&view->records, index)->heading_level : 0;
    litryn_authored_handle quote = litryn_authored_handle_null();
    size_t whole[2];
    size_t body[2];
    TRY((read->other & LISTS) == LISTS ? LITRYN_OK : kind_item_of(s, id, view, index, &read->item));
    TRY(read->other & KIND(QUOTE)
            ? LITRYN_OK
            : kind_call_of(s, id, view, index, LITRYN_LIVE_KIND_QUOTE, &quote, NULL));
    const bool listed = litryn_authored_handle_is_valid(read->item.item);
    const bool quoted = litryn_authored_handle_is_valid(quote);
    const unsigned held = (listed ? LISTS : 0) | (quoted ? KIND(QUOTE) : 0);
    const unsigned is = (level ? KIND(HEADING) : 0) | (held & KIND(QUOTE)) |
                        (!listed              ? 0
                         : read->item.ordered ? KIND(NUMBERED)
                                              : KIND(LIST));
    const unsigned open = KINDS & ~(read->other | (is & read->can));
    unsigned can = 0;
    bool takes = false;
    if (listed && open & LISTS)
    {
        TRY(litryn_live_call_extent(s, id, read->item.list, whole, body, &takes));
        can |= takes ? LISTS : 0;
    }
    if (quoted && open & KIND(QUOTE))
    {
        TRY(litryn_live_call_extent(s, id, quote, whole, body, &takes));
        can |= takes ? KIND(QUOTE) : 0;
    }
    if (open & ~held)
    {
        native_selection selected = *story;
        paragraph_proved p = {0};
        unsigned problem = 0;
        bool heading, round;
        const litryn_result text = empty ? LITRYN_OK : paragraph_selection(s, &selected, index);
        TRY(text == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : text);
        TRY(!empty && text == LITRYN_OK ? paragraph_prove(s, &selected, index, &p) : LITRYN_OK);
        TRY(kind_written(s, &p, empty, index, LITRYN_LIVE_KIND_HEADING, &heading));
        TRY(kind_written(s, &p, empty, index, LITRYN_LIVE_KIND_QUOTE, &round));
        if (round && open & ~held & LISTS)
        {
            const paragraph_header list = {.list = true};
            TRY(header_problem(view, index, empty ? &empty->own : &p.own, &list, &problem));
            read->problem = read->problem ? read->problem : problem;
        }
        can |= ((heading ? KIND(HEADING) : 0) | (round && !problem ? LISTS : 0) |
                (round ? KIND(QUOTE) : 0)) &
               ~held;
    }
    read->levels |= level && read->level && level != read->level;
    read->level = level ? level : read->level;
    read->is |= is;
    read->can |= can;
    read->other |= can & ~is;
    return LITRYN_OK;
}

/* Whether paragraph `index` is body text or can be made it. */
static litryn_result kinds_body(litryn_live_session *s, const native_selection *story, size_t index,
                                kinds_read *read)
{
    const litryn_source_id id = story->owner->edits.identity.source_id;
    const size_t context = litryn_text_paragraph_get(&story->view.records, index).context;
    size_t whole[2];
    size_t text[2];
    body_text body;
    bool takes = false;
    if (read->other & KIND(BODY) || context == read->context)
    {
        return LITRYN_OK;
    }
    read->context = context;
    TRY(body_text_of(s, id, &story->view, index, &body));
    TRY(litryn_authored_handle_is_valid(body.call) && !body.named
            ? litryn_live_call_extent(s, id, body.call, whole, text, &takes)
            : LITRYN_OK);
    read->named |= body.named;
    read->is |= body.is ? KIND(BODY) : 0;
    read->can |= body.is || takes ? KIND(BODY) : 0;
    read->other |= takes ? KIND(BODY) : 0;
    return LITRYN_OK;
}

litryn_result litryn_live_paragraph_kinds_get(litryn_live_session *s, litryn_live_edit_target id,
                                              litryn_live_paragraph_kinds *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_paragraph_kinds){0};
    const litryn_live_format_selection selected = {.visual = true, .target = id};
    kinds_read read = {.item = no_item(), .context = SIZE_MAX};
    empty_place place;
    paragraph_range at;
    bool empty;
    TRY(empty_place_get(s, selected, false, &place, &empty));
    if (empty)
    {
        TRY(kinds_add(s, &place.proof, place.index, &place, &read));
        TRY(kinds_body(s, &place.proof, place.index, &read));
    }
    else
    {
        TRY(paragraph_range_get(s, selected, &at));
        /* Certain once every kind is one that one of them could be made and is not. */
        for (size_t i = at.taken.first;
             at.found && i <= at.taken.last && read.other != (KINDS | KIND(BODY));
             i = litryn_live_paragraphs_taken_next(&at.taken, i))
        {
            const bool certain = (read.other & KINDS) == KINDS;
            const litryn_result r = certain ? LITRYN_OK : kinds_add(s, &at.proof, i, NULL, &read);
            TRY(r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r);
            TRY(kinds_body(s, &at.proof, i, &read));
        }
    }
    out->named = read.named && !(read.other & KIND(BODY));
    const unsigned none = out->named ? KIND(BODY) : 0;
    out->now = read.is & ~(read.other | none);
    out->can = read.can & ~none;
    out->level = (out->now & KIND(HEADING)) && !read.levels ? read.level : 0;
    out->problem = read.can & LISTS ? 0 : read.problem;
    return LITRYN_OK;
}

/* The style `named` or what `header` asks of the paragraphs a selection touches: of the empty one a
 * caret stands in, else of each; `alone` of one paragraph only. */
static litryn_result paragraphs_change(litryn_live_session *s,
                                       litryn_live_format_selection selected, bool alone,
                                       const char *named, const paragraph_header *header,
                                       litryn_live_format_info *info, litryn_live_update *update,
                                       litryn_authored_edit_post_selection *post)
{
    bool done = false;
    const litryn_result r =
        empty_paragraph(s, selected, NULL, named, header, true, &done, info, update, post);
    return r != LITRYN_OK || done ? r
                                  : paragraph_kind(s, selected, LITRYN_LIVE_KIND_HEADING, 1, false,
                                                   named, header, alone, true, info, update, post);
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
    return paragraphs_change(s, selected, false, name, NULL, info, update, post);
}

litryn_result litryn_live_paragraph_composition(litryn_live_session *s,
                                                litryn_live_format_selection selected,
                                                litryn_live_composition_change change,
                                                litryn_live_format_info *info,
                                                litryn_live_update *update,
                                                litryn_authored_edit_post_selection *post)
{
    const paragraph_header header = {.composition = &change};
    return paragraphs_change(s, selected, false, NULL, &header, info, update, post);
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
        if (values.paragraphs != 1 ||
            values.box_painted == (fields->action == LITRYN_LIVE_PARAGRAPH_BOX_ON))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* A text property of selected text is that text's; anything else is the paragraphs'. */
    const bool range = selected.visual ? selected.target.anchor != selected.target.focus
                                       : selected.source.length != 0;
    if (fields->action == LITRYN_LIVE_PARAGRAPH_SET && range && !fields->box && !fields->side &&
        litryn_property_class_of((const unsigned char *)fields->name, strlen(fields->name)) ==
            LITRYN_PROPERTY_TEXT)
    {
        const litryn_format_change change = {.property = fields->name,
                                             .value = fields->spelling,
                                             .length = fields->length,
                                             .mark = LITRYN_FORMAT_FORMAT,
                                             .on = true,
                                             .paragraphs = true};
        return litryn_live_text_format(s, selected, &change, true, fields->compact, fields, info,
                                       update, post);
    }
    const paragraph_header header = {.fields = fields};
    const bool alone = fields->action != LITRYN_LIVE_PARAGRAPH_SET &&
                       fields->action != LITRYN_LIVE_PARAGRAPH_CLEAR &&
                       fields->action != LITRYN_LIVE_PARAGRAPH_NO_STYLE;
    return paragraphs_change(s, selected, alone, NULL, &header, info, update, post);
}

litryn_result litryn_live_paragraph_kind_apply(
    litryn_live_session *s, litryn_live_format_selection selected, litryn_live_paragraph_kind kind,
    unsigned level, bool compact, bool apply, litryn_live_format_info *info,
    litryn_live_update *update, litryn_authored_edit_post_selection *post)
{
    if (!s || kind > LITRYN_LIVE_KIND_BODY ||
        (kind == LITRYN_LIVE_KIND_HEADING && (level < 1 || level > 6)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    const paragraph_header header = {.heading = level, .compact = compact};
    bool taken = false;
    TRY(empty_paragraph(s, selected, &kind, NULL, &header, apply, &taken, info, update, post));
    TRY(taken ? LITRYN_OK
              : litryn_live_empty_kind(s, selected, kind, level, compact, apply, &taken, info,
                                       update, post));
    return taken ? LITRYN_OK
                 : paragraph_kind(s, selected, kind, level, compact, NULL, NULL, false, apply, info,
                                  update, post);
}

/* What a level command is asked of: the empty paragraph a caret stands in (`vacant`), or those of
 * `at`; and what it takes of them, in the text's order. */
typedef struct level_asked
{
    empty_place empty;
    bool vacant;
    paragraph_range at;
    const native_selection *proof; /* Of either, */
    litryn_source_id id;           /* in this source. */
    litryn_vector places;          /* Where the text starts of each item one stands in, */
    litryn_vector headings;        /* and those (size_t both) that are headings in none. */
    kind_item item;                /* The item read last (kind_item_of). */
} level_asked;

static litryn_result level_take(litryn_live_session *s, litryn_live_level_of of, size_t index,
                                level_asked *out)
{
    const litryn_evaluated_snapshot *const view = &out->proof->view;
    size_t whole[2];
    size_t body[2];
    bool own = false;
    if (of != LITRYN_LIVE_LEVEL_HEADING)
    {
        TRY(kind_item_of(s, out->id, view, index, &out->item));
        TRY(litryn_authored_handle_is_valid(out->item.item)
                ? litryn_live_call_extent(s, out->id, out->item.item, whole, body, &own)
                : LITRYN_OK);
    }
    const bool heading = !own && of != LITRYN_LIVE_LEVEL_ITEM &&
                         litryn_text_paragraph_of(&view->records, index)->heading_level;
    return own       ? litryn_vector_append(&out->places, &body[0], 1)
           : heading ? litryn_vector_append(&out->headings, &index, 1)
                     : LITRYN_OK;
}

static litryn_result level_asked_get(litryn_live_session *s, litryn_live_format_selection selected,
                                     litryn_live_level_of of, level_asked *out)
{
    *out = (level_asked){.at = {.kept = selected.source}, .item = no_item()};
    TRY(litryn_vector_init(&out->places, s->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&out->headings, s->allocator, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_live_text_ready(s, selected));
    TRY(empty_place_get(s, selected, true, &out->empty, &out->vacant));
    TRY(out->vacant ? LITRYN_OK : paragraph_range_get(s, selected, &out->at));
    out->proof = out->vacant ? &out->empty.proof : &out->at.proof;
    out->id = litryn_live_revision_now(s).id;
    if (!out->vacant && !out->at.found)
    {
        /* Among an item's own lines, which show no text. */
        return selected.visual || of == LITRYN_LIVE_LEVEL_HEADING
                   ? LITRYN_OK
                   : litryn_vector_append(&out->places, &selected.source.start, 1);
    }
    out->id = out->proof->owner->edits.identity.source_id;
    if (out->vacant)
    {
        return level_take(s, of, out->empty.index, out);
    }
    litryn_live_paragraphs_taken *const taken = &out->at.taken;
    for (size_t p = taken->first; p <= taken->last; p = litryn_live_paragraphs_taken_next(taken, p))
    {
        TRY(level_take(s, of, p, out));
    }
    return LITRYN_OK;
}

/* The level a heading has one `step` on; 0 past the last, which *refusal names. */
static unsigned level_stepped(const level_asked *asked, size_t index, int step,
                              litryn_live_edit_refusal *refusal)
{
    const int level =
        (int)litryn_text_paragraph_of(&asked->proof->view.records, index)->heading_level + step;
    const bool past = level < 1 || level > 6;
    *refusal = !past       ? *refusal
               : level < 1 ? LITRYN_LIVE_EDIT_REFUSAL_HEADING_TOP
                           : LITRYN_LIVE_EDIT_REFUSAL_HEADING_BOTTOM;
    return past ? 0 : (unsigned)level;
}

/* The edits for all that is taken, and what the change leaves selected; *refusal why there are
 * none. */
static litryn_result levels_plan(litryn_live_session *s, level_asked *asked, bool deeper,
                                 bool compact, litryn_source_change *change, bool *ending,
                                 litryn_live_edit_refusal *refusal)
{
    static const litryn_live_edit_refusal refusals[] = {
        [LITRYN_LEVEL_DONE] = LITRYN_LIVE_EDIT_REFUSAL_NONE,
        [LITRYN_LEVEL_NO_ITEM] = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE,
        [LITRYN_LEVEL_OUTERMOST] = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_OUTERMOST,
        [LITRYN_LEVEL_FIRST] = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_FIRST,
        [LITRYN_LEVEL_DEEP] = LITRYN_LIVE_EDIT_REFUSAL_LEVEL_DEEP,
        [LITRYN_LEVEL_PROBLEM] = LITRYN_LIVE_EDIT_REFUSAL_PROBLEM};
    if (asked->places.length)
    {
        litryn_level_refusal stays = LITRYN_LEVEL_DONE;
        qsort(asked->places.data, asked->places.length, sizeof(size_t), place_order);
        TRY(litryn_list_level(s->allocator, s->source, s->state.revision, s->syntax,
                              asked->places.data, asked->places.length, deeper, compact, change,
                              &stays));
        *refusal = refusals[stays];
    }
    const size_t *heading = asked->headings.data;
    size_t left = asked->headings.length;
    paragraph_range *const at = &asked->at;
    for (size_t p = at->taken.first; at->found && p <= at->taken.last;
         p = litryn_live_paragraphs_taken_next(&at->taken, p))
    {
        native_selection probe = at->proof;
        const litryn_result proved = paragraph_selection(s, &probe, p);
        const bool text = proved == LITRYN_OK;
        TRY(proved == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : proved);
        TRY(text ? kept_within(s, probe.paragraph_end, &at->kept) : LITRYN_OK);
        *ending |= text && at->kept.start == probe.paragraph_end;
        if (!left || *heading != p)
        {
            continue;
        }
        ++heading;
        --left;
        const unsigned level = text ? level_stepped(asked, p, deeper ? 1 : -1, refusal) : 0;
        const paragraph_header header = {.heading = level, .compact = compact};
        format_collect collect = {.into = change, .paragraph = p};
        litryn_live_format_info got;
        TRY(level ? paragraph_planned(s, &probe, NULL, &header, &collect, &got) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The caret at `at` in an item with nothing typed in it, as the finished `change` leaves it: on the
 * marker that keeps the item's place, or that is written where a list is to follow in it. */
static litryn_authored_edit_post_selection vacant_kept(const litryn_source_change *change,
                                                       size_t at, bool marker)
{
    const litryn_source_edit *const edits = change->edits.data;
    const size_t length = sizeof(blankline) - 1;
    for (size_t i = 0; i < change->edits.length && !marker; ++i)
    {
        const litryn_source_edit *const e = &edits[i];
        marker = e->start <= at && at - e->start <= e->delete_length &&
                 e->insert_length >= length && !memcmp(e->insert, blankline, length);
    }
    return (litryn_authored_edit_post_selection){
        .start = kind_moved(edits, change->edits.length, at, false),
        .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .kind = marker ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                       : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START};
}

/* The planned `change` as one transaction, and what it leaves selected. */
static litryn_result levels_make(litryn_live_session *s, const level_asked *asked,
                                 litryn_source_change *change, bool ending, bool *made,
                                 litryn_live_update *out, litryn_authored_edit_post_selection *post)
{
    if (!asked->vacant)
    {
        litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_CAPABLE};
        TRY(change_made(s, asked->id, NULL, change, false, asked->at.kept, ending, &info, out,
                        post));
        *made = info.reason == LITRYN_AUTHORED_EDIT_CAPABLE;
        return LITRYN_OK;
    }
    const size_t marker = asked->empty.marker.length;
    TRY(change_finished(s, change));
    *post = vacant_kept(change, marker ? asked->empty.at : asked->empty.proof.source.start, marker);
    post->source_id = asked->id;
    return litryn_live_change_apply(s, NULL, change->edits.data, change->edits.length, false, made,
                                    out, post);
}

litryn_result litryn_live_paragraph_level(litryn_live_session *s,
                                          litryn_live_format_selection selected,
                                          litryn_live_level_of of, bool deeper, bool compact,
                                          litryn_live_update *out,
                                          litryn_authored_edit_post_selection *post)
{
    if (!s || !out || !post || of > LITRYN_LIVE_LEVEL_HEADING)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *post = (litryn_authored_edit_post_selection){0};
    litryn_live_edit_refusal refusal = of == LITRYN_LIVE_LEVEL_HEADING
                                           ? LITRYN_LIVE_EDIT_REFUSAL_HEADING_NONE
                                           : LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE;
    level_asked asked;
    litryn_source_change change = {0};
    bool ending = false;
    bool made = false;
    litryn_result r = level_asked_get(s, selected, of, &asked);
    r = r == LITRYN_OK ? litryn_source_change_init(s->allocator, &change) : r;
    if (r == LITRYN_OK && asked.vacant && asked.headings.length)
    {
        /* An empty heading, which has no text to change it round. */
        const unsigned level = level_stepped(&asked, asked.empty.index, deeper ? 1 : -1, &refusal);
        litryn_live_format_info info = {0};
        r = level ? litryn_live_paragraph_kind_apply(s, selected, LITRYN_LIVE_KIND_HEADING, level,
                                                     compact, true, &info, out, post)
                  : r;
        made = info.set_on;
    }
    else if (r == LITRYN_OK && (asked.places.length || asked.headings.length))
    {
        r = levels_plan(s, &asked, deeper, compact, &change, &ending, &refusal);
        refusal = change.edits.length ? LITRYN_LIVE_EDIT_REFUSAL_PROBLEM : refusal;
        r = r == LITRYN_OK && change.edits.length
                ? levels_make(s, &asked, &change, ending, &made, out, post)
                : r;
    }
    const size_t start = asked.vacant ? asked.empty.at : asked.at.kept.start;
    litryn_source_change_destroy(&change);
    litryn_vector_destroy(&asked.headings);
    litryn_vector_destroy(&asked.places);
    const bool no_item = refusal == LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE;
    if (r != LITRYN_OK || made || (no_item && of == LITRYN_LIVE_LEVEL_ITEM))
    {
        s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
        return r;
    }
    s->refusal = refusal;
    s->refusal_start = start;
    s->refusal_length = asked.vacant ? 0 : asked.at.kept.length;
    *post = (litryn_authored_edit_post_selection){0};
    return LITRYN_ERROR_INVALID_ARGUMENT;
}
