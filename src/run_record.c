#include "run_record.h"
#include "hash_slot.h"
#include "quantity.h"
#include "record_room.h"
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

/* Records compared and counted by their bytes hold no others than their fields'. */
_Static_assert(sizeof(litryn_run_cluster) == 32, "a packed cluster without padding");
_Static_assert(sizeof(litryn_run_draw) == 16, "a packed draw without padding");
_Static_assert(sizeof(litryn_run_placing) == 32, "a placing record without padding");
_Static_assert(sizeof(litryn_run_spacing) == 48, "a spacing record without padding");
_Static_assert(sizeof(litryn_run_line) == 48, "a run's line without padding");

static bool range(size_t first, size_t count, size_t total)
{
    return first <= total && count <= total - first;
}

static size_t smallest(size_t a, size_t b)
{
    return a < b ? a : b;
}

/* Room for `need` items of `width` bytes at *items, which has room for *room and holds `keep`:
 * grown to twice what is needed, its items kept. */
static litryn_result grow(litryn_allocator a, void **items, size_t *room, size_t keep, size_t need,
                          size_t width, size_t align)
{
    if (need <= *room)
    {
        return LITRYN_OK;
    }
    if (need > SIZE_MAX / 2 / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *made = NULL;
    TRY(litryn_allocate(a, 2 * need * width, align, &made));
    if (keep)
    {
        memcpy(made, *items, keep * width);
    }
    litryn_deallocate(a, *items, *room * width, align);
    *items = made;
    *room = 2 * need;
    return LITRYN_OK;
}

#define GROW(s, items, room, keep, need, T) \
    grow((s)->allocator, (void **)&(s)->items, &(s)->room, keep, need, sizeof(T), _Alignof(T))

_Static_assert(offsetof(litryn_text_display_color, logical_start) ==
                       offsetof(litryn_text_span, logical_start) &&
                   offsetof(litryn_text_display_color, logical_length) ==
                       offsetof(litryn_text_span, logical_length) &&
                   offsetof(litryn_text_display_line, logical_start) ==
                       offsetof(litryn_text_span, logical_start) &&
                   offsetof(litryn_text_display_line, logical_length) ==
                       offsetof(litryn_text_span, logical_length),
               "a span begins with its start and length");

size_t litryn_text_span_past(const void *spans, size_t count, size_t width, size_t at)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_span s = litryn_text_span_at(spans, width, mid);
        if (s.logical_start + s.logical_length <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

size_t litryn_text_span_over(const void *spans, size_t count, size_t width,
                             const litryn_line_compose_cluster *k)
{
    const size_t at = k->logical_start - (!k->logical_length && k->logical_start);
    const size_t i = litryn_text_span_past(spans, count, width, at);
    return i < count && litryn_text_span_at(spans, width, i).logical_start <= at ? i : count;
}

bool litryn_text_draw_style_alike(const litryn_text_draw_style *a, const litryn_text_draw_style *b)
{
    return a->materialized_size == b->materialized_size && a->units_per_em == b->units_per_em &&
           a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) &&
           !memcmp(a->axes, b->axes, sizeof(a->axes)) &&
           !memcmp(a->place, b->place, sizeof(a->place)) &&
           !memcmp(a->anchor, b->anchor, sizeof(a->anchor)) &&
           litryn_quantity_length_same(a->size, b->size) && a->stroke_width == b->stroke_width &&
           a->stroke_color == b->stroke_color && litryn_ink_equal(&a->stroke_ink, &b->stroke_ink) &&
           a->stroke_join == b->stroke_join && !memcmp(a->lean, b->lean, sizeof(a->lean));
}

/* Two styles of one record: a gradient is the one its number names in both. */
static bool style_same(const litryn_text_draw_style *a, const litryn_text_draw_style *b)
{
    return a->gradient == b->gradient && litryn_text_draw_style_alike(a, b);
}

/* x * y >> 32 for Q31.32 values, the nearest, a half away from zero; false past 64 bits. */
static bool fixed_product(int64_t x, int64_t y, int64_t *out)
{
    const litryn_u64 a = x < 0 ? -(litryn_u64)x : (litryn_u64)x;
    const litryn_u64 b = y < 0 ? -(litryn_u64)y : (litryn_u64)y;
    const litryn_u64 al = a & 0xFFFFFFFFu;
    const litryn_u64 ah = a >> 32;
    const litryn_u64 bl = b & 0xFFFFFFFFu;
    const litryn_u64 bh = b >> 32;
    /* a b = ah bh 2^64 + (ah bl + al bh) 2^32 + al bl; over 2^32, its half rounding up. */
    const litryn_u64 parts[] = {ah * bl, al * bh, (al * bl) >> 32,
                                ((al * bl) & 0xFFFFFFFFu) >= UINT64_C(0x80000000)};
    if ((ah * bh) >> 31)
    {
        return false;
    }
    litryn_u64 magnitude = (ah * bh) << 32;
    for (size_t k = 0; k < sizeof(parts) / sizeof(*parts); ++k)
    {
        if (parts[k] > (litryn_u64)INT64_MAX - magnitude)
        {
            return false;
        }
        magnitude += parts[k];
    }
    *out = (x < 0) != (y < 0) ? -(int64_t)magnitude : (int64_t)magnitude;
    return true;
}

bool litryn_text_draw_style_matrix(const litryn_text_draw_style *s, int64_t out[4],
                                   litryn_result *status)
{
    const int64_t one = INT64_C(1) << 32;
    const bool turned = litryn_text_draw_style_turned(s);
    const bool leaning = s->lean[0] || s->lean[1];
    *status = LITRYN_OK;
    if (!turned && !leaning)
    {
        return false;
    }
    if (!leaning)
    {
        memcpy(out, s->axes, 4 * sizeof(*out));
        return true;
    }
    if (!turned)
    {
        const int64_t upright[4] = {one, 0, s->lean[0], s->lean[1]};
        memcpy(out, upright, sizeof(upright));
        return true;
    }
    /* The turn M times the lean's (1, 0) and (c, d): (a, b), then (a c + c' d, b c + d' d). */
    int64_t ac;
    int64_t cd;
    int64_t bc;
    int64_t dd;
    if (!fixed_product(s->axes[0], s->lean[0], &ac) ||
        !fixed_product(s->axes[2], s->lean[1], &cd) ||
        !fixed_product(s->axes[1], s->lean[0], &bc) ||
        !fixed_product(s->axes[3], s->lean[1], &dd) || (cd > 0 && ac > INT64_MAX - cd) ||
        (cd < 0 && ac < INT64_MIN - cd) || (dd > 0 && bc > INT64_MAX - dd) ||
        (dd < 0 && bc < INT64_MIN - dd))
    {
        *status = LITRYN_ERROR_LIMIT;
        return false;
    }
    const int64_t mapped[4] = {s->axes[0], s->axes[1], ac + cd, bc + dd};
    memcpy(out, mapped, sizeof(mapped));
    return true;
}

/* A run's lean (litryn_text_draw_style.lean): its vertical scale v, its ratio in Q31.32 ties-even,
 * and -tan(slant) v; all zero for neither. */
static litryn_result glyph_lean(const litryn_typesetting_key *key, litryn_layout_unit lean[2])
{
    lean[0] = lean[1] = 0;
    if (!key->vertical_scale.numerator && !key->slant_tangent)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit v = INT64_C(1) << 32;
    if (key->vertical_scale.numerator)
    {
        REQUIRE(key->vertical_scale.denominator && !key->vertical_scale.negative);
        TRY(litryn_layout_scale_ratio(INT64_C(1) << 32, key->vertical_scale.numerator,
                                      key->vertical_scale.denominator, &v));
    }
    int64_t c;
    if (!fixed_product(-key->slant_tangent, v, &c))
    {
        return LITRYN_ERROR_LIMIT;
    }
    lean[0] = c;
    lean[1] = v;
    return LITRYN_OK;
}

/* A stroke's pen into a draw style (LANGUAGE §5): its width where set, else 1pt. */
static litryn_result stroke_style(const litryn_text_display_line *stroke,
                                  litryn_text_draw_style *style)
{
    const litryn_quantity_length point = {.absolute = {1, 72, false}, .em = {0, 1, false}};
    litryn_layout_unit width = 0;
    TRY(litryn_layout_from_length(stroke->set & 1u ? stroke->width : point, &width));
    REQUIRE(width > 0 && stroke->color);
    style->stroke_width = width;
    style->stroke_color = stroke->color;
    style->stroke_ink = stroke->ink;
    style->stroke_join = stroke->set & 8u ? stroke->join : 0;
    return LITRYN_OK;
}

/* A maths glyph's size (LANGUAGE §12): `percent` of its run's, exact. */
static litryn_result math_size(litryn_quantity_length size, litryn_u32 percent,
                               litryn_quantity_length *out)
{
    if (percent == 100)
    {
        *out = size;
        return LITRYN_OK;
    }
    litryn_quantity ratio;
    litryn_quantity product;
    litryn_quantity_outcome outcome;
    TRY(litryn_quantity_scalar(percent, 100, false, &outcome, &ratio));
    if (outcome == LITRYN_QUANTITY_EVALUATED)
    {
        TRY(litryn_quantity_binary(
            (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = size}, ratio,
            LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &product));
    }
    if (outcome != LITRYN_QUANTITY_EVALUATED || product.kind != LITRYN_QUANTITY_LENGTH)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = product.as.length;
    return LITRYN_OK;
}

litryn_result litryn_run_put_rule(litryn_run_scratch *s, const litryn_text_rule *rule,
                                  size_t budget)
{
    const size_t count = s->count.values;
    if (count >= budget || count >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(GROW(s, rules, rule_room, count, count + 1, litryn_text_rule));
    s->rules[s->count.values++] = *rule;
    return LITRYN_OK;
}

void litryn_run_scratch_release(litryn_run_scratch *s)
{
    const litryn_allocator a = s->allocator;
    litryn_deallocate(a, s->clusters, s->cluster_room * sizeof(*s->clusters),
                      _Alignof(litryn_text_display_cluster));
    litryn_deallocate(a, s->draws, s->draw_room * sizeof(*s->draws), _Alignof(litryn_text_draw));
    litryn_deallocate(a, s->turns, s->turn_room * sizeof(*s->turns), _Alignof(litryn_glyph_turn));
    litryn_deallocate(a, s->styles, s->style_room * sizeof(*s->styles),
                      _Alignof(litryn_text_draw_style));
    litryn_deallocate(a, s->colors, s->color_room * sizeof(*s->colors),
                      _Alignof(litryn_text_display_color));
    litryn_deallocate(a, s->strokes, s->stroke_room * sizeof(*s->strokes),
                      _Alignof(litryn_text_display_line));
    litryn_deallocate(a, s->digits, s->digit_room * sizeof(*s->digits), _Alignof(litryn_run_digit));
    litryn_deallocate(a, s->rules, s->rule_room * sizeof(*s->rules), _Alignof(litryn_text_rule));
    litryn_deallocate(a, s->spans, s->span_room * sizeof(*s->spans), _Alignof(litryn_text_span));
    litryn_deallocate(a, s->rule_lines, s->rule_line_room * sizeof(*s->rule_lines),
                      _Alignof(litryn_text_display_line));
    litryn_deallocate(a, s->dashes, s->dash_room * sizeof(*s->dashes),
                      _Alignof(litryn_quantity_length));
    litryn_run_uses_release(&s->uses);
    *s = (litryn_run_scratch){.allocator = a};
}

void litryn_run_scratch_begin(litryn_run_scratch *s, bool turned)
{
    s->cluster_count = s->draw_count = s->style_count = s->color_count = s->stroke_count = 0;
    s->digit_count = s->uses.count = s->line_count = 0;
    s->count = (litryn_run_rule_counts){0};
    s->resource_namespace = 0;
    s->turned = turned;
    s->after = s->unlisted = s->single = false;
}

litryn_result litryn_run_scratch_begin_line(litryn_run_scratch *s, size_t clusters, size_t draws)
{
    REQUIRE(s->line_count < LITRYN_RUN_LINES);
    if (clusters > UINT32_MAX - s->cluster_count || draws > UINT32_MAX - s->draw_count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(GROW(s, clusters, cluster_room, s->cluster_count, s->cluster_count + clusters,
             litryn_text_display_cluster));
    TRY(GROW(s, draws, draw_room, s->draw_count, s->draw_count + draws, litryn_text_draw));
    if (s->turned && draws)
    {
        TRY(GROW(s, turns, turn_room, s->draw_count, s->draw_count + draws, litryn_glyph_turn));
        memset(s->turns + s->draw_count, 0, draws * sizeof(*s->turns));
    }
    s->lines[s->line_count++] = (litryn_run_line){.first_cluster = (litryn_u32)s->cluster_count,
                                                  .first_draw = (litryn_u32)s->draw_count};
    return LITRYN_OK;
}

void litryn_run_scratch_end_line(litryn_run_scratch *s)
{
    litryn_run_line *l = &s->lines[s->line_count - 1];
    l->cluster_count = (litryn_u32)s->cluster_count - l->first_cluster;
    l->draw_count = (litryn_u32)s->draw_count - l->first_draw;
}

/* Those of composition line `l`, which holds a cluster. */
static litryn_run_bases bases_of(const litryn_line_compose_view *c,
                                 const litryn_line_compose_line *l)
{
    const litryn_line_compose_run_ref r = litryn_line_compose_run_at(c, l->first_run);
    return (litryn_run_bases){r.first_cluster, r.first_glyph, l->first_mapping, l->display_start,
                              l->logical_start};
}

litryn_run_bases litryn_run_bases_at(const litryn_line_compose_view *c, size_t first, size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(c, first + k);
        if (l.visual_cluster_count)
        {
            return bases_of(c, &l);
        }
    }
    return (litryn_run_bases){0};
}

/* The first of `count` digits, in text order, at byte `at` or after it; `count` for none. */
static size_t digit_from(const litryn_run_digit *digits, size_t count, size_t at)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (digits[mid].logical_start < at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

litryn_result litryn_run_glyph(const litryn_run_spans *spans, const litryn_line_compose_cluster *k,
                               litryn_u32 glyph, litryn_u32 *out)
{
    *out = glyph;
    const size_t i = digit_from(spans->digits, spans->digit_count, k->logical_start);
    if (i < spans->digit_count && spans->digits[i].logical_start == k->logical_start &&
        k->logical_length)
    {
        REQUIRE(k->logical_length == 1 && k->glyph_count == 1);
        *out = spans->digits[i].glyph;
    }
    return LITRYN_OK;
}

/* The style of a cluster's upright glyphs, and what it was made of: its composition run, the
 * colour and stroke over it (SIZE_MAX before the first). `at`: its place among the scratch's
 * styles once a glyph has it. */
typedef struct cluster_style
{
    size_t run, color, stroke, at;
    litryn_text_draw_style style;
} cluster_style;

/* The style of `k`'s upright glyphs, `run` its composition run, in *of: kept while the cluster
 * before it had the same run, colour and stroke. */
static litryn_result find_style(const litryn_run_paint *paint, const litryn_run_spans *spans,
                                const litryn_line_compose_run *run,
                                const litryn_line_compose_cluster *k, cluster_style *of)
{
    const size_t color =
        litryn_text_span_over(spans->colors, spans->color_count, sizeof(*spans->colors), k);
    const size_t stroke =
        litryn_text_span_over(spans->strokes, spans->stroke_count, sizeof(*spans->strokes), k);
    if (of->run == k->run && of->color == color && of->stroke == stroke)
    {
        return LITRYN_OK;
    }
    *of = (cluster_style){.run = k->run,
                          .color = color,
                          .stroke = stroke,
                          .at = SIZE_MAX,
                          .style = {.size = run->key.size, .units_per_em = run->units_per_em}};
    if (color < spans->color_count)
    {
        const litryn_text_display_color *x = &spans->colors[color];
        REQUIRE(x->gradient <= paint->gradient_count);
        of->style.color = x->color;
        of->style.ink = x->ink;
        of->style.gradient = x->gradient;
    }
    if (stroke < spans->stroke_count)
    {
        TRY(stroke_style(&spans->strokes[stroke], &of->style));
    }
    TRY(glyph_lean(&run->key, of->style.lean));
    return litryn_layout_from_length(of->style.size, &of->style.materialized_size);
}

/* The number of `style` among the scratch's styles: the last one's when it is like it, else a new
 * one's. */
static litryn_result number_style(litryn_run_scratch *s, const litryn_text_draw_style *style,
                                  size_t *out)
{
    if (!s->style_count || !style_same(style, &s->styles[s->style_count - 1]))
    {
        TRY(GROW(s, styles, style_room, s->style_count, s->style_count + 1,
                 litryn_text_draw_style));
        s->styles[s->style_count++] = *style;
    }
    *out = s->style_count - 1;
    return LITRYN_OK;
}

/* A glyph that changes its cluster's style. */
static litryn_result glyph_style(const litryn_line_compose_run *run, litryn_u32 flags,
                                 const litryn_glyph_turn *turn, litryn_text_draw_style *style)
{
    if (flags & LITRYN_TYPESETTING_GLYPH_MATH)
    {
        style->lean[0] = style->lean[1] = 0;
        TRY(math_size(run->key.size, flags >> LITRYN_TYPESETTING_GLYPH_PERCENT_SHIFT & 0xFFu,
                      &style->size));
        TRY(litryn_layout_from_length(style->size, &style->materialized_size));
    }
    if (turn)
    {
        memcpy(style->axes, turn->axes, sizeof(style->axes));
        memcpy(style->place, turn->place, sizeof(style->place));
        memcpy(style->anchor, turn->anchor, sizeof(style->anchor));
    }
    return LITRYN_OK;
}

litryn_result litryn_run_check_style(const litryn_run_paint *paint, const litryn_run_spans *spans,
                                     const litryn_line_compose_run *run,
                                     const litryn_line_compose_cluster *k, litryn_u32 flags,
                                     const litryn_glyph_turn *turn,
                                     const litryn_text_draw_style *style)
{
    cluster_style of = {.run = SIZE_MAX};
    TRY(find_style(paint, spans, run, k, &of));
    TRY(glyph_style(run, run->object ? flags : 0, turn, &of.style));
    REQUIRE(style_same(&of.style, style));
    return LITRYN_OK;
}

/* Draw `d`'s style, of the glyph shaped with `flags` in `run`, which stands as `turn` says (NULL
 * upright): its cluster's, a maths glyph at its level's size without a lean, a turned one with its
 * turn. */
static litryn_result give_style(litryn_run_scratch *s, const litryn_line_compose_run *run,
                                litryn_u32 flags, const litryn_glyph_turn *turn, cluster_style *of,
                                litryn_text_draw *d)
{
    const bool math = (flags & LITRYN_TYPESETTING_GLYPH_MATH) != 0;
    if (!math && !turn)
    {
        /* Its cluster's: numbered once, while no other style follows it. */
        if (of->at == SIZE_MAX || of->at + 1 != s->style_count)
        {
            TRY(number_style(s, &of->style, &of->at));
        }
        d->style = (litryn_u32)of->at;
        return LITRYN_OK;
    }
    litryn_text_draw_style style = of->style;
    TRY(glyph_style(run, flags, turn, &style));
    size_t at;
    TRY(number_style(s, &style, &at));
    d->style = (litryn_u32)at;
    return LITRYN_OK;
}

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        const litryn_u64 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* How far number a stands behind b. */
static litryn_result behind(size_t a, size_t b, int32_t *out)
{
    const size_t by = a > b ? a - b : b - a;
    if (by > INT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a > b ? (int32_t)by : -(int32_t)by;
    return LITRYN_OK;
}

/* How far a line's numbers `own` stand behind its run's. */
static litryn_result line_behind(const litryn_run_bases *own, const litryn_run_bases *run,
                                 litryn_run_line *line)
{
    TRY(behind(own->source_cluster, run->source_cluster, &line->source_cluster));
    TRY(behind(own->source_glyph, run->source_glyph, &line->source_glyph));
    TRY(behind(own->mapping, run->mapping, &line->mapping));
    TRY(behind(own->text, run->text, &line->text));
    return behind(own->logical, run->logical, &line->logical);
}

/* The colours and strokes and each kind's intervals are all on logical
 * text. A generated insertion after a break may read the previous byte. */
static bool decorated(const litryn_run_spans *x)
{
    return x->decorations[0].count || x->decorations[1].count || x->decorations[2].count;
}

static bool drawn(const litryn_run_spans *x)
{
    return x->color_count || x->stroke_count || x->digit_count || decorated(x);
}

/* Composition line `composed` for the scratch's `line`: each cluster's text and direction, each
 * draw's style, every number counted from the line's own. Each record is checked against the
 * composition and the fonts as it is read: its mappings, its run, its face and glyph. */
static litryn_result line_facts(const litryn_line_compose_view *c, size_t composed,
                                const litryn_run_bases *bases, const litryn_run_paint *paint,
                                const litryn_run_spans *spans, litryn_run_scratch *s, size_t index,
                                size_t budget)
{
    litryn_run_line *line = &s->lines[index];
    line->first_rule = (litryn_u32)s->count.values;
    bool objects = false;
    const litryn_line_compose_line l = litryn_line_compose_line_at(c, composed);
    REQUIRE(l.visual_cluster_count == line->cluster_count &&
            range(l.first_mapping, l.mapping_count, c->mapping_count));
    for (size_t j = 0; j < l.mapping_count; ++j)
    {
        const litryn_line_compose_mapping m =
            litryn_line_compose_mapping_at(c, l.first_mapping + j);
        REQUIRE(m.line == composed && range(m.display_start, m.display_length, c->display_length));
    }
    if (!line->cluster_count)
    {
        REQUIRE(!line->draw_count);
        return LITRYN_OK;
    }
    REQUIRE(l.first_run < c->run_count);
    const litryn_run_bases own = bases_of(c, &l);
    TRY(line_behind(&own, bases, line));
    litryn_line_compose_reader clusters = litryn_line_compose_read(c);
    litryn_line_compose_glyph_reader glyphs = litryn_line_compose_read_glyphs(c);
    cluster_style of = {.run = SIZE_MAX};
    /* Consecutive clusters share a run: it and its font are read once. */
    size_t read = SIZE_MAX;
    const litryn_line_compose_run *run = NULL;
    litryn_font_resource font = {0};
    litryn_u64 scale[2] = {0, 0};
    size_t g = 0;
    for (size_t i = 0; i < line->cluster_count; ++i)
    {
        litryn_text_display_cluster *x = &s->clusters[line->first_cluster + i];
        const size_t source = x->geometry.source_cluster;
        REQUIRE(source < c->cluster_count && x->geometry.visual_ordinal == i &&
                x->geometry.first_glyph == g &&
                range(g, x->geometry.glyph_count, line->draw_count));
        const litryn_line_compose_cluster k = litryn_line_compose_read_cluster(&clusters, source);
        REQUIRE(k.run < c->run_count && k.first_mapping >= l.first_mapping &&
                range(k.first_mapping - l.first_mapping, k.mapping_count, l.mapping_count));
        if (k.run != read)
        {
            const litryn_line_compose_run_ref at = litryn_line_compose_run_at(c, k.run);
            read = k.run;
            run = at.record;
            objects = objects || run->object;
            REQUIRE(at.line == composed && run->units_per_em);
            if (paint->resources)
            {
                TRY(litryn_font_resources_get(paint->resources, paint->resource_namespace,
                                              run->face.value, &font));
                REQUIRE(font.units_per_em == run->units_per_em);
            }
        }
        /* Modular, as a reader adds them again. */
        x->geometry.source_cluster = (litryn_u32)(source - own.source_cluster);
        x->logical_start = k.logical_start - own.logical;
        x->logical_length = k.logical_length;
        x->first_mapping = (litryn_u32)(k.first_mapping - own.mapping);
        x->mapping_count = k.mapping_count;
        x->text_start = k.display_start - own.text;
        x->text_length = k.display_length;
        x->level = run->level;
        x->direction = run->direction;
        if (x->geometry.glyph_count)
        {
            TRY(find_style(paint, spans, run, &k, &of));
        }
        for (const size_t end = g + x->geometry.glyph_count; g < end; ++g)
        {
            litryn_text_draw *d = &s->draws[line->first_draw + g];
            litryn_glyph_geometry_glyph *y = &d->geometry;
            REQUIRE(y->cluster == i && y->source_cluster == source &&
                    y->source_glyph >= k.first_glyph &&
                    y->source_glyph - k.first_glyph < k.glyph_count &&
                    y->face.value == run->face.value);
            TRY(litryn_run_glyph(spans, &k, y->glyph, &y->glyph));
            REQUIRE(!paint->resources || y->glyph < font.glyph_count);
            if (y->horizontal_scale_numerator != scale[0] ||
                y->horizontal_scale_denominator != scale[1])
            {
                scale[0] = y->horizontal_scale_numerator;
                scale[1] = y->horizontal_scale_denominator;
                REQUIRE(scale[0] && scale[1] && gcd(scale[0], scale[1]) == 1);
            }
            const litryn_glyph_turn *turn = s->turned ? &s->turns[line->first_draw + g] : NULL;
            TRY(give_style(
                s, run,
                run->object ? litryn_line_compose_read_glyph(&glyphs, y->source_glyph).flags : 0,
                turn && (turn->axes[0] || turn->axes[1]) ? turn : NULL, &of, d));
            y->source_cluster = x->geometry.source_cluster;
            y->source_glyph -= (litryn_u32)own.source_glyph;
            line->first_style = g ? line->first_style : d->style;
            line->last_style = d->style;
        }
    }
    REQUIRE(g == line->draw_count);
    return paint->resources && (objects || decorated(spans))
               ? litryn_run_decorate(s, c, paint, spans, index, own.source_cluster, objects, budget)
               : LITRYN_OK;
}

/* An insertion at a line break takes the preceding byte's paint. A paragraph's
 * first line has no such byte, even when the previous paragraph ends at its start.
 * Lines need not be in text order. */
static bool key_bytes(const litryn_line_compose_view *c, size_t first, size_t count, size_t *from,
                      size_t *to)
{
    const litryn_line_compose_line start = litryn_line_compose_line_at(c, first);
    *from = start.logical_start;
    *to = *from + start.logical_length;
    for (size_t k = 1; k < count; ++k)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(c, first + k);
        const size_t end = l.logical_start + l.logical_length;
        *from = smallest(*from, l.logical_start);
        *to = end > *to ? end : *to;
    }
    const bool after =
        *from && first && litryn_line_compose_line_at(c, first - 1).paragraph == start.paragraph;
    *from -= after;
    return after;
}

/* A span clipped to bytes [from, to), which it reaches into, and counted from `from`. */
static void clip(size_t *start, size_t *length, size_t from, size_t to)
{
    const size_t end = smallest(*start + *length, to);
    *start = *start > from ? *start : from;
    *length = end - *start;
    *start -= from;
}

static litryn_text_display_color color_in(litryn_text_display_color x, size_t from, size_t to)
{
    clip(&x.logical_start, &x.logical_length, from, to);
    return x;
}

static litryn_text_display_line stroke_in(litryn_text_display_line x, size_t from, size_t to)
{
    clip(&x.logical_start, &x.logical_length, from, to);
    return x;
}

static bool color_same(const litryn_text_display_color *a, const litryn_text_display_color *b)
{
    return a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->color == b->color && a->gradient == b->gradient && litryn_ink_equal(&a->ink, &b->ink);
}

static bool digit_same(const litryn_run_digit *a, const litryn_run_digit *b)
{
    return a->logical_start == b->logical_start && a->glyph == b->glyph && a->shown == b->shown;
}

/* What stroke_style reads of a stroke. */
static bool stroke_same(const litryn_text_display_line *a, const litryn_text_display_line *b)
{
    return a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->set == b->set && a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) &&
           (!(a->set & 1u) || litryn_quantity_length_same(a->width, b->width)) &&
           (!(a->set & 8u) || a->join == b->join);
}

static bool line_same(const litryn_text_display_line *a, const litryn_text_display_line *b)
{
    return stroke_same(a, b) && a->gradient == b->gradient &&
           (!(a->set & 2u) || litryn_quantity_length_same(a->offset, b->offset)) &&
           a->dash_count == b->dash_count && (!a->dash_count || a->dash == b->dash);
}

/* One walk to take the key (scratch) or to check it (held). No allocation
 * on a check. A missing rule value need not mean a missing input: a span
 * may have covered only part of a grapheme. */
static litryn_result rule_key(const litryn_run_paint *paint, const litryn_run_spans *drawn_in,
                              size_t from, size_t to, litryn_run_scratch *s,
                              const litryn_run_rules *held)
{
    size_t spans = 0;
    size_t lines = 0;
    size_t dashes = 0;
    for (size_t kind = 0; kind < 3; ++kind)
    {
        const litryn_run_decoration *d = &drawn_in->decorations[kind];
        for (size_t i = litryn_text_span_past(d->spans, d->count, sizeof(*d->spans), from);
             i < d->count && d->spans[i].logical_start < to; ++i)
        {
            litryn_text_span x = d->spans[i];
            clip(&x.logical_start, &x.logical_length, from, to);
            if (s)
            {
                TRY(GROW(s, spans, span_room, spans, spans + 1, litryn_text_span));
                s->spans[spans] = x;
            }
            else
            {
                REQUIRE(held && spans < held->count.spans[kind] &&
                        x.logical_start == held->spans[spans].logical_start &&
                        x.logical_length == held->spans[spans].logical_length);
            }
            ++spans;
        }
        for (size_t i = litryn_text_span_past(d->lines, d->line_count, sizeof(*d->lines), from);
             i < d->line_count && d->lines[i].logical_start < to; ++i)
        {
            const litryn_text_display_line x = stroke_in(d->lines[i], from, to);
            if (s)
            {
                s->single = s->single || x.gradient;
                TRY(GROW(s, rule_lines, rule_line_room, lines, lines + 1,
                         litryn_text_display_line));
                s->rule_lines[lines] = x;
            }
            else
            {
                REQUIRE(held && lines < held->count.lines[kind] &&
                        line_same(&x, &held->lines[lines]));
            }
            ++lines;
            if (x.dash_count)
            {
                const litryn_quantity_length *dash = NULL;
                size_t n = 0;
                REQUIRE(paint->stops && litryn_stop_table_dash(paint->stops, x.dash, &dash, &n) &&
                        n == x.dash_count);
                if (n > SIZE_MAX - dashes)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                if (s)
                {
                    TRY(GROW(s, dashes, dash_room, dashes, dashes + n, litryn_quantity_length));
                    memcpy(s->dashes + dashes, dash, n * sizeof(*dash));
                }
                else
                {
                    REQUIRE(held && dashes + n <= held->count.dashes);
                    for (size_t k = 0; k < n; ++k)
                    {
                        REQUIRE(litryn_quantity_length_same(dash[k], held->dashes[dashes + k]));
                    }
                }
                dashes += n;
            }
        }
        if (s)
        {
            s->count.spans[kind] = spans;
            s->count.lines[kind] = lines;
            s->count.dashes = dashes;
        }
        else if (held)
        {
            REQUIRE(spans == held->count.spans[kind] && lines == held->count.lines[kind]);
        }
    }
    REQUIRE(!held || dashes == held->count.dashes);
    return LITRYN_OK;
}

static bool decorated_key(const litryn_run_rules *rules)
{
    return rules && (rules->count.spans[2] || rules->count.lines[2]);
}

/* A digit counted from logical byte `base`. */
static litryn_run_digit digit_in(litryn_run_digit x, size_t base)
{
    x.logical_start -= base;
    return x;
}

/* What the styles of the scratch's lines, composition lines from `first` on, follow from
 * (litryn_run_record.colors), and the digits they show, counted from logical byte `base`. */
static litryn_result take_key(const litryn_line_compose_view *c, size_t first, size_t base,
                              const litryn_run_paint *paint, const litryn_run_spans *spans,
                              litryn_run_scratch *s)
{
    s->resource_namespace = paint->resource_namespace;
    s->single = s->turned;
    if (!drawn(spans))
    {
        return LITRYN_OK;
    }
    size_t from;
    size_t to;
    const bool after = key_bytes(c, first, s->line_count, &from, &to);
    for (size_t i = digit_from(spans->digits, spans->digit_count, from + after);
         i < spans->digit_count && spans->digits[i].logical_start < to; ++i)
    {
        TRY(GROW(s, digits, digit_room, s->digit_count, s->digit_count + 1, litryn_run_digit));
        s->digits[s->digit_count++] = digit_in(spans->digits[i], base);
    }
    if (s->single)
    {
        return LITRYN_OK;
    }
    for (size_t i =
             litryn_text_span_past(spans->colors, spans->color_count, sizeof(*spans->colors), from);
         i < spans->color_count && spans->colors[i].logical_start < to; ++i)
    {
        if (spans->colors[i].gradient)
        {
            s->single = true;
            s->color_count = 0;
            return LITRYN_OK;
        }
        TRY(GROW(s, colors, color_room, s->color_count, s->color_count + 1,
                 litryn_text_display_color));
        s->colors[s->color_count++] = color_in(spans->colors[i], from, to);
    }
    for (size_t i = litryn_text_span_past(spans->strokes, spans->stroke_count,
                                          sizeof(*spans->strokes), from);
         i < spans->stroke_count && spans->strokes[i].logical_start < to; ++i)
    {
        TRY(GROW(s, strokes, stroke_room, s->stroke_count, s->stroke_count + 1,
                 litryn_text_display_line));
        s->strokes[s->stroke_count++] = stroke_in(spans->strokes[i], from, to);
    }
    if (decorated(spans))
    {
        TRY(rule_key(paint, spans, from, to, s, NULL));
    }
    s->after =
        after && (s->color_count || s->stroke_count || s->count.spans[2] || s->count.lines[2]);
    return LITRYN_OK;
}

static const litryn_run_paint unpainted = {0};

litryn_result litryn_run_record_make(litryn_allocator a, const litryn_line_compose_view *c,
                                     size_t first, const litryn_run_paint *paint, size_t budget,
                                     litryn_run_scratch *s, litryn_run_record **out)
{
    REQUIRE(c && s && out && s->line_count && range(first, s->line_count, c->line_count));
    paint = paint ? paint : &unpainted;
    litryn_run_spans spans;
    TRY(litryn_run_paint_spans(paint, litryn_line_compose_line_at(c, first).paragraph, &spans));
    const litryn_run_bases bases = litryn_run_bases_at(c, first, s->line_count);
    TRY(take_key(c, first, bases.logical, paint, &spans, s));
    for (size_t k = 0; k < s->line_count; ++k)
    {
        TRY(line_facts(c, first + k, &bases, paint, &spans, s, k, budget));
    }
    return litryn_run_record_pack(a, s, out);
}

bool litryn_run_record_holds(const litryn_run_record *r, const litryn_line_compose_view *c,
                             size_t first, const litryn_run_paint *paint)
{
    paint = paint ? paint : &unpainted;
    if (!r || !c || !r->line_count || !range(first, r->line_count, c->line_count) || r->single ||
        r->resource_namespace != paint->resource_namespace)
    {
        return false;
    }
    litryn_run_spans spans;
    if (litryn_run_paint_spans(paint, litryn_line_compose_line_at(c, first).paragraph, &spans) !=
        LITRYN_OK)
    {
        return false; /* Whoever makes it again is told why. */
    }
    if (!drawn(&spans))
    {
        return !r->color_count && !r->stroke_count && !r->digit_count && !decorated_key(r->rules);
    }
    size_t from;
    size_t to;
    const bool after = key_bytes(c, first, r->line_count, &from, &to);
    size_t n = 0;
    const size_t base =
        spans.digit_count ? litryn_run_bases_at(c, first, r->line_count).logical : 0;
    for (size_t i = digit_from(spans.digits, spans.digit_count, from + after);
         i < spans.digit_count && spans.digits[i].logical_start < to; ++i, ++n)
    {
        const litryn_run_digit x = digit_in(spans.digits[i], base);
        if (n == r->digit_count || !digit_same(&x, &r->digits[n]))
        {
            return false;
        }
    }
    if (n != r->digit_count)
    {
        return false;
    }
    n = 0;
    for (size_t i =
             litryn_text_span_past(spans.colors, spans.color_count, sizeof(*spans.colors), from);
         i < spans.color_count && spans.colors[i].logical_start < to; ++i, ++n)
    {
        const litryn_text_display_color x = color_in(spans.colors[i], from, to);
        if (n == r->color_count || !color_same(&x, &r->colors[n]))
        {
            return false;
        }
    }
    if (n != r->color_count)
    {
        return false;
    }
    n = 0;
    for (size_t i =
             litryn_text_span_past(spans.strokes, spans.stroke_count, sizeof(*spans.strokes), from);
         i < spans.stroke_count && spans.strokes[i].logical_start < to; ++i, ++n)
    {
        const litryn_text_display_line x = stroke_in(spans.strokes[i], from, to);
        if (n == r->stroke_count || !stroke_same(&x, &r->strokes[n]))
        {
            return false;
        }
    }
    const bool key = decorated_key(r->rules);
    return n == r->stroke_count &&
           (after == r->after || (!r->color_count && !r->stroke_count && !key)) &&
           (decorated(&spans) ? rule_key(paint, &spans, from, to, NULL, r->rules) == LITRYN_OK
                              : !key);
}

unsigned char litryn_run_shown(const litryn_run_record *r, size_t i)
{
    if (!r->digit_count)
    {
        return 0;
    }
    const litryn_text_display_cluster c = litryn_run_cluster_own(r, i);
    const size_t at = c.logical_start + (size_t)r->lines[r->clusters[i].line].logical;
    for (size_t k = 0; k < r->digit_count; ++k)
    {
        if (r->digits[k].logical_start == at)
        {
            return c.logical_length ? (unsigned char)r->digits[k].shown : 0;
        }
    }
    return 0;
}

litryn_result litryn_run_uses_begin(litryn_run_uses *s, size_t most)
{
    s->count = s->slots = 0;
    if (!most)
    {
        return LITRYN_OK;
    }
    size_t n = 16;
    while (n / 2 < most)
    {
        if (n > SIZE_MAX / 2 / sizeof(litryn_u64))
        {
            return LITRYN_ERROR_LIMIT;
        }
        n *= 2;
    }
    TRY(GROW(s, uses, use_room, 0, most, litryn_u64));
    TRY(GROW(s, scratch, scratch_room, 0, n, litryn_u64));
    memset(s->scratch, 0, n * sizeof(litryn_u64));
    s->slots = n;
    return LITRYN_OK;
}

void litryn_run_uses_add(litryn_run_uses *s, litryn_u64 key)
{
    litryn_u64 *table = s->scratch;
    const size_t mask = s->slots - 1;
    size_t at = litryn_hash_slot(key, mask);
    while (table[at])
    {
        if (table[at] == key)
        {
            return;
        }
        at = (at + 1) & mask;
    }
    table[at] = key;
    s->uses[s->count++] = key;
}

void litryn_run_uses_release(litryn_run_uses *s)
{
    litryn_deallocate(s->allocator, s->uses, s->use_room * sizeof(*s->uses), _Alignof(litryn_u64));
    litryn_deallocate(s->allocator, s->scratch, s->scratch_room * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    *s = (litryn_run_uses){.allocator = s->allocator};
}

/* The outlines of the scratch's draws, each once in the order of first use, or none (unlisted). */
static litryn_result list_uses(litryn_run_scratch *s)
{
    s->uses.count = 0;
    s->unlisted = false;
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        if (litryn_font_face_outlines(s->draws[i].geometry.face.value) > UINT32_MAX)
        {
            s->unlisted = true;
            return LITRYN_OK;
        }
    }
    TRY(litryn_run_uses_begin(&s->uses, s->draw_count));
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        const litryn_glyph_geometry_glyph *g = &s->draws[i].geometry;
        litryn_run_uses_add(&s->uses, litryn_font_face_outlines(g->face.value) << 32 | g->glyph);
    }
    return LITRYN_OK;
}

enum
{
    /* An equal spacing record among this many before it is named again. */
    RECENT = 4
};

/* One choice of representation per cluster and draw in the temporary space that held the
 * glyph use index. The line and indices suffice to write it once the block's size is known. */
typedef struct packing
{
    litryn_u32 extra;
    unsigned char face, scale, line, flags;
} packing;

_Static_assert(sizeof(packing) == sizeof(litryn_u64) && _Alignof(packing) <= _Alignof(litryn_u64),
               "one word per cluster or draw");

typedef struct packer
{
    packing *clusters, *draws;
    size_t placing_count, spacing_count, wide_cluster_count, wide_draw_count;
    size_t face_count, scale_count, last_face, last_scale;
    litryn_run_spacing recent[RECENT];
    litryn_u64 faces[LITRYN_RUN_TABLE], scales[2 * LITRYN_RUN_TABLE];
} packer;

static bool narrow16(size_t v)
{
    return v <= UINT16_MAX;
}

static bool narrow32(litryn_layout_unit v)
{
    return v >= INT32_MIN && v <= INT32_MAX;
}

/* Whether v is a 40-bit signed number: a high byte and a low word. */
static bool narrow40(litryn_layout_unit v)
{
    return v >= -(INT64_C(1) << 39) && v < (INT64_C(1) << 39);
}

static litryn_u32 low32(litryn_layout_unit v)
{
    return (litryn_u32)((litryn_u64)v & UINT32_MAX);
}

static signed char high8(litryn_layout_unit v)
{
    return (signed char)((v - (litryn_layout_unit)low32(v)) / INT64_C(4294967296));
}

/* a + b in *a, false past 64 bits. */
static bool sum(litryn_layout_unit *a, litryn_layout_unit b)
{
    if ((b > 0 && *a > INT64_MAX - b) || (b < 0 && *a < INT64_MIN - b))
    {
        return false;
    }
    *a += b;
    return true;
}

static litryn_run_spacing spacing_of(const litryn_glyph_geometry_cluster *g)
{
    return (litryn_run_spacing){.word_space_delta = g->word_space_delta,
                                .tracking_delta = g->tracking_delta,
                                .fixed_tracking = g->fixed_tracking,
                                .desired_word_space = g->desired_word_space,
                                .desired_letter_spacing = g->desired_letter_spacing,
                                .math_glue_delta = g->math_glue_delta};
}

/* Whether a cluster, the ordinal-th of its line, is packed: every number fits its field, and it
 * ends where a reader will find it to (litryn_run_cluster_own). */
static bool cluster_fits(const litryn_text_display_cluster *x, size_t ordinal)
{
    const litryn_glyph_geometry_cluster *g = &x->geometry;
    if (!narrow40(g->inline_start) || !narrow32(g->shape_advance) || g->visual_ordinal != ordinal ||
        !narrow16(g->source_cluster) || !narrow16(g->first_glyph) || g->glyph_count > UINT8_MAX ||
        !narrow16(x->first_mapping) || x->mapping_count > UINT8_MAX || !narrow16(x->text_start) ||
        !narrow16(x->text_length) || !narrow16(x->logical_start) || !narrow16(x->logical_length) ||
        (unsigned)x->direction > 3)
    {
        return false;
    }
    const litryn_run_spacing s = spacing_of(g);
    litryn_layout_unit spaces = s.word_space_delta;
    litryn_layout_unit end = g->inline_start + g->shape_advance;
    return sum(&spaces, s.tracking_delta) && sum(&spaces, s.fixed_tracking) &&
           sum(&spaces, s.desired_word_space) && sum(&spaces, s.desired_letter_spacing) &&
           sum(&spaces, s.math_glue_delta) && sum(&end, spaces) && end == g->inline_end;
}

/* The number of spacing record `s`: that of an equal one just before, else a new one's. */
static size_t number_spacing(packer *p, const litryn_run_spacing *s)
{
    for (size_t i = p->spacing_count; i-- > 0 && p->spacing_count - i <= RECENT;)
    {
        if (!memcmp(&p->recent[i % RECENT], s, sizeof(*s)))
        {
            return i;
        }
    }
    p->recent[p->spacing_count % RECENT] = *s;
    return p->spacing_count++;
}

/* Cluster i of the scratch, the ordinal-th of its run's line `line`: whether it was packed, not
 * kept whole. */
static bool pack_cluster(packer *p, const litryn_run_scratch *s, size_t i, size_t line,
                         size_t ordinal)
{
    const litryn_text_display_cluster *x = &s->clusters[i];
    const litryn_glyph_geometry_cluster *g = &x->geometry;
    packing out = {.line = (unsigned char)line};
    const bool fits = cluster_fits(x, ordinal);
    if (fits)
    {
        const litryn_run_spacing spacing = spacing_of(g);
        const bool spaced = spacing.word_space_delta || spacing.tracking_delta ||
                            spacing.fixed_tracking || spacing.desired_word_space ||
                            spacing.desired_letter_spacing || spacing.math_glue_delta;
        out.extra = spaced ? (litryn_u32)number_spacing(p, &spacing) : 0;
        out.flags = (unsigned char)((g->suppressed ? LITRYN_RUN_SUPPRESSED : 0u) |
                                    (g->display_empty ? LITRYN_RUN_EMPTY : 0u) |
                                    (spaced ? LITRYN_RUN_SPACED : 0u) |
                                    (unsigned)x->direction << LITRYN_RUN_DIRECTION_SHIFT);
    }
    else
    {
        out.flags = LITRYN_RUN_WIDE;
        out.extra = (litryn_u32)p->wide_cluster_count;
        ++p->wide_cluster_count;
    }
    p->clusters[i] = out;
    return fits;
}

/* Entry `value`, `width` numbers, of a table, added when new: SIZE_MAX when the table is full. */
static size_t table_entry(litryn_u64 *table, size_t *count, size_t width, const litryn_u64 *value,
                          size_t *last)
{
    if (*last < *count && !memcmp(&table[*last * width], value, width * sizeof(*value)))
    {
        return *last;
    }
    for (size_t i = 0; i < *count; ++i)
    {
        if (!memcmp(&table[i * width], value, width * sizeof(*value)))
        {
            return *last = i;
        }
    }
    if (*count == LITRYN_RUN_TABLE)
    {
        return SIZE_MAX;
    }
    memcpy(&table[*count * width], value, width * sizeof(*value));
    return *last = (*count)++;
}

/* Draw i of the scratch, on its run's line `line`, of cluster `of`, which was packed (`stands`) or
 * kept whole. */
static void pack_draw(packer *p, const litryn_run_scratch *s, size_t i, size_t line,
                      const litryn_glyph_geometry_cluster *of, bool stands)
{
    const litryn_text_draw *x = &s->draws[i];
    const litryn_glyph_geometry_glyph *g = &x->geometry;
    const litryn_u64 scale[2] = {g->horizontal_scale_numerator, g->horizontal_scale_denominator};
    const size_t face = table_entry(p->faces, &p->face_count, 1, &g->face.value, &p->last_face);
    const size_t scaled = table_entry(p->scales, &p->scale_count, 2, scale, &p->last_scale);
    packing out = {.line = (unsigned char)line};
    if (face != SIZE_MAX && scaled != SIZE_MAX && narrow16(g->glyph) && narrow16(g->source_glyph) &&
        narrow16(g->cluster) && narrow16(x->style) && g->source_cluster == of->source_cluster)
    {
        const bool placed = !stands || g->inline_origin != of->inline_start || g->block_origin ||
                            g->inline_advance != of->shape_advance || g->block_advance;
        out.face = (unsigned char)face;
        out.scale = (unsigned char)scaled;
        if (placed)
        {
            out.flags = LITRYN_RUN_PLACED;
            out.extra = (litryn_u32)p->placing_count;
            ++p->placing_count;
        }
    }
    else
    {
        out.flags = LITRYN_RUN_WIDE;
        out.extra = (litryn_u32)p->wide_draw_count;
        ++p->wide_draw_count;
    }
    p->draws[i] = out;
}

/* Lines must account for the whole scratch, with each cluster's draws together and in order. */
static bool pack_lines(packer *p, const litryn_run_scratch *s)
{
    size_t clusters = 0;
    size_t draws = 0;
    for (size_t n = 0; n < s->line_count; ++n)
    {
        const litryn_run_line *l = &s->lines[n];
        if (l->first_cluster != clusters || l->first_draw != draws ||
            !range(clusters, l->cluster_count, s->cluster_count) ||
            !range(draws, l->draw_count, s->draw_count))
        {
            return false;
        }
        clusters += l->cluster_count;
        draws += l->draw_count;
        size_t g = 0;
        for (size_t k = 0; k < l->cluster_count; ++k)
        {
            const litryn_glyph_geometry_cluster *of = &s->clusters[l->first_cluster + k].geometry;
            const bool stands = pack_cluster(p, s, l->first_cluster + k, n, k);
            if (of->first_glyph != g || !range(g, of->glyph_count, l->draw_count))
            {
                return false;
            }
            for (const size_t end = g + of->glyph_count; g < end; ++g)
            {
                pack_draw(p, s, l->first_draw + g, n, of, stands);
            }
        }
        if (g != l->draw_count)
        {
            return false;
        }
    }
    return clusters == s->cluster_count && draws == s->draw_count;
}

/* The first cluster to name each spacing supplies it. Later clusters can share that index. */
static void write_clusters(const litryn_run_scratch *s, const packing *entries,
                           litryn_run_cluster *clusters, litryn_run_spacing *spacings,
                           litryn_text_display_cluster *wide_clusters)
{
    size_t next = 0;
    for (size_t i = 0; i < s->cluster_count; ++i)
    {
        const packing *c = &entries[i];
        litryn_run_cluster entry = {.line = c->line, .flags = c->flags, .extra = c->extra};
        const litryn_text_display_cluster *x = &s->clusters[i];
        const litryn_glyph_geometry_cluster *g = &x->geometry;
        if (c->flags & LITRYN_RUN_WIDE)
        {
            wide_clusters[c->extra] = *x;
        }
        else
        {
            entry.inline_start = low32(g->inline_start);
            entry.inline_start_high = high8(g->inline_start);
            entry.shape_advance = (int32_t)g->shape_advance;
            entry.source_cluster = (uint16_t)g->source_cluster;
            entry.first_draw = (uint16_t)g->first_glyph;
            entry.draw_count = (unsigned char)g->glyph_count;
            entry.first_mapping = (uint16_t)x->first_mapping;
            entry.mapping_count = (unsigned char)x->mapping_count;
            entry.text_start = (uint16_t)x->text_start;
            entry.text_length = (uint16_t)x->text_length;
            entry.logical_start = (uint16_t)x->logical_start;
            entry.logical_length = (uint16_t)x->logical_length;
            entry.level = x->level;
            if ((c->flags & LITRYN_RUN_SPACED) && c->extra == next)
            {
                spacings[next++] = spacing_of(g);
            }
        }
        clusters[i] = entry;
    }
}

static void write_draws(const litryn_run_scratch *s, const packing *entries, litryn_run_draw *draws,
                        litryn_run_placing *placings, litryn_text_draw *wide_draws)
{
    for (size_t i = 0; i < s->draw_count; ++i)
    {
        const packing *d = &entries[i];
        litryn_run_draw entry = {.line = d->line,
                                 .flags = d->flags,
                                 .extra = d->extra,
                                 .face = d->face,
                                 .scale = d->scale};
        const litryn_text_draw *x = &s->draws[i];
        const litryn_glyph_geometry_glyph *g = &x->geometry;
        if (d->flags & LITRYN_RUN_WIDE)
        {
            wide_draws[d->extra] = *x;
        }
        else
        {
            entry.glyph = (uint16_t)g->glyph;
            entry.source_glyph = (uint16_t)g->source_glyph;
            entry.cluster = (uint16_t)g->cluster;
            entry.style = (uint16_t)x->style;
            if (d->flags & LITRYN_RUN_PLACED)
            {
                placings[d->extra] = (litryn_run_placing){.inline_origin = g->inline_origin,
                                                          .block_origin = g->block_origin,
                                                          .inline_advance = g->inline_advance,
                                                          .block_advance = g->block_advance};
            }
        }
        draws[i] = entry;
    }
}

static litryn_u64 mix(litryn_u64 h, litryn_u64 x)
{
    h ^= x + UINT64_C(0x9e3779b97f4a7c15) + (h << 6) + (h >> 2);
    return h;
}

/* litryn_run_record.shape. */
static litryn_u64 shape_of(const litryn_run_scratch *s)
{
    litryn_u64 h = s->line_count;
    for (size_t n = 0; n < s->line_count; ++n)
    {
        const litryn_run_line *l = &s->lines[n];
        h = mix(h, l->cluster_count);
        h = mix(h, l->draw_count);
        if (l->draw_count)
        {
            h = mix(h, s->draws[l->first_draw].geometry.glyph);
            h = mix(h, s->draws[l->first_draw + l->draw_count - 1].geometry.glyph);
        }
        if (l->cluster_count)
        {
            h = mix(h, (litryn_u64)s->clusters[l->first_cluster + l->cluster_count - 1]
                           .geometry.inline_end);
        }
    }
    return h;
}

/* `count` records of `width` bytes into a block, when there are any. */
static void put(unsigned char *at, const void *from, size_t count, size_t width)
{
    if (count)
    {
        memcpy(at, from, count * width);
    }
}

litryn_result litryn_run_record_pack(litryn_allocator a, litryn_run_scratch *s,
                                     litryn_run_record **out)
{
    REQUIRE(s && out && s->line_count && s->line_count <= LITRYN_RUN_LINES &&
            litryn_allocator_is_valid(a));

    enum
    {
        LINES,
        NAMES,
        CLUSTERS,
        DRAWS,
        STYLES,
        PLACINGS,
        SPACINGS,
        WIDE_CLUSTERS,
        WIDE_DRAWS,
        FACES,
        SCALES,
        USES,
        COLORS,
        STROKES,
        DIGITS,
        RULES,
        RULE_VALUES,
        SPANS,
        RULE_LINES,
        DASHES,
        PARTS
    };

    size_t at[PARTS];
    size_t bytes = sizeof(litryn_run_record);
    bool fits = true;
#define PLACE(part, count, T) \
    at[part] = litryn_record_room(&bytes, count, sizeof(T), _Alignof(T), &fits)
    PLACE(LINES, s->line_count, litryn_run_line);
    PLACE(NAMES, s->line_count, litryn_u64);
    PLACE(CLUSTERS, s->cluster_count, litryn_run_cluster);
    PLACE(DRAWS, s->draw_count, litryn_run_draw);
    if (!fits)
    {
        return LITRYN_ERROR_LIMIT;
    }

    /* Once the use list is complete, the hash index gives way to the packing choices.
     * Their counts add without overflow because the cluster and draw arrays above fit. */
    s->uses.allocator = s->allocator;
    TRY(list_uses(s));
    s->uses.slots = 0;
    TRY(GROW(&s->uses, scratch, scratch_room, 0, s->cluster_count + s->draw_count, litryn_u64));
    packing *records = s->uses.scratch;
    REQUIRE(records || (!s->cluster_count && !s->draw_count));
    packer p = {.clusters = records,
                .draws = records ? records + s->cluster_count : NULL,
                .last_face = SIZE_MAX,
                .last_scale = SIZE_MAX};
    REQUIRE(pack_lines(&p, s));

    PLACE(STYLES, s->style_count, litryn_text_draw_style);
    PLACE(PLACINGS, p.placing_count, litryn_run_placing);
    PLACE(SPACINGS, p.spacing_count, litryn_run_spacing);
    PLACE(WIDE_CLUSTERS, p.wide_cluster_count, litryn_text_display_cluster);
    PLACE(WIDE_DRAWS, p.wide_draw_count, litryn_text_draw);
    PLACE(FACES, p.face_count, litryn_u64);
    PLACE(SCALES, 2 * p.scale_count, litryn_u64);
    PLACE(USES, s->uses.count, litryn_u64);
    PLACE(COLORS, s->color_count, litryn_text_display_color);
    PLACE(STROKES, s->stroke_count, litryn_text_display_line);
    PLACE(DIGITS, s->digit_count, litryn_run_digit);
    const bool ruled = s->count.values || s->count.spans[2] || s->count.lines[2];
    PLACE(RULES, ruled, litryn_run_rules);
    PLACE(RULE_VALUES, s->count.values, litryn_text_rule);
    PLACE(SPANS, s->count.spans[2], litryn_text_span);
    PLACE(RULE_LINES, s->count.lines[2], litryn_text_display_line);
    PLACE(DASHES, s->count.dashes, litryn_quantity_length);
#undef PLACE
    if (!fits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char *block = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_run_record), (void **)&block));
    litryn_run_record *r = (void *)block;
    *r = (litryn_run_record){.allocator = a,
                             .references = 1,
                             .bytes = bytes,
                             .shape = shape_of(s),
                             .line_count = (litryn_u32)s->line_count,
                             .cluster_count = (litryn_u32)s->cluster_count,
                             .draw_count = (litryn_u32)s->draw_count,
                             .style_count = (litryn_u32)s->style_count,
                             .placing_count = (litryn_u32)p.placing_count,
                             .spacing_count = (litryn_u32)p.spacing_count,
                             .wide_cluster_count = (litryn_u32)p.wide_cluster_count,
                             .wide_draw_count = (litryn_u32)p.wide_draw_count,
                             .face_count = (litryn_u32)p.face_count,
                             .scale_count = (litryn_u32)p.scale_count,
                             .use_count = (litryn_u32)s->uses.count,
                             .color_count = (litryn_u32)s->color_count,
                             .stroke_count = (litryn_u32)s->stroke_count,
                             .digit_count = (litryn_u32)s->digit_count,
                             .lines = (const void *)(block + at[LINES]),
                             .names = (void *)(block + at[NAMES]),
                             .clusters = (const void *)(block + at[CLUSTERS]),
                             .draws = (const void *)(block + at[DRAWS]),
                             .styles = (const void *)(block + at[STYLES]),
                             .placings = (const void *)(block + at[PLACINGS]),
                             .spacings = (const void *)(block + at[SPACINGS]),
                             .wide_clusters = (const void *)(block + at[WIDE_CLUSTERS]),
                             .wide_draws = (const void *)(block + at[WIDE_DRAWS]),
                             .faces = (const void *)(block + at[FACES]),
                             .scales = (const void *)(block + at[SCALES]),
                             .uses = (const void *)(block + at[USES]),
                             .colors = (const void *)(block + at[COLORS]),
                             .strokes = (const void *)(block + at[STROKES]),
                             .digits = (const void *)(block + at[DIGITS]),
                             .resource_namespace = s->resource_namespace,
                             .after = s->after,
                             .unlisted = s->unlisted,
                             .single = s->single};
    if (ruled)
    {
        litryn_run_rules *rules = (void *)(block + at[RULES]);
        *rules = (litryn_run_rules){.count = s->count,
                                    .values = (const void *)(block + at[RULE_VALUES]),
                                    .spans = (const void *)(block + at[SPANS]),
                                    .lines = (const void *)(block + at[RULE_LINES]),
                                    .dashes = (const void *)(block + at[DASHES])};
        put(block + at[RULE_VALUES], s->rules, s->count.values, sizeof(*s->rules));
        put(block + at[SPANS], s->spans, s->count.spans[2], sizeof(*s->spans));
        put(block + at[RULE_LINES], s->rule_lines, s->count.lines[2], sizeof(*s->rule_lines));
        put(block + at[DASHES], s->dashes, s->count.dashes, sizeof(*s->dashes));
        r->rules = rules;
    }
    put(block + at[LINES], s->lines, s->line_count, sizeof(*s->lines));
    memset(r->names, 0, s->line_count * sizeof(*r->names));
    put(block + at[STYLES], s->styles, s->style_count, sizeof(*s->styles));
    put(block + at[FACES], p.faces, p.face_count, sizeof(*p.faces));
    put(block + at[SCALES], p.scales, 2 * p.scale_count, sizeof(*p.scales));
    put(block + at[USES], s->uses.uses, s->uses.count, sizeof(*s->uses.uses));
    put(block + at[COLORS], s->colors, s->color_count, sizeof(*s->colors));
    put(block + at[STROKES], s->strokes, s->stroke_count, sizeof(*s->strokes));
    put(block + at[DIGITS], s->digits, s->digit_count, sizeof(*s->digits));
    write_clusters(s, p.clusters, (void *)(block + at[CLUSTERS]), (void *)(block + at[SPACINGS]),
                   (void *)(block + at[WIDE_CLUSTERS]));
    write_draws(s, p.draws, (void *)(block + at[DRAWS]), (void *)(block + at[PLACINGS]),
                (void *)(block + at[WIDE_DRAWS]));
    *out = r;
    return LITRYN_OK;
}

static bool cluster_same(const litryn_text_display_cluster *a, const litryn_text_display_cluster *b)
{
    const litryn_glyph_geometry_cluster *x = &a->geometry;
    const litryn_glyph_geometry_cluster *y = &b->geometry;
    return x->inline_start == y->inline_start && x->shape_advance == y->shape_advance &&
           x->word_space_delta == y->word_space_delta && x->math_glue_delta == y->math_glue_delta &&
           x->tracking_delta == y->tracking_delta && x->fixed_tracking == y->fixed_tracking &&
           x->desired_word_space == y->desired_word_space &&
           x->desired_letter_spacing == y->desired_letter_spacing &&
           x->inline_end == y->inline_end && x->source_cluster == y->source_cluster &&
           x->visual_ordinal == y->visual_ordinal && x->first_glyph == y->first_glyph &&
           x->glyph_count == y->glyph_count && x->suppressed == y->suppressed &&
           x->display_empty == y->display_empty && a->logical_start == b->logical_start &&
           a->text_start == b->text_start && a->logical_length == b->logical_length &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->text_length == b->text_length && a->level == b->level && a->direction == b->direction;
}

/* Their styles aside. */
static bool glyph_same(const litryn_glyph_geometry_glyph *x, const litryn_glyph_geometry_glyph *y)
{
    return x->face.value == y->face.value && x->inline_origin == y->inline_origin &&
           x->block_origin == y->block_origin && x->inline_advance == y->inline_advance &&
           x->block_advance == y->block_advance &&
           x->horizontal_scale_numerator == y->horizontal_scale_numerator &&
           x->horizontal_scale_denominator == y->horizontal_scale_denominator &&
           x->source_glyph == y->source_glyph && x->source_cluster == y->source_cluster &&
           x->cluster == y->cluster && x->glyph == y->glyph;
}

static bool bytes_same(const void *a, const void *b, size_t count, size_t width)
{
    return !count || !memcmp(a, b, count * width);
}

static bool rules_same(const litryn_run_rules *a, size_t i, const litryn_run_rules *b, size_t j,
                       size_t count)
{
    /* A record without rules has none on any line. */
    if (count && (!a || !b))
    {
        return false;
    }
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_text_rule *x = &a->values[i + k];
        const litryn_text_rule *y = &b->values[j + k];
        if (x->gradient != y->gradient || !litryn_text_rule_alike(x, y))
        {
            return false;
        }
    }
    return true;
}

/* Whole records also promise the same inputs to the next layout. */
static bool decorations_same(const litryn_run_rules *a, const litryn_run_rules *b)
{
    if (!a || !b)
    {
        return a == b;
    }
    if (a->count.values != b->count.values || a->count.dashes != b->count.dashes ||
        memcmp(a->count.spans, b->count.spans, sizeof(a->count.spans)) ||
        memcmp(a->count.lines, b->count.lines, sizeof(a->count.lines)))
    {
        return false;
    }
    for (size_t i = 0; i < a->count.spans[2]; ++i)
    {
        if (a->spans[i].logical_start != b->spans[i].logical_start ||
            a->spans[i].logical_length != b->spans[i].logical_length)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->count.lines[2]; ++i)
    {
        if (!line_same(&a->lines[i], &b->lines[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->count.dashes; ++i)
    {
        if (!litryn_quantity_length_same(a->dashes[i], b->dashes[i]))
        {
            return false;
        }
    }
    return rules_same(a, 0, b, 0, a->count.values);
}

bool litryn_run_record_equal(const litryn_run_record *a, const litryn_run_record *b)
{
    if (a == b)
    {
        return true;
    }
    if (a->shape != b->shape || a->line_count != b->line_count ||
        a->cluster_count != b->cluster_count || a->draw_count != b->draw_count ||
        a->style_count != b->style_count || a->placing_count != b->placing_count ||
        a->spacing_count != b->spacing_count || a->wide_cluster_count != b->wide_cluster_count ||
        a->wide_draw_count != b->wide_draw_count || a->face_count != b->face_count ||
        a->scale_count != b->scale_count || a->color_count != b->color_count ||
        a->stroke_count != b->stroke_count || a->digit_count != b->digit_count ||
        a->resource_namespace != b->resource_namespace || a->after != b->after ||
        a->single != b->single || !decorations_same(a->rules, b->rules) ||
        !bytes_same(a->lines, b->lines, a->line_count, sizeof(*a->lines)) ||
        !bytes_same(a->clusters, b->clusters, a->cluster_count, sizeof(*a->clusters)) ||
        !bytes_same(a->draws, b->draws, a->draw_count, sizeof(*a->draws)) ||
        !bytes_same(a->placings, b->placings, a->placing_count, sizeof(*a->placings)) ||
        !bytes_same(a->spacings, b->spacings, a->spacing_count, sizeof(*a->spacings)) ||
        !bytes_same(a->faces, b->faces, a->face_count, sizeof(*a->faces)) ||
        !bytes_same(a->scales, b->scales, (size_t)2 * a->scale_count, sizeof(*a->scales)))
    {
        return false;
    }
    for (size_t i = 0; i < a->wide_cluster_count; ++i)
    {
        if (!cluster_same(&a->wide_clusters[i], &b->wide_clusters[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->wide_draw_count; ++i)
    {
        if (a->wide_draws[i].style != b->wide_draws[i].style ||
            !glyph_same(&a->wide_draws[i].geometry, &b->wide_draws[i].geometry))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->style_count; ++i)
    {
        if (!style_same(&a->styles[i], &b->styles[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->color_count; ++i)
    {
        if (!color_same(&a->colors[i], &b->colors[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->stroke_count; ++i)
    {
        if (!stroke_same(&a->strokes[i], &b->strokes[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->digit_count; ++i)
    {
        if (!digit_same(&a->digits[i], &b->digits[i]))
        {
            return false;
        }
    }
    return true;
}

bool litryn_run_line_equal(const litryn_run_record *a, size_t i, const litryn_run_record *b,
                           size_t j)
{
    const litryn_run_line *x = &a->lines[i];
    const litryn_run_line *y = &b->lines[j];
    if (a->single || b->single || a->resource_namespace != b->resource_namespace ||
        x->cluster_count != y->cluster_count || x->draw_count != y->draw_count)
    {
        return false;
    }
    if (a->rules || b->rules)
    {
        const size_t count = litryn_run_rules_before(a, i + 1) - x->first_rule;
        if (count != litryn_run_rules_before(b, j + 1) - y->first_rule ||
            !rules_same(a->rules, x->first_rule, b->rules, y->first_rule, count))
        {
            return false;
        }
    }
    for (size_t k = 0; k < x->cluster_count; ++k)
    {
        const litryn_text_display_cluster p =
            litryn_run_cluster_own(a, (size_t)x->first_cluster + k);
        const litryn_text_display_cluster q =
            litryn_run_cluster_own(b, (size_t)y->first_cluster + k);
        if (!cluster_same(&p, &q))
        {
            return false;
        }
    }
    size_t alike[2] = {SIZE_MAX, SIZE_MAX}; /* The styles last found alike. */
    for (size_t k = 0; k < x->draw_count; ++k)
    {
        const litryn_text_draw p = litryn_run_draw_own(a, (size_t)x->first_draw + k);
        const litryn_text_draw q = litryn_run_draw_own(b, (size_t)y->first_draw + k);
        if (!glyph_same(&p.geometry, &q.geometry))
        {
            return false;
        }
        if (p.style != alike[0] || q.style != alike[1])
        {
            if (!style_same(&a->styles[p.style], &b->styles[q.style]))
            {
                return false;
            }
            alike[0] = p.style;
            alike[1] = q.style;
        }
    }
    return true;
}

void litryn_run_record_hold(const litryn_run_record *r)
{
    if (r)
    {
        ++((litryn_run_record *)(uintptr_t)r)->references;
    }
}

void litryn_run_record_drop(const litryn_run_record *r)
{
    /* Only the count changes after a record is made, and once its lines' names. */
    litryn_run_record *m = (litryn_run_record *)(uintptr_t)r;
    if (m && !--m->references)
    {
        litryn_deallocate(m->allocator, m, m->bytes, _Alignof(litryn_run_record));
    }
}
