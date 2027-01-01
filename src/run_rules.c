#include "justification.h"
#include "run_record.h"
#include "turn_map.h"
#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

/* A cluster is struck only when one struck interval covers all of its bytes, so
 * a partly struck grapheme is not. A generated insertion (a discretionary
 * hyphen) has no bytes and follows the original byte before its break. */
static bool struck_cluster(const litryn_text_span *spans, size_t span_count,
                           const litryn_line_compose_cluster *k)
{
    size_t start = k->logical_start;
    size_t length = k->logical_length;
    if (!length)
    {
        if (!start)
        {
            return false;
        }
        --start;
        length = 1;
    }
    const size_t at = litryn_text_span_past(spans, span_count, sizeof(*spans), start);
    return at < span_count && spans[at].logical_start <= start &&
           length <= spans[at].logical_start + spans[at].logical_length - start;
}

/* The color of a cluster's first byte; a generated insertion takes the byte before it. */
static litryn_text_display_color cluster_color(const litryn_run_spans *x,
                                               const litryn_line_compose_cluster *k)
{
    const size_t at = litryn_text_span_over(x->colors, x->color_count, sizeof(*x->colors), k);
    return at < x->color_count ? x->colors[at] : (litryn_text_display_color){0};
}

/* A text line's ink, from its text's: the colour's own, without how the glyphs print (a text
 * line knocks out, LANGUAGE §5). */
static litryn_ink rule_ink(litryn_ink ink)
{
    ink.flags &= (unsigned char)~(LITRYN_INK_OVERPRINT | LITRYN_INK_KNOCKOUT);
    return ink;
}

/* A kind's line over a cluster's first byte, as cluster_color finds its colour; NULL for the
 * face's line in the text's colour. */
static const litryn_text_display_line *cluster_line(const litryn_run_spans *x, size_t kind,
                                                    const litryn_line_compose_cluster *k)
{
    const litryn_text_display_line *lines = x->decorations[kind].lines;
    const size_t count = x->decorations[kind].line_count;
    const size_t at = litryn_text_span_over(lines, count, sizeof(*lines), k);
    return at < count ? &lines[at] : NULL;
}

/* The pen of a cluster's text-stroke, found as cluster_color finds its colour, for a line of its
 * text set at `size`: all zero without one. */
static litryn_result cluster_pen(const litryn_run_spans *x, const litryn_line_compose_cluster *k,
                                 litryn_quantity_length size, litryn_text_pen *out)
{
    const size_t at = litryn_text_span_over(x->strokes, x->stroke_count, sizeof(*x->strokes), k);
    if (at < x->stroke_count)
    {
        TRY(litryn_run_pen(&x->strokes[at], size, out));
        out->ink = rule_ink(out->ink);
    }
    return LITRYN_OK;
}

/* Whether two lines' dashes are the same (none for the face's line): one list of the request's. */
static bool same_dash(const litryn_text_display_line *a, const litryn_text_display_line *b)
{
    return (a && a->dash_count ? a->dash : 0) == (b && b->dash_count ? b->dash : 0);
}

/* One line as emitted, before its records are packed. The turns stand in
 * page space, the clusters and rules count from the line's own origin. */
typedef struct rule_line
{
    const litryn_line_compose_view *compose;
    const litryn_run_paint *paint;
    const litryn_run_spans *spans;
    const litryn_text_display_cluster *clusters;
    const litryn_glyph_turn *turns;
    litryn_run_scratch *scratch;
    size_t index, cluster_count, draws, source_cluster, budget;
    bool bent;
} rule_line;

static litryn_line_compose_cluster source_at(const rule_line *line, size_t i)
{
    const litryn_u32 k =
        (litryn_u32)line->source_cluster + line->clusters[i].geometry.source_cluster;
    return litryn_line_compose_cluster_at(line->compose, k);
}

static void turn_rule(litryn_text_rule *out, const litryn_glyph_turn *t)
{
    memcpy(out->axes, t->axes, sizeof(out->axes));
    memcpy(out->place, t->place, sizeof(out->place));
    memcpy(out->anchor, t->anchor, sizeof(out->anchor));
}

/* Whether a turned line is bent onto a path rather than turned as one
 * rigid block by whole quarter turns (a turned table cell's, turn_rule): its glyphs' turns are not
 * one map, or not a quarter turn (a path's straight run at a slant). Its rules stay in line space
 * (litryn_text_rule.bent). */
static bool line_bent(const litryn_glyph_turn *turns, size_t count)
{
    const litryn_glyph_turn *a = turns;
    const int64_t one = INT64_C(1) << 32;
    const int64_t x = a->axes[0];
    const int64_t y = a->axes[1];
    if (!(a->axes[3] == x && a->axes[2] == -y && (x == 0) != (y == 0) &&
          (x == one || x == -one || y == one || y == -one)))
    {
        return true;
    }
    int64_t origin[2];
    if (litryn_turn_point(a->axes, a->place, a->anchor, 0, 0, origin) != LITRYN_OK)
    {
        return true;
    }
    for (size_t k = 1; k < count; ++k)
    {
        const litryn_glyph_turn *t = &turns[k];
        int64_t at[2];
        if (memcmp(t->axes, a->axes, sizeof(a->axes)) ||
            litryn_turn_point(t->axes, t->place, t->anchor, 0, 0, at) != LITRYN_OK ||
            at[0] != origin[0] || at[1] != origin[1])
        {
            return true;
        }
    }
    return false;
}

/* One rule of a run, or on a bent line its pieces (litryn_text_rule.bent): the parts of
 * [inline_start, inline_end) over each inked cluster, in line order left to right, each with that
 * cluster's first glyph's turn. Every piece past the first is counted in `work`, bounded as dashes
 * are. */
static litryn_result put_piece(const rule_line *line, const litryn_text_rule *piece)
{
    if (!line->bent)
    {
        return litryn_run_put_rule(line->scratch, piece, line->budget);
    }
    const size_t n = line->cluster_count;
    REQUIRE(n);
    /* Left to right: a right-to-left line's clusters stand in descending order. */
    const litryn_glyph_geometry_cluster *head = &line->clusters[0].geometry;
    const litryn_glyph_geometry_cluster *tail = &line->clusters[n - 1].geometry;
    const bool descending =
        (head->inline_start < head->inline_end ? head->inline_start : head->inline_end) >
        (tail->inline_start < tail->inline_end ? tail->inline_start : tail->inline_end);
    for (size_t m = 0; m < n; ++m)
    {
        const litryn_glyph_geometry_cluster *k =
            &line->clusters[descending ? n - 1 - m : m].geometry;
        if (k->suppressed || k->display_empty || !k->glyph_count)
        {
            continue;
        }
        const litryn_layout_unit low =
            k->inline_start < k->inline_end ? k->inline_start : k->inline_end;
        const litryn_layout_unit high =
            k->inline_start < k->inline_end ? k->inline_end : k->inline_start;
        const litryn_layout_unit from = low > piece->inline_start ? low : piece->inline_start;
        const litryn_layout_unit to = high < piece->inline_end ? high : piece->inline_end;
        if (from >= to)
        {
            continue;
        }

        REQUIRE(k->first_glyph < line->draws);
        litryn_text_rule part = *piece;
        part.inline_start = from;
        part.inline_end = to;
        part.bent = true;
        turn_rule(&part, &line->turns[k->first_glyph]);
        TRY(litryn_run_put_rule(line->scratch, &part, line->budget));
    }
    return LITRYN_OK;
}

/* Dashes run on across clusters. Charge every dash, even a gap between
 * pieces on a path, so a tiny length cannot cause unbounded work. */
static litryn_result put_run(const rule_line *line, const litryn_text_rule *span,
                             const litryn_text_display_line *drawn)
{
    if (!drawn || !drawn->dash_count)
    {
        return put_piece(line, span);
    }
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    REQUIRE(litryn_stop_table_dash(line->paint->stops, drawn->dash, &dash, &n) &&
            n == drawn->dash_count);
    const size_t period = n % 2 ? 2 * n : n;
    REQUIRE(period >= n);
    litryn_layout_unit at = span->inline_start;
    size_t made = 0;
    for (size_t k = 0; at < span->inline_end; k = (k + 1) % period)
    {
        litryn_layout_unit length = 0;
        TRY(litryn_layout_from_length(dash[k % n], &length));
        REQUIRE(length > 0);
        const litryn_layout_unit end =
            length >= span->inline_end - at ? span->inline_end : at + length;
        if (!(k & 1u))
        {
            if (made++ >= line->budget)
            {
                return LITRYN_ERROR_LIMIT;
            }
            litryn_text_rule piece = *span;
            piece.inline_start = at;
            piece.inline_end = end;
            TRY(put_piece(line, &piece));
        }
        at = end;
    }
    return LITRYN_OK;
}

/* A maths rule (LANGUAGE §12) from its glyph pair: its edges on the maths grid from its
 * piece's start on the baseline, each materialized once, drawn as a line of that width whose
 * centre the writers place exactly at its top (litryn_text_rule.line_set). */
static litryn_result math_rule(const rule_line *line, const litryn_line_compose_run *run,
                               const litryn_text_display_cluster *dc,
                               const litryn_line_compose_cluster *k,
                               const litryn_glyph_span *glyphs, size_t g, litryn_text_rule *out)
{
    const litryn_typesetting_glyph at = litryn_glyph_span_at(glyphs, g);
    const litryn_typesetting_glyph extent = litryn_glyph_span_at(glyphs, g + 1);
    REQUIRE(run->units_per_em <= UINT32_MAX / (litryn_u32)LITRYN_MATH_GRID && extent.x_offset > 0 &&
            extent.y_offset > 0);
    const litryn_u32 grid = run->units_per_em * (litryn_u32)LITRYN_MATH_GRID;
    litryn_layout_unit size;
    TRY(litryn_layout_from_length(run->key.size, &size));
    litryn_layout_unit left;
    litryn_layout_unit right;
    litryn_layout_unit bottom;
    litryn_layout_unit top;
    TRY(litryn_layout_scale_design(at.x_offset, size, grid, &left));
    TRY(litryn_layout_scale_design((int64_t)at.x_offset + extent.x_offset, size, grid, &right));
    TRY(litryn_layout_scale_design(at.y_offset, size, grid, &bottom));
    TRY(litryn_layout_scale_design((int64_t)at.y_offset + extent.y_offset, size, grid, &top));
    const litryn_layout_unit width = top - bottom;
    REQUIRE(right > left && width > 0);
    /* Moved by its piece's spaces before it in a justified line, as the piece's glyphs are. */
    litryn_layout_unit moved = 0;
    if (dc->geometry.math_glue_delta)
    {
        TRY(litryn_math_glue_shift(glyphs, k->glyph_count, size, run->units_per_em,
                                   dc->geometry.math_glue_delta,
                                   at.flags >> LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT, &moved));
    }
    left += moved;
    right += moved;
    /* Maths in a prose script or shifted text stands on the shifted baseline, as its glyphs do. */
    litryn_layout_unit raised;
    TRY(litryn_layout_raise(run->key.size, run->key.shift, run->key.baseline_shift, &raised));
    const litryn_text_display_color colored = cluster_color(line->spans, k);
    *out = (litryn_text_rule){.line = line->index,
                              .face = run->face,
                              .inline_start = dc->geometry.inline_start + left,
                              .inline_end = dc->geometry.inline_start + right,
                              .baseline = -raised,
                              .materialized_size = size,
                              .units_per_em = run->units_per_em,
                              .kind = LITRYN_TEXT_RULE_UNDERLINE,
                              .color = colored.color,
                              .ink = rule_ink(colored.ink),
                              .gradient = colored.gradient,
                              .line_set = 3u | LITRYN_TEXT_RULE_WHOLE,
                              .line_width = width,
                              /* From the baseline down to its top, plus half its width rounded
                               * up, which the writers' half-unit takes back exactly. */
                              .line_offset = -top + (width + 1) / 2};
    return cluster_pen(line->spans, k, run->key.size, &out->pen);
}

/* A fraction bar or radical overbar is a glyph pair on its object's cluster. */
static litryn_result math_rules(const rule_line *line)
{
    for (size_t j = 0; j < line->cluster_count; ++j)
    {
        const litryn_text_display_cluster *dc = &line->clusters[j];
        const litryn_line_compose_cluster k = source_at(line, j);
        const litryn_line_compose_run *run =
            litryn_line_compose_run_at(line->compose, k.run).record;
        if (!run->object || dc->geometry.suppressed || k.glyph_count < 2)
        {
            continue;
        }
        REQUIRE(k.first_glyph < line->compose->glyph_count &&
                k.glyph_count <= line->compose->glyph_count - k.first_glyph);
        const litryn_glyph_span glyphs = litryn_line_compose_glyphs(line->compose, k.first_glyph);
        REQUIRE(glyphs.bytes);
        for (size_t g = 0; g + 1 < k.glyph_count; ++g)
        {
            if (litryn_glyph_span_at(&glyphs, g).flags & LITRYN_TYPESETTING_GLYPH_MATH_RULE)
            {
                litryn_text_rule rule;
                TRY(math_rule(line, run, dc, &k, &glyphs, g, &rule));
                TRY(litryn_run_put_rule(line->scratch, &rule, line->budget));
                ++g;
            }
        }
    }
    return LITRYN_OK;
}

/* One decorated cluster, before joining its neighbours. */
static litryn_result cluster_rule(const rule_line *line, size_t kind, size_t j,
                                  const litryn_line_compose_cluster *k, litryn_text_rule *out,
                                  const litryn_text_display_line **style)
{
    const litryn_text_display_cluster *dc = &line->clusters[j];
    const litryn_line_compose_run *run = litryn_line_compose_run_at(line->compose, k->run).record;
    const litryn_text_display_color colored = cluster_color(line->spans, k);
    litryn_text_rule next =
        (litryn_text_rule){.line = line->index,
                           .face = run->face,
                           .inline_start = dc->geometry.inline_start < dc->geometry.inline_end
                                               ? dc->geometry.inline_start
                                               : dc->geometry.inline_end,
                           .inline_end = dc->geometry.inline_start < dc->geometry.inline_end
                                             ? dc->geometry.inline_end
                                             : dc->geometry.inline_start,

                           .units_per_em = run->units_per_em,
                           .kind = (litryn_text_rule_kind)kind,
                           .color = colored.color,
                           .ink = rule_ink(colored.ink),
                           .gradient = colored.gradient};
    TRY(litryn_layout_from_length(run->key.size, &next.materialized_size));
    if (line->turns && !line->bent)
    {
        turn_rule(&next, line->turns);
    }
    /* A script's or shifted text's lines follow its baseline. */
    litryn_layout_unit raised;
    TRY(litryn_layout_raise(run->key.size, run->key.shift, run->key.baseline_shift, &raised));
    next.baseline -= raised;
    /* An underline or overline over a Han, Hiragana, Katakana,
     * Bopomofo or Hangul run is drawn whole, as CSS's skip-ink `auto`
     * leaves it: a rule of its own beside the others. */
    static const char cjk[5][4] = {{'H', 'a', 'n', 'i'},
                                   {'H', 'i', 'r', 'a'},
                                   {'K', 'a', 'n', 'a'},
                                   {'B', 'o', 'p', 'o'},
                                   {'H', 'a', 'n', 'g'}};
    bool whole = false;
    for (size_t s = 0; !whole && s < 5; ++s)
    {
        whole = !memcmp(run->script.tag, cjk[s], 4);
    }
    next.line_set = whole ? LITRYN_TEXT_RULE_WHOLE : 0;
    /* A line drawn as a line: its paint, width, offset and dash. */
    const litryn_text_display_line *drawn = cluster_line(line->spans, kind, k);
    if (drawn)
    {
        REQUIRE(drawn->gradient <= line->paint->gradient_count);
        next.ink = drawn->color ? drawn->ink : next.ink;
        next.gradient = drawn->color ? drawn->gradient : next.gradient;
        next.color = drawn->color ? drawn->color : next.color;
        next.line_set |= drawn->set;
        if (drawn->set & 1u)
        {
            TRY(litryn_layout_text_length(run->key.size, drawn->width, &next.line_width));
            REQUIRE(next.line_width >= 0);
            next.line_width += next.line_width == 0; /* Its least, as thin as it is. */
        }
        if (drawn->set & 2u)
        {
            TRY(litryn_layout_text_length(run->key.size, drawn->offset, &next.line_offset));
        }
    }
    /* Its text's stroke goes along the edges of a line too, unless the line writes its own width:
     * that one is drawn exactly as written. */
    if (!(next.line_set & 1u))
    {
        TRY(cluster_pen(line->spans, k, run->key.size, &next.pen));
    }
    *out = next;
    *style = drawn;
    return LITRYN_OK;
}

/* One kind at a time, in visual order. A suppressed cluster contributes
 * no length and does not split a rule. */
static litryn_result decorate_kind(const rule_line *line, size_t kind)
{
    const litryn_run_decoration *d = &line->spans->decorations[kind];
    bool open = false;
    litryn_text_rule span = {0};
    const litryn_text_display_line *span_drawn = NULL;
    for (size_t j = 0; j <= line->cluster_count; ++j)
    {
        bool struck = false;
        litryn_text_rule next = {0};
        const litryn_text_display_line *drawn = NULL;
        if (j < line->cluster_count)
        {
            const litryn_glyph_geometry_cluster *dc = &line->clusters[j].geometry;
            if (dc->suppressed || dc->display_empty)
            {
                continue;
            }
            const litryn_line_compose_cluster k = source_at(line, j);
            struck = struck_cluster(d->spans, d->count, &k);
            if (struck)
            {
                TRY(cluster_rule(line, kind, j, &k, &next, &drawn));
            }
        }
        if (open && struck && next.face.value == span.face.value &&
            next.materialized_size == span.materialized_size && next.baseline == span.baseline &&
            next.units_per_em == span.units_per_em && next.color == span.color &&
            litryn_ink_equal(&next.ink, &span.ink) && next.gradient == span.gradient &&
            next.line_set == span.line_set && next.line_width == span.line_width &&
            next.line_offset == span.line_offset && litryn_text_pen_equal(&next.pen, &span.pen) &&
            litryn_text_rule_turn_equal(&next, &span) && same_dash(drawn, span_drawn))
        {
            span.inline_start =
                next.inline_start < span.inline_start ? next.inline_start : span.inline_start;
            span.inline_end = next.inline_end > span.inline_end ? next.inline_end : span.inline_end;
            continue;
        }
        if (open && span.inline_start < span.inline_end)
        {
            TRY(put_run(line, &span, span_drawn));
        }
        open = struck;
        span = next;
        span_drawn = drawn;
    }
    return LITRYN_OK;
}

litryn_result litryn_run_decorate(litryn_run_scratch *s, const litryn_line_compose_view *c,
                                  const litryn_run_paint *q, const litryn_run_spans *spans,
                                  size_t index, size_t source_cluster, bool objects, size_t budget)
{
    const litryn_run_line *l = &s->lines[index];
    rule_line line = {.compose = c,
                      .paint = q,
                      .spans = spans,
                      .scratch = s,
                      .index = index,
                      .source_cluster = source_cluster,
                      .clusters = &s->clusters[l->first_cluster],
                      .cluster_count = l->cluster_count,
                      .draws = l->draw_count,
                      .budget = budget};
    if (s->turned && line.draws)
    {
        const litryn_glyph_turn *t = &s->turns[l->first_draw];
        if (t->axes[0] || t->axes[1])
        {
            line.turns = t;
            line.bent = line_bent(t, line.draws);
        }
    }
    for (size_t k = 0; k < LITRYN_RUN_DECORATIONS; ++k)
    {
        if (spans->decorations[k].count)
        {
            TRY(decorate_kind(&line, k));
        }
    }
    return objects ? math_rules(&line) : LITRYN_OK;
}
