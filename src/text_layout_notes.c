#include "text_layout_internal.h"

/* The context of a note's mark or body, NULL for none, and its key: one the note's own
 * (litryn_typography_note_of), zero for an authored \\footnote's. */
typedef struct note_part
{
    const litryn_typography_context *context;
    size_t key;
} note_part;

/* Context `at` as a part of a note where it has the `semantic` of one, a mark's or a body's. */
static note_part part_of(const litryn_typography_store *s, litryn_typography_cursor *cursor,
                         size_t at, litryn_typography_semantic semantic)
{
    const litryn_typography_context *context = litryn_typography_context_in(s, cursor, at);
    return context && context->semantic == semantic
               ? (note_part){.context = context, .key = litryn_typography_note_of(s, cursor, at)}
               : (note_part){0};
}

/* Whether a mark and a body are one note's: an authored \\footnote's by its call, a generated
 * one's by its key. */
static bool same_note(note_part a, note_part b)
{
    if (!a.context || !b.context)
    {
        return false;
    }
    if (a.key || b.key)
    {
        return a.key == b.key;
    }
    return litryn_authored_handle_is_valid(a.context->owner) &&
           litryn_authored_handle_equal(a.context->owner, b.context->owner);
}

/* A supplier binds all its mappings to the same current context. In supplier order only
 * its first logical byte can begin a mark. A mark may cross suppliers and chunk boundaries. */
typedef struct mark_cursor
{
    size_t chunk, entry;
    litryn_text_cursor at;
    litryn_typography_cursor context;
    note_part previous;
} mark_cursor;

static note_part next_mark(const litryn_text_itemization_view *v, mark_cursor *cursor, size_t *at)
{
    while (cursor->chunk < v->chunk_count)
    {
        const litryn_text_place *place =
            litryn_text_place_at(&cursor->at, v->chunks, cursor->chunk);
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
            if (place->part->suppliers[supplier].owner.domain != LITRYN_FLOW_GENERATED)
            {
                continue;
            }
            const note_part c =
                part_of(v->contexts, &cursor->context, litryn_text_place_context(place, supplier),
                        LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK);
            if (c.context && !same_note(cursor->previous, c))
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
    return (note_part){0};
}

/* Independent flat oracle, including each mark's current binding. */
static bool marks_match(const litryn_text_itemization_view *v)
{
    litryn_text_cursor cursor = {0};
    size_t at;
    mark_cursor marks = {0};
    litryn_typography_cursor contexts = {0};
    note_part previous = {0};
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(v, &cursor, i);
        const note_part c =
            part_of(v->contexts, &contexts, m.context, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK);
        if (m.owner.domain == LITRYN_FLOW_GENERATED && m.logical_length && c.context &&
            !same_note(previous, c))
        {
            if (next_mark(v, &marks, &at).context != c.context || at != m.logical_start)
            {
                return false;
            }
            previous = c;
        }
    }
    return !next_mark(v, &marks, &at).context;
}

litryn_result litryn_layout_first_footnote(const litryn_text_layout_request *q, size_t *out)
{
    litryn_text_itemization_view iv;
    if (litryn_text_itemization_get(q->items, &iv) != LITRYN_OK ||
        (q->verify_reuse && !marks_match(&iv)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_typography_summary_of(iv.typography).footnote_marks)
    {
        *out = SIZE_MAX;
        return LITRYN_OK;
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
 * else none. */
static note_part note_body(const litryn_typography_store *s, litryn_typography_cursor *cursor,
                           size_t context)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_in(s, cursor, at);
        const size_t parent = c ? litryn_typography_parent(s, c, at) : at;
        if (parent != LITRYN_TYPOGRAPHY_NONE && parent >= at)
        {
            break;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return part_of(s, cursor, at, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE);
        }
        at = parent;
    }
    return (note_part){0};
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
    if (!litryn_typography_summary_of(iv.typography).footnote_marks)
    {
        return LITRYN_OK;
    }
    mark_cursor cursor = {0};
    size_t marks = 0;
    size_t logical;
    while (next_mark(&iv, &cursor, &logical).context)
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
    note_part open = {0};
    litryn_typography_cursor contexts = {0};
    bool paired = true;
    size_t first_body = f->paragraphs;
    litryn_text_cursor placed = {0};
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const note_part owner =
            note_body(iv.contexts, &contexts, litryn_text_paragraph_at(&iv, &placed, i).context);
        bodies[i] = 0;
        if (!owner.context)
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
    f->note_paragraph = first_body;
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

/* The plan's footnotes from composition (litryn_publishing_flow_plan.areas): the areas, and where
 * the bodies' lines begin. */
litryn_result litryn_frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected)
{
    f->note_line =
        litryn_paragraph_note_read(selected->result, 0, f->flow.note_marks[0]).first_line;
    f->area_count = selected->area_count;
    FRAME_TRY(litryn_frame_allocate(f, f->area_count, sizeof(*f->areas),
                                    _Alignof(litryn_publishing_flow_area), (void **)&f->areas));
    for (size_t k = 0; k < f->area_count; ++k)
    {
        litryn_note_area_place area;
        if (!litryn_note_area_nth(selected->areas, k, &area))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->areas[k] = (litryn_publishing_flow_area){.column = area.region,
                                                    .height = area.fill.height,
                                                    .first_line = f->note_line + area.first,
                                                    .line_count = area.fill.lines};
    }
    return LITRYN_OK;
}

#undef FRAME_TRY
#endif
