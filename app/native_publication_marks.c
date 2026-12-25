/* Inserted pages, first pages and blanks in the current layout. */
#include "native_publication_internal.h"
#include <string.h>

/* Occurrence of flow `sequence` holding `frame`, zero when it is another frame. */
unsigned litryn_native_frame_occurrence(const litryn_publishing_view *graph, size_t frame,
                                        size_t sequence)
{
    const litryn_publishing_frame_view position = litryn_publishing_frame_at(graph->order, frame);
    return position.definition && position.definition->generated &&
                   position.definition->sequence == sequence
               ? position.occurrence
               : 0;
}

/* Where a line's text stands in its text's order: a collected endnote's body where its \\endnotes
 * is written, any other text at its own source start. */
static litryn_result anchor_start(const litryn_text_itemization_view *text,
                                  const litryn_authored_result *authored, size_t context,
                                  size_t *start)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_text_context_at(text, at);
        const size_t parent = c ? litryn_typography_parent(text->contexts, c, at) : at;
        if (parent != LITRYN_TYPOGRAPHY_NONE && parent >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_LIST &&
            c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            litryn_authored_construct_info construct;
            if (litryn_authored_result_construct(authored, c->owner, &construct) == LITRYN_OK &&
                construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                litryn_authored_node_info info;
                TRY(litryn_authored_result_node(authored, c->owner, &info));
                for (size_t i = 0; i < info.origin_count; ++i)
                {
                    litryn_authored_origin origin;
                    TRY(litryn_authored_result_origin(authored, c->owner, i, &origin));
                    if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
                    {
                        *start = origin.start;
                        return LITRYN_OK;
                    }
                }
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        at = parent;
    }
    return LITRYN_OK;
}

/* Where each page written inside flow `sequence`'s text stands (LANGUAGE §4 rule 3): after the
 * occurrence holding the last line set before it in source order, or the first when none is.
 * `after` has one place per written page of the graph, in source order. */
static litryn_result flow_anchors(const litryn_publishing_view *view, size_t sequence,
                                  const litryn_document_result *document,
                                  const litryn_authored_result *authored,
                                  const litryn_text_display *display, unsigned *after)
{
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &text));
    const litryn_publishing_sequence *flow = view->sequences + sequence;
    /* Visit composition lines last to first. A line qualifies for a suffix of the
     * remaining pages because their anchors are in source order. The first match
     * assigns each page permanently, even if the line origins are out of order. */
    const size_t first = flow->first_insertion;
    size_t end = first + flow->insertion_count;
    for (size_t i = d.line_count; i && end > first; --i)
    {
        const size_t paint = litryn_text_display_source_line(&d, i - 1);
        const size_t paragraph = litryn_text_display_read_paragraph(&d_read, paint);
        if (paragraph >= text.paragraph_count)
        {
            continue;
        }
        /* Where this line's text begins in source: the origin of the first authored mapping
         * reaching its logical start. A page call always ends a text fragment, so a mapping
         * lies wholly before or after the page. A generated number or marker has no source
         * position. */
        const litryn_text_paragraph record_at = litryn_text_paragraph_get(&text, paragraph);
        const litryn_text_paragraph *record = &record_at;
        const size_t from = litryn_text_display_read_logical_start(&d_read, paint);
        size_t start = SIZE_MAX;
        for (size_t m = 0; m < record->mapping_count && start == SIZE_MAX; ++m)
        {
            const litryn_text_mapping mapping =
                litryn_text_mapping_get(&text, record->first_mapping + m);
            if (mapping.owner.domain == LITRYN_FLOW_AUTHORED && !mapping.origin.source_entry &&
                (mapping.logical_start + mapping.logical_length > from ||
                 m + 1 == record->mapping_count))
            {
                start = mapping.origin.start;
                TRY(anchor_start(&text, authored, mapping.context, &start));
            }
        }
        if (start == SIZE_MAX)
        {
            continue;
        }
        const unsigned occurrence =
            d.framed ? litryn_native_frame_occurrence(
                           view, litryn_text_display_read_frame(&d_read, paint), sequence)
                     : 0;
        if (occurrence)
        {
            while (end > first && start < litryn_publishing_page_definition_at(
                                              view->order, view->insertions[end - 1])
                                              ->anchor)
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

bool litryn_native_page_marks_equal(const litryn_publishing_page_mark *a, size_t a_count,
                                    const litryn_publishing_page_mark *b, size_t b_count)
{
    if (a_count != b_count)
    {
        return false;
    }
    for (size_t i = 0; i < a_count; ++i)
    {
        if (a[i].sequence != b[i].sequence || a[i].occurrence != b[i].occurrence ||
            a[i].kind != b[i].kind)
        {
            return false;
        }
    }
    return true;
}

/* A flow occupies one ordered run, possibly empty even if the previous
 * layout gave it marks. Preserve the marks of every other flow. */
static litryn_result replace_marks(litryn_native_page_marks *into, size_t sequence,
                                   const unsigned char *flags, unsigned occurrences)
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
    size_t made = 0;
    for (size_t k = 1; k <= occurrences; ++k)
    {
        made += (flags[k] & 6u) != 0;
    }
    litryn_result r = LITRYN_OK;
    if (made > to - from)
    {
        r = marks_reserve(into, into->count - (to - from) + made);
    }
    if (r == LITRYN_OK)
    {
        if (to < into->count) /* An empty list may have no storage yet. */
        {
            memmove(into->marks + from + made, into->marks + to,
                    (into->count - to) * sizeof(*into->marks));
        }
        into->count = into->count - (to - from) + made;
        size_t at = from;
        for (size_t k = 1; k <= occurrences; ++k)
        {
            if (flags[k] & 6u)
            {
                into->marks[at++] = (litryn_publishing_page_mark){
                    .sequence = (unsigned)sequence,
                    .occurrence = (unsigned)k,
                    .kind = (flags[k] & 4u) ? LITRYN_PUBLISHING_PAGE_BLANK
                                            : LITRYN_PUBLISHING_PAGE_OPENED};
            }
        }
    }
    return r;
}

/* What breaks made of flow `sequence`'s occurrences in this layout (LANGUAGE §7): the one
 * holding the first line of a paragraph whose `break-before:` breaks before a page (`page`, `left`
 * or `right`) is opened, a `first` page, which a `\\break` alone (opens_first false) does
 * not make; one holding no line just before the page a side break opened, of either kind, is the
 * blank page that break inserted. They replace the flow's marks in `into`. */
static litryn_result flow_marks(const litryn_publishing_view *view, size_t sequence,
                                const litryn_text_display *display,
                                const litryn_text_layout_frames *inputs,
                                litryn_native_page_marks *into)
{
    if (!inputs || !inputs->input_count)
    {
        return replace_marks(into, sequence, NULL, 0);
    }
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    const unsigned occurrences = view->sequences[sequence].occurrences;
    /* Per occurrence: bit 0 a line, bit 1 opened, bit 2 blank. Per paragraph: its first line
     * seen. Sized to them (DEVELOPMENT "No artificial limits"). */
    const size_t input_count = inputs->input_count;
    if (input_count == SIZE_MAX || occurrences > SIZE_MAX - input_count - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t bytes = (size_t)occurrences + 1 + input_count;
    unsigned char *flags = NULL;
    const litryn_allocator a = into->allocator;
    TRY(litryn_allocate(a, bytes, 1, (void **)&flags));
    memset(flags, 0, bytes);
    unsigned char *seen = flags + occurrences + 1;
    for (size_t i = 0; i < d.line_count; ++i)
    {
        const size_t paint = litryn_text_display_source_line(&d, i);
        const unsigned at =
            d.framed ? litryn_native_frame_occurrence(
                           view, litryn_text_display_read_frame(&d_read, paint), sequence)
                     : 0;
        if (!at || at > occurrences)
        {
            continue;
        }
        flags[at] |= 1u;
        const size_t paragraph = litryn_text_display_read_paragraph(&d_read, paint);
        if (paragraph < input_count && !seen[paragraph])
        {
            const litryn_paragraph_inputs *row = litryn_text_layout_input(inputs, paragraph);
            const unsigned char broken = row->break_before;
            seen[paragraph] = 1;
            flags[at] |= broken >= 3 && row->opens_first ? 2u : 0u;
            /* The side break left the page before empty: that page is its blank. */
            if (broken >= 4 && at > 1)
            {
                flags[at - 1] |= 4u;
            }
        }
    }
    /* A line of another paragraph, including one painted out of order, rules out blank. */
    for (size_t k = 1; k <= occurrences; ++k)
    {
        if (flags[k] & 1u)
        {
            flags[k] &= (unsigned char)~4u;
        }
    }
    const litryn_result r = replace_marks(into, sequence, flags, occurrences);
    litryn_deallocate(a, flags, bytes, 1);
    return r;
}

/* The layout of a sizing pass, before it is released: the written pages of the story's flow
 * and what breaks made of its occurrences. */
litryn_result litryn_native_publication_anchor_layout(void *user,
                                                      const litryn_text_display *display,
                                                      const litryn_text_layout_frames *inputs)
{
    const anchoring *k = user;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(k->graph, &view));
    const size_t t = view.stories[k->story].sequence;
    if (t == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    if (k->after && view.sequences[t].insertion_count)
    {
        TRY(flow_anchors(&view, t, k->document, k->authored, display, k->after));
    }
    if (k->marks)
    {
        TRY(flow_marks(&view, t, display, inputs, k->marks));
    }
    return LITRYN_OK;
}
