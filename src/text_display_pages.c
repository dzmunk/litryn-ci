#include "text_display_internal.h"
#include <string.h>

size_t litryn_text_display_find_page(const litryn_text_display_view *d, size_t li)
{
    size_t lo = 0;
    if (d->line_blocks)
    {
        lo = d->line_blocks[li / LITRYN_TEXT_DISPLAY_LINE_BLOCK];
        while (lo + 1 < d->page_count && d->page_store[lo + 1].first_line <= li)
        {
            ++lo;
        }
    }
    else
    {
        size_t hi = d->page_count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (d->page_store[mid].first_line <= li)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
    }
    while (lo && li - d->page_store[lo].first_line >= d->page_store[lo].line_count)
    {
        --lo;
    }
    return lo;
}

bool litryn_text_display_composition_page(const litryn_text_display_view *d, size_t k, size_t *page,
                                          size_t *line, size_t *visited)
{
    const litryn_glyph_placed_range *r =
        litryn_glyph_placed_find(d->placed, d->placed_order, d->placed_count, k, false);
    for (size_t left = d->placed_count; visited && left; left /= 2)
    {
        ++*visited;
    }
    if (!r)
    {
        return false;
    }
    *page = r->page;
    *line = r->line + (k - r->composition);
    return true;
}

size_t litryn_text_display_next_held(const litryn_text_display_view *d, size_t li, size_t end)
{
    while (li < end)
    {
        const size_t p = litryn_text_display_line_page(d, li);
        if (litryn_text_display_page_held(d, p))
        {
            return li;
        }
        li = d->page_store[p].first_line + d->page_store[p].line_count;
    }
    return end;
}

/* The range holding line li of page p: a page's ranges stand one after another from its first. */
static const litryn_glyph_placed_range *unheld_range(const litryn_text_display_view *d, size_t p,
                                                     size_t li)
{
    const litryn_glyph_placed_range *r = &d->placed[d->page_lines[p].range];
    while (li - r->line >= r->count)
    {
        ++r;
    }
    return r;
}

size_t litryn_text_display_unheld_composition_line(const litryn_text_display_view *d, size_t p,
                                                   size_t li, size_t *range)
{
    const litryn_glyph_placed_range *r = unheld_range(d, p, li);
    if (range)
    {
        *range = (size_t)(r - d->placed);
    }
    return r->composition + (li - r->line);
}

litryn_glyph_geometry_line litryn_text_display_unheld_line(const litryn_text_display_view *d,
                                                           size_t p, size_t li)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    const litryn_glyph_placed_range *r = unheld_range(d, p, li);
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(d->composition);
    /* Its clusters are counted from the page's first over the ranges before its own. */
    size_t cluster = e->cluster;
    for (const litryn_glyph_placed_range *b = &d->placed[e->range]; b < r; ++b)
    {
        cluster += litryn_line_compose_visual_before(&lines, b->composition + b->count) -
                   litryn_line_compose_visual_before(&lines, b->composition);
    }
    cluster -= litryn_line_compose_visual_before(&lines, r->composition);
    const size_t k = r->composition + (li - r->line);
    const litryn_line_compose_line l = litryn_line_compose_read_line(&lines, k);
    return (litryn_glyph_geometry_line){.input_line = k,
                                        .composition_line = k,
                                        .page = p,
                                        .paragraph = l.paragraph,
                                        .logical_start = l.logical_start,
                                        .logical_length = l.logical_length,
                                        .first_cluster = cluster + l.first_visual_cluster,
                                        .cluster_count = l.visual_cluster_count,
                                        .first_glyph = e->glyph};
}

litryn_line_box litryn_text_display_unheld_box(const litryn_text_display_view *d, size_t p,
                                               size_t li)
{
    size_t range = 0;
    const size_t k = litryn_text_display_unheld_composition_line(d, p, li, &range);
    litryn_line_box b = d->placed_columns[range];
    b.order = k - d->page_lines[p].input_line;
    return b;
}

void litryn_text_display_unheld_paragraphs(const litryn_text_display_view *d, size_t p,
                                           size_t *first, size_t *last)
{
    *first = SIZE_MAX;
    *last = 0;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(d->composition);
    for (size_t i = d->page_lines[p].range; i < d->placed_count && d->placed[i].page == p; ++i)
    {
        /* A range's lines are the composition's in order, and so are its paragraphs. */
        const litryn_glyph_placed_range *r = &d->placed[i];
        const size_t from = litryn_line_compose_read_paragraph(&lines, r->composition);
        const size_t to = litryn_line_compose_read_paragraph(&lines, r->composition + r->count - 1);
        *first = from < *first ? from : *first;
        *last = to > *last ? to : *last;
    }
}

void litryn_text_display_reader_seek(litryn_text_display_reader *r, size_t li)
{
    const litryn_text_display_view *d = r->view;
    size_t p = r->entry ? r->page + 1 : d->page_count;
    if (p >= d->page_count || li - d->page_store[p].first_line >= d->page_store[p].line_count)
    {
        p = litryn_text_display_line_page(d, li);
    }
    r->page = p;
    r->entry = &d->page_lines[p];
    r->first = d->page_store[p].first_line;
    r->count = d->page_store[p].line_count;
}

/* Whether line `line` holds logical position `position` (its end included). */
static bool holds(const litryn_line_compose_line *line, size_t position)
{
    return line->logical_start <= position &&
           position - line->logical_start <= line->logical_length;
}

/* The furthest page holding a line at `position`, plus one (0: none), and the first such line on
 * it; with `mark`, each such line's page marked. The composition's lines are in logical order:
 * those holding it are found by binary search, and the range each stands in names its page and the
 * line placed from it (litryn_glyph_geometry_view.placed), whether or not its page's are placed. */
static void lines_at(const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                     size_t position, size_t *here, size_t *at, bool *mark, size_t *held)
{
    size_t lo = 0;
    size_t hi = c->line_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_line_compose_line m_at = litryn_line_compose_line_at(c, mid);
        const litryn_line_compose_line *m = &m_at;
        if (m->logical_start + m->logical_length < position)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *here = *at = *held = 0;
    for (size_t k = lo; k < c->line_count; ++k)
    {
        const litryn_line_compose_line line = litryn_line_compose_line_at(c, k);
        if (line.logical_start > position)
        {
            break;
        }
        const litryn_glyph_placed_range *r = litryn_glyph_geometry_placed(g, k);
        if (!r || !holds(&line, position))
        {
            continue;
        }
        const size_t l = r->line + (k - r->composition);
        ++*held;
        if (mark)
        {
            mark[r->page] = true;
        }
        /* The first line on the furthest page, in the order lines are placed. */
        if (r->page + 1 > *here || (r->page + 1 == *here && l < *at))
        {
            *here = r->page + 1;
            *at = l;
        }
    }
}

/* lines_at's answer read cold, from every line, which a verifying capture compares with it; each
 * line placed is its range's. */
static litryn_result lines_at_checked(const litryn_line_compose_view *c,
                                      const litryn_glyph_geometry_view *g, size_t position,
                                      size_t here, size_t at, size_t held)
{
    size_t cold_here = 0;
    size_t cold_at = 0;
    size_t cold_held = 0;
    size_t l = 0;
    for (size_t i = 0; i < g->placed_count; ++i)
    {
        const litryn_glyph_placed_range *r = &g->placed[i];
        REQUIRE(r->line == l && r->page < g->page_count &&
                r->composition + r->count <= c->line_count);
        for (size_t k = r->composition; k < r->composition + r->count; ++k, ++l)
        {
            const litryn_line_compose_line line = litryn_line_compose_line_at(c, k);
            if (litryn_glyph_geometry_page_placed(g, r->page))
            {
                const litryn_glyph_geometry_line at_line = litryn_glyph_geometry_line_at(g, l);
                REQUIRE(at_line.composition_line == k && at_line.page == r->page &&
                        at_line.logical_start == line.logical_start &&
                        at_line.logical_length == line.logical_length);
            }
            if (!holds(&line, position))
            {
                continue;
            }
            ++cold_held;
            REQUIRE(litryn_glyph_geometry_composed_line(g, k) == l);
            if (r->page >= cold_here)
            {
                cold_here = r->page + 1;
                cold_at = l;
            }
        }
    }
    REQUIRE(l == g->line_count && cold_here == here && cold_held == held &&
            (!here || cold_at == at));
    return LITRYN_OK;
}

size_t litryn_text_display_marker_line(const litryn_text_sequence *chunks,
                                       const litryn_line_compose_view *c, size_t at,
                                       size_t *visited)
{
    const size_t paragraph = litryn_text_source_marker(chunks, at, visited);
    if (paragraph >= c->paragraph_count)
    {
        return SIZE_MAX;
    }
    const litryn_lineflow_paragraph p = litryn_line_compose_paragraph_at(c, paragraph);
    if (visited)
    {
        ++*visited;
    }
    return p.input_paragraph == paragraph && p.line_count ? p.first_line + p.line_count - 1
                                                          : SIZE_MAX;
}

/* Read every input paragraph and range placed without the source or composition indexes. */
static size_t marker_placed(const litryn_text_itemization_view *items,
                            const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                            size_t byte)
{
    size_t paragraph = SIZE_MAX;
    for (size_t i = 0; i < items->paragraph_count; ++i)
    {
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(items, i);
        const litryn_text_paragraph *p = &p_at;
        if ((p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->record->transient) &&
            !p->record->object && !p->marker_origin.source_entry && p->marker_origin.start == byte)
        {
            if (paragraph != SIZE_MAX)
            {
                return SIZE_MAX;
            }
            paragraph = i;
        }
    }
    size_t last = SIZE_MAX;
    for (size_t k = 0; paragraph != SIZE_MAX && k < c->line_count; ++k)
    {
        if (litryn_line_compose_line_at(c, k).paragraph == paragraph)
        {
            last = k;
        }
    }
    for (size_t i = 0; last != SIZE_MAX && i < g->placed_count; ++i)
    {
        const litryn_glyph_placed_range *r = &g->placed[i];
        if (last - r->composition < r->count)
        {
            return r->line + (last - r->composition);
        }
    }
    return SIZE_MAX;
}

/* Pages through the furthest one holding a line at each exact source's logical position
 * (litryn_text_display_request.exact_sources, litryn_text_source_position). With `mark` (page_count
 * flags), the page of each line holding a source is marked (a paragraph's end is also where the
 * next one starts, on the next page perhaps), and where it stands on a page's last line the page
 * after it, which the next key there may reach. */
static litryn_result exact_through_sources(const litryn_text_display_request *q,
                                           const litryn_typesetting_view *shaping,
                                           const litryn_line_compose_view *c,
                                           const litryn_glyph_geometry_view *g, size_t *furthest,
                                           bool *mark)
{
    *furthest = 0;
    if (!q->exact_source_count || !q->exact_pages || (q->exact_pages >= g->page_count && !mark))
    {
        return LITRYN_OK;
    }
    REQUIRE(q->exact_sources && c->line_count >= g->line_count);
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(shaping->itemization, &items));
    for (size_t t = 0; t < q->exact_source_count; ++t)
    {
        size_t position = 0;
        const bool found =
            litryn_text_source_position(items.chunks, q->exact_sources[t], &position, NULL);
        size_t here = 0;
        size_t at = 0;
        if (found)
        {
            size_t held = 0;
            lines_at(c, g, position, &here, &at, mark, &held);
            if (q->verify)
            {
                TRY(lines_at_checked(c, g, position, here, at, held));
            }
        }
        else
        {
            const size_t byte = q->exact_sources[t];
            const size_t k = litryn_text_display_marker_line(items.chunks, c, byte, NULL);
            const litryn_glyph_placed_range *r =
                k == SIZE_MAX ? NULL : litryn_glyph_geometry_placed(g, k);
            const size_t line = r ? r->line + (k - r->composition) : SIZE_MAX;
            if (q->verify)
            {
                REQUIRE(line == marker_placed(&items, c, g, byte));
            }
            if (line != SIZE_MAX)
            {
                at = line;
                here = r->page + 1;
                if (mark)
                {
                    mark[here - 1] = true;
                }
            }
        }
        *furthest = here > *furthest ? here : *furthest;
        if (mark && here)
        {
            const litryn_glyph_geometry_page *page = &g->pages[here - 1];
            if (here < g->page_count && at + 1 == page->first_line + page->line_count)
            {
                mark[here] = true;
            }
        }
    }
    return LITRYN_OK;
}

/* Whether page p is taken whole from an exact page of the last display: its records are
 * referenced, not built, so it is exact at no cost. */
static bool taken(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                  size_t p)
{
    return last && g->reused && g->reused[p] != SIZE_MAX &&
           litryn_text_display_page_exact(last, g->reused[p]);
}

/* Whether, after page `from`, a page holding lines is taken whole after the last page not taken:
 * the edit has come back in step before the text's end. */
static bool in_step(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                    size_t from)
{
    size_t changed = g->page_count;
    while (changed > from && taken(g, last, changed - 1))
    {
        --changed;
    }
    for (size_t p = changed; p < g->page_count; ++p)
    {
        if (g->pages[p].line_count)
        {
            return true;
        }
    }
    return false;
}

/* The stop moved past each page taken whole, so an edit that leaves the later pages as they stood
 * leaves none pending (PUBLISHING "Pending pages"). When a page holding lines is taken whole after
 * the last page the edit changed, the edit has come back in step before the text's end: every page
 * is exact at the cost of the changed ones alone, as a whole capture would build them, and none is
 * left for a completion to build again. With `decided` no further than the pages built. */
static size_t past_taken(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                         size_t exact, bool decided)
{
    const size_t from = exact;
    while (exact < g->page_count && taken(g, last, exact))
    {
        ++exact;
    }
    exact = in_step(g, last, exact) ? g->page_count : exact;
    size_t end = from;
    while (decided && end < exact && litryn_glyph_geometry_built(g, end))
    {
        ++end;
    }
    return decided ? end : exact;
}

/* The pages a capture of q over g makes exact, and how far its exact sources reach (PUBLISHING
 * "Pending pages"). A prefix: the pages asked for, moved past each page taken whole, then to the
 * exact sources' furthest page, moved past each page taken whole again. A set (exact_set, which
 * `pending` (page_count flags, all clear) is given for): the window, the prefix and the pages
 * asked for, each source's page and the one after it, each page taken whole and each page the
 * geometry has built already (a continued capture's), through the last of which *exact_pages runs,
 * marking the others before it pending.
 *
 * The geometry builds what this decides before it builds a page (`decided` false). The capture
 * asks again of the pages built (`decided`), and takes their word: a page asked only once built
 * may prove taken, which must not ask for pages that were left. */
litryn_result litryn_text_display_exact_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g, bool decided,
                                              size_t *exact_pages, size_t *sources_exact,
                                              bool *pending)
{
    size_t exact = litryn_text_display_stops(q) && q->exact_pages < g->page_count ? q->exact_pages
                                                                                  : g->page_count;
    const litryn_text_display_view *last =
        q->previous ? litryn_text_display_view_of(q->previous) : NULL;
    *sources_exact = 0;
    if (q->exact_given)
    {
        if (pending && q->exact_pending)
        {
            memcpy(pending, q->exact_pending, exact * sizeof(bool));
        }
        *exact_pages = exact;
        return LITRYN_OK;
    }
    if (pending && q->exact_set && q->exact_pages)
    {
        /* Marked exact first, then turned into the pending ones. */
        const size_t from = q->exact_from < exact ? q->exact_from : exact;
        for (size_t p = 0; p < g->page_count && (p < exact || p < q->exact_prefix); ++p)
        {
            pending[p] = p >= from || p < q->exact_prefix;
        }
        for (size_t p = q->asked_from; p < q->asked_end && p < g->page_count; ++p)
        {
            pending[p] = true;
        }
        /* Every page, when the edit has come back in step (past_taken). */
        const bool every = !decided && in_step(g, last, 0);
        bool whole = true;
        for (size_t p = 0; p < g->page_count; ++p)
        {
            pending[p] = every || pending[p] || (!decided && taken(g, last, p)) ||
                         litryn_glyph_geometry_built(g, p);
            whole = whole && pending[p];
        }
        /* The sources are found while a page would be pending, or for a later text's stop. */
        if (!whole || q->sources_read_later)
        {
            TRY(exact_through_sources(q, shaping, c, g, sources_exact, pending));
        }
        size_t bound = 0;
        for (size_t p = 0; p < g->page_count; ++p)
        {
            bound = pending[p] ? p + 1 : bound;
            pending[p] = !pending[p];
        }
        for (size_t p = bound; p < g->page_count; ++p)
        {
            pending[p] = false;
        }
        *exact_pages = bound;
        return LITRYN_OK;
    }
    exact = past_taken(g, last, exact, decided);
    /* The sources are found while a page would be pending, or for a later text's stop. */
    if (exact < g->page_count || q->sources_read_later)
    {
        TRY(exact_through_sources(q, shaping, c, g, sources_exact, NULL));
    }
    *exact_pages = *sources_exact > exact ? past_taken(g, last, *sources_exact, decided) : exact;
    return LITRYN_OK;
}
