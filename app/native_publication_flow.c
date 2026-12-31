/* The sizing passes that find how many pages each flow needs, and the flow reports. */
#include "native_publication_internal.h"
#include "preview_policy.h"
#include <stdint.h>
#include <string.h>

litryn_result litryn_native_flow_graph(litryn_allocator a, const litryn_document_request *document,
                                       const litryn_publishing_occurrences *counts,
                                       const litryn_library_bank *libraries,
                                       litryn_publication_reuse reuse, litryn_stage_work *work,
                                       litryn_publishing_report *out)
{
    const litryn_content_document_context *c = &document->document;
    const litryn_publishing_derivation from = {
        .last = reuse == LITRYN_PUBLICATION_REUSE_OFF ? NULL : c->publishing,
        .verify = reuse == LITRYN_PUBLICATION_REUSE_VERIFY};
    const litryn_result r = litryn_preview_graph_composing(a, c->source, c->source_id, c->authored,
                                                           counts, libraries, !document->untrusted,
                                                           c->lua_values, c->pictures, &from, out);
    if (work)
    {
        litryn_publishing_work_add(work, out);
    }
    return r;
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
    if (story >= view.single_story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The story's last kept paragraphs, so that a paragraph is the same chunk here as in the
     * story's evaluation (its shaping is then kept across passes and edits). Nothing is recorded
     * for a later evaluation: the store keeps the story evaluation's chunks. */
    litryn_story_store *store = q->reference_search ? NULL : q->stories;
    const char *id = view.stories[story].id;
    const litryn_native_presentation *previous = NULL;
    litryn_authored_changes changes;
    litryn_result r = litryn_authored_changes_init(&changes, a);
    if (store && store->taken && q->pages != LITRYN_PUBLICATION_REUSE_OFF)
    {
        const litryn_story_entry *kept = litryn_story_state_find(store->taken, id, story);
        const litryn_story_result *last = kept ? kept->result : NULL;
        if (r == LITRYN_OK && last && last->lineage == q->authored_lineage && last->chunks)
        {
            /* Only to take from: locating Texts to record chunks for later is the story's
             * evaluation's work. */
            previous = &last->native;
            request.text =
                (litryn_text_reuse){.previous = last->chunks,
                                    .locate = litryn_native_publication_locate_text,
                                    .locate_user = (void *)(uintptr_t)request.document.authored,
                                    .chunks = store->allocator};
            litryn_story_key key = {0};
            r = litryn_native_publication_settings_key(q, &view, story, a, &key);
            const litryn_story_last from = {kept->result, store->taken->revision, store->settled,
                                            &store->restyled};
            r = r == LITRYN_OK ? litryn_native_publication_take_change(&request, q, &view, story,
                                                                       &key, &from, &changes)
                               : r;
            litryn_story_key_destroy(&key);
        }
    }
    litryn_document_report document = {0};
    r = r == LITRYN_OK ? litryn_document_evaluate(a, &request, &document) : r;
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
    litryn_authored_changes_destroy(&changes);
    litryn_native_presentation child = {0};
    litryn_native_report native = {0};
    litryn_paragraph_reuse *plans = NULL;
    if (r == LITRYN_OK && store)
    {
        r = litryn_story_store_plans(store, id, story, q->fonts, &plans);
    }
    litryn_text_stand stand = {0};
    r = r == LITRYN_OK ? litryn_text_stand_make(a, graph, story, &stand) : r;
    if (r == LITRYN_OK)
    {
        const litryn_native_capture_limits capture = q->capture;
        /* Where the lines stand is all a sizing pass wants of its layout, which stops there. */
        flow_placed placed = {.graph = &view,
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
            .stand = &stand,
            .direct_story = true,
            .reuse = plans,
            .previous = previous,
            .records_allocator = previous ? store->allocator : (litryn_allocator){0},
            .verify_pages = q->pages == LITRYN_PUBLICATION_REUSE_VERIFY,
            .paragraph_edits_full = q->paragraph_edits_full,
            .capture_limits = &capture,
            .reference_search = q->reference_search,
            .work = q->work,
            .ids = q->ids,
            .placed = litryn_native_publication_flow_placed,
            .placed_user = &placed};
        r = litryn_native_presentation_capture(a, document.result, request.document.source,
                                               q->syntax, request.document.authored, q->publication,
                                               &policy, q->projection, &child, &native);
        r = native.layout.placement_stopped ? LITRYN_OK : r;
        /* What it searched is at hand for the layout that follows, of the publication or of a
         * sizing at more pages. */
        const litryn_result lent = litryn_story_store_lend(store, id, story, plans);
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
        r = r == LITRYN_OK ? lent : r;
    }
    if (r == LITRYN_OK)
    {
        *out = native.layout;
    }
    litryn_text_stand_destroy(a, &stand);
    litryn_native_presentation_destroy(&child);
    litryn_document_destroy(document.result);
    litryn_document_report_release(&document);
    return r;
}

/* Whether more pages may hold more of a text that `pages` leave overset: on every page stands a
 * line of it or of its footnotes, or it goes past the page for one with more room or of the side a
 * break asks for, never past three for one line. */
static bool goes_on(const litryn_text_layout_report *layout, unsigned pages)
{
    return layout->overset && pages / 4 <= layout->selected_lines;
}

/* Each flow's occurrence count (litryn_native_publication_flow), into report->counts, from the
 * counts it holds: each continuing story laid out into its flow's capacity, doubled while it is
 * overset. counts is a working copy of the counts and the places of the
 * written pages after them. */
static litryn_result size_flows(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, unsigned *counts, size_t written)
{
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
            r = litryn_native_flow_graph(a, &q->document, &resolved, base->libraries,
                                         q->paragraph_edits_full ? LITRYN_PUBLICATION_REUSE_OFF
                                                                 : q->pages,
                                         q->work, &sizing);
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
        /* Lay the flow out into its capacity; while it is overset, double the capacity and lay it
         * out again (DEVELOPMENT "No artificial limits"). Plans from the pass before are reused. */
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
            r = litryn_native_flow_graph(a, &q->document, &resolved, base->libraries,
                                         q->paragraph_edits_full ? LITRYN_PUBLICATION_REUSE_OFF
                                                                 : q->pages,
                                         q->work, &sizing);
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
                const unsigned used = r == LITRYN_OK
                                          ? litryn_native_frame_occurrence(
                                                &view, (litryn_text_frame){layout.last_frame}, t)
                                          : 0;
                ++report->passes;
                litryn_native_publication_search_work_take(&report->search, &layout);
                const unsigned most = (unsigned)(LITRYN_PUBLISHING_PAGE_NUMBERS - view.page_count +
                                                 view.sequences[t].occurrences);
                bool open = false;
                if (r == LITRYN_OK)
                {
                    open = litryn_native_publication_count_open(&view, t, &layout);
                }
                if (r == LITRYN_OK && capacity < most && (open || goes_on(&layout, capacity)))
                {
                    capacity =
                        litryn_native_publication_flow_capacity(&layout, used, capacity, most);
                    grow = true;
                }
                else if (r == LITRYN_OK && written && settling <= written && view.page_count &&
                         litryn_publishing_page_definition_at(view.order, 0)->side !=
                             LITRYN_PUBLISHING_SIDE_NONE &&
                         memcmp(placed_after, report->after, written * sizeof(unsigned)))
                {
                    /* With a binding the pages after a written page take their sides from where
                     * it stands: compose again with it there. */
                    ++settling;
                    grow = true;
                }
                else
                {
                    report->counts[t] = used > floor ? used : floor;
                    if (layout.overset && report->outcome == LITRYN_NATIVE_FLOW_READY)
                    {
                        report->outcome = LITRYN_NATIVE_FLOW_LIMIT;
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
 * so far, the frame's own a provisional one its text cannot fill (no wrap reaches it), doubled up
 * to LITRYN_PUBLISHING_GROW_MOST while its text is overset and takes more of it than of the one
 * before, which a break to a frame that is not there does not; then what its text takes. Stories
 * with no line in it take zero. */
static litryn_result size_grown(litryn_allocator a, const litryn_native_publication_request *q,
                                const litryn_publishing_view *base,
                                litryn_native_flow_report *report, int64_t *measured)
{
    memcpy(measured, report->grown, report->grown_count * sizeof(*measured));
    litryn_result r = LITRYN_OK;
    for (size_t f = 0; r == LITRYN_OK && f < base->source_frame_count; ++f)
    {
        const litryn_publishing_frame *frame =
            litryn_publishing_frame_at(base->order, f).definition;
        if (!frame->grow || frame->grown >= report->grown_count)
        {
            continue;
        }
        const size_t k = frame->grown;
        int64_t provisional = LITRYN_PUBLISHING_GROW_PROVISIONAL;
        int64_t took = -1;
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
            r = litryn_native_flow_graph(a, &q->document, &at, base->libraries,
                                         q->paragraph_edits_full ? LITRYN_PUBLICATION_REUSE_OFF
                                                                 : q->pages,
                                         q->work, &sizing);
            ++report->graphs;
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
            if (layout.overset && layout.grown != took && provisional < LITRYN_PUBLISHING_GROW_MOST)
            {
                took = layout.grown;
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
    const size_t written = base.insertion_count;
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
    if (r == LITRYN_OK && (counts || measured) && q->stories && !q->reference_search)
    {
        r = litryn_story_store_settle(q, &base, a);
    }
    if (r != LITRYN_OK)
    {
        if (counts)
        {
            litryn_deallocate(a, counts, working * sizeof(unsigned), _Alignof(unsigned));
        }
        if (measured)
        {
            litryn_deallocate(a, measured, base.grown_count * sizeof(int64_t), _Alignof(int64_t));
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

litryn_result litryn_native_publication_exact_pages(const litryn_native_publication *p,
                                                    litryn_vector *pages, bool *every)
{
    litryn_native_scene_view scene;
    TRY(litryn_native_scene_get(p->scene, &scene));
    litryn_inspection_view inspection;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(scene.inspection, &inspection, &work));
    *every = !scene.pending;
    for (size_t i = 0; scene.pending && i < inspection.pages; ++i)
    {
        if (!scene.pending[i])
        {
            TRY(litryn_vector_append(pages, &i, 1));
        }
    }
    return LITRYN_OK;
}

bool litryn_native_publication_shared_exact(const litryn_native_publication *p,
                                            const litryn_vector *pages)
{
    const litryn_native_scene_text *texts = p->texts.data;
    const size_t *shared = pages->data;
    for (size_t i = 0; pages->length && i < p->texts.length; ++i)
    {
        litryn_text_display_view v;
        if (!texts[i].native || !texts[i].native->frame ||
            litryn_text_display_get(litryn_render_frame_display(texts[i].native->frame), &v) !=
                LITRYN_OK)
        {
            continue;
        }
        for (size_t k = 0; k < pages->length; ++k)
        {
            const size_t own = litryn_text_stand_own(&texts[i].stand, shared[k]).own;
            if (own < v.page_count && !litryn_native_page_whole(texts[i].native, &v, own))
            {
                return false;
            }
        }
    }
    return true;
}
