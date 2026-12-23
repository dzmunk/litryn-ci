/* Commands on the document's objects: pages, frames, threads, graphics, images, free objects and
 * objects in text, tables, figures, values, fonts and the page tree. */
#include "authored_edit.h"
#include "document_config.h"
#include "editor_session_internal.h"
#include "library.h"
#include "litryn/vector.h"
#include "preview_policy.h"
#include "table_edit.h"
#include "utf8.h"
#include <stdio.h>
#include <string.h>

/* A table's cells joined as one checked edit and one Undo step (LANGUAGE §8): the cells of the
 * source range's first and last characters, and every cell between them in the table's grid. */
litryn_result litryn_editor_session_table_join_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_live_update *out)
{
    size_t from = 0;
    size_t to = 0;
    litryn_authored_source_entry entry;
    litryn_result r = litryn_source_projection_to_byte(s->projection, c->revision, c->from, &from);
    if (r == LITRYN_OK)
    {
        r = litryn_source_projection_to_byte(s->projection, c->revision, c->to, &to);
    }
    if (r == LITRYN_OK && from > to)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_frontend_prepare(s->live);
    }
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    litryn_vector bytes;
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The last character's cell, not the one its end touches. */
    r = litryn_table_join_plan(s->allocator, litryn_live_source(s->live), entry.id, c->revision,
                               authored, from, to > from ? to - 1 : to, c->compact_source, &bytes,
                               &edit);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
    }
    litryn_vector_destroy(&bytes);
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
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; typed && i < c->length && decoder.valid; ++i)
    {
        decoder.valid = typed[i] && typed[i] != '\r' && typed[i] != '\n';
        (void)litryn_utf8_decode_byte(&decoder, typed[i]);
    }
    size_t width = 0;
    if (!typed || !c->length || c->furniture_field > 1 || !decoder.valid || decoder.need ||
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
    else if (r == LITRYN_OK && c->furniture_field >= 10 && c->furniture_field <= 12)
    {
        /* Its text wrap (LANGUAGE §5): `wrap:`, `wrap-gap:` in points, or `wrap-side:`. */
        r = litryn_publishing_graphic_wrap(
            report.result, litryn_live_source(s->live), view.source_id, c->revision, c->style,
            c->furniture_field - 10, value.bytes, bytes, capacity, plan.edits, &plan.count);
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
        r = r == LITRYN_OK ? litryn_options_edge_side(litryn_live_source(s->live), view.source_id,
                                                      c->revision, litryn_live_authored(s->live),
                                                      style->call, name, c->furniture_field - 41,
                                                      c->length ? spelled.bytes : NULL,
                                                      c->compact_source, &record, &change)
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

/* One checked figure field. The ordinal counts figures in logical order at this
 * exact revision. A first label refuses a name already declared or referenced. */
litryn_result litryn_editor_session_figure_set_command(litryn_editor_session *s,
                                                       const litryn_editor_command *c,
                                                       litryn_live_update *out)
{
    /* The new id, NUL-ended, and then the edit's insert: any length. */
    litryn_vector bytes;
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_publishing_report report = {0};
    r = litryn_editor_session_publishing(s, c->revision, &report);
    if (r == LITRYN_OK && report.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_semantic_entry *figure = NULL;
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(report.result, &view);
        const litryn_semantic_index *x = litryn_publishing_semantics(report.result);
        figure = r == LITRYN_OK ? litryn_editor_figure_at(x, c->frame_columns) : NULL;
        /* Another file of the book's figure is edited there. */
        if (r == LITRYN_OK && (!figure || litryn_semantic_origin(x, figure).source_entry ||
                               c->furniture_field > LITRYN_SEMANTIC_FIGURE_SPAN))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && c->furniture_field == LITRYN_SEMANTIC_FIGURE_ID)
        {
            if (c->length) /* No text may come as no pointer. */
            {
                r = litryn_vector_append(&bytes, c->text, c->length);
            }
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&bytes, "", 1);
            }
            if (r == LITRYN_OK)
            {
                const char *name = bytes.data;
                litryn_semantic_records_cursor references = {0};
                const litryn_semantic_reference *ref;
                bool taken = litryn_semantic_find_label(x, name) != NULL;
                while (!taken && (ref = litryn_semantic_next_reference(x, &references)) != NULL)
                {
                    taken = !ref->url && !strcmp(ref->label, name);
                }
                r = taken ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
            }
        }
    }
    litryn_source_edit edit = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_semantic_figure_plan(
            litryn_live_source(s->live), view.source_id, litryn_live_authored(s->live), figure,
            (litryn_semantic_figure_field)c->furniture_field, c->text, c->length, &bytes, &edit);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s->live, litryn_live_get(s->live).epoch, c->revision,
                                         &edit, edit.delete_length || edit.insert_length ? 1 : 0,
                                         out);
    }
    litryn_vector_destroy(&bytes);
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
        r = litryn_publishing_frame_geometry(report.result, litryn_live_source(s->live),
                                             view.source_id, c->revision, id.bytes, c->frame_fields,
                                             c->frame_lengths, bytes, sizeof(bytes), &plan);
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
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
 * line's column's left edge and top (litryn_live_free_anchor); its size as drawn. One structural
 * edit, one Undo step. */
static litryn_result free_graphic(litryn_editor_session *s, const litryn_editor_command *c,
                                  const litryn_publishing *graph, size_t page,
                                  litryn_live_update *out)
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
    char bytes[1024];
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_free_graphic(graph, litryn_live_source(s->live), view.source_id,
                                           c->revision, &shape, place.at, bytes, sizeof(bytes),
                                           &plan);
    }
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits, plan.count,
                                         out);
    }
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
    size_t found = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && i < view->story_count; ++i)
    {
        found = strlen(view->stories[i].id) == length && !memcmp(view->stories[i].id, story, length)
                    ? i
                    : found;
    }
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

/* A free group, bare \\image, artwork use or visual call moved (its `x` and `y`) or, but a call,
 * resized (a group's `width` and `height`; an image's or a use's one written length, its width
 * when it writes none, the other following) by `delta`: its options written exactly, as one edit.
 * An unwritten `x` or `y` is zero, an unwritten size its laid-out box's; a size must stay
 * positive. A group fitting nothing is given `fit: stretch` with its size, so that what it holds
 * takes the box dragged, as the handle showed it. A call takes no option: its artwork sizes it. */
static litryn_result free_options_move(litryn_editor_session *s, litryn_u64 revision,
                                       litryn_source_id id, const litryn_live_text_object *o,
                                       const char *name, const litryn_quantity_length delta[2],
                                       size_t grip, litryn_vector *bytes, litryn_source_edit *edit,
                                       bool compact)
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
    litryn_result r = LITRYN_OK;
    const size_t fields = grip ? 4 : 2;
    for (size_t k = 0; r == LITRYN_OK && k < fields; ++k)
    {
        litryn_authored_origin origin;
        r = written_length(s, id, o->command, keys[k], &origin, &written[k], &box[k]);
    }
    const size_t side = written[3] && !written[2] ? 3 : 2;
    litryn_quantity_length before[4];
    memcpy(before, box, sizeof(box));
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_free_drag(
            grip, group ? LITRYN_PUBLISHING_FREE_BOX : LITRYN_PUBLISHING_FREE_SCALE, delta, box);
    }
    char spelled[4][128];
    litryn_option_change changes[5];
    size_t count = 0;
    for (size_t k = 0; r == LITRYN_OK && k < fields; ++k)
    {
        /* Only the written dimension of a proportional object. Keep an
         * unchanged position's spelling. A group needs both dimensions. */
        const litryn_quantity_rational a = before[k].absolute;
        const litryn_quantity_rational b = box[k].absolute;
        const bool same = a.numerator == b.numerator && a.denominator == b.denominator &&
                          a.negative == b.negative;
        if ((k >= 2 && !group && k != side) || (same && (k < 2 || written[k])))
        {
            continue;
        }
        r = litryn_publishing_length_spelling(box[k], spelled[k], sizeof(spelled[k]));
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
 * own the blank line after it (before it, last in its text). */
static litryn_result call_taken(litryn_editor_session *s, litryn_u64 revision, size_t at,
                                size_t end, bool apart, size_t *from, size_t *until)
{
    const litryn_source *source = litryn_live_source(s->live);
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
 * its place (call_taken, `apart` its anchor as written) and written there, or, where that line
 * starts at the call, written in place of it and what leaves with it. *parts is zero, nothing
 * planned, where no line of the text stands on the page or the page is no paginate's, and for a
 * move from `was` (not NULL) where the line is in its anchor paragraph or is the line nearest
 * `was`: a nudge along the line it stands by keeps its anchor, a move to another line of another
 * paragraph anchors it there. */
static litryn_result
free_reanchor(litryn_editor_session *s, litryn_u64 revision, litryn_source_id id,
              const litryn_publishing *graph, const litryn_live_text_object *o, bool apart,
              const litryn_quantity_length point[2], const litryn_quantity_length *was,
              const litryn_option_change *changes, size_t count, litryn_vector *bytes,
              litryn_source_edit edits[2], size_t *parts, bool compact)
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
        (was && place.story == before.story && place.at == before.at))
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    /* Its options there: `x` and `y` from that line, and the changes given. */
    char spelled[2][128];
    litryn_option_change all[18];
    if (count)
    {
        memcpy(all, changes, count * sizeof(*changes));
    }
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        r = litryn_publishing_length_spelling(k ? place.y : place.x, spelled[k],
                                              sizeof(spelled[k]));
        all[count + k] = (litryn_option_change){.name = k ? "y" : "x",
                                                .spelling = (const unsigned char *)spelled[k],
                                                .length = strlen(spelled[k])};
    }
    litryn_vector planned = {0};
    litryn_source_edit edit = {0};
    size_t from = 0;
    size_t until = 0;
    r = r == LITRYN_OK ? litryn_vector_init(&planned, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id,
                                             revision, litryn_live_authored(s->live), o->command,
                                             NULL, all, count + 2, &planned, &edit, compact)
                       : r;
    r = r == LITRYN_OK ? call_taken(s, revision, o->at, o->at + o->length, apart, &from, &until)
                       : r;
    const size_t end = o->at + o->length;
    if (r == LITRYN_OK && (edit.start < o->at || edit.delete_length > end - edit.start))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = o->length - edit.delete_length + edit.insert_length;
    r = r == LITRYN_OK ? litryn_vector_reserve(bytes, length) : r;
    if (r == LITRYN_OK)
    {
        /* The call as it will read, written at the line's start and taken from its place, or, where
         * that line starts at the call, written in place of it and what leaves with it. */
        char *call = bytes->data;
        const size_t head = edit.start - o->at;
        const size_t tail = end - edit.start - edit.delete_length;
        r = litryn_source_copy(litryn_live_source(s->live), revision, o->at, head, call);
        memcpy(call + head, edit.insert, edit.insert_length);
        r = r == LITRYN_OK ? litryn_source_copy(litryn_live_source(s->live), revision, end - tail,
                                                tail, call + head + edit.insert_length)
                           : r;
        const bool there = place.at >= from && place.at <= until;
        const litryn_source_edit taken = {.start = from,
                                          .delete_length = until - from,
                                          .insert = there ? call : NULL,
                                          .insert_length = there ? length : 0};
        const litryn_source_edit placed = {
            .start = place.at, .insert = call, .insert_length = length};
        edits[0] = place.at < from ? placed : taken;
        edits[1] = place.at < from ? taken : placed;
        *parts = r != LITRYN_OK ? 0 : there ? 1 : 2;
    }
    litryn_vector_destroy(&planned);
    return r;
}

/* A free object moved or resized with Select (EDITOR_APP "Objects in text"): found by its story
 * and its index among the story's figures in the current publication, its values displaced
 * exactly. A drawn rectangle, ellipse or line is moved or resized as drawn
 * (litryn_publishing_free_graphic_move); any other free object by its options
 * (free_options_move). One structural edit, one Undo step. */
litryn_result litryn_editor_session_free_move_command(litryn_editor_session *s,
                                                      const litryn_editor_command *c,
                                                      litryn_live_update *out)
{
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
        if (magnitude > (litryn_u64)64 * 1000000u)
        {
            return LITRYN_ERROR_LIMIT;
        }
        /* In lowest terms, as every exact length is. */
        litryn_u64 n = magnitude;
        litryn_u64 d = 64;
        while (n && !(n & 1u) && d > 1)
        {
            n >>= 1;
            d >>= 1;
        }
        delta[k] = (litryn_quantity_length){.absolute = {n, n ? d : 1, negative && n},
                                            .em = {0, 1, false}};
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
        r = litryn_publishing_free_graphic_move(report.result, litryn_live_source(s->live),
                                                view.source_id, c->revision, o.at, origins, place,
                                                delta, c->to, bytes, sizeof(bytes), &plan);
    }
    else if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&spelled, s->allocator, 1, 1);
        r = r == LITRYN_OK ? free_options_move(s, c->revision, view.source_id, &o, name, delta,
                                               c->to, &spelled, &edit, c->compact_source)
                           : r;
    }
    /* Moved out of its anchor's paragraph, it anchors at the line nearest its top left there. */
    litryn_vector carried = {0};
    litryn_source_edit edits[2];
    size_t parts = 0;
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
        r = r == LITRYN_OK
                ? free_reanchor(s, c->revision, view.source_id, report.result, &o, false, point,
                                o.top_left, NULL, 0, &carried, edits, &parts, c->compact_source)
                : r;
    }
    litryn_publishing_report_destroy(&report);
    if (r == LITRYN_OK)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = parts
                ? litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, parts, out)
            : drawn ? litryn_live_apply_structural(s->live, state.epoch, c->revision, plan.edits,
                                                   plan.count, out)
                    : litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit,
                                                   edit.delete_length || edit.insert_length ? 1 : 0,
                                                   out);
    }
    litryn_vector_destroy(&carried);
    litryn_vector_destroy(&spelled);
    return r;
}

/* The options Properties writes on an object in text (EDITOR_APP "Objects in text"). */
static const char *const text_object_options[] = {
    "x", "y", "width", "height", "fill", "stroke", "wrap", "anchor", "align", "span", "alt"};

bool litryn_editor_session_text_object_option(const char *name)
{
    for (size_t k = 0; k < sizeof(text_object_options) / sizeof(text_object_options[0]); ++k)
    {
        if (!strcmp(name, text_object_options[k]))
        {
            return true;
        }
    }
    return false;
}

/* An object in text given options from Properties: each written as spelled, or removed when its
 * spelling is empty. A change of `anchor` converts what the new anchor reads otherwise or not at
 * all (LANGUAGE "Anchored objects"): to `free` its `align` and `span` go, which a free object
 * takes none of; from `free` its `x` and `y` go, its place from its line, which the new anchor
 * gives it; `inline` (written as no anchor) takes no wrap either; `above`, `top` or `bottom`
 * stand on lines of their own, so a blank line parts it from text written before or after it on
 * its lines. An option the person also changes is written as given. One structural edit, one Undo
 * step; an edit that leaves a problem refuses, naming it. */
litryn_result litryn_editor_session_text_object_set_command(litryn_editor_session *s,
                                                            const litryn_editor_command *c,
                                                            litryn_editor_receipt *receipt)
{
    enum
    {
        MOST = 16
    };

    const char *text = (const char *)c->text;
    const char *end = text + c->length;
    const char *gap = c->length ? memchr(text, 0, c->length) : NULL;
    if (!gap || end[-1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_option_change changes[MOST];
    size_t count = 0;
    const char *anchor = NULL;
    for (const char *at = gap + 1; at < end;)
    {
        const char *name = at;
        const char *value = name + strlen(name) + 1;
        if (value >= end || count == MOST - 4 || !litryn_editor_session_text_object_option(name))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0; k < count; ++k)
        {
            if (!strcmp(changes[k].name, name))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* `inline` is the default anchor, written as none. */
        const bool inline_anchor = !strcmp(name, "anchor") && !strcmp(value, "inline");
        const size_t length = inline_anchor ? 0 : strlen(value);
        anchor = !strcmp(name, "anchor") ? value : anchor;
        changes[count++] =
            (litryn_option_change){.name = name,
                                   .spelling = length ? (const unsigned char *)value : NULL,
                                   .length = length};
        at = value + strlen(value) + 1;
    }
    litryn_publishing_report report = {0};
    litryn_publishing_view view = {0};
    litryn_live_text_object o = {0};
    litryn_result r = text_object_find(s, c->revision, text, (size_t)(gap - text), c->from, false,
                                       &report, &view, &o);
    const litryn_source_id id = view.source_id;
    /* The anchor's conversion: each option it drops that is written and not changed besides. */
    const bool to_free = anchor && !strcmp(anchor, "free");
    const bool to_inline = anchor && (!*anchor || !strcmp(anchor, "inline"));
    static const char *const dropped[] = {"align", "span", "x", "y", "wrap"};
    for (size_t d = 0; r == LITRYN_OK && anchor && d < 5; ++d)
    {
        const bool drop = d < 2 ? to_free || to_inline : d < 4 ? o.free && !to_free : to_inline;
        bool given = false, written = false;
        for (size_t k = 0; k < count; ++k)
        {
            given = given || !strcmp(changes[k].name, dropped[d]);
        }
        litryn_authored_origin origin;
        litryn_authored_handle value = {0};
        if (drop && !given)
        {
            r = litryn_semantic_option_origin(litryn_live_source(s->live), id,
                                              litryn_live_authored(s->live), o.command, dropped[d],
                                              &origin);
            r = r == LITRYN_OK ? litryn_semantic_option_value(litryn_live_source(s->live), id,
                                                              litryn_live_authored(s->live),
                                                              o.command, dropped[d], &value)
                               : r;
            written = r == LITRYN_OK && litryn_authored_handle_is_valid(value);
        }
        if (written)
        {
            changes[count++] = (litryn_option_change){.name = dropped[d]};
        }
    }
    /* Freed with no `x` or `y` given, it stays where it is painted: its call goes to the start of
     * the line nearest its top left, its `x` and `y` from there (free_reanchor). */
    bool placed = false, apart_now = false;
    for (size_t k = 0; k < count; ++k)
    {
        placed = placed || !strcmp(changes[k].name, "x") || !strcmp(changes[k].name, "y");
    }
    litryn_vector carried = {0};
    litryn_source_edit edits[3];
    size_t parts = 0;
    if (r == LITRYN_OK && to_free && !o.free && o.placed && !placed)
    {
        r = written_apart(s, c->revision, id, o.command, &apart_now);
        r = r == LITRYN_OK ? litryn_vector_init(&carried, s->allocator, 1, 1) : r;
        r = r == LITRYN_OK
                ? free_reanchor(s, c->revision, id, report.result, &o, apart_now, o.top_left, NULL,
                                changes, count, &carried, edits, &parts, c->compact_source)
                : r;
    }
    litryn_publishing_report_destroy(&report);
    const bool moved = parts;
    litryn_vector bytes = {0};
    litryn_source_edit edit = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK && !moved
            ? litryn_options_plan(s->allocator, litryn_live_source(s->live), id, c->revision,
                                  litryn_live_authored(s->live), o.command, NULL, changes, count,
                                  &bytes, &edit, c->compact_source)
            : r;
    /* On lines of its own: a blank line before it after what its paragraph holds before it, and
     * after it before what its line or the next holds after it. */
    const bool apart =
        !moved && anchor &&
        (!strcmp(anchor, "above") || !strcmp(anchor, "top") || !strcmp(anchor, "bottom"));
    unsigned char after[2] = {'\n', '\n'};
    const size_t end_at = o.at + o.length;
    const size_t source_length = litryn_live_get(s->live).source_length;
    const size_t follow = r == LITRYN_OK && source_length - end_at < 2 ? source_length - end_at : 2;
    r = r == LITRYN_OK && apart && follow
            ? litryn_source_copy(litryn_live_source(s->live), c->revision, end_at, follow, after)
            : r;
    /* Before it as after: what its line holds before it (text or another object) is parted from it
     * by a blank line, the space written between them going with it. */
    unsigned char prior[2] = {'\n', '\n'};
    const size_t back = r == LITRYN_OK && o.at < 2 ? o.at : 2;
    r = r == LITRYN_OK && apart && back
            ? litryn_source_copy(litryn_live_source(s->live), c->revision, o.at - back, back,
                                 prior + 2 - back)
            : r;
    if (apart && back && prior[1] != '\n' && prior[1] != '{')
    {
        const size_t space = prior[1] == ' ';
        edits[parts++] = (litryn_source_edit){
            .start = o.at - space, .delete_length = space, .insert = "\n\n", .insert_length = 2};
    }
    else if (apart && back == 2 && prior[1] == '\n' && prior[0] != '\n' && prior[0] != '{')
    {
        edits[parts++] = (litryn_source_edit){.start = o.at, .insert = "\n", .insert_length = 1};
    }
    if (!moved && (edit.delete_length || edit.insert_length))
    {
        edits[parts++] = edit;
    }
    if (apart && follow && after[0] != '\n' && after[0] != '}')
    {
        const size_t space = after[0] == ' ';
        edits[parts++] = (litryn_source_edit){
            .start = end_at, .delete_length = space, .insert = "\n\n", .insert_length = 2};
    }
    else if (apart && follow == 2 && after[0] == '\n' && after[1] != '\n' && after[1] != '}')
    {
        edits[parts++] =
            (litryn_source_edit){.start = end_at + 1, .insert = "\n", .insert_length = 1};
    }
    const bool changed = r == LITRYN_OK && parts;
    if (changed)
    {
        bool resolves = false;
        unsigned problem = 0;
        r = litryn_editor_session_proposal_edits_resolve(s, edits, parts, &resolves, &problem);
        if (r == LITRYN_OK && !resolves)
        {
            receipt->refusal_problem = problem;
            receipt->tree_refusal =
                problem ? LITRYN_PUBLISHING_TREE_ACCEPTED : LITRYN_PUBLISHING_TREE_VALUE_INVALID;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (r == LITRYN_OK && changed)
    {
        const litryn_live_state state = litryn_live_get(s->live);
        r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, parts,
                                         &receipt->update);
    }
    litryn_vector_destroy(&carried);
    litryn_vector_destroy(&bytes);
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
                                                             litryn_live_update *out)
{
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
    size_t from = 0;
    size_t until = 0;
    r = written_apart(s, c->revision, id, o.command, &apart);
    const size_t length = litryn_live_get(s->live).source_length;
    const size_t end = o.at + o.length;
    const size_t to = drop.start;
    r = r == LITRYN_OK ? call_taken(s, c->revision, o.at, end, apart, &from, &until) : r;
    /* Two bytes either side of the drop, '\0' past the source's ends. */
    char prior[2] = {0};
    char next[2] = {0};
    const size_t drop_back = to < 2 ? to : 2;
    const size_t drop_ahead = length - to < 2 ? length - to : 2;
    r = r == LITRYN_OK && drop_back ? litryn_source_copy(source, c->revision, to - drop_back,
                                                         drop_back, prior + 2 - drop_back)
                                    : r;
    r = r == LITRYN_OK && drop_ahead ? litryn_source_copy(source, c->revision, to, drop_ahead, next)
                                     : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    char last = 0;
    r = litryn_source_copy(source, c->revision, end - 1, 1, &last);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* What it brings: its call, parted from the text before and after when on lines of its own. */
    const char *lead = !apart || !drop_back || prior[1] == '{'                ? ""
                       : prior[1] != '\n'                                     ? "\n\n"
                       : prior[0] == '\n' || prior[0] == '{' || drop_back < 2 ? ""
                                                                              : "\n";
    const char *trail = !apart || next[0] == '}' || !drop_ahead ? ""
                        : next[0] != '\n'
                            ? "\n\n"
                            : (next[1] != '\n' && next[1] != '}' && drop_ahead == 2 ? "\n" : "");
    /* A space the parting blank lines would leave at a line's end or start goes with them. */
    const size_t space_before = lead[0] == '\n' && lead[1] && prior[1] == ' ';
    const size_t space_after = trail[0] == '\n' && trail[1] && next[0] == ' ';
    const size_t place = to - space_before;
    const size_t place_end = to + space_after;
    if ((place_end >= from && place <= until) || (name_byte(last) && name_byte(next[0])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector bytes = {0};
    r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(&bytes, o.length + 4) : r;
    if (r == LITRYN_OK)
    {
        char *spelled = bytes.data;
        const size_t lead_length = strlen(lead);
        const size_t trail_length = strlen(trail);
        memcpy(spelled, lead, lead_length);
        r = litryn_source_copy(source, c->revision, o.at, o.length, spelled + lead_length);
        memcpy(spelled + lead_length + o.length, trail, trail_length);
        const litryn_source_edit taken = {.start = from, .delete_length = until - from};
        const litryn_source_edit placed = {.start = place,
                                           .delete_length = place_end - place,
                                           .insert = spelled,
                                           .insert_length = lead_length + o.length + trail_length};
        const litryn_source_edit edits[2] = {place < from ? placed : taken,
                                             place < from ? taken : placed};
        if (r == LITRYN_OK)
        {
            const litryn_live_state state = litryn_live_get(s->live);
            r = litryn_live_apply_structural(s->live, state.epoch, c->revision, edits, 2, out);
        }
    }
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
 * (`c->taking`, litryn_live_taken), the call goes with the spacing between it and the caret's
 * text, which moves to its place, as the next key over a selection the page shows takes it.
 * Otherwise one standing apart in its paragraph leaves that paragraph empty, `\blankline`, as Word
 * leaves a picture's; a free one standing apart, which takes no room, goes with the blank lines
 * parting it from what follows (before it, last in its text); one in a line of text goes with the
 * space that would stand doubled. One structural edit, one Undo step. */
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
    litryn_source_edit edit = {.start = o.at, .delete_length = o.length};
    if (c->taking)
    {
        if (!litryn_live_taken(s->live, c->revision, o.at, o.length, &start, &end))
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        edit = (litryn_source_edit){.start = start, .delete_length = end - start};
    }
    else
    {
        const size_t length = litryn_live_get(s->live).source_length;
        /* A paragraph of its own names its line's ending with it: the call ends before. */
        unsigned char b;
        while (o.length && (b = source_byte(s, c->revision, o.at + o.length - 1, length)) &&
               (b == '\n' || b == '\r'))
        {
            --o.length;
        }
        edit.delete_length = o.length;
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
        if (apart && !o.free)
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
    }
    const litryn_live_state state = litryn_live_get(s->live);
    return litryn_live_apply_structural(s->live, state.epoch, c->revision, &edit, 1, out);
}

litryn_result litryn_editor_session_graphic_command(litryn_editor_session *s,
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
    /* A new shape on a paginate's page goes into its text, free beside a line. */
    size_t page = SIZE_MAX;
    for (size_t i = 0; r == LITRYN_OK && c->graphic->page_id && i < view.page_count; ++i)
    {
        page = !strcmp(litryn_publishing_page_at(view.order, i).id, c->graphic->page_id) ? i : page;
    }
    if (r == LITRYN_OK && c->graphic_operation == LITRYN_PUBLISHING_GRAPHIC_CREATE &&
        page < view.page_count &&
        litryn_publishing_page_definition_at(view.order, page)->sequence != SIZE_MAX)
    {
        r = free_graphic(s, c, report.result, page, out);
        litryn_publishing_report_destroy(&report);
        return r;
    }
    char bytes[8192];
    litryn_publishing_graphic_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_graphic_edit(
            report.result, litryn_live_source(s->live), view.source_id, c->revision,
            c->graphic_operation, c->graphic, bytes, sizeof(bytes), &plan, c->compact_source);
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
    const litryn_source *current = litryn_live_source(s->live);
    const litryn_u64 revision = litryn_source_revision(current);
    const size_t length = litryn_source_length(current);
    /* The proposed length: every edit in order, inside the source and overlapping none. */
    size_t proposed_length = length;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t floor = i ? edits[i - 1].start + edits[i - 1].delete_length : 0;
        if (edits[i].start < floor || edits[i].start > length ||
            edits[i].delete_length > length - edits[i].start ||
            edits[i].insert_length > SIZE_MAX - proposed_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        proposed_length = proposed_length - edits[i].delete_length + edits[i].insert_length;
    }
    litryn_vector proposed = {0};
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_publishing_report graph = {0};
    litryn_library_book book = {0};
    *resolves = false;
    litryn_result r = litryn_vector_init(&proposed, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&proposed, proposed_length ? proposed_length : 1);
    }
    unsigned char *bytes = proposed.data;
    size_t read = 0;
    size_t written = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t upto = i < count ? edits[i].start : length;
        r = litryn_source_copy(current, revision, read, upto - read, bytes + written);
        written += upto - read;
        if (r == LITRYN_OK && i < count)
        {
            if (edits[i].insert_length) /* A removal inserts nothing, and may name no bytes. */
            {
                memcpy(bytes + written, edits[i].insert, edits[i].insert_length);
            }
            written += edits[i].insert_length;
            read = upto + edits[i].delete_length;
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_create(s->allocator, proposed.data, proposed_length, &source);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(s->allocator, &tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(s->allocator, &syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(tokens, source, litryn_source_revision(source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source));
    }
    if (r == LITRYN_OK && !litryn_syntax_tree_diagnostic_count(syntax))
    {
        const litryn_source_id id = {11105};
        r = litryn_authored_lower_full(s->allocator, source, syntax, id, &authored);
        /* A book's proposal composes with its other files, as the session does (LANGUAGE
         * §7): the graph of a document with \\include reads the composed result. */
        const char *main = NULL;
        const char *own = NULL;
        litryn_live_book_paths(s->live, &main, &own);
        litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
        if (r == LITRYN_OK)
        {
            r = litryn_library_book_compose(s->allocator, source, syntax, id, authored,
                                            litryn_live_libraries(s->live), main, own, &book,
                                            &composed);
        }
        /* The proposal's Lua runs only when the grant covers its own Lua bytes. */
        unsigned char lua[32];
        if (r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY)
        {
            r = litryn_live_lua_digest(s->allocator, source, authored,
                                       litryn_live_libraries(s->live), lua, NULL);
        }
        if (r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY)
        {
            r = litryn_preview_graph(
                s->allocator, source, id, book.authored ? book.authored : authored, NULL,
                litryn_live_libraries(s->live), litryn_live_trusts(s->live, lua), &graph);
        }
        litryn_publishing_report_destroy(&composed);
        /* A proposal leaving out more of the document than it does now does not resolve: it adds
         * a problem (LANGUAGE "Problems and their stand-ins"). */
        litryn_publishing_view view = {0};
        *resolves = r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY &&
                    graph.outcome == LITRYN_PUBLISHING_READY &&
                    litryn_publishing_get(graph.result, &view) == LITRYN_OK &&
                    view.problem_count <= litryn_live_graph_problem_count(s->live);
        litryn_publishing_hint hint =
            composed.outcome != LITRYN_PUBLISHING_READY ? composed.hint : graph.hint;
        for (size_t i = 0; hint == LITRYN_PUBLISHING_HINT_NONE && i < view.problem_count; i++)
        {
            hint = view.problems[i].hint;
        }
        if (problem && r == LITRYN_OK && !*resolves && hint != LITRYN_PUBLISHING_HINT_NONE)
        {
            *problem = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint;
        }
    }
    litryn_publishing_report_destroy(&graph);
    litryn_library_book_destroy(&book);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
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
        request.files = files;
        request.file_count = file_count;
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
          (c->tree->field == LITRYN_PUBLISHING_TREE_FIELD_STYLE ||
           c->tree->field == LITRYN_PUBLISHING_TREE_FIELD_ALT ||
           c->tree->field == LITRYN_PUBLISHING_TREE_FIELD_WRAP_IGNORE))))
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
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FRAME_CREATE)
    {
        r = litryn_publishing_create_frame(report.result, litryn_live_source(s->live),
                                           view.source_id, c->revision, c->frame_create, bytes,
                                           capacity, &plan, c->compact_source);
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
