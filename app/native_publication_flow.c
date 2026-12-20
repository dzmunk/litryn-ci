/* The sizing of flows: the passes that find how many pages each flow needs and where its
 * anchors fall, the page marks they make, and the flow reports. */
#include "native_publication_internal.h"
#include "preview_policy.h"
#include <stdint.h>
#include <string.h>

/* Occurrence of flow `sequence` holding `frame`, zero when it is another frame. */
static unsigned frame_occurrence(const litryn_publishing_view *graph, size_t frame, size_t sequence)
{
    if (frame >= graph->frame_count || !graph->frames[frame].generated ||
        graph->frames[frame].sequence != sequence)
    {
        return 0;
    }
    return graph->frames[frame].occurrence;
}

/* Whether the story's placed lines leave its flows' counts exact: litryn_native_publication_flow_
 * exact's test of each flow the story owns, which fails whenever this does. */
bool litryn_native_publication_counts_held(void *user, const litryn_text_layout_report *layout)
{
    const counts_check *c = user;
    for (size_t t = 0; t < c->graph->sequence_count; ++t)
    {
        const litryn_publishing_sequence *sequence = &c->graph->sequences[t];
        if (sequence->story != c->story)
        {
            continue;
        }
        const unsigned used = frame_occurrence(c->graph, layout->last_frame, t);
        const unsigned floor = sequence->minimum;
        if (layout->overset || (used > floor ? used : floor) != sequence->occurrences)
        {
            return false;
        }
    }
    return true;
}

/* Where a line's text stands in its text's order: a collected endnote's body where its \\endnotes
 * is written, any other text at its own source start. */
static litryn_result anchor_start(const litryn_text_itemization_view *text,
                                  const litryn_authored_result *authored, size_t context,
                                  size_t *start)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(text->typography, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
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
        at = c->parent;
    }
    return LITRYN_OK;
}

/* Where each page written inside flow `sequence`'s text stands (LANGUAGE §4 rule 3): after the
 * occurrence holding the last line set before it in source order, or the first when none is.
 * `after` has one place per written page of the graph, in source order. */
static litryn_result flow_anchors(const litryn_publishing *graph, size_t sequence,
                                  const litryn_document_result *document,
                                  const litryn_authored_result *authored,
                                  const litryn_text_display *display, unsigned *after)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(graph, &view));
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    litryn_text_itemization_view text;
    TRY(litryn_text_itemization_get(
        litryn_content_realization_items(litryn_document_realization(document)), &text));
    for (size_t at = 0; at < view.page_count; ++at)
    {
        if (!view.pages[at].inserted)
        {
            continue;
        }
        /* Its place among the written pages, in source order: how many begin before it. */
        size_t mine = 0;
        for (size_t other = 0; other < view.page_count; ++other)
        {
            mine += view.pages[other].inserted && view.pages[other].anchor < view.pages[at].anchor;
        }
        if (view.pages[at].inserted != sequence + 1)
        {
            continue;
        }
        unsigned placed = 1;
        for (size_t i = 0; i < d.line_count; ++i)
        {
            const size_t paint = litryn_text_display_source_line(&d, i);
            const size_t paragraph = litryn_text_display_read_paragraph(&d_read, paint);
            if (paragraph >= text.paragraph_count)
            {
                continue;
            }
            /* Where this line's text begins in source: the origin of the first authored mapping
             * reaching its logical start. A page call always ends a text fragment, so a mapping
             * lies wholly before or after the page. A generated number or marker has no source
             * position. */
            const litryn_text_paragraph *record = &text.paragraphs[paragraph];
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
                d.framed ? frame_occurrence(&view, litryn_text_display_read_frame(&d_read, paint),
                                            sequence)
                         : 0;
            if (start < view.pages[at].anchor && occurrence)
            {
                placed = occurrence;
            }
        }
        after[mine] = placed;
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
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    const unsigned occurrences = view->sequences[sequence].occurrences;
    /* Per occurrence: bit 0 a line, bit 1 opened, bit 2 blank. Per paragraph: its first line
     * seen. Sized to them (DEVELOPMENT "No artificial limits"). */
    const size_t input_count = inputs ? inputs->input_count : 0;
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
            d.framed
                ? frame_occurrence(view, litryn_text_display_read_frame(&d_read, paint), sequence)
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
                seen[paragraph] = 2;
            }
        }
    }
    for (size_t i = 0; i < d.line_count; ++i)
    {
        const size_t paint = litryn_text_display_source_line(&d, i);
        const size_t paragraph = litryn_text_display_read_paragraph(&d_read, paint);
        if (paragraph >= input_count || seen[paragraph] != 2)
        {
            continue;
        }
        seen[paragraph] = 1;
        const unsigned at =
            frame_occurrence(view, litryn_text_display_read_frame(&d_read, paint), sequence);
        if (!(flags[at - 1] & 1u))
        {
            flags[at - 1] |= 4u;
        }
    }
    /* The flow's marks are one run in the ordered list: replace it. */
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
    for (unsigned k = 1; k <= occurrences; ++k)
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
        for (unsigned k = 1; k <= occurrences; ++k)
        {
            if (flags[k] & 6u)
            {
                into->marks[at++] = (litryn_publishing_page_mark){
                    .sequence = (unsigned)sequence,
                    .occurrence = k,
                    .kind = (flags[k] & 4u) ? LITRYN_PUBLISHING_PAGE_BLANK
                                            : LITRYN_PUBLISHING_PAGE_OPENED};
            }
        }
    }
    litryn_deallocate(a, flags, bytes, 1);
    return r;
}

/* The layout of a sizing pass, before it is released: the written pages of the flows its story
 * continues, and what breaks made of their occurrences. */
litryn_result litryn_native_publication_anchor_layout(void *user,
                                                      const litryn_text_display *display,
                                                      const litryn_text_layout_frames *inputs)
{
    const anchoring *k = user;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(k->graph, &view));
    for (size_t t = 0; t < view.sequence_count; ++t)
    {
        if (view.sequences[t].story != k->story)
        {
            continue;
        }
        if (k->after)
        {
            TRY(flow_anchors(k->graph, t, k->document, k->authored, display, k->after));
        }
        if (k->marks)
        {
            TRY(flow_marks(&view, t, display, inputs, k->marks));
        }
    }
    return LITRYN_OK;
}

static litryn_result capacity_pass(litryn_allocator a, const litryn_native_publication_request *q,
                                   const litryn_publishing *graph, size_t story,
                                   litryn_text_layout_report *out, litryn_native_flow_report *flow)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(graph, &view));
    litryn_document_request request = q->document;
    request.document.publishing = graph;
    request.document.story = story;
    /* The story's last kept paragraphs, so that a paragraph is the same chunk here as in the
     * story's evaluation (its shaping is then kept across passes and edits). Nothing is recorded
     * for a later evaluation: the store keeps the story evaluation's chunks. */
    const litryn_story_store *store = q->stories;
    const litryn_native_presentation *previous = NULL;
    if (store && q->pages != LITRYN_PUBLICATION_REUSE_OFF && story < view.story_count)
    {
        const story_entry *entries = store->entries.data;
        const litryn_story_result *last = NULL;
        for (size_t k = 0; k < store->entries.length && !last; ++k)
        {
            if (entries[k].result && !entries[k].assumed &&
                !strcmp(entries[k].result->id, view.stories[story].id))
            {
                last = entries[k].result;
            }
        }
        if (last && last->lineage == q->authored_lineage && last->chunks)
        {
            /* Only to take from: locating Texts to record chunks for later is the story's
             * evaluation's work. */
            previous = &last->native;
            request.text =
                (litryn_text_reuse){.previous = last->chunks,
                                    .locate = litryn_native_publication_locate_text,
                                    .locate_user = (void *)(uintptr_t)request.document.authored,
                                    .chunks = store->allocator};
            litryn_native_publication_take_change(&request, q, last);
        }
    }
    litryn_document_report document = {0};
    litryn_result r = litryn_document_evaluate(a, &request, &document);
    if (r == LITRYN_OK && document.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        r = litryn_native_document_refusal(&document);
        flow->evaluation_refused = true;
        litryn_document_report_release(&flow->document);
        flow->document = document; /* Its text the flow report's now. */
        flow->document.result = NULL;
        document.text = (litryn_held_text){0};
    }
    if (r == LITRYN_OK && q->pages == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = litryn_native_publication_verify_kept(a, &request, &document);
    }
    litryn_native_presentation child = {0};
    litryn_native_report native = {0};
    if (r == LITRYN_OK)
    {
        const litryn_native_capture_limits capture = q->capture;
        anchoring anchors = {.graph = graph,
                             .story = story,
                             .document = document.result,
                             .authored = request.document.authored,
                             .after = flow->after_count ? flow->after : NULL,
                             .marks = &flow->marks};
        const litryn_live_native_policy policy = {
            .fonts = q->fonts,
            .shaping = q->shaping,
            .hyphenation = q->hyphenation,
            .publishing = graph,
            .story = story,
            .direct_story = true,
            .reuse = q->reuse && story < q->reuse_count ? q->reuse[story] : NULL,
            .layout_only = true,
            .previous = previous,
            .records_allocator = previous ? store->allocator : (litryn_allocator){0},
            .verify_pages = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
            .paragraph_edits_full = q->paragraph_edits_full,
            .capture_limits = &capture,
            .reference_search = q->reference_search,
            .work = q->work,
            .ids = q->ids,
            .on_layout = litryn_native_publication_anchor_layout,
            .on_layout_user = &anchors};
        r = litryn_native_presentation_capture(a, document.result, request.document.source,
                                               q->syntax, request.document.authored, q->publication,
                                               &policy, q->projection, &child, &native);
        if (native.layout.unavailable_policy)
        {
            flow->unavailable_policy = true;
            flow->policy_origin = document.composition.origins[LITRYN_COMPOSITION_HYPHENATION];
        }
        if (r != LITRYN_OK)
        {
            flow->layout_refused = true;
            flow->layout = native;
        }
    }
    if (r == LITRYN_OK)
    {
        *out = child.layout;
    }
    litryn_native_presentation_destroy(&child);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    return r;
}

/* Each flow's occurrence count (litryn_native_publication_flow), into report->counts, from the
 * counts it holds: each continuing story laid out into its flow's capacity, doubled while it fills
 * it and is still overset. counts is a working copy of the counts and the places of the written
 * pages after them. */
static litryn_result size_flows(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, unsigned *counts, size_t written)
{
    const litryn_content_document_context *context = &q->document.document;
    unsigned *placed_after = counts ? counts + base->sequence_count : NULL;
    litryn_result r = LITRYN_OK;
    for (size_t t = 0; r == LITRYN_OK && report->counts && counts && t < base->sequence_count; ++t)
    {
        const size_t story = base->sequences[t].story;
        const unsigned floor = report->counts[t];
        /* Sizing places the pages written in text where the last pass found them, so that the
         * sides of the pages after them are those the final graph gives. */
        litryn_publishing_occurrences resolved = {.counts = report->counts,
                                                  .count = report->count,
                                                  .omit_furniture = true,
                                                  .after = report->after,
                                                  .after_count = report->after_count,
                                                  .marks = report->marks.marks,
                                                  .mark_count = report->marks.count,
                                                  .grown = report->grown,
                                                  .grown_count = report->grown_count,
                                                  .places = report->places,
                                                  .place_count = report->place_count,
                                                  .anchor_wraps = base->anchor_wraps,
                                                  .anchor_wrap_count = base->anchor_wrap_count};
        litryn_publishing_report sizing = {0};
        /* The capacity is known from the counts while the pages stay far from the page numbers'
         * end: a graph has at most two pages for each page it declares (the page, and the blank
         * before a spread's first) and one for each occurrence, so the graph at these counts has
         * at most `bound` pages. Only nearer the end is it built to count them. */
        size_t bound = base->page_count <= SIZE_MAX / 2 ? 2 * base->page_count : SIZE_MAX;
        for (size_t k = 0; k < base->sequence_count; ++k)
        {
            bound = bound <= SIZE_MAX - report->counts[k] ? bound + report->counts[k] : SIZE_MAX;
        }
        unsigned capacity = litryn_publishing_flow_capacity(floor, bound);
        if (capacity != litryn_publishing_flow_capacity(floor, 0))
        {
            r = litryn_preview_graph_composing(a, context->source, context->source_id,
                                               context->authored, &resolved, base->libraries,
                                               !q->document.untrusted, context->pictures, &sizing);
            ++report->graphs;
            if (r == LITRYN_OK && sizing.outcome == LITRYN_PUBLISHING_READY)
            {
                litryn_publishing_view view;
                r = litryn_publishing_get(sizing.result, &view);
                capacity = litryn_publishing_sequence_capacity(&view, t);
            }
            else if (r == LITRYN_OK)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_report_destroy(&sizing);
            sizing = (litryn_publishing_report){0};
        }
        memcpy(counts, report->counts, base->sequence_count * sizeof(unsigned));
        /* Lay the flow out into its capacity; while it fills it and is still overset, double the
         * capacity and lay it out again (DEVELOPMENT "No artificial limits"). Plans from the pass
         * before are reused. A pass that places no more lines than the one before, its pages
         * notwithstanding, made no progress (a keep group that fits no fresh column top, a row
         * taller than a column): more pages would not either, and the text is overset where it
         * stopped, its pages those its placed text uses (the problem standing in, LANGUAGE
         * "Problems and their stand-ins"). */
        size_t placed_before = SIZE_MAX;
        /* Passes made again because the written pages moved, which moves the sides of the pages
         * after them (LANGUAGE §7): each settles a page's place at least, so this bounds them.
         */
        size_t settling = 0;
        for (bool grow = true; r == LITRYN_OK && grow;)
        {
            grow = false;
            counts[t] = capacity;
            resolved.counts = counts;
            resolved.marks = report->marks.marks;
            resolved.mark_count = report->marks.count;
            if (written)
            {
                memcpy(placed_after, report->after, written * sizeof(unsigned));
            }
            r = litryn_preview_graph_composing(a, context->source, context->source_id,
                                               context->authored, &resolved, base->libraries,
                                               !q->document.untrusted, context->pictures, &sizing);
            ++report->graphs;
            if (r == LITRYN_OK && sizing.outcome != LITRYN_PUBLISHING_READY)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_text_layout_report layout = {0};
            if (r == LITRYN_OK)
            {
                r = capacity_pass(a, q, sizing.result, story, &layout, report);
            }
            if (r == LITRYN_OK)
            {
                litryn_publishing_view view;
                r = litryn_publishing_get(sizing.result, &view);
                const unsigned used =
                    r == LITRYN_OK ? frame_occurrence(&view, layout.last_frame, t) : 0;
                ++report->passes;
                litryn_native_publication_search_work_take(&report->search, &layout);
                const unsigned most = (unsigned)(LITRYN_PUBLISHING_PAGE_NUMBERS - view.page_count +
                                                 view.sequences[t].occurrences);
                /* Only an overset pass can be stuck: a pass that settles the written pages' places
                 * places as many lines as the one before because its text all fits. */
                const bool stuck = layout.overset && layout.placed_lines == placed_before;
                placed_before = layout.placed_lines;
                if (r == LITRYN_OK && layout.overset && used >= capacity && capacity < most &&
                    !stuck)
                {
                    /* At least double; more when the lines composed say how many pages the
                     * placed ones took, with an eighth to spare. */
                    size_t next = (size_t)capacity * 2;
                    if (layout.placed_lines && layout.selected_lines > layout.placed_lines &&
                        layout.selected_lines / layout.placed_lines < most)
                    {
                        const litryn_u64 estimate =
                            (litryn_u64)capacity * layout.selected_lines / layout.placed_lines;
                        const litryn_u64 spared = estimate + estimate / 8 + 1;
                        if (spared > next)
                        {
                            next = spared > most ? most : (size_t)spared;
                        }
                    }
                    capacity = next > most ? most : (unsigned)next;
                    grow = true;
                }
                else if (r == LITRYN_OK && written && settling <= written && view.page_count &&
                         view.pages[0].side != LITRYN_PUBLISHING_SIDE_NONE &&
                         memcmp(placed_after, report->after, written * sizeof(unsigned)))
                {
                    /* With a binding the pages after a written page take their sides from where
                     * it stands: compose again with it there. */
                    ++settling;
                    grow = true;
                }
                else
                {
                    /* Stuck, what fits no column was carried on to the last column: the pages
                     * are those the text before it uses. */
                    const unsigned kept =
                        stuck ? frame_occurrence(&view, layout.before_carried_frame, t) : used;
                    report->counts[t] = kept > floor ? kept : floor;
                    if (layout.overset && report->outcome == LITRYN_NATIVE_FLOW_READY)
                    {
                        report->outcome = used < capacity || stuck ? LITRYN_NATIVE_FLOW_UNPLACEABLE
                                                                   : LITRYN_NATIVE_FLOW_LIMIT;
                        report->failed = t;
                    }
                }
            }
            litryn_publishing_report_destroy(&sizing);
            sizing = (litryn_publishing_report){0};
        }
    }
    return r;
}

/* Whether the measured text areas differ from those a report holds. */
static bool grown_differ(const litryn_native_flow_report *report, const int64_t *measured)
{
    return report->grown_count &&
           memcmp(report->grown, measured, report->grown_count * sizeof(*measured)) != 0;
}

/* Each auto-size frame's text area (`grow`), into
 * measured[ordinal]: its story laid out on a graph at the report's counts and the areas measured
 * so far, the frame's own a provisional one its text cannot fill (no wrap reaches it), doubled
 * while its text fills it and is still overset up to LITRYN_PUBLISHING_GROW_MOST; then what its
 * text takes. Stories with no line in it take zero. */
static litryn_result size_grown(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, int64_t *measured)
{
    const litryn_content_document_context *context = &q->document.document;
    memcpy(measured, report->grown, report->grown_count * sizeof(*measured));
    litryn_result r = LITRYN_OK;
    for (size_t f = 0; r == LITRYN_OK && f < base->source_frame_count; ++f)
    {
        const litryn_publishing_frame *frame = &base->frames[f];
        if (!frame->grow || frame->grown >= report->grown_count)
        {
            continue;
        }
        const size_t k = frame->grown;
        int64_t provisional = LITRYN_PUBLISHING_GROW_PROVISIONAL;
        size_t placed_before = SIZE_MAX;
        for (bool again = true; r == LITRYN_OK && again;)
        {
            again = false;
            measured[k] = -provisional;
            const litryn_publishing_occurrences at = {.counts = report->counts,
                                                      .count = report->count,
                                                      .omit_furniture = true,
                                                      .after = report->after,
                                                      .after_count = report->after_count,
                                                      .marks = report->marks.marks,
                                                      .mark_count = report->marks.count,
                                                      .grown = measured,
                                                      .grown_count = report->grown_count,
                                                      .places = report->places,
                                                      .place_count = report->place_count,
                                                      .anchor_wraps = base->anchor_wraps,
                                                      .anchor_wrap_count = base->anchor_wrap_count};
            litryn_publishing_report sizing = {0};
            r = litryn_publishing_build_libraries(a, context->source, context->source_id,
                                                  context->authored, &at, base->libraries, &sizing);
            if (r == LITRYN_OK && sizing.outcome != LITRYN_PUBLISHING_READY)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_text_layout_report layout = {0};
            if (r == LITRYN_OK)
            {
                r = capacity_pass(a, q, sizing.result, frame->story, &layout, report);
            }
            litryn_publishing_report_destroy(&sizing);
            if (r != LITRYN_OK)
            {
                break;
            }
            ++report->passes;
            litryn_native_publication_search_work_take(&report->search, &layout);
            const bool stuck = layout.placed_lines == placed_before;
            placed_before = layout.placed_lines;
            if (layout.overset && !stuck && provisional < LITRYN_PUBLISHING_GROW_MOST)
            {
                provisional *= 2;
                again = true;
                continue;
            }
            /* Overset where no taller area helps: the final composition reports it. */
            measured[k] = layout.grown > 0 ? layout.grown : 0;
        }
    }
    return r;
}

litryn_result litryn_native_publication_flow(litryn_allocator a,
                                             const litryn_native_publication_request *q,
                                             litryn_native_flow_report *out)
{
    if (!litryn_allocator_is_valid(a) || !q || !out || !q->document.document.publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_view base;
    TRY(litryn_publishing_get(q->document.document.publishing, &base));
    /* Per-flow counts sized to the flows (DEVELOPMENT "No artificial limits"): the report's, and a
     * working copy. */
    litryn_native_flow_report report = {.failed = SIZE_MAX};
    size_t written = 0;
    for (size_t at = 0; at < base.page_count; ++at)
    {
        written += base.pages[at].inserted != 0;
    }
    TRY(litryn_native_flow_report_counts(&report, a, NULL, base.sequence_count, written));
    /* No counts, no flows: each loop over the flows runs only while its counts exist. */
    for (size_t t = 0; report.counts && t < base.sequence_count; ++t)
    {
        report.counts[t] = base.sequences[t].occurrences;
    }
    /* A working copy of the counts, then where the last pass found the written pages before it
     * placed them again; and of the auto-size frames' areas. */
    unsigned *counts = NULL;
    int64_t *measured = NULL;
    const size_t working = base.sequence_count + written;
    litryn_result r = LITRYN_OK;
    if (base.sequence_count)
    {
        r = litryn_allocate(a, working * sizeof(unsigned), _Alignof(unsigned), (void **)&counts);
    }
    if (r == LITRYN_OK && base.grown_count)
    {
        r = litryn_native_flow_report_grown(&report, NULL, base.grown_count);
        r = r == LITRYN_OK ? litryn_allocate(a, base.grown_count * sizeof(int64_t),
                                             _Alignof(int64_t), (void **)&measured)
                           : r;
    }
    if (r != LITRYN_OK)
    {
        if (counts)
        {
            litryn_deallocate(a, counts, working * sizeof(unsigned), _Alignof(unsigned));
        }
        litryn_native_flow_report_release(&report);
        return r;
    }
    /* Auto-size frames first, at the minimum counts: a flow's text may meet their boxes. Their
     * text may read page numbers the flows set, so with flows they are measured again at the
     * sized counts, and the flows sized once more from the minimum counts when an area moved;
     * an area that moves again then is the production check's refusal. */
    if (measured)
    {
        r = size_grown(a, q, &base, &report, measured);
        if (r == LITRYN_OK)
        {
            memcpy(report.grown, measured, base.grown_count * sizeof(int64_t));
        }
    }
    if (r == LITRYN_OK && base.sequence_count)
    {
        r = size_flows(a, q, &base, &report, counts, written);
    }
    if (r == LITRYN_OK && measured && base.sequence_count)
    {
        r = size_grown(a, q, &base, &report, measured);
        if (r == LITRYN_OK && grown_differ(&report, measured))
        {
            memcpy(report.grown, measured, base.grown_count * sizeof(int64_t));
            for (size_t t = 0; report.counts && t < base.sequence_count; ++t)
            {
                report.counts[t] = base.sequences[t].occurrences;
            }
            r = size_flows(a, q, &base, &report, counts, written);
        }
    }
    if (counts)
    {
        litryn_deallocate(a, counts, working * sizeof(unsigned), _Alignof(unsigned));
    }
    if (measured)
    {
        litryn_deallocate(a, measured, base.grown_count * sizeof(int64_t), _Alignof(int64_t));
    }
    if (r == LITRYN_OK || report.unavailable_policy || report.evaluation_refused)
    {
        *out = report; /* The caller now owns its counts. */
        return r;
    }
    if (report.layout_refused)
    {
        out->layout_refused = true;
        out->layout = report.layout;
    }
    litryn_native_flow_report_release(&report);
    return r;
}

litryn_result litryn_native_flow_report_places(litryn_native_flow_report *report,
                                               litryn_allocator a,
                                               const litryn_publishing_text_place *places,
                                               size_t count)
{
    if (!report || !litryn_allocator_is_valid(a) || (count && !places) ||
        count > SIZE_MAX / sizeof(*places))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_text_place *copy = NULL;
    if (count)
    {
        TRY(litryn_allocate(a, count * sizeof(*copy), _Alignof(litryn_publishing_text_place),
                            (void **)&copy));
        memcpy(copy, places, count * sizeof(*copy));
    }
    if (report->places)
    {
        litryn_deallocate(report->places_allocator, report->places,
                          report->place_count * sizeof(*report->places),
                          _Alignof(litryn_publishing_text_place));
    }
    report->places = copy;
    report->place_count = count;
    report->places_allocator = a;
    return LITRYN_OK;
}

litryn_result litryn_native_flow_report_anchor_wraps(litryn_native_flow_report *report,
                                                     litryn_allocator a,
                                                     const litryn_publishing_anchor_wrap *items,
                                                     size_t count)
{
    if (!report || !litryn_allocator_is_valid(a) || (count && !items) ||
        count > SIZE_MAX / sizeof(*items) ||
        (report->places && report->places_allocator.allocate != a.allocate))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_anchor_wrap *copy = NULL;
    if (count)
    {
        TRY(litryn_allocate(a, count * sizeof(*copy), _Alignof(litryn_publishing_anchor_wrap),
                            (void **)&copy));
        memcpy(copy, items, count * sizeof(*copy));
    }
    if (report->anchor_wraps)
    {
        litryn_deallocate(report->places_allocator, report->anchor_wraps,
                          report->anchor_wrap_count * sizeof(*report->anchor_wraps),
                          _Alignof(litryn_publishing_anchor_wrap));
    }
    report->anchor_wraps = copy;
    report->anchor_wrap_count = count;
    report->places_allocator = a;
    return LITRYN_OK;
}

void litryn_native_publication_report_release(litryn_native_publication_report *report)
{
    if (report)
    {
        litryn_document_report_release(&report->document);
    }
}

void litryn_native_flow_report_release(litryn_native_flow_report *report)
{
    if (report)
    {
        litryn_native_page_marks_release(&report->marks);
        litryn_document_report_release(&report->document);
    }
    if (report && report->anchor_wraps)
    {
        litryn_deallocate(report->places_allocator, report->anchor_wraps,
                          report->anchor_wrap_count * sizeof(*report->anchor_wraps),
                          _Alignof(litryn_publishing_anchor_wrap));
        report->anchor_wraps = NULL;
        report->anchor_wrap_count = 0;
    }
    if (report && report->places)
    {
        litryn_deallocate(report->places_allocator, report->places,
                          report->place_count * sizeof(*report->places),
                          _Alignof(litryn_publishing_text_place));
        report->places = NULL;
        report->place_count = 0;
    }
    if (report && report->grown)
    {
        litryn_deallocate(report->counts_allocator, report->grown,
                          report->grown_count * sizeof(int64_t), _Alignof(int64_t));
        report->grown = NULL;
        report->grown_count = 0;
    }
    if (report && report->counts)
    {
        litryn_deallocate(report->counts_allocator, report->counts,
                          (report->count + report->after_count) * sizeof(unsigned),
                          _Alignof(unsigned));
        report->counts = NULL;
        report->after = NULL;
    }
}

litryn_result litryn_native_flow_report_counts(litryn_native_flow_report *report,
                                               litryn_allocator a, const unsigned *counts,
                                               size_t count, size_t after_count)
{
    if (!report || !litryn_allocator_is_valid(a) || after_count > SIZE_MAX - count ||
        count + after_count > SIZE_MAX / sizeof(unsigned))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    report->counts = NULL;
    report->after = NULL;
    report->grown = NULL;
    report->grown_count = 0;
    report->count = count;
    report->after_count = after_count;
    report->counts_allocator = a;
    report->marks = (litryn_native_page_marks){.allocator = a};
    if (!count && !after_count)
    {
        return LITRYN_OK;
    }
    const size_t all = count + after_count;
    TRY(litryn_allocate(a, all * sizeof(unsigned), _Alignof(unsigned), (void **)&report->counts));
    memset(report->counts, 0, all * sizeof(unsigned));
    if (counts)
    {
        memcpy(report->counts, counts, count * sizeof(unsigned));
    }
    report->after = report->counts + count;
    return LITRYN_OK;
}

litryn_result litryn_native_flow_report_grown(litryn_native_flow_report *report,
                                              const int64_t *grown, size_t count)
{
    if (!report || report->grown || !litryn_allocator_is_valid(report->counts_allocator) ||
        count > SIZE_MAX / sizeof(int64_t))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(report->counts_allocator, count * sizeof(int64_t), _Alignof(int64_t),
                        (void **)&report->grown));
    for (size_t k = 0; k < count; ++k)
    {
        report->grown[k] = grown ? grown[k] : -LITRYN_PUBLISHING_GROW_PROVISIONAL;
    }
    report->grown_count = count;
    return LITRYN_OK;
}

/* Whether each auto-size frame's story took the text area the graph was built with: its
 * measured area (litryn_text_layout_report.grown) the one sized, one unit at least. */
static bool grown_held(const litryn_native_publication *p, const litryn_publishing_view *graph,
                       const int64_t *grown, size_t count, bool exact)
{
    if (graph->grown_count != count || (count && !grown))
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t f = 0; f < graph->source_frame_count; ++f)
    {
        const litryn_publishing_frame *frame = &graph->frames[f];
        if (!frame->grow)
        {
            continue;
        }
        if (frame->grown >= count || frame->story >= p->children.length ||
            !children[frame->story].current)
        {
            return false;
        }
        const litryn_text_layout_report *layout = &children[frame->story].current->layout;
        const int64_t taken = layout->grown > 1 ? layout->grown : 1;
        const int64_t sized = grown[frame->grown] > 1 ? grown[frame->grown] : 1;
        if (!frame->grow_measured || taken != sized || (exact && layout->overset))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_native_publication_flow_check(const litryn_native_publication *p,
                                                   const litryn_publishing_view *graph,
                                                   const litryn_native_flow_report *flow)
{
    if (!p || !graph || !flow || flow->count != graph->sequence_count ||
        p->children.length != graph->story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        const litryn_publishing_sequence *sequence = &graph->sequences[t];
        if (sequence->occurrences != flow->counts[t])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The final composition must use exactly the sized occurrences. */
        const unsigned used =
            frame_occurrence(graph, children[sequence->story].current->layout.last_frame, t);
        const unsigned floor = sequence->minimum;
        if ((used > floor ? used : floor) != sequence->occurrences)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return grown_held(p, graph, flow->grown, flow->grown_count, false)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

bool litryn_native_publication_flow_exact(const litryn_native_publication *p,
                                          const litryn_publishing_view *graph,
                                          const litryn_native_flow_report *flow)
{
    if (litryn_native_publication_flow_check(p, graph, flow) != LITRYN_OK)
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (children[graph->sequences[t].story].current->layout.overset)
        {
            return false;
        }
    }
    return grown_held(p, graph, flow->grown, flow->grown_count, true);
}

/* Counts for flow `t` from its story's layout (litryn_native_publication_flow_estimate). */
static bool sequence_estimate(const litryn_publishing_view *graph, size_t t,
                              const litryn_text_layout_report *layout, unsigned *count)
{
    const litryn_publishing_sequence *sequence = &graph->sequences[t];
    const unsigned used = frame_occurrence(graph, layout->last_frame, t);
    const unsigned floor = sequence->minimum;
    if (!layout->overset)
    {
        *count = used > floor ? used : floor;
        return true;
    }
    if (used < sequence->occurrences || !used || !layout->placed_lines ||
        layout->selected_lines <= layout->placed_lines)
    {
        return false;
    }
    const litryn_u64 rest = layout->selected_lines - layout->placed_lines;
    if (rest > (UINT64_MAX - layout->placed_lines) / used)
    {
        return false;
    }
    const litryn_u64 more = (rest * used + layout->placed_lines - 1) / layout->placed_lines;
    const litryn_u64 most =
        (litryn_u64)LITRYN_PUBLISHING_PAGE_NUMBERS - graph->page_count + sequence->occurrences;
    if (more > most - used)
    {
        return false;
    }
    *count = (unsigned)(used + more);
    return true;
}

bool litryn_native_publication_flow_estimate(const litryn_native_publication *p,
                                             const litryn_publishing_view *graph, unsigned *counts)
{
    if (!p || !graph || !counts || p->children.length != graph->story_count)
    {
        return false;
    }
    const publication_child *children = p->children.data;
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (!sequence_estimate(graph, t, &children[graph->sequences[t].story].current->layout,
                               &counts[t]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_native_publication_flow_estimate_stopped(const litryn_publishing_view *graph,
                                                     size_t story,
                                                     const litryn_text_layout_report *layout,
                                                     unsigned *counts)
{
    if (!graph || !layout || !counts || !layout->placement_stopped || story >= graph->story_count)
    {
        return false;
    }
    for (size_t t = 0; t < graph->sequence_count; ++t)
    {
        if (graph->sequences[t].story != story)
        {
            counts[t] = graph->sequences[t].occurrences;
        }
        else if (!sequence_estimate(graph, t, layout, &counts[t]))
        {
            return false;
        }
    }
    return true;
}

void litryn_native_publication_stops(const litryn_native_publication *p, size_t *lowest,
                                     size_t *highest)
{
    *lowest = SIZE_MAX;
    *highest = p->stop;
    const publication_child *c = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_text_display_view v;
        if (c[i].current && c[i].current->frame &&
            litryn_text_display_get(litryn_render_frame_display(c[i].current->frame), &v) ==
                LITRYN_OK &&
            v.exact_pages < v.page_count)
        {
            *lowest = v.exact_pages < *lowest ? v.exact_pages : *lowest;
        }
    }
}
