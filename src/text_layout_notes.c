#include "text_layout_internal.h"
#include "text_notes.h"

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

/* What the text's k-th mark is of, as the context its first byte has says. */
static note_part mark_of(const litryn_text_itemization_view *v, litryn_text_note_place at)
{
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor contexts = {0};
    const litryn_text_place *p = litryn_text_cursor_seek_byte(&cursor, v->chunks, at.byte, false);
    for (size_t i = 0; i < p->chunk->mapping_count; ++i)
    {
        const litryn_text_mapping_record m = litryn_text_chunk_mapping(p->chunk, i);
        if (m.logical_length && p->logical + m.logical_start == at.byte)
        {
            return part_of(v->contexts, &contexts, litryn_text_place_context(p, m.supplier),
                           LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK);
        }
    }
    return (note_part){0};
}

/* Oracle: the bodies the text's paragraphs stand in, one after another after all the text, are
 * those its list has, each its own mark's. */
static bool bodies_match(const litryn_text_itemization_view *v, const litryn_text_notes *notes)
{
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor contexts = {0};
    size_t open = SIZE_MAX; /* The body before: a note shown twice has two, a context each. */
    litryn_blocks_place near = {0};
    size_t note = 0;
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const size_t body = litryn_typography_note_round(
            v->contexts, &contexts, litryn_text_paragraph_at(v, &cursor, i).context, true);
        const note_part c =
            part_of(v->contexts, &contexts, body, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE);
        const bool begins = c.context && body != open;
        note += begins;
        open = body;
        if (litryn_text_notes_begins(notes, i, &near) != begins ||
            litryn_text_notes_of(notes, i, &near) != note || (note && !c.context) ||
            (begins && !same_note(mark_of(v, litryn_text_notes_mark(notes, note - 1)), c)))
        {
            return false;
        }
    }
    return note == litryn_text_notes_count(notes);
}

/* Oracle: the marks its mappings have are those the text's list has, and its bodies are. One whose
 * marks have not each a body is refused. */
static bool notes_match(const litryn_text_itemization_view *v)
{
    const litryn_text_notes *notes = litryn_text_sequence_notes(v->chunks);
    const size_t count = litryn_text_notes_count(notes);
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor contexts = {0};
    size_t previous = SIZE_MAX; /* The context of the mark before, as of the body (bodies_match). */
    size_t k = 0;
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(v, &cursor, i);
        const note_part c =
            part_of(v->contexts, &contexts, m.context, LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK);
        if (m.owner.domain != LITRYN_FLOW_GENERATED || !m.logical_length || !c.context ||
            m.context == previous)
        {
            continue;
        }
        previous = m.context;
        if (k == count || litryn_text_notes_mark(notes, k).byte != m.logical_start ||
            !same_note(mark_of(v, litryn_text_notes_mark(notes, k)), c))
        {
            return false;
        }
        ++k;
    }
    return k == count && (!count || !litryn_text_notes_paired(notes) || bodies_match(v, notes));
}

litryn_result litryn_layout_first_footnote(const litryn_text_layout_request *q, size_t *out)
{
    litryn_text_itemization_view iv;
    if (litryn_text_itemization_get(q->items, &iv) != LITRYN_OK ||
        (q->verify_reuse && !notes_match(&iv)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_notes *notes = litryn_text_sequence_notes(iv.chunks);
    *out = litryn_text_notes_count(notes) ? litryn_text_notes_mark(notes, 0).byte : SIZE_MAX;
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

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.notes): where the text's stand, whose bodies'
 * paragraphs the realization entered after the text in their marks' order; marks without them
 * refuse at the first. The bodies are set at the thread's narrowest column's measure, in every
 * column alike. The gap above an area is the first body's before-space; the bodies are set with
 * none. */
litryn_result litryn_frame_notes(frame_composition *f, litryn_layout_unit narrowest)
{
    const litryn_text_layout_frames *input = f->request->frames;
    litryn_text_itemization_view iv;
    FRAME_TRY(litryn_text_itemization_get(f->request->items, &iv));
    if (iv.paragraph_count != f->paragraphs || (f->request->verify_reuse && !notes_match(&iv)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_notes *notes = litryn_text_sequence_notes(iv.chunks);
    if (!litryn_text_notes_count(notes))
    {
        return LITRYN_OK;
    }
    f->flow.notes = notes;
    f->flow.note_count = litryn_text_notes_count(notes);
    f->first_mark = litryn_text_notes_mark(notes, 0).paragraph;
    if (!litryn_text_notes_paired(notes))
    {
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
        f->split_paragraph = f->stand_end = f->first_mark;
        return LITRYN_OK;
    }
    f->note_paragraph = litryn_text_notes_body(notes, 0).paragraph;
    f->flow.note_measure = narrowest;
    /* The gap: the first body paragraph's before-space that is no marker's (a marker has none). */
    size_t gap_from = f->note_paragraph;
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

void litryn_frame_notes_refused(frame_composition *f, size_t i)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const litryn_paragraph_inputs *row = litryn_text_layout_input(input, i);
    const bool cell = (input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) && row->cell;
    f->refusal = litryn_footnote_paragraph_refusal(row->break_before != 0, cell);
    f->split_paragraph = i;
    f->stand_end = i + 1;
    while (cell && f->stand_end < f->paragraphs &&
           litryn_text_layout_input(input, f->stand_end)->cell)
    {
        ++f->stand_end;
    }
}

/* The plan's footnotes from composition (litryn_publishing_flow_plan.areas): the areas, and where
 * the bodies' lines begin. */
litryn_result litryn_frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected)
{
    f->note_line = litryn_paragraph_note_read(selected->result, 0,
                                              litryn_text_notes_mark(f->flow.notes, 0).byte)
                       .first_line;
    litryn_vector areas;
    FRAME_TRY(litryn_vector_init(&areas, f->allocator, sizeof(litryn_publishing_flow_area),
                                 _Alignof(litryn_publishing_flow_area)));
    litryn_paragraph_line_reader reader = {.result = selected->result};
    litryn_note_area area = {0};
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && litryn_paragraph_area_next(&reader, &area))
    {
        const litryn_publishing_flow_area made = {.column = area.region,
                                                  .height = area.height,
                                                  .first_line = f->note_line + area.first,
                                                  .line_count = area.lines};
        s = litryn_vector_append(&areas, &made, 1);
    }
    s = s == LITRYN_OK
            ? litryn_frame_allocate(f, areas.length, sizeof(*f->areas),
                                    _Alignof(litryn_publishing_flow_area), (void **)&f->areas)
            : s;
    if (s == LITRYN_OK && areas.length)
    {
        memcpy(f->areas, areas.data, areas.length * sizeof(*f->areas));
        f->area_count = areas.length;
    }
    litryn_vector_destroy(&areas);
    return s;
}

#undef FRAME_TRY
#endif
