#include "math_layout.h"
#include "litryn/vector.h"
#include "utf8.h"
#include <string.h>

/* TeX's maths rules with OpenType MATH constants. Styles: 0 D, 1 D', 2 T, 3 T', 4 S, 5 S',
 * 6 SS, 7 SS' (odd: cramped). Every quantity is on the grid (math_layout.h). */

#define TRY(x) \
    do \
    { \
        const litryn_result try_ = (x); \
        if (try_ != LITRYN_OK) \
        { \
            return try_; \
        } \
    } while (0)

typedef struct box
{
    int64_t w, h, d, italic, accent;
    bool has_accent, single;
    size_t g0, g1, r0, r1; /* Its glyphs and rules in the layout's vectors. */
} box;

typedef struct layout
{
    litryn_allocator allocator;
    const litryn_math_tree *tree;
    const unsigned char *payload;
    const litryn_math_face *face;
    litryn_vector glyphs, rules;
    int64_t percent[3];
    litryn_math_layout_report *report;
    bool told;
    unsigned depth;
    /* The outermost inline list's breaks, where its pieces are cut, and its pieces. */
    const litryn_math_break *breaks;
    size_t break_count;
    const size_t *root_items;
    litryn_vector pieces;
    /* The outermost inline list's stretchable spaces (litryn_math_glue), and how many of them
     * the current piece or gap holds. */
    litryn_vector glues;
    size_t run_glues;
} layout;

static void tell(layout *L, litryn_math_layout_problem problem, size_t start, size_t length)
{
    if (!L->told)
    {
        L->told = true;
        *L->report = (litryn_math_layout_report){problem, start, length};
    }
}

static unsigned level(int style)
{
    return style < 4 ? 0u : style < 6 ? 1u : 2u;
}

/* A design-unit metric at `style`'s size, on the grid. */
static int64_t at_style(const layout *L, int64_t v, int style)
{
    return v * L->percent[level(style)] * 64;
}

static int64_t constant(const layout *L, int k, int style)
{
    return at_style(L, L->face->constants[k], style);
}

static int64_t em(const layout *L, int style)
{
    return at_style(L, (int64_t)L->face->units_per_em, style);
}

/* Floor division by a positive divisor. */
static int64_t fdiv(int64_t a, int64_t b)
{
    const int64_t q = a / b;
    return q * b > a ? q - 1 : q;
}

static int64_t max64(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static int sup_style(int s)
{
    return (s < 4 ? 4 : 6) | (s & 1);
}

static int sub_style(int s)
{
    return sup_style(s) | 1;
}

static int num_style(int s)
{
    return s < 2 ? 2 | (s & 1) : s < 4 ? 4 | (s & 1) : 6 | (s & 1);
}

static box empty_box(const layout *L)
{
    return (box){.g0 = L->glyphs.length,
                 .g1 = L->glyphs.length,
                 .r0 = L->rules.length,
                 .r1 = L->rules.length};
}

static void close_box(const layout *L, box *b)
{
    b->g1 = L->glyphs.length;
    b->r1 = L->rules.length;
}

static void move(layout *L, const box *b, int64_t dx, int64_t dy)
{
    litryn_math_glyph *g = L->glyphs.data;
    for (size_t i = b->g0; i < b->g1; ++i)
    {
        g[i].x += dx;
        g[i].y += dy;
    }
    litryn_math_rule *r = L->rules.data;
    for (size_t i = b->r0; i < b->r1; ++i)
    {
        r[i].x += dx;
        r[i].y += dy;
    }
}

static litryn_result put_glyph(layout *L, litryn_u32 glyph, int style, int64_t x, int64_t y)
{
    const litryn_math_glyph g = {glyph, (unsigned char)level(style), x, y};
    return litryn_vector_append(&L->glyphs, &g, 1);
}

static litryn_result put_rule(layout *L, int64_t x, int64_t y, int64_t w, int64_t h)
{
    if (w <= 0 || h <= 0)
    {
        return LITRYN_OK; /* Over or under nothing: no rule. */
    }
    const litryn_math_rule r = {x, y, w, h};
    return litryn_vector_append(&L->rules, &r, 1);
}

typedef struct metrics
{
    int64_t advance, h, d, italic, accent, x_min, x_max;
    bool has_accent;
} metrics;

static litryn_result glyph_metrics(layout *L, litryn_u32 glyph, int style, metrics *out)
{
    litryn_math_glyph_info info = {0};
    TRY(L->face->info(L->face->user, glyph, &info));
    *out = (metrics){.advance = at_style(L, info.advance, style),
                     .h = at_style(L, info.y_max, style),
                     .d = at_style(L, -info.y_min, style),
                     .italic = at_style(L, info.italic, style),
                     .accent = at_style(L, info.accent, style),
                     .x_min = at_style(L, info.x_min, style),
                     .x_max = at_style(L, info.x_max, style),
                     .has_accent = info.has_accent};
    return LITRYN_OK;
}

/* The face's glyph for a code point at `style`, its script alternate in a script; its missing-glyph
 * box (glyph 0), told at the node's bytes, when it has none. */
static litryn_result lookup(layout *L, litryn_u32 codepoint, int style, size_t node,
                            litryn_u32 *out)
{
    bool found = false;
    TRY(L->face->glyph(L->face->user, codepoint, out, &found));
    if (!found)
    {
        const litryn_math_node *n = &L->tree->nodes[node];
        tell(L, LITRYN_MATH_LAYOUT_GLYPH, n->start, n->length);
        *out = 0;
        return LITRYN_OK;
    }
    if (level(style) && L->face->script_glyph)
    {
        TRY(L->face->script_glyph(L->face->user, *out, level(style), out));
    }
    return LITRYN_OK;
}

/* One glyph as a box, its origin on the baseline at x = 0. */
static litryn_result glyph_box(layout *L, litryn_u32 glyph, int style, int64_t y, box *out)
{
    metrics m;
    TRY(glyph_metrics(L, glyph, style, &m));
    *out = empty_box(L);
    TRY(put_glyph(L, glyph, style, 0, y));
    close_box(L, out);
    out->w = m.advance;
    out->h = m.h + y;
    out->d = m.d - y;
    out->italic = m.italic;
    out->accent = m.accent;
    out->has_accent = m.has_accent;
    out->single = true;
    return LITRYN_OK;
}

/* A glyph grown vertically to at least `size` (height plus depth, on the grid): the first
 * variant that reaches it, else an assembly, else the largest variant. Centred on the axis when
 * `centred`, else standing on the baseline as designed. */
static litryn_result stretched(layout *L, litryn_u32 glyph, int64_t size, int style, bool centred,
                               box *out)
{
    litryn_math_variant variants[LITRYN_MATH_VARIANTS];
    size_t count = 0;
    metrics base;
    TRY(glyph_metrics(L, glyph, style, &base));
    litryn_u32 chosen = glyph;
    bool reached = base.h + base.d >= size;
    if (!reached)
    {
        TRY(L->face->variants(L->face->user, glyph, true, variants, &count));
    }
    for (size_t i = 0; !reached && i < count && i < LITRYN_MATH_VARIANTS; ++i)
    {
        chosen = variants[i].glyph;
        if (at_style(L, variants[i].advance, style) >= size)
        {
            reached = true;
            break;
        }
    }
    litryn_math_part parts[LITRYN_MATH_PARTS];
    size_t part_count = 0;
    if (!reached)
    {
        TRY(L->face->assembly(L->face->user, glyph, true, parts, &part_count));
    }
    if (reached || !part_count || part_count > LITRYN_MATH_PARTS)
    {
        TRY(glyph_box(L, chosen, style, 0, out));
    }
    else
    {
        /* The assembly: every extender repeated n times, the least n that reaches the size,
         * connections overlapping by the face's minimum. */
        const int64_t overlap = at_style(L, L->face->min_connector_overlap, style);
        int64_t fixed = 0;
        int64_t extend = 0;
        size_t fixed_count = 0;
        size_t extend_count = 0;
        for (size_t i = 0; i < part_count; ++i)
        {
            const int64_t a = at_style(L, parts[i].full_advance, style);
            if (parts[i].extender)
            {
                extend += a;
                ++extend_count;
            }
            else
            {
                fixed += a;
                ++fixed_count;
            }
        }
        size_t n = 0;
        while (n < 64 && extend_count &&
               fixed + (int64_t)n * extend -
                       (int64_t)(fixed_count + n * extend_count - 1) * overlap <
                   size)
        {
            ++n;
        }
        *out = empty_box(L);
        int64_t at = 0;
        int64_t width = 0;
        for (size_t i = 0; i < part_count; ++i)
        {
            for (size_t k = 0; k < (parts[i].extender ? n : 1); ++k)
            {
                metrics m;
                TRY(glyph_metrics(L, parts[i].glyph, style, &m));
                /* Its ink's bottom at the running position. */
                TRY(put_glyph(L, parts[i].glyph, style, 0, at + m.d));
                at += at_style(L, parts[i].full_advance, style) - overlap;
                width = max64(width, m.advance);
            }
        }
        at += overlap;
        close_box(L, out);
        out->w = width;
        out->h = at;
        out->d = 0;
    }
    if (centred)
    {
        const int64_t axis = constant(L, LITRYN_MATH_AXIS_HEIGHT, style);
        const int64_t shift = fdiv(out->h - out->d, 2) - axis;
        move(L, out, 0, -shift);
        out->h -= shift;
        out->d += shift;
    }
    out->single = false;
    return LITRYN_OK;
}

/* A delimiter of `codepoint` (zero: none) around content h and d, as \left and \right size it. */
static litryn_result delimiter(layout *L, litryn_u32 codepoint, int64_t h, int64_t d, int style,
                               size_t node, box *out)
{
    if (!codepoint)
    {
        *out = empty_box(L);
        out->w = fdiv(em(L, style) * 12, 100); /* TeX's null delimiter space, 1.2pt at 10pt. */
        return LITRYN_OK;
    }
    const int64_t axis = constant(L, LITRYN_MATH_AXIS_HEIGHT, style);
    const int64_t delta = max64(h - axis, d + axis);
    /* \delimiterfactor 901 and \delimitershortfall 5pt (half an em at 10pt). */
    const int64_t size = max64(fdiv(2 * delta * 901, 1000), 2 * delta - fdiv(em(L, style), 2));
    litryn_u32 glyph = 0;
    TRY(lookup(L, codepoint, 0, node, &glyph));
    return stretched(L, glyph, size, style, true, out);
}

static litryn_result node_box(layout *L, size_t node, int style, box *out);
static litryn_result list_box(layout *L, const size_t *items, size_t count, int style, bool lead,
                              box *out);

static litryn_result child_box(layout *L, size_t node, int style, box *out)
{
    if (node == LITRYN_MATH_NONE)
    {
        *out = empty_box(L);
        return LITRYN_OK;
    }
    return node_box(L, node, style, out);
}

static bool display_style(int style)
{
    return style < 2;
}

static litryn_result character(layout *L, size_t node, int style, box *out)
{
    litryn_u32 glyph = 0;
    TRY(lookup(L, L->tree->nodes[node].codepoint, style, node, &glyph));
    return glyph_box(L, glyph, style, 0, out);
}

/* `\text{…}` and a named operator: the maths face's upright characters, spaces kept. */
static litryn_result text_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    *out = empty_box(L);
    int64_t x = 0;
    int64_t h = 0;
    int64_t d = 0;
    const unsigned char *s = L->payload + n->text_start;
    for (size_t i = 0; i < n->text_length;)
    {
        /* A backslash writes the character after it. */
        const size_t at = i + (s[i] == '\\' && i + 1 < n->text_length);
        const size_t scalar = litryn_utf8_scalar_at(s + at, n->text_length - at);
        if (!scalar)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not the bytes the tree was read from. */
        }
        const size_t k = at + scalar - i;
        litryn_u32 cp = litryn_utf8_scalar_of(s + at, scalar);
        const bool space = cp == '\t' || cp == '\n' || cp == '\r' || cp == '~' ||
                           litryn_utf8_line_end_at(s + at, scalar);
        cp = space ? ' ' : cp;
        bool found = false;
        litryn_u32 glyph = 0;
        TRY(L->face->glyph(L->face->user, cp, &glyph, &found));
        if (!found && cp == ' ')
        {
            x += fdiv(em(L, style), 4);
            i += k;
            continue;
        }
        if (!found)
        {
            tell(L, LITRYN_MATH_LAYOUT_GLYPH, n->text_start + i, k);
            glyph = 0;
        }
        metrics m;
        TRY(glyph_metrics(L, glyph, style, &m));
        TRY(put_glyph(L, glyph, style, x, 0));
        x += m.advance;
        h = max64(h, m.h);
        d = max64(d, m.d);
        i += k;
    }
    close_box(L, out);
    out->w = x;
    out->h = h;
    out->d = d;
    return LITRYN_OK;
}

static litryn_result large_box(layout *L, size_t node, int style, box *out)
{
    litryn_u32 glyph = 0;
    TRY(lookup(L, L->tree->nodes[node].codepoint, style, node, &glyph));
    if (display_style(style))
    {
        /* The display variant: the first at least DisplayOperatorMinHeight. */
        TRY(stretched(L, glyph, constant(L, LITRYN_MATH_DISPLAY_OPERATOR_MIN_HEIGHT, style), style,
                      true, out));
        const litryn_math_glyph *placed = (const litryn_math_glyph *)L->glyphs.data + out->g0;
        if (out->g1 == out->g0 + 1)
        {
            metrics m;
            TRY(glyph_metrics(L, placed->glyph, style, &m));
            out->italic = m.italic;
        }
        out->single = true;
        return LITRYN_OK;
    }
    metrics m;
    TRY(glyph_metrics(L, glyph, style, &m));
    TRY(stretched(L, glyph, 0, style, true, out));
    out->italic = m.italic;
    out->single = true;
    return LITRYN_OK;
}

/* The MATH kern (OpenType MathKernInfo) of the single glyph a box holds at a corner, at a height
 * on the grid from that glyph's baseline; zero for no kern, no glyph or no single one. */
static litryn_result corner_kern(layout *L, const box *b, int style, unsigned corner,
                                 int64_t height, int64_t *out)
{
    *out = 0;
    if (!L->face->kern || !b->single || b->g1 != b->g0 + 1)
    {
        return LITRYN_OK;
    }
    const litryn_math_glyph *g = &((const litryn_math_glyph *)L->glyphs.data)[b->g0];
    const int64_t scale = (int64_t)L->percent[level(style)] * 64;
    int64_t design = 0;
    TRY(L->face->kern(L->face->user, g->glyph, corner, fdiv(height - g->y, scale), &design));
    *out = at_style(L, design, style);
    return LITRYN_OK;
}

/* OpenType's cut-in between a base and its script (MathKernInfo): the base's corner kern plus the
 * script's facing corner kern, summed at two heights, the least of the two. A superscript's
 * heights are the base's top and the superscript's bottom; a subscript's the subscript's top and
 * the base's bottom. `shift` is the script's baseline from the base's, +y up. */
static litryn_result script_kern(layout *L, const box *base, int style, const box *script,
                                 int script_style, bool sup, int64_t shift, int64_t *out)
{
    const int64_t heights[2] = {sup ? base->h : shift + script->h,
                                sup ? shift - script->d : -base->d};
    *out = 0;
    for (int i = 0; i < 2; ++i)
    {
        int64_t a = 0;
        int64_t c = 0;
        TRY(corner_kern(L, base, style,
                        sup ? LITRYN_MATH_KERN_TOP_RIGHT : LITRYN_MATH_KERN_BOTTOM_RIGHT,
                        heights[i], &a));
        TRY(corner_kern(L, script, script_style,
                        sup ? LITRYN_MATH_KERN_BOTTOM_LEFT : LITRYN_MATH_KERN_TOP_LEFT,
                        heights[i] - shift, &c));
        *out = i == 0 || a + c < *out ? a + c : *out;
    }
    return LITRYN_OK;
}

static litryn_result scripts_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    const size_t nucleus_node = n->a[0];
    const litryn_math_node *nucleus_n =
        nucleus_node == LITRYN_MATH_NONE ? NULL : &L->tree->nodes[nucleus_node];
    const bool operator_like =
        nucleus_n && nucleus_n->atom == LITRYN_MATH_OP &&
        (nucleus_n->kind == LITRYN_MATH_LARGE || nucleus_n->kind == LITRYN_MATH_TEXT);
    const bool limits =
        operator_like && nucleus_n->limits && (display_style(style) || nucleus_n->always_limits);
    box nucleus;
    TRY(child_box(L, nucleus_node, style, &nucleus));
    box sup = empty_box(L);
    box sub = empty_box(L);
    const bool has_sup = n->sup != LITRYN_MATH_NONE;
    const bool has_sub = n->sub != LITRYN_MATH_NONE;
    if (has_sup)
    {
        TRY(node_box(L, n->sup, sup_style(style), &sup));
    }
    if (has_sub)
    {
        TRY(node_box(L, n->sub, sub_style(style), &sub));
    }
    *out = (box){.g0 = nucleus.g0, .r0 = nucleus.r0};
    if (limits)
    {
        const int64_t ic = nucleus.italic;
        const int64_t w = max64(nucleus.w, max64(sup.w, sub.w));
        move(L, &nucleus, fdiv(w - nucleus.w, 2), 0);
        int64_t h = nucleus.h;
        int64_t d = nucleus.d;
        if (has_sup)
        {
            const int64_t y =
                nucleus.h + max64(constant(L, LITRYN_MATH_UPPER_LIMIT_GAP_MIN, style) + sup.d,
                                  constant(L, LITRYN_MATH_UPPER_LIMIT_BASELINE_RISE_MIN, style));
            move(L, &sup, fdiv(w - sup.w, 2) + fdiv(ic, 2), y);
            h = max64(h, y + sup.h);
        }
        if (has_sub)
        {
            const int64_t y =
                nucleus.d + max64(constant(L, LITRYN_MATH_LOWER_LIMIT_GAP_MIN, style) + sub.h,
                                  constant(L, LITRYN_MATH_LOWER_LIMIT_BASELINE_DROP_MIN, style));
            move(L, &sub, fdiv(w - sub.w, 2) - fdiv(ic, 2), -y);
            d = max64(d, y + sub.d);
        }
        close_box(L, out);
        out->w = w;
        out->h = h;
        out->d = d;
        return LITRYN_OK;
    }
    const bool simple = nucleus.single && nucleus_n && !operator_like;
    const bool cramped = style & 1;
    int64_t u =
        simple ? 0 : nucleus.h - constant(L, LITRYN_MATH_SUPERSCRIPT_BASELINE_DROP_MAX, style);
    int64_t v =
        simple ? 0 : nucleus.d + constant(L, LITRYN_MATH_SUBSCRIPT_BASELINE_DROP_MIN, style);
    if (has_sup)
    {
        u = max64(u, constant(L,
                              cramped ? LITRYN_MATH_SUPERSCRIPT_SHIFT_UP_CRAMPED
                                      : LITRYN_MATH_SUPERSCRIPT_SHIFT_UP,
                              style));
        u = max64(u, sup.d + constant(L, LITRYN_MATH_SUPERSCRIPT_BOTTOM_MIN, style));
    }
    if (has_sub)
    {
        v = max64(v, constant(L, LITRYN_MATH_SUBSCRIPT_SHIFT_DOWN, style));
        v = max64(v, sub.h - constant(L, LITRYN_MATH_SUBSCRIPT_TOP_MAX, style));
    }
    if (has_sup && has_sub)
    {
        const int64_t gap = (u - sup.d) - (sub.h - v);
        const int64_t min_gap = constant(L, LITRYN_MATH_SUB_SUPERSCRIPT_GAP_MIN, style);
        if (gap < min_gap)
        {
            v += min_gap - gap;
            const int64_t bottom =
                constant(L, LITRYN_MATH_SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT, style);
            const int64_t lift = bottom - (u - sup.d);
            if (lift > 0)
            {
                u += lift;
                v -= lift;
            }
        }
    }
    const int64_t after = constant(L, LITRYN_MATH_SPACE_AFTER_SCRIPT, style);
    int64_t w = nucleus.w;
    int64_t h = nucleus.h;
    int64_t d = nucleus.d;
    if (has_sup)
    {
        int64_t kern = 0;
        if (simple)
        {
            TRY(script_kern(L, &nucleus, style, &sup, sup_style(style), true, u, &kern));
        }
        const int64_t x = nucleus.w + nucleus.italic + kern;
        move(L, &sup, x, u);
        w = max64(w, x + sup.w + after);
        h = max64(h, u + sup.h);
    }
    if (has_sub)
    {
        int64_t kern = 0;
        if (simple)
        {
            TRY(script_kern(L, &nucleus, style, &sub, sub_style(style), false, -v, &kern));
        }
        const int64_t x = nucleus.w + kern;
        move(L, &sub, x, -v);
        w = max64(w, x + sub.w + after);
        d = max64(d, v + sub.d);
    }
    close_box(L, out);
    out->w = w;
    out->h = h;
    out->d = d;
    return LITRYN_OK;
}

static litryn_result fenced_around(layout *L, box *content, litryn_u32 left, litryn_u32 right,
                                   int style, size_t node, box *out)
{
    box l;
    box r;
    TRY(delimiter(L, left, content->h, content->d, style, node, &l));
    TRY(delimiter(L, right, content->h, content->d, style, node, &r));
    /* Laid out after the content: the content moves right of the left delimiter. */
    move(L, content, l.w, 0);
    move(L, &r, l.w + content->w, 0);
    *out = (box){.g0 = content->g0, .r0 = content->r0};
    close_box(L, out);
    out->w = l.w + content->w + r.w;
    out->h = max64(content->h, max64(l.h, r.h));
    out->d = max64(content->d, max64(l.d, r.d));
    return LITRYN_OK;
}

static litryn_result fraction_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    const bool display = display_style(style);
    box num;
    box den;
    TRY(node_box(L, n->a[0], num_style(style), &num));
    TRY(node_box(L, n->a[1], num_style(style) | 1, &den));
    const int64_t axis = constant(L, LITRYN_MATH_AXIS_HEIGHT, style);
    const int64_t pad = n->binom ? 0 : fdiv(em(L, style) * 12, 100);
    const int64_t w = max64(num.w, den.w);
    int64_t u;
    int64_t v;
    if (n->binom)
    {
        u = constant(L,
                     display ? LITRYN_MATH_STACK_TOP_DISPLAY_STYLE_SHIFT_UP
                             : LITRYN_MATH_STACK_TOP_SHIFT_UP,
                     style);
        v = constant(L,
                     display ? LITRYN_MATH_STACK_BOTTOM_DISPLAY_STYLE_SHIFT_DOWN
                             : LITRYN_MATH_STACK_BOTTOM_SHIFT_DOWN,
                     style);
        const int64_t min_gap = constant(
            L, display ? LITRYN_MATH_STACK_DISPLAY_STYLE_GAP_MIN : LITRYN_MATH_STACK_GAP_MIN,
            style);
        const int64_t gap = (u - num.d) - (den.h - v);
        if (gap < min_gap)
        {
            const int64_t grow = min_gap - gap;
            u += fdiv(grow, 2);
            v += grow - fdiv(grow, 2);
        }
    }
    else
    {
        const int64_t t = constant(L, LITRYN_MATH_FRACTION_RULE_THICKNESS, style);
        u = constant(L,
                     display ? LITRYN_MATH_FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP
                             : LITRYN_MATH_FRACTION_NUMERATOR_SHIFT_UP,
                     style);
        v = constant(L,
                     display ? LITRYN_MATH_FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN
                             : LITRYN_MATH_FRACTION_DENOMINATOR_SHIFT_DOWN,
                     style);
        const int64_t num_gap = constant(L,
                                         display ? LITRYN_MATH_FRACTION_NUM_DISPLAY_STYLE_GAP_MIN
                                                 : LITRYN_MATH_FRACTION_NUMERATOR_GAP_MIN,
                                         style);
        const int64_t den_gap = constant(L,
                                         display ? LITRYN_MATH_FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN
                                                 : LITRYN_MATH_FRACTION_DENOMINATOR_GAP_MIN,
                                         style);
        const int64_t rule_bottom = axis - fdiv(t, 2);
        u = max64(u, rule_bottom + t + num_gap + num.d);
        v = max64(v, den.h + den_gap - rule_bottom);
        TRY(put_rule(L, pad, rule_bottom, w, t));
    }
    move(L, &num, pad + fdiv(w - num.w, 2), u);
    move(L, &den, pad + fdiv(w - den.w, 2), -v);
    box stack = {.g0 = num.g0, .r0 = num.r0};
    close_box(L, &stack);
    stack.w = w + 2 * pad;
    stack.h = max64(u + num.h, n->binom ? 0 : axis);
    stack.d = max64(v + den.d, 0);
    if (!n->binom)
    {
        *out = stack;
        return LITRYN_OK;
    }
    return fenced_around(L, &stack, '(', ')', style, node, out);
}

static litryn_result radical_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    box degree = empty_box(L);
    const bool has_degree = n->a[1] != LITRYN_MATH_NONE;
    if (has_degree)
    {
        TRY(node_box(L, n->a[1], 6, &degree));
    }
    box body;
    TRY(node_box(L, n->a[0], style | 1, &body));
    int64_t gap = constant(L,
                           display_style(style) ? LITRYN_MATH_RADICAL_DISPLAY_STYLE_VERTICAL_GAP
                                                : LITRYN_MATH_RADICAL_VERTICAL_GAP,
                           style);
    const int64_t t = constant(L, LITRYN_MATH_RADICAL_RULE_THICKNESS, style);
    litryn_u32 glyph = 0;
    TRY(lookup(L, 0x221A, 0, node, &glyph));
    box sign;
    TRY(stretched(L, glyph, body.h + body.d + gap + t, style, false, &sign));
    /* Excess height of the sign widens the gap by half of it, as TeX does. */
    const int64_t excess = (sign.h + sign.d) - (body.h + body.d + gap + t);
    if (excess > 0)
    {
        gap += fdiv(excess, 2);
    }
    const int64_t top = body.h + gap + t;
    move(L, &sign, 0, top - sign.h);
    const int64_t sign_bottom = top - (sign.h + sign.d);
    int64_t x = 0;
    if (has_degree)
    {
        const int64_t before = constant(L, LITRYN_MATH_RADICAL_KERN_BEFORE_DEGREE, style);
        const int64_t after = constant(L, LITRYN_MATH_RADICAL_KERN_AFTER_DEGREE, style);
        const int64_t raise = fdiv(
            (sign.h + sign.d) * L->face->constants[LITRYN_MATH_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT],
            100);
        move(L, &degree, before, sign_bottom + raise + degree.d);
        x = max64(0, before + degree.w + after);
    }
    move(L, &sign, x, 0);
    TRY(put_rule(L, x + sign.w, top - t, body.w, t));
    move(L, &body, x + sign.w, 0);
    *out = (box){.g0 = has_degree ? degree.g0 : body.g0, .r0 = has_degree ? degree.r0 : body.r0};
    if (!has_degree)
    {
        out->g0 = body.g0;
        out->r0 = body.r0;
    }
    close_box(L, out);
    out->w = x + sign.w + body.w;
    out->h = max64(
        top + constant(L, LITRYN_MATH_RADICAL_EXTRA_ASCENDER, style),
        has_degree
            ? sign_bottom +
                  fdiv((sign.h + sign.d) *
                           L->face->constants[LITRYN_MATH_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT],
                       100) +
                  degree.d + degree.h
            : 0);
    out->d = max64(body.d, -sign_bottom);
    return LITRYN_OK;
}

static litryn_result accent_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    box base;
    TRY(node_box(L, n->a[0], style | 1, &base));
    litryn_u32 glyph = 0;
    TRY(lookup(L, n->codepoint, style, node, &glyph));
    metrics m;
    TRY(glyph_metrics(L, glyph, style, &m));
    if ((n->codepoint == 0x0302 || n->codepoint == 0x0303) && !base.single && base.w > m.advance)
    {
        /* A hat or tilde over a wide base stretches: the widest horizontal variant no wider than
         * the base (as OpenType MATH's wide accents are chosen); a letter's keeps its own. */
        litryn_math_variant variants[LITRYN_MATH_VARIANTS];
        size_t count = 0;
        TRY(L->face->variants(L->face->user, glyph, false, variants, &count));
        for (size_t i = 1; i < count && at_style(L, variants[i].advance, style) <= base.w; ++i)
        {
            glyph = variants[i].glyph;
        }
        TRY(glyph_metrics(L, glyph, style, &m));
    }
    const int64_t base_attach = base.single && base.has_accent ? base.accent : fdiv(base.w, 2);
    const int64_t accent_attach = m.has_accent ? m.accent : fdiv(m.x_min + m.x_max, 2);
    const int64_t lift = max64(0, base.h - constant(L, LITRYN_MATH_ACCENT_BASE_HEIGHT, style));
    TRY(put_glyph(L, glyph, style, base_attach - accent_attach, lift));
    *out = (box){.g0 = base.g0, .r0 = base.r0};
    close_box(L, out);
    out->w = base.w;
    out->h = max64(base.h, lift + m.h);
    out->d = base.d;
    out->italic = base.italic;
    return LITRYN_OK;
}

static litryn_result matrix_box(layout *L, size_t node, int style, box *out)
{
    const litryn_math_node *n = &L->tree->nodes[node];
    const litryn_math_node *rows = &L->tree->nodes[n->a[0]];
    const int cell_style = style < 4 ? 2 : style & ~1;
    size_t columns = 0;
    for (size_t r = 0; r < rows->count; ++r)
    {
        const litryn_math_node *row = &L->tree->nodes[L->tree->items[rows->first + r]];
        columns = row->count > columns ? row->count : columns;
    }
    litryn_vector cells;
    TRY(litryn_vector_init(&cells, L->allocator, sizeof(box), _Alignof(box)));
    litryn_vector widths;
    litryn_result s = litryn_vector_init(&widths, L->allocator, sizeof(int64_t), _Alignof(int64_t));
    const int64_t zero = 0;
    for (size_t c = 0; s == LITRYN_OK && c < columns; ++c)
    {
        s = litryn_vector_append(&widths, &zero, 1);
    }
    const size_t first_glyph = L->glyphs.length;
    const size_t first_rule = L->rules.length;
    for (size_t r = 0; s == LITRYN_OK && r < rows->count; ++r)
    {
        const litryn_math_node *row = &L->tree->nodes[L->tree->items[rows->first + r]];
        for (size_t c = 0; s == LITRYN_OK && c < columns; ++c)
        {
            box cell = empty_box(L);
            if (c < row->count)
            {
                const litryn_math_node *list = &L->tree->nodes[L->tree->items[row->first + c]];
                s = list_box(L, L->tree->items + list->first, list->count, cell_style, false,
                             &cell);
            }
            if (s == LITRYN_OK)
            {
                int64_t *w = (int64_t *)widths.data + c;
                *w = max64(*w, cell.w);
                s = litryn_vector_append(&cells, &cell, 1);
            }
        }
    }
    if (s == LITRYN_OK)
    {
        const int64_t quad = em(L, style);
        const int64_t strut_h = fdiv(quad * 84, 100);
        const int64_t strut_d = fdiv(quad * 36, 100);
        box *all = cells.data;
        const int64_t *w = widths.data;
        int64_t baseline = 0;
        int64_t top = 0;
        int64_t bottom = 0;
        int64_t total_w = 0;
        for (size_t c = 0; c < columns; ++c)
        {
            total_w += w[c] + (c ? quad : 0);
        }
        for (size_t r = 0; r < rows->count; ++r)
        {
            int64_t h = strut_h;
            int64_t d = strut_d;
            for (size_t c = 0; c < columns; ++c)
            {
                h = max64(h, all[r * columns + c].h);
                d = max64(d, all[r * columns + c].d);
            }
            if (r)
            {
                baseline -= h;
            }
            else
            {
                top = h;
            }
            int64_t x = 0;
            for (size_t c = 0; c < columns; ++c)
            {
                move(L, &all[r * columns + c], x + fdiv(w[c] - all[r * columns + c].w, 2),
                     baseline);
                x += w[c] + quad;
            }
            baseline -= d;
            bottom = baseline;
        }
        box grid = {.g0 = first_glyph, .r0 = first_rule};
        close_box(L, &grid);
        const int64_t axis = constant(L, LITRYN_MATH_AXIS_HEIGHT, style);
        const int64_t shift = axis - fdiv(top + bottom, 2);
        move(L, &grid, 0, shift);
        grid.w = total_w;
        grid.h = top + shift;
        grid.d = -(bottom + shift);
        s = fenced_around(L, &grid, n->codepoint, n->right, style, node, out);
    }
    litryn_vector_destroy(&cells);
    litryn_vector_destroy(&widths);
    return s;
}

static litryn_result node_box(layout *L, size_t node, int style, box *out)
{
    if (++L->depth > 4 * LITRYN_MATH_DEPTH)
    {
        return LITRYN_ERROR_LIMIT; /* The parse bounds nesting; this never holds. */
    }
    const litryn_math_node *n = &L->tree->nodes[node];
    litryn_result s = LITRYN_OK;
    switch (n->kind)
    {
        case LITRYN_MATH_LIST:
            s = list_box(L, L->tree->items + n->first, n->count, style, false, out);
            out->single = false;
            break;
        case LITRYN_MATH_CHAR:
            s = character(L, node, style, out);
            break;
        case LITRYN_MATH_TEXT:
            s = text_box(L, node, style, out);
            break;
        case LITRYN_MATH_SCRIPTS:
            s = scripts_box(L, node, style, out);
            break;
        case LITRYN_MATH_FRACTION:
            s = fraction_box(L, node, style, out);
            break;
        case LITRYN_MATH_RADICAL:
            s = radical_box(L, node, style, out);
            break;
        case LITRYN_MATH_LARGE:
            s = large_box(L, node, style, out);
            break;
        case LITRYN_MATH_ACCENT:
            s = accent_box(L, node, style, out);
            break;
        case LITRYN_MATH_FENCED:
        {
            const litryn_math_node *inner = &L->tree->nodes[n->a[0]];
            box content;
            s = list_box(L, L->tree->items + inner->first, inner->count, style, false, &content);
            if (s == LITRYN_OK)
            {
                s = fenced_around(L, &content, n->codepoint, n->right, style, node, out);
            }
            break;
        }
        case LITRYN_MATH_MATRIX:
            s = matrix_box(L, node, style, out);
            break;
        case LITRYN_MATH_SPACE:
        case LITRYN_MATH_ALIGN:
        case LITRYN_MATH_NEWLINE:
            *out = empty_box(L);
            break;
    }
    --L->depth;
    return s;
}

/* TeX's inter-atom spacing (The TeXbook, chapter 18): a thin space always, t thin, m medium and
 * k thick in display and text styles only. Rows the left atom's class, columns the right's. */
static const char spacing[8][9] = {"0amk000t", "aa0k000t", "mm00m00m", "kk00k00k",
                                   "00000000", "0amk000t", "tt0ttttt", "tamkt0tt"};

typedef struct entry
{
    box b;
    litryn_math_class atom;
    bool space; /* Glue: transparent to the classes around it. */
    int mu;     /* A space's, as written. */
} entry;

/* A stretchable space of the outermost inline list (litryn_math_glue), before entry `e`: TeX's
 * medium space (\medmuskip, 4mu plus 2mu minus 4mu) for 4 mu, its thick space (\thickmuskip,
 * 5mu plus 5mu) for 5, each mu an eighteenth of `em`. */
static litryn_result add_glue(layout *L, const entry *e, int mu, int64_t em, bool gap)
{
    /* A gap is the space after the piece last recorded. */
    const size_t piece = gap ? L->pieces.length - 1 : L->pieces.length;
    const litryn_math_glue *last =
        L->glues.length ? &((const litryn_math_glue *)L->glues.data)[L->glues.length - 1] : NULL;
    if (!last || last->piece != piece || last->gap != gap)
    {
        L->run_glues = 0;
    }
    if (L->run_glues >= LITRYN_MATH_GLUE_RUN)
    {
        return LITRYN_OK; /* Rigid past the run's last recordable space. */
    }
    const litryn_math_glue glue = {.stretch = fdiv(em * (mu == 4 ? 2 : 5), 18),
                                   .shrink = mu == 4 ? fdiv(em * 4, 18) : 0,
                                   .glyph = e->b.g0,
                                   .rule = e->b.r0,
                                   .piece = piece,
                                   .gap = gap};
    ++L->run_glues;
    return litryn_vector_append(&L->glues, &glue, 1);
}

static litryn_result list_box(layout *L, const size_t *items, size_t count, int style, bool lead,
                              box *out)
{
    litryn_vector entries;
    TRY(litryn_vector_init(&entries, L->allocator, sizeof(entry), _Alignof(entry)));
    litryn_result s = LITRYN_OK;
    const size_t g0 = L->glyphs.length;
    const size_t r0 = L->rules.length;
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        const litryn_math_node *n = &L->tree->nodes[items[i]];
        entry e = {.atom = n->atom, .space = n->kind == LITRYN_MATH_SPACE, .mu = n->mu};
        if (e.space)
        {
            e.b = empty_box(L);
            if (n->mu)
            {
                e.b.w = fdiv(em(L, style) * n->mu, 18);
            }
            else
            {
                bool found = false;
                litryn_u32 glyph = 0;
                s = L->face->glyph(L->face->user, ' ', &glyph, &found);
                metrics m = {.advance = fdiv(em(L, style), 4)};
                if (s == LITRYN_OK && found)
                {
                    s = glyph_metrics(L, glyph, style, &m);
                }
                e.b.w = m.advance;
            }
        }
        else
        {
            s = node_box(L, items[i], style, &e.b);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&entries, &e, 1);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&entries);
        return s;
    }
    entry *e = entries.data;
    /* Rules 5 and 6: binary operators that have nothing to be binary between are ordinary. */
    litryn_math_class *classes = NULL;
    if (count > SIZE_MAX / sizeof(litryn_math_class))
    {
        s = LITRYN_ERROR_LIMIT;
    }
    else if (count)
    {
        s = litryn_allocate(L->allocator, count * sizeof(litryn_math_class),
                            _Alignof(litryn_math_class), (void **)&classes);
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&entries);
        return s;
    }
    if (count)
    {
        litryn_math_classes(L->tree, items, count, lead, classes);
        for (size_t i = 0; i < entries.length; ++i)
        {
            if (!e[i].space)
            {
                e[i].atom = classes[i];
            }
        }
        litryn_deallocate(L->allocator, classes, count * sizeof(litryn_math_class),
                          _Alignof(litryn_math_class));
    }
    /* The outermost inline list records its pieces, cut after each break (math_parse.h). */
    const bool outer = L->root_items && count && items == L->root_items;
    size_t next_break = 0;
    litryn_math_piece piece = {0};
    bool starting = false;
    /* Place them, with the space their classes ask. */
    const int64_t mu_em = em(L, style);
    int64_t x = 0;
    int64_t h = 0;
    int64_t d = 0;
    litryn_math_class left = LITRYN_MATH_ORD;
    bool has_left = lead;
    for (size_t i = 0; i < entries.length; ++i)
    {
        if (!e[i].space)
        {
            if (has_left)
            {
                const char k = spacing[left][e[i].atom];
                const bool text = level(style) == 0;
                const int mu = k == 'a'           ? 3
                               : k == 't' && text ? 3
                               : k == 'm' && text ? 4
                               : k == 'k' && text ? 5
                                                  : 0;
                if (outer && (k == 'm' || k == 'k') && mu && s == LITRYN_OK)
                {
                    s = add_glue(L, &e[i], mu, mu_em, starting);
                }
                x += fdiv(mu_em * mu, 18);
            }
            left = e[i].atom;
            has_left = true;
            h = max64(h, e[i].b.h);
            d = max64(d, e[i].b.d);
            if (outer && starting)
            {
                /* The next piece starts where the atom after a break stands. */
                piece.start = x;
                starting = false;
            }
            if (outer)
            {
                piece.height = max64(piece.height, e[i].b.h);
                piece.depth = max64(piece.depth, e[i].b.d);
            }
        }
        else if (outer && (e[i].mu == 4 || e[i].mu == 5) && s == LITRYN_OK)
        {
            s = add_glue(L, &e[i], e[i].mu, mu_em, starting); /* `\:`, `\>` or `\;`. */
        }
        move(L, &e[i].b, x, 0);
        x += e[i].b.w;
        if (outer && next_break < L->break_count && L->breaks[next_break].item == i)
        {
            piece.end = x;
            piece.glyph_end = e[i].b.g1;
            piece.rule_end = e[i].b.r1;
            piece.penalty = L->breaks[next_break].penalty;
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&L->pieces, &piece, 1);
            }
            ++next_break;
            piece = (litryn_math_piece){0};
            starting = true;
        }
    }
    if (outer)
    {
        piece.end = x;
        piece.glyph_end = L->glyphs.length;
        piece.rule_end = L->rules.length;
        if (s == LITRYN_OK && next_break != L->break_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT; /* Breaks of another formula. */
        }
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&L->pieces, &piece, 1);
        }
        if (s != LITRYN_OK)
        {
            litryn_vector_destroy(&entries);
            return s;
        }
    }
    *out = (box){.g0 = g0, .r0 = r0};
    close_box(L, out);
    out->w = x;
    out->h = h;
    out->d = d;
    if (entries.length == 1 && !e[0].space)
    {
        out->italic = e[0].b.italic;
        out->accent = e[0].b.accent;
        out->has_accent = e[0].b.has_accent;
        out->single = e[0].b.single;
    }
    litryn_vector_destroy(&entries);
    return LITRYN_OK;
}

/* An equation's lines (`\\`) and alignment (`&`): TeX's aligned, its columns right then left
 * aligned in pairs, its lines a baseline skip plus a jot apart, the whole centred on the axis. */
static litryn_result lines_box(layout *L, const litryn_math_node *root, int style, box *out)
{
    const size_t *items = L->tree->items + root->first;
    /* Count lines and the most columns. */
    size_t lines = 1;
    size_t columns = 1;
    size_t in_line = 1;
    for (size_t i = 0; i < root->count; ++i)
    {
        const litryn_math_kind k = L->tree->nodes[items[i]].kind;
        if (k == LITRYN_MATH_NEWLINE)
        {
            ++lines;
            in_line = 1;
        }
        else if (k == LITRYN_MATH_ALIGN)
        {
            columns = ++in_line > columns ? in_line : columns;
        }
    }
    /* A trailing \\ makes no empty last line. */
    if (root->count && L->tree->nodes[items[root->count - 1]].kind == LITRYN_MATH_NEWLINE)
    {
        --lines;
    }
    litryn_vector cells;
    TRY(litryn_vector_init(&cells, L->allocator, sizeof(box), _Alignof(box)));
    litryn_result s = LITRYN_OK;
    const size_t g0 = L->glyphs.length;
    const size_t r0 = L->rules.length;
    size_t start = 0;
    for (size_t line = 0; s == LITRYN_OK && line < lines; ++line)
    {
        size_t column = 0;
        for (;;)
        {
            size_t end = start;
            while (end < root->count && L->tree->nodes[items[end]].kind != LITRYN_MATH_ALIGN &&
                   L->tree->nodes[items[end]].kind != LITRYN_MATH_NEWLINE)
            {
                ++end;
            }
            box cell;
            s = list_box(L, items + start, end - start, style, column > 0, &cell);
            if (s != LITRYN_OK)
            {
                break;
            }
            s = litryn_vector_append(&cells, &cell, 1);
            ++column;
            if (s != LITRYN_OK || end >= root->count ||
                L->tree->nodes[items[end]].kind == LITRYN_MATH_NEWLINE)
            {
                start = end + 1;
                break;
            }
            start = end + 1;
        }
        for (; s == LITRYN_OK && column < columns; ++column)
        {
            box blank = empty_box(L);
            s = litryn_vector_append(&cells, &blank, 1);
        }
    }
    /* One width per column, however many `&` a line holds. */
    litryn_vector column_widths = {0};
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&column_widths, L->allocator, sizeof(int64_t), _Alignof(int64_t));
    }
    for (size_t c = 0; s == LITRYN_OK && c < columns; ++c)
    {
        const int64_t zero = 0;
        s = litryn_vector_append(&column_widths, &zero, 1);
    }
    if (s == LITRYN_OK)
    {
        box *all = cells.data;
        const int64_t quad = em(L, style);
        int64_t *widths = column_widths.data;
        const size_t used = columns;
        for (size_t i = 0; i < lines * columns; ++i)
        {
            widths[i % columns] = max64(widths[i % columns], all[i].w);
        }
        int64_t total = 0;
        for (size_t c = 0; c < used; ++c)
        {
            total += widths[c] + (c && c % 2 == 0 ? 2 * quad : 0);
        }
        int64_t baseline = 0;
        int64_t top = 0;
        int64_t previous_d = 0;
        for (size_t line = 0; line < lines; ++line)
        {
            int64_t h = 0;
            int64_t d = 0;
            for (size_t c = 0; c < columns; ++c)
            {
                h = max64(h, all[line * columns + c].h);
                d = max64(d, all[line * columns + c].d);
            }
            if (line)
            {
                baseline -= max64(fdiv(quad * 12, 10), previous_d + h + fdiv(quad, 10)) +
                            fdiv(quad * 3, 10);
            }
            else
            {
                top = h;
            }
            int64_t x = 0;
            for (size_t c = 0; c < used; ++c)
            {
                box *cell = &all[line * columns + c];
                x += c && c % 2 == 0 ? 2 * quad : 0;
                /* Odd columns (after an &) start at their left; even ones end at their right. */
                move(L, cell, c % 2 ? x : x + widths[c] - cell->w, baseline);
                x += widths[c];
            }
            previous_d = d;
        }
        const int64_t bottom = baseline - previous_d;
        *out = (box){.g0 = g0, .r0 = r0};
        close_box(L, out);
        int64_t shift = 0;
        if (lines > 1)
        {
            shift = constant(L, LITRYN_MATH_AXIS_HEIGHT, style) - fdiv(top + bottom, 2);
            move(L, out, 0, shift);
        }
        out->w = total;
        out->h = top + shift;
        out->d = -(bottom + shift);
    }
    litryn_vector_destroy(&column_widths);
    litryn_vector_destroy(&cells);
    return s;
}

void litryn_math_layout_destroy(litryn_math_layout *l)
{
    if (!l)
    {
        return;
    }
    if (l->glyphs)
    {
        litryn_deallocate(l->allocator, l->glyphs, l->glyph_count * sizeof(*l->glyphs),
                          _Alignof(litryn_math_glyph));
    }
    if (l->rules)
    {
        litryn_deallocate(l->allocator, l->rules, l->rule_count * sizeof(*l->rules),
                          _Alignof(litryn_math_rule));
    }
    if (l->pieces)
    {
        litryn_deallocate(l->allocator, l->pieces, l->piece_count * sizeof(*l->pieces),
                          _Alignof(litryn_math_piece));
    }
    if (l->glues)
    {
        litryn_deallocate(l->allocator, l->glues, l->glue_count * sizeof(*l->glues),
                          _Alignof(litryn_math_glue));
    }
    *l = (litryn_math_layout){0};
}

static bool within(int64_t v)
{
    return v >= -LITRYN_MATH_EXTENT && v <= LITRYN_MATH_EXTENT;
}

/* `*v` no more than LITRYN_MATH_EXTENT: false where it was more. */
static bool cut(int64_t *v)
{
    const bool inside = *v <= LITRYN_MATH_EXTENT;
    *v = inside ? *v : LITRYN_MATH_EXTENT;
    return inside;
}

/* What stands further than LITRYN_MATH_EXTENT from its piece's start or from the baseline, where
 * the 32-bit records of glyphs and rules do not reach, left out, and pieces and rules ending there:
 * false where something was. What follows a piece cut short moves up to it. */
static bool pieces_cut(layout *L, box *whole)
{
    litryn_math_piece *piece = L->pieces.data;
    litryn_math_glyph *g = L->glyphs.data;
    litryn_math_rule *r = L->rules.data;
    litryn_math_glue *glue = L->glues.data;
    size_t glyph = 0;
    size_t rule = 0;
    size_t glyphs = 0;
    size_t rules = 0;
    size_t by_glyph = 0;
    size_t by_rule = 0;
    int64_t moved = 0;
    bool whole_set = cut(&whole->h);
    whole_set = cut(&whole->d) && whole_set;
    for (size_t p = 0; p < L->pieces.length; ++p)
    {
        const int64_t start = piece[p].start;
        int64_t width = piece[p].end - start;
        const int64_t past = width;
        whole_set = cut(&width) && whole_set;
        whole_set = cut(&piece[p].height) && whole_set;
        whole_set = cut(&piece[p].depth) && whole_set;
        for (; glyph < piece[p].glyph_end; ++glyph)
        {
            for (; by_glyph < L->glues.length && glue[by_glyph].glyph <= glyph; ++by_glyph)
            {
                glue[by_glyph].glyph = glyphs;
            }
            const bool reached = within(g[glyph].x - start) && within(g[glyph].y);
            whole_set = reached && whole_set;
            if (reached)
            {
                g[glyphs] = g[glyph];
                g[glyphs++].x -= moved;
            }
        }
        for (; rule < piece[p].rule_end; ++rule)
        {
            for (; by_rule < L->glues.length && glue[by_rule].rule <= rule; ++by_rule)
            {
                glue[by_rule].rule = rules;
            }
            litryn_math_rule kept = r[rule];
            const bool reached = within(kept.x - start) && within(kept.y);
            whole_set = cut(&kept.width) && whole_set;
            whole_set = cut(&kept.height) && whole_set;
            whole_set = reached && whole_set;
            if (reached)
            {
                kept.x -= moved;
                r[rules++] = kept;
            }
        }
        piece[p].start = start - moved;
        piece[p].end = piece[p].start + width;
        piece[p].glyph_end = glyphs;
        piece[p].rule_end = rules;
        moved += past - width;
    }
    for (; by_glyph < L->glues.length; ++by_glyph)
    {
        glue[by_glyph].glyph = glyphs;
    }
    for (; by_rule < L->glues.length; ++by_rule)
    {
        glue[by_rule].rule = rules;
    }
    L->glyphs.length = glyphs;
    L->rules.length = rules;
    whole->w -= moved;
    return whole_set;
}

litryn_result litryn_math_layout_build(litryn_allocator allocator, const litryn_math_tree *tree,
                                       const unsigned char *payload, const litryn_math_face *face,
                                       bool display, litryn_math_layout *out,
                                       litryn_math_layout_report *report)
{
    if (!tree || !tree->nodes || !face || !face->units_per_em || !face->glyph || !face->info ||
        !face->variants || !face->assembly || !out || !report ||
        !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_math_layout){0};
    *report = (litryn_math_layout_report){0};
    const int64_t script = face->constants[LITRYN_MATH_SCRIPT_PERCENT];
    const int64_t script_script = face->constants[LITRYN_MATH_SCRIPT_SCRIPT_PERCENT];
    layout L = {.allocator = allocator,
                .tree = tree,
                .payload = payload,
                .face = face,
                .percent = {100, script > 0 && script <= 100 ? script : 70,
                            script_script > 0 && script_script <= 100 ? script_script : 50},
                .report = report};
    litryn_result s = litryn_vector_init(&L.glyphs, allocator, sizeof(litryn_math_glyph),
                                         _Alignof(litryn_math_glyph));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&L.rules, allocator, sizeof(litryn_math_rule),
                               _Alignof(litryn_math_rule));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&L.pieces, allocator, sizeof(litryn_math_piece),
                               _Alignof(litryn_math_piece));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&L.glues, allocator, sizeof(litryn_math_glue),
                               _Alignof(litryn_math_glue));
    }
    box whole = {0};
    const litryn_math_node *root = &tree->nodes[tree->root];
    /* Inline maths is cut into pieces at its breaks; the outermost list records them. */
    litryn_math_break *breaks = NULL;
    size_t break_count = 0;
    if (s == LITRYN_OK && !display)
    {
        s = litryn_math_breaks(allocator, tree, false, NULL, &break_count);
        if (s == LITRYN_OK && break_count)
        {
            s = break_count > SIZE_MAX / sizeof(litryn_math_break)
                    ? LITRYN_ERROR_LIMIT
                    : litryn_allocate(allocator, break_count * sizeof(litryn_math_break),
                                      _Alignof(litryn_math_break), (void **)&breaks);
        }
        if (s == LITRYN_OK && break_count)
        {
            size_t again = 0;
            s = litryn_math_breaks(allocator, tree, false, breaks, &again);
        }
        L.breaks = breaks;
        L.break_count = break_count;
        L.root_items = tree->items + root->first;
    }
    bool aligned = false;
    for (size_t i = 0; display && i < root->count; ++i)
    {
        const litryn_math_kind k = tree->nodes[tree->items[root->first + i]].kind;
        aligned = aligned || k == LITRYN_MATH_ALIGN || k == LITRYN_MATH_NEWLINE;
    }
    if (s == LITRYN_OK)
    {
        s = aligned ? lines_box(&L, root, 0, &whole)
                    : list_box(&L, tree->items + root->first, root->count, display ? 0 : 2, false,
                               &whole);
    }
    /* Maths that sets nothing (`\\(\\)`, or spaces cancelling) still takes a thin space, 3 mu at
     * its style: its object keeps a place in its line, where the caret stops. */
    if (s == LITRYN_OK && whole.w <= 0)
    {
        whole.w = fdiv(em(&L, display ? 0 : 2) * 3, 18);
    }
    if (s == LITRYN_OK && !L.pieces.length)
    {
        /* Display maths, or a list of nothing: one piece, the whole box. */
        const litryn_math_piece one = {.end = whole.w,
                                       .height = whole.h,
                                       .depth = whole.d,
                                       .glyph_end = L.glyphs.length,
                                       .rule_end = L.rules.length};
        s = litryn_vector_append(&L.pieces, &one, 1);
    }
    if (s == LITRYN_OK)
    {
        /* Cuts in order within the box, whatever negative spaces did; heights never negative. */
        litryn_math_piece *piece = L.pieces.data;
        int64_t at = 0;
        for (size_t i = 0; i < L.pieces.length; ++i)
        {
            at = piece[i].start = piece[i].start < at        ? at
                                  : piece[i].start > whole.w ? whole.w
                                                             : piece[i].start;
            at = piece[i].end = piece[i].end < at        ? at
                                : piece[i].end > whole.w ? whole.w
                                                         : piece[i].end;
            piece[i].height = max64(piece[i].height, 0);
            piece[i].depth = max64(piece[i].depth, 0);
        }
        if (L.pieces.length)
        {
            piece[L.pieces.length - 1].end = whole.w;
        }
    }
    /* Every piece within the grid's 32-bit range of its own start, whatever stands before it. */
    if (s == LITRYN_OK && !pieces_cut(&L, &whole))
    {
        tell(&L, LITRYN_MATH_LAYOUT_EXTENT, root->start, root->length);
    }
    if (s == LITRYN_OK)
    {
        out->allocator = allocator;
        out->glyph_count = L.glyphs.length;
        out->rule_count = L.rules.length;
        out->width = whole.w;
        out->height = max64(whole.h, 0);
        out->depth = max64(whole.d, 0);
        for (size_t i = 0; i < 3; ++i)
        {
            out->percent[i] = (unsigned char)L.percent[i];
        }
        if (out->glyph_count)
        {
            s = litryn_allocate(allocator, out->glyph_count * sizeof(litryn_math_glyph),
                                _Alignof(litryn_math_glyph), (void **)&out->glyphs);
        }
        if (s == LITRYN_OK && out->rule_count)
        {
            s = litryn_allocate(allocator, out->rule_count * sizeof(litryn_math_rule),
                                _Alignof(litryn_math_rule), (void **)&out->rules);
        }
        if (s == LITRYN_OK)
        {
            out->piece_count = L.pieces.length;
            s = litryn_allocate(allocator, out->piece_count * sizeof(litryn_math_piece),
                                _Alignof(litryn_math_piece), (void **)&out->pieces);
            if (s == LITRYN_OK)
            {
                memcpy(out->pieces, L.pieces.data, out->piece_count * sizeof(litryn_math_piece));
            }
        }
        if (s == LITRYN_OK && L.glues.length)
        {
            out->glue_count = L.glues.length;
            s = litryn_allocate(allocator, out->glue_count * sizeof(litryn_math_glue),
                                _Alignof(litryn_math_glue), (void **)&out->glues);
            if (s == LITRYN_OK)
            {
                memcpy(out->glues, L.glues.data, out->glue_count * sizeof(litryn_math_glue));
            }
            else
            {
                out->glue_count = 0;
            }
        }
        if (s == LITRYN_OK)
        {
            if (out->glyph_count)
            {
                memcpy(out->glyphs, L.glyphs.data, out->glyph_count * sizeof(litryn_math_glyph));
            }
            if (out->rule_count)
            {
                memcpy(out->rules, L.rules.data, out->rule_count * sizeof(litryn_math_rule));
            }
        }
        else
        {
            litryn_math_layout_destroy(out);
        }
    }
    litryn_vector_destroy(&L.glyphs);
    litryn_vector_destroy(&L.rules);
    litryn_vector_destroy(&L.pieces);
    litryn_vector_destroy(&L.glues);
    if (breaks)
    {
        litryn_deallocate(allocator, breaks, break_count * sizeof(litryn_math_break),
                          _Alignof(litryn_math_break));
    }
    if (s != LITRYN_OK)
    {
        *report = (litryn_math_layout_report){0};
    }
    return s;
}
