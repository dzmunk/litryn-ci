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

/* What the texts of one size a frame omits took of it, the most any did, and whether each is one
 * kept from an earlier composition. Minus one: they stand nowhere. */
typedef struct fit_taken
{
    int64_t most;
    bool width, fresh;
} fit_taken;

static void fit_take(fit_taken *taken, int64_t extent, bool fresh)
{
    taken->most = extent > taken->most ? extent : taken->most;
    taken->fresh |= fresh;
}

/* Whether each auto-size frame's text took the sizes the graph was built with, one unit at least,
 * of an artwork's frame the most any place of it did. What a text broken at its frame's own width
 * would take in all the room there is, its lines there do not tell: `exact`, that text is one kept
 * from the composition its width was measured for. */
static litryn_result grown_held(const litryn_native_publication *p,
                                const litryn_publishing_view *graph, const int64_t *grown,
                                size_t count, bool exact, bool *held)
{
    *held = graph->grown_count == count && (!count || grown);
    if (!*held || !count)
    {
        return LITRYN_OK;
    }
    fit_taken *taken = NULL;
    TRY(litryn_allocate(p->caller, count * sizeof(*taken), _Alignof(fit_taken), (void **)&taken));
    for (size_t k = 0; k < count; ++k)
    {
        taken[k] = (fit_taken){.most = -1};
    }
    const publication_child *children = p->children.data;
    for (size_t f = 0; *held && f < graph->frame_count; ++f)
    {
        const litryn_publishing_frame_view at = litryn_publishing_frame_at(graph->order, f);
        const litryn_publishing_frame_fit *fit = &at.definition->fit;
        if (!fit->grow && !fit->wide)
        {
            continue;
        }
        const size_t story = f < graph->source_frame_count ? at.definition->story : at.story;
        *held = (!fit->grow || fit->grown < count) && (!fit->wide || fit->widened < count) &&
                (!fit->spaced || fit->size < count) && story < p->children.length &&
                children[story].current && !litryn_publishing_fit_provisional(fit);
        if (!*held)
        {
            break;
        }
        const litryn_text_layout_report *layout = &children[story].current->layout;
        if (fit->grow)
        {
            fit_take(&taken[fit->grown], layout->grown, !children[story].retained);
        }
        if (fit->spaced)
        {
            fit_take(&taken[fit->size], layout->text_size, !children[story].retained);
        }
        if (fit->wide)
        {
            taken[fit->widened].width = true;
            fit_take(&taken[fit->widened], layout->widest, !children[story].retained);
        }
        *held = !exact || (!layout->overset && (!layout->broken || children[story].retained));
    }
    for (size_t k = 0; *held && k < count; ++k)
    {
        const int64_t sized = grown[k] > 1 ? grown[k] : 1;
        const int64_t took = taken[k].most > 1 ? taken[k].most : 1;
        /* Broken again at its own width, a text may take less of it. */
        const bool narrower = taken[k].width && took < sized && !(exact && taken[k].fresh);
        *held = taken[k].most < 0 || took == sized || narrower;
    }
    litryn_deallocate(p->caller, taken, count * sizeof(*taken), _Alignof(fit_taken));
    return LITRYN_OK;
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
    bool held = false;
    TRY(grown_held(p, graph, flow->grown, flow->grown_count, false, &held));
    return held ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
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
    bool held = false;
    return grown_held(p, graph, flow->grown, flow->grown_count, true, &held) == LITRYN_OK && held;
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
