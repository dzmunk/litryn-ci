/* A command's record, by which a repeated sequence number is answered or refused, and the
 * document's pages, frames, stories, styles, objects and values as the session tells them. */
#include "document_config.h"
#include "editor_session_internal.h"
#include "litryn/vector.h"
#include <string.h>

/* A command's record, counted first and then written into the room its count asked for. */
typedef struct command_record
{
    litryn_vector *bytes; /* NULL while they are only counted. */
    size_t length;
    litryn_result result;
} command_record;

static void put_bytes(command_record *record, const void *bytes, size_t length)
{
    if (record->result == LITRYN_OK && length && !bytes)
    {
        record->result = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (record->result == LITRYN_OK && length > SIZE_MAX - record->length)
    {
        record->result = LITRYN_ERROR_OVERFLOW;
    }
    if (record->result == LITRYN_OK)
    {
        record->length += length;
        record->result =
            record->bytes ? litryn_vector_append(record->bytes, bytes, length) : LITRYN_OK;
    }
}

static void put(command_record *record, litryn_u64 n)
{
    unsigned char bytes[8];
    for (size_t i = 0; i < sizeof(bytes); ++i)
    {
        bytes[i] = (unsigned char)(n & 255);
        n >>= 8;
    }
    put_bytes(record, bytes, sizeof(bytes));
}

static void put_numbers(command_record *record, const litryn_u64 *numbers, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        put(record, numbers[i]);
    }
}

/* How many bytes, then they. */
static void put_text(command_record *record, const void *text, size_t length)
{
    put(record, length);
    put_bytes(record, text, length);
}

/* A NUL-ended name, however long; NULL as "". */
static void put_name(command_record *record, const char *name)
{
    put_text(record, name ? name : "", name ? strlen(name) : 0);
}

static void put_names(command_record *record, const char *const *names, size_t count)
{
    put(record, count);
    for (size_t i = 0; i < count; ++i)
    {
        put_name(record, names[i]);
    }
}

static void put_rational(command_record *record, litryn_quantity_rational q)
{
    const litryn_u64 parts[] = {q.numerator, q.denominator, q.negative};
    put_numbers(record, parts, 3);
}

static void put_lengths(command_record *record, const litryn_quantity_length *lengths, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        put_rational(record, lengths[i].absolute);
        put_rational(record, lengths[i].em);
    }
}

static void put_property(command_record *record, const litryn_publishing_property_change *p)
{
    const litryn_u64 parts[] = {(litryn_u64)p->field, p->inherit, p->boolean, p->unit};
    put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
    put_lengths(record, &p->size, 1);
    put_text(record, p->text, p->length);
}

static void put_style(command_record *record, const litryn_publishing_style_values *style)
{
    const litryn_u64 parts[] = {style->written,        style->weight,  style->break_before,
                                style->keep_with_next, style->orphans, style->widows,
                                style->italic};
    put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
    put_lengths(record, &style->size, 1);
    put_lengths(record, &style->leading, 1);
    put_lengths(record, &style->space_before, 1);
    put_lengths(record, &style->space_after, 1);
    put_text(record, style->language, style->language_length);
    put_name(record, style->composition);
}

/* What a request says of a shape and of an image; their other fields are a graph's row's. */
static void put_graphic(command_record *record, const litryn_publishing_graphic *g)
{
    const litryn_u64 parts[] = {(litryn_u64)g->kind, g->rgb[0], g->rgb[1], g->rgb[2]};
    put_name(record, g->id);
    put_name(record, g->page_id);
    put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
    put_lengths(record, g->lengths, sizeof(g->lengths) / sizeof(*g->lengths));
}

static void put_image(command_record *record, const litryn_publishing_image *image)
{
    put_name(record, image->id);
    put_name(record, image->page_id);
    put_bytes(record, image->digest, sizeof(image->digest));
    put(record, image->specified);
    put_lengths(record, image->lengths, sizeof(image->lengths) / sizeof(*image->lengths));
}

static void put_frame(command_record *record, const litryn_publishing_frame_create *frame)
{
    const litryn_u64 parts[] = {frame->columns, frame->unit, (litryn_u64)frame->given};
    put_name(record, frame->id);
    put_name(record, frame->page);
    put_name(record, frame->story);
    put_name(record, frame->after);
    put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
    put_lengths(record, frame->lengths, sizeof(frame->lengths) / sizeof(*frame->lengths));
}

/* All but the Sources of a book's files, which the session gives it. */
static void put_tree(command_record *record, const litryn_publishing_tree_request *tree)
{
    const litryn_u64 parts[] = {(litryn_u64)tree->action,
                                tree->compact,
                                (litryn_u64)tree->given,
                                (litryn_u64)tree->field,
                                tree->clear,
                                tree->specified,
                                tree->rgb[0],
                                tree->rgb[1],
                                tree->rgb[2],
                                tree->content_align};
    put_names(record, tree->ids, tree->count);
    put_name(record, tree->target);
    put_name(record, tree->before);
    put_name(record, tree->name);
    put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
    put_rational(record, tree->ratio[0]);
    put_rational(record, tree->ratio[1]);
    put_lengths(record, &tree->dx, 1);
    put_lengths(record, &tree->dy, 1);
    put_lengths(record, &tree->width, 1);
    put_lengths(record, &tree->height, 1);
    put_lengths(record, tree->placed, sizeof(tree->placed) / sizeof(*tree->placed));
}

/* Every field of a command and of what it points at, whichever of them its kind reads; but not
 * `fit_plan`, a measurement made here of the frame the command names. */
static void put_command(command_record *record, const litryn_editor_command *c)
{
    const litryn_live_edit_target *const target = &c->target;
    const litryn_u64 numbers[] = {
        c->sequence,
        c->revision,
        (litryn_u64)c->kind,
        c->typing,
        c->places[0][0],
        c->places[0][1],
        c->places[1][0],
        c->places[1][1],
        target->epoch,
        target->generation,
        target->revision,
        target->attempt,
        target->publication,
        target->evaluation,
        target->resources,
        target->target,
        target->anchor,
        target->focus,
        (litryn_u64)c->action,
        c->repeats,
        c->from,
        c->to,
        (litryn_u64)c->wrapper,
        (litryn_u64)c->wrapper_state,
        (litryn_u64)c->paragraph_kind,
        c->level,
        (litryn_u64)c->table_operation,
        (litryn_u64)c->level_of,
        c->deeper,
        c->take_away,
        (litryn_u64)c->insert_place,
        c->reference.from,
        c->reference.to,
        (litryn_u64)c->reference.show,
        c->snapshot,
        (litryn_u64)c->composition_field,
        c->composition_value,
        (litryn_u64)c->composition_amount,
        (litryn_u64)c->image_fit,
        c->image_align,
        (litryn_u64)c->paragraph_field,
        c->paragraph_choice,
        c->frame_fields,
        c->frame_columns,
        (litryn_u64)c->graphic_operation,
        (litryn_u64)c->image_operation,
        c->furniture_field,
        c->taking,
        c->format_visual,
        c->compact_source,
        (litryn_u64)c->given,
        c->reveal_component,
        c->source_places,
        c->saved,
        c->composition_inherit,
        c->paragraph_inherit,
        c->frame_balance,
        /* Which of those below it has. */
        c->style_values != NULL,
        c->graphic != NULL,
        c->image != NULL,
        c->frame_create != NULL,
        c->tree != NULL,
    };
    put_numbers(record, numbers, sizeof(numbers) / sizeof(*numbers));
    put_text(record, c->text, c->length);
    if (c->cuts)
    {
        for (unsigned i = 0; i < c->repeats; ++i)
        {
            put(record, c->cuts[i].text);
            put(record, c->cuts[i].source);
        }
    }
    put_text(record, c->source, c->source_length);
    put_name(record, c->style);
    put_name(record, c->input);
    put_lengths(record, &c->furniture_length, 1);
    put_lengths(record, &c->paragraph_length, 1);
    put_lengths(record, c->image_window, sizeof(c->image_window) / sizeof(*c->image_window));
    put_lengths(record, c->frame_lengths, sizeof(c->frame_lengths) / sizeof(*c->frame_lengths));
    put_property(record, &c->property);
    put_names(record, c->frame_order, c->frame_count);
    put_names(record, c->page_order, c->page_count);
    put_names(record, c->decorations, c->decoration_count);
    put(record, c->count);
    for (size_t i = 0; i < c->count; ++i)
    {
        put(record, c->changes[i].from);
        put(record, c->changes[i].to);
        put_text(record, c->changes[i].text, c->changes[i].length);
    }
    put(record, c->format_count);
    for (size_t i = 0; i < c->format_count; ++i)
    {
        const litryn_editor_typing_format *const format = &c->formats[i];
        const litryn_u64 parts[] = {(litryn_u64)format->kind, (litryn_u64)format->wrapper,
                                    format->on, format->revision};
        put_numbers(record, parts, sizeof(parts) / sizeof(*parts));
        put_property(record, &format->property);
        put_text(record, format->text, format->length);
    }
    put(record, c->composition_count);
    for (size_t i = 0; i < c->composition_count; ++i)
    {
        put(record, (litryn_u64)c->composition_fields[i]);
        put(record, (litryn_u64)c->composition_values[i]);
    }
    put(record, c->layer_count);
    for (size_t i = 0; i < c->layer_count; ++i)
    {
        put(record, c->layers[i]);
    }
    if (c->style_values)
    {
        put_style(record, c->style_values);
    }
    if (c->graphic)
    {
        put_graphic(record, c->graphic);
    }
    if (c->image)
    {
        put_image(record, c->image);
    }
    if (c->frame_create)
    {
        put_frame(record, c->frame_create);
    }
    if (c->tree)
    {
        put_tree(record, c->tree);
    }
}

/* A replay includes each text boundary, even for equal concatenated bytes.
 * Text is UTF-8. Copied source is a sequence of arbitrary bytes. */
static bool input_ends_valid(const litryn_editor_command *c)
{
    const unsigned char *text = c->text;
    litryn_live_input_end last = {0};
    for (unsigned i = 0; i < c->repeats; ++i)
    {
        const litryn_live_input_end end = c->cuts[i];
        if (end.text <= last.text || end.text >= c->length || (text[end.text] & 0xC0u) == 0x80u ||
            (c->source_length ? (end.source <= last.source || end.source >= c->source_length)
                              : end.source != 0))
        {
            return false;
        }
        last = end;
    }
    return true;
}

litryn_result litryn_editor_session_signature(litryn_editor_session *s,
                                              const litryn_editor_command *c, litryn_vector *out)
{
    if (!c->sequence || !c->revision || c->kind < LITRYN_EDITOR_SOURCE_EDIT ||
        c->kind > LITRYN_EDITOR_PARAGRAPH_LEAVE || (c->count && !c->changes) ||
        (c->length && !c->text) || (c->kind == LITRYN_EDITOR_PAGE_TREE) != (c->tree != NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->count > s->edit_limit || c->length > s->source_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if ((c->kind != LITRYN_EDITOR_SOURCE_EDIT && (c->count || c->source_places)) ||
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT && c->kind != LITRYN_EDITOR_REPLACE_DOCUMENT &&
         c->kind != LITRYN_EDITOR_SET_LANGUAGE && c->kind != LITRYN_EDITOR_FRAME_GEOMETRY &&
         c->kind != LITRYN_EDITOR_FRAME_THREAD && c->kind != LITRYN_EDITOR_STORY_COMPOSITION &&
         c->kind != LITRYN_EDITOR_STORY_STYLE && c->kind != LITRYN_EDITOR_STYLE_PARAGRAPH &&
         c->kind != LITRYN_EDITOR_OWNER_DECORATIONS && c->kind != LITRYN_EDITOR_IMAGE &&
         c->kind != LITRYN_EDITOR_PAGE_CREATE && c->kind != LITRYN_EDITOR_FRAME_PROPERTIES &&
         c->kind != LITRYN_EDITOR_FLOW_SET && c->kind != LITRYN_EDITOR_FRAME_FIT &&
         c->kind != LITRYN_EDITOR_LABEL_RENAME && c->kind != LITRYN_EDITOR_FIGURE_SET &&
         c->kind != LITRYN_EDITOR_DOCUMENT_IDENTITY && c->kind != LITRYN_EDITOR_PAGE_NUMBERING &&
         c->kind != LITRYN_EDITOR_MARGIN_TEXT && c->kind != LITRYN_EDITOR_MARGIN_TYPED &&
         c->kind != LITRYN_EDITOR_COUNTER_STYLE && c->kind != LITRYN_EDITOR_GRAPHIC_PAINT &&
         c->kind != LITRYN_EDITOR_GRAPHIC_LINE && c->kind != LITRYN_EDITOR_BOX_EDIT &&
         c->kind != LITRYN_EDITOR_DECORATION_FIELD && c->kind != LITRYN_EDITOR_VALUE_SET &&
         c->kind != LITRYN_EDITOR_VALUE_FIX && c->kind != LITRYN_EDITOR_FONT_ADD &&
         c->kind != LITRYN_EDITOR_USE_INPUT && c->kind != LITRYN_EDITOR_USE_PLACE &&
         c->kind != LITRYN_EDITOR_FREE_MOVE && c->kind != LITRYN_EDITOR_TEXT_OBJECT_SET &&
         c->kind != LITRYN_EDITOR_TEXT_OBJECT_MOVE && c->kind != LITRYN_EDITOR_TEXT_OBJECT_DELETE &&
         c->kind != LITRYN_EDITOR_PARAGRAPH_FIELDS && c->kind != LITRYN_EDITOR_STYLE_COMPOSITION &&
         c->kind != LITRYN_EDITOR_ELEMENT_STYLE && c->kind != LITRYN_EDITOR_LINK_EDIT &&
         c->kind != LITRYN_EDITOR_INSERT && c->kind != LITRYN_EDITOR_REFERENCE && c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_REPLACE_DOCUMENT && c->from > LITRYN_ERROR_REVISION_MISMATCH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->repeats || c->cuts)
    {
        if (c->kind != LITRYN_EDITOR_VISUAL_EDIT || !c->repeats ||
            c->repeats > LITRYN_LIVE_MAX_REPEATS || c->taking || c->format_count ||
            c->target.anchor != c->target.focus)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->cuts)
        {
            if (c->action != LITRYN_LIVE_EDIT_REPLACE_RANGE || c->typing || !input_ends_valid(c))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (c->length || c->source_length ||
                 (c->action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
                  (c->action != LITRYN_LIVE_EDIT_DELETE_BACKWARD || !c->typing)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->source_length && (!c->source || c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->taking ||
                             c->typing || c->action != LITRYN_LIVE_EDIT_REPLACE_RANGE))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->taking && c->kind != LITRYN_EDITOR_TEXT_OBJECT_DELETE &&
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->length || c->format_count ||
         c->action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->format_count &&
        (!c->formats || c->kind != LITRYN_EDITOR_VISUAL_EDIT || !(c->length || c->source_length) ||
         c->target.anchor != c->target.focus))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Only a source edit, inserted text or a deletion is typed (EDITOR_APP "Typing and Undo"). */
    if (c->typing && c->kind != LITRYN_EDITOR_SOURCE_EDIT &&
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_GEOMETRY || c->kind == LITRYN_EDITOR_FRAME_THREAD ||
         c->kind == LITRYN_EDITOR_STORY_COMPOSITION || c->kind == LITRYN_EDITOR_STORY_STYLE ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_OWNER_DECORATIONS ||
         c->kind == LITRYN_EDITOR_PAGE_CREATE || c->kind == LITRYN_EDITOR_FRAME_PROPERTIES ||
         c->kind == LITRYN_EDITOR_FRAME_FIT || c->kind == LITRYN_EDITOR_LABEL_RENAME ||
         c->kind == LITRYN_EDITOR_FLOW_SET) &&
        (!c->length || memchr(c->text, 0, c->length)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT &&
        (!c->style[0] || !c->input[0] || (c->length && memchr(c->text, 0, c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_USE_PLACE &&
        (!c->style[0] || !c->input[0] || (c->length && ((const char *)c->text)[c->length - 1])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_TEXT_STYLE || c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE) &&
        (!c->format_visual || !c->style[0]))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION && !c->format_visual)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        const bool set = c->furniture_field == LITRYN_LIVE_PARAGRAPH_SET;
        /* A style named: a new style's, or the first line's style set. */
        const bool named = c->furniture_field == LITRYN_LIVE_PARAGRAPH_NEW_STYLE ||
                           (set && c->frame_fields == 2 && !c->paragraph_inherit &&
                            c->paragraph_field == LITRYN_PUBLISHING_FIRST_LINE_STYLE);
        if (!c->format_visual || c->furniture_field > LITRYN_LIVE_PARAGRAPH_BOX_OFF ||
            (set ? c->frame_fields < 1 || c->frame_fields > 8 : c->frame_fields) ||
            (c->frame_fields >= 7 && (c->frame_columns || !c->length)) ||
            (c->frame_fields == 3
                 ? c->frame_columns >= litryn_editor_session_paragraph_options(3) ||
                       (c->length && !c->text) || (c->length && memchr(c->text, 0, c->length))
             /* A `protrusion-amounts` list's entries are words and bytes, NULs among them. */
             : c->frame_fields == 8 ? !c->text
             : c->frame_fields >= 4
                 ? (c->frame_fields <= 6 &&
                    c->frame_columns >= litryn_editor_session_paragraph_options(c->frame_fields)) ||
                       (c->length && !c->text) || (c->length && memchr(c->text, 0, c->length))
                 : c->length != 0) ||
            (c->frame_fields == 1 && (c->property.length && !c->property.text)) ||
            named != (c->style[0] != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY &&
        (!c->style[0] || (c->property.length && !c->property.text)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->frame_count && (!c->frame_order || c->kind != LITRYN_EDITOR_FRAME_THREAD)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < c->frame_count; ++i)
    {
        if (!c->frame_order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->page_count && (!c->page_order || c->kind != LITRYN_EDITOR_PAGE_ORDER))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->page_count > LITRYN_PUBLISHING_PAGE_NUMBERS)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < c->page_count; ++i)
    {
        if (!c->page_order[i])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if ((c->kind == LITRYN_EDITOR_FRAME_CREATE) != (c->frame_create != NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->layer_count && (c->kind != LITRYN_EDITOR_NON_PRINTING || !c->layers))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        if (c->decoration_count && !c->decorations)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < c->decoration_count; ++i)
        {
            if (!c->decorations[i] || !c->decorations[i][0])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if ((c->kind == LITRYN_EDITOR_GRAPHIC) != (c->graphic != NULL) ||
        (c->graphic && (c->graphic_operation > LITRYN_PUBLISHING_GRAPHIC_UPDATE ||
                        c->graphic_operation < LITRYN_PUBLISHING_GRAPHIC_CREATE ||
                        !c->graphic->id || !c->graphic->page_id)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((c->kind == LITRYN_EDITOR_IMAGE) != (c->image != NULL) ||
        (c->image && (c->image_operation > LITRYN_PUBLISHING_IMAGE_INSERT ||
                      c->image_operation < LITRYN_PUBLISHING_IMAGE_CREATE || !c->image->id ||
                      !c->image->page_id ||
                      (c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE &&
                       c->image_operation != LITRYN_PUBLISHING_IMAGE_INSERT && c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->image && c->image_operation == LITRYN_PUBLISHING_IMAGE_INSERT &&
        (!c->text || !c->length || c->image->id[0] || c->image->page_id[0] ||
         c->given != LITRYN_FORM_EXACT || c->image->specified || c->wrapper || c->wrapper_state ||
         (c->insert_place != LITRYN_LIVE_INSERT_LINE &&
          c->insert_place != LITRYN_LIVE_INSERT_BLOCK)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool fielded =
        c->kind == LITRYN_EDITOR_COMPOSITION_RECORD || c->kind == LITRYN_EDITOR_STYLE_CREATE;
    if ((c->kind == LITRYN_EDITOR_STYLE_CREATE) != (c->style_values != NULL) ||
        (!fielded && c->composition_count) ||
        c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT ||
        (c->composition_count && (!c->composition_fields || !c->composition_values)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool pointed = c->kind == LITRYN_EDITOR_GRAPHIC || c->kind == LITRYN_EDITOR_IMAGE ||
                         c->kind == LITRYN_EDITOR_FRAME_GEOMETRY ||
                         c->kind == LITRYN_EDITOR_FRAME_CREATE ||
                         c->kind == LITRYN_EDITOR_FREE_MOVE || c->kind == LITRYN_EDITOR_PAGE_TREE;
    if (c->given >= LITRYN_FORM_GIVEN_COUNT || (c->given != LITRYN_FORM_EXACT && !pointed))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A command of any size keeps its exact record (DEVELOPMENT "No artificial limits"); only the
     * store of past receipts is budgeted. */
    command_record record = {.result = LITRYN_OK};
    put_command(&record, c);
    litryn_vector bytes = {0};
    litryn_result r = record.result;
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&bytes, record.length) : r;
    if (r == LITRYN_OK)
    {
        record = (command_record){.bytes = &bytes, .result = LITRYN_OK};
        put_command(&record, c);
        r = record.result;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return r;
    }
    *out = bytes;
    return LITRYN_OK;
}

litryn_result litryn_editor_session_publishing(litryn_editor_session *s, litryn_u64 revision,
                                               litryn_publishing_report *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != litryn_live_get(s->live).revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_result r = litryn_live_frontend_prepare(s->live);
    return r == LITRYN_OK ? litryn_live_publishing(s->live, out) : r;
}
