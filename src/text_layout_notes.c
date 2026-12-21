#include "text_layout_internal.h"

/* Whether a mark's or body's contexts are one note's: an authored \\footnote's by its call, a
 * generated one's by its key (litryn_typography_context.note). */
static bool same_note(const litryn_typography_context *a, const litryn_typography_context *b)
{
    if (!a || !b)
    {
        return false;
    }
    if (a->note || b->note)
    {
        return a->note == b->note;
    }
    return litryn_authored_handle_is_valid(a->owner) &&
           litryn_authored_handle_equal(a->owner, b->owner);
}

/* A supplier binds all its mappings to the same current context. In supplier order only
 * its first logical byte can begin a mark. A mark may cross suppliers and chunk boundaries. */
typedef struct mark_cursor
{
    size_t chunk, entry;
    const litryn_typography_context *previous;
} mark_cursor;

static const litryn_typography_context *next_mark(const litryn_text_itemization_view *v,
                                                  mark_cursor *cursor, size_t *at)
{
    while (cursor->chunk < v->chunk_count)
    {
        const litryn_text_chunk_place *place = &v->chunks[cursor->chunk];
        const litryn_text_chunk *chunk = place->chunk;
        const bool ordered = chunk->reaches && chunk->ordered_suppliers;
        const size_t count = ordered ? chunk->supplier_count : chunk->mapping_count;
        while (cursor->entry < count)
        {
            const size_t i = cursor->entry++;
            size_t supplier = i;
            size_t logical;
            if (ordered)
            {
                logical = chunk->reaches[i].first_logical;
                if (logical == UINT32_MAX)
                {
                    continue;
                }
            }
            else
            {
                const litryn_text_mapping_record m = litryn_text_chunk_mapping(chunk, i);
                if (!m.logical_length)
                {
                    continue;
                }
                supplier = m.supplier;
                logical = m.logical_start;
            }
            const litryn_text_supplier *s = &v->suppliers[place->supplier + supplier];
            if (s->owner.domain != LITRYN_FLOW_GENERATED)
            {
                continue;
            }
            const litryn_typography_context *c =
                litryn_typography_context_at(v->typography, s->context);
            if (c && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK &&
                !same_note(cursor->previous, c))
            {
                cursor->previous = c;
                *at = place->logical + logical;
                return c;
            }
        }
        ++cursor->chunk;
        cursor->entry = 0;
    }
    *at = SIZE_MAX;
    return NULL;
}

/* Independent flat oracle, including each mark's current binding. */
static bool marks_match(const litryn_text_itemization_view *v)
{
    size_t cursor = 0;
    size_t at;
    mark_cursor marks = {0};
    const litryn_typography_context *previous = NULL;
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(v, &cursor, i);
        const litryn_typography_context *c = litryn_typography_context_at(v->typography, m.context);
        if (m.owner.domain == LITRYN_FLOW_GENERATED && m.logical_length && c &&
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK && !same_note(previous, c))
        {
            if (next_mark(v, &marks, &at) != c || at != m.logical_start)
            {
                return false;
            }
            previous = c;
        }
    }
    return !next_mark(v, &marks, &at);
}

litryn_result litryn_layout_first_footnote(const litryn_text_layout_request *q, size_t *out)
{
    litryn_text_itemization_view iv;
    if (litryn_text_itemization_get(q->items, &iv) != LITRYN_OK ||
        (q->verify_reuse && !marks_match(&iv)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    mark_cursor cursor = {0};
    (void)next_mark(&iv, &cursor, out);
    return LITRYN_OK;
}

#ifdef LITRYN_TEXT_OPTIMIZER
#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The note whose body a paragraph is (LANGUAGE §8): the \\footnote its context is inside,
 * else null. */
static const litryn_typography_context *note_body(const litryn_typography_result *t, size_t context)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(t, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return NULL;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return c;
        }
        at = c->parent;
    }
    return NULL;
}

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.note_bodies): the bodies' paragraphs, which the
 * realization entered after the text, and each mark, paired by the \\footnote both are of, in
 * the order the marks stand. The bodies are set at the thread's narrowest column's measure, in
 * every column alike. A body with a drop cap, a break or a table (or lanes or a span, below)
 * refuses at the first mark. The gap above an area is the first body's
 * before-space; the bodies are set with none. */
litryn_result litryn_frame_notes(frame_composition *f, const litryn_typesetting_view *shaped,
                                 litryn_layout_unit narrowest)
{
    const litryn_text_layout_frames *input = f->request->frames;
    litryn_text_itemization_view iv;
    FRAME_TRY(litryn_text_itemization_get(f->request->items, &iv));
    if (iv.paragraph_count != f->paragraphs || (f->request->verify_reuse && !marks_match(&iv)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A story none of whose contexts is a mark's has none: its mappings are not read. */
    bool marked = false;
    const size_t contexts = litryn_typography_context_count(iv.typography);
    for (size_t i = 0; i < contexts && !marked; ++i)
    {
        const litryn_typography_context *c = litryn_typography_context_at(iv.typography, i);
        marked = c && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    }
    if (!marked)
    {
        return LITRYN_OK;
    }
    mark_cursor cursor = {0};
    size_t marks = 0;
    size_t logical;
    while (next_mark(&iv, &cursor, &logical))
    {
        ++marks;
    }
    if (!marks)
    {
        return LITRYN_OK;
    }
    FRAME_TRY(litryn_frame_allocate(f, f->paragraphs, sizeof(unsigned), _Alignof(unsigned),
                                    (void **)&f->flow.note_bodies));
    f->flow.note_body_count = f->paragraphs;
    FRAME_TRY(litryn_frame_allocate(f, marks, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->flow.note_marks));
    f->flow.note_count = marks;
    size_t *at = (size_t *)f->flow.note_marks;
    unsigned *bodies = (unsigned *)f->flow.note_bodies;
    cursor = (mark_cursor){0};
    /* The bodies, notes in their marks' order. */
    size_t note = 0;
    const litryn_typography_context *open = NULL;
    bool paired = true;
    size_t first_body = f->paragraphs;
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const litryn_typography_context *owner = note_body(iv.typography, iv.paragraphs[i].context);
        bodies[i] = 0;
        if (!owner)
        {
            paired &= first_body == f->paragraphs; /* The bodies are the last paragraphs. */
            continue;
        }
        first_body = first_body < i ? first_body : i;
        if (!same_note(open, owner))
        {
            open = owner;
            /* The next mark's note. */
            paired &= note < marks && same_note(next_mark(&iv, &cursor, &at[note]), owner);
            ++note;
        }
        bodies[i] = (unsigned)note;
    }
    paired &= note == marks;
    if (!note)
    {
        /* No body consumed the first mark. It still locates the refusal. */
        (void)next_mark(&iv, &cursor, at);
    }
    /* The paragraph of the first mark, where a refusal is located. */
    f->first_mark = 0;
    while (f->first_mark + 1 < f->paragraphs &&
           litryn_typesetting_paragraph_at(shaped, f->first_mark + 1).logical_start <= at[0])
    {
        ++f->first_mark;
    }
    /* A body breaks to no column, frame or page, and has no table: one that does stands in,
     * the paragraph set without its break, the table's paragraphs without their table. */
    size_t broken = SIZE_MAX;
    for (size_t i = first_body; i < f->paragraphs && broken == SIZE_MAX; ++i)
    {
        if ((i < f->flow.break_count && litryn_text_layout_input(input, i)->break_before != 0) ||
            ((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
             litryn_text_layout_input(input, i)->cell))
        {
            broken = i;
        }
    }
    if (!paired || broken != SIZE_MAX)
    {
        f->refusal = paired && (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                             litryn_text_layout_input(input, broken)->cell
                         ? LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE
                         : LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
        f->split_paragraph = paired ? broken : f->first_mark;
        f->stand_end = f->split_paragraph + (paired ? 1 : 0);
        while (paired && (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
               litryn_text_layout_input(input, broken)->cell && f->stand_end < f->paragraphs &&
               litryn_text_layout_input(input, f->stand_end)->cell)
        {
            ++f->stand_end;
        }
        return LITRYN_OK;
    }
    f->flow.note_measure = narrowest;
    /* The bodies: no spacing, no keep; the gap above an area is the first body's before-space. */
    /* The gap: the first body paragraph's before-space that is no marker's (a marker has none). */
    size_t gap_from = first_body;
    while (gap_from + 1 < f->paragraphs && (input->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
           litryn_text_layout_input(input, gap_from)->hanging_end)
    {
        ++gap_from;
    }
    f->flow.note_gap = (input->paragraph_inputs || input->input_at) && gap_from < input->input_count
                           ? litryn_text_layout_input(input, gap_from)->spacing.before
                           : 0;
    return LITRYN_OK;
}

/* The plan's footnotes from composition (litryn_publishing_flow_plan.areas): the areas, each
 * mark's line and each note's first line. */
litryn_result litryn_frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected)
{
    const size_t count = f->flow.note_count;
    f->area_count = selected->area_count;
    FRAME_TRY(litryn_frame_allocate(f, f->area_count, sizeof(*f->areas),
                                    _Alignof(litryn_publishing_flow_area), (void **)&f->areas));
    for (size_t k = 0; k < f->area_count; ++k)
    {
        f->areas[k] = (litryn_publishing_flow_area){.column = selected->areas[k].region,
                                                    .height = selected->areas[k].height};
    }
    FRAME_TRY(litryn_frame_allocate(f, count, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->note_mark_lines));
    FRAME_TRY(litryn_frame_allocate(f, count, sizeof(size_t), _Alignof(size_t),
                                    (void **)&f->note_starts));
    /* The bodies' first paragraph, and each note's first line: its first paragraph's. */
    f->note_paragraph = f->paragraphs;
    litryn_paragraph_line_reader choices = {.result = selected->result};
    unsigned note = 0;
    for (size_t i = 0; i < selected->paragraph_count; ++i)
    {
        const litryn_paragraph_selection *choice = litryn_paragraph_selection_read(&choices, i);
        const size_t pi = choice->input_paragraph;
        if (pi != i || pi >= f->flow.note_body_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const unsigned body = f->flow.note_bodies[pi];
        if (body && f->note_paragraph == f->paragraphs)
        {
            f->note_paragraph = pi;
        }
        if (body && body != note)
        {
            if (note >= count || body != note + 1 || !choice->line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->note_starts[note] = choice->first_line;
            note = body;
        }
    }
    if (note != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each mark's line: the text line whose bytes hold it. */
    litryn_paragraph_line_reader reader = {.result = selected->result};
    size_t line = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const size_t mark = f->flow.note_marks[k];
        while (line < f->note_starts[0])
        {
            const litryn_paragraph_line_position l = litryn_paragraph_position_read(&reader, line);
            if (l.logical_start <= mark && mark < l.consumed_boundary)
            {
                break;
            }
            ++line;
        }
        if (line == f->note_starts[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->note_mark_lines[k] = line;
    }
    return LITRYN_OK;
}

#undef FRAME_TRY
#endif
