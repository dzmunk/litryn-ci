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
    return !a->pen.width && !b->pen.width && a->color == b->color && a->gradient == b->gradient &&
           memcmp(&a->ink, &b->ink, sizeof(a->ink)) == 0;
}

/* The style of draw i of a line. */
static const litryn_text_draw_style *draw_style(litryn_text_display_records_reader *r, size_t i)
{
    const litryn_text_draw d = litryn_text_display_read_draw(r, i);
    return litryn_text_display_read_style(r, &d);
}

/* Whether showing the line's glyphs in `order` paints what draw order paints: every two shown the
 * other way round paint alike or do not meet. */
static litryn_result order_keeps_paint(const writer *w, litryn_text_display_records_reader *r,
                                       size_t first, const size_t *order, size_t count,
                                       double *boxes, bool *keeps)
{
    *keeps = true;
    bool moved = false;
    for (size_t k = 1; !moved && k < count; ++k)
    {
        moved = order[k] < order[k - 1];
    }
    if (!moved)
    {
        return LITRYN_OK;
    }
    const litryn_text_draw_style *style = draw_style(r, order[0]);
    bool alike = true;
    for (size_t k = 1; alike && k < count; ++k)
    {
        alike = same_paint(style, draw_style(r, order[k]));
    }
    if (alike)
    {
        return LITRYN_OK;
    }
    for (size_t k = 0; k < count; ++k)
    {
        TRY(litryn_text_svg_pdf_draw_box(w, r, order[k], boxes + (order[k] - first) * 4));
    }
    for (size_t i = 0; i < count && *keeps; ++i)
    {
        const litryn_text_draw_style *a = draw_style(r, order[i]);
        for (size_t j = i + 1; j < count && *keeps; ++j)
        {
            *keeps = order[j] > order[i] || same_paint(a, draw_style(r, order[j])) ||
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

/* Whether draw k of the line, counted from its first, shows a cluster's text. */
static bool anchors_text(const pdf_line_order *o, size_t k)
{
    return o->run_of[k] != SIZE_MAX && (o->run_of[k] & 1u);
}

/* The line's runs in draw order, as paint shows it: a run opens at the first glyph that reads as
 * text and wherever the sequence changes; a glyph that reads as nothing stays in the run it is
 * shown in, at the line's start the run its first glyph that reads opens. */
static void plan_paint_order(const writer *w, litryn_text_display_records_reader *reader,
                             size_t first, size_t end, pdf_line_order *o)
{
    o->count = o->run_count = 0;
    for (size_t k = first; k < end; ++k)
    {
        if (!litryn_text_svg_pdf_draw_shown(w, k))
        {
            continue;
        }
        pdf_key key = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
        size_t logical = 0;
        /* The glyph whose cluster it reads as: at the line's start the first that reads. */
        size_t j = k;
        while (!o->run_count && j < end && !anchors_text(o, j - first))
        {
            ++j;
        }
        const bool reads = j < end && anchors_text(o, j - first);
        if (reads)
        {
            const size_t cluster = litryn_text_display_read_draw(reader, j).geometry.cluster;
            const litryn_text_display_cluster c = litryn_text_display_read_cluster(reader, cluster);
            (void)litryn_text_svg_pdf_cluster_key(w, cluster, &c, &key);
            logical = c.logical_start;
        }
        if (!o->run_count ||
            (reads && !litryn_text_svg_pdf_key_same(&key, &o->runs[o->run_count - 1].key)))
        {
            o->runs[o->run_count++] =
                (pdf_run){key, o->count, o->count, o->count, logical, logical, true};
        }
        pdf_run *r = &o->runs[o->run_count - 1];
        if (anchors_text(o, k - first) && logical < r->least)
        {
            r->least = logical;
        }
        o->order[o->count++] = k;
        r->end = o->count;
    }
}

litryn_result litryn_text_svg_pdf_line_order(const writer *w,
                                             litryn_text_display_records_reader *reader,
                                             const litryn_glyph_geometry_line *l, pdf_line_order *o)
{
    const size_t first = l->first_glyph;
    const size_t end = first + l->glyph_count;
    o->count = o->run_count = 0;
    for (size_t k = first; k < end; ++k)
    {
        o->run_of[k - first] = SIZE_MAX;
    }
    /* What the line reads, left to right: each cluster that reads as text, by the glyph that shows
     * its text, runs where its sequence changes. A run's anchors: run_of 2r + 1. */
    size_t anchors = 0;
    for (size_t c = l->first_cluster; c < l->first_cluster + l->cluster_count; ++c)
    {
        const litryn_text_display_cluster cl = litryn_text_display_read_cluster(reader, c);
        const size_t g = cluster_anchor(w, &cl, first, end);
        pdf_key key;
        if (g == SIZE_MAX || !litryn_text_svg_pdf_cluster_key(w, c, &cl, &key))
        {
            continue;
        }
        const size_t logical = cl.logical_start;
        if (!o->run_count || !litryn_text_svg_pdf_key_same(&key, &o->runs[o->run_count - 1].key))
        {
            o->runs[o->run_count++] = (pdf_run){key, 0, 0, 0, logical, logical, true};
        }
        pdf_run *r = &o->runs[o->run_count - 1];
        r->least = logical < r->least ? logical : r->least;
        ++r->span; /* Counted: its anchors in span, its other glyphs in end. */
        o->run_of[g - first] = (o->run_count - 1) * 2 + 1;
        o->anchors[anchors++] = g;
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
    for (size_t k = first; k < end; ++k)
    {
        if (!litryn_text_svg_pdf_draw_shown(w, k))
        {
            continue;
        }
        if (o->run_of[k - first] == SIZE_MAX)
        {
            const size_t c = litryn_text_display_read_draw(reader, k).geometry.cluster;
            const litryn_text_display_cluster cl = litryn_text_display_read_cluster(reader, c);
            const size_t g = cluster_anchor(w, &cl, first, end);
            const size_t run =
                g != SIZE_MAX && anchors_text(o, g - first) ? o->run_of[g - first] / 2 : previous;
            o->run_of[k - first] = run * 2;
            ++o->runs[run].end;
        }
        previous = o->run_of[k - first] / 2;
    }
    /* Each run's place: its other glyphs in draw order, then its anchors left to right from
     * `span` (in maths, the span its text replaces opens there). Cursors: anchors in span, the
     * others in end. */
    for (size_t r = 0, at = 0; r < o->run_count; ++r)
    {
        pdf_run *run = &o->runs[r];
        const size_t shown = run->span;
        const size_t others = run->end;
        run->first = run->end = at;
        run->span = at + others;
        at += shown + others;
    }
    for (size_t k = 0; k < anchors; ++k)
    {
        const size_t g = o->anchors[k];
        o->order[o->runs[o->run_of[g - first] / 2].span++] = g;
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
    TRY(order_keeps_paint(w, reader, first, o->order, o->count, o->boxes, &keeps));
    if (!keeps)
    {
        plan_paint_order(w, reader, first, end, o);
    }
    return LITRYN_OK;
}

/* A unit's box: a line's glyphs and rules, a graphic's extent; whole page for what cannot move. */
static void rule_box(const litryn_text_display_view *v, const litryn_text_rule *rule, double box[4])
{
    if (rule->line < v->line_count && litryn_text_display_line_placed(v, rule->line)->turned)
    {
        box[0] = box[1] = -HUGE_VAL;
        box[2] = box[3] = HUGE_VAL;
        return;
    }
    /* A rule lies within its size of the baseline, an underline's wave or an overline included,
     * and its width and its text's pen past it. */
    const double size = fabs(inches(rule->materialized_size)) + fabs(inches(rule->line_width)) +
                        fabs(inches(rule->line_offset)) + inches(rule->pen.width);
    const double a = inches(rule->inline_start);
    const double b = inches(rule->inline_end);
    const double y = inches(rule->baseline);
    box[0] = (a < b ? a : b) - size;
    box[2] = (a < b ? b : a) + size;
    box[1] = y - 2 * size;
    box[3] = y + 2 * size;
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

/* A graphic's unit: a figure reads where its own line does, before it, and before or after the
 * page's lines where that is on an earlier or a later page; decoration nowhere. */
static pdf_unit graphic_unit(const writer *w, const litryn_text_display_view *v, const size_t *rank,
                             size_t index)
{
    const litryn_text_svg_graphic *g = &w->graphics[index];
    const size_t elsewhere = g->figure_elsewhere < 0 ? 0 : SIZE_MAX - 1;
    return (pdf_unit){.kind = PDF_UNIT_GRAPHIC,
                      .index = index,
                      .key = !g->figure                       ? SIZE_MAX
                             : g->figure_elsewhere            ? elsewhere
                             : g->figure_line < v->line_count ? rank[g->figure_line] + 1
                                                              : SIZE_MAX};
}

/* A page whose units might move needs their ink extents to tell which may pass one another. */
static litryn_result page_boxes(writer *w, litryn_text_display_records_reader *reader,
                                pdf_unit *units, size_t count)
{
    double box[4];
    for (size_t j = 0; j < count; ++j)
    {
        pdf_unit *u = &units[j];
        if (u->kind == PDF_UNIT_GRAPHIC)
        {
            graphic_box(&w->graphics[u->index], u->box);
            continue;
        }
        box_empty(u->box);
        if (u->kind == PDF_UNIT_LINE)
        {
            const litryn_glyph_geometry_line line =
                litryn_text_display_page_line(reader->view, reader->page, u->index);
            w->work.pdf_page_order_draws += line.glyph_count;
            for (size_t k = line.first_glyph; k < line.first_glyph + line.glyph_count; ++k)
            {
                TRY(litryn_text_svg_pdf_draw_box(w, reader, k, box));
                box_add(u->box, box);
            }
        }
        for (size_t k = u->rule_first; k < u->rule_end; ++k)
        {
            const litryn_text_rule rule = litryn_text_display_rule_at(reader->view, k);
            rule_box(reader->view, &rule, box);
            box_add(u->box, box);
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_page_order(writer *w, const litryn_text_display_view *v,
                                             size_t page, size_t next_graphic, size_t next_rule,
                                             const size_t *rank, pdf_unit *units, size_t *count)
{
    const litryn_glyph_geometry_page pg = litryn_text_display_page_at(v, page);
    size_t n = 0;
    /* The display's lines already partition the page's draws in paint order. */
    for (size_t line = pg.first_line; line < pg.first_line + pg.line_count; ++line)
    {
        if (!litryn_text_display_page_line(v, page, line).glyph_count)
        {
            continue;
        }
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == page &&
               w->graphics[next_graphic].before_line <= line)
        {
            units[n++] = graphic_unit(w, v, rank, next_graphic++);
        }
        pdf_unit *u = &units[n++];
        *u = (pdf_unit){
            .kind = PDF_UNIT_LINE, .index = line, .rule_first = next_rule, .key = rank[line] + 1};
        while (next_rule < v->rule_count &&
               litryn_text_display_rule_at(v, next_rule).page == page &&
               litryn_text_display_rule_at(v, next_rule).line <= line)
        {
            ++next_rule;
        }
        u->rule_end = next_rule;
    }
    if (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == page)
    {
        pdf_unit *u = &units[n++];
        *u = (pdf_unit){.kind = PDF_UNIT_RULES, .rule_first = next_rule, .key = SIZE_MAX};
        while (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == page)
        {
            ++next_rule;
        }
        u->rule_end = next_rule;
    }
    while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == page)
    {
        units[n++] = graphic_unit(w, v, rank, next_graphic++);
    }
    /* A scope takes the least key inside it and a keyless block the next key. Neither can
     * introduce an inversion among units already in reading order. */
    for (size_t k = 1; k < n; ++k)
    {
        if (units[k - 1].key > units[k].key)
        {
            litryn_text_display_records_reader reader = litryn_text_display_read_records(v, page);
            TRY(page_boxes(w, &reader, units, n));
            order_level(w, units, 0, n, w->order_blocks, w->units_spare, 0);
            break;
        }
    }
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
    /* Order the draws of one line at a time. On a page each line with draws is one unit,
     * each graphic another, with room for any rules left after the last line. */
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
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(v, p);
        size_t count = 0;
        for (size_t line = page.first_line; line < page.first_line + page.line_count; ++line)
        {
            const size_t glyphs = litryn_text_display_page_line(v, p, line).glyph_count;
            draws = glyphs > draws ? glyphs : draws;
            count += glyphs != 0;
        }
        if (graphics == SIZE_MAX || count > SIZE_MAX - 1 - graphics)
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
    TRY(order_array(w, draws, sizeof(size_t), _Alignof(size_t), (void **)&o->anchors));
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
        order_free(w, (void **)&o->anchors, draws, sizeof(size_t), _Alignof(size_t));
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
