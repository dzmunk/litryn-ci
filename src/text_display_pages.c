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

/* Whether page p's runs hold composition line k of `flow`, and on which of its lines. */
static bool run_holds(const litryn_text_display_view *d, size_t p, unsigned flow, size_t k,
                      size_t *line)
{
    const litryn_text_display_page_lines *e = &d->page_lines[p];
    for (size_t i = 0; e->chunk && i < e->chunk->flow_count; ++i)
    {
        const litryn_page_flow_view *v = &e->chunk->flows[i];
        const size_t first = e->composition_line + v->first;
        if (v->flow == flow && k >= first && k - first < v->count)
        {
            *line = e->first_line + v->line + (k - first);
            return true;
        }
    }
    return false;
}

bool litryn_text_display_composition_page(const litryn_text_display_view *d, unsigned flow,
                                          size_t k, size_t *page, size_t *line, size_t *visited)
{
    if (flow >= LITRYN_PAGE_FLOWS || !d->page_count || !d->page_lines)
    {
        return false;
    }
    size_t read = 0;
    bool found = false;
    if (d->flows_unordered)
    {
        for (size_t p = 0; p < d->page_count && !found; ++p)
        {
            ++read;
            found = run_holds(d, p, flow, k, line);
            *page = p;
        }
    }
    else
    {
        /* The last page whose flow stands at or before k at its start. */
        size_t lo = 0;
        size_t hi = d->page_count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            ++read;
            if (d->page_lines[mid].flow_at[flow] <= k)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        ++read;
        *page = lo;
        found = run_holds(d, lo, flow, k, line);
    }
    if (visited)
    {
        *visited += read;
    }
    return found;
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
static bool holds(const litryn_glyph_geometry_line *line, size_t position)
{
    return line->logical_start <= position &&
           position - line->logical_start <= line->logical_length;
}

/* The furthest page holding a line at `position`, plus one (0: none), and the first such line on
 * it; with `mark`, each such line's page marked. The composition's lines are in logical order:
 * those holding it are found by binary search, and each names the line placed from it
 * (litryn_glyph_geometry_view.composed_lines). */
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
    for (size_t k = lo;
         k < c->line_count && litryn_line_compose_line_at(c, k).logical_start <= position; ++k)
    {
        const size_t l = litryn_glyph_geometry_composed_line(g, k);
        if (l == SIZE_MAX)
        {
            continue;
        }
        const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, l);
        const litryn_glyph_geometry_line *line = &line_at;
        if (!holds(line, position))
        {
            continue;
        }
        ++*held;
        if (mark)
        {
            mark[line->page] = true;
        }
        /* The first line on the furthest page, in the order lines are placed. */
        if (line->page + 1 > *here || (line->page + 1 == *here && l < *at))
        {
            *here = line->page + 1;
            *at = l;
        }
    }
}

/* lines_at's answer read cold, from every line, which a verifying capture compares with it. */
static litryn_result lines_at_checked(const litryn_line_compose_view *c,
                                      const litryn_glyph_geometry_view *g, size_t position,
                                      size_t here, size_t at, size_t held)
{
    size_t cold_here = 0;
    size_t cold_at = 0;
    size_t cold_held = 0;
    for (size_t l = 0; l < g->line_count; ++l)
    {
        const litryn_glyph_geometry_line line_at = litryn_glyph_geometry_line_at(g, l);
        const litryn_glyph_geometry_line *line = &line_at;
        if (!holds(line, position))
        {
            continue;
        }
        ++cold_held;
        REQUIRE(line->composition_line < c->line_count &&
                litryn_glyph_geometry_composed_line(g, line->composition_line) == l);
        if (line->page >= cold_here)
        {
            cold_here = line->page + 1;
            cold_at = l;
        }
    }
    REQUIRE(cold_here == here && cold_held == held && (!here || cold_at == at));
    return LITRYN_OK;
}

size_t litryn_text_display_marker_line(const litryn_text_source_index *index,
                                       const litryn_line_compose_view *c, size_t at,
                                       size_t *visited)
{
    const size_t paragraph = litryn_text_source_marker(index, at, visited);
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

/* Read every input paragraph and placed line without the source or composition indexes. */
static size_t marker_placed(const litryn_text_itemization_view *items,
                            const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                            size_t byte)
{
    size_t paragraph = SIZE_MAX;
    for (size_t i = 0; i < items->paragraph_count; ++i)
    {
        const litryn_text_paragraph *p = &items->paragraphs[i];
        if ((p->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY || p->transient) && !p->object &&
            !p->marker_origin.source_entry && p->marker_origin.start == byte)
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
    for (size_t l = 0; last != SIZE_MAX && l < g->line_count; ++l)
    {
        if (litryn_glyph_geometry_line_at(g, l).composition_line == last)
        {
            return l;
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
    REQUIRE(q->exact_sources && c->line_count == g->composed_line_count &&
            (!c->line_count || g->composed_lines));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(shaping->itemization, &items));
    for (size_t t = 0; t < q->exact_source_count; ++t)
    {
        size_t position = 0;
        const bool found =
            litryn_text_source_position(&items, q->exact_sources[t], &position, NULL);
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
            const size_t k = litryn_text_display_marker_line(
                litryn_text_itemization_source_index(shaping->itemization), c, byte, NULL);
            const size_t line =
                k == SIZE_MAX ? SIZE_MAX : litryn_glyph_geometry_composed_line(g, k);
            if (q->verify)
            {
                REQUIRE(line == marker_placed(&items, c, g, byte));
            }
            if (line != SIZE_MAX)
            {
                at = line;
                here = litryn_glyph_geometry_line_at(g, line).page + 1;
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
 * left for a completion to build again. */
static size_t past_taken(const litryn_glyph_geometry_view *g, const litryn_text_display_view *last,
                         size_t exact)
{
    while (exact < g->page_count && taken(g, last, exact))
    {
        ++exact;
    }
    return in_step(g, last, exact) ? g->page_count : exact;
}

/* The pages a capture of q over g makes exact, and how far its exact sources reach (PUBLISHING
 * "Pending pages"). A prefix: the pages asked for, moved past each page taken whole, then to the
 * exact sources' furthest page, moved past each page taken whole again. A set (exact_set, which
 * `pending` (page_count flags, all clear) is given for): the window, the prefix and the pages
 * asked for, each source's page and the one after it, each page taken whole and each page the
 * geometry has built already (a continued capture's), through the last of which *exact_pages runs,
 * marking the others before it pending. */
litryn_result litryn_text_display_exact_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g,
                                              size_t *exact_pages, size_t *sources_exact,
                                              bool *pending)
{
    size_t exact =
        q->exact_pages && q->exact_pages < g->page_count ? q->exact_pages : g->page_count;
    const litryn_text_display_view *last =
        q->previous ? litryn_text_display_view_of(q->previous) : NULL;
    *sources_exact = 0;
    if (pending && q->exact_set && q->exact_pending && q->exact_pages)
    {
        memcpy(pending, q->exact_pending, exact * sizeof(bool));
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
        const bool every = in_step(g, last, 0);
        bool whole = true;
        for (size_t p = 0; p < g->page_count; ++p)
        {
            pending[p] =
                every || pending[p] || taken(g, last, p) || litryn_glyph_geometry_built(g, p);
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
    exact = past_taken(g, last, exact);
    /* The sources are found while a page would be pending, or for a later text's stop. */
    if (exact < g->page_count || q->sources_read_later)
    {
        TRY(exact_through_sources(q, shaping, c, g, sources_exact, NULL));
    }
    *exact_pages = *sources_exact > exact ? past_taken(g, last, *sources_exact) : exact;
    return LITRYN_OK;
}
