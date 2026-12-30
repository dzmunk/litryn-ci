/* Prove a flow's occurrence count or project another count from placement. */
#include "native_publication_internal.h"
#include <stdint.h>

bool litryn_native_publication_count_open(const litryn_publishing_view *graph, size_t sequence,
                                          const litryn_text_layout_report *layout)
{
    const unsigned at =
        litryn_native_frame_occurrence(graph, (litryn_text_frame){layout->covered_frame}, sequence);
    return at && graph->sequences[sequence].occurrences < at + 2;
}

bool litryn_native_publication_count_held(const litryn_publishing_view *graph, size_t sequence,
                                          const litryn_text_layout_report *layout)
{
    const litryn_publishing_sequence *flow = &graph->sequences[sequence];
    const unsigned used =
        litryn_native_frame_occurrence(graph, (litryn_text_frame){layout->last_frame}, sequence);
    return !layout->overset && (used > flow->minimum ? used : flow->minimum) == flow->occurrences &&
           !litryn_native_publication_count_open(graph, sequence, layout);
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
        const litryn_publishing_frame *frame =
            litryn_publishing_frame_at(graph->order, f).definition;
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
        /* The final composition must use exactly the sized occurrences. Of a text that fits no
         * column however many there are, what stands before that depends on how many there are (a
         * table going on holds back its footer rows): it may leave the last ones empty. */
        const litryn_text_layout_report *layout = &children[sequence->story].current->layout;
        const unsigned placed =
            litryn_native_frame_occurrence(graph, (litryn_text_frame){layout->last_frame}, t);
        const unsigned used = placed > sequence->minimum ? placed : sequence->minimum;
        if (layout->overset ? used > sequence->occurrences : used != sequence->occurrences)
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
        const litryn_text_layout_report *layout =
            &children[graph->sequences[t].story].current->layout;
        if (layout->overset || litryn_native_publication_count_open(graph, t, layout))
        {
            return false;
        }
    }
    return grown_held(p, graph, flow->grown, flow->grown_count, true);
}

/* Overset before the end of the body defers every note, including those whose marks
 * already fit. Their areas have already reduced body capacity. Project the remaining
 * body at that rate. Once the whole body fits, placement includes note lines too. */
static bool projected_pages(const litryn_text_layout_report *layout, unsigned used,
                            litryn_u64 *whole, bool *partial)
{
    const size_t placed = layout->placed_lines;
    const size_t total = placed < layout->body_lines ? layout->body_lines : layout->selected_lines;
    if (!used || !placed || total <= placed || total > UINT64_MAX / used)
    {
        return false;
    }
    const litryn_u64 scaled = (litryn_u64)total * used;
    *whole = scaled / placed;
    *partial = scaled % placed != 0;
    return true;
}

/* Sizing grows at least twofold and leaves an eighth to spare. A text that stopped short of its
 * last page may go no further, so its rate is not asked. */
unsigned litryn_native_publication_flow_capacity(const litryn_text_layout_report *layout,
                                                 unsigned used, unsigned capacity, unsigned most)
{
    litryn_u64 next = (litryn_u64)capacity * 2;
    litryn_u64 whole;
    bool partial;
    if (used >= capacity && projected_pages(layout, capacity, &whole, &partial))
    {
        if (whole >= most)
        {
            return most;
        }
        const litryn_u64 spared = whole + whole / 8 + 1;
        if (spared > next)
        {
            next = spared;
        }
    }
    return next > most ? most : (unsigned)next;
}

/* Counts for flow `t` from its story's layout (litryn_native_publication_flow_estimate): the pages
 * its text took; or, where it is overset, those it takes at the rate the ones it had hold it, one
 * more at least, as the last may hold none of its lines (a blank page before a side, or a note's
 * rest). Too many show what it takes; a line that more might have room for shows none. */
static bool sequence_estimate(const litryn_publishing_view *graph, size_t t,
                              const litryn_text_layout_report *layout, unsigned *count)
{
    const litryn_publishing_sequence *sequence = &graph->sequences[t];
    const unsigned had = sequence->occurrences;
    if (litryn_native_publication_count_open(graph, t, layout))
    {
        return false;
    }
    if (!layout->overset)
    {
        const unsigned used =
            litryn_native_frame_occurrence(graph, (litryn_text_frame){layout->last_frame}, t);
        *count = used > sequence->minimum ? used : sequence->minimum;
        return true;
    }
    const litryn_u64 most = (litryn_u64)LITRYN_PUBLISHING_PAGE_NUMBERS - graph->page_count + had;
    litryn_u64 whole = had;
    bool partial = false;
    if (!projected_pages(layout, had, &whole, &partial) || whole + partial <= had)
    {
        whole = (litryn_u64)had + 1;
        partial = false;
    }
    if (whole > most || (whole == most && partial))
    {
        return false;
    }
    *count = (unsigned)whole + (partial ? 1u : 0u);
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
