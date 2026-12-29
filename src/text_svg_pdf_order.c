/* PDF text order (OUTPUT "PDF text order"): a page's content is written in reading order wherever
 * that changes no pixel. A reader that takes text in content order (pdftotext -raw, copying a
 * selection) then reads what the structure tree says; the order paint needs holds wherever two
 * things overlap.
 *
 * A page is a sequence of units in paint order: a graphic, a line's glyphs with the rules drawn
 * after them, the rules left at its end. A scope (its opening, what it holds and its closing) moves
 * as one, its contents ordered within it; a mask's definition stays where it is. A unit moves
 * before an earlier one whose line reads later only when their boxes do not meet. A figure reads
 * where its line does; other graphics read with what follows them, or where the first of what
 * they are painted under reads, and move ahead with it.
 *
 * Within a line, the clusters that read as text are shown left to right, run by run of the
 * marked-content sequence they read in, each run's other glyphs (a mark, a part of a conjunct, a
 * formula's notation) before them, outside the span a formula's text replaces: a reader meets
 * them where a word starts, not inside one. The line keeps its paint order, all in the span, when
 * a glyph would move past another it overlaps in a different paint. */
#include "text_svg_internal.h"
#include <math.h>
#include <string.h>

static void box_empty(double box[4])
{
    box[0] = box[1] = HUGE_VAL;
    box[2] = box[3] = -HUGE_VAL;
}

static void box_add(double box[4], const double other[4])
{
    box[0] = other[0] < box[0] ? other[0] : box[0];
    box[1] = other[1] < box[1] ? other[1] : box[1];
    box[2] = other[2] > box[2] ? other[2] : box[2];
    box[3] = other[3] > box[3] ? other[3] : box[3];
}

static bool box_meets(const double a[4], const double b[4])
{
    return a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
}

static double inches(litryn_layout_unit value)
{
    return (double)value / 4294967296.0;
}

/* Whether two of a line's glyphs paint the same: filled alike, so either may be shown first. */
static bool same_paint(const litryn_text_draw_style *a, const litryn_text_draw_style *b)
{
    return !a->stroke_width && !b->stroke_width && a->color == b->color &&
           a->gradient == b->gradient && memcmp(&a->ink, &b->ink, sizeof(a->ink)) == 0;
}

/* Whether showing the line's glyphs in `order` paints what draw order paints: every two shown the
 * other way round paint alike or do not meet. */
static litryn_result order_keeps_paint(const writer *w, const litryn_text_display_view *v,
                                       size_t page, size_t first, const size_t *order, size_t count,
                                       double *boxes, bool *keeps)
{
    *keeps = true;
    bool moved = false, alike = true;
    const litryn_text_draw_style style = style_on(v, page, draw_on(v, page, order[0]).style);
    for (size_t k = 0; k < count; ++k)
    {
        moved = moved || (k && order[k] < order[k - 1]);
        const litryn_text_draw_style st = style_on(v, page, draw_on(v, page, order[k]).style);
        alike = alike && same_paint(&style, &st);
    }
    if (!moved || alike)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < count; ++k)
    {
        TRY(litryn_text_svg_pdf_draw_box(w, v, page, order[k], boxes + (order[k] - first) * 4));
    }
    for (size_t i = 0; i < count && *keeps; ++i)
    {
        const litryn_text_draw_style a = style_on(v, page, draw_on(v, page, order[i]).style);
        for (size_t j = i + 1; j < count && *keeps; ++j)
        {
            if (order[j] > order[i])
            {
                continue;
            }
            const litryn_text_draw_style b = style_on(v, page, draw_on(v, page, order[j]).style);
            *keeps = same_paint(&a, &b) ||
                     !box_meets(boxes + (order[i] - first) * 4, boxes + (order[j] - first) * 4);
        }
    }
    return LITRYN_OK;
}

/* The draw of draws [first, end) a cluster's text is shown on, SIZE_MAX for none. */
static size_t cluster_anchor(const writer *w, const litryn_text_display_cluster *c, size_t first,
                             size_t end)
{
    for (size_t g = c->geometry.first_glyph;
         g - c->geometry.first_glyph < c->geometry.glyph_count && g < end; ++g)
    {
        if (g >= first && litryn_text_svg_pdf_draw_reads(w, g))
        {
            return g;
        }
    }
    return SIZE_MAX;
}

/* The line's runs in draw order, as paint shows it: a run opens at the first glyph that reads as
 * text and wherever the sequence changes; a glyph that reads as nothing stays in the run it is
 * shown in, at the line's start the run its first glyph that reads opens. */
static void plan_paint_order(const writer *w, const litryn_text_display_view *v, size_t page,
                             size_t first, size_t end, pdf_line_order *o)
{
    const size_t line = draw_on(v, page, first).geometry.line;
    o->count = o->run_count = 0;
    for (size_t k = first; k < end; ++k)
    {
        if (!litryn_text_svg_pdf_draw_shown(w, k))
        {
            continue;
        }
        pdf_key key = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
        size_t logical = 0;
        bool reads = (o->run_of[k - first] & 1u) != 0;
        if (reads)
        {
            (void)litryn_text_svg_pdf_cluster_key(
                w, v, page, line, litryn_text_svg_pdf_draw_cluster(w, k), &key, &logical);
        }
        else if (!o->run_count)
        {
            /* The run the line's first glyph that reads opens. */
            for (size_t j = k + 1; j < end && !reads; ++j)
            {
                reads = (o->run_of[j - first] & 1u) &&
                        litryn_text_svg_pdf_cluster_key(w, v, page, line,
                                                        litryn_text_svg_pdf_draw_cluster(w, j),
                                                        &key, &logical);
            }
        }
        if (!o->run_count || (reads && (o->run_of[k - first] & 1u) &&
                              !litryn_text_svg_pdf_key_same(&key, &o->runs[o->run_count - 1].key)))
        {
            o->runs[o->run_count++] =
                (pdf_run){key, o->count, o->count, o->count, logical, logical, true};
        }
        pdf_run *r = &o->runs[o->run_count - 1];
        if ((o->run_of[k - first] & 1u) && logical < r->least)
        {
            r->least = logical;
        }
        o->order[o->count++] = k;
        r->end = o->count;
    }
}

litryn_result litryn_text_svg_pdf_line_order(const writer *w, const litryn_text_display_view *v,
                                             size_t page, size_t first, size_t end,
                                             pdf_line_order *o)
{
    const size_t line = draw_on(v, page, first).geometry.line;
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
    o->count = o->run_count = 0;
    for (size_t k = first; k < end; ++k)
    {
        o->run_of[k - first] = SIZE_MAX;
    }
    /* What the line reads, left to right: each cluster that reads as text, by the glyph that shows
     * its text, runs where its sequence changes. A run's anchors: run_of 2r + 1. */
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cl = cluster_on(v, page, c);
        const size_t g = cluster_anchor(w, &cl, first, end);
        pdf_key key;
        size_t logical = 0;
        if (g == SIZE_MAX ||
            !litryn_text_svg_pdf_cluster_key(w, v, page, line, (litryn_u32)c, &key, &logical))
        {
            continue;
        }
        if (!o->run_count || !litryn_text_svg_pdf_key_same(&key, &o->runs[o->run_count - 1].key))
        {
            o->runs[o->run_count++] = (pdf_run){key, 0, 0, 0, logical, logical, true};
        }
        pdf_run *r = &o->runs[o->run_count - 1];
        r->least = logical < r->least ? logical : r->least;
        o->run_of[g - first] = (o->run_count - 1) * 2 + 1;
    }
    if (!o->run_count)
    {
        /* A line that reads as nothing: decoration, in paint order. */
        for (size_t k = first; k < end; ++k)
        {
            if (litryn_text_svg_pdf_draw_shown(w, k))
            {
                o->order[o->count++] = k;
            }
        }
        if (o->count)
        {
            o->runs[0] = (pdf_run){{SIZE_MAX, SIZE_MAX, SIZE_MAX}, 0, 0, o->count, 0, 0, false};
            o->run_count = 1;
        }
        return LITRYN_OK;
    }
    /* Every other glyph shown joins its cluster's run, else the run of the glyph shown before it,
     * at the line's start the run of its first glyph that reads. */
    size_t previous = SIZE_MAX;
    for (size_t k = first; k < end && previous == SIZE_MAX; ++k)
    {
        previous = o->run_of[k - first] != SIZE_MAX ? o->run_of[k - first] / 2 : SIZE_MAX;
    }
    /* Counted: anchors in span, the others in end. */
    for (size_t r = 0; r < o->run_count; ++r)
    {
        o->runs[r].span = o->runs[r].end = 0;
    }
    for (size_t k = first; k < end; ++k)
    {
        if (!litryn_text_svg_pdf_draw_shown(w, k))
        {
            continue;
        }
        if (o->run_of[k - first] == SIZE_MAX)
        {
            const litryn_u32 c = litryn_text_svg_pdf_draw_cluster(w, k);
            size_t run = previous;
            if (c != UINT32_MAX)
            {
                const litryn_text_display_cluster cl = cluster_on(v, page, c);
                const size_t g = cluster_anchor(w, &cl, first, end);
                if (g != SIZE_MAX && o->run_of[g - first] != SIZE_MAX &&
                    (o->run_of[g - first] & 1u))
                {
                    run = o->run_of[g - first] / 2;
                }
            }
            o->run_of[k - first] = run * 2;
        }
        previous = o->run_of[k - first] / 2;
        if (o->run_of[k - first] & 1u)
        {
            ++o->runs[previous].span;
        }
        else
        {
            ++o->runs[previous].end;
        }
    }
    /* Each run's place: its other glyphs in draw order, then its anchors left to right from
     * `span` (in maths, the span its text replaces opens there). Cursors: anchors in span, the
     * others in end. */
    for (size_t r = 0, at = 0; r < o->run_count; ++r)
    {
        pdf_run *run = &o->runs[r];
        const size_t anchors = run->span;
        const size_t others = run->end;
        run->first = run->end = at;
        run->span = at + others;
        at += anchors + others;
    }
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cl = cluster_on(v, page, c);
        const size_t g = cluster_anchor(w, &cl, first, end);
        if (g != SIZE_MAX && o->run_of[g - first] != SIZE_MAX && (o->run_of[g - first] & 1u))
        {
            o->order[o->runs[o->run_of[g - first] / 2].span++] = g;
        }
    }
    for (size_t k = first; k < end; ++k)
    {
        if (litryn_text_svg_pdf_draw_shown(w, k) && !(o->run_of[k - first] & 1u))
        {
            o->order[o->runs[o->run_of[k - first] / 2].end++] = k;
        }
    }
    for (size_t r = 0; r < o->run_count; ++r)
    {
        pdf_run *run = &o->runs[r];
        const size_t others_end = run->end;
        run->end = run->span;
        run->span = others_end;
    }
    o->count = o->runs[o->run_count - 1].end;
    bool keeps = true;
    TRY(order_keeps_paint(w, v, page, first, o->order, o->count, o->boxes, &keeps));
    if (!keeps)
    {
        plan_paint_order(w, v, page, first, end, o);
    }
    return LITRYN_OK;
}

/* A unit's box: a line's glyphs and rules, a graphic's extent; whole page for what cannot move. */
static litryn_result rule_box(const litryn_text_display_view *v, const litryn_text_rule *rule,
                              double box[4])
{
    if (rule->line < v->line_count && litryn_text_display_line_placed(v, rule->line)->turned)
    {
        box[0] = box[1] = -HUGE_VAL;
        box[2] = box[3] = HUGE_VAL;
        return LITRYN_OK;
    }
    /* A rule lies within its size of the baseline, an underline's wave or an overline included,
     * and its width past it. */
    const double size = fabs(inches(rule->materialized_size)) + fabs(inches(rule->line_width)) +
                        fabs(inches(rule->line_offset));
    const double a = inches(rule->inline_start);
    const double b = inches(rule->inline_end);
    const double y = inches(rule->baseline);
    box[0] = (a < b ? a : b) - size;
    box[2] = (a < b ? b : a) + size;
    box[1] = y - 2 * size;
    box[3] = y + 2 * size;
    return LITRYN_OK;
}

static void graphic_box(const litryn_text_svg_graphic *g, double box[4])
{
    /* Its extent, and an image's placement and clip, widened by four widths of its stroke (the
     * room an outside stroke's clip takes, stroke_room). */
    const double room = 4 * fabs(inches(g->stroke));
    box[0] = inches(g->left) - room;
    box[1] = inches(g->top) - room;
    box[2] = inches(g->right) + room;
    box[3] = inches(g->bottom) + room;
    if (g->image.encoded)
    {
        const double image[4] = {inches(g->image.image[0]), inches(g->image.image[1]),
                                 inches(g->image.image[2]), inches(g->image.image[3])};
        const double clip[4] = {inches(g->image.clip[0]), inches(g->image.clip[1]),
                                inches(g->image.clip[2]), inches(g->image.clip[3])};
        box_add(box, image);
        box_add(box, clip);
    }
}

/* One unit, or a scope's or a mask's opening, all it holds and its closing, moved as one. */
struct pdf_block
{
    size_t first, end, key;
    double box[4];
};

static bool opens(const writer *w, const pdf_unit *u)
{
    return u->kind == PDF_UNIT_GRAPHIC && (w->graphics[u->index].op == LITRYN_TEXT_SVG_OPEN ||
                                           w->graphics[u->index].op == LITRYN_TEXT_SVG_MASK_OPEN);
}

static bool closes(const writer *w, const pdf_unit *u)
{
    return u->kind == PDF_UNIT_GRAPHIC && (w->graphics[u->index].op == LITRYN_TEXT_SVG_CLOSE ||
                                           w->graphics[u->index].op == LITRYN_TEXT_SVG_MASK_CLOSE);
}

static void box_whole(double box[4])
{
    box[0] = box[1] = -HUGE_VAL;
    box[2] = box[3] = HUGE_VAL;
}

/* Where a box in a scope's space stands in its parent's: its corners through the scope's map. */
static void box_mapped(const litryn_affine *m, const double in[4], double out[4])
{
    box_empty(out);
    if (in[0] > in[2])
    {
        return;
    }
    const double a = (double)m->a / 4294967296.0;
    const double b = (double)m->b / 4294967296.0;
    const double c = (double)m->c / 4294967296.0;
    const double d = (double)m->d / 4294967296.0;
    const double e = (double)m->e / 4294967296.0;
    const double f = (double)m->f / 4294967296.0;
    for (size_t k = 0; k < 4; ++k)
    {
        const double x = in[k & 1 ? 2 : 0];
        const double y = in[k & 2 ? 3 : 1];
        const double corner[4] = {a * x + c * y + e, b * x + d * y + f, a * x + c * y + e,
                                  b * x + d * y + f};
        box_add(out, corner);
    }
}

/* What a scope's clip leaves of a box in its space: the box within its outline's control points,
 * which hold its curves. */
static void box_clipped(const litryn_text_svg_scope *scope, double box[4])
{
    if (!scope->clipped)
    {
        return;
    }
    double clip[4];
    box_empty(clip);
    for (size_t k = 0; k < scope->clip_count; ++k)
    {
        const litryn_path_segment *s = &scope->clip[k];
        const size_t points = s->verb == LITRYN_PATH_CUBIC   ? 3
                              : s->verb == LITRYN_PATH_QUAD  ? 2
                              : s->verb == LITRYN_PATH_CLOSE ? 0
                                                             : 1;
        for (size_t i = 0; i < points; ++i)
        {
            const double point[4] = {inches(s->x[i]), inches(s->y[i]), inches(s->x[i]),
                                     inches(s->y[i])};
            box_add(clip, point);
        }
    }
    box[0] = clip[0] > box[0] ? clip[0] : box[0];
    box[1] = clip[1] > box[1] ? clip[1] : box[1];
    box[2] = clip[2] < box[2] ? clip[2] : box[2];
    box[3] = clip[3] < box[3] ? clip[3] : box[3];
    if (box[0] > box[2] || box[1] > box[3])
    {
        box_empty(box);
    }
}

/* Order units[first, end), one level of nesting: each scope's contents first, in its own space;
 * then the level's blocks. A mask, which paints nothing where it stands, and anything unmatched
 * meet everything and stay. blocks and spare: scratch from here on. */
static void order_level(const writer *w, pdf_unit *units, size_t first, size_t end,
                        struct pdf_block *blocks, pdf_unit *spare, size_t depth)
{
    size_t count = 0;
    for (size_t k = first; k < end;)
    {
        struct pdf_block *b = &blocks[count++];
        *b = (struct pdf_block){k, k + 1, units[k].key, {0, 0, 0, 0}};
        memcpy(b->box, units[k].box, sizeof(b->box));
        if (opens(w, &units[k]))
        {
            size_t close = k + 1;
            for (size_t open = 1; close < end; ++close)
            {
                open += opens(w, &units[close]);
                open -= closes(w, &units[close]);
                if (!open)
                {
                    break;
                }
            }
            const litryn_text_svg_graphic *g = &w->graphics[units[k].index];
            b->end = close < end ? close + 1 : end;
            box_whole(b->box);
            b->key = SIZE_MAX;
            if (close < end && g->op == LITRYN_TEXT_SVG_OPEN && depth < 64)
            {
                order_level(w, units, k + 1, close, blocks + count, spare, depth + 1);
                double inside[4];
                box_empty(inside);
                for (size_t j = k + 1; j < close; ++j)
                {
                    box_add(inside, units[j].box);
                    b->key = units[j].key < b->key ? units[j].key : b->key;
                }
                box_clipped(&g->scope, inside);
                box_mapped(&g->scope.matrix, inside, b->box);
            }
        }
        else if (closes(w, &units[k]))
        {
            box_whole(b->box);
        }
        k = b->end;
    }
    /* What holds no line or figure reads with what follows it; what is not a line, earlier with a
     * later block it meets. */
    for (size_t k = count; k-- > 0;)
    {
        if (blocks[k].end - blocks[k].first == 1 && units[blocks[k].first].kind == PDF_UNIT_LINE)
        {
            continue;
        }
        if (k + 1 < count && blocks[k].key == SIZE_MAX)
        {
            blocks[k].key = blocks[k + 1].key;
        }
        for (size_t j = k + 1; j < count; ++j)
        {
            if (blocks[j].key < blocks[k].key && box_meets(blocks[k].box, blocks[j].box))
            {
                blocks[k].key = blocks[j].key;
            }
        }
    }
    /* Each block moves before those that read after it and that it does not meet. */
    for (size_t k = 1; k < count; ++k)
    {
        const struct pdf_block moving = blocks[k];
        size_t at = k;
        while (at > 0 && blocks[at - 1].key > moving.key &&
               !box_meets(blocks[at - 1].box, moving.box))
        {
            blocks[at] = blocks[at - 1];
            --at;
        }
        blocks[at] = moving;
    }
    size_t out = first;
    for (size_t k = 0; k < count; ++k)
    {
        for (size_t j = blocks[k].first; j < blocks[k].end; ++j)
        {
            spare[out++] = units[j];
        }
    }
    memcpy(units + first, spare + first, (end - first) * sizeof(*units));
}

/* A graphic's unit: a figure reads where its own line does, before it, and after the page's lines
 * where that is on a later page; decoration nowhere. */
static pdf_unit graphic_unit(const writer *w, const litryn_text_display_view *v, const size_t *rank,
                             size_t index)
{
    const litryn_text_svg_graphic *g = &w->graphics[index];
    pdf_unit u = {.kind = PDF_UNIT_GRAPHIC,
                  .index = index,
                  .key = g->figure && g->figure_line < v->line_count ? rank[g->figure_line]
                                                                     : SIZE_MAX};
    graphic_box(g, u.box);
    return u;
}

litryn_result litryn_text_svg_pdf_page_order(const writer *w, const litryn_text_display_view *v,
                                             size_t page, size_t next_graphic, size_t next_rule,
                                             const size_t *rank, pdf_unit *units, size_t *count)
{
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, page), *pg = &held;
    const size_t end = pg->first_glyph + pg->glyph_count;
    size_t n = 0;
    double box[4];
    /* The units in paint order. */
    for (size_t i = pg->first_glyph; i < end;)
    {
        const size_t line = draw_on(v, page, i).geometry.line;
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == page &&
               w->graphics[next_graphic].before_line <= line)
        {
            units[n++] = graphic_unit(w, v, rank, next_graphic++);
        }
        size_t last = i + 1;
        while (last < end && draw_on(v, page, last).geometry.line == line)
        {
            ++last;
        }
        pdf_unit *u = &units[n++];
        *u = (pdf_unit){.kind = PDF_UNIT_LINE,
                        .index = i,
                        .end = last,
                        .rule_first = next_rule,
                        .key = line < v->line_count ? rank[line] : SIZE_MAX};
        box_empty(u->box);
        for (size_t k = i; k < last; ++k)
        {
            TRY(litryn_text_svg_pdf_draw_box(w, v, page, k, box));
            box_add(u->box, box);
        }
        while (next_rule < v->rule_count &&
               litryn_text_display_rule_at(v, next_rule).page == page &&
               litryn_text_display_rule_at(v, next_rule).line <= line)
        {
            const litryn_text_rule rule = litryn_text_display_rule_at(v, next_rule);
            TRY(rule_box(v, &rule, box));
            box_add(u->box, box);
            ++next_rule;
        }
        u->rule_end = next_rule;
        i = last;
    }
    if (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == page)
    {
        pdf_unit *u = &units[n++];
        *u = (pdf_unit){.kind = PDF_UNIT_RULES, .rule_first = next_rule, .key = SIZE_MAX};
        box_empty(u->box);
        while (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == page)
        {
            const litryn_text_rule rule = litryn_text_display_rule_at(v, next_rule);
            TRY(rule_box(v, &rule, box));
            box_add(u->box, box);
            ++next_rule;
        }
        u->rule_end = next_rule;
    }
    while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == page)
    {
        units[n++] = graphic_unit(w, v, rank, next_graphic++);
    }
    order_level(w, units, 0, n, w->order_blocks, w->units_spare, 0);
    *count = n;
    return LITRYN_OK;
}

static litryn_result order_array(writer *w, size_t count, size_t width, size_t alignment,
                                 void **out)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    if (count > (w->limits.storage_bytes - w->temporary_bytes) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, count * width, alignment, out));
    w->temporary_bytes += count * width;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    return LITRYN_OK;
}

static void order_free(writer *w, void **array, size_t count, size_t width, size_t alignment)
{
    if (*array)
    {
        litryn_deallocate(w->bytes.allocator, *array, count * width, alignment);
        w->temporary_bytes -= count * width;
        *array = NULL;
    }
}

litryn_result litryn_text_svg_pdf_order_plan(writer *w, const litryn_text_display_view *v)
{
    /* Sized by the page with the most draws, and with the most draws and graphics together. */
    size_t draws = 0;
    size_t units = 0;
    size_t graphic = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        size_t graphics = 0;
        while (graphic < w->graphic_count && w->graphics[graphic].page == p)
        {
            ++graphics;
            ++graphic;
        }
        const size_t count = litryn_text_display_page_at(v, p).glyph_count;
        draws = count > draws ? count : draws;
        if (count > SIZE_MAX - 2 - graphics)
        {
            return LITRYN_ERROR_LIMIT;
        }
        units = count + graphics + 1 > units ? count + graphics + 1 : units;
    }
    if (draws > SIZE_MAX / 4)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(order_array(w, 1, sizeof(pdf_line_order), _Alignof(pdf_line_order),
                    (void **)&w->line_order));
    memset(w->line_order, 0, sizeof(*w->line_order));
    w->order_capacity = draws;
    w->units_capacity = units;
    pdf_line_order *o = w->line_order;
    TRY(order_array(w, draws, sizeof(size_t), _Alignof(size_t), (void **)&o->order));
    TRY(order_array(w, draws, sizeof(size_t), _Alignof(size_t), (void **)&o->run_of));
    TRY(order_array(w, draws, sizeof(pdf_run), _Alignof(pdf_run), (void **)&o->runs));
    TRY(order_array(w, draws * 4, sizeof(double), _Alignof(double), (void **)&o->boxes));
    TRY(order_array(w, units, sizeof(pdf_unit), _Alignof(pdf_unit), (void **)&w->units));
    TRY(order_array(w, units, sizeof(pdf_unit), _Alignof(pdf_unit), (void **)&w->units_spare));
    TRY(order_array(w, units, sizeof(struct pdf_block), _Alignof(struct pdf_block),
                    (void **)&w->order_blocks));
    TRY(order_array(w, v->line_count, sizeof(size_t), _Alignof(size_t), (void **)&w->line_rank));
    w->line_rank_count = v->line_count;
    for (size_t i = 0; i < v->line_count; ++i)
    {
        w->line_rank[w->page_lines[i]] = i;
    }
    return LITRYN_OK;
}

void litryn_text_svg_pdf_order_release(writer *w)
{
    pdf_line_order *o = w->line_order;
    const size_t draws = w->order_capacity;
    if (o)
    {
        order_free(w, (void **)&o->order, draws, sizeof(size_t), _Alignof(size_t));
        order_free(w, (void **)&o->run_of, draws, sizeof(size_t), _Alignof(size_t));
        order_free(w, (void **)&o->runs, draws, sizeof(pdf_run), _Alignof(pdf_run));
        order_free(w, (void **)&o->boxes, draws * 4, sizeof(double), _Alignof(double));
        order_free(w, (void **)&w->line_order, 1, sizeof(pdf_line_order), _Alignof(pdf_line_order));
    }
    order_free(w, (void **)&w->units, w->units_capacity, sizeof(pdf_unit), _Alignof(pdf_unit));
    order_free(w, (void **)&w->units_spare, w->units_capacity, sizeof(pdf_unit),
               _Alignof(pdf_unit));
    order_free(w, (void **)&w->order_blocks, w->units_capacity, sizeof(struct pdf_block),
               _Alignof(struct pdf_block));
    order_free(w, (void **)&w->line_rank, w->line_rank_count, sizeof(size_t), _Alignof(size_t));
}
