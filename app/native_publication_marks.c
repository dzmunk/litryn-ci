/* Inserted pages, first pages and blanks in the current layout. */
#include "content_occurrences.h"
#include "native_layout_inputs.h"
#include "native_publication_internal.h"
#include <string.h>

/* How many frames are written for the text of flow `sequence`, which it fills before its flow's. */
static size_t written_frames(const litryn_publishing_view *graph, size_t sequence)
{
    const litryn_publishing_sequence *flow = graph->sequences + sequence;
    size_t count = 0;
    for (size_t at = graph->stories[flow->story].first_frame;
         at != flow->first_frame && at != SIZE_MAX; ++count)
    {
        at = litryn_publishing_frame_at(graph->order, at).next;
    }
    return count;
}

/* Occurrence of a flow that is frame `frame` of its text, `written` standing before the flow's;
 * zero for one of those and for none. */
static unsigned occurrence_of(const litryn_publishing_sequence *flow, size_t written,
                              litryn_text_frame frame)
{
    return frame.own >= written && frame.own - written < flow->occurrences
               ? (unsigned)(frame.own - written) + 1
               : 0;
}

unsigned litryn_native_frame_occurrence(const litryn_publishing_view *graph,
                                        litryn_text_frame frame, size_t sequence)
{
    return occurrence_of(graph->sequences + sequence, written_frames(graph, sequence), frame);
}

/* A reader's places in a text, line after line. */
typedef struct text_reader
{
    litryn_text_cursor chunk;
    litryn_typography_cursor context;
    litryn_content_cursor occurrence;
} text_reader;

/* Where text of `context` stands in its text's order: a collected endnote's body where its
 * \\endnotes is written, or the call that made that, any other at its own source start. It stands
 * in the list its collector makes, and a list a call made is that call's, which its text is written
 * at. The outermost list tells it: a note's body may hold others. */
static litryn_result anchor_start(const litryn_text_itemization_view *text,
                                  const litryn_authored_result *authored, text_reader *at,
                                  size_t context, size_t *start)
{
    litryn_authored_handle collector = litryn_authored_handle_null();
    size_t made = LITRYN_TYPOGRAPHY_NONE;
    for (size_t in = context; in != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_text_context_at(text, in);
        const size_t parent = c ? litryn_typography_parent(text->contexts, c, in) : in;
        if (parent != LITRYN_TYPOGRAPHY_NONE && parent >= in)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST)
        {
            litryn_authored_construct_info construct;
            if (c->identity.domain == LITRYN_FLOW_GENERATED)
            {
                made = in;
            }
            else if (litryn_authored_handle_is_valid(c->owner) &&
                     litryn_authored_result_construct(authored, c->owner, &construct) ==
                         LITRYN_OK &&
                     construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                collector = c->owner;
                made = LITRYN_TYPOGRAPHY_NONE;
            }
        }
        in = parent;
    }
    if (made != LITRYN_TYPOGRAPHY_NONE)
    {
        const litryn_flow_owner owner =
            litryn_typography_owner_of(text->contexts, &at->context, made);
        collector =
            litryn_content_occurrence_at(text->chunks, &at->occurrence, owner.occurrence).made.call;
    }
    if (litryn_authored_handle_is_valid(collector))
    {
        litryn_authored_origin whole;
        TRY(litryn_authored_result_whole(authored, collector, &whole));
        *start = whole.start;
    }
    return LITRYN_OK;
}

/* A flow's lines, read by the pages they stand on. */
typedef struct flow_pages
{
    const litryn_publishing_view *graph;
    size_t sequence;
    size_t written; /* Its text's frames before the flow's own, by which its lines name them. */
    const litryn_publishing_flow_view *flow;
    size_t columns; /* The thread's; the notes' areas follow them. */
} flow_pages;

static flow_pages pages_of(const litryn_publishing_view *graph, size_t sequence,
                           const litryn_publishing_flow_view *flow)
{
    size_t low = 0;
    size_t high = flow->column_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (flow->columns[middle].area_of)
        {
            high = middle;
        }
        else
        {
            low = middle + 1;
        }
    }
    return (flow_pages){graph, sequence, written_frames(graph, sequence), flow, low};
}

/* The column holding line `line`, or the columns' count: each column's lines begin where those of
 * the one before it end. */
static size_t column_holding(const flow_pages *p, size_t line)
{
    size_t low = 0;
    size_t high = p->flow->column_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (p->flow->columns[middle].first_line <= line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    const litryn_publishing_flow_column *at = low ? &p->flow->columns[low - 1] : NULL;
    return at && line - at->first_line < at->line_count ? low - 1 : p->flow->column_count;
}

/* The occurrence column `column` stands on, zero for another flow's page or for none. */
static unsigned column_page(const flow_pages *p, size_t column)
{
    return column < p->flow->column_count
               ? occurrence_of(p->graph->sequences + p->sequence, p->written,
                               (litryn_text_frame){p->flow->columns[column].box.frame})
               : 0;
}

/* Whether the notes' area at the foot of thread column `column` holds a line. */
static bool notes_under(const flow_pages *p, size_t column)
{
    size_t low = p->columns;
    size_t high = p->flow->column_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (p->flow->columns[middle].area_of <= column)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < p->flow->column_count && p->flow->columns[low].area_of == column + 1 &&
           p->flow->columns[low].line_count;
}

/* Whether occurrence `page`, which column `after` comes after in the thread, holds a line of the
 * text or of its notes. */
static bool page_holds(const flow_pages *p, unsigned page, size_t after)
{
    for (size_t column = after; column-- > 0;)
    {
        const unsigned at = column_page(p, column);
        if (at && at < page)
        {
            return false;
        }
        if (at == page && (p->flow->columns[column].line_count || notes_under(p, column)))
        {
            return true;
        }
    }
    return false;
}

/* Where a line stands in its text's order, a byte of file `entry`, which the text is written in:
 * where the first of its paragraph's authored text to reach it is written there, and a line of what
 * a call or a \\contents makes where that is written (litryn_text_build_written). A page call
 * always ends a text fragment, so a mapping lies wholly before or after the page. */
static litryn_result line_start(const litryn_text_itemization_view *text,
                                const litryn_authored_result *authored, text_reader *at,
                                const litryn_line_compose_line *line, litryn_u32 entry,
                                size_t *start)
{
    const litryn_text_place *place =
        litryn_text_place_of_paragraph(&at->chunk, text->chunks, line->paragraph);
    const litryn_text_paragraph own = litryn_text_place_paragraph(place);
    size_t context = own.context;
    *start = place->base.source;
    for (size_t m = 0; m < own.mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_get(text, own.first_mapping + m);
        if (mapping.owner.domain == LITRYN_FLOW_AUTHORED && mapping.origin.source_entry == entry &&
            (mapping.logical_start + mapping.logical_length > line->logical_start ||
             m + 1 == own.mapping_count))
        {
            *start = mapping.origin.start;
            context = mapping.context;
            break;
        }
    }
    return anchor_start(text, authored, at, context, start);
}

/* Where each page written inside a flow's text stands (LANGUAGE §4 rule 3): after the occurrence
 * holding the last line set before it in source order, or the first when none is. The text's own
 * lines, the first `body` of them, tell it: a footnote's stand after all of these, wherever its
 * page is. `after` has one place per written page of the graph, in source order. */
static litryn_result flow_anchors(const flow_pages *p, const litryn_document_result *document,
                                  const litryn_authored_result *authored,
                                  const litryn_line_compose_view *lines, size_t body,
                                  unsigned *after)
{
    const litryn_publishing_view *view = p->graph;
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &text));
    const litryn_publishing_sequence *flow = view->sequences + p->sequence;
    litryn_line_compose_line_reader reader = litryn_line_compose_lines_read(lines);
    /* Visit composition lines last to first. A line qualifies for a suffix of the
     * remaining pages because their anchors are in source order. The first match
     * assigns each page permanently, even if the line origins are out of order. */
    const size_t first = flow->first_insertion;
    size_t end = first + flow->insertion_count;
    /* A text and the pages in it are written in one file. */
    const litryn_u32 entry =
        end > first ? litryn_publishing_page_definition_at(view->order, view->insertions[first])
                          ->declaration.source_entry
                    : 0;
    text_reader reads = {0};
    size_t column = p->flow->column_count;
    for (size_t i = body < p->flow->placed_lines ? body : p->flow->placed_lines; i && end > first;
         --i)
    {
        while (column &&
               (column == p->flow->column_count || p->flow->columns[column].first_line >= i))
        {
            --column;
        }
        const litryn_line_compose_line line = litryn_line_compose_read_line(&reader, i - 1);
        if (line.paragraph >= text.paragraph_count)
        {
            continue;
        }
        const unsigned occurrence = column_page(p, column);
        if (occurrence)
        {
            size_t start = 0;
            TRY(line_start(&text, authored, &reads, &line, entry, &start));
            while (end > first && start < litryn_publishing_page_definition_at(
                                              view->order, view->insertions[end - 1])
                                              ->declaration.start)
            {
                after[--end] = occurrence;
            }
        }
    }
    while (end > first)
    {
        after[--end] = 1;
    }
    return LITRYN_OK;
}

void litryn_native_page_marks_release(litryn_native_page_marks *m)
{
    if (m && m->marks)
    {
        litryn_deallocate(m->allocator, m->marks, m->capacity * sizeof(*m->marks),
                          _Alignof(litryn_publishing_page_mark));
    }
    if (m)
    {
        *m = (litryn_native_page_marks){.allocator = m->allocator};
    }
}

/* Room for `count` marks, from the marks' allocator; on failure nothing changes. */
static litryn_result marks_reserve(litryn_native_page_marks *m, size_t count)
{
    if (m->count > m->capacity || (m->capacity && !m->marks))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count <= m->capacity)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / 2 / sizeof(*m->marks))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t capacity = count < 8 ? 8 : count * 2;
    litryn_publishing_page_mark *grown = NULL;
    TRY(litryn_allocate(m->allocator, capacity * sizeof(*grown),
                        _Alignof(litryn_publishing_page_mark), (void **)&grown));
    if (m->marks && m->count)
    {
        memcpy(grown, m->marks, m->count * sizeof(*grown));
    }
    if (m->marks)
    {
        litryn_deallocate(m->allocator, m->marks, m->capacity * sizeof(*m->marks),
                          _Alignof(litryn_publishing_page_mark));
    }
    m->marks = grown;
    m->capacity = capacity;
    return LITRYN_OK;
}

litryn_result litryn_native_page_marks_set(litryn_native_page_marks *into, litryn_allocator a,
                                           const litryn_publishing_page_mark *marks, size_t count)
{
    if (!into || (count && !marks) || !litryn_allocator_is_valid(into->marks ? into->allocator : a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!into->marks)
    {
        into->allocator = a;
    }
    TRY(marks_reserve(into, count));
    if (count)
    {
        if (!into->marks)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        memcpy(into->marks, marks, count * sizeof(*marks));
    }
    into->count = count;
    return LITRYN_OK;
}

/* A flow occupies one ordered run, possibly empty even if the previous layout gave it marks: the
 * `made` of `marks`, by occurrence. Preserve the marks of every other flow. */
static litryn_result replace_marks(litryn_native_page_marks *into, size_t sequence,
                                   const litryn_publishing_page_mark *marks, size_t made)
{
    size_t from = 0;
    while (from < into->count && into->marks[from].sequence < sequence)
    {
        ++from;
    }
    size_t to = from;
    while (to < into->count && into->marks[to].sequence == sequence)
    {
        ++to;
    }
    if (made > to - from)
    {
        TRY(marks_reserve(into, into->count - (to - from) + made));
    }
    if (to < into->count) /* An empty list may have no storage yet. */
    {
        memmove(into->marks + from + made, into->marks + to,
                (into->count - to) * sizeof(*into->marks));
    }
    if (made)
    {
        memcpy(into->marks + from, marks, made * sizeof(*marks));
    }
    into->count = into->count - (to - from) + made;
    return LITRYN_OK;
}

/* Adds a mark of kind `kind` to `marks`, by occurrence and once for each. */
static litryn_result mark_page(litryn_vector *marks, size_t sequence, unsigned occurrence,
                               unsigned kind)
{
    const litryn_publishing_page_mark mark = {
        .sequence = (unsigned)sequence, .occurrence = occurrence, .kind = kind};
    TRY(litryn_vector_append(marks, &mark, 1));
    litryn_publishing_page_mark *all = marks->data;
    size_t at = marks->length - 1;
    while (at && all[at - 1].occurrence >= occurrence)
    {
        if (all[at - 1].occurrence == occurrence)
        {
            --marks->length;
            memmove(all + at, all + at + 1, (marks->length - at) * sizeof(*all));
            return LITRYN_OK;
        }
        all[at] = all[at - 1];
        all[--at] = mark;
    }
    return LITRYN_OK;
}

/* What breaks made of a flow's occurrences in this layout (LANGUAGE §7): the one holding the first
 * line of a paragraph whose `break-before:` breaks before a page (`page`, `left` or `right`) is
 * opened, a `first` page, which a `\\break` alone (opens_first false) does not make; one holding no
 * line just before the page a side break opened, of either kind, is the blank page that break
 * inserted. They replace the flow's marks in `into`. Only the paragraphs whose inputs say so are
 * read (INPUT_MARKS). */
static litryn_result flow_marks(const flow_pages *p, const litryn_line_compose_view *lines,
                                layout_inputs *inputs, litryn_native_page_marks *into)
{
    const litryn_u64 marked = 1u << INPUT_MARKS;
    const litryn_driver_sequence *rows = inputs ? inputs->rows.sequence : NULL;
    const size_t count = rows ? inputs->count : 0;
    litryn_vector marks;
    TRY(litryn_vector_init(&marks, into->allocator, sizeof(litryn_publishing_page_mark),
                           _Alignof(litryn_publishing_page_mark)));
    litryn_result r = LITRYN_OK;
    for (size_t i = count ? litryn_driver_sequence_find_flagged(rows, 0, marked) : 0;
         r == LITRYN_OK && i < count; i = litryn_driver_sequence_find_flagged(rows, i + 1, marked))
    {
        const litryn_lineflow_paragraph paragraph = i < lines->paragraph_count
                                                        ? litryn_line_compose_paragraph_at(lines, i)
                                                        : (litryn_lineflow_paragraph){0};
        const size_t column =
            paragraph.line_count ? column_holding(p, paragraph.first_line) : p->flow->column_count;
        const unsigned at = column_page(p, column);
        if (!at)
        {
            continue;
        }
        const litryn_paragraph_inputs *row = litryn_layout_inputs_at(inputs, i);
        if (row->break_before >= 4 && at > 1 && !page_holds(p, at - 1, column))
        {
            r = mark_page(&marks, p->sequence, at - 1, LITRYN_PUBLISHING_PAGE_BLANK);
        }
        if (r == LITRYN_OK && row->opens_first)
        {
            r = mark_page(&marks, p->sequence, at, LITRYN_PUBLISHING_PAGE_OPENED);
        }
    }
    r = r == LITRYN_OK ? replace_marks(into, p->sequence, marks.data, marks.length) : r;
    litryn_vector_destroy(&marks);
    return r;
}

/* Whether a flow's written pages and marks are the ones its graph was built at. */
static bool flow_held(const flow_placed *k, const litryn_publishing_sequence *flow)
{
    const litryn_publishing_occurrences *held = k->held;
    return (!k->after || !flow->insertion_count ||
            !memcmp(k->after + flow->first_insertion, held->after + flow->first_insertion,
                    flow->insertion_count * sizeof(unsigned))) &&
           (!k->marks || litryn_publishing_page_marks_equal(k->marks->marks, k->marks->count,
                                                            held->marks, held->mark_count));
}

litryn_result litryn_native_publication_flow_placed(void *user,
                                                    const litryn_text_layout_report *layout,
                                                    const litryn_text_layout_placed *placement,
                                                    layout_inputs *inputs, bool *go_on)
{
    const flow_placed *k = user;
    *go_on = k->held != NULL;
    const size_t t = litryn_publishing_story_at(k->graph->order, k->story).definition->sequence;
    if (t == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_sequence *flow = &k->graph->sequences[t];
    const flow_pages pages = pages_of(k->graph, t, placement->flow);
    if (k->after && flow->insertion_count)
    {
        TRY(flow_anchors(&pages, k->document, k->authored, placement->lines, layout->body_lines,
                         k->after));
    }
    if (k->marks)
    {
        TRY(flow_marks(&pages, placement->lines, inputs, k->marks));
    }
    *go_on =
        *go_on && litryn_native_publication_count_held(k->graph, t, layout) && flow_held(k, flow);
    return LITRYN_OK;
}
