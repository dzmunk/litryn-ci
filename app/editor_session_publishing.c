/* The publishing record: what the session tells the app of its document's pages, frames,
 * stories, styles, objects and values. */
#include "document_config.h"
#include "editor_session_internal.h"
#include "litryn/vector.h"
#include <string.h>

static litryn_result number(litryn_vector *v, litryn_u64 n);

/* A name in a command's record: its length, then its bytes, however long; NULL as "". */
static litryn_result name_record(litryn_vector *v, const char *name)
{
    const size_t length = name ? strlen(name) : 0;
    litryn_result r = number(v, length);
    return r == LITRYN_OK && length ? litryn_vector_append(v, name, length) : r;
}

static litryn_result property_put(litryn_vector *v, const litryn_publishing_property_change *p)
{
    const litryn_u64 parts[] = {(litryn_u64)p->field,
                                p->inherit,
                                p->boolean,
                                p->size.absolute.numerator,
                                p->size.absolute.denominator,
                                p->size.absolute.negative,
                                p->size.em.numerator,
                                p->size.em.denominator,
                                p->size.em.negative,
                                p->length,
                                p->unit};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
    {
        r = number(v, parts[i]);
    }
    return r == LITRYN_OK ? litryn_vector_append(v, p->text, p->length) : r;
}

/* The bytes name_record takes. */
static size_t name_record_bytes(const char *name)
{
    return 8 + (name ? strlen(name) : 0);
}

static litryn_result number(litryn_vector *v, litryn_u64 n)
{
    unsigned char bytes[8];
    for (size_t i = 0; i < 8; ++i)
    {
        bytes[i] = (unsigned char)(n & 255);
        n >>= 8;
    }
    return litryn_vector_append(v, bytes, sizeof(bytes));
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
         c->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->kind == LITRYN_EDITOR_REPLACE_DOCUMENT && c->from > LITRYN_ERROR_REVISION_MISMATCH)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->repeats &&
        (c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->repeats > LITRYN_LIVE_MAX_REPEATS ||
         c->taking || c->format_count || c->length || c->target.anchor != c->target.focus ||
         (c->action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
          (c->action != LITRYN_LIVE_EDIT_DELETE_BACKWARD || !c->typing))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (c->source_length && (!c->source || c->kind != LITRYN_EDITOR_VISUAL_EDIT || c->repeats ||
                             c->taking || c->typing || c->action != LITRYN_LIVE_EDIT_REPLACE_RANGE))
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
    if ((c->layer_count && (c->kind != LITRYN_EDITOR_NON_PRINTING || !c->layers)) ||
        c->layer_count > SIZE_MAX / 16)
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
        (c->image && (c->image_operation > LITRYN_PUBLISHING_IMAGE_FIT ||
                      c->image_operation < LITRYN_PUBLISHING_IMAGE_CREATE || !c->image->id ||
                      !c->image->page_id ||
                      (c->image_operation > LITRYN_PUBLISHING_IMAGE_UPDATE && c->length))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool fielded =
        c->kind == LITRYN_EDITOR_COMPOSITION_RECORD || c->kind == LITRYN_EDITOR_STYLE_CREATE;
    if ((c->kind == LITRYN_EDITOR_STYLE_CREATE) != (c->style_values != NULL) ||
        (!fielded && c->composition_count) ||
        c->composition_count > LITRYN_COMPOSITION_FIELD_COUNT ||
        (c->composition_count && (!c->composition_fields || !c->composition_values)) ||
        (c->style_values && (c->style_values->language_length > SIZE_MAX / 4 ||
                             (c->style_values->language_length && !c->style_values->language))))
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
    const litryn_u64 fields[] = {c->sequence,
                                 c->revision,
                                 (litryn_u64)c->kind,
                                 c->count,
                                 c->target.epoch,
                                 c->target.generation,
                                 c->target.revision,
                                 c->target.attempt,
                                 c->target.publication,
                                 c->target.evaluation,
                                 c->target.resources,
                                 c->target.target,
                                 c->target.anchor,
                                 c->target.focus,
                                 (litryn_u64)c->action,
                                 c->length,
                                 c->source_length,
                                 c->format_visual,
                                 c->from,
                                 c->to,
                                 (litryn_u64)c->wrapper,
                                 (litryn_u64)c->wrapper_state,
                                 (litryn_u64)c->paragraph_kind,
                                 c->level,
                                 c->snapshot,
                                 c->saved,
                                 c->composition_field,
                                 c->composition_value,
                                 (litryn_u64)c->composition_amount,
                                 c->compact_source,
                                 (litryn_u64)c->given,
                                 c->typing,
                                 c->format_count,
                                 c->taking,
                                 c->repeats,
                                 c->source_places,
                                 c->places[0][0],
                                 c->places[0][1],
                                 c->places[1][0],
                                 c->places[1][1]};
    size_t size =
        sizeof(fields) +
        (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY ? 8 + 48 * LITRYN_PUBLISHING_FRAME_LENGTHS : 0);
    if (fielded)
    {
        size += 8 + 16 * c->composition_count;
    }
    for (size_t i = 0; i < c->format_count; ++i)
    {
        size += 120 + c->formats[i].property.length + c->formats[i].length;
    }
    if (c->style_values)
    {
        size += 136 + c->style_values->language_length;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_PROPERTIES || c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        size += 32;
    }
    if (c->kind == LITRYN_EDITOR_MARGIN_TEXT || c->kind == LITRYN_EDITOR_MARGIN_TYPED)
    {
        size += 16;
    }
    if (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY || c->kind == LITRYN_EDITOR_PAGE_NUMBERING)
    {
        size += 8;
    }
    if (c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
        c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
        c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_CREATE ||
        c->kind == LITRYN_EDITOR_STYLE_DUPLICATE || c->kind == LITRYN_EDITOR_STYLE_DELETE ||
        c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
        c->kind == LITRYN_EDITOR_PAGE_NUMBERING || c->kind == LITRYN_EDITOR_MARGIN_TEXT ||
        c->kind == LITRYN_EDITOR_GRAPHIC_PAINT || c->kind == LITRYN_EDITOR_GRAPHIC_LINE ||
        c->kind == LITRYN_EDITOR_BOX_EDIT || c->kind == LITRYN_EDITOR_DECORATION_FIELD ||
        c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        size += name_record_bytes(c->style);
    }
    if (c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        size += 24;
    }
    if (c->kind == LITRYN_EDITOR_USE_INPUT || c->kind == LITRYN_EDITOR_USE_PLACE)
    {
        size += name_record_bytes(c->style) + name_record_bytes(c->input);
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        size += 72;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
        c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION)
    {
        size += 8;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        size += 80 + c->property.length;
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        size += (size_t)8 * 15 + name_record_bytes(c->style) + c->property.length;
    }
    if (c->frame_create)
    {
        size += name_record_bytes(c->frame_create->id) + name_record_bytes(c->frame_create->page) +
                name_record_bytes(c->frame_create->story) +
                name_record_bytes(c->frame_create->after) +
                (size_t)48 * LITRYN_PUBLISHING_FRAME_LENGTHS + 16;
    }
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        size += 8;
        for (size_t i = 0; i < c->frame_count; ++i)
        {
            size += name_record_bytes(c->frame_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        size += 8;
        for (size_t i = 0; i < c->page_count; ++i)
        {
            size += name_record_bytes(c->page_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        size += 8 + 8 * c->layer_count;
    }
    if (c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        size += 8;
        for (size_t i = 0; i < c->decoration_count; ++i)
        {
            size += name_record_bytes(c->decorations[i]);
        }
    }
    if (c->graphic)
    {
        size += 16 + 48 * 5 + 48;
    }
    if (c->image)
    {
        size += 16 + 32 + 48 * 4 + 24 * 4 + 32;
    }
    if (c->count > (SIZE_MAX - size) / 24 || c->length > SIZE_MAX - size - c->count * 24)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size += c->count * 24 + c->length;
    for (size_t i = 0; i < c->count; ++i)
    {
        if (c->changes[i].length && !c->changes[i].text)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A command of any size keeps its exact record (DEVELOPMENT "No artificial limits"); only
         * the store of past receipts is budgeted, below. */
        if (c->changes[i].length > SIZE_MAX - size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        size += c->changes[i].length;
    }
    litryn_vector v = {0};
    litryn_result r = litryn_vector_init(&v, s->allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&v, size);
    }
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(fields) / sizeof(fields[0]); ++i)
    {
        r = number(&v, fields[i]);
    }
    if (fielded && r == LITRYN_OK)
    {
        r = number(&v, c->composition_count);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->composition_count; ++i)
    {
        r = number(&v, (litryn_u64)c->composition_fields[i]);
        if (r == LITRYN_OK)
        {
            r = number(&v, (litryn_u64)c->composition_values[i]);
        }
    }
    if (c->style_values)
    {
        const litryn_publishing_style_values *style = c->style_values;
        const litryn_u64 parts[] = {style->written,
                                    style->size.absolute.numerator,
                                    style->size.absolute.denominator,
                                    style->leading.absolute.numerator,
                                    style->leading.absolute.denominator,
                                    style->space_before.absolute.numerator,
                                    style->space_before.absolute.denominator,
                                    style->space_after.absolute.numerator,
                                    style->space_after.absolute.denominator,
                                    style->weight,
                                    style->italic,
                                    style->break_before,
                                    style->keep_with_next,
                                    style->orphans,
                                    style->widows,
                                    style->language_length,
                                    (litryn_u64)style->size.absolute.negative |
                                        (litryn_u64)style->leading.absolute.negative << 1 |
                                        (litryn_u64)style->space_before.absolute.negative << 2 |
                                        (litryn_u64)style->space_after.absolute.negative << 3};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(*parts); ++i)
        {
            r = number(&v, parts[i]);
        }
        if (r == LITRYN_OK && style->language_length)
        {
            r = style->language ? litryn_vector_append(&v, style->language, style->language_length)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (c->image)
    {
        const litryn_publishing_image *image = c->image;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->id, strlen(image->id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->page_id, strlen(image->page_id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, image->digest, sizeof(image->digest));
        }
        const litryn_u64 parts[] = {c->image_operation, image->specified, c->image_fit,
                                    c->image_align};
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            r = number(&v, parts[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            const litryn_quantity_length q = c->image_window[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 3; ++j)
            {
                r = number(&v, values[j]);
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            const litryn_quantity_length q = image->lengths[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative,  q.em.numerator,
                                         q.em.denominator,     q.em.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 6; ++j)
            {
                r = number(&v, values[j]);
            }
        }
    }
    if (c->graphic)
    {
        const litryn_publishing_graphic *g = c->graphic;
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, g->id, strlen(g->id) + 1);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, g->page_id, strlen(g->page_id) + 1);
        }
        const litryn_u64 parts[] = {c->graphic_operation, g->kind, g->rgb[0], g->rgb[1], g->rgb[2]};
        for (size_t i = 0; r == LITRYN_OK && i < 5; ++i)
        {
            r = number(&v, parts[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < 5; ++i)
        {
            const litryn_quantity_length q = g->lengths[i];
            const litryn_u64 values[] = {q.absolute.numerator, q.absolute.denominator,
                                         q.absolute.negative,  q.em.numerator,
                                         q.em.denominator,     q.em.negative};
            for (size_t j = 0; r == LITRYN_OK && j < 6; ++j)
            {
                r = number(&v, values[j]);
            }
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_NON_PRINTING)
    {
        r = number(&v, c->layer_count);
        for (size_t i = 0; r == LITRYN_OK && i < c->layer_count; ++i)
        {
            r = number(&v, c->layers[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_OWNER_DECORATIONS)
    {
        r = number(&v, c->decoration_count);
        for (size_t i = 0; r == LITRYN_OK && i < c->decoration_count; ++i)
        {
            r = name_record(&v, c->decorations[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_PAGE_TREE)
    {
        const litryn_publishing_tree_request *tree = c->tree;
        const litryn_u64 parts[] = {tree->action,
                                    tree->count,
                                    tree->dx.absolute.numerator,
                                    tree->dx.absolute.denominator,
                                    tree->dx.absolute.negative,
                                    tree->dy.absolute.numerator,
                                    tree->dy.absolute.denominator,
                                    tree->dy.absolute.negative,
                                    tree->field,
                                    tree->clear,
                                    tree->ratio[0].numerator,
                                    tree->ratio[0].denominator,
                                    tree->ratio[0].negative,
                                    tree->ratio[1].numerator,
                                    tree->ratio[1].denominator,
                                    tree->ratio[1].negative,
                                    tree->width.absolute.numerator,
                                    tree->width.absolute.denominator,
                                    tree->height.absolute.numerator,
                                    tree->height.absolute.denominator,
                                    tree->specified,
                                    tree->rgb[0],
                                    tree->rgb[1],
                                    tree->rgb[2]};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
        const char *const names[] = {tree->target, tree->before, tree->name};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = name_record(&v, names[i]);
        }
        for (size_t i = 0; r == LITRYN_OK && i < tree->count; ++i)
        {
            r = name_record(&v, tree->ids[i]);
        }
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_DOCUMENT_IDENTITY || c->kind == LITRYN_EDITOR_PAGE_NUMBERING ||
         c->kind == LITRYN_EDITOR_GRAPHIC_LINE || c->kind == LITRYN_EDITOR_BOX_EDIT))
    {
        r = number(&v, c->furniture_field);
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_MARGIN_TEXT)
    {
        r = number(&v, c->furniture_field);
        r = r == LITRYN_OK ? number(&v, c->composition_value) : r;
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_MARGIN_TYPED)
    {
        r = number(&v, c->furniture_field);
        r = r == LITRYN_OK ? number(&v, c->from) : r;
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_DECORATION_FIELD)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns, c->paragraph_choice};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_COUNTER_STYLE)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns, c->paragraph_choice};
        for (size_t i = 0; r == LITRYN_OK && i < 3; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FIGURE_SET)
    {
        r = number(&v, c->frame_columns);
        if (r == LITRYN_OK)
        {
            r = number(&v, c->furniture_field);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FRAME_PROPERTIES)
    {
        r = number(&v, c->frame_columns);
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_balance);
        }
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_FLOW_SET)
    {
        const litryn_u64 parts[] = {c->furniture_field, c->frame_columns,
                                    c->furniture_length.absolute.numerator,
                                    c->furniture_length.absolute.denominator};
        for (size_t i = 0; r == LITRYN_OK && i < 4; ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (c->frame_create)
    {
        const char *const ids[] = {c->frame_create->id, c->frame_create->page,
                                   c->frame_create->story, c->frame_create->after};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(ids) / sizeof(ids[0]); ++i)
        {
            r = name_record(&v, ids[i]);
        }
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_create->columns | (litryn_u64)c->frame_create->unit << 8);
        }
    }
    if (c->kind == LITRYN_EDITOR_FRAME_GEOMETRY || c->frame_create)
    {
        if (r == LITRYN_OK && !c->frame_create)
        {
            r = number(&v, c->frame_fields);
        }
        for (size_t field = 0; r == LITRYN_OK && field < LITRYN_PUBLISHING_FRAME_LENGTHS; ++field)
        {
            const litryn_quantity_length value =
                c->frame_create ? c->frame_create->lengths[field] : c->frame_lengths[field];
            const litryn_u64 parts[] = {value.absolute.numerator, value.absolute.denominator,
                                        value.absolute.negative,  value.em.numerator,
                                        value.em.denominator,     value.em.negative};
            for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
            {
                r = number(&v, parts[i]);
            }
        }
    }
    if (r == LITRYN_OK && (c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
                           c->kind == LITRYN_EDITOR_PARAGRAPH_COMPOSITION))
    {
        r = number(&v, c->composition_inherit);
    }
    if (r == LITRYN_OK && c->kind == LITRYN_EDITOR_STYLE_PROPERTY)
    {
        r = property_put(&v, &c->property);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->format_count; ++i)
    {
        const litryn_editor_typing_format *const f = &c->formats[i];
        const litryn_u64 parts[] = {(litryn_u64)f->kind, (litryn_u64)f->wrapper, f->on, f->length};
        for (size_t k = 0; r == LITRYN_OK && k < sizeof(parts) / sizeof(parts[0]); ++k)
        {
            r = number(&v, parts[k]);
        }
        r = r == LITRYN_OK ? property_put(&v, &f->property) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&v, f->text, f->length) : r;
    }
    if (c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH)
    {
        const litryn_quantity_length value = c->paragraph_length;
        const litryn_u64 parts[] = {(litryn_u64)c->paragraph_field,
                                    c->paragraph_inherit,
                                    c->paragraph_choice,
                                    value.absolute.numerator,
                                    value.absolute.denominator,
                                    value.absolute.negative,
                                    value.em.numerator,
                                    value.em.denominator,
                                    value.em.negative};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PARAGRAPH_FIELDS)
    {
        const litryn_quantity_length type = c->property.size;
        const litryn_quantity_length length = c->paragraph_length;
        const litryn_u64 parts[] = {c->furniture_field,        c->frame_fields,
                                    c->frame_columns,          (litryn_u64)c->property.field,
                                    c->property.inherit,       c->property.boolean,
                                    type.absolute.numerator,   type.absolute.denominator,
                                    c->property.length,        (litryn_u64)c->paragraph_field,
                                    c->paragraph_inherit,      c->paragraph_choice,
                                    length.absolute.numerator, length.absolute.denominator,
                                    length.absolute.negative,  c->property.unit,
                                    length.em.numerator,       length.em.denominator,
                                    length.em.negative};
        for (size_t i = 0; r == LITRYN_OK && i < sizeof(parts) / sizeof(parts[0]); ++i)
        {
            r = number(&v, parts[i]);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, c->property.text, c->property.length);
        }
        if (r == LITRYN_OK)
        {
            r = name_record(&v, c->style);
        }
    }
    if (c->kind == LITRYN_EDITOR_FRAME_THREAD)
    {
        if (r == LITRYN_OK)
        {
            r = number(&v, c->frame_count);
        }
        for (size_t i = 0; r == LITRYN_OK && i < c->frame_count; ++i)
        {
            r = name_record(&v, c->frame_order[i]);
        }
    }
    if (c->kind == LITRYN_EDITOR_PAGE_ORDER)
    {
        if (r == LITRYN_OK)
        {
            r = number(&v, c->page_count);
        }
        for (size_t i = 0; r == LITRYN_OK && i < c->page_count; ++i)
        {
            r = name_record(&v, c->page_order[i]);
        }
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_STORY_STYLE || c->kind == LITRYN_EDITOR_TEXT_STYLE ||
         c->kind == LITRYN_EDITOR_PARAGRAPH_STYLE || c->kind == LITRYN_EDITOR_STYLE_COMPOSITION ||
         c->kind == LITRYN_EDITOR_STYLE_PROPERTY || c->kind == LITRYN_EDITOR_STYLE_CREATE ||
         c->kind == LITRYN_EDITOR_STYLE_DUPLICATE || c->kind == LITRYN_EDITOR_STYLE_DELETE ||
         c->kind == LITRYN_EDITOR_LABEL_RENAME || c->kind == LITRYN_EDITOR_VALUE_SET ||
         c->kind == LITRYN_EDITOR_PAGE_NUMBERING || c->kind == LITRYN_EDITOR_MARGIN_TEXT ||
         c->kind == LITRYN_EDITOR_GRAPHIC_PAINT || c->kind == LITRYN_EDITOR_GRAPHIC_LINE ||
         c->kind == LITRYN_EDITOR_BOX_EDIT || c->kind == LITRYN_EDITOR_DECORATION_FIELD ||
         c->kind == LITRYN_EDITOR_STYLE_PARAGRAPH || c->kind == LITRYN_EDITOR_COUNTER_STYLE))
    {
        r = name_record(&v, c->style);
    }
    if (r == LITRYN_OK &&
        (c->kind == LITRYN_EDITOR_USE_INPUT || c->kind == LITRYN_EDITOR_USE_PLACE))
    {
        r = name_record(&v, c->style);
        if (r == LITRYN_OK)
        {
            r = name_record(&v, c->input);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&v, c->text, c->length);
    }
    if (r == LITRYN_OK && c->source_length)
    {
        r = litryn_vector_append(&v, c->source, c->source_length);
    }
    for (size_t i = 0; r == LITRYN_OK && i < c->count; ++i)
    {
        const litryn_editor_source_change *change = c->changes + i;
        r = number(&v, change->from);
        if (r == LITRYN_OK)
        {
            r = number(&v, change->to);
        }
        if (r == LITRYN_OK)
        {
            r = number(&v, change->length);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&v, change->text, change->length);
        }
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return r;
    }
    *out = v;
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
    litryn_result r = litryn_live_frontend_prepare(s->live);
    litryn_authored_source_entry entry;
    const litryn_authored_result *authored = litryn_live_authored(s->live);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_source(authored, 0, &entry);
    }
    return r == LITRYN_OK ? litryn_live_publishing(s->live, entry.id, out) : r;
}
