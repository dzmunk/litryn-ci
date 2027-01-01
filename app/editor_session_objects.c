/* Commands on the document's objects: pages, frames, threads, graphics, images, free objects and
 * objects in text, tables, figures, values, fonts and the page tree. */
#include "authored_edit.h"
#include "document_config.h"
#include "editor_session_internal.h"
#include "library.h"
#include "litryn/vector.h"
#include "object_options.h"
#include "source_form.h"
#include "source_length.h"
#include "source_trial.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

/* What a change of selected text leaves selected, `post`, or why it is refused. */
static litryn_result selected_done(litryn_editor_session *s, litryn_result r,
                                   const litryn_authored_edit_post_selection *post,
                                   litryn_editor_receipt *receipt)
{
    if (r != LITRYN_OK)
    {
        litryn_editor_session_named_refusal(s, receipt);
    }
    else if (post->source_id.value)
    {
        litryn_editor_session_named_range(s, post->revision, post->start, post->length, receipt);
    }
    return r;
}

litryn_result litryn_editor_session_table_edit_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_authored_edit_post_selection post = {0};
    litryn_result r = litryn_editor_session_selected(s, c, &selection);
    if (r == LITRYN_OK)
    {
        r = litryn_live_table_edit(s->live, selection, c->table_operation, c->compact_source,
                                   &receipt->update, &post, &receipt->refusal_problem);
        r = selected_done(s, r, &post, receipt);
    }
    return r;
}

litryn_result litryn_editor_session_paragraph_level_command(litryn_editor_session *s,
                                                            const litryn_editor_command *c,
                                                            litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_authored_edit_post_selection post = {0};
    litryn_result r = litryn_editor_session_selected(s, c, &selection);
    if (r == LITRYN_OK)
    {
        r = litryn_live_paragraph_level(s->live, selection, c->level_of, c->deeper,
                                        c->compact_source, &receipt->update, &post);
        r = selected_done(s, r, &post, receipt);
    }
    return r;
}

litryn_result litryn_editor_session_link_edit_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_authored_edit_post_selection post = {0};
    litryn_result r = !c->take_away && c->length && !c->text
                          ? LITRYN_ERROR_INVALID_ARGUMENT
                          : litryn_editor_session_selected(s, c, &selection);
    if (r == LITRYN_OK)
    {
        const char *const target = c->length ? c->text : "";
        r = litryn_live_link_edit(s->live, selection, c->take_away ? NULL : target, c->length,
                                  c->compact_source, &receipt->update, &post);
        r = selected_done(s, r, &post, receipt);
    }
    return r;
}

litryn_result litryn_editor_session_insert_command(litryn_editor_session *s,
                                                   const litryn_editor_command *c,
                                                   litryn_editor_receipt *receipt)
{
    litryn_live_format_selection selection;
    litryn_authored_edit_post_selection post = {0};
    litryn_result r = litryn_editor_session_selected(s, c, &selection);
    const bool reference = c->kind == LITRYN_EDITOR_REFERENCE;
    litryn_live_reference target = c->reference;
    if (r == LITRYN_OK && reference && (target.from || target.to))
    {
        r = target.from < target.to
                ? litryn_source_projection_to_byte(s->projection, c->revision, c->reference.from,
                                                   &target.from)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        r = r == LITRYN_OK ? litryn_source_projection_to_byte(s->projection, c->revision,
                                                              c->reference.to, &target.to)
                           : r;
    }
    if (r == LITRYN_OK)
    {
        if (c->kind == LITRYN_EDITOR_IMAGE)
        {
            r = litryn_live_insert_image(s->live, selection, c->insert_place, c->image->digest,
                                         c->text, c->length, c->compact_source, &receipt->update,
                                         &post, &receipt->refusal_problem);
        }
        else
        {
            r = litryn_live_insert(s->live, selection,
                                   reference ? LITRYN_LIVE_INSERT_LINE : c->insert_place, c->text,
                                   c->length, reference ? &target : NULL, c->compact_source,
                                   &receipt->update, &post, &receipt->refusal_problem);
        }
        r = selected_done(s, r, &post, receipt);
    }
    return r;
}

/* One page-geometry field of a \paginate, written as a checked edit; an invalid value
 * leaves the source unchanged, a refused paper with its problem in *problem. */
litryn_result litryn_editor_session_flow_set_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out, unsigned *problem)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&id, c) : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, c->length, 640, &bytes, &capacity)
                       : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_sequence_set(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, id.bytes,
            c->furniture_field, c->furniture_length, c->frame_columns, bytes, capacity, &edit);
        if (r != LITRYN_OK && c->furniture_field == LITRYN_PUBLISHING_SEQUENCE_LENGTHS + 6)
        {
            *problem = litryn_publishing_paper_problem(report.result, litryn_live_source(s->live),
                                                       c->revision, id.bytes);
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* One field of the document's identity into \\document: one source edit, one Undo step. */
litryn_result litryn_editor_session_document_identity_command(litryn_editor_session *s,
                                                              const litryn_editor_command *c,
                                                              litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value however long, with its field's name: at worst three bytes a byte, a
     * list of one-byte keywords each quoted and separated (`"a", `). */
    char *bytes = NULL;
    size_t capacity = 0;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = c->length > (SIZE_MAX - 256) / 3 ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
        capacity = 3 * c->length + 256;
        r = r == LITRYN_OK ? litryn_allocate(s->allocator, capacity, 1, (void **)&bytes) : r;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_identity(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->furniture_field, (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, capacity, 1);
    }
    return r;
}

/* One language's hyphenation exceptions (furniture_field 9; text the tag, NUL, then the words
 * as typed) written into \\document's record (litryn_exceptions_plan), or a \\document declared
 * with them: one source edit, one Undo step. A list the graph refuses names its problem (3260). */
litryn_result litryn_editor_session_exceptions_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt)
{
    const char *text = (const char *)c->text;
    const char *gap = c->length ? memchr(text, 0, c->length) : NULL;
    if (!gap)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t tag = (size_t)(gap - text);
    litryn_vector bytes;
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    litryn_source_edit edit = {0};
    bool declare = false;
    const litryn_source *source = litryn_live_source(s->live);
    litryn_authored_source_entry entry;
    if (r == LITRYN_OK)
    {
        r = litryn_live_frontend_prepare(s->live);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(litryn_live_authored(s->live), 0, &entry);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_exceptions_plan(s->allocator, source, entry.id, c->revision,
                                   litryn_live_authored(s->live), text, tag, gap + 1,
                                   c->length - tag - 1, &bytes, &edit, &declare, c->compact_source);
    }
    /* No \\document: one declared, placed as the identity's are. */
    char *declared = NULL;
    const size_t capacity = bytes.length + 8;
    if (r == LITRYN_OK && declare)
    {
        r = litryn_allocate(s->allocator, capacity, 1, (void **)&declared);
    }
    if (r == LITRYN_OK && declare)
    {
        litryn_publishing_report report = {0};
        litryn_publishing_view view;
        r = litryn_editor_session_publishing(s, c->revision, &report);
        r = r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
        r = r == LITRYN_OK ? litryn_publishing_get(report.result, &view) : r;
        if (r == LITRYN_OK)
        {
            r = litryn_publishing_document_identity(report.result, source, view.source_id,
                                                    c->revision, 9, bytes.data, bytes.length,
                                                    declared, capacity, &edit);
        }
        litryn_publishing_report_destroy(&report);
    }
    const bool changes = edit.delete_length || edit.insert_length;
    if (r == LITRYN_OK && changes)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = litryn_editor_session_proposal_resolves(s, &edit, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && changes)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1,
                                         &receipt->update);
    }
    if (declared)
    {
        litryn_deallocate(s->allocator, declared, capacity, 1);
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* Which document layers are non-printing, written into \\document: one source edit, one Undo
 * step. */
litryn_result litryn_editor_session_non_printing_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each layer's name and its separator. */
    size_t names = 0;
    for (size_t k = 0; r == LITRYN_OK && k < view.document_layer_count; ++k)
    {
        names += strlen(view.document_layers[k]) + 2;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, names, 32, &bytes, &capacity) : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_document_non_printing(report.result, litryn_live_source(s->live),
                                                    view.source_id, c->revision, c->layers,
                                                    c->layer_count, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A page producer's `numbering:` or `start:`: one source edit, one Undo step. */
litryn_result litryn_editor_session_page_numbering_command(litryn_editor_session *s,
                                                           const litryn_editor_command *c,
                                                           litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value, each byte written at most twice (escaped), however long. */
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r != LITRYN_OK ? r
        : c->length > SIZE_MAX / 4
            ? LITRYN_ERROR_OVERFLOW
            : litryn_editor_session_edit_room(&room, 2 * c->length, 256, &bytes, &capacity);
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_page_numbering(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field, (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A page producer's or the document's `header:` or `footer:` (LANGUAGE "Headers and footers"):
 * one source edit, one Undo step. */
litryn_result litryn_editor_session_margin_text_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out)
{
    unsigned char kinds[LITRYN_PUBLISHING_MARGIN_SLOTS];
    const char *texts[LITRYN_PUBLISHING_MARGIN_SLOTS];
    size_t lengths[LITRYN_PUBLISHING_MARGIN_SLOTS];
    const char *at = (const char *)c->text;
    const char *end = at ? at + c->length : at;
    for (size_t k = 0; k < LITRYN_PUBLISHING_MARGIN_SLOTS; ++k)
    {
        kinds[k] = (unsigned char)(c->composition_value >> (2 * k) & 3u);
        const char *stop = at;
        while (stop && stop < end && *stop)
        {
            ++stop;
        }
        if (!at || (stop == end) != (k + 1 == LITRYN_PUBLISHING_MARGIN_SLOTS))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        texts[k] = at;
        lengths[k] = (size_t)(stop - at);
        at = stop + (stop < end);
    }
    if (c->composition_value >> (2 * LITRYN_PUBLISHING_MARGIN_SLOTS) || !c->style)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value: its texts, the keys and the owner's new list, however long. */
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r != LITRYN_OK ? r
        : c->length > SIZE_MAX / 2
            ? LITRYN_ERROR_OVERFLOW
            : litryn_editor_session_edit_room(&room, c->length, 256, &bytes, &capacity);
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_margin_text_edit(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field, kinds, texts, lengths, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* Text typed on a page whose header or footer shows none or nothing (EDITING "Headers and footers
 * on the page"): written as typing writes it into the value that page shows, one source edit and
 * one Undo step, and the caret after it in that page's copy. */
litryn_result litryn_editor_session_margin_typed_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    const unsigned char *typed = c->text;
    size_t width = 0;
    if (!typed || !c->length || c->furniture_field > 1 ||
        litryn_utf8_text_length(typed, c->length) != c->length || memchr(typed, '\r', c->length) ||
        memchr(typed, '\n', c->length) ||
        !litryn_authored_edit_encode_typed(NULL, &width, typed, c->length, false, false, false))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the text as written, and for the value and the declaration it stands in. */
    litryn_spelling spelled;
    litryn_spelling room;
    litryn_spelling_init(&spelled, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    char *text = NULL;
    r = r == LITRYN_OK ? litryn_spelling_extend(&spelled, width, &text) : r;
    size_t written = 0;
    if (r == LITRYN_OK)
    {
        (void)litryn_authored_edit_encode_typed((unsigned char *)text, &written, typed, c->length,
                                                false, false, false);
    }
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, width, 256, &bytes, &capacity) : r;
    litryn_source_edit edit = {0};
    size_t at = SIZE_MAX;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_margin_text_typed(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->from,
            c->furniture_field, text, width, bytes, capacity, &edit, &at);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    if (r == LITRYN_OK && out->committed)
    {
        litryn_live_typed_caret(s->live, out->revision, at, c->from);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&spelled);
    return r;
}

/* A running head or the page count at the end of an artwork frame's text: one source edit, one
 * Undo step. */
litryn_result litryn_editor_session_decoration_field_command(litryn_editor_session *s,
                                                             const litryn_editor_command *c,
                                                             litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_spelling frame;
    litryn_spelling room;
    litryn_spelling_init(&frame, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&frame, c) : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, c->length, 96, &bytes, &capacity)
                       : r;
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_decoration_field(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            frame.bytes, c->furniture_field, c->frame_columns, c->composition_value,
            c->paragraph_choice, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&frame);
    return r;
}

/* A counter option (numbering, reset-at, mark-style, label-style) of a numbered kind, in its `for:`
 * style: one source edit, one Undo step. */
litryn_result litryn_editor_session_counter_style_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Room for the value, each byte written at most twice (escaped), and a figure's kind, however
     * long. */
    const size_t kind = c->style ? strlen(c->style) : 0;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r != LITRYN_OK ? r
        : c->length > SIZE_MAX / 4 || kind > SIZE_MAX / 4
            ? LITRYN_ERROR_OVERFLOW
            : litryn_editor_session_edit_room(&room, 2 * c->length + kind, 512, &bytes, &capacity);
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_counter_style(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->furniture_field, c->frame_columns, c->style, c->paragraph_choice,
            (const char *)c->text, c->length, bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

/* A graphic's colour from a swatch: one source edit, one Undo step. */
litryn_result litryn_editor_session_graphic_paint_command(litryn_editor_session *s,
                                                          const litryn_editor_command *c,
                                                          litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling color;
    litryn_spelling room;
    litryn_spelling_init(&color, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&color, c) : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, c->length, 64, &bytes, &capacity)
                       : r;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                            view.source_id, c->revision, c->style, color.bytes,
                                            bytes, capacity, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                         edit.delete_length || edit.insert_length ? 1 : 0, out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&color);
    return r;
}

/* One part of a graphic's stroke (LANGUAGE §5): one transaction, one Undo step. */
litryn_result litryn_editor_session_graphic_line_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The value, a line's or a paint's name among them, whole; an edge's names are written as
     * many as four times. */
    litryn_spelling value;
    litryn_spelling room;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&value, c) : r;
    r = r == LITRYN_OK && c->length > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK
            ? litryn_editor_session_edit_room(&room, 4 * c->length, 160, &bytes, &capacity)
            : r;
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK && c->furniture_field == 8)
    {
        /* Its overprint (LANGUAGE §5): none, fill, stroke or both. */
        r = litryn_publishing_graphic_overprint(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, c->style, value.bytes,
                                                bytes, capacity, plan.edits);
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK && c->furniture_field == 9)
    {
        /* Its paint as CMYK: four shares in percent, `80 10 0 20`, written as a record. */
        char share[4][8] = {{0}};
        char record[64];
        const int words =
            sscanf(value.bytes, "%7s %7s %7s %7s", share[0], share[1], share[2], share[3]);
        const int n = snprintf(record, sizeof(record), "(c: %s%%, m: %s%%, y: %s%%, k: %s%%)",
                               share[0], share[1], share[2], share[3]);
        r = words == 4 && n > 0 && (size_t)n < sizeof(record)
                ? litryn_publishing_graphic_paint(report.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, c->style, record,
                                                  bytes, capacity, plan.edits)
                : LITRYN_ERROR_INVALID_ARGUMENT;
        plan.count = r == LITRYN_OK && (plan.edits[0].delete_length || plan.edits[0].insert_length);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_line(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field, value.bytes, bytes, capacity, &plan, c->compact_source);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&value);
    return r;
}

/* One option of a box's own paint or corners (LANGUAGE §5): one transaction, one Undo step; a
 * fill naming no paint is refused with its problem in *problem. An empty value takes the box's own
 * part away (litryn_publishing_box_edit); the frame's other options need one. */
litryn_result litryn_editor_session_box_edit_command(litryn_editor_session *s,
                                                     const litryn_editor_command *c,
                                                     litryn_live_update *out, unsigned *problem)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && !c->length &&
        ((c->furniture_field >= 12 && c->furniture_field <= 15) || c->furniture_field == 30 ||
         c->furniture_field == 31))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling value;
    litryn_spelling room;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&room, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&value, c) : r;
    /* A stroke written out by edge holds its line four times. */
    r = r == LITRYN_OK && c->length > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK
            ? litryn_editor_session_edit_room(&room, 4 * c->length, 1024, &bytes, &capacity)
            : r;
    litryn_publishing_graphic_plan plan = {0};
    litryn_vector planned = {0};
    if (r == LITRYN_OK && (c->furniture_field == 30 || c->furniture_field == 31))
    {
        /* A frame's vertical-align or first-baseline. */
        r = litryn_publishing_frame_text_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 30, value.bytes, bytes, capacity, &plan, c->compact_source);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 13 && c->furniture_field <= 15)
    {
        /* A path frame's side, alignment or effect. */
        r = litryn_publishing_frame_path_option(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 13, value.bytes, bytes, capacity, plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK && c->furniture_field >= 41)
    {
        /* Side k of a style's box inset, 41 + k (litryn_options_edge_side): a length in points or
         * `0`, written `0pt`; empty, the style's own side taken away. */
        const char *name = NULL;
        const litryn_publishing_style *style = NULL;
        for (size_t i = 0; i < view.style_count && !style; ++i)
        {
            style = !strcmp(view.styles[i].id, c->style) ? &view.styles[i] : NULL;
        }
        litryn_spelling spelled;
        litryn_spelling_init(&spelled, s->allocator);
        litryn_vector record = {0};
        litryn_option_change change = {0};
        r = !style || style->library || style->whole.source_entry ||
                    !litryn_authored_handle_is_valid(style->call) || c->furniture_field > 44
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_publishing_box_spelling(report.result, 2, value.bytes, &name, &spelled);
        r = r == LITRYN_OK ? litryn_vector_init(&record, s->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? litryn_vector_init(&planned, s->allocator, 1, 1) : r;
        r = r == LITRYN_OK
                ? litryn_options_edge_side(
                      litryn_live_source(s->live), view.source_id, c->revision,
                      litryn_live_authored(s->live), style->call, name, c->furniture_field - 41,
                      (const unsigned char *)(c->length ? spelled.bytes : NULL),
                      c->length ? spelled.length : 0, c->compact_source, &record, &change)
                : r;
        litryn_source_edit edit = {0};
        r = r == LITRYN_OK && change.name
                ? litryn_options_plan(s->allocator, litryn_live_source(s->live), view.source_id,
                                      c->revision, litryn_live_authored(s->live), style->call, NULL,
                                      &change, 1, &planned, &edit, c->compact_source)
                : r;
        /* Its bytes in `planned`, kept until it is applied. */
        plan.edits[0] = edit;
        plan.count = r == LITRYN_OK && (edit.delete_length || edit.insert_length);
        litryn_vector_destroy(&record);
        litryn_spelling_destroy(&spelled);
    }
    else if (r == LITRYN_OK && c->furniture_field == 12)
    {
        /* A frame's shape (LANGUAGE §5): rectangle, ellipse or a declared outline's name. */
        r = litryn_publishing_frame_shape(report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, c->style, value.bytes, bytes,
                                          capacity, plan.edits, &plan.count);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_publishing_box_edit(report.result, litryn_live_source(s->live), view.source_id,
                                       c->revision, c->style, c->furniture_field,
                                       c->length ? value.bytes : "", bytes, capacity, &plan,
                                       c->compact_source);
        if (r != LITRYN_OK && c->length)
        {
            *problem = litryn_editor_session_fill_problem(report.result, c->furniture_field == 0,
                                                          value.bytes);
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_vector_destroy(&planned);
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&value);
    return r;
}

/* Rename one label and all its references: one transaction, one Undo step. */
litryn_result litryn_editor_session_label_rename_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    if (c->revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (c->length && memchr(c->text, 0, c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The new name, NUL-ended, however long. */
    litryn_vector name;
    litryn_result r = litryn_vector_init(&name, s->allocator, 1, 1);
    if (r == LITRYN_OK && c->length)
    {
        r = litryn_vector_append(&name, c->text, c->length);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&name, "", 1);
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&name);
        return r;
    }
    const char *to = name.data;
    r = litryn_live_frontend_prepare(s->live);
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_source_entry entry = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector edits = {0};
    litryn_vector entries = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                               _Alignof(litryn_source_edit));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&entries, s->allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_rename_plan(litryn_live_source(s->live), entry.id, authored, c->style,
                                        to, &edits, &entries);
    }
    /* In a book the declaration is this file's (book_target_elsewhere) and its references in
     * the other files follow it in the same transaction: the edits come grouped by file. */
    const litryn_source_edit *all = edits.data;
    const litryn_u32 *files = entries.data;
    size_t own = 0;
    while (r == LITRYN_OK && own < edits.length && !files[own])
    {
        ++own;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_editor_session_apply_with_files(s, c->revision, all, own, all + own, files + own,
                                                   edits.length - own, false, out);
    }
    litryn_vector_destroy(&entries);
    litryn_vector_destroy(&edits);
    litryn_vector_destroy(&name);
    return r;
}

const litryn_semantic_entry *litryn_editor_figure_at(const litryn_semantic_index *x, size_t ordinal)
{
    litryn_semantic_cursor figures = litryn_semantic_from(x, 0, 1u << LITRYN_SEMANTIC_FIGURE);
    const litryn_semantic_entry *figure = litryn_semantic_next(&figures);
    for (size_t i = 0; figure && i < ordinal; ++i)
    {
        figure = litryn_semantic_next(&figures);
    }
    return figure;
}

/* The source's bytes [from, to), appended. */
static litryn_result source_put(const litryn_source *source, litryn_u64 revision, size_t from,
                                size_t to, litryn_vector *out)
{
    const size_t at = out->length;
    litryn_result r = litryn_vector_reserve(out, at + (to - from));
    r = r == LITRYN_OK && to > from
            ? litryn_source_copy(source, revision, from, to - from, (char *)out->data + at)
            : r;
    out->length = r == LITRYN_OK ? at + (to - from) : at;
    return r;
}

/* The source's bytes [from, to) with `edits`, in order, apart and inside them, made: into `out`. */
static litryn_result edited_bytes(litryn_editor_session *s, size_t from, size_t to,
                                  const litryn_source_edit *edits, size_t count, litryn_vector *out)
{
    const litryn_source *const source = litryn_live_source(s->live);
    const litryn_u64 revision = litryn_source_revision(source);
    litryn_result r = litryn_vector_init(out, s->allocator, 1, 1);
    size_t read = from;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t upto = i < count ? edits[i].start : to;
        if (upto < read || upto > to || (i < count && edits[i].delete_length > to - upto))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = source_put(source, revision, read, upto, out);
        if (i < count)
        {
            r = r == LITRYN_OK ? litryn_form_put(out, edits[i].insert, edits[i].insert_length) : r;
            read = upto + edits[i].delete_length;
        }
    }
    return r;
}

/* An object's call, `length` bytes at `at`, and how it stands: on lines of its own, else after
 * words of its paragraph or first in it. */
typedef struct object_call
{
    size_t at, length;
    bool apart, in_line;
} object_call;

/* The problems the language finds in the call with `edits` made in it, into `out`
 * (litryn_trial_problem). */
static litryn_result call_problems(litryn_editor_session *s, const object_call *call,
                                   const litryn_source_edit *edits, size_t count,
                                   litryn_vector *out)
{
    const litryn_trial_place place = {.from = call->at,
                                      .to = call->at,
                                      .text = true,
                                      .before = call->apart     ? "x\n\n"
                                                : call->in_line ? "x "
                                                                : "",
                                      .after = call->apart ? "\n\nx" : " x"};
    litryn_vector bytes = {0};
    litryn_result r = litryn_vector_init(out, s->allocator, sizeof(litryn_trial_problem),
                                         _Alignof(litryn_trial_problem));
    r = r == LITRYN_OK ? edited_bytes(s, call->at, call->at + call->length, edits, count, &bytes)
                       : r;
    r = r == LITRYN_OK ? litryn_source_trial_text(s->live, &place, bytes.data, bytes.length, out)
                       : r;
    litryn_vector_destroy(&bytes);
    return r;
}

static size_t coded(const litryn_vector *problems, unsigned code)
{
    const litryn_trial_problem *const all = problems->data;
    size_t found = 0;
    for (size_t k = 0; k < problems->length; ++k)
    {
        found += all[k].code == code;
    }
    return found;
}

/* Whether the language takes the call `now` as `edits` make it, standing `then`: with no problem
 * it does not have as it is, a warning being none. One that has refuses, the receipt naming the
 * first. */
static litryn_result call_taken_as(litryn_editor_session *s, const object_call *now,
                                   const object_call *then, const litryn_source_edit *edits,
                                   size_t count, litryn_editor_receipt *receipt)
{
    litryn_vector had = {0};
    litryn_vector has = {0};
    litryn_result r = count ? call_problems(s, then, edits, count, &has) : LITRYN_OK;
    r = r == LITRYN_OK && has.length ? call_problems(s, now, NULL, 0, &had) : r;
    const litryn_trial_problem *const problem = has.data;
    for (size_t k = 0; r == LITRYN_OK && k < has.length; ++k)
    {
        if (problem[k].code < LITRYN_PUBLISHING_WARNING_BASE &&
            coded(&has, problem[k].code) > coded(&had, problem[k].code))
        {
            receipt->refusal_problem = problem[k].code;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_vector_destroy(&had);
    litryn_vector_destroy(&has);
    return r;
}

/* What the page shows of the object in text, a figure's picture included, whose call starts at
 * `at`: *shown where it is laid out at this revision, its size in *size. */
static litryn_result shown_at(litryn_editor_session *s, litryn_u64 revision, size_t stories,
                              size_t at, litryn_quantity_length size[2], litryn_object_shown *shown)
{
    litryn_result r = LITRYN_OK;
    for (size_t story = 0; r == LITRYN_OK && !shown->size && story < stories; ++story)
    {
        for (litryn_live_object_cursor cursor = {0}; r == LITRYN_OK && !shown->size; ++cursor.index)
        {
            litryn_live_text_object o;
            r = litryn_live_text_object_next(s->live, revision, story, &cursor, &o);
            if (r == LITRYN_OK && o.at == at)
            {
                memcpy(size, o.size, sizeof(o.size));
                shown->size = size;
                shown->align = o.align;
            }
        }
        r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    return r == LITRYN_ERROR_REVISION_MISMATCH ? LITRYN_OK : r;
}

/* A figure given one option, by its ordinal among the document's figures in logical order at this
 * exact revision: written on the figure or its picture, or removed when its value is empty, as an
 * object in text takes it (litryn_object_options_plan). */
litryn_result litryn_editor_session_figure_set_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt)
{
    static const char *const names[] = {"width", "height", "alt", "id", "anchor", "align", "span"};
    const unsigned field = c->furniture_field;
    litryn_vector value = {0}; /* As given, NUL-ended. */
    litryn_object_edits plan = {0};
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_result r = litryn_vector_init(&value, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_put(&value, c->text, c->length) : r;
    r = r == LITRYN_OK ? litryn_form_put(&value, "", 1) : r;
    r = r == LITRYN_OK ? litryn_editor_session_publishing(s, c->revision, &report) : r;
    r = r == LITRYN_OK && (report.outcome != LITRYN_PUBLISHING_READY ||
                           field > LITRYN_EDITOR_FIGURE_SPAN || memchr(value.data, 0, c->length))
            ? LITRYN_ERROR_INVALID_ARGUMENT
            : r;
    r = r == LITRYN_OK ? litryn_publishing_get(report.result, &view) : r;
    if (r == LITRYN_OK)
    {
        const litryn_semantic_index *x = litryn_publishing_semantics(report.result);
        const litryn_semantic_entry *figure = litryn_editor_figure_at(x, c->frame_columns);
        const bool id = field == LITRYN_EDITOR_FIGURE_ID;
        const bool laid = field == LITRYN_EDITOR_FIGURE_WIDTH ||
                          field == LITRYN_EDITOR_FIGURE_HEIGHT ||
                          field == LITRYN_EDITOR_FIGURE_ALIGN;
        litryn_quantity_length size[2];
        litryn_object_shown shown = {.sized = true};
        /* Another file of the book's figure is edited there. */
        r = !figure || litryn_semantic_origin(x, figure).source_entry ||
                    (id && !litryn_live_first_id(report.result, x, figure, value.data))
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : LITRYN_OK;
        r = r == LITRYN_OK && laid ? shown_at(s, c->revision, view.story_count,
                                              litryn_semantic_origin(x, figure).start, size, &shown)
                                   : r;
        const litryn_option_change change = {
            .name = names[field], .spelling = c->length ? value.data : NULL, .length = c->length};
        r = r == LITRYN_OK ? litryn_object_options_plan(s->allocator, litryn_live_source(s->live),
                                                        view.source_id, c->revision,
                                                        litryn_live_authored(s->live), figure->node,
                                                        id ? value.data : NULL, &change, !id,
                                                        &shown, &plan, c->compact_source)
                           : r;
        const litryn_authored_origin at =
            figure ? litryn_semantic_origin(x, figure) : (litryn_authored_origin){0};
        const object_call call = {.at = at.start, .length = at.length, .apart = true};
        r = r == LITRYN_OK ? call_taken_as(s, &call, &call, plan.edits, plan.count, receipt) : r;
    }
    litryn_publishing_report_destroy(&report);
    r = r == LITRYN_OK && plan.count
            ? litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                           plan.edits, plan.count, &receipt->update)
            : r;
    litryn_object_edits_destroy(&plan);
    litryn_vector_destroy(&value);
    return r;
}

litryn_result litryn_editor_session_frame_geometry_command(litryn_editor_session *s,
                                                           const litryn_editor_command *c,
                                                           litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&id, c) : r;
    char bytes[64 * LITRYN_PUBLISHING_FRAME_LENGTHS];
    litryn_publishing_geometry_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_frame_geometry(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, id.bytes,
            c->frame_fields, c->frame_lengths, bytes, sizeof(bytes), &plan, c->given);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &plan.edit, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&id);
    return r;
}

litryn_result litryn_editor_session_frame_thread_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling id;
    litryn_spelling_init(&id, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&id, c) : r;
    /* Each frame's spelling: its next frame's ID and "next:," (sized to the thread, DEVELOPMENT "No
     * artificial limits"). */
    size_t names = 0;
    for (size_t i = 0; i < c->frame_count; ++i)
    {
        names += strlen(c->frame_order[i]) + 8;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, names, 1, &bytes, &capacity) : r;
    litryn_publishing_thread_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_thread(report.result, litryn_live_source(s->live), view.source_id,
                                     c->revision, id.bytes, c->frame_order, c->frame_count, bytes,
                                     capacity, &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_publishing_thread_plan_destroy(&plan);
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&id);
    return r;
}

/* A shape drawn on a paginate's page (EDITOR_APP "Drawing on a paginate's page"): written free
 * at the start of the text line under its top left, its `x` and `y` its drawn place from that
 * line's column's left edge and top (litryn_live_free_anchor); its size, or a line's run, as drawn
 * (litryn_publishing_free_graphic). One structural edit, one Undo step. */
static litryn_result free_graphic(litryn_editor_session *s, const litryn_editor_command *c,
                                  const litryn_publishing *graph, size_t page,
                                  litryn_live_update *out, size_t *call_at)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    litryn_live_free_place place = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_live_free_anchor(s->live, c->revision, graph, page, c->graphic->lengths, &place);
    }
    litryn_publishing_graphic shape = *c->graphic;
    shape.lengths[0] = place.x;
    shape.lengths[1] = place.y;
    char bytes[8192];
    size_t start = SIZE_MAX;
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_free_graphic(graph, litryn_live_source(s->live), view.source_id,
                                           c->revision, &shape, &place.spot, bytes, sizeof(bytes),
                                           &plan, c->given, &start);
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    *call_at = r == LITRYN_OK ? start : SIZE_MAX;
    return r;
}

/* The current publication's graph (*report, to destroy whatever the outcome) and the object in
 * the text of the story named `story` (`length` bytes) that is its figure `figure`
 * (litryn_live_text_object_at); a \\figure only with `figures`, which takes no option and no
 * move. */
static litryn_result text_object_find(litryn_editor_session *s, litryn_u64 revision,
                                      const char *story, size_t length, size_t figure, bool figures,
                                      litryn_publishing_report *report,
                                      litryn_publishing_view *view, litryn_live_text_object *out)
{
    litryn_result r = litryn_editor_session_publishing(s, revision, report);
    if (r == LITRYN_OK)
    {
        r = report->outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report->result, view)
                                                       : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t found =
        r == LITRYN_OK ? litryn_publishing_story_named(report->result, story, length) : SIZE_MAX;
    r = r == LITRYN_OK && found == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    r = r == LITRYN_OK ? litryn_live_text_object_at(s->live, revision, found, figure, out) : r;
    return r == LITRYN_OK && (out->figure || out->list) && !figures ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                    : r;
}

/* Option `key`'s value on `command` as written, an exact length (none: *written false, *out
 * unchanged); a name or a share of the line refuses (RELATIONSHIP). */
static litryn_result written_length(litryn_editor_session *s, litryn_source_id id,
                                    litryn_authored_handle command, const char *key,
                                    litryn_authored_origin *origin, bool *written,
                                    litryn_quantity_length *out)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_handle value = {0};
    litryn_result r = litryn_semantic_option_origin(litryn_live_source(s->live), id, authored,
                                                    command, key, origin);
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_option_value(litryn_live_source(s->live), id, authored, command, key,
                                         &value);
    }
    *written = r == LITRYN_OK && litryn_authored_handle_is_valid(value);
    if (*written)
    {
        litryn_quantity_evaluation e;
        r = litryn_quantity_evaluate(s->allocator, litryn_live_source(s->live), id, authored, value,
                                     NULL, &e);
        if (r == LITRYN_OK &&
            (e.outcome != LITRYN_QUANTITY_EVALUATED || e.value.kind != LITRYN_QUANTITY_LENGTH ||
             e.value.as.length.em.numerator))
        {
            r = LITRYN_ERROR_RELATIONSHIP;
        }
        *out = r == LITRYN_OK ? e.value.as.length : *out;
    }
    return r;
}

/* The `width` an image writes as a share of its column, a denominator of 0 for none. */
static litryn_result written_share(litryn_editor_session *s, litryn_source_id id,
                                   litryn_authored_handle command, litryn_quantity_rational *share)
{
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    litryn_authored_handle value = {0};
    litryn_quantity_evaluation e = {0};
    litryn_result r = litryn_semantic_option_value(litryn_live_source(s->live), id, authored,
                                                   command, "width", &value);
    *share = (litryn_quantity_rational){0};
    if (r == LITRYN_OK && litryn_authored_handle_is_valid(value))
    {
        r = litryn_quantity_evaluate(s->allocator, litryn_live_source(s->live), id, authored, value,
                                     NULL, &e);
        if (r == LITRYN_OK && e.outcome == LITRYN_QUANTITY_EVALUATED &&
            e.value.kind == LITRYN_QUANTITY_RATIO && e.value.as.ratio.numerator)
        {
            *share = e.value.as.ratio;
        }
    }
    return r;
}

/* A free group, bare \\image, artwork use or visual call moved (its `x` and `y`) or, but a call,
 * resized (a group's `width` and `height`; an image's or a use's one written length, its width
 * when it writes none, the other following) by `delta`: its options written exactly, as one edit.
 * A width written as a share of its column stays one, in whole percent.
 * An unwritten `x` or `y` is zero, an unwritten size its laid-out box's; a size must stay
 * positive. A group fitting nothing is given `fit: stretch` with its size, so that what it holds
 * takes the box dragged, as the handle showed it. A call takes no option: its artwork sizes it. */
static litryn_result free_options_move(litryn_editor_session *s, litryn_u64 revision,
                                       litryn_source_id id, const litryn_live_text_object *o,
                                       const char *name, const litryn_quantity_length delta[2],
                                       size_t grip, litryn_vector *bytes, litryn_source_edit *edit,
                                       bool compact, litryn_form_given given)
{
    const bool group = !strncmp(name, "\\group", 6);
    if (grip && !o->sized)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A call: its artwork sizes it. */
    }
    static const char *const keys[] = {"x", "y", "width", "height"};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_quantity_length box[4] = {zero, zero, o->size[0], o->size[1]};
    bool written[4] = {false};
    const size_t fields = grip ? 4 : 2;
    unsigned units[4] = {0};
    litryn_authored_origin list;
    litryn_quantity_rational share = {0};
    litryn_result r = litryn_form_list(litryn_live_authored(s->live), o->command, &list);
    r = r == LITRYN_OK && grip && !group ? written_share(s, id, o->command, &share) : r;
    for (size_t k = 0; r == LITRYN_OK && k < fields; ++k)
    {
        if (k == 2 && share.denominator)
        {
            written[k] = true;
            continue;
        }
        litryn_authored_origin origin;
        r = written_length(s, id, o->command, keys[k], &origin, &written[k], &box[k]);
        units[k] = r == LITRYN_OK
                       ? litryn_form_unit(litryn_live_source(s->live), revision, origin, list)
                       : units[k];
    }
    const size_t side = written[3] && !written[2] ? 3 : 2;
    litryn_quantity_length before[4];
    memcpy(before, box, sizeof(box));
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_free_drag(
            grip, group ? LITRYN_PUBLISHING_FREE_BOX : LITRYN_PUBLISHING_FREE_SCALE, delta, box);
    }
    /* A proportional object writes one dimension; the other follows it. */
    litryn_form_box how = {.given = given};
    for (size_t k = 0; k < fields; ++k)
    {
        how.before[k] = &before[k];
        how.units[k] = k < 2 || group || k == side ? units[k] : LITRYN_PUBLISHING_UNIT_DERIVED;
    }
    r = r == LITRYN_OK ? litryn_form_settle_box(&how, box) : r;
    char spelled[4][128];
    litryn_option_change changes[5];
    size_t count = 0;
    for (size_t k = 0; r == LITRYN_OK && k < fields; ++k)
    {
        /* An unchanged position keeps its spelling. A group needs both dimensions. */
        const bool same = litryn_quantity_length_same(before[k], box[k]);
        if ((k >= 2 && !group && k != side) || (same && (k < 2 || written[k])))
        {
            continue;
        }
        r = k == 2 && share.denominator
                ? litryn_form_share(spelled[k], sizeof(spelled[k]), share, before[k], box[k])
                : litryn_form_length(spelled[k], sizeof(spelled[k]), box[k],
                                     given == LITRYN_FORM_EXACT ? LITRYN_PUBLISHING_UNIT_DERIVED
                                                                : units[k],
                                     units[k]);
        if (r == LITRYN_OK)
        {
            changes[count++] = (litryn_option_change){.name = keys[k],
                                                      .spelling = (const unsigned char *)spelled[k],
                                                      .length = strlen(spelled[k])};
        }
    }
    litryn_authored_origin fit;
    if (r == LITRYN_OK && grip && group &&
        litryn_semantic_option_origin(litryn_live_source(s->live), id,
                                      litryn_live_authored(s->live), o->command, "fit",
                                      &fit) == LITRYN_OK &&
        !fit.length)
    {
        changes[count++] = (litryn_option_change){
            .name = "fit", .spelling = (const unsigned char *)"stretch", .length = 7};
    }
    return r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id,
                                                revision, litryn_live_authored(s->live), o->command,
                                                NULL, changes, count, bytes, edit, compact)
                          : r;
}

/* Whether object call `command` stands on lines of its own (`anchor:` above, top or bottom, as
 * written). */
static litryn_result written_apart(litryn_editor_session *s, litryn_u64 revision,
                                   litryn_source_id id, litryn_authored_handle command, bool *apart)
{
    const litryn_source *source = litryn_live_source(s->live);
    litryn_authored_origin anchor = {0};
    char kind[8] = {0};
    litryn_result r = litryn_semantic_option_origin(source, id, litryn_live_authored(s->live),
                                                    command, "anchor", &anchor);
    if (r == LITRYN_OK && anchor.length && anchor.length < sizeof(kind))
    {
        r = litryn_source_copy(source, revision, anchor.start, anchor.length, kind);
    }
    *apart = !strcmp(kind, "above") || !strcmp(kind, "top") || !strcmp(kind, "bottom");
    return r;
}

/* What leaves the source with an object's call [at, end) when the call moves: [*from, *until),
 * the call with a space that would stand doubled or at a line's end, or for one on lines of its
 * own the blank line after it (before it, last in its text). A call `alone` on its line
 * (litryn_form_own_line) takes that line with it. */
static litryn_result call_taken(litryn_editor_session *s, litryn_u64 revision, size_t at,
                                size_t end, bool apart, bool *alone, size_t *from, size_t *until)
{
    const litryn_source *source = litryn_live_source(s->live);
    const litryn_result lone = litryn_form_own_line(source, revision, at, end, alone, from, until);
    if (lone != LITRYN_OK || *alone)
    {
        return lone;
    }
    const size_t length = litryn_live_get(s->live).source_length;
    char before[2] = {0};
    char after[2] = {0};
    const size_t back = at < 2 ? at : 2;
    const size_t ahead = length - end < 2 ? length - end : 2;
    litryn_result r =
        back ? litryn_source_copy(source, revision, at - back, back, before + 2 - back) : LITRYN_OK;
    r = r == LITRYN_OK && ahead ? litryn_source_copy(source, revision, end, ahead, after) : r;
    *from = at;
    *until = end;
    if (apart && after[0] == '\n' && after[1] == '\n' &&
        (before[1] == '\n' || before[1] == '{' || !back))
    {
        *until += 2;
    }
    else if (apart && before[0] == '\n' && before[1] == '\n' && (after[0] == '}' || !ahead))
    {
        *from -= 2;
    }
    else if (!apart && before[1] == ' ' &&
             (after[0] == ' ' || after[0] == '\n' || after[0] == '}' || !ahead))
    {
        *from -= 1;
    }
    else if (!apart && after[0] == ' ' && (before[1] == '\n' || before[1] == '{' || !back))
    {
        *until += 1;
    }
    return r;
}

/* A free object's call `o` carried to the start of the line of its page's text nearest `point`,
 * paper-local on its page (litryn_live_free_anchor), its `x` and `y` written from there and
 * `changes` (`count` at most 16) besides, as edits[0..*parts) into `bytes`: the call taken from
 * its place (call_taken, `apart` its anchor as written) and written there, on a line of its own
 * where a drawing there would be, or, where that line starts at the call, written in place of it
 * and what leaves with it. *parts is zero, nothing
 * planned, where no line of the text stands on the page or the page is no paginate's, and for a
 * move from `was` (not NULL) where the line is in its anchor paragraph or is the line nearest
 * `was`: a nudge along the line it stands by keeps its anchor, a move to another line of another
 * paragraph anchors it there. *call_at, where any parts are planned: the byte the call starts at
 * once they are applied. */
static litryn_result
free_reanchor(litryn_editor_session *s, litryn_u64 revision, litryn_source_id id,
              const litryn_publishing *graph, const litryn_live_text_object *o, bool apart,
              const litryn_quantity_length point[2], const litryn_quantity_length *was,
              const litryn_option_change *changes, size_t count, litryn_vector *bytes,
              litryn_source_edit edits[2], size_t *parts, size_t *call_at, bool compact)
{
    *parts = 0;
    litryn_publishing_view view;
    litryn_live_free_place place = {0};
    litryn_result r =
        count <= 16 ? litryn_publishing_get(graph, &view) : LITRYN_ERROR_INVALID_ARGUMENT;
    if (r == LITRYN_OK && o->frame >= view.frame_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_free_place before = {.story = o->story, .paragraph = o->paragraph};
    const size_t page = r == LITRYN_OK ? litryn_publishing_frame_at(view.order, o->frame).page : 0;
    r = r == LITRYN_OK ? litryn_live_free_anchor(s->live, revision, graph, page, point, &place) : r;
    r = r == LITRYN_OK && was
            ? litryn_live_free_anchor(s->live, revision, graph, page, was, &before)
            : r;
    if (r == LITRYN_ERROR_INVALID_ARGUMENT || place.paragraph == SIZE_MAX ||
        (was && place.story == o->story && place.paragraph == o->paragraph) ||
        (was && place.story == before.story && place.spot.at == before.spot.at))
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    /* Its options there: `x` and `y` from that line, which stands where its text puts it, to the
     * nearest step of the unit its call uses; and the changes given. */
    char spelled[2][128] = {{0}};
    litryn_option_change all[18];
    litryn_authored_origin list = {0};
    if (count)
    {
        memcpy(all, changes, count * sizeof(*changes));
    }
    r = r == LITRYN_OK ? litryn_form_list(litryn_live_authored(s->live), o->command, &list) : r;
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        litryn_authored_origin origin = {0};
        r = litryn_semantic_option_origin(litryn_live_source(s->live), id,
                                          litryn_live_authored(s->live), o->command, k ? "y" : "x",
                                          &origin);
        const unsigned unit = litryn_form_unit(litryn_live_source(s->live), revision, origin, list);
        litryn_quantity_length from = k ? place.y : place.x;
        r = r == LITRYN_OK ? litryn_form_settle(LITRYN_FORM_DRAGGED, unit, NULL, false, &from) : r;
        r = r == LITRYN_OK ? litryn_form_length(spelled[k], sizeof(spelled[k]), from, unit, unit)
                           : r;
        all[count + k] = (litryn_option_change){.name = k ? "y" : "x",
                                                .spelling = (const unsigned char *)spelled[k],
                                                .length = strlen(spelled[k])};
    }
    litryn_object_edits planned = {0};
    litryn_vector called = {0};
    const litryn_object_shown shown = {
        .free = o->free, .sized = o->sized, .size = o->size, .align = o->align};
    bool alone = false;
    size_t from = 0;
    size_t until = 0;
    r = r == LITRYN_OK ? litryn_vector_init(&called, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_object_options_plan(s->allocator, litryn_live_source(s->live), id, revision,
                                         litryn_live_authored(s->live), o->command, NULL, all,
                                         count + 2, &shown, &planned, compact)
            : r;
    r = r == LITRYN_OK
            ? call_taken(s, revision, o->at, o->at + o->length, apart, &alone, &from, &until)
            : r;
    const size_t end = o->at + o->length;
    const litryn_source_edit edit =
        planned.count ? planned.edits[0] : (litryn_source_edit){.start = o->at};
    if (r == LITRYN_OK &&
        (planned.count > 1 || edit.start < o->at || edit.delete_length > end - edit.start))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = o->length - edit.delete_length + edit.insert_length;
    r = r == LITRYN_OK ? litryn_vector_reserve(&called, length) : r;
    if (r == LITRYN_OK)
    {
        /* The call as it will read. */
        char *call = called.data;
        const size_t head = edit.start - o->at;
        const size_t tail = end - edit.start - edit.delete_length;
        r = litryn_source_copy(litryn_live_source(s->live), revision, o->at, head, call);
        if (edit.insert_length) /* One that changes nothing inserts no bytes. */
        {
            memcpy(call + head, edit.insert, edit.insert_length);
        }
        r = r == LITRYN_OK ? litryn_source_copy(litryn_live_source(s->live), revision, end - tail,
                                                tail, call + head + edit.insert_length)
                           : r;
        /* Where the text goes on at the call, it is written in place of what leaves: on the line it
         * has, when it has one and stands in its text there. */
        const size_t at = place.spot.at;
        const bool there = at >= from && at <= until;
        if (there && alone && !place.spot.own)
        {
            from = o->at;
            until = end;
        }
        const size_t in = there && !alone ? from : at;
        const size_t past = there && !alone ? until : at;
        size_t lead = 0;
        r = r != LITRYN_OK ? r
            : place.spot.own
                ? litryn_form_line(litryn_live_source(s->live), revision, s->allocator, in, past,
                                   place.spot.deeper, call, length, bytes, &lead)
                : litryn_form_put(bytes, call, length);
        const litryn_source_edit taken = {.start = from,
                                          .delete_length = until - from,
                                          .insert = there ? bytes->data : NULL,
                                          .insert_length = there ? bytes->length : 0};
        const litryn_source_edit placed = {
            .start = at, .insert = bytes->data, .insert_length = bytes->length};
        edits[0] = at < from ? placed : taken;
        edits[1] = at < from ? taken : placed;
        *parts = r != LITRYN_OK ? 0 : there ? 1 : 2;
        /* Before or after what leaves. */
        *call_at = lead + (there ? from : at < from ? at : at - (until - from));
    }
    litryn_vector_destroy(&called);
    litryn_object_edits_destroy(&planned);
    return r;
}

/* Where byte `at` of the source stands once `edits`, ordered and apart, are applied: moved by
 * those before it, SIZE_MAX where one replaces it. */
static size_t edited_at(const litryn_source_edit *edits, size_t count, size_t at)
{
    size_t moved = at;
    for (size_t k = 0; k < count; ++k)
    {
        if (edits[k].start + edits[k].delete_length <= at)
        {
            moved = moved - edits[k].delete_length + edits[k].insert_length;
        }
        else if (edits[k].start <= at)
        {
            return SIZE_MAX;
        }
    }
    return moved;
}

/* A free object moved or resized with Select (EDITOR_APP "Objects in text"): found by its story
 * and its index among the story's figures in the current publication, its values displaced
 * exactly. A drawn rectangle, ellipse or line is moved or resized as drawn
 * (litryn_publishing_free_graphic_move); any other free object by its options
 * (free_options_move). One structural edit, one Undo step; *call_at, where its call then starts:
 * where it was, or where it is carried to. */
litryn_result litryn_editor_session_free_move_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_live_update *out, size_t *call_at)
{
    *call_at = SIZE_MAX;
    if (c->length <= 16 || c->to > 63 || memchr((const char *)c->text + 16, 0, c->length - 16))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *t = c->text;
    litryn_quantity_length delta[2];
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_u64 word = 0;
        for (size_t i = 0; i < 8; ++i)
        {
            word = word << 8 | t[8 * k + i];
        }
        const bool negative = word >> 63;
        const litryn_u64 magnitude = negative ? 0u - word : word;
        if (magnitude > (litryn_u64)LITRYN_LIVE_STEPS * 1000000u)
        {
            return LITRYN_ERROR_LIMIT;
        }
        delta[k] = litryn_live_steps(magnitude, negative);
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, (const char *)t + 16, c->length - 16,
                                       c->from, false, &report, &view, &o);
    r = r == LITRYN_OK && !o.free ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    /* Its command's name, which says how it is drawn. */
    char name[12] = {0};
    const litryn_authored_origin head = {.start = o.at, .length = o.length < 11 ? o.length : 11};
    r = r == LITRYN_OK
            ? litryn_authored_result_copy_origin(litryn_live_authored(s->live), &head,
                                                 view.source_id, litryn_live_source(s->live), name)
            : r;
    const bool drawn = !strncmp(name, "\\rectangle(", 11) || !strncmp(name, "\\ellipse(", 9) ||
                       !strncmp(name, "\\line(", 6);
    /* A drawn shape's `x` and `y` as written, exact: a name or a share of the line refuses. */
    litryn_authored_origin origins[2] = {{0}, {0}};
    litryn_quantity_length place[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                       {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    for (size_t k = 0; r == LITRYN_OK && drawn && k < 2; ++k)
    {
        bool written = false;
        r = written_length(s, view.source_id, o.command, k ? "y" : "x", &origins[k], &written,
                           &place[k]);
    }
    char bytes[8192];
    litryn_publishing_graphic_plan plan = {0};
    litryn_vector spelled = {0};
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK && drawn)
    {
        r = litryn_publishing_free_graphic_move(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, o.at, origins,
            place, delta, c->to, bytes, sizeof(bytes), &plan, c->given);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&spelled, s->allocator, 1, 1);
        r = r == LITRYN_OK ? free_options_move(s, c->revision, view.source_id, &o, name, delta,
                                               c->to, &spelled, &edit, c->compact_source, c->given)
                           : r;
    }
    /* Moved out of its anchor's paragraph, it anchors at the line nearest its top left there. */
    litryn_vector carried = {0};
    litryn_source_edit edits[2];
    size_t parts = 0;
    size_t carried_to = SIZE_MAX;
    r = r == LITRYN_OK && !c->to && o.placed ? litryn_vector_init(&carried, s->allocator, 1, 1) : r;
    if (r == LITRYN_OK && !c->to && o.placed)
    {
        litryn_quantity_length point[2];
        for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
        {
            litryn_quantity_outcome outcome;
            litryn_quantity sum;
            r = litryn_quantity_binary(
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = o.top_left[k]},
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = delta[k]},
                LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &sum);
            r = r == LITRYN_OK && outcome != LITRYN_QUANTITY_EVALUATED ? LITRYN_ERROR_LIMIT : r;
            point[k] = sum.as.length;
        }
        r = r == LITRYN_OK ? free_reanchor(s, c->revision, view.source_id, report.result, &o, false,
                                           point, o.top_left, NULL, 0, &carried, edits, &parts,
                                           &carried_to, c->compact_source)
                           : r;
    }
    litryn_publishing_report_destroy(&report);
    const size_t kept = edit.delete_length || edit.insert_length ? 1 : 0;
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = parts
                ? litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, parts, out)
            : drawn
                ? litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits,
                                               plan.count, out)
                : litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, kept, out);
    }
    if (r == LITRYN_OK)
    {
        *call_at = parts   ? carried_to
                   : drawn ? edited_at(plan.edits, plan.count, o.at)
                           : edited_at(&edit, kept, o.at);
    }
    litryn_vector_destroy(&carried);
    litryn_vector_destroy(&spelled);
    return r;
}

/* The options Properties writes on an object in text (EDITOR_APP "Objects in text"). */
static const char *const text_object_options[] = {
    "x",         "y",        "width",    "height",     "fill",        "stroke", "wrap",
    "wrap-side", "wrap-gap", "anchor",   "align",      "span",        "alt",    "route",
    "turn-at",   "corner",   "label-at", "label-side", "label-style", "label"};

/* The one of them `name` begins with up to `end`, or NULL. */
static const char *text_object_option(const char *name, size_t length)
{
    const char *found = NULL;
    for (size_t k = 0; !found && k < sizeof(text_object_options) / sizeof(*text_object_options);
         ++k)
    {
        const char *const option = text_object_options[k];
        found = strlen(option) == length && !memcmp(name, option, length) ? option : NULL;
    }
    return found;
}

bool litryn_editor_session_text_object_option(const char *name)
{
    return text_object_option(name, strlen(name)) != NULL;
}

static bool on_own_lines(const char *anchor)
{
    return !strcmp(anchor, "above") || !strcmp(anchor, "top") || !strcmp(anchor, "bottom");
}

/* The edits that part an object from the text or the object before and after it by a blank line,
 * when it is to stand on lines of its own (litryn_form_parting), round those made in its call:
 * edits[0..*parts), their bytes in `partings`. */
static litryn_result parted(litryn_editor_session *s, litryn_u64 revision,
                            const litryn_live_text_object *o, bool apart,
                            const litryn_object_edits *plan, litryn_vector partings[2],
                            litryn_source_edit edits[6], size_t *parts)
{
    litryn_result r = LITRYN_OK;
    *parts = 0;
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        litryn_source_edit parting = {0};
        size_t until = 0;
        r = litryn_vector_init(&partings[k], s->allocator, 1, 1);
        r = r == LITRYN_OK && apart
                ? litryn_form_parting(litryn_live_source(s->live), revision, s->allocator,
                                      k ? o->at + o->length : o->at, k ? 1 : -1, 2, &partings[k],
                                      &parting.start, &until)
                : r;
        parting.delete_length = until - parting.start;
        parting.insert = partings[k].data;
        parting.insert_length = partings[k].length;
        for (size_t e = 0; k && e < plan->count; ++e)
        {
            edits[(*parts)++] = plan->edits[e];
        }
        if (r == LITRYN_OK && parting.insert_length)
        {
            edits[(*parts)++] = parting;
        }
    }
    return r;
}

/* The options a payload gives an object: its story's name, then each option's name, `wrap-gap.left`
 * for an edge of one, and value, NUL after each; an empty value takes the option out. */
typedef struct given_options
{
    litryn_option_change changes[sizeof(text_object_options) / sizeof(*text_object_options)];
    size_t count;
    const char *anchor; /* The anchor given, or NULL. */
    bool placed;        /* It gives an `x` or a `y`. */
} given_options;

static bool read_given(const char *at, const char *end, given_options *out)
{
    *out = (given_options){0};
    while (at < end)
    {
        const char *const value = at + strlen(at) + 1;
        const char *const dot = strchr(at, '.');
        const char *const part = dot ? dot + 1 : NULL;
        const char *const name =
            text_object_option(at, dot ? (size_t)(dot - at) : (size_t)(value - at) - 1);
        if (value >= end || out->count == sizeof(out->changes) / sizeof(*out->changes) || !name)
        {
            return false;
        }
        for (size_t k = 0; k < out->count; ++k)
        {
            if (!strcmp(out->changes[k].name, name))
            {
                return false;
            }
        }
        const size_t length = strlen(value);
        out->anchor = !strcmp(name, "anchor") ? value : out->anchor;
        out->placed = out->placed || !strcmp(name, "x") || !strcmp(name, "y");
        out->changes[out->count++] =
            (litryn_option_change){.name = name,
                                   .part = part,
                                   .spelling = length ? (const unsigned char *)value : NULL,
                                   .length = length};
        at = value + length + 1;
    }
    return true;
}

/* An object in its line takes no place of its own: `word`, an `align` given it, is its paragraph's,
 * as for the text of that line. */
static litryn_result aligned_in_line(litryn_editor_session *s, const litryn_live_text_object *o,
                                     const litryn_option_change *word, bool compact,
                                     litryn_editor_receipt *receipt)
{
    litryn_composition_spec spec = {0};
    const bool inherit = !word->length;
    if (!inherit && litryn_composition_apply(&spec, "align", word->spelling, word->length, NULL) !=
                        LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_live_state now = litryn_live_get(s->live);
    litryn_live_format_selection selected = {
        .target = {.epoch = now.epoch, .revision = now.revision},
        .source = {o->at, o->length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                   LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    /* Its source holds no text: the line it stands in is found where it is shown. */
    litryn_authored_edit_selection shown;
    const litryn_result placed = litryn_live_reveal(s->live, selected, &shown, &selected.target);
    if (placed != LITRYN_OK)
    {
        return placed;
    }
    selected.visual = true;
    const litryn_live_composition_change change = {
        .field = LITRYN_COMPOSITION_ALIGNMENT,
        .value = inherit ? 0 : litryn_composition_value(&spec, LITRYN_COMPOSITION_ALIGNMENT),
        .inherit = inherit,
        .compact = compact};
    litryn_authored_edit_post_selection post = {0};
    const litryn_result r = litryn_live_paragraph_composition(
        s->live, selected, change, &receipt->format, &receipt->update, &post);
    receipt->refusal_problem = receipt->format.problem;
    return r == LITRYN_OK && !receipt->format.set_on ? LITRYN_ERROR_INVALID_ARGUMENT : r;
}

/* An object in text given options from Properties, each written as spelled, or removed when its
 * spelling is empty, on the call that takes it, with what goes with it
 * (litryn_object_options_plan). What the language does not take there refuses, naming the problem
 * (call_taken_as). One given `anchor: free` with no place stays where it is painted: its call goes
 * to the start of the line nearest its top left, its `x` and `y` from there (free_reanchor); one
 * given `above`, `top` or `bottom` stands on lines of its own. An alignment alone, given to one in
 * its line, is its paragraph's. One structural edit, one Undo step.
 * *call_at, where its call then starts. */
litryn_result litryn_editor_session_text_object_set_command(litryn_editor_session *s,
                                                            const litryn_editor_command *c,
                                                            litryn_editor_receipt *receipt,
                                                            size_t *call_at)
{
    *call_at = SIZE_MAX;
    const char *const text = c->text;
    const char *const end = text + c->length;
    const char *const gap = c->length ? memchr(text, 0, c->length) : NULL;
    given_options given;
    if (!gap || end[-1] || !read_given(gap + 1, end, &given))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, text, (size_t)(gap - text), c->from, true,
                                       &report, &view, &o);
    r = r == LITRYN_OK && o.list ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    if (r == LITRYN_OK && o.in_line && given.count == 1 && !strcmp(given.changes[0].name, "align"))
    {
        litryn_publishing_report_destroy(&report);
        return aligned_in_line(s, &o, given.changes, c->compact_source, receipt);
    }
    const litryn_source_id id = view.source_id;
    const litryn_publishing_line_ends *const ends =
        r == LITRYN_OK ? litryn_live_line_ends(&view, o.artwork) : NULL;
    const litryn_object_shown shown = {.free = o.free,
                                       .sized = o.sized || o.figure,
                                       .size = o.size,
                                       .align = o.align,
                                       .routed = ends && ends->routed};
    litryn_object_edits plan = {0};
    r = r == LITRYN_OK ? litryn_object_options_plan(s->allocator, litryn_live_source(s->live), id,
                                                    c->revision, litryn_live_authored(s->live),
                                                    o.command, NULL, given.changes, given.count,
                                                    &shown, &plan, c->compact_source)
                       : r;
    if (r == LITRYN_OK && plan.count > sizeof(plan.edits) / sizeof(plan.edits[0]))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    object_call now = {.at = o.at, .length = o.length, .apart = o.figure, .in_line = o.in_line};
    r = r == LITRYN_OK && !o.figure ? written_apart(s, c->revision, id, o.command, &now.apart) : r;
    const bool apart = given.anchor && on_own_lines(given.anchor);
    object_call then = now;
    then.apart = now.apart || apart;
    r = r == LITRYN_OK ? call_taken_as(s, &now, &then, plan.edits, plan.count, receipt) : r;
    litryn_vector bytes[3] = {{0}, {0}, {0}};
    litryn_source_edit edits[6];
    size_t parts = 0;
    if (r == LITRYN_OK && given.anchor && !strcmp(given.anchor, "free") && !o.free && o.placed &&
        !given.placed)
    {
        r = litryn_vector_init(&bytes[2], s->allocator, 1, 1);
        r = r == LITRYN_OK ? free_reanchor(s, c->revision, id, report.result, &o, now.apart,
                                           o.top_left, NULL, given.changes, given.count, &bytes[2],
                                           edits, &parts, call_at, c->compact_source)
                           : r;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK && !parts)
    {
        r = parted(s, c->revision, &o, apart, &plan, bytes, edits, &parts);
        *call_at = parts ? edited_at(edits, parts, o.at) : SIZE_MAX;
    }
    r = r == LITRYN_OK && parts
            ? litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                           edits, parts, &receipt->update)
            : r;
    *call_at = r == LITRYN_OK ? *call_at : SIZE_MAX;
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_vector_destroy(&bytes[k]);
    }
    litryn_object_edits_destroy(&plan);
    return r;
}

/* Whether `byte` may continue a command's name (LANGUAGE §1). */
static bool name_byte(char byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == '-';
}

/* An object written in text carried to the text position a drop names (EDITOR_APP "Objects in
 * text"): `c->target` a collapsed visual target of the current publication, which the session
 * maps to its exact source byte (litryn_live_reveal), proving it this document's editable text.
 * Its whole call moves there as written, its anchor kept: from its place it takes the space that
 * would stand doubled there, or for one on lines of its own (`above`, `top`, `bottom`) the blank
 * line parting it from what follows; there it stands where the drop shows, one on lines of its own
 * parted by blank lines from the text before and after it. A drop on or beside its own place, one
 * inside its own call, or a bare call dropped against a name's letters (which would join its name)
 * refuses. One structural edit, one Undo step. */
litryn_result litryn_editor_session_text_object_move_command(litryn_editor_session *s,
                                                             const litryn_editor_command *c,
                                                             litryn_live_update *out,
                                                             size_t *call_at)
{
    *call_at = SIZE_MAX;
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, (const char *)c->text, c->length, c->from,
                                       false, &report, &view, &o);
    const litryn_source_id id = view.source_id;
    litryn_publishing_report_destroy(&report);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (c->target.anchor != c->target.focus)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_selection drop = {0};
    litryn_live_edit_target mapped;
    r = litryn_live_reveal(s->live,
                           (litryn_live_format_selection){.visual = true, .target = c->target},
                           &drop, &mapped);
    if (r != LITRYN_OK || drop.length)
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its anchor as written: on lines of its own or not. */
    const litryn_source *source = litryn_live_source(s->live);
    bool apart = false;
    bool alone = false;
    size_t from = 0;
    size_t until = 0;
    r = written_apart(s, c->revision, id, o.command, &apart);
    const size_t length = litryn_live_get(s->live).source_length;
    const size_t end = o.at + o.length;
    const size_t to = drop.start;
    r = r == LITRYN_OK ? call_taken(s, c->revision, o.at, end, apart, &alone, &from, &until) : r;
    /* The bytes a bare call would join, its last and the one after the drop, '\0' past the end. */
    char last = 0;
    char next = 0;
    r = r == LITRYN_OK ? litryn_source_copy(source, c->revision, end - 1, 1, &last) : r;
    r = r == LITRYN_OK && to < length ? litryn_source_copy(source, c->revision, to, 1, &next) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* What it brings, in place of [place[0], place[1]): its call, parted from the text before and
     * after when on lines of its own (`parting`), what is written between them and the drop kept.
     */
    litryn_vector bytes = {0};
    litryn_vector parting = {0};
    size_t place[2] = {to, to};
    size_t kept[2] = {to, to};
    size_t lead = 0;
    r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&parting, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK && apart ? litryn_form_parting(source, c->revision, s->allocator, to, -1, 2,
                                                      &bytes, &place[0], &kept[0])
                                : r;
    r = r == LITRYN_OK && apart ? litryn_form_parting(source, c->revision, s->allocator, to, 1, 2,
                                                      &parting, &kept[1], &place[1])
                                : r;
    if (r == LITRYN_OK &&
        ((place[1] >= from && place[0] <= until) || (name_byte(last) && name_byte(next))))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r = r == LITRYN_OK ? source_put(source, c->revision, kept[0], to, &bytes) : r;
    lead = bytes.length;
    r = r == LITRYN_OK ? source_put(source, c->revision, o.at, end, &bytes) : r;
    r = r == LITRYN_OK ? source_put(source, c->revision, to, kept[1], &bytes) : r;
    r = r == LITRYN_OK ? litryn_form_put(&bytes, parting.data, parting.length) : r;
    if (r == LITRYN_OK)
    {
        const litryn_source_edit taken = {.start = from, .delete_length = until - from};
        const litryn_source_edit placed = {.start = place[0],
                                           .delete_length = place[1] - place[0],
                                           .insert = bytes.data,
                                           .insert_length = bytes.length};
        const litryn_source_edit edits[2] = {place[0] < from ? placed : taken,
                                             place[0] < from ? taken : placed};
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, 2, out);
        /* After what parts it there, written before or after what leaves. */
        *call_at = r != LITRYN_OK ? SIZE_MAX
                                  : (place[0] < from ? place[0] : place[0] - (until - from)) + lead;
    }
    litryn_vector_destroy(&parting);
    litryn_vector_destroy(&bytes);
    return r;
}

/* The byte of the current source at `at`, 0 past either end or where it cannot be read. */
static unsigned char source_byte(litryn_editor_session *s, litryn_u64 revision, size_t at,
                                 size_t length)
{
    unsigned char b = 0;
    return at < length &&
                   litryn_source_copy(litryn_live_source(s->live), revision, at, 1, &b) == LITRYN_OK
               ? b
               : 0;
}

/* An object written in text deleted, a \\figure included (EDITOR_APP "Objects in text"): chosen in
 * Layers, by its box, or by a key beside it. Right after a key chose it standing apart
 * (`c->taking`, litryn_live_take_object), it goes as the next key over a selection the page shows
 * takes a call.
 * Otherwise one in a line of text goes as its selection does (litryn_live_text_object_delete); one
 * standing apart in its paragraph leaves that paragraph empty, `\blankline`, as Word leaves a
 * picture's; a free one, which takes no room, goes with the line it stands alone on, or standing
 * apart with the blank lines parting it from what follows (before it, last in its text). One edit,
 * one Undo step. */
litryn_result litryn_editor_session_text_object_delete_command(litryn_editor_session *s,
                                                               const litryn_editor_command *c,
                                                               litryn_live_update *out)
{
    litryn_live_snapshot publication;
    if (litryn_live_snapshot_get(s->live, false, &publication) != LITRYN_OK ||
        publication.publication != c->target.publication || publication.revision != c->revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, (const char *)c->text, c->length, c->from,
                                       true, &report, &view, &o);
    litryn_publishing_report_destroy(&report);
    size_t start = o.at;
    size_t end = o.at + o.length;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (c->taking)
    {
        return litryn_live_take_object(s->live, c->revision, o.at, o.length, out);
    }
    if (!o.free)
    {
        bool done = false;
        r = litryn_live_text_object_delete(s->live, c->revision, &o, &done, out);
        if (r != LITRYN_OK || done)
        {
            return r;
        }
    }
    litryn_source_edit edit = {.start = o.at, .delete_length = o.length};
    const size_t length = litryn_live_get(s->live).source_length;
    unsigned char b;
    /* The blank bytes before and after it, and whether a blank line or its text's edge
     * parts it from the text on either side. */
    size_t before = o.at;
    size_t after = o.at + o.length;
    size_t lines_before = 0;
    size_t lines_after = 0;
    while (before && (b = source_byte(s, c->revision, before - 1, length)) &&
           (b == ' ' || b == '\t' || b == '\n' || b == '\r'))
    {
        lines_before +=
            b == '\n' || (b == '\r' && source_byte(s, c->revision, before, length) != '\n');
        --before;
    }
    while ((b = source_byte(s, c->revision, after, length)) &&
           (b == ' ' || b == '\t' || b == '\n' || b == '\r'))
    {
        lines_after +=
            b == '\n' || (b == '\r' && source_byte(s, c->revision, after + 1, length) != '\n');
        ++after;
    }
    const unsigned char prior = before ? source_byte(s, c->revision, before - 1, length) : 0;
    const unsigned char next = source_byte(s, c->revision, after, length);
    const bool first = !before || prior == '{';
    const bool last = after == length || next == '}';
    const bool apart = (first || lines_before > 1) && (last || lines_after > 1);
    bool alone = false;
    r = o.free ? litryn_form_own_line(litryn_live_source(s->live), c->revision, o.at,
                                      o.at + o.length, &alone, &start, &end)
               : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (alone)
    {
        edit = (litryn_source_edit){.start = start, .delete_length = end - start};
    }
    else if (apart && !o.free)
    {
        edit.insert = "\\blankline";
        edit.insert_length = 10;
    }
    else if (apart)
    {
        /* The blank lines parting it from what follows, or last in its text from what
         * precedes it. */
        edit.start = last && !first ? before : o.at;
        edit.delete_length = (last ? o.at + o.length : after) - edit.start;
    }
    else if (after > o.at + o.length && !lines_after && (first || before < o.at))
    {
        edit.delete_length = after - o.at; /* The spaces after it on its line. */
    }
    else if (before < o.at && !lines_before && (last || after > o.at + o.length))
    {
        edit.start = before; /* Else those before it. */
        edit.delete_length = o.at + o.length - before;
    }
    const litryn_live_state state = litryn_live_get(s->live);
    return litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
}

litryn_result litryn_editor_session_graphic_command(litryn_editor_session *s,
                                                    const litryn_editor_command *c,
                                                    litryn_live_update *out, size_t *call_at)
{
    *call_at = SIZE_MAX;
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A new shape on a paginate's page goes into its text, free beside a line. */
    const size_t page = r == LITRYN_OK && c->graphic_operation == LITRYN_PUBLISHING_GRAPHIC_CREATE
                            ? litryn_live_free_page(report.result, c->graphic->page_id)
                            : SIZE_MAX;
    if (page != SIZE_MAX)
    {
        r = free_graphic(s, c, report.result, page, out, call_at);
        litryn_publishing_report_destroy(&report);
        return r;
    }
    char bytes[8192];
    litryn_publishing_graphic_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_edit(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, c->graphic_operation,
                                           c->graphic, bytes, sizeof(bytes), &plan,
                                           c->compact_source, c->given);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    return r;
}

litryn_result litryn_editor_session_decorations_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling owner;
    litryn_spelling_init(&owner, s->allocator);
    r = r == LITRYN_OK ? litryn_editor_session_text_name(&owner, c) : r;
    /* Each artwork's name and its separator. */
    size_t names = 0;
    for (size_t i = 0; i < c->decoration_count; ++i)
    {
        names += strlen(c->decorations[i]) + 2;
    }
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, names, 1280, &bytes, &capacity) : r;
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_owner_decorations(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, owner.bytes,
            c->decorations, c->decoration_count, bytes, capacity, &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    litryn_spelling_destroy(&owner);
    return r;
}

litryn_result litryn_editor_session_page_order_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_editor_receipt *receipt)
{
    litryn_live_update *out = &receipt->update;
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    litryn_publishing_page_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_reorder_pages(s->allocator, report.result,
                                            litryn_live_source(s->live), view.source_id,
                                            c->revision, c->page_order, c->page_count, &plan);
        /* In a book, another file's page or paginate stands: it moves in its own session. */
        receipt->tree_refusal =
            plan.included ? LITRYN_PUBLISHING_TREE_INCLUDED : receipt->tree_refusal;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = litryn_live_apply_planned(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                      out);
    }
    litryn_publishing_page_plan_destroy(&plan);
    return r;
}

/* Whether the source with its edits applied, in order and overlapping none, would still form a
 * graph: the one check a free-form expression needs, since no planner can know what its text
 * means. Builds and keeps nothing. `problem`, when given, receives the problem code a refused
 * graph names, else zero. */
litryn_result litryn_editor_session_proposal_edits_resolve(litryn_editor_session *s,
                                                           const litryn_source_edit *edits,
                                                           size_t count, bool *resolves,
                                                           unsigned *problem)
{
    litryn_vector proposed = {0};
    *resolves = false;
    litryn_result r = edited_bytes(s, 0, litryn_source_length(litryn_live_source(s->live)), edits,
                                   count, &proposed);
    litryn_source_trial trial = {0};
    r = r == LITRYN_OK ? litryn_source_trial_create(s->live, s->allocator, proposed.data,
                                                    proposed.length, &trial)
                       : r;
    /* A proposal leaving out more of the document than it does now does not resolve: it adds a
     * problem (LANGUAGE "Problems and their stand-ins"). Of a revision with no graph none is
     * known. */
    litryn_publishing_view view = {0};
    litryn_publishing_view now = {0};
    (void)litryn_publishing_get(litryn_live_graph(s->live), &now);
    *resolves = r == LITRYN_OK && trial.ready &&
                litryn_publishing_get(trial.graph.result, &view) == LITRYN_OK &&
                view.problem_count <= now.problem_count;
    litryn_publishing_hint hint = trial.hint;
    for (size_t i = 0; hint == LITRYN_PUBLISHING_HINT_NONE && i < view.problem_count; i++)
    {
        hint = view.problems[i].hint;
    }
    if (problem && r == LITRYN_OK && !*resolves && hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        *problem = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint;
    }
    litryn_source_trial_destroy(&trial);
    litryn_vector_destroy(&proposed);
    return r;
}

litryn_result litryn_editor_session_proposal_resolves(litryn_editor_session *s,
                                                      const litryn_source_edit *edit,
                                                      bool *resolves, unsigned *problem)
{
    return litryn_editor_session_proposal_edits_resolve(s, edit, 1, resolves, problem);
}

/* Font files added from this computer or a file (LANGUAGE "Fonts"): c->text holds each face to
 * declare, NUL after each, as its held file's project path, and for a face of a collection `#` and
 * its index; each becomes one \\font as its face describes itself (litryn_font_file_describe), in
 * order, in one edit sized to them. A path the bank lacks, or a face the file does not describe,
 * refuses the whole. */
static litryn_result font_add_edit(litryn_editor_session *s, const litryn_editor_command *c,
                                   const litryn_publishing *graph, litryn_source_id id,
                                   char **bytes, size_t *capacity, litryn_source_edit *out)
{
    const char *text = c->text;
    size_t count = 0;
    for (size_t at = 0; at < c->length; ++at)
    {
        count += text[at] == 0;
    }
    if (!count || !c->length || text[c->length - 1] != 0 ||
        count > SIZE_MAX / sizeof(litryn_font_file_face) / 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_file_face *read = NULL;
    litryn_publishing_new_face *faces = NULL;
    litryn_result r = litryn_allocate(s->allocator, count * sizeof(*read),
                                      _Alignof(litryn_font_file_face), (void **)&read);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, count * sizeof(*faces),
                            _Alignof(litryn_publishing_new_face), (void **)&faces);
    }
    const litryn_library_bank *bank = litryn_live_libraries(s->live);
    /* Each face's path without its index, NUL-terminated in a copy of the text. */
    char *paths = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, c->length, 1, (void **)&paths);
    }
    if (r == LITRYN_OK)
    {
        memcpy(paths, text, c->length);
    }
    char *path = paths;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t length = strlen(path);
        char *mark = memchr(path, '#', length);
        unsigned long index = 0;
        if (mark)
        {
            /* One to five digits, at most 65535. */
            const char *digit = mark + 1;
            r = *digit ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            for (; r == LITRYN_OK && *digit; ++digit)
            {
                index = index * 10 + (unsigned long)(*digit - '0');
                r = *digit >= '0' && *digit <= '9' && index <= 65535
                        ? LITRYN_OK
                        : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *mark = 0;
        }
        litryn_library_asset file;
        if (r != LITRYN_OK || !length || !litryn_library_bank_asset(bank, path, &file) ||
            !litryn_font_file_describe(file.bytes, file.length, index, &read[i]))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        faces[i] = (litryn_publishing_new_face){.path = path,
                                                .weight = read[i].weight,
                                                .width = read[i].width,
                                                .italic = read[i].italic,
                                                .index = (litryn_u32)index};
        path += length + 1;
    }
    /* Each face's family, NUL-terminated, in one block. */
    size_t names = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = read[i].family_length >= SIZE_MAX - names ? LITRYN_ERROR_OVERFLOW : LITRYN_OK;
        names += r == LITRYN_OK ? read[i].family_length + 1 : 0;
    }
    char *families = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, names, 1, (void **)&families);
    }
    for (size_t i = 0, at = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_font_file_family(&read[i], families + at);
        faces[i].family = families + at;
        at += read[i].family_length + 1;
    }
    /* Each line holds its family and path, each escaped at most twice as long, and at most its
     * three fields. */
    size_t needed = 64;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t family = read[i].family_length;
        const size_t named = strlen(faces[i].path);
        r = family > SIZE_MAX / 8 || named > SIZE_MAX / 8 ||
                    2 * (family + named) + 128 > SIZE_MAX - needed
                ? LITRYN_ERROR_OVERFLOW
                : LITRYN_OK;
        needed += r == LITRYN_OK ? 2 * (family + named) + 128 : 0;
    }
    if (r == LITRYN_OK && needed > *capacity)
    {
        char *grown = NULL;
        r = litryn_allocate(s->allocator, needed, 1, (void **)&grown);
        if (r == LITRYN_OK)
        {
            *bytes = grown;
            *capacity = needed;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_font_add(graph, litryn_live_source(s->live), id, c->revision, faces,
                                       count, *bytes, *capacity, out);
    }
    litryn_deallocate(s->allocator, families, families ? names : 0, 1);
    litryn_deallocate(s->allocator, paths, paths ? c->length : 0, 1);
    litryn_deallocate(s->allocator, faces, faces ? count * sizeof(*faces) : 0,
                      _Alignof(litryn_publishing_new_face));
    litryn_deallocate(s->allocator, read, read ? count * sizeof(*read) : 0,
                      _Alignof(litryn_font_file_face));
    return r;
}

/* Change a shared definition, or fix one field that reads one: one edit, one Undo step. */
litryn_result litryn_editor_session_value_command(litryn_editor_session *s,
                                                  const litryn_editor_command *c,
                                                  litryn_editor_receipt *receipt)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    char fixed[1024];
    char *bytes = fixed;
    size_t capacity = sizeof(fixed);
    /* A shared value's expression and its names have no length ceiling (DEVELOPMENT "No
     * artificial limits"): its edit is sized to them; a placed use's, to its inputs with a
     * separator each and its indent. */
    const size_t spelled = c->kind == LITRYN_EDITOR_USE_PLACE ? 2 : 1;
    const bool named = c->kind == LITRYN_EDITOR_VALUE_SET || c->kind == LITRYN_EDITOR_USE_INPUT ||
                       c->kind == LITRYN_EDITOR_USE_PLACE;
    const size_t names = named ? strlen(c->style) + strlen(c->input) : 0;
    if (r == LITRYN_OK && named &&
        (c->length > (sizeof(fixed) - 128) / spelled ||
         names > sizeof(fixed) - 128 - c->length * spelled))
    {
        if (c->length > (SIZE_MAX / 2 - 128) / spelled || names > SIZE_MAX / 2)
        {
            r = LITRYN_ERROR_OVERFLOW;
        }
        else
        {
            capacity = c->length * spelled + names + 128;
            r = litryn_allocate(s->allocator, capacity, 1, (void **)&bytes);
            if (r != LITRYN_OK)
            {
                bytes = fixed;
                capacity = sizeof(fixed);
            }
        }
    }
    litryn_source_edit edits[16] = {{0}};
    size_t edit_count = 1;
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FONT_ADD)
    {
        r = font_add_edit(s, c, report.result, view.source_id, &bytes, &capacity, &edits[0]);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_VALUE_SET)
    {
        r = litryn_publishing_value_set(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style, c->text, c->length, bytes, capacity,
                                        &edits[0]);
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_INPUT)
    {
        /* One input of one use (LANGUAGE §3): its value replaced, written or removed. */
        r = litryn_publishing_use_input(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->style, c->input, c->text, c->length, bytes,
                                        capacity, &edits[0], c->compact_source);
        edit_count = edits[0].delete_length || edits[0].insert_length ? 1 : 0;
    }
    else if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        /* A use placed on a page (LANGUAGE §3), with the inputs it gives. */
        r = litryn_publishing_use_place(report.result, litryn_live_source(s->live), view.source_id,
                                        c->revision, c->input, c->style, c->text, c->length, bytes,
                                        capacity, &edits[0], c->compact_source);
    }
    else if (r == LITRYN_OK)
    {
        /* Each start, ascending: one Undo step for every field a gesture would have moved. */
        const size_t count = c->length / 8;
        if (!count || c->length % 8 || count > 16 || sizeof(fixed) / 16 < 64)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t f = 0; r == LITRYN_OK && f < count; ++f)
        {
            litryn_u64 start = 0;
            for (size_t i = 0; i < 8; ++i)
            {
                start = start << 8 | ((const unsigned char *)c->text)[f * 8 + i];
            }
            r = start <= SIZE_MAX &&
                        (!f || start > edits[f - 1].start + edits[f - 1].delete_length - 1)
                    ? litryn_publishing_value_fix(report.result, litryn_live_source(s->live),
                                                  view.source_id, c->revision, (size_t)start,
                                                  bytes + f * 64, 64, &edits[f])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            edit_count = f + 1;
        }
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK && c->kind != LITRYN_EDITOR_VALUE_FIX && edit_count)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = litryn_editor_session_proposal_resolves(
            s, &edits[0], &resolves, c->kind == LITRYN_EDITOR_USE_PLACE ? &problem : NULL);
        if (r == LITRYN_OK && !resolves)
        {
            /* A placed use names the problem its call has (a required input left out). */
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, edit_count,
                                         &receipt->update);
    }
    if (bytes != fixed)
    {
        litryn_deallocate(s->allocator, bytes, capacity, 1);
    }
    return r;
}

/* Fit once, crop and fit: the image's group, as the tree actions of the same names. */
litryn_result litryn_editor_session_image_group_command(litryn_editor_session *s,
                                                        const litryn_editor_command *c,
                                                        litryn_editor_receipt *receipt)
{
    static const char *const fits[] = {"", "contain", "cover", "stretch"};
    const char *const image = c->image->id;
    litryn_publishing_tree_request request = {
        .action = c->image_operation == LITRYN_PUBLISHING_IMAGE_FIT_ONCE
                      ? LITRYN_PUBLISHING_TREE_IMAGE_FIT_ONCE
                  : c->image_operation == LITRYN_PUBLISHING_IMAGE_CROP
                      ? LITRYN_PUBLISHING_TREE_IMAGE_CROP
                      : LITRYN_PUBLISHING_TREE_IMAGE_FIT,
        .ids = &image,
        .count = 1,
        .dx = c->image_window[0],
        .dy = c->image_window[1],
        .width = c->image_window[2],
        .height = c->image_window[3],
        .clear = c->image_operation == LITRYN_PUBLISHING_IMAGE_FIT &&
                 c->image_fit == LITRYN_PUBLISHING_FIT_NONE,
        .content_align = c->image_align,
        .placed = {c->image->lengths[0], c->image->lengths[1], c->image->lengths[2]}};
    request.name = fits[c->image_fit];
    litryn_editor_command tree = *c;
    tree.tree = &request;
    return litryn_editor_session_tree_command(s, &tree, receipt);
}

/* One tree action: one plan, one journal entry, or a stated refusal and nothing else. */
litryn_result litryn_editor_session_tree_command(litryn_editor_session *s,
                                                 const litryn_editor_command *c,
                                                 litryn_editor_receipt *receipt)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    litryn_publishing_arrange_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In a book a rename reads and edits the other files' bytes too (tree_edit_origin). */
    const litryn_library_book *book = litryn_live_book(s->live);
    const size_t file_count = book ? book->count : 0;
    const litryn_source **files = NULL;
    if (r == LITRYN_OK && file_count)
    {
        r = file_count > SIZE_MAX / sizeof(*files)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(s->allocator, file_count * sizeof(*files), _Alignof(void *),
                                  (void **)&files);
        if (r == LITRYN_OK)
        {
            for (size_t i = 0; i < file_count; ++i)
            {
                files[i] = litryn_library_module_view(book->files[i].module).source;
            }
        }
    }
    if (r == LITRYN_OK)
    {
        litryn_publishing_tree_request request = *c->tree;
        request.compact = c->compact_source;
        request.given = c->given;
        request.files = files;
        request.file_count = file_count;
        request.authored = litryn_live_authored(s->live);
        r = litryn_publishing_tree_action(s->allocator, report.result, litryn_live_source(s->live),
                                          view.source_id, c->revision, &request, &plan,
                                          &receipt->tree_refusal);
    }
    if (files)
    {
        litryn_deallocate(s->allocator, files, file_count * sizeof(*files), _Alignof(void *));
    }
    litryn_publishing_report_destroy(&report);
    /* Check the whole proposal: a style may not apply, a frame may require wrap-ignore,
     * and a new group or transform may conflict with the object's placement. */
    if (r == LITRYN_OK && plan.edits.length &&
        (c->tree->action == LITRYN_PUBLISHING_TREE_TRANSFORM ||
         (c->tree->action == LITRYN_PUBLISHING_TREE_SET &&
          ((c->tree->field >= LITRYN_PUBLISHING_TREE_FIELD_WRAP &&
            c->tree->field <= LITRYN_PUBLISHING_TREE_FIELD_WRAP_SIDE) ||
           c->tree->field >= LITRYN_PUBLISHING_TREE_FIELD_STYLE))))
    {
        bool resolves = false;
        r = litryn_editor_session_proposal_edits_resolve(s, plan.edits.data, plan.edits.length,
                                                         &resolves, &receipt->refusal_problem);
        if (r == LITRYN_OK && !resolves)
        {
            if (!receipt->refusal_problem)
            {
                receipt->tree_refusal = LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            }
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK)
    {
        /* A whole declaration moves, so a comment inside it stays one: not a prefix hazard. */
        r = litryn_editor_session_apply_with_files(
            s, c->revision, plan.edits.data, plan.edits.length, plan.file_edits.data,
            plan.file_entries.data, plan.file_edits.length, true, &receipt->update);
    }
    litryn_publishing_arrange_plan_destroy(&plan);
    return r;
}

litryn_result litryn_editor_session_frame_record_command(litryn_editor_session *s,
                                                         const litryn_editor_command *c,
                                                         litryn_live_update *out)
{
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, c->revision, &report);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = report.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(report.result, &view)
                                                      : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The names the edit spells, each as many as twice, beside its fixed text. */
    size_t names = c->length;
    if (c->frame_create)
    {
        const char *const ids[] = {c->frame_create->id, c->frame_create->page,
                                   c->frame_create->story, c->frame_create->after};
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            const size_t length = ids[i] ? strlen(ids[i]) : 0;
            if (length > SIZE_MAX - names)
            {
                r = LITRYN_ERROR_OVERFLOW;
                break;
            }
            names += length;
        }
    }
    r = r == LITRYN_OK && names > SIZE_MAX / 8 ? LITRYN_ERROR_OVERFLOW : r;
    litryn_spelling room;
    litryn_spelling_init(&room, s->allocator);
    char *bytes = NULL;
    size_t capacity = 0;
    r = r == LITRYN_OK ? litryn_editor_session_edit_room(&room, 2 * names, 4096, &bytes, &capacity)
                       : r;
    litryn_publishing_frame_plan plan;
    if (r == LITRYN_OK && c->frame_create)
    {
        litryn_publishing_frame_create create = *c->frame_create;
        create.given = c->given;
        r = litryn_publishing_create_frame(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, &create, bytes, capacity,
                                           &plan, c->compact_source);
    }
    else if (r == LITRYN_OK)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = litryn_editor_session_text_name(&id, c);
        r = r != LITRYN_OK ? r
            : c->kind == LITRYN_EDITOR_FRAME_PROPERTIES
                ? litryn_publishing_frame_properties(
                      report.result, litryn_live_source(s->live), view.source_id, c->revision,
                      id.bytes, c->frame_columns, c->frame_balance, bytes, capacity, &plan)
                : litryn_publishing_create_page(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, id.bytes, bytes,
                                                capacity, &plan, c->compact_source);
        litryn_spelling_destroy(&id);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
    litryn_spelling_destroy(&room);
    return r;
}

litryn_result litryn_editor_session_frame_fit(litryn_editor_session *s, litryn_u64 revision,
                                              litryn_frame_fit_action action, const char *frame,
                                              bool compact, litryn_frame_fit_plan *out)
{
    if (!s || !frame || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report report = {0};
    litryn_result r = litryn_editor_session_publishing(s, revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        const litryn_frame_fit_request q = {.live = s->live,
                                            .graph = report.result,
                                            .bytes = s->text->bytes,
                                            .length = s->text->length,
                                            .revision = revision,
                                            .action = action,
                                            .frame = frame,
                                            .compact = compact,
                                            .authorized = litryn_editor_session_authorized(s),
                                            .allocator = s->allocator};
        r = litryn_frame_fit_measure(&q, out);
    }
    litryn_publishing_report_destroy(&report);
    return r;
}

/* The measured inputs must still be the current ones; nothing is recomputed here. */
static bool fit_plan_current(litryn_editor_session *s, const litryn_frame_fit_plan *plan)
{
    return plan->binding.revision == litryn_live_get(s->live).revision &&
           plan->binding.authorized == litryn_editor_session_authorized(s) &&
           plan->binding.resource_count == litryn_live_resource_count(s->live) &&
           plan->measured.length == s->text->length &&
           (!s->text->length || !memcmp(plan->measured.data, s->text->bytes, s->text->length));
}

static litryn_result fit_refusal(litryn_frame_fit_outcome outcome)
{
    return outcome == LITRYN_FRAME_FIT_PAGE_BOUND || outcome == LITRYN_FRAME_FIT_PAGE_CEILING ||
                   outcome == LITRYN_FRAME_FIT_WORK
               ? LITRYN_ERROR_LIMIT
           : outcome == LITRYN_FRAME_FIT_STALE ? LITRYN_ERROR_REVISION_MISMATCH
                                               : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_editor_session_frame_fit_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_editor_receipt *receipt)
{
    litryn_frame_fit_plan measured = {0};
    const litryn_frame_fit_plan *plan = c->fit_plan;
    litryn_result r = LITRYN_OK;
    if (!plan)
    {
        litryn_spelling id;
        litryn_spelling_init(&id, s->allocator);
        r = litryn_editor_session_text_name(&id, c);
        r = r == LITRYN_OK
                ? litryn_editor_session_frame_fit(s, c->revision,
                                                  (litryn_frame_fit_action)c->composition_value,
                                                  id.bytes, c->compact_source, &measured)
                : r;
        litryn_spelling_destroy(&id);
        plan = &measured;
    }
    if (r == LITRYN_OK)
    {
        receipt->fit_outcome = plan->outcome;
        receipt->fit_added = plan->added;
        receipt->fit_probes = plan->probes;
        if (!fit_plan_current(s, plan))
        {
            receipt->fit_outcome = LITRYN_FRAME_FIT_STALE;
            r = fit_refusal(LITRYN_FRAME_FIT_STALE);
        }
        else if (plan->outcome != LITRYN_FRAME_FIT_READY &&
                 plan->outcome != LITRYN_FRAME_FIT_UNCHANGED)
        {
            r = fit_refusal(plan->outcome);
        }
        else if (plan->edits.length)
        {
            const litryn_live_state state = litryn_live_get(s->live);
            r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan->edits.data,
                                             plan->edits.length, &receipt->update);
        }
    }
    litryn_frame_fit_plan_destroy(&measured);
    return r;
}
