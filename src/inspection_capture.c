#include "inspection_capture_internal.h"
#include "turn_map.h"
#include <stdint.h>
#include <string.h>

/* Line `line` is built next: *built, where the list of those has it next. */
static litryn_result line_begin(capture *b, size_t line, const litryn_glyph_geometry_line *at,
                                bool *built)
{
    const litryn_inspection_line *next = (const litryn_inspection_line *)b->lines->data;
    *built = b->line_next < b->lines->length && next[b->line_next].line == line;
    if (!*built)
    {
        return LITRYN_OK;
    }
    b->draw_first = at->first_glyph;
    b->draw_end = at->first_glyph + at->glyph_count;
    b->draw_outline = next[b->line_next].outline;
    ++b->line_next;
    return b->draw_outline <= b->outlines->length &&
                   at->glyph_count <= b->outlines->length - b->draw_outline
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The outline of draw `draw` of the line being built. */
static litryn_result outline_at(const capture *b, size_t draw, litryn_inspection_outline *out)
{
    if (draw < b->draw_first || draw >= b->draw_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_inspection_outline *)
                b->outlines->data)[b->draw_outline + (draw - b->draw_first)];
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
    litryn_text_cursor chunk = b->mapped.chunk;
    size_t probes = 0;
    const size_t lo = litryn_text_item_search(&s->records, &chunk, LITRYN_TEXT_ITEM_ENDS_PAST,
                                              start, b->item, &probes);
    b->item = lo;
    b->mapped.chunk = chunk;
    while (probes--)
    {
        TRY(charge(b));
    }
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
            const litryn_evaluated_mapping mapping = litryn_evaluated_mapping_at(s, &b->mapped, j);
            const litryn_evaluated_mapping *m = &mapping;
            const size_t component = m->placed.component;
            if (!m->source.logical_length || m->source.logical_start >= end ||
                m->source.logical_start + m->source.logical_length <= start)
            {
                continue;
            }
            const size_t held =
                b->targets ? litryn_forward_mapping_target(b->targets, &b->near, j) : SIZE_MAX;
            const size_t target = held != SIZE_MAX ? held : 0;
            const litryn_inspection_edit_state edit =
                held != SIZE_MAX ? LITRYN_INSPECTION_EDIT_TARGET
                                 : litryn_inspection_words_given(s, &b->mapped, m);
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

/* A line's bottom in its framed box: a list's marker, which takes no extent, reaches below its
 * column where the line it marks, the column's last, is lower. */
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

/* The first of an inspection's segments on page `page` or after it: they are in page order. */
static litryn_result page_segment(const litryn_native_inspection *in, size_t segments, size_t page,
                                  size_t *visits, size_t limit, size_t *out)
{
    size_t lo = 0;
    size_t hi = segments;
    while (lo < hi)
    {
        if (*visits == limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++*visits;
        const size_t mid = lo + (hi - lo) / 2;
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(in, mid, &g));
        if (g.page < page)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    *out = lo;
    return LITRYN_OK;
}

/* Where the last line found its regions in the last inspection (line_place): the next line's
 * usually start where they end. */
typedef struct line_regions
{
    bool found;
    size_t line, segment, end;
    size_t page, first; /* Page zero starts at segment zero. */
    litryn_inspection_segment g;
} line_regions;

/* The regions of the last display's line ml, on its page `page`, in the last inspection `in` of
 * `segments` segments: *last, from region *at of its segment; not found, *last says so. `whole`
 * false: they go on in the next segment. *run, where *ran, is the chunk's row of the line. */
static litryn_result regions_of(const litryn_native_inspection *in, size_t segments, size_t ml,
                                size_t page, size_t *visits, line_regions *last, size_t *at,
                                litryn_inspection_line_run *run, bool *ran, bool *whole)
{
    *whole = true;
    if (last->found && last->line + 1 == ml && last->end == last->g.region_count &&
        last->segment + 1 < segments)
    {
        /* The next line can begin in the next segment, even on the next page. */
        ++*visits;
        ++last->segment;
        TRY(litryn_native_inspection_segment(in, last->segment, &last->g));
        last->end = 0;
    }
    if (last->found && last->line + 1 == ml && last->g.page == page &&
        last->end < last->g.region_count &&
        litryn_inspection_segment_line(&last->g, last->end) == ml)
    {
        *at = last->end;
    }
    else
    {
        if (page != last->page)
        {
            TRY(page_segment(in, segments, page, visits, SIZE_MAX, &last->first));
            last->page = page;
        }
        last->found = false;
        for (size_t k = last->first; k < segments && !last->found; ++k)
        {
            TRY(litryn_native_inspection_segment(in, k, &last->g));
            if (last->g.page != page)
            {
                break;
            }
            size_t lo = 0;
            size_t hi = last->g.region_count;
            while (lo < hi)
            {
                ++*visits;
                const size_t mid = lo + (hi - lo) / 2;
                if (litryn_inspection_segment_line(&last->g, mid) < ml)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            *at = lo;
            last->segment = k;
            last->found =
                lo < last->g.region_count && litryn_inspection_segment_line(&last->g, lo) == ml;
        }
    }
    if (!last->found)
    {
        return LITRYN_OK;
    }
    last->line = ml;
    last->end = line_end(&last->g, *at, ml, run, ran);
    if (last->end == last->g.region_count && last->segment + 1 < segments)
    {
        litryn_inspection_segment next;
        TRY(litryn_native_inspection_segment(in, last->segment + 1, &next));
        *whole = next.page != page || !next.region_count ||
                 litryn_inspection_segment_line(&next, 0) != ml;
    }
    return LITRYN_OK;
}

/* Where the regions of the line m is moved from, on page `page` of the last display, are in the
 * last inspection, put in m when they pass on (litryn_inspection_lines_built). */
static litryn_result line_place(const litryn_native_inspection *in, size_t segments, size_t page,
                                litryn_line_move *m, line_regions *last, size_t *visits)
{
    litryn_inspection_line_run run = {0};
    bool ran = false;
    bool whole = false;
    size_t at = 0;
    TRY(regions_of(in, segments, m->from, page, visits, last, &at, &run, &ran, &whole));
    /* A line across two parts of its page (litryn_inspection_limits.part_regions) is built. */
    if (!last->found || !whole)
    {
        return LITRYN_OK;
    }
    const unsigned passable =
        1u << (unsigned)LITRYN_INSPECTION_CELL | 1u << (unsigned)LITRYN_INSPECTION_OUTLINE;
    const bool targets = m->move.known & 1u << LITRYN_MOVE_TARGET;
    const bool components = m->move.known & 1u << LITRYN_MOVE_COMPONENT;
    bool passes = !ran || (!(run.kinds & ~passable) && (!run.targets || targets) &&
                           (!run.contributors || components));
    for (size_t i = at; !ran && passes && i < last->end; ++i)
    {
        ++*visits;
        const litryn_inspection_chunk_region *r = &last->g.regions[i];
        passes = (1u << (r->kind & 7u) & passable) &&
                 ((unsigned)r->kind >> 3 != (unsigned)LITRYN_INSPECTION_EDIT_TARGET || targets) &&
                 (!r->contributor_count || components);
    }
    if (passes)
    {
        m->segment = last->segment;
        m->first = at;
        m->end = last->end;
    }
    return LITRYN_OK;
}

static litryn_result lines_built(const litryn_text_display *display,
                                 const litryn_inspection_reuse *reuse, litryn_vector *out,
                                 size_t *visits)
{
    litryn_text_display_view d;
    litryn_text_display_view o = {0};
    litryn_inspection_view in = {0};
    TRY(litryn_text_display_get(display, &d));
    if (reuse)
    {
        litryn_inspection_work work;
        TRY(litryn_text_display_get(reuse->previous_display, &o));
        TRY(litryn_native_inspection_get(reuse->inspection, &in, &work));
    }
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    line_regions last = {0};
    size_t run = 0;
    size_t alone = 0;
    size_t outlines = 0;
    for (size_t p = 0; p < d.exact_pages; ++p)
    {
        if (!litryn_text_display_page_exact(&d, p) ||
            (reuse && litryn_page_moves_run(reuse->moves, &run, p)))
        {
            continue;
        }
        litryn_line_move *moves = reuse ? litryn_page_moves_lines(reuse->moves, &alone, p) : NULL;
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&d, p);
        for (size_t k = 0; k < page.line_count; ++k)
        {
            if (moves && moves[k].from != SIZE_MAX)
            {
                if (moves[k].from >= o.exact_lines)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                TRY(line_place(reuse->inspection, in.segment_count,
                               litryn_text_display_line_page(&o, moves[k].from), &moves[k], &last,
                               visits));
                if (moves[k].segment != SIZE_MAX)
                {
                    continue;
                }
            }
            const litryn_inspection_line built = {page.first_line + k, outlines};
            TRY(litryn_vector_append(out, &built, 1));
            outlines += litryn_text_display_read_line(&d_read, built.line).glyph_count;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_inspection_lines_built(litryn_allocator a, const litryn_text_display *display,
                                            const litryn_inspection_reuse *reuse,
                                            litryn_vector *out, size_t *visits)
{
    if (!display || !out || !visits ||
        (reuse && (reuse->display != display || !reuse->previous_display || !reuse->moves ||
                   !reuse->inspection)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_vector){0};
    TRY(litryn_vector_init(out, a, sizeof(litryn_inspection_line),
                           _Alignof(litryn_inspection_line)));
    const litryn_result r = lines_built(display, reuse, out, visits);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(out);
    }
    return r;
}

/* Line li, on page `page`, moved from line m->from of the last display: its regions are that
 * line's of the last capture (m->segment), each moved by the two lines' differences (cluster, line,
 * positions) and the proof's (edit target, contributor components). They join the pending run when
 * they follow it in the same chunk moved by the same differences, else start one (emit_run). A
 * line that holds no target, or no component, joins whatever moved those of the others. */
static litryn_result pass_regions(capture *b, const litryn_glyph_geometry_line *line, size_t li,
                                  const litryn_line_move *m)
{
    if (m->from >= b->was.exact_lines || m->segment >= b->held.segment_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t dl = li - m->from;
    const size_t dc =
        line->first_cluster - litryn_text_display_line_at(&b->was, m->from).first_cluster;
    const litryn_text_move move = {
        .known = m->move.known & (1u << LITRYN_MOVE_COMPONENT | 1u << LITRYN_MOVE_TARGET),
        .by = {[LITRYN_MOVE_COMPONENT] = m->move.by[LITRYN_MOVE_COMPONENT],
               [LITRYN_MOVE_TARGET] = m->move.by[LITRYN_MOVE_TARGET]}};
    litryn_text_move joined = b->run_move;
    /* Consecutive lines of the same source segment already have its complete placement. */
    if (b->pending && b->run_from == m->segment && b->run_end == m->first &&
        b->run_page == line->page && b->run_line == dl && b->run_cluster == dc &&
        b->run_x == m->inline_by && b->run_y == m->block_by &&
        litryn_text_move_join(&joined, &move))
    {
        b->run_move = joined;
        b->run_end = m->end;
        ++b->run_lines;
        return LITRYN_OK;
    }
    TRY(litryn_capture_flush(b)); /* The page so far and any other run, in order before this one. */
    TRY(charge(b));
    TRY(litryn_native_inspection_segment(b->reuse->inspection, m->segment, &b->run_source));
    b->pending = true;
    b->run_from = m->segment;
    b->run_first = m->first;
    b->run_end = m->end;
    b->run_lines = 1;
    b->run_page = line->page;
    b->run_line = dl;
    b->run_cluster = dc;
    b->run_move = move;
    b->run_x = m->inline_by;
    b->run_y = m->block_by;
    return LITRYN_OK;
}

/* Page p's regions from its page of the last capture, each number moved with its line's flow. Each
 * of that page's segments (one of each flow, or several where lines moved onto it) passes on.
 * Contiguous pages in a run also have contiguous segments. Only the first needs a search. */
static litryn_result pass_page(capture *b, const litryn_text_display_view *d,
                               const litryn_page_run *run, size_t p, size_t *next)
{
    if (p >= b->was.page_count || p >= b->held.pages)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_inspection *in = b->reuse->inspection;
    const litryn_glyph_geometry_page was = litryn_text_display_page_at(&b->was, p);
    const litryn_glyph_geometry_page now = litryn_text_display_page_at(d, p);
    size_t k = *next;
    if (p && p == run->first)
    {
        TRY(page_segment(in, b->held.segment_count, p, &b->visits, b->construction, &k));
    }
    for (; k < b->held.segment_count; ++k)
    {
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(in, k, &g));
        if (g.page != p)
        {
            break;
        }
        const litryn_text_move *move =
            litryn_page_run_move(run, &b->was, p, g.line + g.extent.min_line);
        if (!move)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_capture_pass_segment(b, &g, k, &was, &now, move->by[LITRYN_MOVE_COMPONENT],
                                        move->by[LITRYN_MOVE_TARGET]));
    }
    *next = k;
    return LITRYN_OK;
}

/* The next gap, when it stands before line `end`, else NULL. */
static const litryn_native_gap_placement *gap_before(const capture *b, size_t end)
{
    const litryn_native_gap_placement *gaps =
        b->gaps && b->gap_next < b->gaps->placements.length ? b->gaps->placements.data : NULL;
    return gaps && gaps[b->gap_next].line < end ? &gaps[b->gap_next] : NULL;
}

/* The next band, likewise. */
static const litryn_inspection_band *band_before(const capture *b, size_t end)
{
    const litryn_inspection_band *bands =
        b->bands && b->band_next < b->bands->length ? b->bands->data : NULL;
    return bands && bands[b->band_next].line < end ? &bands[b->band_next] : NULL;
}

/* Every line before `end` has its regions, or gets none: so have its gaps and bands. */
static void lines_past(capture *b, size_t end)
{
    while (gap_before(b, end))
    {
        ++b->gap_next;
    }
    while (band_before(b, end))
    {
        ++b->band_next;
    }
}

/* The bands on lines before `end` not yet placed: each after its line's other regions (cells are
 * read in cluster order, a band read as no cluster), blank, across its line's column, read-only
 * and generated paint. */
static litryn_result place_bands(capture *b, const litryn_text_display_view *d, size_t end)
{
    for (const litryn_inspection_band *band; (band = band_before(b, end)); ++b->band_next)
    {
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
        if (b->band_next + 1 < b->bands->length && band[1].line < band->line)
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
    size_t target = b->targets
                        ? litryn_forward_paragraph_target(b->targets, &b->near, physical.paragraph)
                        : SIZE_MAX;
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
    litryn_inspection_region r = {
        .left = (d->framed ? litryn_text_display_line_box(d, line_id).left
                           : d->page_boxes[physical.page].body_left),
        .right = (d->framed ? litryn_text_display_line_box(d, line_id).right
                            : d->page_boxes[physical.page].body_right),
        .top = litryn_inspection_line_top(d, line_id, physical.block_start),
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

/* The components, and the regions of every exact line, in page chunks. */
static litryn_result build_regions(capture *b, const litryn_text_display_view *d,
                                   const litryn_evaluated_snapshot *s)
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
    litryn_page_moves *moves = b->reuse ? b->reuse->moves : NULL;
    size_t runs_at = 0;
    size_t next_segment = 0;
    size_t alone_at = 0;
    const litryn_line_move *moved = NULL; /* Of the lines of the page read. */
    for (size_t line_id = 0; line_id < d->exact_lines; ++line_id)
    {
        TRY(charge(b));
        const size_t on = litryn_text_display_reader_page(&d_read, line_id);
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(d, on);
        const size_t past = page.first_line + page.line_count;
        TRY(place_bands(b, d, line_id));
        if (!litryn_text_display_page_exact(d, on))
        {
            /* A pending page has no records and gets no regions, its gaps' and bands' included
             * (PUBLISHING "Pending pages"): none of its lines is read. */
            lines_past(b, past);
            line_id = past - 1;
            continue;
        }
        if (line_id == page.first_line)
        {
            const litryn_page_run *run = moves ? litryn_page_moves_run(moves, &runs_at, on) : NULL;
            if (run)
            {
                TRY(pass_page(b, d, run, on, &next_segment));
                lines_past(b, past);
                line_id = past - 1;
                continue;
            }
            moved = moves ? litryn_page_moves_lines(moves, &alone_at, on) : NULL;
        }
        const litryn_glyph_geometry_line physical_value =
            litryn_text_display_read_line(&d_read, line_id);
        const litryn_glyph_geometry_line *physical = &physical_value;
        b->flow = physical->flow;
        bool built = false;
        TRY(line_begin(b, line_id, physical, &built));
        if (!built)
        {
            const litryn_line_move *m = moved ? &moved[line_id - page.first_line] : NULL;
            if (!m || m->segment == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(pass_regions(b, physical, line_id, m));
            continue;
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
            while (gap_before(b, line_id + 1))
            {
                ++b->gap_next;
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
                    TRY(outline_at(b, j, &o));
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
                .top = litryn_inspection_line_top(d, line_id, physical->block_start),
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
                .top = litryn_inspection_line_top(d, g->line, line->block_start),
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
                TRY(outline_at(b, j, &o));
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
        for (const litryn_native_gap_placement *g; (g = gap_before(b, line_id + 1)); ++b->gap_next)
        {
            TRY(charge(b));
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
    const litryn_inspection_band *bands = b->bands ? b->bands->data : NULL;
    if (b->line_next != b->lines->length ||
        (bands && b->bands->length && bands[b->bands->length - 1].line >= d->line_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A line listed is not built, or a band on none. */
    }
    TRY(litryn_capture_flush(b));
    return litryn_capture_compact(b);
}

static litryn_result build(capture *b, const litryn_text_display_view *d,
                           const litryn_evaluated_snapshot *s, litryn_native_inspection **out)
{
    TRY(b->lines ? build_regions(b, d, s) : LITRYN_OK);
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

litryn_result litryn_inspection_capture_bands(
    litryn_allocator a, litryn_record_store records, const litryn_render_frame *frame,
    const litryn_vector *lines, const litryn_vector *outlines,
    const litryn_forward_targets *targets, const litryn_native_gap_placements *gaps,
    const litryn_inspection_reuse *reuse, const litryn_vector *bands,
    litryn_inspection_limits limits, litryn_native_inspection **out, size_t *capture_visits)
{
    if (!out || !frame || !lines != !outlines || !limits.records || !limits.storage_bytes ||
        !limits.query_visits || (!lines && (targets || gaps || reuse || bands)) ||
        (lines && lines->length && lines->element_size != sizeof(litryn_inspection_line)) ||
        (outlines && outlines->length &&
         outlines->element_size != sizeof(litryn_inspection_outline)) ||
        (bands && bands->length && bands->element_size != sizeof(litryn_inspection_band)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    litryn_evaluated_snapshot s;
    TRY(litryn_text_display_get(litryn_render_frame_display(frame), &d));
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(frame), &s));
    litryn_text_near near = {0};
    s.records.near = &near; /* Its lines read their paragraphs in order. */
    if ((reuse && (!litryn_allocator_is_valid(records.allocator) || !reuse->moves ||
                   !reuse->previous_display || !reuse->inspection ||
                   reuse->display != litryn_render_frame_display(frame))) ||
        (gaps && (!targets || gaps->frame != frame)) ||
        (targets && (targets->view != litryn_render_frame_semantics(frame) ||
                     targets->mapping_count != s.mapping_count)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    capture b = {.allocator = a,
                 .records = {litryn_allocator_is_valid(records.allocator) ? records.allocator : a,
                             records.ids},
                 .limits = limits,
                 .targets = targets,
                 .gaps = gaps,
                 .bands = bands,
                 .staged_cluster = SIZE_MAX,
                 .reuse = reuse,
                 .lines = lines,
                 .outlines = outlines};
    if (reuse)
    {
        litryn_inspection_work work;
        TRY(litryn_text_display_get(reuse->previous_display, &b.was));
        TRY(litryn_native_inspection_get(reuse->inspection, &b.held, &work));
    }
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
    const litryn_result status = build(&b, &d, &s, out);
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
