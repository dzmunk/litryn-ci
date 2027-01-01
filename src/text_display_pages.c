#include "text_display_internal.h"
#include <string.h>

litryn_result litryn_text_display_uniform_box(const litryn_page_box *prototype,
                                              litryn_layout_unit measure,
                                              const litryn_glyph_geometry_page *page,
                                              litryn_page_box *out)
{
    litryn_page_box p = prototype ? *prototype
                                  : (litryn_page_box){.paper_width = measure,
                                                      .paper_height = page->block_extent,
                                                      .body_right = measure,
                                                      .body_bottom = page->block_extent};
    p.consumed_flow_extent = page->block_extent;
    p.blank = page->blank;
    p.overfull = page->overfull;
    REQUIRE(litryn_page_box_valid(p));
    REQUIRE(p.body_right - p.body_left == measure);
    *out = p;
    return LITRYN_OK;
}

litryn_result litryn_text_display_frame_box(const litryn_publishing_view *model, size_t i,
                                            const litryn_glyph_geometry_page *page,
                                            litryn_page_box *out)
{
    REQUIRE(i < model->page_count);
    litryn_page_box box;
    TRY(litryn_publishing_page_materialize(litryn_publishing_page_definition_at(model->order, i),
                                           &box));
    box.consumed_flow_extent = box.body_bottom - box.body_top;
    box.blank = page->blank;
    REQUIRE(litryn_page_box_valid(box));
    *out = box;
    return LITRYN_OK;
}

/* A line's box: where it is set, its column or its lane (litryn_publishing_flow_line), moved with
 * a nudged line (litryn_glyph_geometry_line.nudge) so its regions stand in it; with `column`, its
 * column's, which stays. */
litryn_result litryn_text_display_frame_line_box(const litryn_publishing_flow_view *flow,
                                                 litryn_publishing_flow_lines *lines,
                                                 const litryn_glyph_geometry_line *line,
                                                 litryn_line_box *out, litryn_line_box *column_out)
{
    REQUIRE(line->input_line < flow->placed_lines);
    litryn_publishing_flow_line placed;
    TRY(litryn_publishing_flow_line_at(lines, line->input_line, &placed));
    REQUIRE(placed.column < flow->column_count);
    const litryn_publishing_column_box *box = &flow->columns[placed.column].box;
    REQUIRE(box->page == line->page);
    const litryn_layout_unit dx = line->nudge[0];
    const litryn_layout_unit dy = line->nudge[1];
    REQUIRE((dx >= 0 ? placed.right <= INT64_MAX - dx : placed.left >= INT64_MIN - dx) &&
            (dy >= 0 ? placed.bottom <= INT64_MAX - dy : placed.top >= INT64_MIN - dy));
    *out =
        (litryn_line_box){placed.left + dx, placed.top + dy,  placed.right + dx, placed.bottom + dy,
                          line->page,       line->input_line, box->frame};
    if (column_out)
    {
        *column_out = (litryn_line_box){box->left,  box->top,         box->right, box->bottom,
                                        line->page, line->input_line, box->frame};
    }
    return LITRYN_OK;
}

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
                                                   size_t li)
{
    const litryn_glyph_placed_range *r = unheld_range(d, p, li);
    return r->composition + (li - r->line);
}

unsigned litryn_text_display_unheld_flow(const litryn_text_display_view *d, size_t p, size_t li)
{
    return unheld_range(d, p, li)->flow;
}

size_t litryn_text_display_unheld_frame(const litryn_text_display_view *d, size_t p, size_t li)
{
    return unheld_range(d, p, li)->frame;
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
                                        .first_glyph = e->glyph,
                                        .flow = (unsigned char)r->flow};
}

void litryn_text_display_line_chunk_flows(litryn_text_display_line_chunk *k)
{
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        k->flows[f].count = k->flows[f].least = k->flows[f].greatest = 0;
    }
    for (size_t i = 0; i < k->count; ++i)
    {
        const size_t paragraph = k->lines[i].paragraph;
        const unsigned f = k->lines[i].flow;
        if (!k->flows[f].count ||
            litryn_text_display_paragraph_before(paragraph, k->flows[f].least))
        {
            k->flows[f].least = paragraph;
        }
        if (!k->flows[f].count ||
            litryn_text_display_paragraph_before(k->flows[f].greatest, paragraph))
        {
            k->flows[f].greatest = paragraph;
        }
        ++k->flows[f].count;
    }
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

void litryn_text_display_records_seek(litryn_text_display_records_reader *r, size_t i, bool draws)
{
    const litryn_text_display_page_records *p =
        litryn_text_display_seek(r->view, &r->page, i, draws ? 1 : 0);
    const size_t k = i - (draws ? p->first_draw : p->first_cluster);
    const litryn_text_display_piece *piece = litryn_text_display_piece_of(p, k, draws);
    r->run = piece->run;
    r->line = litryn_text_display_piece_line(piece, k, draws);
    r->cluster_count = r->run->lines[r->line].cluster_count;
    r->draw_count = r->run->lines[r->line].draw_count;
    r->at = litryn_text_display_piece_place(p, piece, r->line);
}

litryn_result litryn_text_display_copy_text(const litryn_text_display_view *d, unsigned char *out)
{
    for (size_t at = 0; at < d->display_length;)
    {
        size_t n = 0;
        const unsigned char *text = litryn_text_display_text(d, at, &n);
        REQUIRE(text && n && n <= d->display_length - at);
        memcpy(out + at, text, n);
        at += n;
    }
    for (size_t p = 0; p < d->page_count; ++p)
    {
        const litryn_text_display_page_records *b = &d->record_store[p];
        for (size_t i = 0; i < b->piece_count; ++i)
        {
            const litryn_text_display_piece *x = &b->pieces[i];
            const size_t first = x->run->lines[x->first].first_cluster;
            for (size_t k = 0; x->run->digit_count && k < x->cluster_count; ++k)
            {
                const unsigned char shown = litryn_run_shown(x->run, first + k);
                if (shown)
                {
                    const size_t at =
                        litryn_text_display_page_cluster(b, x->first_cluster + k).text_start;
                    REQUIRE(at < d->display_length);
                    out[at] = shown;
                }
            }
        }
    }
    return LITRYN_OK;
}

/* Whether line `line` holds logical position `position` (its end included). */
static bool holds(const litryn_line_compose_line *line, size_t position)
{
    return line->logical_start <= position &&
           position - line->logical_start <= line->logical_length;
}

/* Whether a line is an empty paragraph's: any number of them may follow one another at one
 * position. */
static bool of_empty(const litryn_line_compose_view *c, const litryn_line_compose_line *line)
{
    return !line->logical_length &&
           litryn_line_compose_paragraph_at(c, line->paragraph).line_count == 1;
}

/* The lines a position stands on, all that hold it but the empty paragraphs' between the first and
 * the last: how many, the page of the furthest plus one (0: none), and the first of them there, in
 * the order lines are placed. */
typedef struct held_lines
{
    size_t count, here, at;
} held_lines;

/* Marks the page of line `k` of the composition, where it is placed: the range it stands in names
 * that page and the line placed from it (litryn_glyph_geometry_view.placed), whether or not its
 * page's are placed. */
static void mark_line(const litryn_glyph_geometry_view *g, size_t k, bool *mark, held_lines *held)
{
    const litryn_glyph_placed_range *r = litryn_glyph_geometry_placed(g, k);
    if (!r)
    {
        return;
    }
    const size_t l = r->line + (k - r->composition);
    ++held->count;
    mark[r->page] = true;
    if (r->page + 1 > held->here || (r->page + 1 == held->here && l < held->at))
    {
        held->here = r->page + 1;
        held->at = l;
    }
}

/* Marks (page_count flags) the page of each line `position` stands on. The composition's lines are
 * in logical order: those holding it are found by binary search. */
static held_lines lines_at(const litryn_line_compose_view *c, const litryn_glyph_geometry_view *g,
                           size_t position, bool *mark)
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
    held_lines held = {0};
    bool empty = false;
    size_t passed = SIZE_MAX; /* The last empty paragraph's line after the first one's. */
    for (size_t k = lo; k < c->line_count; ++k)
    {
        const litryn_line_compose_line line = litryn_line_compose_line_at(c, k);
        if (line.logical_start > position)
        {
            break;
        }
        if (!holds(&line, position))
        {
            continue;
        }
        if (empty && of_empty(c, &line))
        {
            passed = k;
            continue;
        }
        empty = empty || of_empty(c, &line);
        mark_line(g, k, mark, &held);
    }
    if (passed != SIZE_MAX)
    {
        mark_line(g, passed, mark, &held);
    }
    return held;
}

/* lines_at's answer read cold, from every line, which a verifying capture compares with it; each
 * line placed is its range's. */
static litryn_result lines_at_checked(const litryn_line_compose_view *c,
                                      const litryn_glyph_geometry_view *g, size_t position,
                                      const held_lines *held)
{
    held_lines cold = {0};
    size_t first = SIZE_MAX; /* Of the empty paragraphs' lines that hold it. */
    size_t last = SIZE_MAX;
    for (size_t k = 0; k < c->line_count; ++k)
    {
        const litryn_line_compose_line line = litryn_line_compose_line_at(c, k);
        if (holds(&line, position) && of_empty(c, &line))
        {
            first = first == SIZE_MAX ? k : first;
            last = k;
        }
    }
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
            if (!holds(&line, position) || (k != first && k != last && of_empty(c, &line)))
            {
                continue;
            }
            ++cold.count;
            REQUIRE(litryn_glyph_geometry_composed_line(g, k) == l);
            if (r->page >= cold.here)
            {
                cold.here = r->page + 1;
                cold.at = l;
            }
        }
    }
    REQUIRE(l == g->line_count && cold.here == held->here && cold.count == held->count &&
            (!cold.here || cold.at == held->at));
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

/* Marks (page_count flags) the page of each line an exact source's logical position stands on
 * (litryn_text_display_request.exact_sources, litryn_text_source_position): a paragraph's end is
 * also where the next one starts, on the next page perhaps. In an empty paragraph it stands on that
 * one's line. Past the last word of the text it is written in, behind the brace that ends a format
 * or the text, it stands at that word or in the last empty paragraph after it. Where the source
 * stands on a page's last line the page after it is marked too, which the next key there may
 * reach. */
static litryn_result mark_sources(const litryn_text_display_request *q,
                                  const litryn_typesetting_view *shaping,
                                  const litryn_line_compose_view *c,
                                  const litryn_glyph_geometry_view *g, bool *mark)
{
    if (!q->exact_source_count)
    {
        return LITRYN_OK;
    }
    REQUIRE(q->exact_sources && c->line_count >= g->line_count);
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(shaping->itemization, &items));
    for (size_t t = 0; t < q->exact_source_count; ++t)
    {
        const size_t byte = q->exact_sources[t].at;
        size_t position = 0;
        bool found = litryn_text_source_position(items.chunks, byte, &position, NULL);
        const size_t k =
            found ? SIZE_MAX : litryn_text_display_marker_line(items.chunks, c, byte, NULL);
        if (!found && k == SIZE_MAX && q->exact_sources[t].own)
        {
            bool held;
            found = litryn_text_source_before(items.chunks, byte, &position, &held, NULL);
        }
        held_lines lines = {0};
        if (found)
        {
            lines = lines_at(c, g, position, mark);
            if (q->verify)
            {
                TRY(lines_at_checked(c, g, position, &lines));
            }
        }
        else
        {
            if (k != SIZE_MAX)
            {
                mark_line(g, k, mark, &lines);
            }
            if (q->verify)
            {
                REQUIRE((lines.count ? lines.at : SIZE_MAX) == marker_placed(&items, c, g, byte));
            }
        }
        if (lines.here && lines.here < g->page_count)
        {
            const litryn_glyph_geometry_page *page = &g->pages[lines.here - 1];
            mark[lines.here] =
                mark[lines.here] || lines.at + 1 == page->first_line + page->line_count;
        }
    }
    return LITRYN_OK;
}

/* A range may be kept only between two changes to the composition, and,
 * for a framed text, also outside the flow's changes to placement. All
 * the ranges of a flow on a page must have moved by the same amount. */
static bool ranges_stand(const litryn_text_display_local *local,
                         const litryn_glyph_geometry_view *g, size_t p, size_t first,
                         const litryn_text_display_view *last)
{
    size_t gap[LITRYN_PAGE_FLOWS];
    for (size_t f = 0; f < LITRYN_PAGE_FLOWS; ++f)
    {
        gap[f] = SIZE_MAX;
    }
    const litryn_edit_index *lines = &local->stretches.lines;
    size_t before = last->page_lines[p].range;
    for (size_t i = first; i < g->placed_count && g->placed[i].page == p; ++i)
    {
        const litryn_glyph_placed_range *r = g->placed + i;
        const size_t from = r->composition;
        const size_t end = from + r->count;
        const size_t between = litryn_edit_index_standing(lines, from);
        if ((gap[r->flow] != SIZE_MAX && gap[r->flow] != between) ||
            litryn_edit_index_meets(lines, from, end) ||
            (g->flow && litryn_edit_index_meets(&local->lines, from, end)) ||
            before >= last->placed_count)
        {
            return false;
        }
        const litryn_glyph_placed_range *was = last->placed + before++;
        if (was->page != p || was->flow != r->flow || was->frame != r->frame ||
            was->count != r->count || was->composition != litryn_edit_index_last(lines, from, NULL))
        {
            return false;
        }
        gap[r->flow] = between;
    }
    return true;
}

/* The digits a text and the one before it show (litryn_text_digits). */
typedef struct shown_digits
{
    const litryn_text_sequence *now, *was; /* NULL: neither has any. */
    bool labels;                           /* Both read theirs from the same labels. */
    litryn_line_compose_line_reader lines, before;
} shown_digits;

/* The logical bytes of `count` lines from `first` on: where they begin and how many they are. */
static size_t lines_text(litryn_line_compose_line_reader *lines, size_t first, size_t count,
                         size_t *length)
{
    const size_t start = litryn_line_compose_read_line(lines, first).logical_start;
    const litryn_line_compose_line last = litryn_line_compose_read_line(lines, first + count - 1);
    *length = last.logical_start + last.logical_length - start;
    return start;
}

/* Whether the lines of page p, whose ranges stand (ranges_stand), show the digits they showed: they
 * stand whatever their numbers are. */
static bool digits_stand(shown_digits *d, const litryn_glyph_geometry_view *g, size_t p,
                         size_t first, const litryn_text_display_view *last)
{
    const litryn_glyph_placed_range *was = last->placed + last->page_lines[p].range;
    for (size_t i = first; d->now && i < g->placed_count && g->placed[i].page == p; ++i, ++was)
    {
        const litryn_glyph_placed_range *r = g->placed + i;
        size_t length;
        size_t before;
        const size_t now = lines_text(&d->lines, r->composition, r->count, &length);
        const size_t then = lines_text(&d->before, was->composition, r->count, &before);
        if (length != before ||
            !litryn_text_digits_same(d->now, now, d->was, then, length, d->labels))
        {
            return false;
        }
    }
    return true;
}

/* Whether a display of this request can hold the lines of a page of `count`: a chunk made with the
 * same records' allocator, its glyphs counted. */
static bool lines_kept(const litryn_text_display_request *q,
                       const litryn_text_display_page_lines *was, size_t count)
{
    return was->chunk && was->chunk->count == count && was->chunk->counted &&
           litryn_allocator_same(was->chunk->allocator, q->records);
}

/* The previous display's pages the composition and flow already prove, whose lines this display can
 * hold, before placing a single line. This proof is only for the same page.
 * Comparing rows after placement also finds pages that moved. */
litryn_result litryn_text_display_prior_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g,
                                              litryn_glyph_geometry_prior *prior)
{
    if (!prior || !q->previous || !q->local || !q->local->plan_generation)
    {
        return LITRYN_OK;
    }
    const litryn_text_display_view *last = litryn_text_display_view_of(q->previous);
    if (last->plan_generation != q->local->plan_generation || last->framed != (g->flow != NULL) ||
        last->inline_measure != q->inline_measure ||
        last->resource_namespace != q->resource_namespace || !litryn_allocator_is_valid(q->records))
    {
        return LITRYN_OK;
    }
    const litryn_text_sequence *chunks = litryn_text_itemization_chunks(shaping->itemization);
    shown_digits digits = {.lines = litryn_line_compose_lines_read(c),
                           .before = litryn_line_compose_lines_read(last->composition)};
    if (last->digits || (litryn_text_sequence_flags(chunks) & LITRYN_TEXT_PART_DIGITS))
    {
        if (!last->chunks)
        {
            return LITRYN_OK; /* Which digits its lines showed is not known. */
        }
        digits.now = chunks;
        digits.was = last->chunks;
        digits.labels = litryn_text_labels_same(chunks, last->chunks);
    }
    litryn_publishing_view model = {0};
    if (g->flow)
    {
        litryn_publishing_flow_view flow;
        TRY(litryn_publishing_flow_get(g->flow, &flow));
        TRY(litryn_publishing_get(flow.publishing, &model));
        if (last->lanes != flow.lanes)
        {
            return LITRYN_OK;
        }
    }
    size_t first = 0;
    for (size_t p = 0; p < g->page_count && p < last->page_count; ++p)
    {
        while (first < g->placed_count && g->placed[first].page < p)
        {
            ++first;
        }
        const litryn_glyph_geometry_page *page = g->pages + p;
        const litryn_glyph_geometry_page *was = last->page_store + p;
        if (!litryn_text_display_page_exact(last, p) || page->line_count != was->line_count ||
            page->cluster_count != was->cluster_count || page->block_extent != was->block_extent ||
            page->blank != was->blank || page->overfull != was->overfull ||
            (page->line_count && !(lines_kept(q, &last->page_lines[p], page->line_count) &&
                                   ranges_stand(q->local, g, p, first, last) &&
                                   digits_stand(&digits, g, p, first, last))))
        {
            continue;
        }
        litryn_page_box box;
        TRY(g->flow ? litryn_text_display_frame_box(&model, p, page, &box)
                    : litryn_text_display_uniform_box(q->page, q->inline_measure, page, &box));
        if (litryn_page_box_equal(box, last->page_boxes[p]))
        {
            prior->pages[p] = was;
        }
    }
    return LITRYN_OK;
}

/* Whether, of the pages a request keeps, one holding lines is taken whole after the last one not
 * taken, and none of those not taken was pending in `last`, the display they are taken from: the
 * edit has come back in step before the last of them, and those it changed are all there is to
 * build. */
static bool in_step(const litryn_page_demand *demand, const litryn_glyph_geometry_view *g,
                    const litryn_glyph_geometry_page *const *prior,
                    const litryn_text_display_view *last)
{
    bool taken = false;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        if (!litryn_page_spans_hold(demand->kept, p))
        {
            continue;
        }
        if (!prior[p] && p < last->page_count && !litryn_text_display_page_exact(last, p))
        {
            return false;
        }
        taken = prior[p] && (taken || g->pages[p].line_count);
    }
    return taken;
}

/* Marks (page_count flags) the page of the rows that a page marked, or `sourced`, shows again
 * (litryn_glyph_geometry_places.again). A page marked for its rows alone brings no other: header
 * rows stand before the columns that show them again, which are read in order, and footer rows
 * after them, which are read backwards. */
static litryn_result mark_again(const litryn_text_display_request *q,
                                const litryn_line_compose_view *c,
                                const litryn_glyph_geometry_view *g, const bool *sourced,
                                bool *mark)
{
    for (size_t k = 0; q->places.again && k < 2 * g->placed_count; ++k)
    {
        const bool after = k >= g->placed_count;
        const litryn_glyph_placed_range *r = &g->placed[after ? 2 * g->placed_count - 1 - k : k];
        if (!mark[r->page] && !(sourced && sourced[r->page]))
        {
            continue;
        }
        const size_t line = after ? r->composition + r->count - 1 : r->composition;
        size_t first;
        size_t end;
        TRY(q->places.again(q->places.user, litryn_line_compose_line_at(c, line).paragraph, after,
                            &first, &end));
        REQUIRE(first <= end && end <= c->paragraph_count);
        const litryn_glyph_placed_range *stands =
            first < end ? litryn_glyph_geometry_placed(
                              g, litryn_line_compose_paragraph_at(c, first).first_line)
                        : NULL;
        if (stands)
        {
            mark[stands->page] = true;
        }
    }
    return LITRYN_OK;
}

/* Whether the request keeps page p and it is exact for that alone: it is taken whole from the last
 * display, geometry has built it, or the edit came back in `step`. */
static bool kept_exact(const litryn_text_display_request *q, const litryn_glyph_geometry_view *g,
                       const litryn_glyph_geometry_page *const *prior, bool step, size_t p)
{
    return litryn_page_spans_hold(q->demand.kept, p) &&
           (step || (prior && prior[p]) || litryn_glyph_geometry_built(g, p));
}

/* The pages a capture of q over g makes exact (PUBLISHING "Pending pages"): those the request says
 * are built and those at `shared`, each source's page and the one after it, and the page of the
 * rows one of those shows again; and of those it keeps, each taken whole from an exact page of the
 * last display, whose records are referenced, not built, and each that geometry has built already.
 * *exact_pages runs through the last of them, `pending` (page_count flags, all clear) marking the
 * others before it. When the edit has come back in step among the kept pages (in_step), each of
 * them is exact at the cost of the changed ones alone, and none is left for a completion.
 * `sourced` (flags likewise, or NULL) receives the pages the sources need.
 *
 * A capture reads the resulting exact set. */
litryn_result litryn_text_display_exact_pages(const litryn_text_display_request *q,
                                              const litryn_typesetting_view *shaping,
                                              const litryn_line_compose_view *c,
                                              const litryn_glyph_geometry_view *g,
                                              const litryn_glyph_geometry_page *const *prior,
                                              size_t *exact_pages, bool *pending, bool *sourced)
{
    *exact_pages = g->page_count;
    if (!litryn_text_display_stops(q) || !g->page_count)
    {
        return LITRYN_OK;
    }
    REQUIRE(pending);
    if (q->exact_given)
    {
        *exact_pages = q->exact_pages < g->page_count ? q->exact_pages : g->page_count;
        if (q->exact_pending)
        {
            memcpy(pending, q->exact_pending, *exact_pages * sizeof(bool));
        }
        return LITRYN_OK;
    }
    /* Marked exact first, then turned into the pending ones. */
    for (size_t i = 0; i < q->shared_count; ++i)
    {
        if (q->shared[i] < g->page_count)
        {
            pending[q->shared[i]] = true;
        }
    }
    const bool step = prior && q->previous &&
                      in_step(&q->demand, g, prior, litryn_text_display_view_of(q->previous));
    bool whole = true;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        pending[p] = pending[p] || litryn_page_spans_hold(q->demand.built, p);
        whole = whole && (pending[p] || kept_exact(q, g, prior, step, p));
    }
    /* The sources are found while a page would be pending, or for the other texts there. */
    if (!whole || sourced)
    {
        TRY(mark_sources(q, shaping, c, g, sourced ? sourced : pending));
    }
    TRY(whole ? LITRYN_OK : mark_again(q, c, g, sourced, pending));
    size_t bound = 0;
    for (size_t p = 0; p < g->page_count; ++p)
    {
        const bool exact =
            pending[p] || (sourced && sourced[p]) || kept_exact(q, g, prior, step, p);
        bound = exact ? p + 1 : bound;
        pending[p] = !exact;
    }
    for (size_t p = bound; p < g->page_count; ++p)
    {
        pending[p] = false;
    }
    *exact_pages = bound;
    return LITRYN_OK;
}
