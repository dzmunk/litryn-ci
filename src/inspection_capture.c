#include "inspection_capture_internal.h"
#include "turn_map.h"
#include <stdint.h>
#include <string.h>

/* The outline of draw `draw`, on display line `line`. */
static litryn_result outline_at(const capture *b, const litryn_text_display_view *d, size_t line,
                                size_t draw, litryn_inspection_outline *out)
{
    size_t at = draw;
    if (b->lines_held)
    {
        if (!litryn_text_display_line_exact(d, line) || b->outline_lines[line] == UINT32_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(d, line);
        if (draw < l.first_glyph || draw - l.first_glyph >= l.glyph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at = b->outline_lines[line] + (draw - l.first_glyph);
    }
    if (at >= b->outline_count || draw >= d->draw_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = b->outlines[at];
    return LITRYN_OK;
}

litryn_text_display_cluster
litryn_inspection_cluster(const litryn_text_display_view *d,
                          const litryn_text_display_page_records *records,
                          const litryn_glyph_geometry_line *line, size_t i)
{
    litryn_text_display_cluster c =
        litryn_text_display_page_cluster(records, i - records->first_cluster);
    litryn_glyph_geometry_cluster *g = &c.geometry;
    if (g->inline_start != g->inline_end || g->suppressed || !c.logical_length ||
        c.logical_start + c.logical_length != line->logical_start + line->logical_length)
    {
        return c;
    }
    const litryn_layout_unit rest =
        litryn_line_compose_line_at(d->composition, line->composition_line).tab_rest;
    const litryn_page_box *body = &d->page_boxes[line->page];
    const litryn_line_box box =
        d->framed ? litryn_text_display_line_box(d, g->line)
                  : (litryn_line_box){.left = body->body_left, .right = body->body_right};
    if (c.direction == LITRYN_TYPESETTING_RTL)
    {
        const litryn_layout_unit room = g->inline_start - box.left;
        g->inline_start -= room <= 0 ? 0 : rest < room ? rest : room;
    }
    else
    {
        const litryn_layout_unit room = box.right - g->inline_end;
        g->inline_end += room <= 0 ? 0 : rest < room ? rest : room;
    }
    return c;
}

static bool direct_source(capture *b, litryn_inspection_edit_state state, size_t target)
{
    if (state != LITRYN_INSPECTION_EDIT_TARGET || !b->targets ||
        target >= litryn_forward_target_count(b->targets))
    {
        return false;
    }
    const litryn_forward_target held = litryn_forward_target_at(b->targets, &b->near, target);
    const litryn_forward_target *t = &held;
    if (t->authority >= b->targets->authorities.length)
    {
        return false;
    }
    const litryn_visual_authority_kind kind =
        ((const litryn_visual_authority *)b->targets->authorities.data)[t->authority].kind;
    return kind == LITRYN_VISUAL_DIRECT_STORY || kind == LITRYN_VISUAL_MARGIN_TEXT;
}

/* Whether display cluster i + 1 of a physical line continues inline maths whose clusters end at
 * `end` (math_parse.h) after cluster c, shown on the same line. */
static bool piece_continues(const litryn_text_display_page_records *records,
                            const litryn_glyph_geometry_line *physical, size_t i,
                            const litryn_text_display_cluster *c, size_t end)
{
    if (c->logical_start + c->logical_length == end ||
        i + 1 >= physical->first_cluster + physical->cluster_count)
    {
        return false;
    }
    const litryn_text_display_cluster next =
        litryn_text_display_page_cluster(records, i + 1 - records->first_cluster);
    return next.logical_start == c->logical_start + c->logical_length && next.logical_start < end &&
           !next.geometry.suppressed && !next.geometry.display_empty;
}

/* Inline maths with breaks (math_parse.h) on a line: a cluster of its object target shorter than
 * it opens or continues its piece run there (from *left); the last one shown there (`more`
 * false) takes the run's left, as its one native cell, or its continuation cell on a line it
 * does not end on, does (native_edit_capture.c). */
static bool turned_piece(capture *b, const litryn_text_display_cluster *c, size_t line,
                         int64_t left, bool more, size_t *at_line, size_t *at_target,
                         int64_t *at_left)
{
    if (b->edit_state != LITRYN_INSPECTION_EDIT_TARGET || !b->targets ||
        b->edit_target >= litryn_forward_target_count(b->targets))
    {
        return false;
    }
    const litryn_forward_target held =
        litryn_forward_target_at(b->targets, &b->near, b->edit_target);
    const litryn_forward_target *t = &held;
    if (t->kind != LITRYN_FORWARD_TARGET_OBJECT || c->logical_length >= t->logical_length)
    {
        return false;
    }
    if (*at_line != line || *at_target != b->edit_target)
    {
        *at_line = line;
        *at_target = b->edit_target;
        *at_left = left;
    }
    if (more)
    {
        return false;
    }
    *at_line = SIZE_MAX;
    return true;
}

static litryn_result contributors(capture *b, const litryn_evaluated_snapshot *s, size_t start,
                                  size_t length, bool *ordinary)
{
    b->scratch.length = 0;
    b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
    b->edit_target = 0;
    bool first = true;
    *ordinary = false;
    if (!length)
    {
        *ordinary = true;
        return LITRYN_OK;
    }
    /* Consecutive clusters often lie wholly in the same source mapping. Its
     * contributors and edit evidence are fixed within this snapshot. */
    const contributor_interval *cached = &b->contributor;
    if (start >= cached->start && start < cached->end && length <= cached->end - start)
    {
        b->edit_state = cached->state;
        b->edit_target = cached->target;
        *ordinary = cached->component == SIZE_MAX;
        return *ordinary ? LITRYN_OK : litryn_capture_append(b, &b->scratch, &cached->component, 1);
    }
    /* Item logical intervals are ordered and nonoverlapping. Binary search
     * bypasses unrelated paragraphs; only intersecting items/maps are visited. */
    size_t end = start + length;
    litryn_text_cursor chunk = {0};
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &chunk, LITRYN_TEXT_ITEM_ENDS_PAST,
                                              start, b->item, &probes);
    b->item = lo;
    while (probes--)
    {
        TRY(charge(b));
    }
    litryn_evaluated_mapping_cursor mapped = {0};
    size_t hint = 0;
    for (size_t i = lo; i < s->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(s, &chunk, i);
        if (item.logical_start >= end)
        {
            break;
        }
        TRY(charge(b));
        const litryn_text_item *t = &item;
        for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
        {
            TRY(charge(b));
            const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &mapped, j);
            const litryn_evaluated_mapping *m = &mapping;
            const size_t component = m->placed.component;
            if (!m->source.logical_length || m->source.logical_start >= end ||
                m->source.logical_start + m->source.logical_length <= start)
            {
                continue;
            }
            litryn_inspection_edit_state edit = LITRYN_INSPECTION_EDIT_NONE;
            size_t target = 0;
            if (m->source.owner.domain == LITRYN_FLOW_AUTHORED && component != SIZE_MAX)
            {
                edit = LITRYN_INSPECTION_EDIT_READONLY;
            }
            if (m->placed.forward != SIZE_MAX &&
                litryn_content_forward_at(s->records.chunks, &mapped.occurrence, m->placed.forward)
                    .repeated)
            {
                edit = LITRYN_INSPECTION_EDIT_REPEATED;
            }
            const size_t held =
                b->targets ? litryn_forward_mapping_target(b->targets, &hint, j) : SIZE_MAX;
            if (held != SIZE_MAX)
            {
                edit = LITRYN_INSPECTION_EDIT_TARGET;
                target = held;
            }
            if (t->mapping_count == 1)
            {
                const size_t first_byte = m->source.logical_start;
                const size_t last_byte = first_byte + m->source.logical_length;
                const size_t item_end = t->logical_start + t->logical_length;
                b->contributor = (contributor_interval){
                    .start = first_byte > t->logical_start ? first_byte : t->logical_start,
                    .end = last_byte < item_end ? last_byte : item_end,
                    .component = component,
                    .target = target,
                    .state = edit};
            }
            if (first)
            {
                b->edit_state = edit;
                b->edit_target = target;
                first = false;
            }
            else if (b->edit_state != edit || b->edit_target != target)
            {
                b->edit_state = LITRYN_INSPECTION_EDIT_MIXED;
                b->edit_target = 0;
            }
            const size_t c = component;
            if (c == SIZE_MAX)
            {
                *ordinary = true;
                continue;
            }
            size_t at = 0;
            const size_t *values = b->scratch.data;
            while (at < b->scratch.length && values[at] < c)
            {
                TRY(charge(b));
                ++at;
            }
            if (at < b->scratch.length && values[at] == c)
            {
                continue;
            }
            TRY(litryn_capture_append(b, &b->scratch, &c, 1));
            size_t *a = b->scratch.data;
            for (size_t k = b->scratch.length - 1; k > at; --k)
            {
                TRY(charge(b));
                a[k] = a[k - 1];
            }
            a[at] = c;
        }
    }
    if (!b->scratch.length && !*ordinary)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* A line's top in its framed box: a column's first line raised by a first baseline
 * (`first-baseline`) reaches above its column, whose regions stop at its top. */
static litryn_i64 boxed_top(const litryn_text_display_view *d, size_t line, litryn_i64 top)
{
    return d->framed && top < litryn_text_display_line_box(d, line).top
               ? litryn_text_display_line_box(d, line).top
               : top;
}

/* A line's bottom there: a list's marker, which takes no extent, reaches below its column where
 * the line it marks, the column's last, is lower. */
static litryn_i64 boxed_bottom(const litryn_text_display_view *d, size_t line, litryn_i64 bottom)
{
    return d->framed && bottom > litryn_text_display_line_box(d, line).bottom
               ? litryn_text_display_line_box(d, line).bottom
               : bottom;
}

/* A region, dropped when it has no area unless `kept`: an object in its line that shows nothing
 * there (a margin note, litryn_text_object.margin) keeps its cell, its edit authority, at one
 * place; hit tests pass over it (litryn_native_inspection_point). */
static litryn_result region_kept(capture *b, litryn_inspection_region r, bool kept)
{
    TRY(litryn_capture_emit_run(b));
    if ((r.left == r.right && !kept) || r.top == r.bottom)
    {
        return LITRYN_OK;
    }
    if (r.left > r.right || r.top > r.bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A page's regions so far become a chunk at the page's end, before a line of another flow and
     * at a part's (litryn_inspection_limits.part_regions) before a cluster past every one it holds:
     * regions come in cluster order, and a page's later chunk starts past its earlier chunks'
     * clusters. */
    if (b->regions.length &&
        (((const litryn_inspection_region *)b->regions.data)->page != r.page ||
         b->staged_flow != b->flow ||
         (b->regions.length >= (b->limits.part_regions ? b->limits.part_regions : 65536) &&
          r.cluster != SIZE_MAX &&
          (b->staged_cluster == SIZE_MAX || r.cluster > b->staged_cluster))))
    {
        TRY(litryn_capture_flush(b));
    }
    b->staged_flow = b->flow;
    r.first_contributor = narrow(b, b->contributor_base + b->contributors.length);
    r.contributor_count = narrow(b, b->scratch.length);
    TRY(litryn_capture_append(b, &b->contributors, b->scratch.data, b->scratch.length));
    return litryn_capture_stage(b, &r);
}

static litryn_result region(capture *b, litryn_inspection_region r)
{
    return region_kept(b, r, false);
}

/* A cluster several texts hold (a ligature of two texts' letters, an accent opening a span after
 * its letter): a region per text, over the parts of its box that text's graphemes have
 * (litryn_cluster_cut), turned as the cluster is where `turn` is given, with no glyph outlines, so
 * a point on it is one text's. `whole` is the cluster's region, made from contributors over the
 * whole cluster, `line` its line's extent. *done false (nothing added) where the cluster has no
 * such parts. */
static litryn_result piece_regions(capture *b, const litryn_evaluated_snapshot *s,
                                   const litryn_text_display_cluster *c,
                                   const litryn_glyph_geometry_line *line,
                                   litryn_inspection_region whole, const litryn_glyph_turn *turn,
                                   litryn_i64 top, litryn_i64 bottom, bool *done)
{
    *done = false;
    if (b->edit_state != LITRYN_INSPECTION_EDIT_MIXED || !b->targets || whole.layout_generated)
    {
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_cluster *g = &c->geometry;
    const litryn_cluster_box box = {
        .line = whole.line,
        .line_start = line->logical_start,
        .line_end = line->logical_start + line->logical_length,
        .start = c->logical_start,
        .end = c->logical_start + c->logical_length,
        .left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end,
        .right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start,
        .rtl = c->direction == LITRYN_TYPESETTING_RTL};
    size_t count = 0;
    TRY(litryn_cluster_cut(&b->cuts, &box, &b->visits, b->construction, &count));
    const litryn_cluster_part *const parts = b->cuts.parts.data;
    for (size_t k = 0; count > 1 && k < count;)
    {
        /* The text's parts: those that show something give its region its box. */
        const size_t first = k;
        litryn_i64 left = INT64_MAX;
        litryn_i64 right = INT64_MIN;
        for (; k < count && parts[k].target == parts[first].target; ++k)
        {
            left = !parts[k].empty && parts[k].left < left ? parts[k].left : left;
            right = !parts[k].empty && parts[k].right > right ? parts[k].right : right;
        }
        if (left > right)
        {
            continue;
        }
        bool ordinary = false;
        TRY(contributors(b, s, parts[first].start, parts[k - 1].end - parts[first].start,
                         &ordinary));
        if (b->edit_state != LITRYN_INSPECTION_EDIT_TARGET || b->edit_target != parts[first].target)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_inspection_region piece = whole;
        piece.ordinary = ordinary;
        piece.direct_source = direct_source(b, b->edit_state, b->edit_target);
        piece.edit_state = b->edit_state;
        piece.edit_target = b->edit_target;
        piece.left = left;
        piece.right = right;
        if (turn)
        {
            int64_t axes[4];
            int64_t turned[4];
            memcpy(axes, turn->axes, sizeof(axes));
            TRY(litryn_turn_bounds(axes, turn->place, turn->anchor, left, top, right, bottom,
                                   turned));
            piece.left = turned[0];
            piece.top = turned[1];
            piece.right = turned[2];
            piece.bottom = turned[3];
        }
        TRY(region(b, piece));
        *done = true;
    }
    return LITRYN_OK;
}

/* Charged to the capture when there is one (litryn_inspection_passing_lines has none). */
#define CHARGE(b) \
    if (b) \
    { \
        TRY(charge(b)); \
    }

/* The end of line ml's regions starting at region `at` of g, by the chunk's line table when it
 * keeps one (*run set, *ran true), else by reading their lines. */
static size_t line_end(const litryn_inspection_segment *g, size_t at, size_t ml,
                       litryn_inspection_line_run *run, bool *ran)
{
    *ran = at < g->region_count && litryn_inspection_segment_line(g, at) == ml &&
           litryn_inspection_segment_line_run(g, at, run);
    if (*ran)
    {
        return run->end;
    }
    size_t end = at;
    while (end < g->region_count && litryn_inspection_segment_line(g, end) == ml)
    {
        ++end;
    }
    return end;
}

/* Whether moved line li's regions pass on from the last capture (pass_regions): when they do,
 * the segment holding them and their range there. o and in are the last display and inspection.
 * Optional h: where the last call found its line's, updated. */
static litryn_result line_passing(capture *b, const litryn_text_display_view *d,
                                  const litryn_text_display_view *o,
                                  const litryn_inspection_view *in,
                                  const litryn_inspection_reuse *u, size_t li, passing_hint *h,
                                  litryn_inspection_segment *out, size_t *out_from, size_t *out_at,
                                  size_t *out_end, bool *passes)
{
    *passes = false;
    const litryn_line_move *m = &u->lines[li];
    if (m->from >= o->line_count)
    {
        return m->from == SIZE_MAX ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line *line = &line_value;
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(o, ml);
    if (li >= UINT32_MAX || line->page >= UINT32_MAX)
    {
        return LITRYN_OK;
    }
    /* The last capture's segments of line ml's page, then the one holding the line's regions;
     * first where the last line's ended. */
    size_t lo = 0;
    size_t hi = in->segment_count;
    litryn_inspection_segment g = {0};
    size_t at = 0;
    size_t end = 0;
    bool found = false;
    size_t k = 0;
    litryn_inspection_line_run run = {0};
    bool ran = false;
    if (h && h->valid && h->line + 1 == ml && h->end < h->g.region_count &&
        litryn_inspection_segment_line(&h->g, h->end) == ml && h->g.page == was.page)
    {
        g = h->g;
        k = h->segment + 1;
        at = h->end;
        end = line_end(&g, at, ml, &run, &ran);
        found = true;
        lo = hi;
    }
    while (lo < hi)
    {
        CHARGE(b);
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_inspection_segment(u->inspection, mid, &g));
        if (g.page < was.page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (k = found ? k : lo; k < in->segment_count && !found; ++k)
    {
        TRY(litryn_native_inspection_segment(u->inspection, k, &g));
        if (g.page != was.page)
        {
            break;
        }
        at = 0;
        end = g.region_count;
        while (at < end)
        {
            CHARGE(b);
            const size_t mid = at + (end - at) / 2;
            if (litryn_inspection_segment_line(&g, mid) < ml)
            {
                at = mid + 1;
            }
            else
            {
                end = mid;
            }
        }
        end = line_end(&g, at, ml, &run, &ran);
        found = end > at;
    }
    if (h)
    {
        *h = (passing_hint){.valid = found, .line = ml, .segment = k - 1, .end = end, .g = g};
    }
    if (!found)
    {
        return LITRYN_OK;
    }
    if (end == g.region_count && k < in->segment_count)
    {
        /* A line across two parts of its page (litryn_inspection_limits.part_regions) is built. */
        litryn_inspection_segment next;
        TRY(litryn_native_inspection_segment(u->inspection, k, &next));
        if (next.page == was.page && next.region_count &&
            litryn_inspection_segment_line(&next, 0) == ml)
        {
            return LITRYN_OK;
        }
    }
    const unsigned passable =
        1u << (unsigned)LITRYN_INSPECTION_CELL | 1u << (unsigned)LITRYN_INSPECTION_OUTLINE;
    if (ran && ((run.kinds & ~passable) || (run.targets && !(m->have & 2u)) ||
                (run.contributors && !(m->have & 1u))))
    {
        return LITRYN_OK;
    }
    for (size_t i = at; !ran && i < end; ++i)
    {
        CHARGE(b);
        const litryn_inspection_chunk_region *r = &g.regions[i];
        const unsigned kind = r->kind & 7u;
        if ((kind != (unsigned)LITRYN_INSPECTION_CELL &&
             kind != (unsigned)LITRYN_INSPECTION_OUTLINE) ||
            ((unsigned)r->kind >> 3 == (unsigned)LITRYN_INSPECTION_EDIT_TARGET &&
             !(m->have & 2u)) ||
            (r->contributor_count && !(m->have & 1u)))
        {
            return LITRYN_OK;
        }
    }
    *out = g;
    *out_from = k - 1;
    *out_at = at;
    *out_end = end;
    *passes = true;
    return LITRYN_OK;
}

/* Line li, proved moved from line m.from of the last display (litryn_line_move): its regions are
 * that line's of the last capture, each moved by the two lines' differences (cluster, line,
 * positions) and the proof's (edit target, contributor components), when every one is a cell or
 * a glyph outline (the other kinds read the page's body or a gap). They join the pending run when
 * they follow it in the same chunk moved by the same differences, else start one (emit_run).
 * *passed false: nothing added, the line is built. */
static litryn_result pass_regions(capture *b, const litryn_text_display_view *d,
                                  const litryn_inspection_reuse *u, size_t li, bool *passed)
{
    *passed = false;
    const litryn_line_move *m = &u->lines[li];
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_inspection_get(u->inspection, &in, &work));
    litryn_inspection_segment g = {0};
    size_t from = 0;
    size_t at = 0;
    size_t end = 0;
    bool passes = false;
    TRY(line_passing(b, d, &o, &in, u, li, &b->hint, &g, &from, &at, &end, &passes));
    if (!passes)
    {
        return LITRYN_OK;
    }
    const size_t ml = m->from;
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, li);
    const litryn_glyph_geometry_line was = litryn_text_display_line_at(&o, ml);
    const size_t dl = li - ml;
    const size_t dc = line.first_cluster - was.first_cluster;
    const size_t component = (m->have & 1u) ? m->component : 0;
    const size_t target = (m->have & 2u) ? m->target : 0;
    if (b->pending && b->run_source.chunk == g.chunk && b->run_source.regions == g.regions &&
        b->run_end == at && b->run_page == line.page && b->run_line == dl && b->run_cluster == dc &&
        b->run_component == component && b->run_target == target && b->run_x == m->inline_by &&
        b->run_y == m->block_by)
    {
        b->run_end = end;
        ++b->run_lines;
        *passed = true;
        return LITRYN_OK;
    }
    TRY(litryn_capture_flush(b)); /* The page so far and any other run, in order before this one. */
    b->pending = true;
    b->run_source = g;
    b->run_inspection = u->inspection;
    b->run_from = from;
    b->run_first = at;
    b->run_end = end;
    b->run_lines = 1;
    b->run_flow = line.flow;
    b->run_page = line.page;
    b->run_line = dl;
    b->run_cluster = dc;
    b->run_component = component;
    b->run_target = target;
    b->run_x = m->inline_by;
    b->run_y = m->block_by;
    *passed = true;
    return LITRYN_OK;
}

bool litryn_inspection_page_move(const litryn_inspection_reuse *u,
                                 const litryn_text_display_view *o, size_t p, size_t q, size_t line,
                                 litryn_page_semantic_base *move)
{
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(o, q);
    if (line < was.first_line || line - was.first_line >= was.line_count)
    {
        return false;
    }
    const unsigned flow = litryn_text_display_page_flow(o, q, line);
    const litryn_page_semantic_base *to = &u->bases[p].flow[flow];
    const litryn_page_semantic_base *from = &u->previous_bases[q].flow[flow];
    *move = (litryn_page_semantic_base){.logical = to->logical - from->logical,
                                        .component = to->component - from->component,
                                        .target = to->target - from->target,
                                        .group = to->group - from->group,
                                        .source = to->source - from->source};
    return true;
}

/* Page p's regions from page q of the last capture: equal display records and semantics, so
 * equal regions once each number is moved by the difference of the two pages' bases of its line's
 * flow. Each of page q's segments (one of each flow, or several where lines moved onto it) passes
 * on. */
static litryn_result copy_regions(capture *b, const litryn_text_display_view *d,
                                  const litryn_inspection_reuse *u, size_t p)
{
    const size_t q = u->pages[p];
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(u->previous_display, &o));
    TRY(litryn_native_inspection_get(u->inspection, &in, &work));
    if (q >= o.page_count || q >= in.pages)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Page q's first segment, if it has regions: segments are in page order. */
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(&o, q);
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(d, p);
    size_t lo = 0;
    size_t hi = in.segment_count;
    litryn_inspection_segment g = {0};
    while (lo < hi)
    {
        TRY(charge(b));
        const size_t mid = lo + (hi - lo) / 2;
        TRY(litryn_native_inspection_segment(u->inspection, mid, &g));
        if (g.page < q)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    for (size_t k = lo; k < in.segment_count; ++k)
    {
        TRY(litryn_native_inspection_segment(u->inspection, k, &g));
        if (g.page != q)
        {
            break;
        }
        litryn_page_semantic_base move;
        if (!litryn_inspection_page_move(u, &o, p, q, g.line + g.extent.min_line, &move))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_capture_pass_segment(b, u, &g, k, p, &was, &now, move.component, move.target));
    }
    return LITRYN_OK;
}

/* The bands on lines before `end` not yet placed: each after its line's other regions (cells are
 * read in cluster order, a band read as no cluster), blank, across its line's column, read-only
 * and generated paint. */
static litryn_result place_bands(capture *b, const litryn_text_display_view *d, size_t end)
{
    for (; b->band_next < b->band_count && b->bands[b->band_next].line < end; ++b->band_next)
    {
        const litryn_inspection_band *band = &b->bands[b->band_next];
        if (!d->framed || band->line >= d->line_count || band->top >= band->bottom ||
            band->top < litryn_text_display_line_box(d, band->line).top ||
            band->bottom > litryn_text_display_line_box(d, band->line).bottom)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->scratch.length = 0;
        b->flow = litryn_text_display_page_flow(d, litryn_text_display_line_page(d, band->line),
                                                band->line);
        TRY(region(b, (litryn_inspection_region){
                          .left = litryn_text_display_line_box(d, band->line).left,
                          .right = litryn_text_display_line_box(d, band->line).right,
                          .top = band->top,
                          .bottom = band->bottom,
                          .page = narrow(b, litryn_text_display_line_page(d, band->line)),
                          .line = narrow(b, band->line),
                          .cluster = SIZE_MAX,
                          .kind = LITRYN_INSPECTION_BLANK,
                          .ordinary = true,
                          .edit_state = LITRYN_INSPECTION_EDIT_REPEATED}));
        if (b->band_next + 1 < b->band_count && b->bands[b->band_next + 1].line < band->line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Bands in line order. */
        }
    }
    return LITRYN_OK;
}

/* The whole line box of an empty paragraph, or of the number or label an empty body's caret stands
 * after (litryn_text_paragraph.transient): its line's one blank region, after its clusters'. With a
 * turned line's `end`, an outline: the square the first letter typed goes in, turned as that
 * letter is. */
static litryn_result caret_region(capture *b, const litryn_text_display_view *d,
                                  const litryn_evaluated_snapshot *s, size_t line_id,
                                  const litryn_text_line_end *end)
{
    const litryn_glyph_geometry_line physical = litryn_text_display_line_at(d, line_id);
    const litryn_text_paragraph p_at = litryn_text_paragraph_get(&s->records, physical.paragraph);
    const litryn_text_paragraph *p = &p_at;
    if (p->identity.occurrence >= s->occurrence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_content_cursor at = {0};
    const litryn_content_placement o =
        litryn_evaluated_placement_at(s, &at, p->identity.occurrence);
    b->scratch.length = 0;
    if (o.component != SIZE_MAX)
    {
        TRY(litryn_capture_append(b, &b->scratch, &o.component, 1));
    }
    size_t target =
        b->targets ? litryn_forward_paragraph_target(b->targets, physical.paragraph) : SIZE_MAX;
    litryn_inspection_edit_state state =
        o.component == SIZE_MAX ? LITRYN_INSPECTION_EDIT_NONE : LITRYN_INSPECTION_EDIT_READONLY;
    if (o.forward != SIZE_MAX &&
        litryn_content_forward_at(s->records.chunks, &at, o.forward).repeated)
    {
        state = LITRYN_INSPECTION_EDIT_REPEATED;
    }
    if (target != SIZE_MAX)
    {
        state = LITRYN_INSPECTION_EDIT_TARGET;
    }
    litryn_inspection_region r = {.left = (d->framed ? litryn_text_display_line_box(d, line_id).left
                                                     : d->page_boxes[physical.page].body_left),
                                  .right =
                                      (d->framed ? litryn_text_display_line_box(d, line_id).right
                                                 : d->page_boxes[physical.page].body_right),
                                  .top = boxed_top(d, line_id, physical.block_start),
                                  .bottom = physical.block_end,
                                  .page = narrow(b, physical.page),
                                  .line = narrow(b, line_id),
                                  .cluster = SIZE_MAX,
                                  .kind = LITRYN_INSPECTION_BLANK,
                                  .ordinary = o.component == SIZE_MAX,
                                  .direct_source = direct_source(b, state, target),
                                  .edit_state = state,
                                  .edit_target = target == SIZE_MAX ? 0 : target};
    if (end)
    {
        int64_t box[4];
        TRY(litryn_turn_bounds(end->turn.axes, end->turn.place, end->turn.anchor, end->inline_at,
                               r.top, end->inline_at + (r.bottom - r.top), r.bottom, box));
        r.left = box[0];
        r.top = box[1];
        r.right = box[2];
        r.bottom = box[3];
        r.kind = LITRYN_INSPECTION_OUTLINE;
    }
    return region(b, r);
}

/* The chunk the display made with exact page p's lines that holds their boxes: NULL for a page of
 * none and for a pending one. */
static const litryn_page_line_boxes *exact_boxes(const litryn_text_display_view *d, size_t p)
{
    const litryn_text_display_line_chunk *chunk = d->page_lines[p].chunk;
    return chunk && litryn_text_display_page_exact(d, p) ? chunk->box_chunk : NULL;
}

/* The rows of a framed display's exact pages, one reference the caller's: each one's lines in
 * their chunk, numbered and ordered as the display reads them. The lines of a pending page between
 * them keep their numbers and are held by none. Ranking (ranked_orders) leaves
 * a run's orders following one another, for no line is read between two of them. */
static litryn_result exact_rows(capture *b, const litryn_text_display_view *d,
                                litryn_page_rows **out)
{
    size_t runs = 0;
    for (size_t p = 0; p < d->page_count; ++p)
    {
        const litryn_page_line_boxes *chunk = exact_boxes(d, p);
        runs += chunk ? litryn_page_line_boxes_runs(chunk) : 0;
    }
    litryn_page_rows *rows = NULL;
    TRY(litryn_page_rows_create(b->allocator, d->page_count, runs, &rows));
    litryn_result r = LITRYN_OK;
    for (size_t p = 0; r == LITRYN_OK && p < d->page_count; ++p)
    {
        const litryn_page_line_boxes *chunk = exact_boxes(d, p);
        const litryn_text_display_page_lines *at = &d->page_lines[p];
        const size_t lines = litryn_text_display_page_at(d, p).line_count;
        if (!chunk && lines && at->first_line < d->exact_lines)
        {
            r = litryn_page_rows_pass(rows, p, lines);
        }
        runs = chunk ? litryn_page_line_boxes_runs(chunk) : 0;
        for (size_t k = 0; r == LITRYN_OK && k < runs; ++k)
        {
            const litryn_line_run run = litryn_page_line_boxes_run(chunk, k);
            const size_t order = d->ranked_orders ? d->ranked_orders[at->first_line + run.first]
                                                  : at->from[run.flow].order + run.order;
            r = litryn_page_rows_add(rows, p, &run, 0, order, run.frame);
        }
    }
    r = r == LITRYN_OK ? litryn_page_rows_end(rows) : r;
    if (r != LITRYN_OK)
    {
        litryn_page_rows_drop(rows);
        return r;
    }
    *out = rows;
    return LITRYN_OK;
}

static litryn_result build(capture *b, const litryn_text_display_view *d,
                           const litryn_evaluated_snapshot *s, const litryn_inspection_reuse *reuse,
                           litryn_native_inspection **out)
{
    litryn_text_display_reader d_read = litryn_text_display_read(d);
    litryn_content_cursor placed = {0};
    for (size_t i = 0; i < s->component_count; ++i)
    {
        const litryn_content_component x =
            litryn_content_component_at(s->records.chunks, &placed, i);
        const litryn_inspection_component c = {x.parent, x.end};
        TRY(litryn_capture_append(b, &b->components, &c, 1));
    }
    size_t gap_cursor = 0;
    for (size_t line_id = 0; line_id < d->exact_lines; ++line_id)
    {
        TRY(charge(b));
        TRY(place_bands(b, d, line_id));
        const size_t on = litryn_text_display_reader_page(&d_read, line_id);
        if (!litryn_text_display_page_exact(d, on))
        {
            /* A pending page has no records and gets no regions, its gaps' and bands' included
             * (PUBLISHING "Pending pages"): none of its lines is read. */
            const litryn_glyph_geometry_page past = litryn_text_display_page_at(d, on);
            line_id = past.first_line + past.line_count - 1;
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line <=
                    line_id)
            {
                ++gap_cursor;
            }
            while (b->band_next < b->band_count && b->bands[b->band_next].line <= line_id)
            {
                ++b->band_next;
            }
            continue;
        }
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        b->flow = physical->flow;
        /* A page holding a band is built: the last capture's need not have it. */
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, physical->page);
        const bool banded = b->band_next < b->band_count &&
                            b->bands[b->band_next].line < page.first_line + page.line_count;
        if (reuse && reuse->pages[physical->page] != SIZE_MAX && line_id == page.first_line &&
            !banded)
        {
            TRY(copy_regions(b, d, reuse, physical->page));
            const size_t end = line_id + page.line_count;
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line <
                    end)
            {
                ++gap_cursor;
            }
            line_id = end - 1;
            continue;
        }
        /* A line proved moved from the last display passes its regions on. */
        if (reuse && reuse->lines && reuse->lines[line_id].from != SIZE_MAX)
        {
            bool passed = false;
            TRY(pass_regions(b, d, reuse, line_id, &passed));
            if (passed)
            {
                if (reuse->passed)
                {
                    reuse->passed[line_id] |= 1u;
                }
                continue;
            }
        }
        if (reuse && reuse->made_lines)
        {
            ++*reuse->made_lines;
        }
        if (physical->turned)
        {
            /* A line on a path or in a turned table cell: its regions
             * are outlines, each cluster's first its unturned cell turned with its glyphs
             * (litryn_glyph_turn) and bounded outward by a unit past its four corners, then its
             * glyphs' turned outlines, all with the contributors and edit target an upright
             * cell's would have (an outline, as a turned cell is no part of its line's unturned
             * box), then its empty body's caret (caret_region). A cluster with no glyph has no
             * turn and no region; a line with none holds a blank region granting nothing, so every
             * line has a region. */
            size_t regions = 0;
            while (
                b->gaps && gap_cursor < b->gaps->placements.length &&
                ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line ==
                    line_id)
            {
                ++gap_cursor;
            }
            size_t turned_line = SIZE_MAX;
            size_t turned_target = SIZE_MAX;
            int64_t turned_left = 0;
            for (size_t i = physical->first_cluster;
                 i < physical->first_cluster + physical->cluster_count; ++i)
            {
                TRY(charge(b));
                const litryn_text_display_page_records *records =
                    litryn_text_display_records_at(d, physical->page);
                const litryn_text_display_cluster c =
                    litryn_inspection_cluster(d, records, physical, i);
                const litryn_glyph_geometry_cluster *g = &c.geometry;
                litryn_glyph_turn turn;
                if (g->suppressed || g->display_empty ||
                    !litryn_text_display_cluster_turn(records, &c, &turn))
                {
                    continue;
                }
                bool ordinary = false, generated = false;
                for (size_t j = c.first_mapping; j < c.first_mapping + c.mapping_count; ++j)
                {
                    generated |= litryn_text_display_mapping(d, j).origin !=
                                 LITRYN_LINE_DISCRETIONARY_ORIGINAL;
                }
                if (generated)
                {
                    b->scratch.length = 0;
                    b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
                    b->edit_target = 0;
                    ordinary = true;
                }
                else
                {
                    TRY(contributors(b, s, c.logical_start, c.logical_length, &ordinary));
                }
                int64_t axes[4];
                int64_t box[4];
                memcpy(axes, turn.axes, sizeof(axes));
                /* Inline maths with breaks: as unturned below, its last piece on the line its one
                 * cell's outline, from its first piece there (native_edit_capture.c). */
                int64_t left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
                int64_t right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start;
                const bool edited = b->edit_state == LITRYN_INSPECTION_EDIT_TARGET && b->targets &&
                                    b->edit_target < litryn_forward_target_count(b->targets);
                const litryn_forward_target held =
                    edited ? litryn_forward_target_at(b->targets, &b->near, b->edit_target)
                           : (litryn_forward_target){0};
                const litryn_forward_target *object = edited ? &held : NULL;
                const bool more =
                    object && piece_continues(records, physical, i, &c,
                                              object->logical_start + object->logical_length);
                bool pieces = false;
                TRY(piece_regions(b, s, &c, physical,
                                  (litryn_inspection_region){
                                      .page = g->page,
                                      .line = g->line,
                                      .cluster = i,
                                      .kind = LITRYN_INSPECTION_OUTLINE,
                                      .ordinary = ordinary,
                                      .layout_generated = generated,
                                  },
                                  &turn, physical->block_start, physical->block_end, &pieces));
                if (pieces)
                {
                    ++regions;
                    continue;
                }
                const bool merged = turned_piece(b, &c, g->line, left, more, &turned_line,
                                                 &turned_target, &turned_left);
                TRY(litryn_turn_bounds(axes, turn.place, turn.anchor,
                                       merged ? turned_left : g->inline_start,
                                       physical->block_start, merged ? right : g->inline_end,
                                       physical->block_end, box));
                litryn_inspection_region r = {.left = box[0],
                                              .right = box[2],
                                              .top = box[1],
                                              .bottom = box[3],
                                              .page = g->page,
                                              .line = g->line,
                                              .cluster = i,
                                              .kind = LITRYN_INSPECTION_OUTLINE,
                                              .ordinary = ordinary,
                                              .layout_generated = generated,
                                              .direct_source =
                                                  direct_source(b, b->edit_state, b->edit_target),
                                              .edit_state = b->edit_state,
                                              .edit_target = b->edit_target};
                TRY(region(b, r));
                ++regions;
                for (size_t j = g->first_glyph; j < g->first_glyph + g->glyph_count; ++j)
                {
                    TRY(charge(b));
                    litryn_inspection_outline o;
                    TRY(outline_at(b, d, line_id, j, &o));
                    if (o.empty)
                    {
                        continue;
                    }
                    r.left = o.left;
                    r.top = o.top;
                    r.right = o.right;
                    r.bottom = o.bottom;
                    TRY(region(b, r));
                }
            }
            const litryn_text_paragraph p_at =
                physical->paragraph < s->paragraph_count
                    ? litryn_text_paragraph_get(&s->records, physical->paragraph)
                    : (litryn_text_paragraph){0};
            const litryn_text_paragraph *p = p_at.record ? &p_at : NULL;
            litryn_text_line_end end;
            if (p &&
                (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY ||
                 litryn_text_paragraph_caret_line(p, physical->logical_start,
                                                  physical->logical_length)) &&
                litryn_text_display_line_end(d, line_id, &end))
            {
                TRY(caret_region(b, d, s, line_id, &end));
                ++regions;
            }
            if (!regions)
            {
                /* One unit high across its box, at its own top within the box: a turned cell's
                 * line box is its column, whose upright text a blank region over it would hide. */
                const litryn_line_box box = litryn_text_display_read_box(&d_read, line_id, false);
                const litryn_i64 top = physical->block_start < box.top ? box.top
                                       : physical->block_start >= box.bottom
                                           ? box.bottom - 1
                                           : physical->block_start;
                b->scratch.length = 0;
                TRY(region(b,
                           (litryn_inspection_region){.left = box.left,
                                                      .right = box.right,
                                                      .top = top,
                                                      .bottom = top + 1,
                                                      .page = narrow(b, physical->page),
                                                      .line = narrow(b, line_id),
                                                      .cluster = SIZE_MAX,
                                                      .kind = LITRYN_INSPECTION_BLANK,
                                                      .ordinary = true,
                                                      .edit_state = LITRYN_INSPECTION_EDIT_NONE}));
            }
            continue;
        }
        if (physical->paragraph >= s->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_paragraph p_at =
            litryn_text_paragraph_get(&s->records, physical->paragraph);
        const litryn_text_paragraph *p = &p_at;
        /* A free anchor occupies no text space. A blank hit region for it would
         * obscure the first writing line at precisely the same height. */
        if (p->record->kind == LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY &&
            !(p->record->object && p->record->edge == LITRYN_TEXT_EDGE_FREE))
        {
            if (physical->cluster_count || physical->glyph_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(caret_region(b, d, s, line_id, NULL));
        }
        /* An empty composed hard line has a real native line box but no glyph.
         * Its adjoining break supplies provenance; geometry alone grants nothing. */
        if (p->record->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY &&
            !physical->logical_length && !physical->cluster_count && p->logical_length)
        {
            size_t at = physical->logical_start;
            if (at < p->logical_start || at > p->logical_start + p->logical_length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t origin = at < p->logical_start + p->logical_length ? at : at - 1;
            litryn_text_cursor held = {0};
            if (litryn_text_byte_at(&s->records, &held, origin) != '\n')
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            bool ordinary;
            TRY(contributors(b, s, origin, 1, &ordinary));
            litryn_inspection_region r = {
                .left = d->framed ? litryn_text_display_read_box(&d_read, line_id, false).left
                                  : d->page_boxes[physical->page].body_left,
                .right = d->framed ? litryn_text_display_read_box(&d_read, line_id, false).right
                                   : d->page_boxes[physical->page].body_right,
                .top = boxed_top(d, line_id, physical->block_start),
                .bottom = physical->block_end,
                .page = narrow(b, physical->page),
                .line = narrow(b, line_id),
                .cluster = SIZE_MAX,
                .kind = LITRYN_INSPECTION_BLANK,
                .ordinary = ordinary,
                .direct_source = direct_source(b, b->edit_state, b->edit_target),
                .edit_state = b->edit_state,
                .edit_target = b->edit_target};
            TRY(region(b, r));
        }
        /* The inline maths broken into pieces being gathered on this line: its target and left. */
        size_t piece_line = SIZE_MAX;
        size_t piece_target = SIZE_MAX;
        int64_t piece_left = 0;
        for (size_t i = physical->first_cluster;
             i < physical->first_cluster + physical->cluster_count; ++i)
        {
            TRY(charge(b));
            const litryn_text_display_page_records *records =
                litryn_text_display_records_at(d, physical->page);
            const litryn_text_display_cluster c_value =
                litryn_inspection_cluster(d, records, physical, i);
            const litryn_text_display_cluster *c = &c_value;
            const litryn_glyph_geometry_cluster *g = &c->geometry;
            if (g->suppressed || g->display_empty)
            {
                continue;
            }
            const litryn_glyph_geometry_line line_value =
                litryn_text_display_read_line(&d_read, g->line);
            const litryn_glyph_geometry_line *line = &line_value;
            bool ordinary = false, generated = false;
            for (size_t j = c->first_mapping; j < c->first_mapping + c->mapping_count; ++j)
            {
                generated |=
                    litryn_text_display_mapping(d, j).origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL;
            }
            if (generated)
            {
                b->scratch.length = 0;
                b->edit_state = LITRYN_INSPECTION_EDIT_NONE;
                b->edit_target = 0;
                ordinary = true;
            }
            else
            {
                TRY(contributors(b, s, c->logical_start, c->logical_length, &ordinary));
            }
            litryn_inspection_region r = {
                .left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end,
                .right = g->inline_start < g->inline_end ? g->inline_end : g->inline_start,
                .top = boxed_top(d, g->line, line->block_start),
                .bottom = boxed_bottom(d, g->line, line->block_end),
                .page = g->page,
                .line = g->line,
                .cluster = i,
                .kind = LITRYN_INSPECTION_CELL,
                .ordinary = ordinary,
                .layout_generated = generated,
                .direct_source = direct_source(b, b->edit_state, b->edit_target),
                .edit_state = b->edit_state,
                .edit_target = b->edit_target};
            bool pieces = false;
            TRY(piece_regions(b, s, c, line, r, NULL, r.top, r.bottom, &pieces));
            if (pieces)
            {
                continue;
            }
            /* Inline maths with breaks (math_parse.h): its clusters on each line are one cell
             * from the first of them there, its own cell where it ends and a continuation cell
             * on an earlier line (native_edit_capture.c), and so is its region. */
            bool whole_object = false;
            if (b->edit_state == LITRYN_INSPECTION_EDIT_TARGET && b->targets &&
                b->edit_target < litryn_forward_target_count(b->targets))
            {
                const litryn_forward_target held =
                    litryn_forward_target_at(b->targets, &b->near, b->edit_target);
                const litryn_forward_target *t = &held;
                whole_object = t->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                               c->logical_start == t->logical_start &&
                               c->logical_length == t->logical_length;
                if (t->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                    c->logical_length < t->logical_length)
                {
                    if (piece_line != g->line || piece_target != b->edit_target)
                    {
                        piece_line = g->line;
                        piece_target = b->edit_target;
                        piece_left = r.left;
                    }
                    if (!piece_continues(records, physical, i, c,
                                         t->logical_start + t->logical_length))
                    {
                        r.left = piece_left;
                        piece_line = SIZE_MAX;
                    }
                }
            }
            TRY(region_kept(b, r, whole_object));
            r.left = g->inline_start < g->inline_end ? g->inline_start : g->inline_end;
            for (size_t j = g->first_glyph; j < g->first_glyph + g->glyph_count; ++j)
            {
                TRY(charge(b));
                litryn_inspection_outline o;
                TRY(outline_at(b, d, g->line, j, &o));
                if (o.empty)
                {
                    continue;
                }
                r.left = o.left;
                r.top = o.top;
                r.right = o.right;
                r.bottom = o.bottom;
                r.kind = LITRYN_INSPECTION_OUTLINE;
                TRY(region(b, r));
            }
        }
        if (physical->cluster_count &&
            litryn_text_paragraph_caret_line(p, physical->logical_start, physical->logical_length))
        {
            TRY(caret_region(b, d, s, line_id, NULL));
        }
        while (b->gaps && gap_cursor < b->gaps->placements.length &&
               ((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor].line ==
                   line_id)
        {
            TRY(charge(b));
            const litryn_native_gap_placement *g =
                &((const litryn_native_gap_placement *)b->gaps->placements.data)[gap_cursor++];
            if (g->left == g->right)
            {
                continue;
            }
            b->scratch.length = 0;
            TRY(litryn_capture_append(b, &b->scratch, &g->component, 1));
            litryn_inspection_region r = {.left = g->left,
                                          .right = g->right,
                                          .top = g->top,
                                          .bottom = g->bottom,
                                          .page = narrow(b, g->page),
                                          .line = narrow(b, g->line),
                                          .cluster = SIZE_MAX,
                                          .kind = LITRYN_INSPECTION_GAP,
                                          .edit_state = LITRYN_INSPECTION_EDIT_TARGET,
                                          .edit_target = g->target};
            TRY(region(b, r));
        }
    }
    TRY(place_bands(b, d, d->exact_lines));
    for (size_t k = b->band_next; k < b->band_count; ++k)
    {
        if (d->exact_lines == d->line_count || b->bands[k].line >= d->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A band on no line. */
        }
    }
    TRY(litryn_capture_flush(b));
    TRY(litryn_capture_compact(b));
    /* The exact lines' rows, which the inspection holds, and the editing index with it. */
    litryn_page_rows *rows = NULL;
    TRY(d->framed ? exact_rows(b, d, &rows) : LITRYN_OK);
    litryn_inspection_descriptors q = {
        .identity = {d->publication, d->resource_namespace, s->identity.evaluation,
                     s->identity.source_id.value, s->identity.revision, s->identity.source_length},
        .pages = d->page_count,
        .page_boxes = d->page_boxes,
        .framed = d->framed,
        .rows = rows,
        /* Those through the last exact page; a pending page's among them are not held. */
        .lines = d->exact_lines,
        .clusters = d->exact_clusters,
        .components = b->components.data,
        .component_count = b->components.length,
        .region_count = b->region_base,
        .contributor_count = b->contributor_base,
        .edit_target_count = b->targets ? litryn_forward_target_count(b->targets) : 0};
    litryn_inspection_limits limits = b->limits;
    litryn_result made =
        b->storage >= limits.storage_bytes || b->too_wide ? LITRYN_ERROR_LIMIT : LITRYN_OK;
    limits.storage_bytes -= made == LITRYN_OK ? b->storage : 0;
    /* The inspection references the page chunks, the last capture's shared ones among them; the
     * capture's own references go when it ends. */
    made = made == LITRYN_OK ? litryn_native_inspection_assemble(b->allocator, &q, b->segments.data,
                                                                 b->sources.data, b->from.data,
                                                                 b->segments.length, limits, out)
                             : made;
    litryn_page_rows_drop(rows);
    return made;
}

litryn_result litryn_inspection_passing_lines(const litryn_inspection_reuse *reuse, bool *passes,
                                              size_t line_count)
{
    if (!reuse || !reuse->display || !passes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    TRY(litryn_text_display_get(reuse->display, &d));
    if (line_count != d.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memset(passes, 0, line_count * sizeof(bool));
    if (!reuse->lines || !reuse->previous_display || !reuse->inspection)
    {
        return LITRYN_OK;
    }
    litryn_text_display_view o;
    litryn_inspection_view in;
    litryn_inspection_work work;
    TRY(litryn_text_display_get(reuse->previous_display, &o));
    TRY(litryn_native_inspection_get(reuse->inspection, &in, &work));
    passing_hint hint = {0};
    for (size_t p = 0; p < d.exact_pages; ++p)
    {
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&d, p);
        const size_t past = page.first_line + page.line_count;
        for (size_t li = page.first_line; li < past && litryn_text_display_page_exact(&d, p); ++li)
        {
            litryn_inspection_segment g;
            size_t from;
            size_t at;
            size_t end;
            if (reuse->lines[li].from != SIZE_MAX)
            {
                TRY(line_passing(NULL, &d, &o, &in, reuse, li, &hint, &g, &from, &at, &end,
                                 &passes[li]));
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_inspection_capture_bands(
    litryn_allocator a, litryn_record_store records, const litryn_render_frame *frame,
    const litryn_inspection_outline *outlines, size_t count, const litryn_vector *outline_lines,
    const litryn_forward_targets *targets, const litryn_native_gap_placements *gaps,
    const litryn_inspection_reuse *reuse, const litryn_inspection_band *bands, size_t band_count,
    litryn_inspection_limits limits, litryn_native_inspection **out, size_t *capture_visits)
{
    if (!out || !frame || (!outlines && count) || !limits.records || !limits.storage_bytes ||
        !limits.query_visits || (band_count && !bands))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    litryn_text_near near = {0};
    s.records.near = &near; /* Its lines read their paragraphs in order. */
    if ((reuse &&
         (!reuse->pages || !reuse->bases || !reuse->previous_bases || !reuse->previous_display ||
          !reuse->inspection || reuse->display != litryn_render_frame_display(frame))) ||
        (gaps && (!targets || gaps->frame != frame)) ||
        (outline_lines ? count > d.draw_count || outline_lines->length != d.exact_lines ||
                             outline_lines->element_size != sizeof(litryn_u32)
                       : count != d.draw_count) ||
        (targets && (targets->view != litryn_render_frame_semantics(frame) ||
                     targets->mapping_count != s.mapping_count)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool share = litryn_allocator_is_valid(records.allocator);
    capture b = {.allocator = a,
                 .records = {share ? records.allocator : a, records.ids},
                 .share = share,
                 .limits = limits,
                 .targets = targets,
                 .gaps = gaps,
                 .bands = bands,
                 .band_count = band_count,
                 .staged_cluster = SIZE_MAX,
                 .outlines = outlines,
                 .outline_count = count,
                 .outline_lines = outline_lines ? outline_lines->data : NULL,
                 .lines_held = outline_lines != NULL};
    /* Building visits each cluster, draw, mapping and component a bounded number of times, so its
     * budget grows with them (DEVELOPMENT "No artificial limits"); one query's bound alone would
     * refuse a large story. */
    size_t inputs = 1;
    const size_t counts[] = {d.cluster_count, d.draw_count, s.mapping_count, s.component_count};
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i)
    {
        inputs = counts[i] > SIZE_MAX - inputs ? SIZE_MAX : inputs + counts[i];
    }
    const size_t scaled = inputs > SIZE_MAX / 64 ? SIZE_MAX : inputs * 64;
    b.construction = scaled > limits.query_visits ? scaled : limits.query_visits;
    TRY(litryn_vector_init(&b.regions, a, sizeof(litryn_inspection_region),
                           _Alignof(litryn_inspection_region)));
    TRY(litryn_vector_init(&b.contributors, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.components, a, sizeof(litryn_inspection_component),
                           _Alignof(litryn_inspection_component)));
    TRY(litryn_vector_init(&b.scratch, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.kept, a, sizeof(litryn_record_kept), _Alignof(litryn_record_kept)));
    TRY(litryn_vector_init(&b.segments, a, sizeof(litryn_inspection_segment),
                           _Alignof(litryn_inspection_segment)));
    TRY(litryn_vector_init(&b.built, a, sizeof(const litryn_inspection_chunk *),
                           _Alignof(const litryn_inspection_chunk *)));
    TRY(litryn_vector_init(&b.sources, a, sizeof(const litryn_native_inspection *),
                           _Alignof(const litryn_native_inspection *)));
    TRY(litryn_vector_init(&b.from, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.small, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.retained, a, sizeof(const litryn_inspection_chunk *),
                           _Alignof(const litryn_inspection_chunk *)));
    TRY(litryn_cluster_cuts_init(&b.cuts, a, &s, targets));
    const litryn_result status = build(&b, &d, &s, reuse, out);
    litryn_cluster_cuts_destroy(&b.cuts);
    litryn_vector_destroy(&b.small);
    litryn_vector_destroy(&b.retained);
    if (status == LITRYN_OK && reuse && reuse->copied_regions)
    {
        *reuse->copied_regions += b.copied_regions;
    }
    const litryn_inspection_chunk *const *built = b.built.data;
    for (size_t i = 0; i < b.built.length; ++i)
    {
        litryn_inspection_chunk_release(built[i]);
    }
    litryn_vector_destroy(&b.built);
    litryn_vector_destroy(&b.segments);
    litryn_vector_destroy(&b.sources);
    litryn_vector_destroy(&b.from);
    litryn_vector_destroy(&b.regions);
    litryn_vector_destroy(&b.contributors);
    litryn_vector_destroy(&b.components);
    litryn_vector_destroy(&b.scratch);
    litryn_vector_destroy(&b.kept);
    if (status == LITRYN_OK && capture_visits)
    {
        *capture_visits = b.visits;
    }
    return status;
}
