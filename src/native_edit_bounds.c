#include "cluster_parts.h"
#include "native_edit_capture.h"
#include "stage_work.h"

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* The last index's segments of the requested page, [*first, *end): segments are in line order, so a
 * page's are consecutive. */
litryn_result litryn_native_edit_page_range(const litryn_native_edit *index, size_t page,
                                            size_t *visits, size_t limit, size_t *first,
                                            size_t *end)
{
    litryn_native_edit_view v;
    TRY(litryn_native_edit_get(index, &v));
    size_t lo = 0;
    size_t hi = v.segment_count;
    litryn_native_edit_segment g = {0};
    while (lo < hi)
    {
        if ((*visits)++ == limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_edit_segment_get(index, mid, &g));
        if (g.page < page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    size_t k = lo;
    while (k < v.segment_count)
    {
        TRY(litryn_native_edit_segment_get(index, k, &g));
        if (g.page != page)
        {
            break;
        }
        ++k;
    }
    *first = lo;
    *end = k;
    return LITRYN_OK;
}

/* The cells of the last index's segments for the last capture's page matched to page p, as
 * pass_page finds them. */
static litryn_result passed_count(const litryn_inspection_reuse *u, size_t p, size_t *count)
{
    *count = 0;
    size_t visits = 0;
    size_t first = 0;
    size_t end = 0;
    TRY(litryn_native_edit_page_range(u->interaction->geometry, u->pages[p], &visits, SIZE_MAX,
                                      &first, &end));
    for (size_t k = first; k < end; ++k)
    {
        litryn_native_edit_segment g;
        TRY(litryn_native_edit_segment_get(u->interaction->geometry, k, &g));
        *count += g.count;
    }
    return LITRYN_OK;
}

/* The end of the page line `line` begins when that page gets no cells read from its lines: a
 * pending one, or one the last index's chunk passes (`reuse`; NULL: none passes); else `line`.
 * `page` walks the pages in order with the lines. */
size_t litryn_native_edit_skipped_end(const litryn_text_display_view *d,
                                      const litryn_inspection_reuse *reuse, size_t line,
                                      size_t *page)
{
    while (*page < d->page_count && line >= litryn_text_display_page_at(d, *page).first_line +
                                                litryn_text_display_page_at(d, *page).line_count)
    {
        ++*page;
    }
    if (*page >= d->page_count || line != litryn_text_display_page_at(d, *page).first_line ||
        !litryn_text_display_page_at(d, *page).line_count ||
        (litryn_text_display_page_exact(d, *page) && (!reuse || reuse->pages[*page] == SIZE_MAX)))
    {
        return line;
    }
    return line + litryn_text_display_page_at(d, *page).line_count;
}

/* Only a cluster immediately after LF can require a second cell for a
 * hard break. The immutable run line gives the entire range of starts,
 * including RTL lines. The preceding byte may belong to another chunk. */
static bool no_break_cells(const litryn_evaluated_snapshot *s, litryn_text_cursor *chunks,
                           const litryn_text_display_page_records *page,
                           const litryn_glyph_geometry_line *line, size_t li, size_t first)
{
    if (!page->piece_count || line->paragraph >= s->records.chunk_count)
    {
        return false;
    }
    const litryn_text_place *place =
        litryn_text_place_at(chunks, s->records.chunks, line->paragraph);
    if (place->chunk->line_feed)
    {
        return false;
    }
    const litryn_text_display_piece *piece = litryn_text_display_piece_of(page, first, false);
    const litryn_text_display_chunk *run = piece->source;
    const size_t k = (litryn_u32)((litryn_u32)(li - page->line) - piece->line);
    if (!run || k >= run->line_count)
    {
        return false;
    }
    const litryn_text_display_run_line *r = &run->lines[k];
    if (r->cluster_count != line->cluster_count ||
        (litryn_u32)(r->first_cluster + piece->cluster) != first ||
        first + r->cluster_count > piece->first_cluster + piece->cluster_count)
    {
        return false;
    }
    const size_t base = page->from[piece->flow].logical + piece->logical; /* Modular. */
    const size_t low = base + r->logical;
    const size_t high = base + r->last_logical;
    return low >= place->logical && low <= high && high <= s->text_length &&
           high - place->logical <= place->chunk->byte_count &&
           (low > place->logical || litryn_text_byte_at(&s->records, chunks, low - 1) != '\n');
}

/* The cells a line's clusters may have beyond one each: a hard break's, and a further one for each
 * part a cluster is cut into (litryn_cluster_cut). A line that may be the last capture's (`held`)
 * is known by its run to have no break, its clusters unread and their parts uncounted. */
static litryn_result further_cells(const litryn_evaluated_snapshot *s, litryn_text_cursor *chunks,
                                   litryn_cluster_cuts *cuts,
                                   const litryn_text_display_page_records *page,
                                   const litryn_glyph_geometry_line *line, size_t li, bool held,
                                   size_t limit, size_t *visits, size_t *bound, size_t *visited)
{
    const size_t first = line->first_cluster - page->first_cluster;
    if (first > page->cluster_count || line->cluster_count > page->cluster_count - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (held && no_break_cells(s, chunks, page, line, li, first))
    {
        return LITRYN_OK;
    }
    *visited = litryn_stage_sum(*visited, line->cluster_count);
    for (size_t j = first; j < first + line->cluster_count; ++j)
    {
        const litryn_text_display_cluster c = litryn_text_display_page_cluster(page, j);
        if (c.logical_start > s->text_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!c.geometry.suppressed && !c.geometry.display_empty && c.logical_start &&
            litryn_text_byte_at(&s->records, chunks, c.logical_start - 1) == '\n')
        {
            if (*bound == SIZE_MAX)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++*bound;
        }
        if (c.logical_length > 1 && !c.geometry.suppressed && !c.geometry.display_empty)
        {
            const litryn_i64 start = c.geometry.inline_start;
            const litryn_i64 end = c.geometry.inline_end;
            const litryn_cluster_box box = {.line = li,
                                            .line_start = line->logical_start,
                                            .line_end = line->logical_start + line->logical_length,
                                            .start = c.logical_start,
                                            .end = c.logical_start + c.logical_length,
                                            .left = start < end ? start : end,
                                            .right = start < end ? end : start};
            size_t count = 0;
            TRY(litryn_cluster_cut(cuts, &box, visits, limit, &count));
            if (count - 1 > SIZE_MAX - *bound)
            {
                return LITRYN_ERROR_LIMIT;
            }
            *bound += count - 1;
        }
    }
    return LITRYN_OK;
}

static litryn_result cells_bound(const litryn_text_display_view *d,
                                 const litryn_evaluated_snapshot *s, litryn_cluster_cuts *cuts,
                                 const litryn_native_gap_placements *gaps,
                                 const litryn_inspection_reuse *reuse, bool fast,
                                 litryn_native_edit_limits limits, size_t *out, size_t *visited)
{
    *visited = 0;
    size_t visits = 0; /* Of the clusters' cuts. */
    litryn_text_display_reader d_read = litryn_text_display_read(d);
    /* The cells are bounded page by page: a passed page's are its chunk's in the last index, of
     * which only the stop sources are copied; every other page's by its clusters and lines below.
     * Reading only the pages built keeps this pass to the edit's pages. */
    size_t cell_bound = 0;
    size_t passed_cells = 0;
    /* A pending page's lines hold no records and get no cells (PUBLISHING "Pending pages"). */
    for (size_t page = 0; page < d->exact_pages; ++page)
    {
        const litryn_glyph_geometry_page g_page = litryn_text_display_page_at(d, page);
        const litryn_glyph_geometry_page *g = &g_page;
        if (!litryn_text_display_page_exact(d, page))
        {
            continue;
        }
        if (fast && reuse->pages[page] != SIZE_MAX)
        {
            size_t count = 0;
            TRY(passed_count(reuse, page, &count));
            if (count > SIZE_MAX - passed_cells)
            {
                return LITRYN_ERROR_LIMIT;
            }
            passed_cells += count;
            continue;
        }
        if (g->cluster_count > SIZE_MAX - cell_bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cell_bound += g->cluster_count;
    }
    if (d->line_count > limits.construction_visits || d->line_count > (SIZE_MAX - cell_bound) / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_text_cursor chunks = {0};
    for (size_t i = 0, page = 0; i < d->line_count; ++i)
    {
        /* A pending page's lines get no cells, a passed page's are its chunk's, counted above. */
        const size_t end = litryn_native_edit_skipped_end(d, fast ? reuse : NULL, i, &page);
        if (end != i)
        {
            i = end - 1;
            continue;
        }
        const litryn_glyph_geometry_line line = litryn_text_display_read_line(&d_read, i);
        if (page >= d->page_count || line.page != page || line.paragraph >= s->paragraph_count ||
            line.logical_start > s->text_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (line.cluster_count)
        {
            TRY(further_cells(s, &chunks, cuts, litryn_text_display_records_at(d, page), &line, i,
                              reuse != NULL, limits.construction_visits, &visits, &cell_bound,
                              visited));
        }
        const litryn_text_paragraph p_at = litryn_text_paragraph_get(&s->records, line.paragraph);
        const litryn_text_paragraph *p = &p_at;
        /* Only these lines can add a paragraph caret. Passed pages
         * already supplied their cells, pending pages have none. */
        if (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
            (line.cluster_count &&
             litryn_text_paragraph_caret_line(p, line.logical_start, line.logical_length)))
        {
            if (cell_bound == SIZE_MAX)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++cell_bound;
        }
        else if (p->logical_length && !line.logical_length && !line.cluster_count)
        {
            if (cell_bound > SIZE_MAX - 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++cell_bound;
            if (line.logical_start &&
                litryn_text_byte_at(&s->records, &chunks, line.logical_start - 1) == '\n')
            {
                ++cell_bound;
            }
        }
    }
    if (gaps)
    {
        if (gaps->placements.length > SIZE_MAX - cell_bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        cell_bound += gaps->placements.length;
    }
    if (passed_cells > SIZE_MAX - cell_bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Every cell of the index: built here or passed through. */
    const size_t index_cells = cell_bound + passed_cells;
    if (index_cells > limits.stops / 2 || index_cells > limits.records ||
        index_cells > limits.storage_bytes /
                          (sizeof(litryn_native_edit_cell) + 2 * sizeof(litryn_native_edit_source)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = cell_bound;
    return LITRYN_OK;
}

litryn_result litryn_native_edit_cell_bound(litryn_allocator a, const litryn_text_display_view *d,
                                            const litryn_evaluated_snapshot *s,
                                            const litryn_forward_targets *targets,
                                            const litryn_native_gap_placements *gaps,
                                            const litryn_inspection_reuse *reuse, bool fast,
                                            litryn_native_edit_limits limits, size_t *out,
                                            size_t *visited)
{
    litryn_cluster_cuts cuts;
    TRY(litryn_cluster_cuts_init(&cuts, a, s, targets));
    const litryn_result r = cells_bound(d, s, &cuts, gaps, reuse, fast, limits, out, visited);
    litryn_cluster_cuts_destroy(&cuts);
    return r;
}
