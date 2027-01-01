#include "native_gap.h"

/* The first row from `row` on that holds a gap. */
static void find_row(litryn_native_gaps *g, size_t row)
{
    g->from = row;
    g->row = litryn_forward_gap_row(g->targets, row);
    g->row_start =
        g->row == SIZE_MAX
            ? SIZE_MAX
            : litryn_text_place_at(&g->text, g->semantics.records.chunks, g->row)->logical;
}

litryn_result litryn_native_gaps_of(const litryn_render_frame *frame,
                                    const litryn_forward_targets *targets, litryn_native_gaps *out)
{
    if (!frame || !targets || !out || targets->view != litryn_render_frame_semantics(frame))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_gaps g = {.frame = frame, .targets = targets, .next = SIZE_MAX};
    litryn_result r = litryn_text_display_get(litryn_render_frame_display(frame), &g.display);
    r = r == LITRYN_OK ? litryn_evaluated_get(targets->view, &g.semantics) : r;
    if (r == LITRYN_OK)
    {
        find_row(&g, 0);
        *out = g;
    }
    return r;
}

void litryn_native_gaps_line(litryn_native_gaps *g, size_t line)
{
    g->next = SIZE_MAX;
    if (!litryn_native_gaps_any(g))
    {
        return;
    }
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(&g->display, line);
    g->line = line;
    g->start = l.logical_start;
    g->end = l.logical_start + l.logical_length;
    if (!l.cluster_count)
    {
        return;
    }
    /* One of a row before its paragraph's may stand on it, where that one's text ends. */
    const size_t row =
        litryn_text_cursor_seek_byte(&g->text, g->semantics.records.chunks, g->start, true)->index;
    if (row < g->from || row > g->row)
    {
        find_row(g, row);
    }
    if (g->row_start <= g->end)
    {
        const size_t from = litryn_forward_row_from(g->targets, &g->near, g->row, g->start);
        g->next = litryn_forward_gap_from(g->targets, &g->near, from, g->end);
    }
}

/* What a line shows about a place in the text. */
typedef struct meeting
{
    bool shows;
    litryn_i64 left, right; /* From where to where, if it shows anything. */
    bool edged, apart; /* A cluster has an edge at the place; one spans it, or two stand apart. */
    litryn_i64 x;
    size_t least, greatest; /* The components on the edges' sides of the place. */
} meeting;

/* The item holding the text at `unit`, or the next one. */
static litryn_text_item item_at(litryn_native_gaps *g, size_t unit)
{
    const litryn_evaluated_snapshot *s = &g->semantics;
    size_t probes = 0;
    const size_t i = litryn_text_item_search(&s->records, &g->text, LITRYN_TEXT_ITEM_ENDS_PAST,
                                             unit, SIZE_MAX, &probes);
    return i < s->item_count ? litryn_evaluated_item_at(s, &g->text, i)
                             : (litryn_text_item){.logical_start = SIZE_MAX};
}

/* Takes the components of the text at `unit` into a meeting: several where a run of white space was
 * made one, and SIZE_MAX, of none, for the document's own words. */
static void components_at(litryn_native_gaps *g, size_t unit, meeting *m)
{
    const litryn_evaluated_snapshot *s = &g->semantics;
    const litryn_text_item item = item_at(g, unit);
    if (item.logical_start > unit)
    {
        m->greatest = SIZE_MAX;
        return;
    }
    for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
    {
        const litryn_evaluated_mapping of = litryn_evaluated_mapping_at(s, &g->mapped, j);
        const size_t component = of.placed.component;
        if (unit >= of.source.logical_start &&
            unit - of.source.logical_start < of.source.logical_length)
        {
            m->least = component < m->least ? component : m->least;
            m->greatest = component > m->greatest ? component : m->greatest;
        }
    }
}

/* Whether a cluster shows authored text, nothing hyphenation put there. */
static bool authored(const litryn_text_display_view *d, const litryn_text_display_cluster *c)
{
    for (size_t j = c->first_mapping; j < c->first_mapping + c->mapping_count; ++j)
    {
        if (litryn_text_display_mapping(d, j).origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL)
        {
            return false;
        }
    }
    return true;
}

/* What the line gone to shows about `at`. */
static meeting meeting_of(litryn_native_gaps *g, size_t at)
{
    const litryn_text_display_view *d = &g->display;
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, g->line);
    const litryn_text_display_page_records *shown = litryn_text_display_records_at(d, l.page);
    const size_t first = l.first_cluster - shown->first_cluster;
    meeting m = {.least = SIZE_MAX};
    for (size_t k = first; k < first + l.cluster_count; ++k)
    {
        const litryn_text_display_cluster c = litryn_text_display_page_cluster(shown, k);
        const litryn_glyph_geometry_cluster *of = &c.geometry;
        if (of->suppressed || of->display_empty || !c.logical_length)
        {
            continue;
        }
        const litryn_i64 left =
            of->inline_start < of->inline_end ? of->inline_start : of->inline_end;
        const litryn_i64 right =
            of->inline_start < of->inline_end ? of->inline_end : of->inline_start;
        m.left = !m.shows || left < m.left ? left : m.left;
        m.right = !m.shows || right > m.right ? right : m.right;
        m.shows = true;
        const size_t end = c.logical_start + c.logical_length;
        m.apart |= c.logical_start < at && at < end;
        if (at == c.logical_start || at == end)
        {
            const litryn_i64 x =
                (at == end) != (c.direction == LITRYN_TYPESETTING_RTL) ? right : left;
            m.apart |= m.edged && m.x != x;
            m.edged = true;
            m.x = x;
            if (authored(d, &c))
            {
                components_at(g, at == end ? at - 1 : at, &m);
            }
            else
            {
                m.greatest = SIZE_MAX;
            }
        }
    }
    return m;
}

/* Whether the text goes on at `at`, the start of the line gone to or, `after`, its end, on another
 * line: the first before or after it that holds text ends or begins there, and is placed. A wrapped
 * line does not show the space it ends with. That line's page may be pending: its text alone
 * tells. */
static bool goes_on(litryn_native_gaps *g, size_t at, bool after)
{
    const litryn_text_display_view *d = &g->display;
    size_t k = litryn_text_display_line_composition_line(d, g->line);
    while (after ? k + 1 < d->composition->line_count : k > 0)
    {
        k = after ? k + 1 : k - 1;
        const litryn_line_compose_line l = litryn_line_compose_line_at(d->composition, k);
        if (l.logical_length || l.logical_start != at)
        {
            return at == l.logical_start + (after ? 0 : l.logical_length) &&
                   litryn_text_display_source_line(d, k) != SIZE_MAX &&
                   (after || l.end != LITRYN_LINEFLOW_SOFT_WRAP ||
                    item_at(g, at - 1).kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE);
        }
    }
    return false;
}

/* Whether component `c` is `of` or belongs to it (litryn_content_component.parent). */
static bool belongs(litryn_native_gaps *g, size_t c, size_t of)
{
    while (c != SIZE_MAX && c > of)
    {
        c = litryn_content_component_at(g->semantics.records.chunks, &g->calls, c).parent;
    }
    return c == of;
}

/* Whether gap `id`, target `t`, stands on the line gone to, and where: between words of its own
 * call alone, and in the line's column. */
static bool placed(litryn_native_gaps *g, size_t id, const litryn_forward_target *t,
                   litryn_native_gap_placement *out)
{
    const litryn_text_display_view *d = &g->display;
    const size_t at = t->logical_start;
    const size_t component =
        litryn_content_forward_at(g->semantics.records.chunks, &g->calls, t->authority).component;
    const meeting m = meeting_of(g, at);
    if (!m.edged || m.apart || !belongs(g, m.least, component) ||
        !belongs(g, m.greatest, component) || (at == g->start && goes_on(g, at, false)) ||
        (at == g->end && goes_on(g, at, true)))
    {
        return false;
    }
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, g->line);
    const litryn_page_box *page = &d->page_boxes[line.page];
    const litryn_line_box bounds =
        d->framed ? litryn_text_display_line_box(d, g->line)
                  : (litryn_line_box){page->body_left,   page->body_top, page->body_right,
                                      page->body_bottom, line.page,      g->line,
                                      SIZE_MAX};
    if (m.x < bounds.left || m.x > bounds.right ||
        ((d->framed || page->source_page) &&
         (line.baseline < bounds.top || line.block_end > bounds.bottom)))
    {
        return false;
    }
    /* Beside what the line shows it has the blank paper up to the column's edge. */
    const bool ends = m.x == m.right && m.x < bounds.right;
    const bool starts = !ends && m.x == m.left && m.x > bounds.left;
    *out = (litryn_native_gap_placement){
        .target = id,
        .component = component,
        .page = line.page,
        .line = g->line,
        .logical = at,
        .x = m.x,
        .left = starts ? bounds.left : m.x,
        .right = ends ? bounds.right : m.x,
        /* A first line raised by a first baseline stops at its box's top. */
        .top = line.block_start < bounds.top && d->framed ? bounds.top : line.block_start,
        .bottom = line.block_end,
        .singleton_right = starts};
    return true;
}

bool litryn_native_gaps_next(litryn_native_gaps *g, litryn_native_gap_placement *out)
{
    while (g->next != SIZE_MAX)
    {
        const size_t id = g->next;
        const litryn_forward_target t = litryn_forward_target_at(g->targets, &g->near, id);
        g->next = litryn_forward_gap_from(g->targets, &g->near, id + 1, g->end);
        if (placed(g, id, &t, out))
        {
            return true;
        }
    }
    return false;
}
