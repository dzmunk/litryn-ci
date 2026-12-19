#include "text_layout.h"
#include "composition_policy.h"
#include <string.h>
#ifdef LITRYN_TEXT_LIANG
#include "hyphenation_liang.h"
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
#include "paragraph_optimizer.h"
#endif

static void phase(const litryn_text_layout_request *q, litryn_text_layout_report *report,
                  litryn_text_layout_phase next)
{
    report->phase = next;
    if (q->observe_phase)
    {
        q->observe_phase(q->observe_user, next);
    }
}

typedef struct shape_counter
{
    litryn_typesetting_shape_fn shape;
    void *user;
    size_t calls;
} shape_counter;

static litryn_result count_shape(void *user, const litryn_typesetting_shape_request *q,
                                 litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    shape_counter *counter = user;
    if (counter->calls == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++counter->calls;
    return counter->shape(counter->user, q, emit, sink, accepted);
}

/* Whether the text holds an authored soft hyphen (U+00AD, `\\-`). */
static bool soft_hyphen(const unsigned char *utf8, size_t length)
{
    for (size_t i = 1; i < length;)
    {
        const unsigned char *at = memchr(utf8 + i, 0xad, length - i);
        if (!at)
        {
            return false;
        }
        i = (size_t)(at - utf8);
        if (utf8[i - 1] == 0xc2u)
        {
            return true;
        }
        ++i;
    }
    return false;
}

#ifdef LITRYN_TEXT_OPTIMIZER
#ifdef LITRYN_TEXT_OPTIMIZER
/* What a layout keeps in its plan store for the next to carry lines from
 * (litryn_paragraph_reuse_lines): results whose own records only are read, their borrowed chains
 * being gone by then. */
typedef struct carried_lines
{
    litryn_allocator allocator;
    litryn_margin_protrusion_result *protrusion;
    litryn_line_geometry_result *geometry; /* Built on `protrusion`; NULL for none. */
    /* A frame flow's placement (litryn_publishing_flow_request.previous), with the plan store's
     * generation (litryn_paragraph_reuse_generation) whose plans it placed; NULL for none. */
    litryn_publishing_flow_result *flow;
    litryn_u64 flow_generation;
} carried_lines;

static void carried_destroy(void *state)
{
    carried_lines *c = state;
    if (c)
    {
        litryn_publishing_flow_destroy(c->flow);
        litryn_line_geometry_destroy(c->geometry);
        litryn_margin_protrusion_destroy(c->protrusion);
        litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(carried_lines));
    }
}
#endif

litryn_result litryn_text_layout_reuse_create(litryn_allocator a, litryn_paragraph_reuse **out)
{
    return litryn_paragraph_reuse_create(a, out);
}

void litryn_text_layout_reuse_destroy(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse_destroy(r);
}

void litryn_text_layout_reuse_identities(litryn_paragraph_reuse *r, litryn_u64 base, litryn_u64 end)
{
    litryn_paragraph_reuse_identities(r, base, end);
}

void litryn_text_layout_reuse_partner(litryn_paragraph_reuse *x, litryn_paragraph_reuse *y)
{
    litryn_paragraph_reuse_partner(x, y);
}

void litryn_text_layout_reuse_begin(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse_begin(r);
}

void litryn_text_layout_reuse_settle(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse_settle(r);
}

void litryn_text_layout_reuse_restore(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse_restore(r);
}

static litryn_result hyphenation_off(void *user, const litryn_hyphenation_provider_request *q,
                                     litryn_hyphenation_emit_fn emit, void *sink, bool *available)
{
    (void)user;
    (void)q;
    (void)emit;
    (void)sink;
    *available = false;
    return LITRYN_OK;
}

#endif

/* A paragraph whose aligned edge can affect fitting takes its page sides
 * from the last placement, by line start in that paragraph. Only changes
 * from the preceding line's side need to be recorded. */
typedef struct optical_edge
{
    size_t paragraph, start;
    bool left;
} optical_edge;

typedef struct optical_pages
{
    litryn_vector changes;
    unsigned pass;
    bool retry;
} optical_pages;

static bool spine_fitting(const litryn_composition_spec *p)
{
    return p->protrusion && (p->placement == LITRYN_COMPOSITION_PLACE_INSIDE ||
                             p->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE);
}

/* Find the last change at or before this candidate start. The first
 * composition assumes a right page wherever the side is unknown. */
static bool optical_left(const optical_pages *pages, size_t paragraph, size_t start)
{
    const optical_edge *edges = pages->changes.data;
    size_t low = 0;
    size_t high = pages->changes.length;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (edges[mid].paragraph < paragraph ||
            (edges[mid].paragraph == paragraph && edges[mid].start <= start))
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low && edges[low - 1].paragraph == paragraph && edges[low - 1].left;
}

/* Immutable per-operation resolution. Native callbacks consume the exact
 * paragraph policy; they never infer paragraph identity from a font/style key. */
typedef struct composition_context
{
    litryn_text_itemization_view items;
    const litryn_composition_spec *defaults;
    const optical_pages *optical;
    /* With drop caps (LANGUAGE §4), the shaping: a cap's letters take no glyph scaling,
     * letter spacing or protrusion, so its next lines stand exactly after it. */
    bool caps;
    litryn_typesetting_view shaped;
    /* Letter spacing's basis: each shaped face's own space (litryn_prose_tracking). */
    const litryn_prose_face_space *faces;
    size_t face_count;
    /* Protrusion's font data: each shaped face's own margin glyphs, only faces with some. */
    const litryn_prose_face_margins *margins;
    size_t margin_count;
    /* Where the compositions' `protrusion-amounts` tables are held: the typography's and the
     * request's (litryn_text_layout_request.protrusion_tables). */
    const litryn_protrusion_tables *tables[2];
    /* Each paragraph's first-line indent and end indent (litryn_text_layout_frames.line_indents),
     * NULL without them: an indented first line's opening cluster hangs nowhere. */
    const litryn_layout_unit *line_indents;
    size_t indent_count;
    /* Each paragraph's drop cap's lines (litryn_paragraph_flow.cap_lines), NULL without caps: the
     * lines after its first stand beside it and hang nothing at its side. */
    const unsigned char *cap_lines;
    size_t cap_count;
} composition_context;

/* Whether the cluster at `byte` opens paragraph pi on a first line its first-line indent moves,
 * which stands at no margin and so takes no protrusion (TEXT_COMPOSITION "Optical margin
 * alignment"). */
static bool indented_opening(const composition_context *c, size_t pi, size_t byte)
{
    return c->line_indents && pi < c->indent_count && pi < c->shaped.paragraph_count &&
           c->line_indents[2 * pi] && byte == c->shaped.paragraphs[pi].logical_start;
}

/* Whether line `line` of paragraph pi stands beside its drop cap, whose side (its paragraph's
 * start: the right in right-to-left text) then hangs nothing (TEXT_COMPOSITION "Optical margin
 * alignment"). */
static bool beside_cap(const composition_context *c, size_t pi, size_t line)
{
    return line && c->cap_lines && pi < c->cap_count && line < c->cap_lines[pi];
}

/* Whether paragraph pi is right to left: its drop cap stands at its right. */
static bool right_to_left(const composition_context *c, size_t pi)
{
    return pi < c->shaped.paragraph_count && (c->shaped.paragraphs[pi].base_level & 1u);
}

/* A paragraph's drop cap: its runs, [*first, *end), empty without one. */
static void cap_runs(const composition_context *c, size_t pi, size_t *first, size_t *end)
{
    *first = *end = 0;
    if (!c->caps || pi >= c->shaped.paragraph_count)
    {
        return;
    }
    const litryn_typesetting_paragraph *p = &c->shaped.paragraphs[pi];
    for (size_t r = p->first_run; r < p->first_run + p->run_count; ++r)
    {
        if (c->shaped.runs[r].drop_cap)
        {
            *first = *end ? *first : r;
            *end = r + 1;
        }
        else if (*end)
        {
            return;
        }
    }
}

/* Whether a byte of a paragraph is its drop cap's. */
static bool in_cap(const composition_context *c, size_t pi, size_t byte)
{
    size_t first;
    size_t end;
    cap_runs(c, pi, &first, &end);
    return first < end && byte >= c->shaped.runs[first].logical_start &&
           byte < c->shaped.runs[end - 1].logical_start + c->shaped.runs[end - 1].logical_length;
}

/* Whether a fragment of a paragraph, by its key and face, is its drop cap's: a cap's size is its
 * own, which no other text of its paragraph has in practice; if one did, it too would not scale. */
static bool cap_fragment(const composition_context *c, size_t pi, const litryn_typesetting_key *k,
                         litryn_typesetting_face face)
{
    size_t first;
    size_t end;
    cap_runs(c, pi, &first, &end);
    for (size_t r = first; r < end; ++r)
    {
        const litryn_typesetting_key *x = &c->shaped.runs[r].key;
        if (c->shaped.runs[r].face.value == face.value && x->family.offset == k->family.offset &&
            x->family.length == k->family.length && x->language.offset == k->language.offset &&
            x->language.length == k->language.length && x->weight == k->weight &&
            x->width == k->width && x->style == k->style &&
            litryn_typesetting_same_features(x, k) && litryn_typesetting_same_tracking(x, k) &&
            litryn_typesetting_same_position(x, k) && litryn_typesetting_same_transform(x, k) &&
            x->size.absolute.numerator == k->size.absolute.numerator &&
            x->size.absolute.denominator == k->size.absolute.denominator &&
            x->size.em.numerator == k->size.em.numerator)
        {
            return true;
        }
    }
    return false;
}

/* The direction of a paragraph without a composition of its own: the document's (LANGUAGE §6),
 * from its text when none is written. */
static litryn_typesetting_direction document_direction(const litryn_text_layout_request *q)
{
    const litryn_composition_direction d =
        q->composition ? q->composition->direction : LITRYN_COMPOSITION_FROM_TEXT;
    return d == LITRYN_COMPOSITION_RTL   ? LITRYN_TYPESETTING_RTL
           : d == LITRYN_COMPOSITION_LTR ? LITRYN_TYPESETTING_LTR
                                         : LITRYN_TYPESETTING_AUTO;
}

/* `full-justify` (LANGUAGE §6): a justified paragraph's last and forced lines are justified. */
static bool justifies_last(const litryn_composition_spec *p)
{
    return p->justify && p->placement == LITRYN_COMPOSITION_PLACE_JUSTIFIED;
}

/* Where a paragraph's lines that fill no measure sit: centre or end, or the start (0); a fully
 * justified paragraph's underfull lines stay at the start. */
static unsigned char line_placement(const composition_context *c, const litryn_composition_spec *p,
                                    size_t pi)
{
    if (!p)
    {
        return 0;
    }
    const bool rtl = right_to_left(c, pi);
    if ((c->optical || !p->protrusion) && (p->placement == LITRYN_COMPOSITION_PLACE_INSIDE ||
                                           p->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE))
    {
        /* Encode the edge on a right page. Lines in one paragraph can land on both sides. */
        const bool right = p->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE;
        return (unsigned char)(LITRYN_GLYPH_PLACEMENT_BY_SIDE |
                               (right != rtl ? LITRYN_COMPOSITION_PLACE_END
                                             : LITRYN_COMPOSITION_PLACE_START));
    }
    return (unsigned char)litryn_composition_line_placement(p, rtl);
}

/* The `protrusion-amounts` table a digest names, from whichever store holds it; false for one
 * neither holds. */
static bool amounts_of(const composition_context *c, litryn_u64 digest,
                       const litryn_protrusion_amount **amounts, size_t *count)
{
    return litryn_protrusion_find(c->tables[0], digest, amounts, count) ||
           litryn_protrusion_find(c->tables[1], digest, amounts, count);
}

/* What a protruded paragraph's edges hang by: its faces' margin data and its table, if any. */
static bool margins_of(const composition_context *c, const litryn_composition_spec *p, size_t pi,
                       litryn_prose_margins *out)
{
    *out = (litryn_prose_margins){.spec = p,
                                  .faces = c->margins,
                                  .face_count = c->margin_count,
                                  .right_to_left = right_to_left(c, pi)};
    return !p->protrusion_amounts ||
           amounts_of(c, p->protrusion_amounts, &out->amounts, &out->amount_count);
}

static const litryn_composition_spec *paragraph_policy(const composition_context *c, size_t pi)
{
    if (pi >= c->items.paragraph_count)
    {
        return NULL;
    }
    if (c->items.paragraphs[pi].paragraph_composition.present)
    {
        return &c->items.paragraphs[pi].paragraph_composition;
    }
    return c->defaults;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* A paragraph's hyphenation word rules (LANGUAGE §6) that its provider reads, as one exact
 * key: minimum word (6 bits), letters before and after (5 bits each), capitals kept whole; zero
 * when it sets none. */
static litryn_u64 word_rules_key(const composition_context *c, size_t pi)
{
    if (pi >= c->items.paragraph_count)
    {
        return 0;
    }
    const litryn_publishing_paragraph *d = c->items.paragraphs[pi].paragraph_defaults;
#define RULE(field, member) \
    ((d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_##field)) ? (litryn_u64)d->member : 0u)
    return RULE(MIN_WORD, hyphenate_min_word) | RULE(BEFORE, hyphenate_before) << 6 |
           RULE(AFTER, hyphenate_after) << 11 | RULE(CAPITALIZED, hyphenate_capitals_whole) << 16;
#undef RULE
}

/* A paragraph's `hyphenate-limit` (LANGUAGE §6): its own, else 3, InDesign's; 0 for none. */
static litryn_u32 paragraph_hyphen_limit(const litryn_publishing_paragraph *d)
{
    return (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_LIMIT)) ? d->hyphenate_limit : 3;
}

/* Its limit where it hyphenates automatically; zero where it does not (an authored break is never
 * barred). */
static litryn_u32 hyphenate_limit(const composition_context *c, size_t pi)
{
    if (pi >= c->items.paragraph_count || !paragraph_policy(c, pi)->hyphenation)
    {
        return 0;
    }
    return paragraph_hyphen_limit(c->items.paragraphs[pi].paragraph_defaults);
}

/* A paragraph's `balance-lines` and `hyphenate-across` (LANGUAGE §6) as its search reads them:
 * balance where it is ragged; across where it hyphenates automatically. */
static void balance_across(const composition_context *c, size_t pi, litryn_paragraph_scoring *s)
{
    if (pi >= c->items.paragraph_count)
    {
        return;
    }
    const litryn_publishing_paragraph *d = c->items.paragraphs[pi].paragraph_defaults;
    const litryn_composition_spec *policy = paragraph_policy(c, pi);
    s->balance = (d->specified & (1u << LITRYN_PUBLISHING_BALANCE_LINES)) && d->balance_lines &&
                 !policy->justify;
    s->across = (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) && policy->hyphenation
                    ? d->hyphenate_across
                    : 0;
}

/* A paragraph's `hyphenate-zone` (LANGUAGE §6) in layout units where it hyphenates
 * automatically, an `em` of its own font size; zero for none. */
static litryn_result hyphenate_zone(const composition_context *c, size_t pi,
                                    litryn_layout_unit *out)
{
    *out = 0;
    if (pi >= c->items.paragraph_count || !paragraph_policy(c, pi)->hyphenation)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_paragraph *d = c->items.paragraphs[pi].paragraph_defaults;
    litryn_quantity_length zone = d->hyphenate_zone;
    if (!(d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ZONE)))
    {
        return LITRYN_OK;
    }
    if (zone.em.numerator)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(c->items.typography, c->items.paragraphs[pi].context);
        if (!context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_quantity_outcome outcome = LITRYN_QUANTITY_CONTEXT_REQUIRED;
        litryn_quantity_length resolved = {0};
        const litryn_result s =
            litryn_quantity_resolve_em(zone, context->values->font_size, &outcome, &resolved);
        if (s != LITRYN_OK || outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return s != LITRYN_OK ? s : LITRYN_ERROR_LIMIT;
        }
        zone = resolved;
    }
    return zone.absolute.numerator ? litryn_layout_from_length(zone, out) : LITRYN_OK;
}

/* A paragraph's scoring (TEXT_COMPOSITION "Scoring"): its line and hyphen penalties, a `\\-` break
 * costing what an automatic one does, as in TeX; a line ending in a hyphen after another four times
 * a hyphen's cost and the second-last line ending in one twice it; and no fitness demerits. */
static litryn_paragraph_scoring paragraph_scoring(const litryn_composition_spec *p)
{
    const litryn_u64 hyphen = p->scoring[1];
    return (litryn_paragraph_scoring){.line_penalty = p->scoring[0],
                                      .authored_discretionary_penalty = (litryn_u32)hyphen,
                                      .automatic_hyphenation_penalty = (litryn_u32)hyphen,
                                      .double_discretionary_demerits = 4 * hyphen * hyphen,
                                      .final_discretionary_demerits = 2 * hyphen * hyphen};
}

static size_t paragraph_at(const composition_context *c, size_t byte)
{
    size_t low = 0;
    size_t high = c->items.paragraph_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        if (c->items.paragraphs[mid].logical_start <= byte)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low ? low - 1 : 0;
}

#endif

static litryn_result scoped_spacing(void *user, const litryn_spacing_policy_request *q,
                                    litryn_spacing_capacity *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->justify)
    {
        *out = (litryn_spacing_capacity){0};
        return LITRYN_OK;
    }
    return litryn_prose_spacing((void *)p, q, out);
}

static litryn_result scoped_fitting(void *user, const litryn_optical_fitting_request *q,
                                    litryn_optical_fitting_allowance *out)
{
    const litryn_composition_spec *p =
        paragraph_policy(user, litryn_line_compose_line_at(q->composition, q->line).paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->protrusion)
    {
        *out = (litryn_optical_fitting_allowance){0};
        return LITRYN_OK;
    }
    litryn_prose_margins margins;
    if (!margins_of(user, p, litryn_line_compose_line_at(q->composition, q->line).paragraph,
                    &margins))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_compose_view *v = q->composition;
    const litryn_line_compose_line line_at = litryn_line_compose_line_at(v, q->line);
    const litryn_line_compose_line *line = &line_at;
    litryn_result s = litryn_prose_fitting(&margins, q, out);
    const composition_context *context = user;
    if (s == LITRYN_OK && context->optical && spine_fitting(p) &&
        optical_left(context->optical, line->paragraph, line->logical_start))
    {
        out->placement = out->placement == LITRYN_OPTICAL_FITTING_START
                             ? LITRYN_OPTICAL_FITTING_END
                             : LITRYN_OPTICAL_FITTING_START;
    }
    if (beside_cap(user, line->paragraph, q->line_in_paragraph))
    {
        *(right_to_left(user, line->paragraph) ? &out->right : &out->left) = 0;
    }
    for (size_t i = 0; s == LITRYN_OK && i < line->visual_cluster_count; ++i)
    {
        /* A drop cap at its line's start hangs nowhere (as litryn_prose_fitting finds edges). */
        const size_t ci = litryn_line_compose_visual_at(v, line->first_visual_cluster + i);
        const litryn_line_compose_cluster cluster = litryn_line_compose_cluster_at(v, ci);
        if ((ci < q->first_suppressed || ci >= q->after_suppressed) && cluster.display_length)
        {
            out->left = litryn_line_compose_run_at(v, cluster.run).record->drop_cap ||
                                indented_opening(user, line->paragraph, cluster.logical_start)
                            ? 0
                            : out->left;
            break;
        }
    }
    /* Nor at a right-to-left line's start, its right end: a cap there is at its paragraph's
     * level (shaping refuses another). */
    for (size_t i = line->visual_cluster_count; s == LITRYN_OK && i-- > 0;)
    {
        const size_t ci = litryn_line_compose_visual_at(v, line->first_visual_cluster + i);
        const litryn_line_compose_cluster cluster = litryn_line_compose_cluster_at(v, ci);
        if ((ci < q->first_suppressed || ci >= q->after_suppressed) && cluster.display_length)
        {
            const litryn_line_compose_run *run = litryn_line_compose_run_at(v, cluster.run).record;
            out->right = (run->drop_cap && (run->level & 1u)) ||
                                 indented_opening(user, line->paragraph, cluster.logical_start)
                             ? 0
                             : out->right;
            break;
        }
    }
    return s;
}

static litryn_result scoped_expansion(void *user, const litryn_font_expansion_policy_request *q,
                                      litryn_font_expansion_limit *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_composition_scales_glyphs(p) || cap_fragment(user, q->paragraph, &q->key, q->face))
    {
        *out = (litryn_font_expansion_limit){0};
        return LITRYN_OK;
    }
    return litryn_prose_expansion((void *)p, q, out);
}

static litryn_result scoped_tracking(void *user, const litryn_tracking_policy_request *q,
                                     litryn_tracking_capacity *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_composition_spaces_letters(p) ||
        in_cap(user, q->paragraph, q->left.logical_start) ||
        in_cap(user, q->paragraph, q->right.logical_start))
    {
        *out = (litryn_tracking_capacity){0};
        return LITRYN_OK;
    }
    const composition_context *c = user;
    litryn_prose_letter_spacing letters = {p, c->faces, c->face_count};
    return litryn_prose_tracking(&letters, q, out);
}

static litryn_result scoped_desired(void *user, const litryn_desired_request *q,
                                    litryn_desired_spacing *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_composition_desired(p))
    {
        *out = (litryn_desired_spacing){0};
        return LITRYN_OK;
    }
    const composition_context *c = user;
    litryn_prose_letter_spacing letters = {p, c->faces, c->face_count};
    return litryn_prose_desired(&letters, q, out);
}

static litryn_result scoped_protrusion(void *user, const litryn_margin_protrusion_policy_request *q,
                                       litryn_margin_protrusion_limit *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->protrusion ||
        (q->geometry.side == LITRYN_MARGIN_PROTRUSION_LEFT &&
         in_cap(user, q->paragraph, q->geometry.logical_start)) ||
        indented_opening(user, q->paragraph, q->geometry.logical_start) ||
        (beside_cap(user, q->paragraph, q->line_in_paragraph) &&
         (q->geometry.side == LITRYN_MARGIN_PROTRUSION_RIGHT) == right_to_left(user, q->paragraph)))
    {
        *out = (litryn_margin_protrusion_limit){0};
        return LITRYN_OK;
    }
    litryn_prose_margins margins;
    if (!margins_of(user, p, q->paragraph, &margins))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_prose_protrusion(&margins, q, out);
}

#ifdef LITRYN_TEXT_OPTIMIZER
static litryn_result scoped_spacing_intrinsic(void *user, const litryn_spacing_intrinsic_request *q,
                                              litryn_spacing_intrinsic_certificate *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, paragraph_at(user, q->logical_start));
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->justify)
    {
        *out = (litryn_spacing_intrinsic_certificate){.unsuppressed_valid = true,
                                                      .suppressed_valid = true};
        return LITRYN_OK;
    }
    return litryn_prose_spacing_intrinsic((void *)p, q, out);
}

static litryn_result scoped_expansion_intrinsic(void *user,
                                                const litryn_font_expansion_intrinsic_request *q,
                                                litryn_font_expansion_intrinsic_certificate *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_composition_scales_glyphs(p) || cap_fragment(user, q->paragraph, &q->key, q->face))
    {
        *out = (litryn_font_expansion_intrinsic_certificate){.certified = true};
        return LITRYN_OK;
    }
    return litryn_prose_expansion_intrinsic((void *)p, q, out);
}

static litryn_result scoped_tracking_intrinsic(void *user,
                                               const litryn_tracking_intrinsic_request *q,
                                               litryn_tracking_intrinsic_certificate *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!litryn_composition_spaces_letters(p) ||
        in_cap(user, q->paragraph, q->left.logical_start) ||
        in_cap(user, q->paragraph, q->right.logical_start))
    {
        *out = (litryn_tracking_intrinsic_certificate){.certified = true};
        return LITRYN_OK;
    }
    const composition_context *c = user;
    litryn_prose_letter_spacing letters = {p, c->faces, c->face_count};
    return litryn_prose_tracking_intrinsic(&letters, q, out);
}

static litryn_result scoped_fitting_intrinsic(void *user, const litryn_fitting_intrinsic_request *q,
                                              litryn_fitting_intrinsic_certificate *out)
{
    const litryn_composition_spec *p = paragraph_policy(user, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->protrusion)
    {
        *out = (litryn_fitting_intrinsic_certificate){.certified = true};
        return LITRYN_OK;
    }
    const composition_context *c = user;
    /* An edge-only certificate has no candidate line start. If this
     * paragraph can change sides, measure the complete candidate. */
    if (c->optical && c->optical->changes.length && spine_fitting(p))
    {
        *out = (litryn_fitting_intrinsic_certificate){0};
        return LITRYN_OK;
    }
    litryn_prose_margins margins;
    if (!margins_of(c, p, q->paragraph, &margins))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result s = litryn_prose_fitting_intrinsic(&margins, q, out);
    if (s == LITRYN_OK && !q->empty &&
        (in_cap(user, q->paragraph, q->left.logical_start) ||
         indented_opening(user, q->paragraph, q->left.logical_start)))
    {
        out->allowance.left = 0; /* A drop cap at its line's start hangs nowhere. */
    }
    if (s == LITRYN_OK && !q->empty && indented_opening(user, q->paragraph, q->right.logical_start))
    {
        out->allowance.right = 0;
    }
    if (s == LITRYN_OK && !q->empty && (q->right.final_level & 1u) &&
        in_cap(user, q->paragraph, q->right.logical_start))
    {
        out->allowance.right = 0; /* Nor at a right-to-left one's, its right end. */
    }
    /* A line beside a drop cap hangs nothing at the cap's side, which the edges alone do not
     * tell: such an allowance is left to the line's own fitting. */
    if (s == LITRYN_OK && c->cap_lines && q->paragraph < c->cap_count &&
        c->cap_lines[q->paragraph] > 1 &&
        (right_to_left(c, q->paragraph) ? out->allowance.right : out->allowance.left))
    {
        *out = (litryn_fitting_intrinsic_certificate){0};
    }
    return s;
}

#ifdef LITRYN_TEXT_LIANG
typedef struct hyphenation_context
{
    const composition_context *composition;
    litryn_hyphenation_liang_context liang;
} hyphenation_context;

/* A word holding an authored soft hyphen breaks only where its author allowed (CSS Text 3's
 * `hyphens: auto`, InDesign and TeX agree), so the product drops the patterns' breaks in it. The
 * generic hyphenation module keeps both kinds; this is the product's choice. */
typedef struct soft_word_filter
{
    litryn_hyphenation_emit_fn emit;
    void *sink;
    const unsigned char *utf8;
    size_t utf8_length, word_start, word_length;
    bool known, soft;
} soft_word_filter;

static litryn_result soft_word_emit(void *user, size_t word_start, size_t word_length,
                                    size_t boundary)
{
    soft_word_filter *f = user;
    if (!f->known || word_start != f->word_start || word_length != f->word_length)
    {
        /* A word out of the buffer is the module's to refuse; pass it on unread. */
        f->known = true;
        f->word_start = word_start;
        f->word_length = word_length;
        f->soft = word_start <= f->utf8_length && word_length <= f->utf8_length - word_start &&
                  soft_hyphen(f->utf8 + word_start, word_length);
    }
    return f->soft ? LITRYN_OK : f->emit(f->sink, word_start, word_length, boundary);
}

static litryn_result scoped_hyphenation(void *user, const litryn_hyphenation_provider_request *q,
                                        litryn_hyphenation_emit_fn emit, void *sink,
                                        bool *available)
{
    hyphenation_context *c = user;
    const litryn_composition_spec *p = paragraph_policy(c->composition, q->paragraph);
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->hyphenation)
    {
        *available = true;
        return LITRYN_OK;
    }
    /* Its word rules (LANGUAGE §6), which word_rules_key keys. */
    const litryn_u64 rules = word_rules_key(c->composition, q->paragraph);
    c->liang.rules = (litryn_hyphenation_liang_rules){.min_word = (litryn_u32)(rules & 63u),
                                                      .before = (litryn_u32)(rules >> 6 & 31u),
                                                      .after = (litryn_u32)(rules >> 11 & 31u),
                                                      .capitals_whole = (rules >> 16 & 1u) != 0};
    if (q->logical_start > q->utf8_length ||
        q->logical_length > q->utf8_length - q->logical_start ||
        !soft_hyphen(q->utf8 + q->logical_start, q->logical_length))
    {
        return litryn_hyphenation_liang_provide(&c->liang, q, emit, sink, available);
    }
    soft_word_filter filter = {
        .emit = emit, .sink = sink, .utf8 = q->utf8, .utf8_length = q->utf8_length};
    return litryn_hyphenation_liang_provide(&c->liang, q, soft_word_emit, &filter, available);
}
#endif
#endif

/* The logical start of the text's first footnote mark, or SIZE_MAX. */
static litryn_result first_footnote_mark(const litryn_text_itemization *items, size_t *out)
{
    litryn_text_itemization_view iv;
    *out = SIZE_MAX;
    if (litryn_text_itemization_get(items, &iv) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t cursor = 0;
    for (size_t m = 0; m < iv.mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&iv, &cursor, m);
        const litryn_typography_context *c =
            litryn_typography_context_at(iv.typography, mapping.context);
        if (mapping.owner.domain == LITRYN_FLOW_GENERATED && c &&
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK && mapping.logical_length)
        {
            *out = mapping.logical_start;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_text_layout_span_measure(const litryn_publishing *publishing, size_t story,
                                              size_t n, bool right, litryn_layout_unit *out)
{
    litryn_publishing_view model;
    litryn_result s = litryn_publishing_get(publishing, &model);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (story >= model.story_count || n < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit measure = 0;
    for (size_t frame = model.stories[story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        const size_t columns = model.frames[frame].columns;
        if (n > columns)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_column_box first;
        litryn_publishing_column_box last;
        s = litryn_publishing_column_materialize(publishing, frame, right ? columns - n : 0,
                                                 &first);
        s = s == LITRYN_OK ? litryn_publishing_column_materialize(
                                 publishing, frame, right ? columns - 1 : n - 1, &last)
                           : s;
        if (s != LITRYN_OK)
        {
            return s;
        }
        const litryn_layout_unit width = last.right - first.left;
        measure = !measure || width < measure ? width : measure;
    }
    *out = measure;
    return LITRYN_OK;
}

#ifdef LITRYN_TEXT_OPTIMIZER
typedef struct frame_composition
{
    litryn_allocator allocator;
    const litryn_text_layout_request *request;
    const litryn_linebreak_result *linebreak;
    litryn_paragraph_flow flow;
    litryn_line_geometry_strut *struts;
    litryn_publishing_flow_position *positions;
    size_t *start_regions;
    size_t paragraphs, position_count, storage;
    bool line_oriented;
    bool *start_aligned, *fitting, *justify_last;
    litryn_paragraph_scoring *scoring;
    size_t settings_count;
    size_t caps; /* Paragraphs with a drop cap; its arrays are the flow's cap_*. */
    const composition_context *context; /* Its drop caps' runs (cap_fragment). */
    /* With split paragraphs, each paragraph's lanes as the placement checks them (its arrays are
     * the flow's split_*); a refused one's reason and paragraph. */
    litryn_publishing_flow_split *splits;
    litryn_text_layout_refusal refusal;
    size_t split_paragraph;
    /* With a footnote's refusal (3090) that stands in, the end of the paragraphs from
     * split_paragraph set without their break, table or span; else split_paragraph. */
    size_t stand_end;
    /* With spans, the flow's span arrays (span_count each), and the plan's regions as composition
     * made them (region_total). */
    litryn_publishing_flow_region *regions;
    size_t region_total;
    /* With footnotes, the paragraph whose mark is the first (where a refusal is located), and the
     * plan's areas as composition made them (area_count). */
    size_t first_mark;
    litryn_publishing_flow_area *areas;
    size_t area_count;
    size_t *note_mark_lines, *note_starts;
    size_t note_paragraph;
    litryn_layout_unit *kept; /* With footnotes, kept_before with the bodies' zero. */
    bool *grid; /* With footnotes on the baseline grid, grid_align with the bodies' false. */
    /* Text wrap: the flow's blocks (wrap_count), and one column's as the graph gives them, room
     * for the most any column has (wrap_read_count). */
    litryn_paragraph_wrap *wraps;
    litryn_publishing_wrap_block *wrap_read;
    size_t wrap_read_count;
    /* Shaped frames (the flow's shaped and room): every shaped frame's outline as straight rings
     * (outline_rings), and for each region its rings, inset and column box (rooms, region_count
     * of them; count zero for a region of a rectangular frame). */
    litryn_vector outline_rings;
    /* Outline wraps (litryn_publishing_wrap_outlines): their records, their rings in
     * outline_rings; a region's in rooms[region].wrap_first, wrap_count. */
    litryn_vector wrap_outlines;

    struct room_region
    {
        size_t first, count;
        litryn_layout_unit inset, left, top, right;
        bool along; /* A path frame's: its whole measure. */
        size_t wrap_first, wrap_count;
    } *rooms;

    litryn_u64 *shaped;
    bool *along; /* litryn_paragraph_flow.along. */
    /* With quarter-turned cells, the flow's cell_measures, one per paragraph: each such cell's
     * measure as learnt (learn_turned), zero for every other paragraph. */
    litryn_layout_unit *measures;
    /* With a frame's first-baseline, the flow's first_*:
     * the frame's kind and length per region, three metrics per paragraph (first_framed: the
     * first such frame of the story, where a refusal is located). */
    unsigned char *first_kinds;
    litryn_layout_unit *first_lengths, *first_metrics;
    size_t first_framed;
} frame_composition;

/* litryn_paragraph_flow.room: a shaped frame's region asks the outline's room (page_geometry.c),
 * the one reader pagination's walk asks too, in the region's coordinates. */
static litryn_result frame_room(void *user, size_t region, litryn_layout_unit top,
                                litryn_layout_unit height,
                                litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                                size_t *count)
{
    const frame_composition *f = user;
    if (region >= f->flow.region_count || !f->rooms ||
        (!f->rooms[region].count && !f->rooms[region].along && !f->rooms[region].wrap_count) ||
        top < 0 || height < 0 || top > INT64_MAX / 4 || height > INT64_MAX / 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const struct room_region *r = &f->rooms[region];
    if (r->along)
    {
        /* A path frame's one line takes its whole reach; the optimizer gives it one line. */
        out[0] = 0;
        out[1] = r->right - r->left;
        *count = 1;
        return LITRYN_OK;
    }
    _Static_assert(LITRYN_PARAGRAPH_STRETCHES == LITRYN_PUBLISHING_STRETCHES, "one bound");
    litryn_result s = LITRYN_OK;
    if (r->count)
    {
        s = litryn_publishing_room((const litryn_path_segment *)f->outline_rings.data + r->first,
                                   r->count, r->inset, r->left, r->right, r->top + top,
                                   r->top + top + height, f->allocator, out, count);
    }
    else
    {
        out[0] = r->left; /* The column, which only outline wraps cut. */
        out[1] = r->right;
        *count = 1;
    }
    if (s == LITRYN_OK && r->wrap_count)
    {
        /* Less the outline wraps across the band, as pagination cuts it. */
        s = litryn_publishing_outline_cut(
            (const litryn_path_segment *)f->outline_rings.data,
            (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + r->wrap_first,
            r->wrap_count, r->left, r->right, r->top + top, r->top + top + height, f->allocator,
            out, count);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < 2 * *count; ++i)
    {
        out[i] -= r->left;
    }
    return LITRYN_OK;
}

static litryn_result frame_allocate(frame_composition *f, size_t count, size_t size,
                                    size_t alignment, void **out)
{
    if (!count)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    const size_t limit = f->request->limits.storage_bytes;
    if (f->storage > limit || count > (limit - f->storage) / size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = litryn_allocate(f->allocator, count * size, alignment, out);
    if (s == LITRYN_OK)
    {
        f->storage += count * size;
    }
    return s;
}

/* What text set without what it cannot take leaves of the request (LANGUAGE "Problems and their
 * stand-ins"): the request with its frames' lanes and spans copied, in storage this layout owns,
 * each such paragraph's cleared, and its wraps ignored once a wrap could not be set. */
typedef struct standing_request
{
    litryn_text_layout_request request;
    litryn_text_layout_frames frames;
    unsigned *lanes, *spans;
    /* A footnote's stand-in (3090): copies of the breaks and the table arrays, n each. */
    unsigned char *breaks, *cells, *roles, *turns;
    unsigned *row_spans;
    size_t n;
} standing_request;

static bool wrap_refusal(litryn_text_layout_refusal refusal)
{
    return refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE;
}

/* Whether `refusal` is a footnote's body's: a break or span, or a table. */
static bool footnote_refusal(litryn_text_layout_refusal refusal)
{
    return refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE;
}

/* Whether `refusal` of request q's frames stands in: lanes and spans always, each clearing one
 * more; a wrap once, all of them ignored, after which one is refused (a shaped frame's text). */
static bool stands_in(const litryn_text_layout_request *q, const frame_composition *f)
{
    const litryn_text_layout_refusal refusal = f->refusal;
    return (footnote_refusal(refusal) && f->stand_end > f->split_paragraph) ||
           (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN && q->frames && q->frames->cell_turns &&
            f->split_paragraph < f->paragraphs && q->frames->cell_turns[f->split_paragraph]) ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS ||
           refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH ||
           (wrap_refusal(refusal) && q->frames && !q->frames->wraps_ignored) ||
           (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW && q->frames &&
            q->frames->anchor_count);
}

/* Paragraph `i` of *q, refused for `refusal`, set without its lanes or span from now on, or its
 * text without wraps: *q is the standing request, and the stand-in is recorded for the caller. */
/* A copy of `from` (n bytes) in *to, made once; NULL stays NULL. */
static litryn_result standing_copy(litryn_allocator a, const unsigned char *from, size_t n,
                                   unsigned char **to)
{
    if (!from || *to)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_allocate(a, n, 1, (void **)to);
    if (r == LITRYN_OK)
    {
        memcpy(*to, from, n);
    }
    return r;
}

/* standing_copy of n counts. */
static litryn_result standing_counts(litryn_allocator a, const unsigned *from, size_t n,
                                     unsigned **to)
{
    if (!from || *to)
    {
        return LITRYN_OK;
    }
    if (n > SIZE_MAX / sizeof(unsigned))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result r =
        litryn_allocate(a, n * sizeof(unsigned), _Alignof(unsigned), (void **)to);
    if (r == LITRYN_OK)
    {
        memcpy(*to, from, n * sizeof(unsigned));
    }
    return r;
}

static litryn_result stand_in(litryn_allocator a, standing_request *standing,
                              const litryn_text_layout_request **q, const frame_composition *f,
                              size_t logical_start)
{
    const litryn_text_layout_refusal refusal = f->refusal;
    const size_t i = f->split_paragraph;
    const litryn_text_layout_frames *input = (*q)->frames;
    if (*q != &standing->request)
    {
        standing->request = **q;
        standing->frames = *input;
        standing->request.frames = &standing->frames;
        if (input->split_count)
        {
            const litryn_result r = litryn_allocate(a, input->split_count * sizeof(unsigned),
                                                    _Alignof(unsigned), (void **)&standing->lanes);
            if (r != LITRYN_OK)
            {
                return r;
            }
            memcpy(standing->lanes, input->split_lanes, input->split_count * sizeof(unsigned));
            standing->frames.split_lanes = standing->lanes;
        }
        if (input->span_count)
        {
            const litryn_result r = litryn_allocate(a, input->span_count * sizeof(unsigned),
                                                    _Alignof(unsigned), (void **)&standing->spans);
            if (r != LITRYN_OK)
            {
                return r;
            }
            memcpy(standing->spans, input->span_columns, input->span_count * sizeof(unsigned));
            standing->frames.span_columns = standing->spans;
        }
        *q = &standing->request;
    }
    const litryn_text_layout_stand_in found = {refusal, logical_start};
    if (footnote_refusal(refusal))
    {
        /* A note's paragraph set without its break, a table's without the table, a span's
         * without the span: each is then a plain paragraph of the note. */
        litryn_text_layout_frames *fr = &standing->frames;
        const size_t n = f->paragraphs;
        if (standing->n && standing->n != n)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        standing->n = n;
        litryn_result r = standing_copy(a, fr->break_before, fr->break_count, &standing->breaks);
        if (r == LITRYN_OK)
        {
            r = standing_copy(a, fr->cells, n, &standing->cells);
        }
        if (r == LITRYN_OK)
        {
            r = standing_copy(a, fr->row_roles, n, &standing->roles);
        }
        if (r == LITRYN_OK)
        {
            r = standing_counts(a, fr->row_spans, n, &standing->row_spans);
        }
        if (r == LITRYN_OK)
        {
            r = standing_copy(a, fr->cell_turns, n, &standing->turns);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        for (size_t k = i; k < f->stand_end && k < n; ++k)
        {
            if (standing->breaks && k < fr->break_count)
            {
                standing->breaks[k] = 0;
            }
            if (standing->cells)
            {
                standing->cells[k] = 0;
            }
            if (standing->roles)
            {
                standing->roles[k] = 0;
            }
            if (standing->row_spans)
            {
                standing->row_spans[k] = 0;
            }
            if (standing->turns)
            {
                standing->turns[k] = 0;
            }
            if (standing->spans && k < fr->span_count)
            {
                standing->spans[k] = 0;
            }
        }
        fr->break_before = standing->breaks ? standing->breaks : fr->break_before;
        fr->cells = standing->cells ? standing->cells : fr->cells;
        fr->row_roles = standing->roles ? standing->roles : fr->row_roles;
        fr->row_spans = standing->row_spans ? standing->row_spans : fr->row_spans;
        fr->cell_turns = standing->turns ? standing->turns : fr->cell_turns;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN)
    {
        /* The cell is set upright: each of its paragraphs, from the one opening it to the one
         * closing it, loses its turn. */
        litryn_text_layout_frames *fr = &standing->frames;
        const size_t n = f->paragraphs;
        if (standing->n && standing->n != n)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        standing->n = n;
        const litryn_result r = standing_copy(a, fr->cell_turns, n, &standing->turns);
        if (r != LITRYN_OK)
        {
            return r;
        }
        size_t from = i;
        size_t to = i + 1;
        while (from && !(fr->cells[from] & LITRYN_FLOW_CELL_OPENS))
        {
            --from;
        }
        while (to < n && !(fr->cells[to - 1] & LITRYN_FLOW_CELL_CLOSES))
        {
            ++to;
        }
        memset(standing->turns + from, 0, to - from);
        fr->cell_turns = standing->turns;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (refusal == LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW)
    {
        /* Each object at a column's edge stands at its anchor line. */
        standing->frames.anchors = NULL;
        standing->frames.anchor_count = 0;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    if (wrap_refusal(refusal))
    {
        standing->frames.wraps_ignored = true;
        return standing->request.stand_ins
                   ? litryn_vector_append(standing->request.stand_ins, &found, 1)
                   : LITRYN_OK;
    }
    const bool lanes = refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS ||
                       refusal == LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH;
    unsigned *cleared = lanes ? standing->lanes : standing->spans;
    if (i >= (lanes ? standing->frames.split_count : standing->frames.span_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A list item's span goes with its marker's, the paragraph before it. */
    const bool marker = !lanes && i && standing->frames.indent_count &&
                        standing->frames.hanging_ends[i - 1] && cleared[i - 1];
    if (!cleared[i] && !marker)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Each stand-in clears one more. */
    }
    cleared[i] = 0;
    if (marker)
    {
        cleared[i - 1] = 0;
    }
    return standing->request.stand_ins
               ? litryn_vector_append(standing->request.stand_ins, &found, 1)
               : LITRYN_OK;
}

static void standing_destroy(litryn_allocator a, standing_request *standing)
{
    litryn_deallocate(a, standing->breaks, standing->breaks ? standing->frames.break_count : 0, 1);
    litryn_deallocate(a, standing->cells, standing->cells ? standing->n : 0, 1);
    litryn_deallocate(a, standing->roles, standing->roles ? standing->n : 0, 1);
    litryn_deallocate(a, standing->row_spans,
                      standing->row_spans ? standing->n * sizeof(unsigned) : 0, _Alignof(unsigned));
    litryn_deallocate(a, standing->turns, standing->turns ? standing->n : 0, 1);
    litryn_deallocate(a, standing->lanes,
                      standing->lanes ? standing->frames.split_count * sizeof(unsigned) : 0,
                      _Alignof(unsigned));
    litryn_deallocate(a, standing->spans,
                      standing->spans ? standing->frames.span_count * sizeof(unsigned) : 0,
                      _Alignof(unsigned));
}

static void frame_destroy(frame_composition *f)
{
    litryn_deallocate(f->allocator, f->first_kinds,
                      f->first_kinds ? f->flow.region_count * sizeof(*f->first_kinds) : 0,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->first_lengths,
                      f->first_lengths ? f->flow.region_count * sizeof(*f->first_lengths) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, f->first_metrics,
                      f->first_metrics ? 3 * f->paragraphs * sizeof(*f->first_metrics) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_vector_destroy(&f->outline_rings);
    litryn_vector_destroy(&f->wrap_outlines);
    litryn_deallocate(f->allocator, f->rooms, f->flow.region_count * sizeof(*f->rooms),
                      _Alignof(struct room_region));
    litryn_deallocate(f->allocator, f->shaped, f->flow.region_count * sizeof(*f->shaped),
                      _Alignof(litryn_u64));
    litryn_deallocate(f->allocator, f->along, f->flow.region_count * sizeof(*f->along),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->wraps, f->flow.wrap_count * sizeof(*f->wraps),
                      _Alignof(litryn_paragraph_wrap));
    litryn_deallocate(f->allocator, f->wrap_read, f->wrap_read_count * sizeof(*f->wrap_read),
                      _Alignof(litryn_publishing_wrap_block));
    litryn_deallocate(f->allocator, f->start_aligned, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->fitting, f->settings_count * sizeof(bool), _Alignof(bool));
    litryn_deallocate(f->allocator, f->justify_last, f->settings_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, f->scoring, f->settings_count * sizeof(*f->scoring),
                      _Alignof(litryn_paragraph_scoring));
    litryn_deallocate(f->allocator, (void *)f->flow.regions,
                      f->flow.region_count * sizeof(*f->flow.regions),
                      _Alignof(litryn_paragraph_region));
    litryn_deallocate(f->allocator, (void *)f->flow.spacing,
                      f->flow.spacing_count * sizeof(*f->flow.spacing),
                      _Alignof(litryn_paragraph_block_space));
    litryn_deallocate(f->allocator, (void *)f->flow.region_starts, f->flow.region_count,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, (void *)f->flow.balance, f->flow.region_count,
                      _Alignof(unsigned char));
    litryn_deallocate(f->allocator, f->struts, f->paragraphs * sizeof(*f->struts),
                      _Alignof(litryn_line_geometry_strut));
    litryn_deallocate(f->allocator, (void *)f->flow.paragraph_identity,
                      f->flow.identity_count * f->flow.identity_words * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(f->allocator, f->positions, f->position_count * sizeof(*f->positions),
                      _Alignof(litryn_publishing_flow_position));
    litryn_deallocate(f->allocator, (void *)f->flow.keeps,
                      f->flow.keep_count * sizeof(*f->flow.keeps), _Alignof(litryn_paragraph_keep));
    litryn_deallocate(f->allocator, f->start_regions, f->paragraphs * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, (void *)f->flow.cap_lines, f->flow.cap_count, 1);
    litryn_deallocate(f->allocator, f->measures,
                      f->measures ? f->paragraphs * sizeof(*f->measures) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, (void *)f->flow.cap_widths,
                      f->flow.cap_count * sizeof(litryn_layout_unit), _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, (void *)f->flow.cap_pitches,
                      f->flow.cap_count * sizeof(litryn_layout_unit), _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, (void *)f->flow.cap_ends, f->flow.cap_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, (void *)f->flow.split_lanes,
                      f->flow.split_count * sizeof(unsigned), _Alignof(unsigned));
    litryn_deallocate(f->allocator, (void *)f->flow.split_measures,
                      f->flow.split_count * sizeof(litryn_layout_unit),
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, f->splits, f->flow.split_count * sizeof(*f->splits),
                      _Alignof(litryn_publishing_flow_split));
    litryn_deallocate(f->allocator, (void *)f->flow.span_columns,
                      f->flow.span_count * sizeof(unsigned), _Alignof(unsigned));
    litryn_deallocate(f->allocator, (void *)f->flow.span_right, f->flow.span_count * sizeof(bool),
                      _Alignof(bool));
    litryn_deallocate(f->allocator, (void *)f->flow.span_measures,
                      f->flow.span_count * sizeof(litryn_layout_unit),
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, f->regions, f->region_total * sizeof(*f->regions),
                      _Alignof(litryn_publishing_flow_region));
    litryn_deallocate(f->allocator, (void *)f->flow.first_line_ends,
                      f->flow.first_line_count * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(f->allocator, (void *)f->flow.note_bodies,
                      f->flow.note_body_count * sizeof(unsigned), _Alignof(unsigned));
    litryn_deallocate(f->allocator, (void *)f->flow.note_marks, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->areas, f->area_count * sizeof(*f->areas),
                      _Alignof(litryn_publishing_flow_area));
    litryn_deallocate(f->allocator, f->note_mark_lines, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->note_starts, f->flow.note_count * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(f->allocator, f->kept, f->kept ? f->paragraphs * sizeof(*f->kept) : 0,
                      _Alignof(litryn_layout_unit));
    litryn_deallocate(f->allocator, f->grid, f->grid ? f->paragraphs * sizeof(*f->grid) : 0,
                      _Alignof(bool));
}

static litryn_result frame_strut(void *user, const litryn_line_geometry_strut_request *q,
                                 litryn_line_geometry_strut *out)
{
    const frame_composition *f = user;
    if (q->linebreak != f->linebreak || q->paragraph >= f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = f->struts[q->paragraph];
    return LITRYN_OK;
}

static litryn_result frame_spacing(void *user, const litryn_block_layout_spacing_request *q,
                                   litryn_block_layout_spacing *out)
{
    const frame_composition *f = user;
    if (q->input_paragraph >= f->flow.spacing_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_block_space *s = &f->flow.spacing[q->input_paragraph];
    *out = (litryn_block_layout_spacing){.before = s->before, .after = s->after};
    return LITRYN_OK;
}

static litryn_result frame_vertical(void *user, const litryn_line_compose_view *v, size_t line,
                                    litryn_paragraph_vertical *out)
{
    const frame_composition *f = user;
    if (line >= v->line_count || litryn_line_compose_line_at(v, line).paragraph >= f->paragraphs ||
        v->linebreak != f->linebreak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_geometry_measure_request q = {
        .composition = v,
        .line = line,
        .strut = f->struts[litryn_line_compose_line_at(v, line).paragraph],
        .font_metrics = f->request->metrics,
        .font_metrics_user = f->request->metrics_user};
    litryn_line_geometry_measurement measured;
    litryn_result s = litryn_line_geometry_measure(&q, &measured);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (measured.outcome != LITRYN_LINE_GEOMETRY_READY)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_paragraph_vertical){.above = measured.line.above_baseline,
                                       .below = measured.line.below_baseline,
                                       .ascent = measured.line.content_ascent};
    const litryn_text_layout_frames *frames = f->request->frames;
    if (frames->indent_count &&
        frames->hanging_ends[litryn_line_compose_line_at(v, line).paragraph])
    {
        *out = (litryn_paragraph_vertical){0}; /* A hanging marker takes no block extent. */
    }
    return LITRYN_OK;
}

/* Mirrors line geometry: a line's extents are the strut and each fragment's scaled
 * font metrics. Selected lines still go through frame_vertical in final replay. */
static litryn_result frame_vertical_intrinsic(void *user,
                                              const litryn_paragraph_vertical_intrinsic_request *q,
                                              litryn_paragraph_vertical_certificate *out)
{
    const frame_composition *f = user;
    if (q->paragraph >= f->paragraphs || q->linebreak != f->linebreak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_layout_frames *frames = f->request->frames;
    const litryn_line_geometry_strut strut = f->struts[q->paragraph];
    if (frames->indent_count && frames->hanging_ends[q->paragraph])
    {
        *out = (litryn_paragraph_vertical_certificate){.certified = true};
        return LITRYN_OK;
    }
    if (strut.above_baseline < 0 || strut.below_baseline < 0 ||
        (!strut.above_baseline && !strut.below_baseline))
    {
        return LITRYN_OK; /* Exact composition reports the invalid strut. */
    }
    if (!q->fragment)
    {
        *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                       .vertical = {.above = strut.above_baseline,
                                                                    .below = strut.below_baseline,
                                                                    .ascent = strut.ascent}};
        return LITRYN_OK;
    }
    const litryn_shaped_fragment *fragment = q->fragment;
    if (q->object)
    {
        /* An inline object stands on the baseline at its box's extents, as line geometry sets
         * them (LANGUAGE §5). */
        *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                       .vertical = q->object_extents};
        return LITRYN_OK;
    }
    if (cap_fragment(f->context, q->paragraph, &fragment->key, fragment->face))
    {
        /* A drop cap sets no line's extent, as line geometry measures it: the floor alone. */
        *out = (litryn_paragraph_vertical_certificate){
            .certified = true,
            .vertical = {.above = strut.above_baseline, .below = strut.below_baseline}};
        return LITRYN_OK;
    }
    const litryn_line_geometry_font_metrics_request metrics_request = {
        .linebreak = f->linebreak,
        .key = fragment->key,
        .face = fragment->face,
        .script = fragment->script,
        .shaping_direction = fragment->shaping_direction,
        .units_per_em = fragment->units_per_em};
    litryn_line_geometry_font_metrics m = {0};
    litryn_result s = f->request->metrics(f->request->metrics_user, &metrics_request, &m);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (m.ascent < 0 || m.descent < 0)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit ascent;
    litryn_layout_unit descent;
    s = litryn_layout_from_length(fragment->key.size, &size);
    if (s == LITRYN_OK)
    {
        s = litryn_layout_scale_design(m.ascent, size, fragment->units_per_em, &ascent);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_layout_scale_design(m.descent, size, fragment->units_per_em, &descent);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    /* A face standing in for its text's first family sets no line's content height, as line
     * geometry measures it. */
    const bool stands_in = (fragment->face.value & LITRYN_TYPESETTING_FACE_STANDS_IN) != 0;
    *out = (litryn_paragraph_vertical_certificate){
        .certified = true,
        .vertical = {.above = ascent > strut.above_baseline ? ascent : strut.above_baseline,
                     .below = descent > strut.below_baseline ? descent : strut.below_baseline,
                     .ascent = stands_in ? 0 : ascent}};
    return LITRYN_OK;
}

/* The room regions, once (shaped frames, path frames and outline wraps ask them). */
static litryn_result rooms_open(frame_composition *f)
{
    const size_t count = f->flow.region_count;
    if (!count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (f->rooms)
    {
        return LITRYN_OK;
    }
    litryn_result r = LITRYN_OK;
    if (!f->outline_rings.element_size)
    {
        r = litryn_vector_init(&f->outline_rings, f->allocator, sizeof(litryn_path_segment),
                               _Alignof(litryn_path_segment));
    }
    r = r == LITRYN_OK ? frame_allocate(f, count, sizeof(*f->rooms), _Alignof(struct room_region),
                                        (void **)&f->rooms)
                       : r;
    r = r == LITRYN_OK ? frame_allocate(f, count, sizeof(*f->shaped), _Alignof(litryn_u64),
                                        (void **)&f->shaped)
                       : r;
    r = r == LITRYN_OK
            ? frame_allocate(f, count, sizeof(*f->along), _Alignof(bool), (void **)&f->along)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(f->rooms, 0, count * sizeof(*f->rooms));
    memset(f->shaped, 0, count * sizeof(*f->shaped));
    memset(f->along, 0, count * sizeof(*f->along));
    f->flow.shaped = f->shaped;
    f->flow.along = f->along;
    f->flow.room = frame_room;
    f->flow.room_user = f;
    return LITRYN_OK;
}

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Split paragraphs' lanes (`split`, LANGUAGE §4): in a thread whose frames' columns are all
 * as wide, exactly, each lane is the narrowest column, or an upright table cell's content (its
 * cell_edges), less the gutters over the lanes, rounded down (litryn_publishing_lane_width), and
 * the paragraph's lines are set in it as in a column of that width, its indent included. The
 * first paragraph that cannot be split is refused, and stands in set without lanes
 * (stand_in). */
static litryn_result frame_lanes(frame_composition *f, const litryn_publishing_view *model,
                                 const litryn_typesetting_view *shaped,
                                 litryn_layout_unit narrowest)
{
    const litryn_text_layout_frames *input = f->request->frames;
    f->flow.split_count = f->paragraphs;
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(unsigned), _Alignof(unsigned),
                             (void **)&f->flow.split_lanes));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_layout_unit),
                             _Alignof(litryn_layout_unit), (void **)&f->flow.split_measures));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(*f->splits),
                             _Alignof(litryn_publishing_flow_split), (void **)&f->splits));
    bool even = true;
    litryn_quantity first = {0};
    for (size_t frame = model->stories[input->story].first_frame; even && frame != SIZE_MAX;
         frame = model->frames[frame].next)
    {
        litryn_quantity width;
        FRAME_TRY(litryn_publishing_column_width(input->publishing, frame, &width));
        if (frame == model->stories[input->story].first_frame)
        {
            first = width;
        }
        else
        {
            FRAME_TRY(litryn_quantity_equal(first, width, &even));
        }
    }
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const unsigned lanes = input->split_lanes[i];
        const litryn_publishing_flow_split split = {
            .lanes = lanes,
            .from_right = lanes && (shaped->paragraphs[i].base_level & 1u),
            .gutter = lanes ? input->split_gutters[i] : 0};
        ((unsigned *)f->flow.split_lanes)[i] = f->flow.region_count ? lanes : 0;
        ((litryn_layout_unit *)f->flow.split_measures)[i] = 0;
        f->splits[i] = split;
        /* A story in no frame is unplaced, its text overset whole: it has no lanes to set. */
        if (!lanes || !f->flow.region_count)
        {
            f->splits[i].lanes = 0;
            continue;
        }
        /* A list's marker hangs beside its item's first line, in no lane (the item's lanes each
         * take its indent, LANGUAGE "Split paragraphs"); a table's cell (§8) is never split. */
        if (input->indent_count && input->hanging_ends[i])
        {
            ((unsigned *)f->flow.split_lanes)[i] = 0;
            f->splits[i].lanes = 0;
            continue;
        }
        /* In an upright cell, its content is the lanes' area (LANGUAGE "Where blocks stand"). */
        const bool cell = input->cells && input->cells[i];
        const bool turned = cell && input->cell_turns && input->cell_turns[i];
        if (cell && !turned)
        {
            if (!input->cell_edges || input->cell_edges[2 * i] < 0 ||
                input->cell_edges[2 * i] >= input->cell_edges[2 * i + 1])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->splits[i].left = input->cell_edges[2 * i];
            f->splits[i].width = input->cell_edges[2 * i + 1] - input->cell_edges[2 * i];
        }
        const litryn_layout_unit width = litryn_publishing_lane_width(narrowest, f->splits[i]);
        if (turned || (i < f->flow.cap_count && f->flow.cap_lines[i]) || !even || !width)
        {
            f->refusal = turned || (i < f->flow.cap_count && f->flow.cap_lines[i])
                             ? LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_PARAGRAPH
                             : LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS;
            f->split_paragraph = i;
            return LITRYN_OK;
        }
        ((litryn_layout_unit *)f->flow.split_measures)[i] = width;
        if (f->flow.paragraph_identity)
        {
            litryn_u64 *identity =
                (litryn_u64 *)f->flow.paragraph_identity + f->flow.identity_words * i;
            identity[9] = lanes;
            identity[10] = (litryn_u64)split.gutter;
            identity[11] = (litryn_u64)width;
        }
    }
    return LITRYN_OK;
}

/* Spanning paragraphs (`span`, LANGUAGE §4): in a thread whose frames have as many columns of
 * one width a gutter apart, exactly, a paragraph spans its columns, all of them when the frame has
 * fewer, from the first, or for a right-to-left paragraph spanning fewer than all to the last, at
 * the narrowest such span of the thread's frames (litryn_paragraph_flow.span_columns). In frames
 * all of one column nothing spans. The first that cannot span is refused: a list item, a table's
 * paragraph (LANGUAGE §8), a split paragraph or one with a drop cap wherever it stands, or any
 * in frames of other columns, and stands in set without its span (stand_in). */
static litryn_result frame_spans(frame_composition *f, const litryn_publishing_view *model,
                                 const litryn_typesetting_view *shaped)
{
    const litryn_text_layout_frames *input = f->request->frames;
    const size_t head = model->stories[input->story].first_frame;
    if (head == SIZE_MAX)
    {
        return LITRYN_OK; /* A story in no frame is unplaced, its text overset whole. */
    }
    bool even = true;
    {
        litryn_quantity width;
        FRAME_TRY(litryn_publishing_column_width(input->publishing, head, &width));
        for (size_t frame = model->frames[head].next; even && frame != SIZE_MAX;
             frame = model->frames[frame].next)
        {
            litryn_quantity other;
            FRAME_TRY(litryn_publishing_column_width(input->publishing, frame, &other));
            FRAME_TRY(litryn_quantity_equal(width, other, &even));
            const litryn_quantity g = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length =
                                           model->frames[head].lengths[LITRYN_PUBLISHING_GUTTER]};
            const litryn_quantity h = {.kind = LITRYN_QUANTITY_LENGTH,
                                       .as.length =
                                           model->frames[frame].lengths[LITRYN_PUBLISHING_GUTTER]};
            bool gutter = true;
            FRAME_TRY(litryn_quantity_equal(g, h, &gutter));
            even = even && gutter && model->frames[frame].columns == model->frames[head].columns;
        }
    }
    const size_t columns = model->frames[head].columns;
    /* Frames all of one column take a span as their column, whatever their widths. */
    bool multiple = columns > 1;
    for (size_t frame = head; frame != SIZE_MAX && !multiple; frame = model->frames[frame].next)
    {
        multiple = model->frames[frame].columns > 1;
    }
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        /* A table spans whole, its caller giving each of its paragraphs the table's span. */
        const bool marked =
            input->indent_count && (input->hanging_ends[i] || (i && input->hanging_ends[i - 1]));
        const bool paragraph = marked || (input->split_count && input->split_lanes[i]) ||
                               (i < f->flow.cap_count && f->flow.cap_lines[i]);
        if (input->span_columns[i] && (paragraph || (multiple && !even)))
        {
            f->refusal = paragraph ? LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_PARAGRAPH
                                   : LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS;
            /* A list's marker is generated: its item's text locates it. */
            f->split_paragraph =
                marked && input->hanging_ends[i] && i + 1 < f->paragraphs ? i + 1 : i;
            return LITRYN_OK;
        }
    }
    if (columns < 2)
    {
        return LITRYN_OK; /* A one-column frame's span is its column. */
    }
    f->flow.span_count = f->paragraphs;
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(unsigned), _Alignof(unsigned),
                             (void **)&f->flow.span_columns));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(bool), _Alignof(bool),
                             (void **)&f->flow.span_right));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_layout_unit),
                             _Alignof(litryn_layout_unit), (void **)&f->flow.span_measures));
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const unsigned asked = input->span_columns[i];
        const size_t n = asked == LITRYN_PUBLISHING_SPAN_ALL || asked > columns ? columns : asked;
        /* A table spanning some of the columns stands from the first, as its columns resolve. */
        const bool right = n >= 2 && n < columns && !(input->cells && input->cells[i]) &&
                           (shaped->paragraphs[i].base_level & 1u);
        litryn_layout_unit measure = 0;
        if (n >= 2)
        {
            FRAME_TRY(litryn_text_layout_span_measure(input->publishing, input->story, n, right,
                                                      &measure));
        }
        ((unsigned *)f->flow.span_columns)[i] = (unsigned)(n >= 2 ? n : 0);
        ((bool *)f->flow.span_right)[i] = right;
        ((litryn_layout_unit *)f->flow.span_measures)[i] = measure;
        if (f->flow.paragraph_identity && n >= 2)
        {
            litryn_u64 *identity =
                (litryn_u64 *)f->flow.paragraph_identity + f->flow.identity_words * i;
            identity[12] = (litryn_u64)n | (right ? 256u : 0u);
            identity[13] = (litryn_u64)measure;
        }
    }
    return LITRYN_OK;
}

/* The note whose body a paragraph is (LANGUAGE §8): the \\footnote its context is inside,
 * else null. */
static const litryn_typography_context *note_body(const litryn_typography_result *t, size_t context)
{
    for (size_t at = context; at != LITRYN_TYPOGRAPHY_NONE;)
    {
        const litryn_typography_context *c = litryn_typography_context_at(t, at);
        if (!c || (c->parent != LITRYN_TYPOGRAPHY_NONE && c->parent >= at))
        {
            return NULL;
        }
        if (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE)
        {
            return c;
        }
        at = c->parent;
    }
    return NULL;
}

/* Whether a mark's or body's contexts are one note's: an authored \\footnote's by its call, a
 * generated one's by its key (litryn_typography_context.note). */
static bool same_note(const litryn_typography_context *a, const litryn_typography_context *b)
{
    if (!a || !b)
    {
        return false;
    }
    if (a->note || b->note)
    {
        return a->note == b->note;
    }
    return litryn_authored_handle_is_valid(a->owner) &&
           litryn_authored_handle_equal(a->owner, b->owner);
}

/* A paragraph's first-baseline metrics (litryn_paragraph_flow.first_metrics): the cap height and
 * x-height of the face of its first run with one, at that run's size (0.7 and 0.5 of the size
 * where the face gives none, or with no face metrics), and its leading, its strut's height. */
static litryn_result first_metrics(frame_composition *f, const litryn_text_layout_request *q,
                                   const litryn_typesetting_view *shaped, size_t paragraph)
{
    litryn_layout_unit *out = f->first_metrics + 3 * paragraph;
    out[0] = out[1] = 0;
    const litryn_typesetting_paragraph *p = &shaped->paragraphs[paragraph];
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        const litryn_typesetting_run *run = &shaped->runs[k];
        if (!run->face.value)
        {
            continue;
        }
        litryn_layout_unit size;
        FRAME_TRY(litryn_layout_from_length(run->key.size, &size));
        litryn_typesetting_face_metrics m = {0};
        if (q->face_metrics)
        {
            FRAME_TRY(q->face_metrics(q->face_metrics_user, run->face, &m));
        }
        const bool cap = m.units_per_em && m.cap_height > 0;
        const bool x = m.units_per_em && m.x_height > 0;
        FRAME_TRY(litryn_layout_scale_design(cap ? m.cap_height : 7, size,
                                             cap ? m.units_per_em : 10, &out[0]));
        FRAME_TRY(
            litryn_layout_scale_design(x ? m.x_height : 5, size, x ? m.units_per_em : 10, &out[1]));
        break;
    }
    const litryn_line_geometry_strut *strut = &f->struts[paragraph];
    if (strut->above_baseline > INT64_MAX - strut->below_baseline)
    {
        return LITRYN_ERROR_LIMIT;
    }
    out[2] = strut->above_baseline + strut->below_baseline;
    return LITRYN_OK;
}

/* Whether hanging paragraph `i` holds nothing to set: an object's line on lines of its own (a
 * margin note's, or an object's with a wrap that takes no room), whose paint stands apart. */
static bool hanging_object(const litryn_typesetting_view *shaped, size_t i)
{
    return !shaped->paragraphs[i].logical_length;
}

/* An empty paragraph after a list's marker or a note's label (an empty \item{} or note's caret
 * line, LANGUAGE §8) shares its one line with the marker, whose line is as deep as its strut
 * and its glyphs' font (as line geometry measures it): its strut takes that line's extents, so
 * the marker stands within the line it hangs on, in its column and its note area. A margin note
 * (an object's line) keeps its anchor line's own strut. */
static litryn_result marker_floor(frame_composition *f, const litryn_text_layout_request *q,
                                  const litryn_typesetting_view *shaped,
                                  const litryn_linebreak_result *breaks, size_t paragraph)
{
    const litryn_text_layout_frames *input = q->frames;
    if (!paragraph || !input->indent_count || !input->hanging_ends[paragraph - 1] ||
        shaped->paragraphs[paragraph].logical_length)
    {
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph *p = &shaped->paragraphs[paragraph - 1];
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        if (shaped->runs[k].object)
        {
            return LITRYN_OK;
        }
    }
    litryn_line_geometry_strut floor = f->struts[paragraph - 1];
    for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
    {
        const litryn_typesetting_run *run = &shaped->runs[k];
        if (run->drop_cap)
        {
            continue;
        }
        litryn_line_geometry_font_metrics m = {0};
        FRAME_TRY(q->metrics(
            q->metrics_user,
            &(litryn_line_geometry_font_metrics_request){.linebreak = breaks,
                                                         .key = run->key,
                                                         .face = run->face,
                                                         .script = run->script,
                                                         .shaping_direction = run->direction,
                                                         .units_per_em = run->units_per_em},
            &m));
        if (m.ascent < 0 || m.descent < 0)
        {
            return LITRYN_OK; /* Line geometry reports the invalid metrics. */
        }
        litryn_layout_unit size;
        litryn_layout_unit ascent;
        litryn_layout_unit descent;
        FRAME_TRY(litryn_layout_from_length(run->key.size, &size));
        FRAME_TRY(litryn_layout_scale_design(m.ascent, size, run->units_per_em, &ascent));
        FRAME_TRY(litryn_layout_scale_design(m.descent, size, run->units_per_em, &descent));
        floor.above_baseline = ascent > floor.above_baseline ? ascent : floor.above_baseline;
        floor.below_baseline = descent > floor.below_baseline ? descent : floor.below_baseline;
    }
    litryn_line_geometry_strut *strut = &f->struts[paragraph];
    strut->above_baseline =
        floor.above_baseline > strut->above_baseline ? floor.above_baseline : strut->above_baseline;
    strut->below_baseline =
        floor.below_baseline > strut->below_baseline ? floor.below_baseline : strut->below_baseline;
    return LITRYN_OK;
}

/* An empty paragraph's line, and an empty body's number's or label's, is as deep as one line of
 * the text typed there: its strut takes the extents of its font's face, which a leading less than
 * them leaves to the glyphs of a line with text. */
static litryn_result empty_floor(frame_composition *f, const litryn_text_layout_request *q,
                                 const litryn_text_itemization_view *iv, size_t paragraph)
{
    const litryn_text_paragraph *p = &iv->paragraphs[paragraph];
    if ((p->kind != LITRYN_TEXT_PARAGRAPH_PERSISTENT_EMPTY && !p->transient) || p->object ||
        !q->face_metrics)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *context =
        litryn_typography_context_at(iv->typography, p->context);
    if (!context)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typography_values *v = context->values;
    const litryn_typesetting_scalar space = {
        .value = ' ', .kind = LITRYN_TEXT_ITEM_TEXT, .logical_length = 1};
    litryn_typesetting_font_request request = {.key = {.family = v->font_family,
                                                       .language = v->language,
                                                       .size = v->font_size,
                                                       .weight = v->weight,
                                                       .width = v->width,
                                                       .style = v->style},
                                               .utf8 = (const unsigned char *)" ",
                                               .logical_start = p->logical_start,
                                               .logical_length = 1,
                                               .scalars = &space,
                                               .scalar_count = 1};
    FRAME_TRY(litryn_typography_get_text(iv->typography, v->font_family, &request.family));
    FRAME_TRY(litryn_typography_get_text(iv->typography, v->language, &request.language));
    litryn_typesetting_font font = {0};
    FRAME_TRY(q->resolve_font(q->font_user, &request, &font));
    /* A face standing in sets no line's height (line geometry). */
    if (!font.found || (font.face.value & LITRYN_TYPESETTING_FACE_STANDS_IN))
    {
        return LITRYN_OK;
    }
    litryn_typesetting_face_metrics m = {0};
    FRAME_TRY(q->face_metrics(q->face_metrics_user, font.face, &m));
    if (!m.units_per_em || m.ascent < 0 || m.descent < 0)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit size;
    litryn_layout_unit ascent;
    litryn_layout_unit descent;
    FRAME_TRY(litryn_layout_from_length(v->font_size, &size));
    FRAME_TRY(litryn_layout_scale_design(m.ascent, size, m.units_per_em, &ascent));
    FRAME_TRY(litryn_layout_scale_design(m.descent, size, m.units_per_em, &descent));
    litryn_line_geometry_strut *strut = &f->struts[paragraph];
    strut->above_baseline = ascent > strut->above_baseline ? ascent : strut->above_baseline;
    strut->below_baseline = descent > strut->below_baseline ? descent : strut->below_baseline;
    strut->ascent = ascent;
    strut->descent = descent;
    return LITRYN_OK;
}

/* Footnotes (LANGUAGE §8; litryn_paragraph_flow.note_bodies): the bodies' paragraphs, which the
 * realization entered after the text, and each mark, paired by the \\footnote both are of, in
 * the order the marks stand. The bodies are set at the thread's narrowest column's measure, in
 * every column alike. A body with a drop cap, a break or a table (or lanes or a span, below)
 * refuses at the first mark. The gap above an area is the first body's
 * before-space; the bodies are set with none. */
static litryn_result frame_notes(frame_composition *f, const litryn_typesetting_view *shaped,
                                 litryn_layout_unit narrowest)
{
    const litryn_text_layout_frames *input = f->request->frames;
    litryn_text_itemization_view iv;
    FRAME_TRY(litryn_text_itemization_get(f->request->items, &iv));
    if (iv.paragraph_count != f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A story none of whose contexts is a mark's has none: its mappings are not read. */
    bool marked = false;
    const size_t contexts = litryn_typography_context_count(iv.typography);
    for (size_t i = 0; i < contexts && !marked; ++i)
    {
        const litryn_typography_context *c = litryn_typography_context_at(iv.typography, i);
        marked = c && c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK;
    }
    if (!marked)
    {
        return LITRYN_OK;
    }
    /* The marks: generated mappings of a mark's context, one mark per \\footnote met in turn. */
    size_t marks = 0;
    const litryn_typography_context *previous = NULL;
    size_t cursor = 0;
    for (size_t m = 0; m < iv.mapping_count; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&iv, &cursor, m);
        const litryn_typography_context *c =
            litryn_typography_context_at(iv.typography, mapping.context);
        if (mapping.owner.domain == LITRYN_FLOW_GENERATED && c &&
            c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK && mapping.logical_length &&
            !same_note(previous, c))
        {
            ++marks;
            previous = c;
        }
    }
    if (!marks)
    {
        return LITRYN_OK;
    }
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(unsigned), _Alignof(unsigned),
                             (void **)&f->flow.note_bodies));
    f->flow.note_body_count = f->paragraphs;
    FRAME_TRY(
        frame_allocate(f, marks, sizeof(size_t), _Alignof(size_t), (void **)&f->flow.note_marks));
    f->flow.note_count = marks;
    size_t *at = (size_t *)f->flow.note_marks;
    unsigned *bodies = (unsigned *)f->flow.note_bodies;
    /* Each mark's context, to pair its body. */
    const litryn_typography_context **owners = NULL;
    const size_t owner_count = marks;
    FRAME_TRY(frame_allocate(f, owner_count, sizeof(*owners),
                             _Alignof(const litryn_typography_context *), (void **)&owners));
    /* Each mark's note, by its context, and its offset: the first of its bytes. */
    size_t k = 0;
    previous = NULL;
    cursor = 0;
    for (size_t m = 0; m < iv.mapping_count && k < marks; ++m)
    {
        const litryn_text_mapping mapping = litryn_text_mapping_at(&iv, &cursor, m);
        const litryn_typography_context *c =
            litryn_typography_context_at(iv.typography, mapping.context);
        if (mapping.owner.domain != LITRYN_FLOW_GENERATED || !c ||
            c->semantic != LITRYN_TYPOGRAPHY_SEMANTIC_FOOTNOTE_MARK || !mapping.logical_length)
        {
            continue;
        }
        if (same_note(previous, c))
        {
            continue; /* A mark of several mappings is one mark. */
        }
        previous = c;
        owners[k] = c;
        at[k++] = mapping.logical_start;
    }
    /* The bodies, notes in their marks' order. */
    size_t note = 0;
    const litryn_typography_context *open = NULL;
    bool paired = true;
    size_t first_body = f->paragraphs;
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const litryn_typography_context *owner = note_body(iv.typography, iv.paragraphs[i].context);
        bodies[i] = 0;
        if (!owner)
        {
            paired &= first_body == f->paragraphs; /* The bodies are the last paragraphs. */
            continue;
        }
        first_body = first_body < i ? first_body : i;
        if (!same_note(open, owner))
        {
            open = owner;
            /* The next mark's note. */
            paired &= note < marks && same_note(owners[note], owner);
            ++note;
        }
        bodies[i] = (unsigned)note;
    }
    paired &= note == marks;
    litryn_deallocate(f->allocator, owners, owner_count * sizeof(*owners),
                      _Alignof(const litryn_typography_context *));
    f->storage -= owner_count * sizeof(*owners);
    /* The paragraph of the first mark, where a refusal is located. */
    f->first_mark = 0;
    while (f->first_mark + 1 < f->paragraphs &&
           shaped->paragraphs[f->first_mark + 1].logical_start <= at[0])
    {
        ++f->first_mark;
    }
    /* A body breaks to no column, frame or page, and has no table: one that does stands in,
     * the paragraph set without its break, the table's paragraphs without their table. */
    size_t broken = SIZE_MAX;
    for (size_t i = first_body; i < f->paragraphs && broken == SIZE_MAX; ++i)
    {
        if ((i < f->flow.break_count && f->flow.break_before[i] != 0) ||
            (input->cells && input->cells[i]))
        {
            broken = i;
        }
    }
    if (!paired || broken != SIZE_MAX)
    {
        f->refusal = paired && input->cells && input->cells[broken]
                         ? LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_TABLE
                         : LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
        f->split_paragraph = paired ? broken : f->first_mark;
        f->stand_end = f->split_paragraph + (paired ? 1 : 0);
        while (paired && input->cells && input->cells[broken] && f->stand_end < f->paragraphs &&
               input->cells[f->stand_end])
        {
            ++f->stand_end;
        }
        return LITRYN_OK;
    }
    f->flow.note_measure = narrowest;
    /* The bodies: no spacing, no keep; the gap above an area is the first body's before-space. */
    /* The gap: the first body paragraph's before-space that is no marker's (a marker has none). */
    size_t gap_from = first_body;
    while (gap_from + 1 < f->paragraphs && input->indent_count && input->hanging_ends[gap_from])
    {
        ++gap_from;
    }
    f->flow.note_gap = f->flow.spacing[gap_from].before;
    for (size_t i = first_body; i < f->paragraphs; ++i)
    {
        ((litryn_paragraph_block_space *)f->flow.spacing)[i] = (litryn_paragraph_block_space){0};
        if (f->flow.keeps)
        {
            ((litryn_paragraph_keep *)f->flow.keeps)[i] = (litryn_paragraph_keep){0};
        }
    }
    if (f->flow.grid_align)
    {
        /* A note is set in its area, never on the baseline grid. */
        FRAME_TRY(
            frame_allocate(f, f->paragraphs, sizeof(*f->grid), _Alignof(bool), (void **)&f->grid));
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            f->grid[i] = i < first_body && f->flow.grid_align[i];
            if (i >= first_body && f->flow.paragraph_identity && f->flow.identity_words > 16)
            {
                litryn_u64 *identity =
                    (litryn_u64 *)f->flow.paragraph_identity + f->flow.identity_words * i;
                identity[14] = identity[15] = identity[16] = 0;
            }
        }
        f->flow.grid_align = f->grid;
    }
    if (f->flow.kept_before)
    {
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(*f->kept), _Alignof(litryn_layout_unit),
                                 (void **)&f->kept));
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            f->kept[i] = i < first_body ? f->flow.kept_before[i] : 0;
        }
        f->flow.kept_before = f->kept;
    }
    return LITRYN_OK;
}

/* The plan's footnotes from composition (litryn_publishing_flow_plan.areas): the areas, each
 * mark's line and each note's first line. */
static litryn_result frame_notes_plan(frame_composition *f,
                                      const litryn_paragraph_optimizer_view *selected)
{
    const size_t count = f->flow.note_count;
    f->area_count = selected->area_count;
    FRAME_TRY(frame_allocate(f, f->area_count, sizeof(*f->areas),
                             _Alignof(litryn_publishing_flow_area), (void **)&f->areas));
    for (size_t k = 0; k < f->area_count; ++k)
    {
        f->areas[k] = (litryn_publishing_flow_area){.column = selected->areas[k].region,
                                                    .height = selected->areas[k].height};
    }
    FRAME_TRY(
        frame_allocate(f, count, sizeof(size_t), _Alignof(size_t), (void **)&f->note_mark_lines));
    FRAME_TRY(frame_allocate(f, count, sizeof(size_t), _Alignof(size_t), (void **)&f->note_starts));
    /* The bodies' first paragraph, and each note's first line: its first paragraph's. */
    f->note_paragraph = f->paragraphs;
    unsigned note = 0;
    for (size_t i = 0; i < selected->paragraph_count; ++i)
    {
        const size_t pi = selected->paragraphs[i].input_paragraph;
        if (pi != i || pi >= f->flow.note_body_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const unsigned body = f->flow.note_bodies[pi];
        if (body && f->note_paragraph == f->paragraphs)
        {
            f->note_paragraph = pi;
        }
        if (body && body != note)
        {
            if (note >= count || body != note + 1 || !selected->paragraphs[i].line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            f->note_starts[note] = selected->paragraphs[i].first_line;
            note = body;
        }
    }
    if (note != count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each mark's line: the text line whose bytes hold it. */
    size_t line = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const size_t mark = f->flow.note_marks[k];
        while (line < f->note_starts[0] &&
               !(selected->lines[line].selected.logical_start <= mark &&
                 mark < selected->lines[line].selected.consumed_boundary))
        {
            ++line;
        }
        if (line == f->note_starts[0])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->note_mark_lines[k] = line;
    }
    return LITRYN_OK;
}

static litryn_result frame_setup(frame_composition *f, const litryn_linebreak_result *breaks,
                                 const litryn_typesetting_result *shape)
{
    const litryn_text_layout_request *q = f->request;
    const litryn_text_layout_frames *input = q->frames;
    litryn_publishing_view model;
    litryn_typesetting_view shaped;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    FRAME_TRY(litryn_typesetting_get(shape, &shaped));
    if (f->context->optical)
    {
        f->storage = f->context->optical->changes.capacity * sizeof(optical_edge);
    }
    if (model.page_count > q->limits.pages)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (input->story >= model.story_count || !q->metrics || !q->strut ||
        (input->spacing_count &&
         (input->spacing_count != shaped.paragraph_count || !input->spacing)) ||
        (input->kept_before && !input->spacing_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((input->composer_count != 0) != (input->line_oriented != NULL) ||
        (input->composer_count && input->composer_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((input->break_count != 0) != (input->break_before != NULL) ||
        (input->break_count && input->break_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < input->break_count; ++i)
    {
        if (input->break_before[i] > 5)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    f->flow.break_before = input->break_before;
    f->flow.break_count = input->break_count;
    if ((input->keep_count != 0) != (input->keeps != NULL) ||
        (input->keep_count && input->keep_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < input->keep_count; ++i)
    {
        if (input->keeps[i].minimum_before > 8 || input->keeps[i].minimum_after > 8)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The story's composer (LANGUAGE §6), for paragraphs given none. */
    f->line_oriented = q->composition && q->composition->present &&
                       q->composition->composer == LITRYN_COMPOSER_LINE;
    f->flow.line_oriented = input->line_oriented;
    if ((input->indent_count != 0) != (input->indents != NULL) ||
        (input->indent_count != 0 && !input->hanging_ends) ||
        (input->indent_count && input->indent_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((input->insets || input->line_indents) && !input->indent_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    f->flow.indents = input->indents;
    f->flow.line_indents = input->line_indents;
    f->flow.indent_count = input->indent_count;
    f->flow.composer_count = input->composer_count;
    if ((input->split_count != 0) != (input->split_lanes != NULL) ||
        (input->split_count != 0) != (input->split_gutters != NULL) ||
        (input->split_count && input->split_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool split = false;
    for (size_t i = 0; i < input->split_count; ++i)
    {
        if (input->split_lanes[i] == 1 || input->split_lanes[i] > LITRYN_PUBLISHING_COLUMNS_MAX ||
            input->split_gutters[i] < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        split |= input->split_lanes[i] != 0;
    }
    if ((input->span_count != 0) != (input->span_columns != NULL) ||
        (input->span_count && input->span_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool spanning = false;
    for (size_t i = 0; i < input->span_count; ++i)
    {
        const unsigned columns = input->span_columns[i];
        if (columns == 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        spanning |= columns != 0;
    }
    if ((input->grid_count != 0) != (input->grid_align != NULL) ||
        (input->grid_count && input->grid_count != shaped.paragraph_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The baseline grid (LANGUAGE §4): its increment and start each rounded once. */
    bool gridded = false;
    for (size_t i = 0; model.baseline_grid.absolute.numerator && i < input->grid_count; ++i)
    {
        gridded |= input->grid_align[i];
    }
    if (gridded)
    {
        FRAME_TRY(litryn_layout_from_length(model.baseline_grid, &f->flow.grid_increment));
        if (model.baseline_grid_start.absolute.numerator)
        {
            FRAME_TRY(litryn_layout_from_length(model.baseline_grid_start, &f->flow.grid_start));
        }
        if (f->flow.grid_increment <= 0)
        {
            return LITRYN_ERROR_LIMIT; /* Below a layout unit. */
        }
        f->flow.grid_tolerance = LITRYN_LAYOUT_GRID_TOLERANCE;
        f->flow.grid_align = input->grid_align;
        f->flow.grid_count = input->grid_count;
    }
    f->linebreak = breaks;
    f->paragraphs = shaped.paragraph_count;
    if (input->keep_count && input->keep_count != f->paragraphs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    f->flow.spacing_count = shaped.paragraph_count;
    f->flow.kept_before = input->kept_before;
    if ((input->cells != NULL) != (input->row_heights != NULL) ||
        (input->cells && !input->keep_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((input->row_roles || input->row_spans || input->cell_turns || input->table_spaces) &&
        !input->cells)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((input->cell_turns && !input->cell_edges) || (input->cell_edges && !input->cells))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool quartered = false; /* A cell turned a quarter or three (the flow's cell_measures). */
    for (size_t i = 0; input->cell_turns && i < f->paragraphs; ++i)
    {
        /* A turned cell's paragraph is a cell's, its content between its edges. */
        const unsigned char turn = input->cell_turns[i];
        if (turn > 3 || (turn && (!input->cells[i] || input->cell_edges[2 * i] < 0 ||
                                  input->cell_edges[2 * i] >= input->cell_edges[2 * i + 1])))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        quartered |= (turn & 1u) != 0;
    }
    if (quartered)
    {
        /* One unit until learnt (learn_turned), which marks the paragraph turned a quarter. */
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(*f->measures),
                                 _Alignof(litryn_layout_unit), (void **)&f->measures));
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            f->measures[i] = input->cell_turns[i] & 1u ? 1 : 0;
        }
    }
    if ((input->anchor_count != 0) != (input->anchors != NULL) ||
        (input->anchor_count && input->anchor_count != f->paragraphs) ||
        (input->nudge_count != 0) != (input->nudges != NULL) ||
        (input->nudge_count && input->nudge_count != f->paragraphs) ||
        (input->side_count != 0) != (input->side_offsets != NULL) ||
        (input->side_count && input->side_count != f->paragraphs))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t anchored = SIZE_MAX; /* The first paragraph of an object at a column's edge. */
    for (size_t i = 0; i < input->anchor_count && anchored == SIZE_MAX; ++i)
    {
        if (input->anchors[i] > 2)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        anchored = input->anchors[i] ? i : SIZE_MAX;
    }
    if (anchored != SIZE_MAX)
    {
        f->flow.anchors = input->anchors;
        f->flow.anchor_count = input->anchor_count;
    }
    f->flow.row_spans = input->row_spans;
    f->flow.cell_measures = f->measures;
    f->flow.cells = input->cells;
    f->flow.row_heights = input->row_heights;
    f->flow.table_spaces = input->table_spaces;
    f->flow.cell_count = input->cells ? f->paragraphs : 0;
    f->flow.row_roles = input->row_roles;
    f->flow.opens_page = input->opens_page;
    f->flow.vertical = frame_vertical;
    f->flow.vertical_intrinsic = frame_vertical_intrinsic;
    f->flow.vertical_user = f;
    /* Drop caps (LANGUAGE §4): a paragraph's cap runs, which shaping sized, lead it. */
    for (size_t i = 0; i < shaped.run_count && !f->caps; ++i)
    {
        f->caps += shaped.runs[i].drop_cap != 0;
    }
    if (f->caps)
    {
        f->flow.cap_count = f->paragraphs;
        FRAME_TRY(frame_allocate(f, f->paragraphs, 1, 1, (void **)&f->flow.cap_lines));
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_layout_unit),
                                 _Alignof(litryn_layout_unit), (void **)&f->flow.cap_widths));
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_layout_unit),
                                 _Alignof(litryn_layout_unit), (void **)&f->flow.cap_pitches));
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(size_t), _Alignof(size_t),
                                 (void **)&f->flow.cap_ends));
    }
    /* First lines (LANGUAGE §4): each ends where shaping styled it, a break it chose
     * (litryn_paragraph_flow.first_line_ends); a probe's is not chosen yet. */
    bool lined = false;
    for (size_t i = 0; i < f->paragraphs && !lined; ++i)
    {
        lined = shaped.paragraphs[i].first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE &&
                !shaped.paragraphs[i].first_line_probe;
    }
    if (lined)
    {
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(size_t), _Alignof(size_t),
                                 (void **)&f->flow.first_line_ends));
        f->flow.first_line_count = f->paragraphs;
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            const litryn_typesetting_paragraph *p = &shaped.paragraphs[i];
            ((size_t *)f->flow.first_line_ends)[i] =
                p->first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE && !p->first_line_probe
                    ? p->logical_start + p->first_line
                    : SIZE_MAX;
        }
    }
    /* A drop cap's lines keep together (litryn_paragraph_flow.cap_lines): with caps the keep
     * policy runs, with no other keep than theirs unless the caller's. */
    if (input->keep_count || f->caps)
    {
        f->flow.keep_count = f->paragraphs;
        FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_paragraph_keep),
                                 _Alignof(litryn_paragraph_keep), (void **)&f->flow.keeps));
        for (size_t i = 0; i < f->paragraphs; ++i)
        {
            ((litryn_paragraph_keep *)f->flow.keeps)[i] =
                input->keep_count
                    ? (litryn_paragraph_keep){.minimum_before = input->keeps[i].minimum_before,
                                              .minimum_after = input->keeps[i].minimum_after,
                                              .with_next = input->keeps[i].with_next,
                                              .together = input->keeps[i].together}
                    : (litryn_paragraph_keep){0};
        }
    }
    size_t frame = model.stories[input->story].first_frame;
    size_t visits = 0;
    bool balanced = false;
    while (frame != SIZE_MAX)
    {
        if (frame >= model.frame_count || ++visits > model.frame_count ||
            model.frames[frame].story != input->story ||
            model.frames[frame].columns > SIZE_MAX - f->flow.region_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        f->flow.region_count += model.frames[frame].columns;
        balanced |= model.frames[frame].column_balance && model.frames[frame].columns > 1;
        frame = model.frames[frame].next;
    }
    /* Frames whose columns balance (litryn_paragraph_flow.balance): the one holding the last
     * line does. */
    if (balanced)
    {
        FRAME_TRY(frame_allocate(f, f->flow.region_count, sizeof(unsigned char),
                                 _Alignof(unsigned char), (void **)&f->flow.balance));
    }
    FRAME_TRY(frame_allocate(f, f->flow.region_count, sizeof(litryn_paragraph_region),
                             _Alignof(litryn_paragraph_region), (void **)&f->flow.regions));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(*f->struts),
                             _Alignof(litryn_line_geometry_strut), (void **)&f->struts));
    FRAME_TRY(frame_allocate(f, f->paragraphs, sizeof(litryn_paragraph_block_space),
                             _Alignof(litryn_paragraph_block_space), (void **)&f->flow.spacing));
    if (q->reuse && f->paragraphs)
    {
        /* With box insets, the left and right ones too: the left moves the lines; with drop caps
         * (after the insets, zero without them), each cap's lines and width; with first or end
         * indents (after those, zero without them), the first line's and the end one; with split
         * paragraphs (after those, zero where unused), each one's lanes, gutter and lane measure;
         * with spans (after those), its columns and edge and its span's measure; on the baseline
         * grid (after those), whether it is aligned, the increment and the start. */
        f->flow.identity_count = f->paragraphs;
        f->flow.identity_words = f->flow.cell_measures ? 18
                                 : gridded             ? 17
                                 : spanning            ? 14
                                 : split               ? 12
                                 : input->line_indents ? 9
                                 : f->caps             ? 7
                                 : input->insets       ? 5
                                                       : 3;
        FRAME_TRY(frame_allocate(f, f->paragraphs, f->flow.identity_words * sizeof(litryn_u64),
                                 _Alignof(litryn_u64), (void **)&f->flow.paragraph_identity));
    }
    /* Spans make their bands from each frame's first column and page (span_columns), and
     * `hyphenate-across: spread` finds a page turn by them (litryn_paragraph_scoring.across). */
    bool turns = false;
    litryn_text_itemization_view items;
    FRAME_TRY(litryn_text_itemization_get(q->items, &items));
    for (size_t i = 0; i < items.paragraph_count && !turns; ++i)
    {
        const litryn_publishing_paragraph *d = items.paragraphs[i].paragraph_defaults;
        turns = d && (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) &&
                d->hyphenate_across == 2;
    }
    if (input->break_count || spanning || turns)
    {
        FRAME_TRY(frame_allocate(f, f->flow.region_count, sizeof(unsigned char),
                                 _Alignof(unsigned char), (void **)&f->flow.region_starts));
    }
    /* A frame's first baseline (litryn_paragraph_flow.first_kinds): only with one written. */
    f->first_framed = SIZE_MAX;
    for (frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        if (model.frames[frame].first_baseline && f->first_framed == SIZE_MAX)
        {
            f->first_framed = frame;
        }
    }
    if (f->first_framed != SIZE_MAX)
    {
        FRAME_TRY(frame_allocate(f, f->flow.region_count, sizeof(*f->first_kinds),
                                 _Alignof(unsigned char), (void **)&f->first_kinds));
        FRAME_TRY(frame_allocate(f, f->flow.region_count, sizeof(*f->first_lengths),
                                 _Alignof(litryn_layout_unit), (void **)&f->first_lengths));
        FRAME_TRY(frame_allocate(f, 3 * f->paragraphs, sizeof(*f->first_metrics),
                                 _Alignof(litryn_layout_unit), (void **)&f->first_metrics));
    }
    size_t region = 0;
    size_t previous_page = SIZE_MAX;
    litryn_layout_unit narrowest = 0; /* The thread's narrowest column, which sets lane widths. */
    for (frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        for (size_t i = 0; i < model.frames[frame].columns; ++i)
        {
            if (region >= f->flow.region_count || !f->flow.regions)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, i, &box));
            if (f->flow.region_starts)
            {
                /* A page's first region also says the page's side, which a side break asks for
                 * (bit 2 a left page, bit 3 a right one). */
                const unsigned sided = box.side == LITRYN_PUBLISHING_SIDE_LEFT    ? 4U
                                       : box.side == LITRYN_PUBLISHING_SIDE_RIGHT ? 8U
                                                                                  : 0U;
                ((unsigned char *)f->flow.region_starts)[region] =
                    (unsigned char)((i == 0 ? 1U : 0U) |
                                    (box.page != previous_page ? 2U | sided : 0U));
            }
            previous_page = box.page;
            if (f->flow.balance)
            {
                ((unsigned char *)f->flow.balance)[region] =
                    (unsigned char)(model.frames[frame].column_balance ? (i == 0 ? 3U : 1U) : 0U);
            }
            if (f->first_kinds)
            {
                const litryn_publishing_frame *framed = &model.frames[frame];
                f->first_kinds[region] = framed->first_baseline;
                f->first_lengths[region] = 0;
                if (framed->first_baseline == LITRYN_PUBLISHING_BASELINE_LENGTH &&
                    framed->first_baseline_length.absolute.numerator)
                {
                    FRAME_TRY(litryn_layout_from_length(framed->first_baseline_length,
                                                        &f->first_lengths[region]));
                }
            }
            ((litryn_paragraph_region *)f->flow.regions)[region++] = (litryn_paragraph_region){
                .measure = box.right - box.left, .extent = box.bottom - box.top};
            narrowest =
                region == 1 || box.right - box.left < narrowest ? box.right - box.left : narrowest;
        }
    }
    for (size_t i = 0; i < f->paragraphs; ++i)
    {
        const litryn_typesetting_paragraph *p = &shaped.paragraphs[i];
        const litryn_line_geometry_strut_request request = {.linebreak = breaks,
                                                            .paragraph = i,
                                                            .logical_start = p->logical_start,
                                                            .logical_length = p->logical_length,
                                                            .base_level = p->base_level};
        FRAME_TRY(q->strut(q->strut_user, &request, &f->struts[i]));
        FRAME_TRY(empty_floor(f, q, &items, i));
        FRAME_TRY(marker_floor(f, q, &shaped, breaks, i));
        if (f->first_metrics)
        {
            FRAME_TRY(first_metrics(f, q, &shaped, i));
        }
        if (f->flow.paragraph_identity)
        {
            litryn_u64 *identity =
                (litryn_u64 *)f->flow.paragraph_identity + f->flow.identity_words * i;
            for (size_t w = 3; w < f->flow.identity_words; ++w)
            {
                identity[w] = 0; /* Words a paragraph has no use for. */
            }
            identity[0] = (litryn_u64)f->struts[i].above_baseline;
            identity[1] = (litryn_u64)f->struts[i].below_baseline;
            identity[2] = (litryn_u64)(input->indent_count ? input->indents[i] : 0);
            if (f->flow.identity_words > 3)
            {
                /* Zero without insets: words 5 and 6 are a cap's. */
                identity[3] = input->insets ? (litryn_u64)input->insets[2 * i] : 0;
                identity[4] = input->insets ? (litryn_u64)input->insets[2 * i + 1] : 0;
            }
            if (f->flow.identity_words > 5)
            {
                identity[5] = identity[6] = 0; /* A cap's, below. */
            }
            if (f->flow.identity_words > 7 && input->line_indents)
            {
                identity[7] = (litryn_u64)input->line_indents[2 * i];
                identity[8] = (litryn_u64)input->line_indents[2 * i + 1];
            }
            if (f->flow.identity_words > 14 && f->flow.grid_align && f->flow.grid_align[i])
            {
                /* On the baseline grid: its increment and start (words 14 to 16). */
                identity[14] = 1;
                identity[15] = (litryn_u64)f->flow.grid_increment;
                identity[16] = (litryn_u64)f->flow.grid_start;
            }
            if (f->flow.identity_words > 17)
            {
                /* A quarter-turned cell's measure (word 17). */
                identity[17] = (litryn_u64)f->flow.cell_measures[i];
            }
        }
        if (f->caps)
        {
            /* Its cap: its lines, and its width as composition measures it, a fragment per
             * run; it drops by its strut's height a line. */
            unsigned char lines = 0;
            litryn_layout_unit width = 0;
            size_t end = 0;
            for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
            {
                const litryn_typesetting_run *run = &shaped.runs[k];
                if (!run->drop_cap)
                {
                    continue;
                }
                int64_t design = 0;
                for (size_t g = run->first_glyph; g < run->first_glyph + run->glyph_count; ++g)
                {
                    design += litryn_typesetting_glyph_at(&shaped, g)
                                  .x_advance; /* 32-bit advances: no overflow. */
                }
                litryn_layout_unit size;
                litryn_layout_unit advance;
                FRAME_TRY(litryn_layout_from_length(run->key.size, &size));
                FRAME_TRY(litryn_layout_scale_advance(design, size, run->units_per_em, &advance));
                if (advance > INT64_MAX - width)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                width += advance;
                lines = run->drop_cap;
                end = run->logical_start + run->logical_length;
            }
            /* A line of its text: its strut, or its text's font where that reaches further, as
             * line geometry measures it. */
            litryn_layout_unit above = f->struts[i].above_baseline;
            litryn_layout_unit below = f->struts[i].below_baseline;
            for (size_t k = p->first_run; k < p->first_run + p->run_count; ++k)
            {
                const litryn_typesetting_run *run = &shaped.runs[k];
                if (!run->drop_cap || !run->cap_text_units_per_em)
                {
                    continue;
                }
                litryn_line_geometry_font_metrics m = {0};
                FRAME_TRY(q->metrics(q->metrics_user,
                                     &(litryn_line_geometry_font_metrics_request){
                                         .linebreak = breaks,
                                         .key = {.size = run->cap_text_size},
                                         .face = run->cap_text_face,
                                         .script = run->script,
                                         .shaping_direction = run->direction,
                                         .units_per_em = run->cap_text_units_per_em},
                                     &m));
                litryn_layout_unit size;
                litryn_layout_unit ascent;
                litryn_layout_unit descent;
                FRAME_TRY(litryn_layout_from_length(run->cap_text_size, &size));
                FRAME_TRY(litryn_layout_scale_design(m.ascent, size, run->cap_text_units_per_em,
                                                     &ascent));
                FRAME_TRY(litryn_layout_scale_design(m.descent, size, run->cap_text_units_per_em,
                                                     &descent));
                above = ascent > above ? ascent : above;
                below = descent > below ? descent : below;
                break;
            }
            const litryn_layout_unit pitch = above <= INT64_MAX - below ? above + below : 0;
            /* A cap with no width narrows nothing and sets nothing apart. */
            if (width <= 0 || pitch <= 0)
            {
                lines = 0;
            }
            ((unsigned char *)f->flow.cap_lines)[i] = lines;
            ((litryn_layout_unit *)f->flow.cap_widths)[i] = lines ? width : 0;
            ((litryn_layout_unit *)f->flow.cap_pitches)[i] = lines ? pitch : 0;
            ((size_t *)f->flow.cap_ends)[i] = end;
            if (f->flow.paragraph_identity)
            {
                litryn_u64 *identity =
                    (litryn_u64 *)f->flow.paragraph_identity + f->flow.identity_words * i;
                identity[5] = lines;
                identity[6] = (litryn_u64)(lines ? width : 0);
            }
        }
        litryn_block_layout_spacing spacing =
            input->spacing_count ? input->spacing[i] : (litryn_block_layout_spacing){0};
        if (spacing.before < 0 || spacing.after < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ((litryn_paragraph_block_space *)f->flow.spacing)[i] =
            (litryn_paragraph_block_space){.before = spacing.before, .after = spacing.after};
    }
    /* Text wrap (LANGUAGE §5): the blocks each wrap on a column's page makes there, read from
     * the graph as pagination reads them (litryn_publishing_wraps). */
    size_t wrapped = 0;
    size_t most = 0;
    for (int pass = 0; pass < 2 && !input->wraps_ignored; ++pass)
    {
        size_t column_at = 0;
        size_t at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                /* Counted first, then read whole: however many wraps reach the column. */
                size_t count = 0;
                const litryn_publishing_wrap_block *blocks = f->wrap_read;
                FRAME_TRY(litryn_publishing_wraps(input->publishing, holder, i,
                                                  pass ? f->wrap_read : NULL,
                                                  pass ? f->wrap_read_count : 0, &count));
                if (pass && count > f->wrap_read_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                most = count > most ? count : most;
                for (size_t k = 0; pass && k < count; ++k, ++at)
                {
                    f->wraps[at] = (litryn_paragraph_wrap){.region = column_at,
                                                           .top = blocks[k].top,
                                                           .bottom = blocks[k].bottom,
                                                           .left = blocks[k].left,
                                                           .right = blocks[k].right,
                                                           .column = blocks[k].column};
                }
                wrapped += pass ? 0 : count;
            }
        }
        if (!pass && wrapped)
        {
            FRAME_TRY(frame_allocate(f, wrapped, sizeof(*f->wraps), _Alignof(litryn_paragraph_wrap),
                                     (void **)&f->wraps));
            f->flow.wraps = f->wraps;
            f->flow.wrap_count = wrapped;
            if (most > SIZE_MAX / sizeof(*f->wrap_read))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            FRAME_TRY(litryn_allocate(f->allocator, most * sizeof(*f->wrap_read),
                                      _Alignof(litryn_publishing_wrap_block),
                                      (void **)&f->wrap_read));
            f->wrap_read_count = most;
        }
        if (!wrapped)
        {
            break;
        }
    }
    /* Shaped frames (LANGUAGE §5): each column of one asks its outline's room, read from the
     * graph as pagination reads it (litryn_publishing_frame_outline, litryn_publishing_room). */
    bool outlined = false;
    {
        size_t column_at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            if (!model.frames[holder].shaped)
            {
                column_at += model.frames[holder].columns;
                continue;
            }
            outlined = true;
            FRAME_TRY(rooms_open(f));
            if (model.frames[holder].along)
            {
                /* A path frame: one region of one line at its reach,
                 * searched as a shaped one; its identity holds that it is one. */
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, 0, &box));
                if (column_at >= f->flow.region_count || model.frames[holder].columns != 1)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                f->rooms[column_at] = (struct room_region){
                    .left = box.left, .top = box.top, .right = box.right, .along = true};
                f->along[column_at] = true;
                f->shaped[column_at] = (UINT64_C(0x616c6f6e67) * UINT64_C(1099511628211)) ^
                                       (litryn_u64)(box.right - box.left);
                ++column_at;
                continue;
            }
            const size_t first = f->outline_rings.length;
            litryn_layout_unit inset = 0;
            FRAME_TRY(litryn_publishing_frame_outline(input->publishing, holder, &f->outline_rings,
                                                      &inset));
            const size_t count = f->outline_rings.length - first;
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
                if (column_at >= f->flow.region_count || !count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                f->rooms[column_at] = (struct room_region){.first = first,
                                                           .count = count,
                                                           .inset = inset,
                                                           .left = box.left,
                                                           .top = box.top,
                                                           .right = box.right};
                /* Its identity: the rings in the column's coordinates and the inset (FNV-1a). */
                litryn_u64 h = UINT64_C(14695981039346656037);
                const litryn_path_segment *s =
                    (const litryn_path_segment *)f->outline_rings.data + first;
                for (size_t k = 0; k <= count; ++k)
                {
                    const litryn_u64 words[3] = {k < count ? (litryn_u64)s[k].verb
                                                           : (litryn_u64)inset,
                                                 k < count ? (litryn_u64)(s[k].x[0] - box.left) : 0,
                                                 k < count ? (litryn_u64)(s[k].y[0] - box.top) : 0};
                    for (size_t w = 0; w < 3; ++w)
                    {
                        h = (h ^ words[w]) * UINT64_C(1099511628211);
                    }
                }
                f->shaped[column_at] = h ? h : 1;
            }
        }
    }
    /* Outline wraps: a column one reaches asks its room too, the column
     * or its shape's stretches less each outline across a line's band, read from the graph as
     * pagination reads it; its identity folds in each outline's rings in the column's
     * coordinates, its gap and its side. Columns no outline reaches keep their route. */
    if (!input->wraps_ignored)
    {
        size_t column_at = 0;
        for (size_t holder = model.stories[input->story].first_frame;
             holder != SIZE_MAX && holder < model.frame_count; holder = model.frames[holder].next)
        {
            for (size_t i = 0; i < model.frames[holder].columns; ++i, ++column_at)
            {
                if (!f->wrap_outlines.element_size)
                {
                    FRAME_TRY(litryn_vector_init(&f->wrap_outlines, f->allocator,
                                                 sizeof(litryn_publishing_wrap_outline),
                                                 _Alignof(litryn_publishing_wrap_outline)));
                }
                if (!f->outline_rings.element_size)
                {
                    FRAME_TRY(litryn_vector_init(&f->outline_rings, f->allocator,
                                                 sizeof(litryn_path_segment),
                                                 _Alignof(litryn_path_segment)));
                }
                const size_t first = f->wrap_outlines.length;
                FRAME_TRY(litryn_publishing_wrap_outlines(input->publishing, holder, i,
                                                          &f->outline_rings, &f->wrap_outlines));
                const size_t count = f->wrap_outlines.length - first;
                if (!count)
                {
                    continue;
                }
                if (column_at >= f->flow.region_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                outlined = true;
                FRAME_TRY(rooms_open(f));
                litryn_publishing_column_box box;
                FRAME_TRY(litryn_publishing_column_materialize(input->publishing, holder, i, &box));
                struct room_region *room = &f->rooms[column_at];
                room->left = box.left;
                room->top = box.top;
                room->right = box.right;
                room->wrap_first = first;
                room->wrap_count = count;
                litryn_u64 h =
                    f->shaped[column_at] ? f->shaped[column_at] : UINT64_C(14695981039346656037);
                const litryn_publishing_wrap_outline *o =
                    (const litryn_publishing_wrap_outline *)f->wrap_outlines.data + first;
                const litryn_path_segment *s = (const litryn_path_segment *)f->outline_rings.data;
                for (size_t k = 0; k < count; ++k)
                {
                    const litryn_u64 head[6] = {o[k].keep,
                                                (litryn_u64)o[k].gap[0],
                                                (litryn_u64)o[k].gap[1],
                                                (litryn_u64)o[k].gap[2],
                                                (litryn_u64)o[k].gap[3],
                                                o[k].count};
                    for (size_t w = 0; w < 6; ++w)
                    {
                        h = (h ^ head[w]) * UINT64_C(1099511628211);
                    }
                    for (size_t j = o[k].first; j < o[k].first + o[k].count; ++j)
                    {
                        const litryn_u64 words[3] = {(litryn_u64)s[j].verb,
                                                     (litryn_u64)(s[j].x[0] - box.left),
                                                     (litryn_u64)(s[j].y[0] - box.top)};
                        for (size_t w = 0; w < 3; ++w)
                        {
                            h = (h ^ words[w]) * UINT64_C(1099511628211);
                        }
                    }
                }
                f->shaped[column_at] = h ? h : 1;
            }
        }
    }
    if (f->first_kinds)
    {
        f->flow.first_kinds = f->first_kinds;
        f->flow.first_lengths = f->first_lengths;
        f->flow.first_metrics = f->first_metrics;
        f->flow.first_count = f->paragraphs;
    }
    if (input->first_floors && f->flow.region_count)
    {
        f->flow.first_floors = input->first_floors;
        f->flow.floor_count = f->paragraphs;
    }
    if (f->flow.region_count)
    {
        /* Footnotes are set at the thread's narrowest column's measure in every column. */
        FRAME_TRY(frame_notes(f, &shaped, narrowest));
        if (f->refusal)
        {
            return LITRYN_OK;
        }
        /* A note area stands at its column's foot, which a shaped or path frame's outline does
         * not keep: footnotes there are refused at the first mark (beside a wrap, outline wraps
         * included, they are set; their areas take no wrap). */
        for (size_t i = 0; f->flow.note_count && f->rooms && i < f->flow.region_count; ++i)
        {
            if (f->rooms[i].count || f->rooms[i].along)
            {
                f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
                f->split_paragraph = f->first_mark;
                return LITRYN_OK;
            }
        }
    }
    if ((wrapped || outlined) && f->first_kinds)
    {
        /* A first baseline in a thread a wrap reaches or holding a shaped frame: their searches
         * take a line's height wherever it stands. */
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE;
        f->split_paragraph = 0;
        return LITRYN_OK;
    }
    if (wrapped || outlined)
    {
        /* Beside a wrap or in a shaped frame, plain paragraphs and footnotes only: the first one
         * with what it does not take yet is refused at its start. */
        size_t refused = SIZE_MAX;
        litryn_text_layout_refusal cause = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW;
        for (size_t i = 0; i < f->paragraphs && refused == SIZE_MAX; ++i)
        {
            /* A note's body is set in its areas, which take no wrap: its label hangs. A margin
             * note's line, or an object's with a wrap, hangs with nothing set in it. */
            const bool body =
                (f->flow.note_count && f->flow.note_bodies[i]) || hanging_object(&shaped, i);
            const bool first_line =
                shaped.paragraphs[i].first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE;
            if ((input->cells && input->cells[i]) ||
                (input->indent_count && input->hanging_ends[i] && !body) ||
                (input->split_count && input->split_lanes[i]) ||
                (input->span_count && input->span_columns[i]) ||
                (input->grid_count && input->grid_align[i] && gridded) || first_line ||
                (f->flow.cap_count && f->flow.cap_lines[i]))
            {
                /* A list's marker is generated: its item's text locates it. */
                refused = input->indent_count && input->hanging_ends[i] && i + 1 < f->paragraphs
                              ? i + 1
                              : i;
                /* Beside a wrap only, each its own; a table, lanes, a span or the grid
                 * first, and anything in a shaped frame, stay 3122. */
                if (!outlined && !(input->cells && input->cells[i]) &&
                    !(input->split_count && input->split_lanes[i]) &&
                    !(input->span_count && input->span_columns[i]) &&
                    !(input->grid_count && input->grid_align[i] && gridded))
                {
                    cause = input->indent_count && input->hanging_ends[i] && !body
                                ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_LIST
                            : first_line ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FIRST_LINE
                                         : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
                }
            }
        }
        if (refused == SIZE_MAX && (balanced || f->caps))
        {
            refused = 0;
            cause = outlined   ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_FLOW
                    : balanced ? LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_BALANCE
                               : LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_CAP;
        }
        if (refused != SIZE_MAX)
        {
            f->refusal = cause;
            f->split_paragraph = refused;
            return LITRYN_OK;
        }
    }
    if (split)
    {
        /* A footnote's split paragraph sets its lanes in its area, whose measure is the
         * narrowest column's as theirs is (litryn_paragraph_flow.note_measure). */
        FRAME_TRY(frame_lanes(f, &model, &shaped, narrowest));
    }
    if (spanning && !f->refusal)
    {
        FRAME_TRY(frame_spans(f, &model, &shaped));
        /* A footnote's text never spans: it is set in its areas. */
        for (size_t i = 0; !f->refusal && f->flow.note_count && i < f->paragraphs; ++i)
        {
            if (f->flow.note_bodies[i] && i < f->flow.span_count && f->flow.span_columns[i] > 1)
            {
                f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
                f->split_paragraph = i;
                f->stand_end = i + 1;
            }
        }
    }
    /* An object at its column's top or bottom (LANGUAGE §5) is placed in plain columns: not
     * yet beside footnotes, a table's header or footer rows (repeated at a column's top and
     * foot), split or spanning paragraphs, the baseline grid or columns that balance. */
    if (anchored != SIZE_MAX && !f->refusal &&
        (f->flow.note_count || input->row_roles || split || spanning || gridded || balanced))
    {
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_ANCHOR_FLOW;
        f->split_paragraph = anchored;
    }
    /* An object at a column's edge moves a column's first lines: not with a first baseline. */
    if (anchored != SIZE_MAX && !f->refusal && f->first_kinds)
    {
        f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE;
        f->split_paragraph = anchored;
    }
    /* A quarter-turned cell (cell_measures) is set apart from its row's depth: not yet with a
     * footnote's mark, whose line places its note, spanning a frame's columns, or in text with an
     * object at a column's top or bottom, whose move takes a column's lines in order. A cell turned
     * at all holds no list: its hanging marker, which shares its item's first line's place, is not
     * placed in turned text (located at its item: the marker is generated). */
    for (size_t i = 0; input->cell_turns && !f->refusal && i < f->paragraphs; ++i)
    {
        const bool marker = input->cell_turns[i] && input->indent_count && input->hanging_ends[i];
        if (!marker && !(f->flow.cell_measures && f->flow.cell_measures[i]))
        {
            continue;
        }
        bool marked = (spanning && f->flow.span_columns && f->flow.span_columns[i] > 1) ||
                      anchored != SIZE_MAX;
        const size_t start = shaped.paragraphs[i].logical_start;
        const size_t end = start + shaped.paragraphs[i].logical_length;
        for (size_t k = 0; !marked && k < f->flow.note_count; ++k)
        {
            marked = f->flow.note_marks[k] >= start && f->flow.note_marks[k] < end;
        }
        if (marked || marker)
        {
            f->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_CELL_TURN;
            f->split_paragraph = marker && i + 1 < f->paragraphs ? i + 1 : i;
        }
    }
    return LITRYN_OK;
}

#undef FRAME_TRY

/* Quarter-turned cells' measures (`rotation: 90deg | 270deg`, LANGUAGE §8): each such cell's
 * is the widest of its lines set unbroken, over all its paragraphs
 * (litryn_paragraph_optimizer_unbroken_widths, with the composition's own request), which every
 * paragraph of the cell is set at and whose identity word 17 it is: from the cell's own text, never
 * from its row's other cells or where composition reaches it. */
static litryn_result learn_turned(frame_composition *f, const litryn_paragraph_optimizer_request *q,
                                  const litryn_paragraph_interactive_options *options)
{
    if (!f->measures)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_request probe = *q;
    probe.reuse = NULL;
    probe.reuse_verify = false;
    probe.shaped = NULL;
    probe.observe_work = NULL;
    litryn_result s =
        litryn_paragraph_optimizer_unbroken_widths(f->allocator, &probe, options, f->measures);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const unsigned char *cells = f->flow.cells;
    for (size_t i = 0; i < f->paragraphs;)
    {
        if (!f->measures[i])
        {
            ++i;
            continue;
        }
        /* One cell's paragraphs, all turned alike, from its first to the one closing it. */
        size_t end = i;
        litryn_layout_unit widest = f->measures[i];
        while (!(cells[end] & LITRYN_FLOW_CELL_CLOSES))
        {
            if (++end >= f->paragraphs || !f->measures[end])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            widest = f->measures[end] > widest ? f->measures[end] : widest;
        }
        for (; i <= end; ++i)
        {
            f->measures[i] = widest;
            if (f->flow.identity_words > 17)
            {
                ((litryn_u64 *)f->flow.paragraph_identity)[f->flow.identity_words * i + 17] =
                    (litryn_u64)widest;
            }
        }
    }
    return LITRYN_OK;
}
#endif

#ifdef LITRYN_TEXT_OPTIMIZER
_Static_assert((int)LITRYN_FLOW_CELL_OPENS == (int)LITRYN_PUBLISHING_CELL_OPENS &&
                   (int)LITRYN_FLOW_ROW_OPENS == (int)LITRYN_PUBLISHING_ROW_OPENS &&
                   (int)LITRYN_FLOW_CELL_CLOSES == (int)LITRYN_PUBLISHING_CELL_CLOSES &&
                   (int)LITRYN_FLOW_ROW_CLOSES == (int)LITRYN_PUBLISHING_ROW_CLOSES &&
                   (int)LITRYN_FLOW_TABLE_OPENS == (int)LITRYN_PUBLISHING_TABLE_OPENS &&
                   (int)LITRYN_FLOW_TABLE_CLOSES == (int)LITRYN_PUBLISHING_TABLE_CLOSES &&
                   (int)LITRYN_FLOW_CELL_ALIGN_SHIFT == (int)LITRYN_PUBLISHING_CELL_ALIGN_SHIFT &&
                   (int)LITRYN_FLOW_CELL_TOP == (int)LITRYN_PUBLISHING_CELL_TOP &&
                   (int)LITRYN_FLOW_ROW_BODY == (int)LITRYN_PUBLISHING_ROW_BODY &&
                   (int)LITRYN_FLOW_ROW_HEADER == (int)LITRYN_PUBLISHING_ROW_HEADER &&
                   (int)LITRYN_FLOW_ROW_FOOTER == (int)LITRYN_PUBLISHING_ROW_FOOTER,
               "table cell bits and row parts agree between composition and placement");
#endif

/* Struck itemized pieces, merged into sorted disjoint intervals for capture.
 * Paint resolves decoration here; capture never reads typography. Two passes
 * apply one merge rule: count, then fill the exact array. */
enum
{
    STRIKE_KINDS = 3
};

/* Whether a scan for decoration bits `decorations` (or, with `color`, for any color or overprint)
 * can pass chunk c over: none of its suppliers' contexts has any, so each of its mappings with
 * bytes closes an open interval and none opens one (*closes: it has such a mapping). False, to scan
 * it, when a supplier's context is missing: the scan decides whether that refuses. */
/* What the contexts of a typography result draw at all: their decorations' bits, and whether
 * any is coloured (or overprints) or stroked; everything for a context it cannot read. */
typedef struct context_draws
{
    litryn_u32 decorations;
    bool colored, stroked;
} context_draws;

static context_draws context_drawing(const litryn_typography_result *t)
{
    context_draws d = {0};
    const size_t count = litryn_typography_context_count(t);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typography_context *context = litryn_typography_context_at(t, i);
        if (!context)
        {
            return (context_draws){UINT32_MAX, true, true};
        }
        d.decorations |= context->values->decoration;
        d.colored |= context->values->color || context->values->overprint;
        d.stroked |= context->values->stroked;
    }
    return d;
}

static bool passed_over(const litryn_text_itemization_view *v, size_t c, litryn_u32 decorations,
                        bool color, bool *closes)
{
    const litryn_text_chunk_place *place = &v->chunks[c];
    const litryn_text_chunk *k = place->chunk;
    for (size_t j = 0; j < k->supplier_count; ++j)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(v->typography, v->suppliers[place->supplier + j].context);
        if (!context || (context->values->decoration & decorations) ||
            (color && (context->values->color || context->values->overprint)))
        {
            return false;
        }
    }
    *closes = false;
    for (size_t j = 0; j < k->mapping_count && !*closes; ++j)
    {
        *closes = litryn_text_chunk_mapping(k, j).logical_length != 0;
    }
    return true;
}

static litryn_result strike_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                      const litryn_u32 decorations[STRIKE_KINDS],
                                      litryn_text_display_strike *out[STRIKE_KINDS],
                                      size_t out_count[STRIKE_KINDS])
{
    /* Every kind in one scan of the mappings, which looks each context up once. */
    litryn_text_display_strike *spans[STRIKE_KINDS] = {0};
    size_t count[STRIKE_KINDS] = {0};
    for (int pass = 0; pass < 2; ++pass)
    {
        bool open[STRIKE_KINDS] = {0};
        size_t end[STRIKE_KINDS] = {0};
        for (size_t k = 0; k < STRIKE_KINDS; ++k)
        {
            count[k] = 0;
        }
        size_t item_at = 0;
        size_t mapping_at = 0;
        const litryn_u32 wanted = decorations[0] | decorations[1] | decorations[2];
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const size_t chunk_end = v->chunks[c].item + v->chunks[c].chunk->item_count;
            bool closes = false;
            if (passed_over(v, c, wanted, false, &closes))
            {
                for (size_t k = 0; k < STRIKE_KINDS && closes; ++k)
                {
                    open[k] = false;
                }
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                if (t->first_mapping > v->mapping_count ||
                    t->mapping_count > v->mapping_count - t->first_mapping)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_typography_context_at(v->typography, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    for (size_t k = 0; k < STRIKE_KINDS; ++k)
                    {
                        if (!(context->values->decoration & decorations[k]) ||
                            m->logical_start < end[k] ||
                            m->logical_start > SIZE_MAX - m->logical_length)
                        {
                            open[k] = false;
                            continue;
                        }
                        if (open[k] && m->logical_start == end[k])
                        {
                            if (spans[k])
                            {
                                spans[k][count[k] - 1].logical_length += m->logical_length;
                            }
                        }
                        else
                        {
                            if (spans[k])
                            {
                                spans[k][count[k]] = (litryn_text_display_strike){
                                    m->logical_start, m->logical_length};
                            }
                            ++count[k];
                        }
                        open[k] = true;
                        end[k] = m->logical_start + m->logical_length;
                    }
                }
            }
        }
        if (!count[0] && !count[1] && !count[2])
        {
            break;
        }
        if (pass == 0)
        {
            for (size_t k = 0; k < STRIKE_KINDS; ++k)
            {
                if (!count[k])
                {
                    continue;
                }
                const litryn_result s =
                    litryn_allocate(a, count[k] * sizeof(*spans[k]),
                                    _Alignof(litryn_text_display_strike), (void **)&spans[k]);
                if (s != LITRYN_OK)
                {
                    for (size_t x = 0; x < k; ++x)
                    {
                        if (spans[x])
                        {
                            litryn_deallocate(a, spans[x], count[x] * sizeof(*spans[x]),
                                              _Alignof(litryn_text_display_strike));
                        }
                    }
                    return s;
                }
            }
        }
    }
    for (size_t k = 0; k < STRIKE_KINDS; ++k)
    {
        out[k] = spans[k];
        out_count[k] = count[k];
    }
    return LITRYN_OK;
}

/* Colored logical bytes with one color each, in the same two passes. Mappings arrive in byte
 * order, so equal adjacent colors merge and unequal ones may touch. */
/* A drop cap's colour (LANGUAGE §4): its letters' bytes take its style's. */
typedef struct cap_color
{
    size_t start, end;
    litryn_u32 color;
    litryn_ink ink;
    litryn_u32 gradient; /* The colour's gradient (litryn_typography_values.gradient), or zero. */
    bool twin; /* A first line's text: each piece in its context's twin's colour instead. */
} cap_color;

/* The colour intervals as they are built: the last one's colour and end. */
typedef struct color_spans
{
    litryn_text_display_color *spans;
    size_t count, end;
    litryn_u32 open;
    litryn_ink open_ink;
    litryn_u32 open_gradient;
} color_spans;

static void color_piece(color_spans *s, size_t start, size_t length, litryn_u32 color,
                        litryn_ink ink, litryn_u32 gradient);

/* A piece in the colour text in `values` paints, its overprint folded in, and its gradient. */
static void printed_piece(color_spans *s, size_t start, size_t length,
                          const litryn_typography_values *values)
{
    litryn_u32 color;
    litryn_ink ink;
    litryn_typography_printed(values, &color, &ink);
    color_piece(s, start, length, color, ink, values->gradient);
}

static void color_piece(color_spans *s, size_t start, size_t length, litryn_u32 color,
                        litryn_ink ink, litryn_u32 gradient)
{
    if (!color || start < s->end)
    {
        s->open = 0;
        return;
    }
    if (s->open == color && litryn_ink_equal(&s->open_ink, &ink) && s->open_gradient == gradient &&
        start == s->end)
    {
        if (s->spans)
        {
            s->spans[s->count - 1].logical_length += length;
        }
    }
    else
    {
        if (s->spans)
        {
            s->spans[s->count] =
                (litryn_text_display_color){start, length, color, ink, .gradient = gradient};
        }
        ++s->count;
    }
    s->open = color;
    s->open_ink = ink;
    s->open_gradient = gradient;
    s->end = start + length;
}

static litryn_result color_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                     const cap_color *caps, size_t cap_count,
                                     litryn_text_display_color **out, size_t *out_count)
{
    color_spans s = {0};
    for (int pass = 0; pass < 2; ++pass)
    {
        s = (color_spans){.spans = s.spans};
        size_t item_at = 0;
        size_t mapping_at = 0;
        size_t cap = 0;
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const size_t chunk_end = v->chunks[c].item + v->chunks[c].chunk->item_count;
            bool closes = false;
            if (!cap_count && passed_over(v, c, 0, true, &closes))
            {
                s.open = closes ? 0 : s.open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_typography_context_at(v->typography, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    size_t at = m->logical_start;
                    const size_t end = m->logical_start + m->logical_length;
                    while (cap < cap_count && caps[cap].end <= at)
                    {
                        ++cap;
                    }
                    /* Before a cap, the cap, then after it: each piece its own colour. */
                    while (cap < cap_count && caps[cap].start < end)
                    {
                        if (at < caps[cap].start)
                        {
                            printed_piece(&s, at, caps[cap].start - at, context->values);
                            at = caps[cap].start;
                        }
                        const size_t stop = caps[cap].end < end ? caps[cap].end : end;
                        const litryn_typography_context *twin =
                            caps[cap].twin && context->first_line
                                ? litryn_typography_context_at(v->typography,
                                                               context->first_line - 1)
                                : context;
                        if (!twin)
                        {
                            return LITRYN_ERROR_INVALID_ARGUMENT;
                        }
                        if (caps[cap].twin)
                        {
                            printed_piece(&s, at, stop - at, twin->values);
                        }
                        else
                        {
                            color_piece(&s, at, stop - at, caps[cap].color, caps[cap].ink,
                                        caps[cap].gradient);
                        }
                        at = stop;
                        if (caps[cap].end > end)
                        {
                            break;
                        }
                        ++cap;
                    }
                    if (at < end)
                    {
                        printed_piece(&s, at, end - at, context->values);
                    }
                }
            }
        }
        if (!s.count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result r =
                litryn_allocate(a, s.count * sizeof(*s.spans), _Alignof(litryn_text_display_color),
                                (void **)&s.spans);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
    }
    *out = s.spans;
    *out_count = s.count;
    return LITRYN_OK;
}

/* Each drop cap with a style (LANGUAGE §4), in paragraph order: its letters' bytes and the
 * colour its style gives them; and around it each first line's styled text, whose pieces take
 * their contexts' twins' colours. NULL with neither. */
static litryn_result cap_colors(litryn_allocator a, const litryn_text_itemization_view *v,
                                const litryn_typesetting_result *shaped, cap_color **out,
                                size_t *count)
{
    litryn_typesetting_view text;
    litryn_result s = litryn_typesetting_get(shaped, &text);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *out = NULL;
    *count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        size_t n = 0;
        for (size_t p = 0; p < text.paragraph_count; ++p)
        {
            const litryn_typesetting_paragraph *tp = &text.paragraphs[p];
            const size_t cap_style =
                v->paragraphs[tp->input_paragraph].paragraph_defaults->drop_cap_context;
            size_t start = SIZE_MAX;
            size_t end = 0;
            for (size_t r = tp->first_run; cap_style && r < tp->first_run + tp->run_count; ++r)
            {
                if (text.runs[r].drop_cap)
                {
                    start = start < text.runs[r].logical_start ? start : text.runs[r].logical_start;
                    end = text.runs[r].logical_start + text.runs[r].logical_length;
                }
            }
            const size_t line_start = tp->logical_start;
            const size_t line_end = tp->first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE
                                        ? line_start
                                        : line_start + tp->first_line;
            if (start >= end)
            {
                start = end = line_end;
            }
            if (line_start < start && line_start < line_end)
            {
                if (*out)
                {
                    (*out)[n] = (cap_color){.start = line_start,
                                            .end = start < line_end ? start : line_end,
                                            .twin = true};
                }
                ++n;
            }
            if (start < end)
            {
                const litryn_typography_context *style =
                    litryn_typography_context_at(v->typography, cap_style - 1);
                if (!style)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (*out)
                {
                    (*out)[n] = (cap_color){
                        .start = start, .end = end, .gradient = style->values->gradient};
                    litryn_typography_printed(style->values, &(*out)[n].color, &(*out)[n].ink);
                }
                ++n;
            }
            if (end < line_end)
            {
                if (*out)
                {
                    (*out)[n] = (cap_color){.start = end > line_start ? end : line_start,
                                            .end = line_end,
                                            .twin = true};
                }
                ++n;
            }
        }
        if (!n || *out)
        {
            *count = n;
            break;
        }
        s = litryn_allocate(a, n * sizeof(cap_color), _Alignof(cap_color), (void **)out);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* Underlines drawn as lines other than the face's in the text's colour (LANGUAGE §5), in the
 * same two passes: equal adjacent lines merge, and unequal ones may touch. */
static bool same_quantity(litryn_quantity_length a, litryn_quantity_length b)
{
    return a.absolute.numerator == b.absolute.numerator &&
           a.absolute.denominator == b.absolute.denominator &&
           a.absolute.negative == b.absolute.negative && a.em.numerator == b.em.numerator &&
           a.em.denominator == b.em.denominator && a.em.negative == b.em.negative;
}

static bool same_line(const litryn_text_display_line *a, const litryn_typography_line *b)
{
    return a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) && a->set == b->set &&
           same_quantity(a->width, b->width) && same_quantity(a->offset, b->offset) &&
           a->dash_count == b->dash_count && a->dash == b->dash && a->gradient == b->gradient;
}

/* One kind of text line (`bit`: an underline, an overline or a strike) drawn as a line. */
static litryn_result line_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                    litryn_u32 bit, litryn_text_display_line **out,
                                    size_t *out_count)
{
    litryn_text_display_line *spans = NULL;
    size_t count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        size_t end = 0;
        bool open = false;
        litryn_text_display_line last = {0};
        size_t item_at = 0;
        size_t mapping_at = 0;
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const size_t chunk_end = v->chunks[c].item + v->chunks[c].chunk->item_count;
            bool closes = false;
            if (passed_over(v, c, bit, false, &closes))
            {
                open = closes ? false : open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_typography_context_at(v->typography, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    const litryn_typography_line *line =
                        bit == LITRYN_TYPOGRAPHY_UNDERLINE  ? &context->values->underline
                        : bit == LITRYN_TYPOGRAPHY_OVERLINE ? &context->values->overline
                                                            : &context->values->strike;
                    if (!(context->values->decoration & bit) || (!line->color && !line->set) ||
                        m->logical_start < end)
                    {
                        open = false;
                        continue;
                    }
                    if (open && same_line(&last, line) && m->logical_start == end)
                    {
                        if (spans)
                        {
                            spans[count - 1].logical_length += m->logical_length;
                        }
                    }
                    else
                    {
                        last = (litryn_text_display_line){.logical_start = m->logical_start,
                                                          .logical_length = m->logical_length,
                                                          .color = line->color,
                                                          .ink = line->ink,
                                                          .set = line->set,
                                                          .width = line->width,
                                                          .offset = line->offset,
                                                          .dash_count = line->dash_count,
                                                          .dash = line->dash,
                                                          .gradient = line->gradient};
                        if (spans)
                        {
                            spans[count] = last;
                        }
                        ++count;
                    }
                    open = true;
                    end = m->logical_start + m->logical_length;
                }
            }
        }
        if (!count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result s = litryn_allocate(
                a, count * sizeof(*spans), _Alignof(litryn_text_display_line), (void **)&spans);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    *out = spans;
    *out_count = count;
    return LITRYN_OK;
}

/* Whether a scan for text-strokes can pass chunk c over, as passed_over does for decorations. */
static bool stroke_passed_over(const litryn_text_itemization_view *v, size_t c, bool *closes)
{
    const litryn_text_chunk_place *place = &v->chunks[c];
    const litryn_text_chunk *k = place->chunk;
    for (size_t j = 0; j < k->supplier_count; ++j)
    {
        const litryn_typography_context *context =
            litryn_typography_context_at(v->typography, v->suppliers[place->supplier + j].context);
        if (!context || context->values->stroked)
        {
            return false;
        }
    }
    *closes = false;
    for (size_t j = 0; j < k->mapping_count && !*closes; ++j)
    {
        *closes = litryn_text_chunk_mapping(k, j).logical_length != 0;
    }
    return true;
}

/* Text-strokes (LANGUAGE §5, §6) as line spans, in the same two passes as line_intervals: each
 * span's paint is the colour it strokes in, the text's where the stroke has none, and its ink says
 * how it prints (litryn_typography_stroke_printed); `set` & 1 its width (else 1pt), `join` its
 * join where `set` & 8. Equal adjacent strokes merge. */
static litryn_result stroke_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                      litryn_text_display_line **out, size_t *out_count)
{
    litryn_text_display_line *spans = NULL;
    size_t count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        size_t end = 0;
        bool open = false;
        litryn_text_display_line last = {0};
        size_t item_at = 0;
        size_t mapping_at = 0;
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const size_t chunk_end = v->chunks[c].item + v->chunks[c].chunk->item_count;
            bool closes = false;
            if (stroke_passed_over(v, c, &closes))
            {
                open = closes ? false : open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_typography_context_at(v->typography, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    litryn_typography_line line = context->values->text_stroke;
                    if (!litryn_typography_stroke_printed(context->values, &line.color,
                                                          &line.ink) ||
                        m->logical_start < end)
                    {
                        open = false;
                        continue;
                    }
                    line.set &= LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_JOIN;
                    line.dash_count = 0;
                    if (open && same_line(&last, &line) && last.join == line.join &&
                        m->logical_start == end)
                    {
                        if (spans)
                        {
                            spans[count - 1].logical_length += m->logical_length;
                        }
                    }
                    else
                    {
                        last = (litryn_text_display_line){.logical_start = m->logical_start,
                                                          .logical_length = m->logical_length,
                                                          .color = line.color,
                                                          .ink = line.ink,
                                                          .set = line.set,
                                                          .width = line.width,
                                                          .join = line.join};
                        if (spans)
                        {
                            spans[count] = last;
                        }
                        ++count;
                    }
                    open = true;
                    end = m->logical_start + m->logical_length;
                }
            }
        }
        if (!count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result s = litryn_allocate(
                a, count * sizeof(*spans), _Alignof(litryn_text_display_line), (void **)&spans);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    *out = spans;
    *out_count = count;
    return LITRYN_OK;
}

/* Exactly `value` layout units (2^-32 inch), a nonnegative length, reduced. */
static litryn_quantity_length layout_length(litryn_layout_unit value)
{
    litryn_u64 numerator = (litryn_u64)value;
    litryn_u64 denominator = (litryn_u64)LITRYN_LAYOUT_ONE_INCH;
    while (numerator && !(numerator & 1u) && denominator > 1)
    {
        numerator >>= 1;
        denominator >>= 1;
    }
    return (litryn_quantity_length){.absolute = {numerator, numerator ? denominator : 1, false},
                                    .em = {0, 1, false}};
}

/* A paragraph's strut as exact lengths, which with its fonts sizes its drop cap (LANGUAGE
 * §4). */
static litryn_result exact_strut(void *user, size_t paragraph, litryn_typesetting_strut *out)
{
    const litryn_text_layout_request *q = user;
    litryn_text_itemization_view items;
    litryn_result s = litryn_text_itemization_get(q->items, &items);
    if (s != LITRYN_OK || paragraph >= items.paragraph_count)
    {
        return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_geometry_strut strut;
    s = q->strut(q->strut_user,
                 &(litryn_line_geometry_strut_request){
                     .paragraph = paragraph,
                     .logical_start = items.paragraphs[paragraph].logical_start,
                     .logical_length = items.paragraphs[paragraph].logical_length},
                 &strut);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (strut.above_baseline < 0 || strut.below_baseline < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_strut){layout_length(strut.above_baseline),
                                      layout_length(strut.below_baseline)};
    return LITRYN_OK;
}

/* Each shaped face's own U+0020 advance, in ascending face order, for letter spacing. */
static litryn_result face_spaces(litryn_allocator a, const litryn_text_layout_request *q,
                                 const litryn_typesetting_view *shaped,
                                 litryn_prose_face_space **out, size_t *count, size_t *capacity)
{
    size_t distinct = 0;
    for (size_t i = 0; i < shaped->run_count; ++i)
    {
        distinct += shaped->runs[i].face.value != 0;
    }
    *out = NULL;
    *count = *capacity = 0;
    if (!distinct)
    {
        return LITRYN_OK;
    }
    litryn_prose_face_space *faces = NULL;
    if (distinct > SIZE_MAX / sizeof(*faces))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result s = litryn_allocate(a, distinct * sizeof(*faces),
                                      _Alignof(litryn_prose_face_space), (void **)&faces);
    if (s != LITRYN_OK)
    {
        return s;
    }
    size_t n = 0;
    for (size_t i = 0; i < shaped->run_count; ++i)
    {
        const litryn_typesetting_face face = shaped->runs[i].face;
        size_t at = 0;
        while (at < n && faces[at].face.value < face.value)
        {
            ++at;
        }
        if (!face.value || (at < n && faces[at].face.value == face.value))
        {
            continue;
        }
        litryn_typesetting_face_metrics m = {0};
        s = q->face_metrics(q->face_metrics_user, face, &m);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(a, faces, distinct * sizeof(*faces),
                              _Alignof(litryn_prose_face_space));
            return s;
        }
        memmove(faces + at + 1, faces + at, (n - at) * sizeof(*faces));
        faces[at] = (litryn_prose_face_space){face, m.units_per_em, m.space_advance};
        ++n;
    }
    *out = faces;
    *count = n;
    *capacity = distinct;
    return LITRYN_OK;
}

/* Each shaped face with its own optical margin data (OpenType `lfbd` and `rtbd`), in ascending face
 * order, for protrusion; faces without any are left out, and with none nothing is allocated. */
static litryn_result face_margins(litryn_allocator a, const litryn_text_layout_request *q,
                                  const litryn_typesetting_view *shaped,
                                  litryn_prose_face_margins **out, size_t *count, size_t *capacity)
{
    *out = NULL;
    *count = *capacity = 0;
    /* Runs of one face stand together: asking at each change of face finds whether any has some. */
    bool any = false;
    size_t distinct = 0;
    litryn_u64 last = 0;
    for (size_t i = 0; i < shaped->run_count; ++i)
    {
        const litryn_typesetting_face face = shaped->runs[i].face;
        distinct += face.value != 0;
        if (!face.value || face.value == last)
        {
            continue;
        }
        last = face.value;
        const litryn_typesetting_margin_glyph *glyphs = NULL;
        size_t glyph_count = 0;
        const litryn_result s = q->face_margins(q->face_margins_user, face, &glyphs, &glyph_count);
        if (s != LITRYN_OK)
        {
            return s;
        }
        any |= glyph_count != 0;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    litryn_prose_face_margins *faces = NULL;
    if (distinct > SIZE_MAX / sizeof(*faces))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result made = litryn_allocate(
        a, distinct * sizeof(*faces), _Alignof(litryn_prose_face_margins), (void **)&faces);
    if (made != LITRYN_OK)
    {
        return made;
    }
    size_t n = 0;
    for (size_t i = 0; i < shaped->run_count; ++i)
    {
        const litryn_typesetting_face face = shaped->runs[i].face;
        size_t at = 0;
        while (at < n && faces[at].face.value < face.value)
        {
            ++at;
        }
        if (!face.value || (at < n && faces[at].face.value == face.value))
        {
            continue;
        }
        const litryn_typesetting_margin_glyph *glyphs = NULL;
        size_t glyph_count = 0;
        const litryn_result s = q->face_margins(q->face_margins_user, face, &glyphs, &glyph_count);
        if (s != LITRYN_OK)
        {
            litryn_deallocate(a, faces, distinct * sizeof(*faces),
                              _Alignof(litryn_prose_face_margins));
            return s;
        }
        memmove(faces + at + 1, faces + at, (n - at) * sizeof(*faces));
        faces[at] = (litryn_prose_face_margins){face, glyphs, glyph_count};
        ++n;
    }
    /* Only the faces with some, still in order. */
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (faces[i].count)
        {
            faces[kept++] = faces[i];
        }
    }
    *out = faces;
    *count = kept;
    *capacity = distinct;
    return LITRYN_OK;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* First-line styles (LANGUAGE §4): what chooses a first line's break besides its paragraph's
 * shaping, for shaping to sign (litryn_typesetting_request.first_line), and the breaks chosen. */
typedef struct first_line_env
{
    const litryn_text_layout_request *request;
    const composition_context *context;
    const litryn_u64 *identity; /* The composition's reuse identity. */
    size_t identity_words;
    litryn_layout_unit measure; /* Its frames' narrowest column. */
    bool soft;
    /* Per paragraph, its styled bytes, or LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN: NULL, all. */
    const size_t *styled;
} first_line_env;

static litryn_result story_span(const litryn_text_layout_frames *input, unsigned asked,
                                litryn_layout_unit *out);

static litryn_result first_line_words(void *user, size_t paragraph, litryn_u64 *words,
                                      size_t *count, size_t *styled)
{
    const first_line_env *e = user;
    const litryn_text_layout_frames *f = e->request->frames;
    const litryn_composition_spec *spec = paragraph_policy(e->context, paragraph);
    if (!f || !spec || e->identity_words > LITRYN_TYPESETTING_FIRST_LINE_WORDS - 34)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t n = 0;
    for (size_t i = 0; i < e->identity_words; ++i)
    {
        words[n++] = e->identity[i];
    }
    /* Its first measure: the frames' measure, its indent (with the end indent) and first indent;
     * and how it fits: its own composition, hyphenation and the story's soft hyphens. */
    words[n++] = (litryn_u64)e->measure;
    words[n++] = paragraph < f->indent_count ? (litryn_u64)f->indents[paragraph] : 0;
    words[n++] = f->line_indents && paragraph < f->indent_count
                     ? (litryn_u64)f->line_indents[2 * paragraph]
                     : 0;
    words[n++] = e->soft;
    /* Its lanes (`split`), whose width its first line takes: their count and gutter. */
    const litryn_publishing_paragraph *d =
        e->context->items.paragraphs[paragraph].paragraph_defaults;
    const bool split = (d->specified & (1u << LITRYN_PUBLISHING_SPLIT)) && d->split;
    const litryn_quantity_length gutter = d->split_gutter;
    const litryn_u64 lanes[] = {split ? d->split : 0,
                                split ? gutter.absolute.numerator : 0,
                                split ? gutter.absolute.denominator : 0,
                                split ? gutter.absolute.negative : 0,
                                split ? gutter.em.numerator : 0,
                                split ? gutter.em.denominator : 0,
                                split && (d->specified & (1u << LITRYN_PUBLISHING_SPLIT_GUTTER))};
    for (size_t i = 0; i < sizeof(lanes) / sizeof(*lanes); ++i)
    {
        words[n++] = lanes[i];
    }
    /* Its span (`span`), whose width its first line takes. */
    litryn_layout_unit span = 0;
    if (f->span_columns && f->span_columns[paragraph] > 1)
    {
        const litryn_result s = story_span(f, f->span_columns[paragraph], &span);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    words[n++] = (litryn_u64)span;
    /* Where it may end at an automatic hyphen (LANGUAGE §6): its word rules and its zone. The
     * document's exceptions are its shaping's own (litryn_typesetting_request). */
    words[n++] = (litryn_u64)d->hyphenate_min_word | (litryn_u64)d->hyphenate_before << 16 |
                 (litryn_u64)d->hyphenate_after << 32 |
                 (litryn_u64)d->hyphenate_capitals_whole << 48;
    litryn_layout_unit zone = 0;
    const litryn_result zoned = hyphenate_zone(e->context, paragraph, &zone);
    if (zoned != LITRYN_OK)
    {
        return zoned;
    }
    words[n++] = (litryn_u64)zone;
    const litryn_u64 policy[] = {spec->optimized,
                                 spec->justify,
                                 spec->placement,
                                 spec->hyphenation,
                                 spec->protrusion,
                                 (litryn_u64)(litryn_i64)spec->word_spacing[0],
                                 (litryn_u64)(litryn_i64)spec->word_spacing[1],
                                 (litryn_u64)(litryn_i64)spec->word_spacing[2],
                                 (litryn_u64)(litryn_i64)spec->glyph_scaling[0],
                                 (litryn_u64)(litryn_i64)spec->glyph_scaling[1],
                                 (litryn_u64)(litryn_i64)spec->glyph_scaling[2],
                                 (litryn_u64)(litryn_i64)spec->letter_spacing[0],
                                 (litryn_u64)(litryn_i64)spec->letter_spacing[1],
                                 (litryn_u64)(litryn_i64)spec->letter_spacing[2],
                                 spec->scoring[0],
                                 spec->scoring[1],
                                 spec->protrusion_amounts};
    for (size_t i = 0; i < sizeof(policy) / sizeof(*policy); ++i)
    {
        words[n++] = policy[i];
    }
    *count = n;
    *styled = e->styled ? e->styled[paragraph] : LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN;
    return LITRYN_OK;
}

#define FRAME_TRY(call) \
    do \
    { \
        litryn_result frame_status_ = (call); \
        if (frame_status_ != LITRYN_OK) \
            return frame_status_; \
    } while (0)

/* How wide a span of `asked` columns is in a story's frames: its narrowest, zero without one. */
static litryn_result story_span(const litryn_text_layout_frames *input, unsigned asked,
                                litryn_layout_unit *out)
{
    litryn_publishing_view model;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    *out = 0;
    if (input->story >= model.story_count || asked < 2)
    {
        return input->story < model.story_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t visits = 0;
    for (size_t frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        if (frame >= model.frame_count || ++visits > model.frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t columns = model.frames[frame].columns;
        const size_t n =
            asked == LITRYN_PUBLISHING_SPAN_ALL || asked > columns ? columns : (size_t)asked;
        if (n < 2)
        {
            continue;
        }
        litryn_publishing_column_box first;
        litryn_publishing_column_box last;
        FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, 0, &first));
        FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, n - 1, &last));
        const litryn_layout_unit width = last.right - first.left;
        *out = !*out || width < *out ? width : *out;
    }
    return LITRYN_OK;
}

/* The narrowest of a story's columns, which a first line's break is chosen at (zero without
 * one). */
static litryn_result story_measure(const litryn_text_layout_frames *input, litryn_layout_unit *out)
{
    litryn_publishing_view model;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    *out = 0;
    if (input->story >= model.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t visits = 0;
    for (size_t frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = model.frames[frame].next)
    {
        if (frame >= model.frame_count || ++visits > model.frame_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < model.frames[frame].columns; ++i)
        {
            litryn_publishing_column_box box;
            FRAME_TRY(litryn_publishing_column_materialize(input->publishing, frame, i, &box));
            const litryn_layout_unit measure = box.right - box.left;
            *out = !*out || measure < *out ? measure : *out;
        }
    }
    return LITRYN_OK;
}

/* `vertical-align` other than top moves a frame's placed
 * lines after composition, which holds where nothing that set a line depends on where it stands:
 * a frame one of whose columns a text wrap reaches, or holding a line on the baseline grid, an
 * object at a column's top or bottom or a spanning paragraph's line, and when justified a table's,
 * a split paragraph's or a drop cap's line, is refused at the frame. */
static litryn_result aligned_frames(const litryn_text_layout_frames *input,
                                    const litryn_paragraph_flow *flow,
                                    const litryn_paragraph_optimizer_view *selected,
                                    const litryn_publishing_flow_view *view,
                                    litryn_text_layout_report *r)
{
    litryn_publishing_view model;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    for (size_t c = 0; c < view->column_count; ++c)
    {
        const litryn_publishing_flow_column *column = &view->columns[c];
        if (column->area_of || column->box.frame >= model.frame_count)
        {
            continue;
        }
        /* An auto-size frame's measured box: a wrap reaching
         * it, or an object at its column's bottom, would stand where its provisional box put
         * nothing. */
        const litryn_publishing_frame *held = &model.frames[column->box.frame];
        const bool grown = held->grow && held->grow_measured;
        if (held->vertical_align == LITRYN_PUBLISHING_ALIGN_TOP && !grown)
        {
            continue;
        }
        const bool justify = held->vertical_align == LITRYN_PUBLISHING_ALIGN_JUSTIFY;
        size_t blocks = 0;
        if (!column->wrap_count && !column->outline_count && !input->wraps_ignored)
        {
            FRAME_TRY(litryn_publishing_wraps(input->publishing, column->box.frame,
                                              column->box.column, NULL, 0, &blocks));
        }
        bool refused = column->wrap_count || column->outline_count || blocks;
        for (size_t k = 0; grown && flow->anchors && !refused && k < selected->paragraph_count; ++k)
        {
            /* A paragraph with a line in the column that is an object at a column's bottom. */
            const litryn_paragraph_optimizer_paragraph *p = &selected->paragraphs[k];
            refused = p->line_count && p->first_line < column->first_line + column->line_count &&
                      column->first_line < p->first_line + p->line_count &&
                      p->input_paragraph < flow->anchor_count &&
                      flow->anchors[p->input_paragraph] == 2;
        }
        if (grown && refused)
        {
            r->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_GROW;
            r->refused_frame = column->box.frame;
            return LITRYN_OK;
        }
        if (held->vertical_align == LITRYN_PUBLISHING_ALIGN_TOP)
        {
            continue;
        }
        for (size_t i = column->first_line; !refused && i < column->first_line + column->line_count;
             ++i)
        {
            /* The last paragraph starting at or before it holds it. */
            size_t low = 0;
            size_t high = selected->paragraph_count;
            while (high - low > 1)
            {
                const size_t middle = low + (high - low) / 2;
                if (selected->paragraphs[middle].first_line <= i)
                {
                    low = middle;
                }
                else
                {
                    high = middle;
                }
            }
            const size_t paragraph = low;
            if (paragraph >= selected->paragraph_count ||
                i < selected->paragraphs[paragraph].first_line ||
                i - selected->paragraphs[paragraph].first_line >=
                    selected->paragraphs[paragraph].line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t pi = selected->paragraphs[paragraph].input_paragraph;
            refused = (flow->grid_increment && pi < flow->grid_count && flow->grid_align[pi]) ||
                      (flow->anchors && pi < flow->anchor_count && flow->anchors[pi]) ||
                      (pi < input->span_count && input->span_columns[pi] > 1) ||
                      (justify && ((input->cells && input->cells[pi]) ||
                                   (pi < input->split_count && input->split_lanes[pi]) ||
                                   (pi < flow->cap_count && flow->cap_lines[pi])));
        }
        if (refused)
        {
            r->refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_ALIGN;
            r->refused_frame = column->box.frame;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

#undef FRAME_TRY
#endif

/* The authored text of logical bytes [start, end) where they start: the mapping holding start
 * (mappings ascend in logical order), cut to the bytes of [start, end) it holds when its text is
 * literal (as long as its origin), and run on through the literal mappings after it whose text
 * follows on in both the logical and the authored bytes; else its whole origin. Text with no
 * literal origin (generated by a command, or white space) is passed over to the first literal text
 * before end that does not open with white space, else to the first origin. Empty when none holds
 * start. */
static litryn_authored_origin text_origin(const litryn_text_itemization_view *v, size_t start,
                                          size_t end)
{
    size_t at = 0;
    size_t low = 0;
    size_t high = v->mapping_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (litryn_text_mapping_at(v, &at, middle).logical_start <= start)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    size_t i = low;
    while (i > 0 && !litryn_text_mapping_at(v, &at, i - 1).logical_length)
    {
        --i; /* An empty mapping at the same place. */
    }
    if (i == 0)
    {
        return (litryn_authored_origin){0};
    }
    --i;
    litryn_text_mapping m = litryn_text_mapping_at(v, &at, i);
    if (start - m.logical_start >= m.logical_length)
    {
        return (litryn_authored_origin){0};
    }
    for (size_t k = i, fallback = SIZE_MAX; k < v->mapping_count; ++k)
    {
        const litryn_text_mapping next = k == i ? m : litryn_text_mapping_at(v, &at, k);
        if (k > i && next.logical_start >= end)
        {
            if (fallback != SIZE_MAX && !m.origin.length)
            {
                m = litryn_text_mapping_at(v, &at, fallback);
                start = m.logical_start;
                i = fallback;
            }
            break;
        }
        if (next.logical_length && next.origin.length == next.logical_length &&
            !(next.logical_start < v->utf8_length && v->utf8[next.logical_start] &&
              strchr(" \t\r\n", v->utf8[next.logical_start])))
        {
            if (k > i)
            {
                m = next;
                start = next.logical_start;
                i = k;
            }
            break;
        }
        fallback = fallback == SIZE_MAX && next.origin.length ? k : fallback;
    }
    litryn_authored_origin o = m.origin;
    if (o.length && o.length == m.logical_length)
    {
        const size_t skip = start - m.logical_start;
        size_t held = m.logical_length - skip;
        o.start += skip;
        for (size_t k = i + 1; end > start && end - start > held && k < v->mapping_count; ++k)
        {
            const litryn_text_mapping next = litryn_text_mapping_at(v, &at, k);
            if (next.logical_start != start + held || !next.origin.length ||
                next.origin.length != next.logical_length ||
                next.origin.source_entry != o.source_entry || next.origin.start != o.start + held)
            {
                break;
            }
            held += next.logical_length;
        }
        o.length = end > start && end - start < held ? end - start : held;
    }
    return o;
}

litryn_u32
litryn_text_layout_hyphenation_generation(const struct litryn_hyphenation_liang_registry *registry)
{
#ifdef LITRYN_TEXT_LIANG
    return registry ? litryn_hyphenation_liang_registry_generation(registry) : 0;
#else
    (void)registry;
    return 0;
#endif
}

/* What glyph geometry reads of a request's frames, which a continuation's request makes again. */
static void geometry_frames(litryn_glyph_geometry_request *g, const litryn_text_layout_request *q)
{
    const bool indents = q->frames && q->frames->indent_count;
    g->indents = indents ? q->frames->indents : NULL;
    g->hanging_ends = indents ? q->frames->hanging_ends : NULL;
    g->indent_count = q->frames ? q->frames->indent_count : 0;
    g->insets = indents ? q->frames->insets : NULL;
    g->line_indents = indents ? q->frames->line_indents : NULL;
    g->cells = q->frames ? q->frames->cells : NULL;
    g->row_spans = q->frames ? q->frames->row_spans : NULL;
    g->cell_turns = q->frames ? q->frames->cell_turns : NULL;
    g->cell_edges = q->frames ? q->frames->cell_edges : NULL;
    g->anchors = q->frames && q->frames->anchor_count ? q->frames->anchors : NULL;
    g->nudges = q->frames && q->frames->nudge_count ? q->frames->nudges : NULL;
    g->side_offsets = q->frames && q->frames->side_count ? q->frames->side_offsets : NULL;
}

struct litryn_text_layout_continuation
{
    litryn_allocator allocator;
    litryn_text_layout_report report; /* Its display NULL. */
    litryn_text_display_request dq;   /* Its geometry, signer and arrays the ones held here. */
    litryn_text_display_local local;
    /* The store the layout kept its shaping and lines in, which the continuation reads, and its
     * stamp then: the watch ends with the store, whose address a later store may have. */
    litryn_paragraph_reuse_watch reuse;
    litryn_u64 stamp;
    size_t story; /* Its frames' story: the graph it read is the request's, made again. */
    /* The shaping the store holds (the watch and stamp say it is still this one), which reads the
     * realization the request states, made again. */
    litryn_typesetting_result *shaping;
    litryn_glyph_geometry_result *glyphs;
    /* What built glyphs, but for what it read of the request's frames (geometry_frames): its
     * pending pages are built from it. */
    litryn_glyph_geometry_request geometry;
    /* The frame flow and line records the store holds (carried_lines), as the shaping is: the
     * next layout places and carries lines from them while the continuation reads them. */
    litryn_publishing_flow_result *flow;
    litryn_pagination_result *pages;
    litryn_block_layout_result *blocks;
    litryn_line_geometry_result *lines;
    litryn_tracking_result *track;
    litryn_font_expansion_result *expand;
    litryn_justification_result *justify;
    litryn_line_compose_result *compose;
    litryn_text_display_signer *signer;
    litryn_u64 *identities;
    size_t *first_lines;
    size_t identity_count;
    unsigned char *placements;
    size_t placement_bytes;
    litryn_text_display_strike *strikes, *underlines, *overlines;
    size_t strike_count, underline_count, overline_count;
    litryn_text_display_color *colors;
    size_t color_count;
    cap_color *cap_colored;
    size_t cap_colored_count;
    litryn_text_display_line *lines_drawn[3];
    size_t line_count[3];
    litryn_text_display_line *strokes;
    size_t stroke_count;
#ifdef LITRYN_TEXT_OPTIMIZER
    frame_composition frames;
    standing_request standing;
    litryn_paragraph_optimizer_result *optimized;
#endif
    /* The stand-ins and placements the layout appended to its request's. */
    litryn_vector stand_ins, placed;
};

void litryn_text_layout_continuation_destroy(litryn_text_layout_continuation *c)
{
    if (!c)
    {
        return;
    }
    const litryn_allocator a = c->allocator;
    litryn_paragraph_reuse_watch_end(&c->reuse);
    litryn_text_display_signer_destroy(c->signer);
    litryn_glyph_geometry_destroy(c->glyphs);
    litryn_pagination_destroy(c->pages);
    litryn_block_layout_destroy(c->blocks);
    litryn_tracking_destroy(c->track);
    litryn_font_expansion_destroy(c->expand);
    litryn_justification_destroy(c->justify);
    litryn_line_compose_destroy(c->compose);
#ifdef LITRYN_TEXT_OPTIMIZER
    frame_destroy(&c->frames);
    standing_destroy(a, &c->standing);
    litryn_paragraph_optimizer_destroy(c->optimized);
#endif
    litryn_deallocate(a, c->identities, c->identity_count * sizeof(litryn_u64),
                      _Alignof(litryn_u64));
    litryn_deallocate(a, c->first_lines, c->identity_count * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, c->placements, c->placement_bytes, 1);
    litryn_deallocate(a, c->strikes, c->strike_count * sizeof(*c->strikes),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, c->underlines, c->underline_count * sizeof(*c->underlines),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, c->overlines, c->overline_count * sizeof(*c->overlines),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, c->colors, c->color_count * sizeof(*c->colors),
                      _Alignof(litryn_text_display_color));
    litryn_deallocate(a, c->cap_colored, c->cap_colored_count * sizeof(*c->cap_colored),
                      _Alignof(cap_color));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_deallocate(a, c->lines_drawn[k], c->line_count[k] * sizeof(*c->lines_drawn[k]),
                          _Alignof(litryn_text_display_line));
    }
    litryn_deallocate(a, c->strokes, c->stroke_count * sizeof(*c->strokes),
                      _Alignof(litryn_text_display_line));
    litryn_vector_destroy(&c->stand_ins);
    litryn_vector_destroy(&c->placed);
    litryn_deallocate(a, c, sizeof(*c), _Alignof(litryn_text_layout_continuation));
}

bool litryn_text_layout_continuable(const litryn_text_layout_continuation *c,
                                    const litryn_text_layout_request *q)
{
    return c && q && c->reuse.store && q->reuse == c->reuse.store &&
           litryn_paragraph_reuse_stamp(q->reuse) == c->stamp && q->previous == c->dq.previous &&
           (q->frames != NULL) == (c->flow != NULL) &&
           (!q->frames || (q->frames->publishing && q->frames->story == c->story)) &&
           (!q->stand_ins || c->stand_ins.element_size == q->stand_ins->element_size) &&
           (!q->placements || c->placed.element_size == q->placements->element_size);
}

litryn_result litryn_text_layout_continue(litryn_allocator a, litryn_text_layout_continuation *c,
                                          const litryn_text_layout_request *q,
                                          litryn_text_layout_report *out)
{
    if (!litryn_text_layout_continuable(c, q) || !out || !q->items)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_layout_report r = c->report;
    r.display = NULL;
    r.continuation = NULL;
    r.work = (litryn_stage_work){0}; /* The stopped layout's was counted with its capture. */
    /* The values the request borrows for this call; the rest are what the layout read. */
    litryn_text_display_request dq = c->dq;
    dq.resources = q->resources;
    dq.resource_namespace = q->resource_namespace;
    dq.publication = q->publication;
    dq.limits = q->limits;
    dq.page = q->page;
    litryn_text_itemization_view items;
    const litryn_result itemized = litryn_text_itemization_get(q->items, &items);
    if (itemized != LITRYN_OK)
    {
        return itemized;
    }
    dq.gradients = litryn_typography_gradient_at(items.typography, 1);
    dq.gradient_count = litryn_typography_gradient_count(items.typography);
    dq.stops = litryn_typography_stop_lists(items.typography);
    dq.records = q->records;
    dq.verify = q->verify_reuse;
    dq.exact_pages = q->exact_pages;
    dq.exact_set = q->exact_set;
    dq.exact_from = q->exact_from;
    dq.exact_prefix = q->exact_prefix;
    dq.asked_from = q->asked_from;
    dq.asked_end = q->asked_end;
    dq.exact_pending = q->exact_pending;
    dq.exact_sources = q->exact_sources;
    dq.exact_source_count = q->exact_source_count;
    dq.sources_read_later = q->sources_read_later;
    dq.local = c->dq.local ? &c->local : NULL;
    /* The realization and graph the layout read are gone with their publication: this
     * request's are the same ones made again, which the shaping, the flow and the signer read
     * from now on. */
    litryn_typesetting_rebind(c->shaping, q->items);
    if (q->frames)
    {
        litryn_publishing_flow_rebind(c->flow, q->frames->publishing);
    }
    if (q->observe_phase)
    {
        q->observe_phase(q->observe_user, LITRYN_TEXT_LAYOUT_CAPTURE);
    }
    litryn_result s = litryn_text_display_signer_rebind(c->signer, &dq, c->flow);
    /* The pending pages this capture makes exact are built first. */
    litryn_glyph_geometry_view built;
    size_t exact = 0;
    s = s == LITRYN_OK ? litryn_glyph_geometry_get(c->glyphs, &built) : s;
    if (s == LITRYN_OK && (built.built_pages < built.page_count || built.pending))
    {
        litryn_glyph_geometry_request geometry = c->geometry;
        geometry_frames(&geometry, q);
        dq.geometry = c->glyphs;
        bool *kept = NULL;
        s = litryn_allocate(a, built.page_count * sizeof(bool), _Alignof(bool), (void **)&kept);
        if (s == LITRYN_OK)
        {
            memset(kept, 0, built.page_count * sizeof(bool));
            s = litryn_text_display_stop(&dq, &built, &exact, kept);
        }
        s = s == LITRYN_OK ? litryn_glyph_geometry_complete(&geometry, c->glyphs, exact, kept) : s;
        litryn_deallocate(a, kept, kept ? built.page_count * sizeof(bool) : 0, _Alignof(bool));
    }
    s = s == LITRYN_OK ? litryn_text_display_sign_built(c->signer, c->glyphs) : s;
    s = s == LITRYN_OK ? litryn_text_display_capture(a, &dq, &r.display) : s;
    (void)litryn_text_display_signer_rebind(c->signer, &c->dq, NULL);
    litryn_text_display_view captured;
    s = s == LITRYN_OK ? litryn_text_display_get(r.display, &captured) : s;
    if (s == LITRYN_OK)
    {
        r.matched_pages = captured.matched_pages;
        r.matched_lines = captured.matched_lines;
        litryn_stage_count_add(&r.work.stage[LITRYN_STAGE_DISPLAY], &captured.counted);
    }
    const size_t stood = q->stand_ins ? q->stand_ins->length : 0;
    const size_t placed = q->placements ? q->placements->length : 0;
    if (s == LITRYN_OK && q->stand_ins && c->stand_ins.length)
    {
        s = litryn_vector_append(q->stand_ins, c->stand_ins.data, c->stand_ins.length);
    }
    if (s == LITRYN_OK && q->placements && c->placed.length)
    {
        s = litryn_vector_append(q->placements, c->placed.data, c->placed.length);
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r.display);
        if (q->stand_ins)
        {
            q->stand_ins->length = stood;
        }
        if (q->placements)
        {
            q->placements->length = placed;
        }
        return s;
    }
    if (q->observe_phase)
    {
        q->observe_phase(q->observe_user, LITRYN_TEXT_LAYOUT_READY);
    }
    *out = r;
    return LITRYN_OK;
}

static litryn_result text_layout(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out);

/* The paragraph of request q starting at logical `start`, or SIZE_MAX. */
static size_t paragraph_starting(const litryn_text_layout_request *q, size_t start)
{
    litryn_text_itemization_view items;
    if (litryn_text_itemization_get(q->items, &items) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        if (items.paragraphs[i].logical_start == start)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* The first item of each text set in a script too deep to be sized exactly, which stands at the
 * size and place of the deepest level holding it that is (litryn_typesetting_script_key;
 * LANGUAGE "Problems and their stand-ins", 3201): each appended to `stand_ins`, or without it the
 * first in `*refused` (SIZE_MAX for none). Only a text whose typography made a script in a script
 * is read. */
static litryn_result capped_scripts(const litryn_text_itemization_view *items,
                                    litryn_vector *stand_ins, size_t *refused)
{
    *refused = SIZE_MAX;
    const bool nested = litryn_typography_nested_scripts(items->typography);
    size_t at = 0;
    size_t last = SIZE_MAX;
    for (size_t i = 0; nested && i < items->item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_at(items, &at, i);
        const litryn_typography_context *c =
            litryn_typography_context_at(items->typography, item.context);
        if (!c || c->script_depth < 2 || item.context == last)
        {
            last = item.context;
            continue;
        }
        last = item.context;
        litryn_typesetting_key key = {.size = c->values->font_size};
        bool capped = false;
        const litryn_result read =
            litryn_typesetting_script_key(items->typography, item.context, &key, &capped);
        if (read != LITRYN_OK && read != LITRYN_ERROR_LIMIT)
        {
            return read;
        }
        /* One problem for the deepest exact level: a script inside one capped already is its. */
        bool inside = false;
        for (size_t k = item.context; capped && k != SIZE_MAX;)
        {
            const litryn_typography_context *up =
                litryn_typography_context_at(items->typography, k);
            k = up && up->parent < k ? up->parent : SIZE_MAX;
            const litryn_typography_context *holder =
                k != SIZE_MAX ? litryn_typography_context_at(items->typography, k) : NULL;
            if (holder && holder->script_depth < c->script_depth)
            {
                litryn_typesetting_key outer = {.size = holder->values->font_size};
                const litryn_result held =
                    holder->script_depth > 1
                        ? litryn_typesetting_script_key(items->typography, k, &outer, &inside)
                        : LITRYN_OK;
                if (held != LITRYN_OK && held != LITRYN_ERROR_LIMIT)
                {
                    return held;
                }
                break;
            }
        }
        if (!capped || inside)
        {
            continue; /* Exact, refused where it is shaped, or listed with its holder. */
        }
        if (!stand_ins)
        {
            *refused = item.logical_start;
            return LITRYN_OK;
        }
        const litryn_text_layout_stand_in found = {LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE,
                                                   item.logical_start};
        const litryn_result appended = litryn_vector_append(stand_ins, &found, 1);
        if (appended != LITRYN_OK)
        {
            return appended;
        }
    }
    return LITRYN_OK;
}

/* The stand-ins and placements the layout appended past `stood` and `placed`, kept with its
 * continuation; without room for them, no continuation is kept. */
static litryn_result kept_appended(const litryn_text_layout_request *q, size_t stood, size_t placed,
                                   litryn_text_layout_report *out)
{
    litryn_text_layout_continuation *c = out->continuation;
    if (!c)
    {
        return LITRYN_OK;
    }
    litryn_result s = LITRYN_OK;
    if (q->stand_ins)
    {
        s = litryn_vector_init(&c->stand_ins, c->allocator, q->stand_ins->element_size,
                               _Alignof(litryn_text_layout_stand_in));
        if (s == LITRYN_OK && q->stand_ins->length > stood)
        {
            s = litryn_vector_append(&c->stand_ins,
                                     (const unsigned char *)q->stand_ins->data +
                                         stood * q->stand_ins->element_size,
                                     q->stand_ins->length - stood);
        }
    }
    if (s == LITRYN_OK && q->placements)
    {
        s = litryn_vector_init(&c->placed, c->allocator, q->placements->element_size,
                               q->placements->alignment);
        if (s == LITRYN_OK && q->placements->length > placed)
        {
            s = litryn_vector_append(&c->placed,
                                     (const unsigned char *)q->placements->data +
                                         placed * q->placements->element_size,
                                     q->placements->length - placed);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_text_layout_continuation_destroy(c);
        out->continuation = NULL;
    }
    return LITRYN_OK;
}

litryn_result litryn_text_layout(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out)
{
    if (!q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t stood = q->stand_ins ? q->stand_ins->length : 0;
    const size_t placed = q->placements ? q->placements->length : 0;
    litryn_result s = text_layout(a, q, out);
    litryn_stage_work spent = out->work; /* Every setting's, whichever setting's report stands. */
    if (s != LITRYN_OK || !q->stand_ins || !q->frames)
    {
        return s == LITRYN_OK ? kept_appended(q, stood, placed, out) : s;
    }
    /* What is found only once the text is composed: a wrap reaching into its column's notes
     * (WRAP_NOTES) or meeting the lines an object at a column's edge moves (WRAP_ANCHOR), the
     * text then set as if no wrap reached it, and a table whose repeated rows leave a column no
     * room (TABLE_ROWS), then set with its header and footer rows standing once, where written.
     * Where the caller records stand-ins, the text is set again from the start, the stand-ins the
     * last setting recorded given up for the next's: each clears one more, so this ends. */
    litryn_text_layout_frames frames = *q->frames;
    litryn_text_layout_request again = *q;
    again.frames = &frames;
    unsigned char *roles = NULL;
    const size_t n = frames.keep_count;
    litryn_vector found = {0};
    s = litryn_vector_init(&found, a, sizeof(litryn_text_layout_stand_in),
                           _Alignof(litryn_text_layout_stand_in));
    while (s == LITRYN_OK && !out->display)
    {
        const litryn_text_layout_stand_in refused = {out->refusal, out->logical_start};
        const bool wrap =
            !frames.wraps_ignored && (refused.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES ||
                                      refused.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR);
        size_t first = refused.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS && frames.row_roles
                           ? paragraph_starting(q, refused.logical_start)
                           : SIZE_MAX;
        if (first >= n || !(frames.cells[first] & LITRYN_FLOW_TABLE_OPENS))
        {
            first = SIZE_MAX;
        }
        if (!wrap && first == SIZE_MAX)
        {
            break;
        }
        if (wrap)
        {
            frames.wraps_ignored = true;
        }
        else
        {
            if (!roles)
            {
                s = litryn_allocate(a, n, 1, (void **)&roles);
                if (s != LITRYN_OK)
                {
                    break;
                }
                memcpy(roles, frames.row_roles, n);
            }
            /* Its rows are body rows to the search: none repeats, and its keeps stay. */
            bool repeats = false;
            for (size_t k = first; k < n; ++k)
            {
                repeats |= roles[k] != 0;
                roles[k] = 0;
                if (frames.cells[k] & LITRYN_FLOW_TABLE_CLOSES)
                {
                    break;
                }
            }
            if (!repeats)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* Each clears one more. */
                break;
            }
            bool any = false;
            for (size_t k = 0; k < n && !any; ++k)
            {
                any = roles[k] != 0;
            }
            frames.row_roles = any ? roles : NULL;
        }
        s = litryn_vector_append(&found, &refused, 1);
        q->stand_ins->length = stood;
        if (q->placements)
        {
            q->placements->length = placed;
        }
        s = s == LITRYN_OK ? litryn_vector_append(q->stand_ins, found.data, found.length) : s;
        if (s == LITRYN_OK)
        {
            s = text_layout(a, &again, out);
            litryn_stage_work_add(&spent, &out->work);
        }
    }
    out->work = spent;
    litryn_vector_destroy(&found);
    litryn_deallocate(a, roles, roles ? n : 0, 1);
    return s == LITRYN_OK ? kept_appended(q, stood, placed, out) : s;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* The flow and composition have the same line order, including notes.
 * Refit only when a chosen line stood on the other side. The last pass
 * keeps its breaks and reports the first affected paragraph. */
static litryn_result optical_placement(optical_pages *pages, const frame_composition *frames,
                                       const litryn_line_compose_view *lines,
                                       const litryn_publishing_flow_view *flow,
                                       litryn_text_layout_report *report)
{
    const composition_context *context = frames->context;
    if (flow->line_count != lines->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t count = 0;
    optical_edge previous = {0};
    litryn_line_compose_line_reader reader = litryn_line_compose_lines_read(lines);
    for (size_t i = 0; i < flow->line_count; ++i)
    {
        const size_t column = flow->lines[i].column;
        if (column == SIZE_MAX)
        {
            continue;
        }
        const litryn_line_compose_line line_at = litryn_line_compose_read_line(&reader, i);
        const litryn_line_compose_line *line = &line_at;
        const litryn_composition_spec *policy = paragraph_policy(context, line->paragraph);
        if (!policy || column >= flow->column_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!spine_fitting(policy))
        {
            continue;
        }
        const bool left = flow->columns[column].box.side == LITRYN_PUBLISHING_SIDE_LEFT;
        if (left != (previous.paragraph == line->paragraph && previous.left))
        {
            ++count;
            previous = (optical_edge){line->paragraph, line->logical_start, left};
        }
        if (!pages->retry && left != optical_left(pages, line->paragraph, line->logical_start))
        {
            if (pages->pass == 4)
            {
                const litryn_text_paragraph *p = &context->items.paragraphs[line->paragraph];
                report->unsettled_alignment = text_origin(&context->items, p->logical_start,
                                                          p->logical_start + p->logical_length);
                return LITRYN_OK;
            }
            pages->retry = true;
        }
    }
    if (!pages->retry)
    {
        return LITRYN_OK;
    }
    /* The old map is part of this pass's frame storage. Charge any new allocation
     * alongside it, and reserve exactly the number of changes we will write. */
    if (count > pages->changes.capacity)
    {
        const size_t limit = frames->request->limits.storage_bytes;
        if (frames->storage > limit || count > (limit - frames->storage) / sizeof(optical_edge))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_result s = litryn_vector_reserve_exact(&pages->changes, count);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    litryn_vector_clear(&pages->changes);
    previous = (optical_edge){0};
    for (size_t i = 0; i < flow->line_count; ++i)
    {
        const size_t column = flow->lines[i].column;
        if (column == SIZE_MAX || !spine_fitting(paragraph_policy(
                                      context, litryn_line_compose_read_paragraph(&reader, i))))
        {
            continue;
        }
        const litryn_line_compose_line line_at = litryn_line_compose_read_line(&reader, i);
        const litryn_line_compose_line *line = &line_at;
        const bool left = flow->columns[column].box.side == LITRYN_PUBLISHING_SIDE_LEFT;
        if (left != (previous.paragraph == line->paragraph && previous.left))
        {
            previous = (optical_edge){line->paragraph, line->logical_start, left};
            const litryn_result s = litryn_vector_append(&pages->changes, &previous, 1);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    return LITRYN_OK;
}
#endif

static litryn_result layout_pass(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out, optical_pages *optical);

static litryn_result text_layout(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out)
{
    optical_pages optical = {.pass = 1};
    const size_t stood = q->stand_ins ? q->stand_ins->length : 0;
    const size_t placed = q->placements ? q->placements->length : 0;
    /* Every pass's work, whichever pass's report stands. */
    litryn_stage_work spent = {0};
    out->work = spent;
    litryn_result s = layout_pass(a, q, out, &optical);
    litryn_stage_work_add(&spent, &out->work);
    while (s == LITRYN_OK && optical.retry)
    {
        if (q->stand_ins)
        {
            q->stand_ins->length = stood;
        }
        if (q->placements)
        {
            q->placements->length = placed;
        }
        ++optical.pass;
        optical.retry = false;
        out->work = (litryn_stage_work){0};
        s = layout_pass(a, q, out, &optical);
        litryn_stage_work_add(&spent, &out->work);
    }
    out->work = spent;
    litryn_vector_destroy(&optical.changes);
    return s;
}

/* What each stage of a pass did with its records, from their reports (litryn_stage_work), added
 * to what the pass counted itself. */
static void
count_stages(litryn_text_layout_report *r, const litryn_typesetting_report *shape,
             const litryn_linebreak_report *breaks, const litryn_margin_protrusion_report *protrude,
             const litryn_line_geometry_report *lines, const litryn_block_layout_report *blocks,
             const litryn_publishing_flow_result *flow, const litryn_glyph_geometry_report *glyphs)
{
    litryn_stage_count *c = r->work.stage;
    litryn_stage_count_add(&c[LITRYN_STAGE_SHAPING], &shape->work.counted);
    c[LITRYN_STAGE_SHAPING].made += shape->work.paragraphs;
    c[LITRYN_STAGE_LINE_BREAKS].made += breaks->work.paragraphs;
    c[LITRYN_STAGE_LINE_BREAKS].copied += breaks->work.kept_paragraphs;
    /* Protrusion's and line geometry's lines made, block layout's every line. */
    c[LITRYN_STAGE_LINE_GEOMETRY].made +=
        protrude->work.lines + lines->work.lines + blocks->work.lines;
    litryn_publishing_flow_view placed;
    if (flow && litryn_publishing_flow_get(flow, &placed) == LITRYN_OK)
    {
        const bool taking = placed.taken_paragraphs || placed.placed_end > placed.placed_from;
        c[LITRYN_STAGE_PAGINATION].made +=
            taking ? placed.placed_end - placed.placed_from : blocks->work.paragraphs;
        c[LITRYN_STAGE_PAGINATION].copied += placed.taken_paragraphs;
    }
    litryn_stage_count_add(&c[LITRYN_STAGE_GLYPH_GEOMETRY], &glyphs->work.counted);
    litryn_text_display_view shown;
    if (r->display && litryn_text_display_get(r->display, &shown) == LITRYN_OK)
    {
        litryn_stage_count_add(&c[LITRYN_STAGE_DISPLAY], &shown.counted);
    }
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* Hyphenation's and the composer's part of count_stages. */
static void count_composer(litryn_text_layout_report *r, const litryn_hyphenation_report *hyphens,
                           const litryn_paragraph_optimizer_report *optimized)
{
    litryn_stage_count *c = r->work.stage;
    c[LITRYN_STAGE_LINE_BREAKS].made += hyphens->work.paragraphs - hyphens->work.kept_paragraphs;
    c[LITRYN_STAGE_LINE_BREAKS].copied += hyphens->work.kept_paragraphs;
    litryn_stage_count_add(&c[LITRYN_STAGE_COMPOSER], &optimized->counted);
    /* Paragraphs searched, and the justified and expanded lines kept from the last search. */
    c[LITRYN_STAGE_COMPOSER].made += optimized->reuse_misses;
    c[LITRYN_STAGE_COMPOSER].copied +=
        optimized->kept_spacing_lines + optimized->kept_expansion_lines;
}
#endif

static litryn_result layout_pass(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out, optical_pages *optical)
{
    litryn_text_layout_request effective;
    if (q->page)
    {
        litryn_page_box page = *q->page;
        if (!page.source_page || page.body_top < 0 || page.body_bottom <= page.body_top)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        page.consumed_flow_extent = page.body_bottom - page.body_top;
        if (!litryn_page_box_valid(page))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        effective = *q;
        effective.measure = page.body_right - page.body_left;
        effective.page_extent = page.body_bottom - page.body_top;
        q = &effective;
    }
    if (!q->items || q->measure <= 0 || (q->frames ? q->page_extent != 0 : q->page_extent <= 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (q->frames && (q->page || q->spacing))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_itemization_view items;
    litryn_result s = litryn_text_itemization_get(q->items, &items);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_text_display_limits limits = q->limits;
    if (!limits.pages || !limits.lines || !limits.clusters || !limits.glyphs || !limits.mappings ||
        !limits.bytes || !limits.storage_bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (items.paragraph_count > limits.lines || items.item_count > limits.clusters ||
        items.mapping_count > limits.mappings || items.utf8_length > limits.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_text_layout_report r = {.grown = -1,
                                   .last_frame = SIZE_MAX,
                                   .overset_start = SIZE_MAX,
                                   .before_carried_frame = SIZE_MAX,
                                   .refused_frame = SIZE_MAX,
                                   .phase = LITRYN_TEXT_LAYOUT_ADMISSION,
                                   .unsupported_item = SIZE_MAX};
    litryn_composition_spec policy = litryn_composition_defaults();
    if (q->composition && q->composition->present)
    {
        policy = *q->composition;
        if (litryn_composition_validate(&policy) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r.configured = true;
        r.justified = policy.justify;
        if (false
#ifndef LITRYN_TEXT_LIANG
            || policy.hyphenation
#endif
#ifndef LITRYN_TEXT_OPTIMIZER
            || policy.optimized
#endif
        )
        {
            phase(q, &r, LITRYN_TEXT_LAYOUT_POLICY);
            r.unavailable_policy = true;
            *out = r;
            return LITRYN_OK;
        }
    }
    {
        /* A script too deep to be sized exactly stands at the size of the deepest level holding it
         * that is. */
        size_t refused = SIZE_MAX;
        s = capped_scripts(&items, q->stand_ins, &refused);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (refused != SIZE_MAX)
        {
            phase(q, &r, LITRYN_TEXT_LAYOUT_SHAPE);
            r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_SCRIPT_SIZE;
            r.logical_start = refused;
            *out = r;
            return LITRYN_OK;
        }
    }
    /* Lanes and spans (`split`, `span`, LANGUAGE §4) are set only in frames: elsewhere each such
     * paragraph stands in as a plain one. */
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        bool framed = false;
#ifdef LITRYN_TEXT_OPTIMIZER
        framed = q->frames != NULL;
#endif
        const unsigned specified = items.paragraphs[i].paragraph_defaults->specified;
        if (!framed &&
            (specified & ((1u << LITRYN_PUBLISHING_SPLIT) | (1u << LITRYN_PUBLISHING_SPAN))))
        {
            const litryn_text_layout_stand_in found = {
                specified & (1u << LITRYN_PUBLISHING_SPLIT)
                    ? LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS
                    : LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS,
                items.paragraphs[i].logical_start};
            if (!q->stand_ins)
            {
                phase(q, &r, LITRYN_TEXT_LAYOUT_COMPOSE);
                r.refusal = found.refusal;
                r.logical_start = found.logical_start;
                *out = r;
                return LITRYN_OK;
            }
            /* Set as a plain paragraph, which it is outside frames. */
            s = litryn_vector_append(q->stand_ins, &found, 1);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    if (!(q->composition && q->composition->present))
    {
        /* Without a composition record every host composes paragraph-wide,
         * start-aligned, without automatic hyphenation. A build without the
         * optimizer keeps the line composer for unframed text; frame flow
         * refuses below. */
        policy.optimized = true;
    }
#endif
    if (q->frames && (!policy.optimized
#ifndef LITRYN_TEXT_OPTIMIZER
                      || true
#endif
                      ))
    {
        phase(q, &r, LITRYN_TEXT_LAYOUT_POLICY);
        r.unavailable_policy = true;
        *out = r;
        return LITRYN_OK;
    }
    const litryn_composition_spec defaults = policy;
    composition_context context = {
        .items = items,
        .defaults = &defaults,
        .tables = {litryn_typography_protrusion_tables(items.typography), q->protrusion_tables},
        .line_indents = q->frames ? q->frames->line_indents : NULL,
        .indent_count = q->frames && q->frames->line_indents ? q->frames->indent_count : 0};
    /* Glyph scaling and letter spacing run when some paragraph is justified with a range. */
    bool scales = litryn_composition_scales_glyphs(&policy);
    bool spaces = litryn_composition_spaces_letters(&policy);
    /* Every line of a paragraph with a desired value other than the default is set with it
     * (LANGUAGE §6); the letter spacing among them reads each face's space. */
    bool desired = litryn_composition_desired(&policy);
    bool letters = policy.letter_spacing[LITRYN_RANGE_DESIRED] != 0;
    bool scoped = false;
    for (size_t i = 0; i < items.paragraph_count; ++i)
    {
        const litryn_composition_spec *local = &items.paragraphs[i].paragraph_composition;
        if (!local->present)
        {
            continue;
        }
        if (litryn_composition_validate(local) != LITRYN_DOCUMENT_CONFIG_RESOLVED)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        scoped = true;
        policy.justify |= local->justify;
        policy.hyphenation |= local->hyphenation;
        scales |= litryn_composition_scales_glyphs(local);
        spaces |= litryn_composition_spaces_letters(local);
        desired |= litryn_composition_desired(local);
        letters |= local->letter_spacing[LITRYN_RANGE_DESIRED] != 0;
        policy.protrusion |= local->protrusion;
#ifndef LITRYN_TEXT_LIANG
        if (local->hyphenation)
        {
            phase(q, &r, LITRYN_TEXT_LAYOUT_POLICY);
            r.unavailable_policy = true;
            *out = r;
            return LITRYN_OK;
        }
#endif
    }
    /* Only a bound thread with this particular optical policy depends on
     * the page map. Its provisional breaks have no ordinary plan key. */
    if (q->frames && policy.protrusion)
    {
        for (size_t i = 0; i < items.paragraph_count; ++i)
        {
            if (!spine_fitting(paragraph_policy(&context, i)))
            {
                continue;
            }
            litryn_publishing_view model;
            s = litryn_publishing_get(q->frames->publishing, &model);
            if (s != LITRYN_OK)
            {
                return s;
            }
            if (litryn_publishing_alignment_side(&model, q->frames->story) ==
                LITRYN_PUBLISHING_SIDE_NONE)
            {
                if (optical->pass == 1)
                {
                    s = litryn_vector_init(&optical->changes, a, sizeof(optical_edge),
                                           _Alignof(optical_edge));
                    if (s != LITRYN_OK)
                    {
                        return s;
                    }
                }
                context.optical = optical;
                if (q->hold)
                {
                    r.placement_stopped = true;
                    *out = r;
                    return LITRYN_OK;
                }
                effective = *q;
                effective.reuse = NULL;
                effective.previous = NULL;
                effective.local_edit = false;
                effective.keep_continuation = false;
                q = &effective;
            }
            break;
        }
    }
    /* A hyphenate limit and zone (LANGUAGE §6) are a paragraph's own search settings, and so are
     * balanced lines and a hyphen kept from a column's end. */
    for (size_t i = 0; i < items.paragraph_count && !scoped; ++i)
    {
        const litryn_publishing_paragraph *d = items.paragraphs[i].paragraph_defaults;
        scoped =
            d && ((d->specified & ((1u << LITRYN_PUBLISHING_BALANCE_LINES) |
                                   (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS))) ||
                  ((paragraph_hyphen_limit(d) ||
                    ((d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ZONE)) &&
                     (d->hyphenate_zone.absolute.numerator || d->hyphenate_zone.em.numerator))) &&
                   (items.paragraphs[i].paragraph_composition.present
                        ? items.paragraphs[i].paragraph_composition.hyphenation
                        : policy.hyphenation)));
    }
#ifndef LITRYN_TEXT_OPTIMIZER
    if (scoped || desired)
    {
        phase(q, &r, LITRYN_TEXT_LAYOUT_POLICY);
        r.unavailable_policy = true;
        *out = r;
        return LITRYN_OK;
    }
#endif
    shape_counter counter = {q->shape, q->shape_user, 0};
    litryn_text_layout_request counted = *q;
    if (q->shape)
    {
        counted.shape = count_shape;
        counted.shape_user = &counter;
    }
    q = &counted;
    litryn_typesetting_report shape = {0};
    litryn_linebreak_report breaks = {0};
    /* Quarter-turned cells' measures as learnt (learn_turned), for glyph geometry. */
    const litryn_layout_unit *turn_measures = NULL;
    /* The store's analyses of the retained shaping, from before this layout patches it. */
    litryn_linebreak_result *was_breaks = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_hyphenation_result *was_hyphens = NULL;
    litryn_hyphenation_report hyphens = {0};
    litryn_u64 *hyphen_keys = NULL;
    size_t hyphen_key_count = 0;
#endif
#ifdef LITRYN_TEXT_LIANG
    litryn_hyphenation_liang_exceptions *exceptions = NULL;
#endif
    bool mismatch = false; /* Verify found a kept record wrong. */
    litryn_line_compose_report compose = {0};
    litryn_justification_report justify = {0};
    const litryn_justification_result *selected_justification = NULL;
    const litryn_font_expansion_result *selected_expansion = NULL;
    const litryn_tracking_result *selected_tracking = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_paragraph_optimizer_report optimized = {0};
    /* The plan store's last generation plus one before this layout, and its display's local proof
     * when the composition took the edit as one paragraph's (litryn_text_display_local). */
    const litryn_u64 plan_was = litryn_paragraph_reuse_generation(q->reuse);
    litryn_text_display_local display_local = {0};
    /* A local edit proved against the last display while the store's last generation was made
     * after that display's, by the splice of the same edit (a layout whose placement was not kept,
     * as one composed at page counts its lines showed were not exact): that generation is this
     * text's but for the paragraphs its splice placed, which are placed again, and the display's
     * proof is the two splices' together. */
    litryn_paragraph_reuse_splice across = {0};
    if (q->local_edit && q->reuse && q->previous)
    {
        const litryn_paragraph_reuse_splice last = litryn_paragraph_reuse_last_splice(q->reuse);
        litryn_text_display_view shown;
        if (last.from && last.from != plan_was && last.paragraph == q->local_paragraph &&
            last.count == q->local_count && last.was == q->local_was && last.placed >= last.count &&
            litryn_text_display_get(q->previous, &shown) == LITRYN_OK &&
            shown.plan_generation == last.from)
        {
            across = last;
        }
    }
    frame_composition frames = {.allocator = a, .request = q};
    standing_request standing = {0};
#endif

#ifdef LITRYN_TEXT_OPTIMIZER
    const litryn_u64 reuse_identity[] = {2,
                                         (litryn_u64)q->measure,
                                         q->resource_namespace,
                                         policy.present,
                                         policy.optimized,
                                         policy.justify,
                                         policy.hyphenation,
                                         scales,
                                         spaces,
                                         policy.protrusion,
                                         (litryn_u64)(litryn_i64)policy.word_spacing[0],
                                         (litryn_u64)(litryn_i64)policy.word_spacing[1],
                                         (litryn_u64)(litryn_i64)policy.word_spacing[2],
                                         (litryn_u64)(litryn_i64)policy.glyph_scaling[0],
                                         (litryn_u64)(litryn_i64)policy.glyph_scaling[1],
                                         (litryn_u64)(litryn_i64)policy.glyph_scaling[2],
                                         (litryn_u64)(litryn_i64)policy.letter_spacing[0],
                                         (litryn_u64)(litryn_i64)policy.letter_spacing[1],
                                         (litryn_u64)(litryn_i64)policy.letter_spacing[2],
                                         policy.scoring[0],
                                         policy.scoring[1],
                                         policy.protrusion_amounts};

#endif
    litryn_font_expansion_report expand = {0};
    litryn_tracking_report track = {0};
    litryn_margin_protrusion_report protrude = {0};
    litryn_allocator line_allocator = a;
    litryn_margin_protrusion_result *was_protrusion = NULL;
    const litryn_line_geometry_result *was_geometry = NULL;
    const carried_lines *was_carried = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    /* The last layout's line records, carried where the composition's patch kept lines. */
    litryn_paragraph_reuse_lines carried =
        q->reuse ? litryn_paragraph_reuse_take_lines(q->reuse) : (litryn_paragraph_reuse_lines){0};
    if (carried.destroy && carried.destroy != carried_destroy)
    {
        carried.destroy(carried.state);
        carried = (litryn_paragraph_reuse_lines){0};
    }
    if (carried.state)
    {
        was_carried = carried.state;
        was_protrusion = was_carried->protrusion;
        was_geometry = was_carried->geometry;
    }
    if (q->reuse)
    {
        line_allocator = litryn_paragraph_reuse_allocator(q->reuse);
    }
#endif
    litryn_line_geometry_report lines = {0};
    litryn_block_layout_report blocks = {0};
    litryn_pagination_report pages = {0};
    litryn_publishing_flow_result *frame_flow = NULL;
    litryn_u64 flow_generation = 0; /* The plan store's generation frame_flow placed. */
    litryn_glyph_geometry_report glyphs = {0};
    /* With keep_continuation: what this layout keeps for a capture past its stop. */
    litryn_text_layout_continuation *continued = NULL;
    litryn_text_display_strike *strikes = NULL;
    size_t strike_count = 0;
    litryn_text_display_strike *underlines = NULL;
    litryn_text_display_strike *overlines = NULL;
    size_t underline_count = 0;
    size_t overline_count = 0;
    litryn_text_display_color *colors = NULL;
    cap_color *cap_colored = NULL;
    size_t cap_colored_count = 0;
    size_t color_count = 0;
    litryn_text_display_line *lines_drawn[3] = {NULL, NULL, NULL};
    size_t line_count[3] = {0, 0, 0};
    litryn_text_display_line *strokes = NULL;
    size_t stroke_count = 0;
    unsigned char *placements = NULL;
    size_t placement_bytes = 0;
    litryn_u64 *identities = NULL;
    size_t *first_lines = NULL;
    size_t identity_count = 0;
    litryn_text_display_signer *signer = NULL;
    litryn_text_display_request dq = {0};
    litryn_prose_face_space *faces = NULL;
    size_t face_count = 0;
    size_t face_capacity = 0;
    litryn_prose_face_margins *margins = NULL;
    size_t margin_count = 0;
    size_t margin_capacity = 0;
    size_t *styled = NULL; /* First lines' styled bytes, per paragraph (first_line_env). */
    size_t styled_count = 0;
    bool settled = false; /* The probes' first lines are chosen. */
#define RUN(x) \
    do \
    { \
        s = (x); \
        if (s != LITRYN_OK) \
            goto cleanup; \
    } while (0)
    phase(q, &r, LITRYN_TEXT_LAYOUT_SHAPE);
    /* With a plan store the story's shaping is retained in it, in its allocator, and patched by
     * the next layout: only changed paragraphs are shaped (litryn_typesetting_request.previous). */
    litryn_typesetting_request sq = {.itemization = q->items,
                                     .direction = document_direction(q),
                                     .resolve_font = q->resolve_font,
                                     .font_user = q->font_user,
                                     .shape = q->shape,
                                     .shape_user = q->shape_user,
                                     .strut = q->frames ? exact_strut : NULL,
                                     .strut_user = (void *)q,
                                     .face_metrics = q->face_metrics,
                                     .face_metrics_user = q->face_metrics_user,
                                     .script_glyphs = q->script_glyphs,
                                     .script_glyphs_user = q->script_glyphs_user,
                                     .math_face = q->math_face,
                                     .math_face_user = q->math_face_user,
                                     .math_family = q->math_family,
                                     .math_family_length = q->math_family_length,
                                     .environment = q->hyphenate_exceptions,
                                     .environment_length = q->hyphenate_exceptions_length};
    litryn_allocator retained = a;
#ifdef LITRYN_TEXT_OPTIMIZER
    /* First-line styles (LANGUAGE §4), set in frames: shaping asks for each such paragraph's
     * break, chosen here from a first shaping that styles its whole first segment (a probe), and
     * shapes it again styled to that break; an unchanged paragraph keeps its own. */
    first_line_env lined = {.request = q,
                            .context = &context,
                            .identity = reuse_identity,
                            .identity_words = sizeof(reuse_identity) / sizeof(*reuse_identity)};
    bool any_lined = false;
    for (size_t i = 0; q->frames && i < items.paragraph_count && !any_lined; ++i)
    {
        any_lined = items.paragraphs[i].paragraph_defaults->first_line_context != 0;
    }
    if (any_lined)
    {
        RUN(story_measure(q->frames, &lined.measure));
        lined.soft = soft_hyphen(items.utf8, items.utf8_length);
        RUN(litryn_allocate(a, items.paragraph_count * sizeof(size_t), _Alignof(size_t),
                            (void **)&styled));
        styled_count = items.paragraph_count;
        sq.first_line = first_line_words;
        sq.first_line_user = &lined;
        sq.retain = true; /* So that the second shaping patches the first. */
    }
    if (q->reuse)
    {
        /* Above the last display's too: a generation names the lines of one display alone. */
        litryn_u64 first_generation = litryn_paragraph_reuse_first_generation(q->reuse);
        litryn_text_display_view shown;
        if (q->previous && litryn_text_display_get(q->previous, &shown) == LITRYN_OK &&
            shown.plan_generation > first_generation)
        {
            first_generation = shown.plan_generation;
        }
        const litryn_paragraph_reuse_shaping held = litryn_paragraph_reuse_take_shaping(q->reuse);
        sq.retain = true;
        sq.previous = held.shaping;
        /* Taken before the store gives up its shaping, so it counts above that one too. */
        sq.first_generation = first_generation;
        was_breaks = held.breaks;
        was_hyphens = held.hyphens;
        retained = litryn_paragraph_reuse_allocator(q->reuse);
    }
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
shaping:
#endif
    s = litryn_typesetting_shape(retained, &sq, &shape);
    if (s != LITRYN_OK)
    {
#ifdef LITRYN_TEXT_OPTIMIZER
        /* An error leaves the retained result unchanged: the store keeps the set. */
        litryn_paragraph_reuse_keep_shaping(
            q->reuse, (litryn_paragraph_reuse_shaping){sq.previous, was_breaks, was_hyphens});
        was_breaks = NULL;
        was_hyphens = NULL;
#endif
        goto cleanup;
    }
    if (shape.work.kept_paragraphs == 0)
    {
        /* Its shaping was consumed: nothing of it is kept, so nothing of its analyses is. */
        litryn_linebreak_destroy(was_breaks);
        was_breaks = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
        litryn_hyphenation_destroy(was_hyphens);
        was_hyphens = NULL;
#endif
    }
    if (!shape.result)
    {
        goto cleanup;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    if (styled)
    {
        /* Each first line's styled bytes as shaped, a probe's not chosen: what a cold shaping
         * of these inputs asks for, and the second shaping keeps. */
        litryn_typesetting_view shaped;
        RUN(litryn_typesetting_get(shape.result, &shaped));
        for (size_t i = 0; i < shaped.paragraph_count && i < styled_count; ++i)
        {
            styled[i] = shaped.paragraphs[i].first_line_probe
                            ? LITRYN_TYPESETTING_FIRST_LINE_UNKNOWN
                            : shaped.paragraphs[i].first_line;
        }
        lined.styled = styled;
    }
#endif
    if (q->verify_reuse && shape.work.kept_paragraphs != 0)
    {
        litryn_typesetting_request cold = sq;
        cold.retain = false;
        cold.previous = NULL;
        litryn_typesetting_report fresh = {0};
        RUN(litryn_typesetting_shape(a, &cold, &fresh));
        const bool equal = fresh.result && litryn_typesetting_equal(fresh.result, shape.result);
        litryn_typesetting_destroy(fresh.result);
        if (!equal)
        {
            litryn_typesetting_destroy(shape.result);
            shape.result = NULL;
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    RUN(litryn_typesetting_get(shape.result, &context.shaped));
    for (size_t i = 0; i < context.shaped.run_count && !context.caps; ++i)
    {
        context.caps = context.shaped.runs[i].drop_cap != 0;
        ++r.work.stage[LITRYN_STAGE_SHAPING].walked;
    }
    if ((spaces || letters) && q->face_metrics)
    {
        RUN(face_spaces(a, q, &context.shaped, &faces, &face_count, &face_capacity));
        context.faces = faces;
        context.face_count = face_count;
    }
    if (policy.protrusion && q->face_margins)
    {
        RUN(face_margins(a, q, &context.shaped, &margins, &margin_count, &margin_capacity));
        context.margins = margins;
        context.margin_count = margin_count;
    }
    phase(q, &r, LITRYN_TEXT_LAYOUT_BREAK);
    /* The release's word lists, from the packs' registry, for the scripts that write no space
     * between words. */
#ifdef LITRYN_TEXT_LIANG
    const litryn_linebreak_dictionaries word_lists = {.get = litryn_hyphenation_liang_words,
                                                      .user = q->hyphenation};
    const litryn_linebreak_dictionaries *dictionaries = q->hyphenation ? &word_lists : NULL;
#else
    const litryn_linebreak_dictionaries *dictionaries = NULL;
#endif
    /* The paragraphs shaping kept keep their opportunities too. */
    RUN(litryn_linebreak_analyze_kept(retained, shape.result, dictionaries, &shape, was_breaks,
                                      &breaks));
    if (q->verify_reuse && breaks.work.kept_paragraphs != 0)
    {
        litryn_linebreak_report fresh = {0};
        RUN(litryn_linebreak_analyze(a, shape.result, dictionaries, &fresh));
        const bool equal = litryn_linebreak_equal(fresh.result, breaks.result);
        litryn_linebreak_destroy(fresh.result);
        if (!equal)
        {
            mismatch = true;
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    {
        /* Runs a word list could not divide: one warning per script, at its first (4066). */
        litryn_linebreak_view divided;
        RUN(litryn_linebreak_get(breaks.result, &divided));
        r.undivided_runs = divided.undivided_count;
        for (size_t i = 0; i < divided.undivided_count; ++i)
        {
            const litryn_linebreak_undivided *u = &divided.undivided[i];
            bool known = false;
            for (size_t k = 0; k < r.undivided_origin_count; ++k)
            {
                known = known || r.undivided_packs[k] == u->pack;
            }
            if (!known && r.undivided_origin_count < 4)
            {
                r.undivided_packs[r.undivided_origin_count] = u->pack;
                r.undivided_origins[r.undivided_origin_count++] =
                    text_origin(&items, u->logical_start, u->logical_end);
            }
        }
    }
    litryn_linebreak_destroy(was_breaks);
    was_breaks = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        frames.context = &context;
        RUN(frame_setup(&frames, breaks.result, shape.result));
        /* Where the caller records stand-ins, each paragraph that cannot take its lanes or span
         * is set without them, and text a wrap cannot be set beside without its wraps, and the
         * frames are set up again: each clears one more, so this ends. Otherwise the first is
         * refused. */
        while (q->stand_ins && stands_in(q, &frames))
        {
            RUN(stand_in(a, &standing, &q, &frames,
                         context.shaped.paragraphs[frames.split_paragraph].logical_start));
            frame_destroy(&frames);
            frames = (frame_composition){.allocator = a, .request = q, .context = &context};
            RUN(frame_setup(&frames, breaks.result, shape.result));
        }
        r.line_oriented = frames.line_oriented;
        if (frames.refusal)
        {
            r.refusal = frames.refusal;
            r.refused_frame = frames.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                                  ? frames.first_framed
                                  : SIZE_MAX;
            r.logical_start = footnote_refusal(frames.refusal)
                                  ? frames.flow.note_marks[0]
                                  : context.shaped.paragraphs[frames.split_paragraph].logical_start;
            goto cleanup;
        }
    }
#endif
    /* A footnote is set at the foot of a column of a story's frames: text set in no thread of
     * frames, a frame's own or a page's repeated text, has no column for it (LANGUAGE §8). */
    if (!q->frames)
    {
        size_t mark;
        RUN(first_footnote_mark(q->items, &mark));
        if (mark != SIZE_MAX)
        {
            r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_FOOTNOTE_FLOW;
            r.logical_start = mark;
            goto cleanup;
        }
    }
    phase(q, &r, LITRYN_TEXT_LAYOUT_COMPOSE);
    /* Lines end in a hyphen at automatic breaks only with hyphenation on, and at an authored
     * soft hyphen always; text with neither keeps the composition it had without the policy. */
    const bool soft = soft_hyphen(items.utf8, items.utf8_length);
    litryn_line_compose_request cq = {.linebreak = breaks.result,
                                      .max_inline_advance = q->measure,
                                      .resolve_font = q->resolve_font,
                                      .font_user = q->font_user,
                                      .shape = q->shape,
                                      .shape_user = q->shape_user,
                                      .policy = soft ? litryn_prose_hyphen : NULL,
                                      .desired = desired ? scoped_desired : NULL,
                                      .desired_user = &context};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (policy.optimized)
    {
        phase(q, &r, LITRYN_TEXT_LAYOUT_HYPHENATION);
        litryn_hyphenation_request hq = {.linebreak = breaks.result,
                                         .provider = hyphenation_off,
                                         .shaped = &shape,
                                         .previous = was_hyphens};
#ifdef LITRYN_TEXT_LIANG
        hyphenation_context liang = {.composition = &context,
                                     .liang = {.allocator = a, .registry = q->hyphenation}};
        if (policy.hyphenation && q->hyphenate_exceptions_length && !exceptions)
        {
            /* The document's exceptions (LANGUAGE §6), each language's folded the first time a
             * word in it is matched, for this layout: a first line's second shaping keeps them. */
            RUN(litryn_hyphenation_liang_exceptions_create(
                a, q->hyphenate_exceptions, q->hyphenate_exceptions_length, &exceptions));
        }
        liang.liang.exceptions = exceptions;
        if (policy.hyphenation)
        {
            hq.provider = scoped_hyphenation;
            hq.provider_user = &liang;
        }
#endif
        /* What the provider reads of a paragraph besides its text: whether it hyphenates, its
         * word rules, and which packs were to be had (the registry's generation, which a host's
         * retry of unavailable packs advances). */
        hyphen_key_count = breaks.work.paragraphs + breaks.work.kept_paragraphs;
        const litryn_u32 generation = 0
#ifdef LITRYN_TEXT_LIANG
                                      + litryn_hyphenation_liang_registry_generation(q->hyphenation)
#endif
            ;
        RUN(litryn_allocate(a, (hyphen_key_count ? hyphen_key_count : 1) * sizeof(litryn_u64),
                            _Alignof(litryn_u64), (void **)&hyphen_keys));
        for (size_t i = 0; i < hyphen_key_count; ++i)
        {
            const litryn_composition_spec *spec = paragraph_policy(&context, i);
            hyphen_keys[i] = hq.provider == hyphenation_off ? 2
                             : spec && spec->hyphenation    ? 1 | word_rules_key(&context, i) << 2 |
                                                                  (litryn_u64)generation << 32
                                                            : 0;
        }
        hq.paragraph_keys = hyphen_keys;
        hq.paragraph_key_count = hyphen_key_count;
        RUN(litryn_hyphenation_discover(retained, &hq, &hyphens));
        if (!hyphens.result)
        {
            goto cleanup;
        }
        if (q->verify_reuse && hyphens.work.kept_paragraphs != 0)
        {
            litryn_hyphenation_request cold = hq;
            cold.previous = NULL;
            litryn_hyphenation_report fresh = {0};
            RUN(litryn_hyphenation_discover(a, &cold, &fresh));
            const bool equal = litryn_hyphenation_equal(fresh.result, hyphens.result);
            litryn_hyphenation_destroy(fresh.result);
            if (!equal)
            {
                mismatch = true;
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                goto cleanup;
            }
        }
        litryn_hyphenation_destroy(was_hyphens);
        was_hyphens = NULL;
        phase(q, &r, LITRYN_TEXT_LAYOUT_COMPOSE);
        context.cap_lines = q->frames ? frames.flow.cap_lines : NULL;
        context.cap_count = q->frames ? frames.flow.cap_count : 0;
        /* Shaping signs what it reads of a paragraph; hyphenation's word rules and the packs at
         * hand it does not, and the plans read the candidates they give. */
        litryn_typesetting_report planned = shape;
        planned.work.kept_paragraphs = hyphens.work.kept_paragraphs;
        planned.changes = hyphens.changes;
        planned.change_count = hyphens.change_count;
        /* Value identity of the immutable product environment. Shape/run keys,
         * candidates and paragraph inputs are compared independently by the store. */
        litryn_paragraph_optimizer_request oq = {
            .reuse = q->reuse,
            .local_edit = q->local_edit,
            .local_paragraph = q->local_paragraph,
            .local_count = across.from ? across.placed : q->local_count,
            .local_was = across.from ? across.placed : q->local_was,
            .hold = q->hold,
            .hold_paragraph = q->hold_paragraph,
            .hold_measure = q->hold_measure,
            .flow = q->frames ? &frames.flow : NULL,
            .line_oriented = frames.line_oriented,
            .observe_work = q->observe_optimizer,
            .observe_work_user = q->observe_optimizer_user,
            .reuse_composition_defaults = &defaults,
            .reuse_protrusion_tables = q->protrusion_tables,
            .reuse_verify = q->verify_reuse,
            /* The composition keeps a patch from the one the display it reads was made from. */
            .reuse_reach = litryn_text_display_composition(q->previous),
            .shaped = &planned,
            .reuse_identity = (const unsigned char *)reuse_identity,
            .reuse_identity_length = sizeof(reuse_identity),
            .hyphenation = hyphens.result,
            .linebreak = breaks.result,
            .max_inline_advance = q->measure,
            .resolve_font = q->resolve_font,
            .font_user = q->font_user,
            .shape = q->shape,
            .shape_user = q->shape_user,
            .discretionary_policy = policy.hyphenation || soft ? litryn_prose_hyphen : NULL,
            .start_aligned = !policy.justify,
            .justify_last = justifies_last(&policy),
            .spacing_policy = policy.justify ? scoped_spacing : NULL,
            .spacing_user = &context,
            .fitting = policy.protrusion ? scoped_fitting : NULL,
            .fitting_user = &context,
            .expansion_policy = scales ? scoped_expansion : NULL,
            .expansion_user = &context,
            .tracking_policy = spaces ? scoped_tracking : NULL,
            .tracking_user = &context,
            .desired = desired ? scoped_desired : NULL,
            .desired_user = &context,
            .scoring = paragraph_scoring(&policy)};
        const litryn_paragraph_interactive_options options = {
            .spacing_intrinsic = policy.justify ? scoped_spacing_intrinsic : NULL,
            .spacing_intrinsic_user = &context,
            /* Every paragraph prepares its breaks whose shaping crosses them (a space kerned with
             * the next letter, as Tinos kerns " W", " T", " Y" and " A"), ragged or justified
             * (scoped_spacing_intrinsic certifies a ragged paragraph's spaces as fixed): width
             * retirement discharges an exchange at such a break only through its prepared patch,
             * and without one restarts the search without retirement, which evaluates every such
             * break from every earlier start. */
            .reconstructed_spacing_intrinsic = scoped_spacing_intrinsic,
            .reconstructed_spacing_intrinsic_user = &context,
            .fitting_intrinsic = policy.protrusion ? scoped_fitting_intrinsic : NULL,
            .fitting_intrinsic_user = &context,
            .fitting_glyphs = context.margin_count != 0,
            .discretionary_intrinsic =
                policy.hyphenation || soft ? litryn_prose_hyphen_intrinsic : NULL,
            .expansion_intrinsic = scales ? scoped_expansion_intrinsic : NULL,
            .expansion_intrinsic_user = &context,
            .tracking_intrinsic = spaces ? scoped_tracking_intrinsic : NULL,
            .tracking_intrinsic_user = &context,
            .complete_traversal = q->reference_search};
        if (scoped)
        {
            frames.settings_count = items.paragraph_count;
            RUN(frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                               (void **)&frames.start_aligned));
            RUN(frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                               (void **)&frames.fitting));
            RUN(frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                               (void **)&frames.justify_last));
            RUN(frame_allocate(&frames, frames.settings_count, sizeof(*frames.scoring),
                               _Alignof(litryn_paragraph_scoring), (void **)&frames.scoring));
            for (size_t i = 0; i < frames.settings_count; ++i)
            {
                const litryn_composition_spec *p = paragraph_policy(&context, i);
                frames.start_aligned[i] = !p->justify;
                frames.justify_last[i] = justifies_last(p);
                frames.fitting[i] = p->protrusion;
                frames.scoring[i] = paragraph_scoring(p);
            }
            for (size_t i = 0; i < frames.settings_count; ++i)
            {
                frames.scoring[i].hyphenate_limit = hyphenate_limit(&context, i);
                RUN(hyphenate_zone(&context, i, &frames.scoring[i].hyphenate_zone));
                balance_across(&context, i, &frames.scoring[i]);
            }
            oq.paragraph_scoring = frames.scoring;
            oq.paragraph_start_aligned = frames.start_aligned;
            oq.paragraph_justify_last = frames.justify_last;
            oq.paragraph_fitting = frames.fitting;
            oq.settings_count = frames.settings_count;
        }
        if (shape.work.first_line_probes)
        {
            if (settled)
            {
                RUN(LITRYN_ERROR_INVALID_ARGUMENT); /* The second shaping chose every one. */
            }
            settled = true;
            /* The probes' first lines, chosen at their first measure (LANGUAGE §4), then
             * shaped again: the probe shaping and its analyses are what the second one patches. */
            litryn_paragraph_optimizer_request probe = oq;
            probe.reuse = NULL;
            probe.reuse_verify = false;
            probe.shaped = NULL;
            probe.observe_work = NULL;
            litryn_typesetting_view shaped;
            RUN(litryn_typesetting_get(shape.result, &shaped));
            for (size_t i = 0; i < styled_count; ++i)
            {
                styled[i] = !shaped.paragraphs[i].first_line_probe ? SIZE_MAX
                            : shaped.paragraphs[i].first_line_face_kept
                                ? LITRYN_PARAGRAPH_FIRST_LINE_HYPHENATED
                                : LITRYN_PARAGRAPH_FIRST_LINE_ASKED;
            }
            RUN(litryn_paragraph_optimizer_first_lines(a, &probe, &options, styled));
            for (size_t i = 0; i < styled_count; ++i)
            {
                const litryn_typesetting_paragraph *p = &shaped.paragraphs[i];
                if (!p->first_line_probe)
                {
                    styled[i] = p->first_line;
                    continue;
                }
                if (styled[i] < p->logical_start || styled[i] - p->logical_start > p->first_line)
                {
                    RUN(LITRYN_ERROR_INVALID_ARGUMENT); /* A break in its first segment. */
                }
                styled[i] -= p->logical_start;
            }
            r.first_line_probes = shape.work.first_line_probes;
            sq.previous = shape.result;
            shape = (litryn_typesetting_report){0};
            was_breaks = breaks.result;
            breaks = (litryn_linebreak_report){0};
            was_hyphens = hyphens.result;
            hyphens = (litryn_hyphenation_report){0};
            litryn_deallocate(a, hyphen_keys,
                              (hyphen_key_count ? hyphen_key_count : 1) * sizeof(litryn_u64),
                              _Alignof(litryn_u64));
            hyphen_keys = NULL;
            hyphen_key_count = 0;
            frame_destroy(&frames);
            frames = (frame_composition){.allocator = a, .request = q};
            litryn_deallocate(a, faces, face_capacity * sizeof(*faces),
                              _Alignof(litryn_prose_face_space));
            faces = NULL;
            face_count = face_capacity = 0;
            litryn_deallocate(a, margins, margin_capacity * sizeof(*margins),
                              _Alignof(litryn_prose_face_margins));
            margins = NULL;
            margin_count = margin_capacity = 0;
            context.margins = NULL;
            context.margin_count = 0;
            context.caps = false;
            context.cap_lines = NULL;
            context.cap_count = 0;
            context.faces = NULL;
            context.face_count = 0;
            goto shaping;
        }
        if (q->frames)
        {
            RUN(learn_turned(&frames, &oq, &options));
            turn_measures = frames.flow.cell_measures;
        }
        RUN(litryn_paragraph_optimizer_build_interactive(a, &oq, &options, &optimized));
        if (!optimized.result)
        {
            r.logical_start = optimized.line_start;
            if (optimized.outcome == LITRYN_PARAGRAPH_OPTIMIZER_TABLE_ROWS && q->frames &&
                optimized.paragraph < context.shaped.paragraph_count)
            {
                /* A table its repeated rows leave no room for, at its first row. */
                r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS;
                r.logical_start = context.shaped.paragraphs[optimized.paragraph].logical_start;
            }
            if (optimized.outcome == LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP && q->frames &&
                optimized.paragraph < context.shaped.paragraph_count)
            {
                /* An object at its column's edge moving lines beside a wrap, at the object. */
                r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR;
                r.logical_start = context.shaped.paragraphs[optimized.paragraph].logical_start;
            }
            goto cleanup;
        }
        r.flow_measure = optimized.flow_measure;
        if (q->hold && !optimized.held)
        {
            r.placement_stopped = true;
            goto cleanup;
        }
        litryn_paragraph_optimizer_view view;
        RUN(litryn_paragraph_optimizer_get(optimized.result, &view));
        for (size_t i = 0; q->frames && frames.caps && i < view.paragraph_count; ++i)
        {
            /* A paragraph shorter than its drop cap ends where the cap's last line would, as the
             * search placed it: its after-space grows by the lines it lacks. */
            const size_t pi = view.paragraphs[i].input_paragraph;
            const size_t cap = pi < frames.flow.cap_count ? frames.flow.cap_lines[pi] : 0;
            if (cap > view.paragraphs[i].line_count)
            {
                litryn_paragraph_block_space *space =
                    (litryn_paragraph_block_space *)frames.flow.spacing + pi;
                const litryn_layout_unit missing =
                    (litryn_layout_unit)(cap - view.paragraphs[i].line_count);
                const litryn_layout_unit pitch = frames.flow.cap_pitches[pi];
                if (pitch > (INT64_MAX - space->after) / missing)
                {
                    RUN(LITRYN_ERROR_LIMIT);
                }
                space->after += missing * pitch;
            }
        }
        selected_justification = view.justification;
        selected_expansion = view.expansion;
        selected_tracking = view.tracking;
        r.optimized = true;
        r.reuse_hits = optimized.reuse_hits;
        r.reuse_misses = optimized.reuse_misses;
        r.reuse_partner_hits = optimized.reuse_partner_hits;
        r.reuse_kept = optimized.reuse_kept;
        r.reuse_restacked = optimized.reuse_restacked;
        r.kept_spacing_lines = optimized.kept_spacing_lines;
        r.kept_expansion_lines = optimized.kept_expansion_lines;
        r.copied_paragraphs = optimized.copied_paragraphs;
        r.splice = optimized.splice;
        r.splice_count = optimized.splice_count;
        r.splice_was = optimized.splice_was;
        r.reuse_key_bytes = optimized.reuse_key_bytes;
        r.reuse_compare_bytes = optimized.reuse_compare_bytes;
        r.reuse_probes = optimized.reuse_probes;
        r.optimizer_states = optimized.work.states;
        r.optimizer_edges = optimized.work.edges;
        r.optimizer_certified = optimized.interactive.safe_edges;
        r.optimizer_exact = optimized.interactive.exact_edges;
        r.search_details[0] = optimized.interactive.fitting_index_clusters;
        r.search_details[1] = optimized.interactive.fitting_patch_clusters;
        r.search_details[2] = optimized.interactive.fitting_queries;
        r.search_details[3] = optimized.interactive.fitting_certified;
        r.search_details[4] = optimized.interactive.fitting_fallbacks;
        r.search_details[5] = optimized.interactive.fitting_byte_visits;
        r.search_details[6] = optimized.interactive.fitting_verifications;
        r.search_details[7] = optimized.interactive.prepared_boundaries;
        r.search_details[8] = optimized.interactive.compact_prefix_fallback_kind;
        r.search_details[9] = optimized.interactive.compact_prefix_fallback_spacing;
        r.search_details[10] = optimized.interactive.compact_prefix_fallback_bidi;
        r.search_details[11] = optimized.interactive.compact_prefix_fallback_join;
        r.search_details[12] = optimized.interactive.compact_prefix_fallback_floor_certificate;
        r.search_details[13] = optimized.interactive.compact_prefix_fallback_topology;
        r.search_details[14] = optimized.interactive.prepared_fallback_start;
        r.search_details[15] = optimized.interactive.prepared_fallback_spacing;
        r.search_details[16] = optimized.interactive.prepared_fallback_empty;
        r.search_details[17] = optimized.interactive.tracking_exact_fallback_edges;
        r.search_details[18] = optimized.interactive.bound_prunes;
        r.search_details[19] = optimized.interactive.prepared_reuse_edges;
        r.search_details[20] = optimized.interactive.compact_prefix_safe_edges;
        r.search_details[21] = optimized.interactive.ordinary_discretionary_search_calls;
        for (size_t i = 0; i < view.paragraph_count; ++i)
        {
            if (view.paragraphs[i].overflow > UINT64_MAX - r.total_overflow)
            {
                s = LITRYN_ERROR_LIMIT;
                goto cleanup;
            }
            r.total_overflow += view.paragraphs[i].overflow;
            const litryn_paragraph_optimizer_paragraph *p = &view.paragraphs[i];
            if (!p->beyond_tolerance)
            {
                continue;
            }
            ++r.tolerance_paragraphs;
            for (size_t k = p->first_line;
                 k < p->first_line + p->line_count && k < view.line_count &&
                 r.tolerance_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
                 ++k)
            {
                if (view.lines[k].tolerance == LITRYN_PARAGRAPH_BEYOND_TOLERANCE)
                {
                    r.tolerance_origins[r.tolerance_origin_count++] =
                        text_origin(&items, view.lines[k].selected.logical_start,
                                    view.lines[k].selected.visible_end);
                    break;
                }
            }
        }
        if (policy.hyphenation)
        {
            r.automatic_candidates = hyphens.work.candidates;
            r.provider_calls = hyphens.work.provider_calls;
            /* Every span the patterns could not hyphenate, a kept paragraph's too, and the runs
             * they form, each the unavailable spans of one paragraph with none available between
             * them, whose packs are alike absent from the release or alike not to be had; where
             * the first runs stand (warnings 4041 and 4042). */
            litryn_hyphenation_view found;
            RUN(litryn_hyphenation_get(hyphens.result, &found));
            bool open = false, unloaded = false;
            size_t run_start = 0;
            size_t run_end = 0;
            size_t found_at = 0;
            size_t last_paragraph = SIZE_MAX; /* The span before's. */
            for (size_t i = 0; i <= found.span_count; ++i)
            {
                litryn_hyphenation_span span_value = {0};
                const litryn_hyphenation_span *span = NULL;
                if (i < found.span_count)
                {
                    span_value = litryn_hyphenation_span_at(&found, &found_at, i);
                    span = &span_value;
                }
                bool missing = false;
#ifdef LITRYN_TEXT_LIANG
                if (span && !span->available && q->hyphenation)
                {
                    const char *language = NULL;
                    litryn_typography_text text = {0};
                    RUN(litryn_hyphenation_span_language(&found, span, &text));
                    RUN(litryn_typography_get_text(items.typography, text, &language));
                    missing = litryn_hyphenation_liang_registry_state(q->hyphenation, language,
                                                                      text.length) ==
                              LITRYN_HYPHENATION_LIANG_UNAVAILABLE;
                }
#endif
                const bool joins = span && !span->available && open && missing == unloaded &&
                                   span->paragraph == last_paragraph;
                if (open && !joins)
                {
                    size_t *const count =
                        unloaded ? &r.unloaded_origin_count : &r.unpatterned_origin_count;
                    if (*count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
                    {
                        (unloaded ? r.unloaded_origins : r.unpatterned_origins)[(*count)++] =
                            text_origin(&items, run_start, run_end);
                    }
                    open = false;
                }
                last_paragraph = span ? span->paragraph : SIZE_MAX;
                if (!span || span->available)
                {
                    continue;
                }
                ++r.unavailable_language_spans;
                if (!open)
                {
                    ++*(missing ? &r.unloaded_runs : &r.unpatterned_runs);
                    open = true;
                    unloaded = missing;
                    run_start = span->logical_start;
                }
                run_end = span->logical_start + span->logical_length;
            }
            for (size_t i = 0; i < view.paragraph_count; ++i)
            {
                r.automatic_breaks += view.paragraphs[i].automatic_hyphens;
            }
            r.work.stage[LITRYN_STAGE_LINE_BREAKS].walked += view.paragraph_count;
        }
    }
    else
#endif
    {
        RUN(litryn_line_compose_build(a, &cq, &compose));
        if (!compose.result)
        {
            goto cleanup;
        }
        RUN(litryn_justification_build(
            a,
            &(litryn_justification_request){
                .composition = compose.result,
                .start_aligned = !policy.justify,
                .justify_last = justifies_last(&policy),
                .policy = policy.present && policy.justify ? scoped_spacing : NULL,
                .policy_user = &context,
                .fitting = policy.protrusion ? scoped_fitting : NULL,
                .fitting_user = &context},
            &justify));
        if (!justify.result)
        {
            goto cleanup;
        }
        selected_justification = justify.result;
    }
    phase(q, &r, LITRYN_TEXT_LAYOUT_GEOMETRY);
    {
        /* Han text whose language names no region, set in a regional face by the stated default:
         * the runs it forms in their paragraphs, where the first ones stand (warning 4067). */
        litryn_typesetting_view set;
        RUN(litryn_typesetting_get(shape.result, &set));
        r.work.stage[LITRYN_STAGE_SHAPING].walked += set.run_count;
        for (size_t i = 0; i < set.run_count;)
        {
            if (!(set.runs[i].face.value & LITRYN_TYPESETTING_FACE_REGION_DEFAULT))
            {
                ++i;
                continue;
            }
            size_t end = i + 1;
            while (end < set.run_count && set.runs[end].paragraph == set.runs[i].paragraph &&
                   (set.runs[end].face.value & LITRYN_TYPESETTING_FACE_REGION_DEFAULT))
            {
                ++end;
            }
            if (r.regional_origin_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES)
            {
                r.regional_origins[r.regional_origin_count++] =
                    text_origin(&items, set.runs[i].logical_start,
                                set.runs[end - 1].logical_start + set.runs[end - 1].logical_length);
            }
            ++r.regional_runs;
            i = end;
        }
    }
    litryn_justification_view spacing_view;
    RUN(litryn_justification_get(selected_justification, &spacing_view));
    r.selected_lines = spacing_view.line_count;
    r.adjusted_spaces = litryn_justification_adjusted_spaces(selected_justification);
    litryn_justification_reader spacing_reader = {.view = &spacing_view};
    if (!selected_expansion)
    {
        RUN(litryn_font_expansion_build_selected(
            a,
            &(litryn_font_expansion_request){.justification = selected_justification,
                                             .policy = scales ? scoped_expansion : NULL,
                                             .policy_user = &context},
            NULL, 0, &expand));
        if (!expand.result)
        {
            goto cleanup;
        }
        selected_expansion = expand.result;
    }
    if (!selected_tracking)
    {
        RUN(litryn_tracking_build_selected(
            a,
            &(litryn_tracking_request){.expansion = selected_expansion,
                                       .policy = spaces ? scoped_tracking : NULL,
                                       .policy_user = &context},
            NULL, 0, &track));
        if (!track.result)
        {
            goto cleanup;
        }
        selected_tracking = track.result;
    }
    litryn_tracking_view tracking_view;
    RUN(litryn_tracking_get(selected_tracking, &tracking_view));
    r.expanded_fragments = litryn_font_expansion_expanded_fragments(selected_expansion);
    for (size_t i = 0; i < tracking_view.adjustment_count; ++i)
    {
        r.tracked_pairs += tracking_view.adjustments[i].advance_delta != 0;
    }
    for (size_t i = 0; i < tracking_view.line_count; ++i)
    {
        r.overfull_lines += tracking_view.lines[i].overfull;
    }
    r.work.stage[LITRYN_STAGE_COMPOSER].walked +=
        tracking_view.adjustment_count + tracking_view.line_count;
    const litryn_margin_protrusion_request pq = {.tracking = selected_tracking,
                                                 .policy =
                                                     policy.protrusion ? scoped_protrusion : NULL,
                                                 .policy_user = &context,
                                                 .previous = was_protrusion};
    RUN(litryn_margin_protrusion_build(line_allocator, &pq, &protrude));
    if (!protrude.result)
    {
        goto cleanup;
    }
    if (q->verify_reuse && protrude.work.carried_lines)
    {
        /* The oracle: built without the carried lines, every record the same. */
        litryn_margin_protrusion_request cold = pq;
        cold.previous = NULL;
        litryn_margin_protrusion_report fresh = {0};
        RUN(litryn_margin_protrusion_build(a, &cold, &fresh));
        const bool equal = litryn_margin_protrusion_equal(protrude.result, fresh.result);
        litryn_margin_protrusion_destroy(fresh.result);
        if (!equal)
        {
            RUN(LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    litryn_margin_protrusion_view protrusion_view;
    RUN(litryn_margin_protrusion_get(protrude.result, &protrusion_view));
    litryn_typesetting_view shaped_view;
    litryn_line_compose_view composed_view;
    RUN(litryn_typesetting_get(shape.result, &shaped_view));
    RUN(litryn_line_compose_get(spacing_view.composition, &composed_view));
    litryn_line_compose_line_reader composed_lines = litryn_line_compose_lines_read(&composed_view);
    r.work.stage[LITRYN_STAGE_LINE_GEOMETRY].walked += protrusion_view.adjustment_count;
    for (size_t i = 0; i < protrusion_view.adjustment_count; ++i)
    {
        const litryn_margin_protrusion_adjustment av =
            litryn_margin_protrusion_adjustment_at(&protrusion_view, i);
        const litryn_margin_protrusion_adjustment *adjustment = &av;
        const bool rtl =
            (shaped_view
                 .paragraphs[litryn_line_compose_read_paragraph(&composed_lines, adjustment->line)]
                 .base_level &
             1u) != 0;
        const bool aligned =
            litryn_justification_line_at(&spacing_reader, adjustment->line).optical_justify ||
            (rtl == (adjustment->side == LITRYN_MARGIN_PROTRUSION_RIGHT));
        r.optical_edges += aligned && adjustment->amount != 0;
    }
    litryn_line_geometry_request lq = {protrude.result, q->metrics,    q->metrics_user,
                                       q->strut,        q->strut_user, was_geometry};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        lq.strut = frame_strut;
        lq.strut_user = &frames;
    }
#endif
    RUN(litryn_line_geometry_build(line_allocator, &lq, &lines));
    if (!lines.result)
    {
        goto cleanup;
    }
    r.geometry_carried_lines = lines.work.carried_lines;
    if (q->verify_reuse && lines.work.carried_lines)
    {
        /* The oracle: built without the carried paragraphs, every record the same. */
        litryn_line_geometry_request cold = lq;
        cold.previous = NULL;
        litryn_line_geometry_report fresh = {0};
        RUN(litryn_line_geometry_build(a, &cold, &fresh));
        const bool equal = litryn_line_geometry_equal(lines.result, fresh.result);
        litryn_line_geometry_destroy(fresh.result);
        if (!equal)
        {
            RUN(LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    litryn_block_layout_request bq = {lines.result, q->spacing, q->spacing_user};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        bq.spacing = frame_spacing;
        bq.spacing_user = &frames;
    }
#endif
    RUN(litryn_block_layout_build(a, &bq, &blocks));
    if (!blocks.result)
    {
        goto cleanup;
    }
    litryn_block_layout_view block_view;
    RUN(litryn_block_layout_get(blocks.result, &block_view));
    if (block_view.line_count > limits.lines)
    {
        s = LITRYN_ERROR_LIMIT;
        goto cleanup;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        litryn_paragraph_optimizer_view selected;
        RUN(litryn_paragraph_optimizer_get(optimized.result, &selected));
        if (selected.line_count != block_view.line_count)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto cleanup;
        }
        frames.position_count = selected.line_count;
        RUN(frame_allocate(&frames, frames.position_count, sizeof(*frames.positions),
                           _Alignof(litryn_publishing_flow_position), (void **)&frames.positions));
        /* With footnotes the areas are columns after the thread's, the virtual suffix after
         * both (litryn_publishing_flow_plan.areas). */
        /* With spans the regions composition made (selected.regions), else the frames'. */
        const size_t thread = selected.bands ? selected.region_count : frames.flow.region_count;
        for (size_t i = 0; i < selected.line_count; ++i)
        {
            const litryn_paragraph_flow_line *line = &selected.lines[i].flow;
            const size_t column = line->area               ? thread + line->area - 1
                                  : line->region >= thread ? thread + selected.area_count
                                                           : line->region;
            /* A note line is placed below its area's gap. */
            frames.positions[i] = (litryn_publishing_flow_position){
                .column = frames.flow.note_count ? column : line->region,
                .block_start = line->block_start + (line->area ? frames.flow.note_gap : 0),
                .lane = line->lane};
        }
        if (frames.flow.note_count)
        {
            RUN(frame_notes_plan(&frames, &selected));
        }
        /* Beside a wrap, a note area takes none: a wrap reaching below the
         * top of its column's area, the gap included, refuses the notes there, at the text of the
         * area's first note line (a label is generated). */
        for (size_t k = 0; k < selected.area_count && (frames.flow.wrap_count || frames.rooms); ++k)
        {
            const size_t region = selected.areas[k].region;
            if (region >= frames.flow.region_count)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                goto cleanup;
            }
            const litryn_layout_unit extent = frames.flow.regions[region].extent;
            const litryn_layout_unit top = extent - selected.areas[k].height - frames.flow.note_gap;
            bool reached = false;
            for (size_t w = 0; w < frames.flow.wrap_count; ++w)
            {
                const litryn_paragraph_wrap *block = &frames.flow.wraps[w];
                reached |= block->region == region && block->bottom > top && block->top < extent;
            }
            if (!reached && frames.rooms && frames.rooms[region].wrap_count)
            {
                litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
                size_t rooms = 0;
                RUN(frame_room(&frames, region, top, extent - top, room, &rooms));
                reached =
                    rooms != 1 || room[0] != 0 || room[1] != frames.flow.regions[region].measure;
            }
            if (reached)
            {
                size_t at = SIZE_MAX;
                for (size_t i = 0; i < selected.line_count && at == SIZE_MAX; ++i)
                {
                    const litryn_paragraph_flow_line *line = &selected.lines[i].flow;
                    if (line->area == k + 1 && line->above + line->below > 0)
                    {
                        at = selected.lines[i].selected.logical_start;
                    }
                }
                r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES;
                r.logical_start = at == SIZE_MAX ? 0 : at;
                goto cleanup;
            }
        }
        if (q->placements)
        {
            RUN(litryn_vector_reserve(q->placements, selected.paragraph_count));
            for (size_t i = 0; i < selected.paragraph_count; ++i)
            {
                const litryn_text_layout_placement placement = {
                    .floor = selected.paragraphs[i].start_region_floor,
                    .cause = selected.paragraphs[i].floor_cause,
                    .reason = (unsigned)selected.paragraphs[i].floor_reason};
                RUN(litryn_vector_append(q->placements, &placement, 1));
            }
        }
        if (frames.flow.keep_count)
        {
            if (selected.paragraph_count != frames.paragraphs)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                goto cleanup;
            }
            RUN(frame_allocate(&frames, frames.paragraphs, sizeof(size_t), _Alignof(size_t),
                               (void **)&frames.start_regions));
            for (size_t i = 0; i < frames.paragraphs; ++i)
            {
                frames.start_regions[i] = selected.paragraphs[i].start_region_floor;
            }
        }
        /* With spans, the regions composition made, each band's frame by its graph index. */
        if (selected.bands)
        {
            frames.region_total = selected.region_count;
            RUN(frame_allocate(&frames, frames.region_total, sizeof(*frames.regions),
                               _Alignof(litryn_publishing_flow_region), (void **)&frames.regions));
            litryn_publishing_view model;
            RUN(litryn_publishing_get(q->frames->publishing, &model));
            size_t frame = model.stories[q->frames->story].first_frame;
            size_t ordinal = 0;
            for (size_t i = 0; i < selected.region_count; ++i)
            {
                const litryn_paragraph_band *band = &selected.bands[i];
                while (frame != SIZE_MAX && ordinal < band->frame)
                {
                    frame = model.frames[frame].next;
                    ++ordinal;
                }
                if (frame == SIZE_MAX || ordinal != band->frame)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    goto cleanup;
                }
                frames.regions[i] = (litryn_publishing_flow_region){
                    .frame = frame,
                    .first_column = band->first_column,
                    .columns = band->columns,
                    .from_right = band->columns > 1 && band->first_column > 0,
                    .measure = selected.regions[i].measure,
                    .top = band->top,
                    .extent = selected.regions[i].extent};
            }
        }
        const litryn_publishing_flow_plan plan = {
            .positions = frames.positions,
            .line_count = frames.position_count,
            .break_before = frames.flow.break_before,
            .break_count = frames.flow.break_count,
            .start_regions = frames.start_regions,
            .start_region_count = frames.start_regions ? frames.paragraphs : 0,
            .keeps = q->frames->keeps,
            .keep_count = q->frames->keep_count,
            .indents = q->frames->indents,
            .hanging_ends = q->frames->hanging_ends,
            .indent_count = q->frames->indent_count,
            .cap_lines = frames.flow.cap_lines,
            .cap_widths = frames.flow.cap_widths,
            .cap_pitches = frames.flow.cap_pitches,
            .cap_count = frames.flow.cap_count,
            .line_indents = q->frames->line_indents,
            .kept_before = frames.flow.kept_before,
            .opens_page = q->frames->opens_page,
            .cells = q->frames->cells,
            .row_heights = q->frames->row_heights,
            .table_spaces = q->frames->table_spaces,
            .row_roles = q->frames->row_roles,
            .row_spans = q->frames->row_spans,
            .cell_measures = frames.flow.cell_measures,
            .anchors = frames.flow.anchors,
            .anchor_count = frames.flow.anchor_count,
            .balance = {.first_column = selected.balance.first_region,
                        .column_count = selected.balance.region_count,
                        .extent = selected.balance.extent},
            .splits = frames.splits,
            .split_count = frames.splits ? frames.paragraphs : 0,
            .regions = frames.regions,
            .region_count = frames.regions ? frames.region_total : 0,
            .span_columns = frames.regions ? frames.flow.span_columns : NULL,
            .span_count = frames.regions ? frames.flow.span_count : 0,
            .grid_align = frames.flow.grid_align,
            .grid_count = frames.flow.grid_count,
            .grid_tolerance = frames.flow.grid_tolerance,

            .areas = frames.areas,
            .area_count = frames.area_count,
            .note_gap = frames.flow.note_gap,
            .note_mark_lines = frames.note_mark_lines,
            .note_starts = frames.note_starts,
            .note_count = frames.note_mark_lines ? frames.flow.note_count : 0,
            .note_paragraph = frames.note_paragraph,
            .first_metrics = frames.first_metrics,
            .first_floors = frames.flow.first_floors};
        litryn_publishing_flow_request flow_request = {.publishing = q->frames->publishing,
                                                       .story = q->frames->story,
                                                       .layout = blocks.result,
                                                       .plan = &plan,
                                                       .wraps_ignored = q->frames->wraps_ignored};
        /* Every paragraph but the edited ones restored as the plan store's last generation
         * placed them, whose flow is kept: placing them again takes that flow's placement. */
        if (q->local_edit && optimized.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was &&
            was_carried && was_carried->flow && was_carried->flow_generation == plan_was)
        {
            flow_request.previous = was_carried->flow;
            flow_request.changed = q->local_paragraph;
            flow_request.changed_count = optimized.splice_count;
            flow_request.changed_was = optimized.splice_was;
        }
        /* With a plan store the flow is kept in its allocator for the next layout to take from. */
        RUN(litryn_publishing_flow_build(line_allocator, &flow_request, &frame_flow));
        flow_generation = litryn_paragraph_reuse_generation(q->reuse);
        litryn_publishing_flow_view view;
        RUN(litryn_publishing_flow_get(frame_flow, &view));
        r.flow_taken_paragraphs = view.taken_paragraphs;
        if (q->verify_reuse && view.taken_paragraphs)
        {
            /* The oracle: placed whole, every line, column and cursor the same. */
            flow_request.previous = NULL;
            litryn_publishing_flow_result *cold = NULL;
            RUN(litryn_publishing_flow_build(a, &flow_request, &cold));
            const bool equal = litryn_publishing_flow_equal(frame_flow, cold);
            litryn_publishing_flow_destroy(cold);
            if (!equal)
            {
                RUN(LITRYN_ERROR_INVALID_ARGUMENT);
            }
        }
        RUN(aligned_frames(q->frames, &frames.flow, &selected, &view, &r));
        if (r.refusal)
        {
            goto cleanup;
        }
        if (context.optical)
        {
            RUN(optical_placement(optical, &frames, &composed_view, &view, &r));
            if (optical->retry)
            {
                goto cleanup;
            }
        }
        r.overset = view.overset;
        r.placed_lines = view.placed_lines;
        r.grown = view.grown;
        if (view.overset)
        {
            /* The first unplaced line: the text's (the notes' lines follow every text line). */
            size_t first = 0;
            while (first < view.line_count && view.lines[first].column != SIZE_MAX)
            {
                ++first;
            }
            /* At the start of the paragraph holding it. */
            for (size_t k = 0; k < selected.paragraph_count && r.overset_start == SIZE_MAX; ++k)
            {
                const litryn_paragraph_optimizer_paragraph *p = &selected.paragraphs[k];
                if (first >= p->first_line && first - p->first_line < p->line_count &&
                    p->input_paragraph < context.shaped.paragraph_count)
                {
                    r.overset_start = context.shaped.paragraphs[p->input_paragraph].logical_start;
                }
            }
        }
        /* The last frame holding a line: with footnotes a carry may go past the text's. */
        for (size_t i = view.line_count; i > 0; --i)
        {
            if (view.lines[i - 1].column != SIZE_MAX)
            {
                const size_t frame = view.columns[view.lines[i - 1].column].box.frame;
                r.last_frame =
                    r.last_frame == SIZE_MAX || frame > r.last_frame ? frame : r.last_frame;
                if (!frames.note_mark_lines || i - 1 < frames.note_starts[0])
                {
                    break;
                }
            }
        }
        if (view.overset)
        {
            /* The text's lines come first, each column's in order. */
            size_t text = view.line_count;
            if (frames.note_mark_lines && frames.note_starts[0] < text)
            {
                text = frames.note_starts[0];
            }
            size_t last = SIZE_MAX;
            for (size_t i = text; i > 0; --i)
            {
                const size_t column = view.lines[i - 1].column;
                if (column == SIZE_MAX)
                {
                    continue;
                }
                if (last == SIZE_MAX)
                {
                    last = column;
                }
                else if (column != last)
                {
                    r.before_carried_frame = view.columns[column].box.frame;
                    break;
                }
            }
        }
        if (q->placed && !q->placed(q->placed_user, &r))
        {
            r.placement_stopped = true;
            goto cleanup;
        }
    }
    else
#endif
    {
        /* Bound nominal empty-page stepping before pagination allocates or walks it. */
        if ((litryn_u64)(block_view.block_extent / q->page_extent) +
                (block_view.block_extent % q->page_extent != 0 ? 1U : 0U) >
            limits.pages)
        {
            s = LITRYN_ERROR_LIMIT;
            goto cleanup;
        }
        RUN(litryn_pagination_build(a, &(litryn_pagination_request){blocks.result, q->page_extent},
                                    &pages));
        r.placed_lines = block_view.line_count;
    }
    /* Where each paragraph's unjustified lines sit: a placement is its own, never inherited. A
     * justified paragraph's justified lines fill their measure; its others take the placement.
     * A caption's one line, where it has one, sits by its figure's (LANGUAGE §8): its 1 + that
     * placement above the two bits of its own (litryn_glyph_geometry_request.placements), decided
     * where each line is placed, after composition. */
    for (size_t i = 0; i < items.paragraph_count && !placements; ++i)
    {
        const litryn_composition_spec *policy_at = paragraph_policy(&context, i);
        if (line_placement(&context, policy_at, i) || items.paragraphs[i].lone_placement)
        {
            RUN(litryn_allocate(a, items.paragraph_count, 1, (void **)&placements));
            memset(placements, 0, items.paragraph_count);
            placement_bytes = items.paragraph_count;
        }
    }
    for (size_t i = 0; placements && i < items.paragraph_count; ++i)
    {
        const litryn_composition_spec *policy_at = paragraph_policy(&context, i);
        placements[i] = (unsigned char)(line_placement(&context, policy_at, i) |
                                        items.paragraphs[i].lone_placement << 2);
    }
    /* What any context of the story draws: a decoration, colour or stroke none has gives no span,
     * and the walk over the story that finds spans is not made for it. */
    const context_draws drawn = context_drawing(items.typography);
    /* Decorations and the display request come first: with plan identities, a signer reads them
     * as geometry places each page, and a page matching the story's last display is taken from it
     * instead of built. */
    {
        static const litryn_u32 kinds[STRIKE_KINDS] = {
            LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE, LITRYN_TYPOGRAPHY_OVERLINE};
        litryn_text_display_strike *spans[STRIKE_KINDS] = {0};
        size_t counts[STRIKE_KINDS] = {0};
        if (drawn.decorations & (kinds[0] | kinds[1] | kinds[2]))
        {
            RUN(strike_intervals(a, &items, kinds, spans, counts));
        }
        strikes = spans[0];
        strike_count = counts[0];
        underlines = spans[1];
        underline_count = counts[1];
        overlines = spans[2];
        overline_count = counts[2];
    }
    RUN(cap_colors(a, &items, shape.result, &cap_colored, &cap_colored_count));
    if (drawn.colored || cap_colored_count)
    {
        RUN(color_intervals(a, &items, cap_colored, cap_colored_count, &colors, &color_count));
    }
    {
        /* By litryn_text_rule_kind: strike, underline, overline. */
        static const litryn_u32 kinds[3] = {LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE,
                                            LITRYN_TYPOGRAPHY_OVERLINE};
        for (size_t k = 0; k < 3; ++k)
        {
            if (drawn.decorations & kinds[k])
            {
                RUN(line_intervals(a, &items, kinds[k], &lines_drawn[k], &line_count[k]));
            }
        }
    }
    if (drawn.stroked)
    {
        RUN(stroke_intervals(a, &items, &strokes, &stroke_count));
    }
    /* Geometry asks the signer about reuse before display capture. */
    dq = (litryn_text_display_request){
        .verify = q->verify_reuse,
        .resources = q->resources,
        .resource_namespace = q->resource_namespace,
        .publication = q->publication,
        .inline_measure = q->frames ? 0 : q->measure,
        .limits = q->limits,
        .page = q->page,
        .strikes = strikes,
        .strike_count = strike_count,
        .underlines = underlines,
        .overlines = overlines,
        .underline_count = underline_count,
        .overline_count = overline_count,
        .rule_lines = {lines_drawn[0], lines_drawn[1], lines_drawn[2]},
        .rule_line_counts = {line_count[0], line_count[1], line_count[2]},
        .colors = colors,
        .color_count = color_count,
        .strokes = strokes,
        .stroke_count = stroke_count,
        .gradients = litryn_typography_gradient_at(items.typography, 1),
        .gradient_count = litryn_typography_gradient_count(items.typography),
        .stops = litryn_typography_stop_lists(items.typography)};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->reuse && optimized.result)
    {
        litryn_paragraph_optimizer_view selected;
        RUN(litryn_paragraph_optimizer_get(optimized.result, &selected));
        bool ordered = selected.paragraph_count > 0;
        for (size_t i = 0; i < selected.paragraph_count; ++i)
        {
            ordered &= selected.paragraphs[i].input_paragraph == i;
        }
        if (ordered)
        {
            identity_count = selected.paragraph_count;
            RUN(litryn_allocate(a, identity_count * sizeof(litryn_u64), _Alignof(litryn_u64),
                                (void **)&identities));
            RUN(litryn_allocate(a, identity_count * sizeof(size_t), _Alignof(size_t),
                                (void **)&first_lines));
            for (size_t i = 0; i < identity_count; ++i)
            {
                identities[i] = selected.paragraphs[i].identity;
                first_lines[i] = SIZE_MAX;
            }
            litryn_line_compose_line_reader paragraph_lines =
                litryn_line_compose_lines_read(&composed_view);
            for (size_t i = composed_view.line_count; i > 0; --i)
            {
                const size_t par = litryn_line_compose_read_paragraph(&paragraph_lines, i - 1);
                if (par < identity_count)
                {
                    first_lines[par] = i - 1;
                }
            }
            dq.paragraph_identities = identities;
            dq.paragraph_identity_count = identity_count;
            dq.previous = q->previous;
            dq.plan_generation = litryn_paragraph_reuse_generation(q->reuse);
            /* A page holding notes' bodies is matched by its records: a body's logical place
             * moves with the edit while its source stands. */
            if (q->local_edit && optimized.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was &&
                !frames.flow.note_count)
            {
                display_local = (litryn_text_display_local){.paragraph = q->local_paragraph,
                                                            .count = optimized.splice_count,
                                                            .lines = optimized.splice_lines,
                                                            .lines_was = optimized.splice_lines_was,
                                                            .edited = q->local_count,
                                                            .plan_generation = plan_was};
                /* Across a generation no display read: its lines in the one before. */
                if (across.from)
                {
                    display_local.plan_generation = across.from;
                    display_local.lines_was =
                        display_local.lines_was + across.lines_was >= across.lines
                            ? display_local.lines_was + across.lines_was - across.lines
                            : SIZE_MAX;
                }
                dq.local = display_local.lines_was != SIZE_MAX ? &display_local : NULL;
            }
            dq.records = q->records;
            size_t page_total = 0;
            if (frame_flow)
            {
                litryn_publishing_flow_view placed_flow;
                litryn_publishing_view placed_model;
                RUN(litryn_publishing_flow_get(frame_flow, &placed_flow));
                RUN(litryn_publishing_get(placed_flow.publishing, &placed_model));
                page_total = placed_model.page_count;
            }
            else
            {
                litryn_pagination_view paged;
                RUN(litryn_pagination_get(pages.result, &paged));
                page_total = paged.page_count;
            }
            RUN(litryn_text_display_signer_create(a, &dq, first_lines, frame_flow, page_total,
                                                  &signer));
        }
    }
#endif
    const unsigned char *cap_lines = NULL;
    const litryn_layout_unit *cap_widths = NULL;
    const litryn_layout_unit *cap_pitches = NULL;
    size_t cap_count = 0;
#ifdef LITRYN_TEXT_OPTIMIZER
    cap_lines = frames.flow.cap_lines;
    cap_widths = frames.flow.cap_widths;
    cap_pitches = frames.flow.cap_pitches;
    cap_count = frames.flow.cap_count;
#endif
    dq.exact_pages = q->exact_pages;
    dq.exact_set = q->exact_set;
    dq.exact_from = q->exact_from;
    dq.exact_prefix = q->exact_prefix;
    dq.asked_from = q->asked_from;
    dq.asked_end = q->asked_end;
    dq.exact_pending = q->exact_pending;
    dq.exact_sources = q->exact_sources;
    dq.exact_source_count = q->exact_source_count;
    dq.sources_read_later = q->sources_read_later;
    dq.note_paragraph = frames.note_paragraph < frames.paragraphs ? frames.note_paragraph : 0;
    litryn_glyph_geometry_request geometry_request = {
        .reuse = signer ? litryn_text_display_sign_page : NULL,
        .reuse_line = signer ? litryn_text_display_sign_line : NULL,
        .take = signer ? litryn_text_display_take_page : NULL,
        .took = signer ? litryn_text_display_took_page : NULL,
        .defer = litryn_text_display_signer_defers(signer) ? litryn_text_display_defer_page : NULL,
        .late =
            litryn_text_display_signer_defers(signer) ? litryn_text_display_sign_deferred : NULL,
        .reuse_user = signer,
        .verify_take = q->verify_reuse,
        /* Pages past those the capture makes exact are left pending (PUBLISHING "Pending
         * pages"); the continuation builds them. */
        .stop = q->exact_pages ? litryn_text_display_stop : NULL,
        .stop_user = &dq,
        .pagination = pages.result,
        .flow = frame_flow,
        /* Start alignment follows the paragraph's direction with or without a record. */
        .logical_start = true,
        .placements = placements,
        .placement_count = placements ? items.paragraph_count : 0,
        .cap_lines = cap_lines,
        .cap_widths = cap_widths,
        .cap_pitches = cap_pitches,
        .cap_count = cap_count,
        .cell_measures = turn_measures};
    geometry_frames(&geometry_request, q);
    RUN(litryn_glyph_geometry_build(a, &geometry_request, &glyphs));
    litryn_glyph_geometry_view glyph_view;
    RUN(litryn_glyph_geometry_get(glyphs.result, &glyph_view));
    r.line_usage_count = glyph_view.line_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES
                             ? glyph_view.line_count
                             : LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
    for (size_t i = 0; i < r.line_usage_count; ++i)
    {
        const litryn_glyph_geometry_line *g = &glyph_view.lines[i];
        const litryn_justification_line j_line =
            litryn_justification_line_at(&spacing_reader, g->composition_line);
        const litryn_justification_line *j = &j_line;
        const litryn_tracking_line *t = &tracking_view.lines[g->composition_line];
        r.line_usage[i] = (litryn_composition_line_usage){
            .line = i,
            .page = g->page,
            .body =
                litryn_line_compose_line_at(&composed_view, g->composition_line).max_inline_advance,
            .target = j->target_advance,
            .logical = g->logical_inline_advance,
            .optical = g->optical_inline_advance,
            .residual = j->target_advance - g->logical_inline_advance,
            .origin = g->inline_origin,
            .left = g->left_protrusion,
            .right = g->right_protrusion,
            .flags = (j->justified ? 1u : 0u) | (j->optically_fitted ? 2u : 0u) |
                     (j->optical_justify ? 4u : 0u) | (t->overfull ? 8u : 0u)};
    }
    phase(q, &r, LITRYN_TEXT_LAYOUT_CAPTURE);
    dq.geometry = glyphs.result;
    dq.signer = signer;
    if (signer)
    {
        RUN(litryn_text_display_sign_built(signer, glyphs.result));
    }
    RUN(litryn_text_display_capture(a, &dq, &r.display));
    {
        litryn_text_display_view captured;
        RUN(litryn_text_display_get(r.display, &captured));
        r.matched_pages = captured.matched_pages;
        r.matched_lines = captured.matched_lines;
#ifdef LITRYN_TEXT_OPTIMIZER
        if (q->keep_continuation && q->reuse && signer &&
            captured.exact_pages < captured.page_count)
        {
            RUN(litryn_allocate(a, sizeof(*continued), _Alignof(litryn_text_layout_continuation),
                                (void **)&continued));
            *continued = (litryn_text_layout_continuation){
                .allocator = a,
                .dq = dq,
                .geometry = geometry_request,
                .local = display_local,
                .story = q->frames ? q->frames->story : 0,
                .shaping = shape.result,
                .glyphs = glyphs.result,
                .flow = frame_flow,
                .pages = pages.result,
                .blocks = blocks.result,
                .lines = lines.result,
                .track = track.result,
                .expand = expand.result,
                .justify = justify.result,
                .compose = compose.result,
                .signer = signer,
                .identities = identities,
                .first_lines = first_lines,
                .identity_count = identity_count,
                .placements = placements,
                .placement_bytes = placement_bytes,
                .strikes = strikes,
                .underlines = underlines,
                .overlines = overlines,
                .strike_count = strike_count,
                .underline_count = underline_count,
                .overline_count = overline_count,
                .colors = colors,
                .color_count = color_count,
                .cap_colored = cap_colored,
                .cap_colored_count = cap_colored_count,
                .lines_drawn = {lines_drawn[0], lines_drawn[1], lines_drawn[2]},
                .line_count = {line_count[0], line_count[1], line_count[2]},
                .strokes = strokes,
                .stroke_count = stroke_count,
                .frames = frames,
                .standing = standing,
                .optimized = optimized.result};
            continued->dq.local = dq.local ? &continued->local : NULL;
            (void)litryn_text_display_signer_rebind(signer, &continued->dq, NULL);
            glyphs.result = NULL;
            pages.result = NULL;
            blocks.result = NULL;
            track.result = NULL;
            expand.result = NULL;
            justify.result = NULL;
            compose.result = NULL;
            signer = NULL;
            identities = NULL;
            first_lines = NULL;
            identity_count = 0;
            placements = NULL;
            placement_bytes = 0;
            strikes = underlines = overlines = NULL;
            strike_count = underline_count = overline_count = 0;
            colors = NULL;
            color_count = 0;
            cap_colored = NULL;
            cap_colored_count = 0;
            for (size_t k = 0; k < 3; ++k)
            {
                lines_drawn[k] = NULL;
                line_count[k] = 0;
            }
            strokes = NULL;
            stroke_count = 0;
            frames = (frame_composition){.allocator = a, .request = q};
            standing = (standing_request){0};
            optimized.result = NULL;
        }
#endif
    }
    phase(q, &r, LITRYN_TEXT_LAYOUT_READY);
cleanup:
    count_stages(&r, &shape, &breaks, &protrude, &lines, &blocks, frame_flow, &glyphs);
#ifdef LITRYN_TEXT_OPTIMIZER
    count_composer(&r, &hyphens, &optimized);
#endif
    litryn_deallocate(a, styled, styled_count * sizeof(size_t), _Alignof(size_t));
    litryn_text_display_signer_destroy(signer);
    litryn_deallocate(a, faces, face_capacity * sizeof(*faces), _Alignof(litryn_prose_face_space));
    litryn_deallocate(a, margins, margin_capacity * sizeof(*margins),
                      _Alignof(litryn_prose_face_margins));
    litryn_deallocate(a, identities, identity_count * sizeof(litryn_u64), _Alignof(litryn_u64));
    litryn_deallocate(a, first_lines, identity_count * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, placements, placement_bytes, 1);
    litryn_deallocate(a, strikes, strike_count * sizeof(*strikes),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, underlines, underline_count * sizeof(*underlines),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, overlines, overline_count * sizeof(*overlines),
                      _Alignof(litryn_text_display_strike));
    litryn_deallocate(a, colors, color_count * sizeof(*colors),
                      _Alignof(litryn_text_display_color));
    litryn_deallocate(a, cap_colored, cap_colored_count * sizeof(*cap_colored),
                      _Alignof(cap_color));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_deallocate(a, lines_drawn[k], line_count[k] * sizeof(*lines_drawn[k]),
                          _Alignof(litryn_text_display_line));
    }
    litryn_deallocate(a, strokes, stroke_count * sizeof(*strokes),
                      _Alignof(litryn_text_display_line));
    r.total_shaper_calls = counter.calls;
    r.shaping = shape;
    r.shaping.result = NULL;
    r.composition = compose;
    r.composition.result = NULL;
    litryn_glyph_geometry_destroy(glyphs.result);
    litryn_pagination_destroy(pages.result);
    litryn_block_layout_destroy(blocks.result);
#ifdef LITRYN_TEXT_OPTIMIZER
    /* This layout's line records replace the last ones in the store, when there are some. */
    if (s == LITRYN_OK && q->reuse && protrude.result)
    {
        carried_lines *c = carried.state;
        if (!c && litryn_allocate(line_allocator, sizeof(*c), _Alignof(carried_lines),
                                  (void **)&c) == LITRYN_OK)
        {
            *c = (carried_lines){.allocator = line_allocator};
        }
        if (c)
        {
            litryn_line_geometry_destroy(c->geometry);
            litryn_margin_protrusion_destroy(c->protrusion);
            litryn_publishing_flow_destroy(c->flow);
            c->protrusion = protrude.result;
            protrude.result = NULL;
            c->geometry = lines.result;
            lines.result = NULL;
            c->flow = frame_flow;
            c->flow_generation = flow_generation;
            frame_flow = NULL;
            carried = (litryn_paragraph_reuse_lines){c, carried_destroy};
        }
    }
    /* A continuation reads the lines and flow the store now holds: it needs them kept. */
    const bool lines_kept =
        s == LITRYN_OK && q->reuse && !protrude.result && !lines.result && !frame_flow;
    if (q->reuse)
    {
        litryn_paragraph_reuse_keep_lines(q->reuse, carried);
    }
    else if (carried.destroy)
    {
        carried.destroy(carried.state);
    }
#endif
    litryn_publishing_flow_destroy(frame_flow);
    litryn_line_geometry_destroy(lines.result);
    litryn_margin_protrusion_destroy(protrude.result);
    litryn_tracking_destroy(track.result);
    litryn_font_expansion_destroy(expand.result);
    litryn_justification_destroy(justify.result);
    litryn_line_compose_destroy(compose.result);
#ifdef LITRYN_TEXT_OPTIMIZER
    frame_destroy(&frames);
    standing_destroy(a, &standing);
    litryn_paragraph_optimizer_destroy(optimized.result);
#endif
    /* Kept even when a later stage fails: it is the shaping of these inputs, which it records,
     * with their analysis (or, when that failed, the earlier one, which no patch will accept). */
#ifdef LITRYN_TEXT_LIANG
    litryn_hyphenation_liang_exceptions_destroy(exceptions);
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    if (hyphen_keys)
    {
        litryn_deallocate(a, hyphen_keys,
                          (hyphen_key_count ? hyphen_key_count : 1) * sizeof(litryn_u64),
                          _Alignof(litryn_u64));
    }
    if (q->reuse && shape.result && !mismatch)
    {
        /* An analysis that failed leaves the earlier one, which no patch will accept. */
        const litryn_paragraph_reuse_shaping kept = {shape.result,
                                                     breaks.result ? breaks.result : was_breaks,
                                                     hyphens.result ? hyphens.result : was_hyphens};
        if (breaks.result)
        {
            litryn_linebreak_destroy(was_breaks);
        }
        if (hyphens.result)
        {
            litryn_hyphenation_destroy(was_hyphens);
        }
        litryn_paragraph_reuse_keep_shaping(q->reuse, kept);
        shape.result = NULL;
        breaks.result = NULL;
        hyphens.result = NULL;
        was_breaks = NULL;
        was_hyphens = NULL;
    }
    litryn_hyphenation_destroy(hyphens.result);
    litryn_hyphenation_destroy(was_hyphens);
#endif
    (void)mismatch;
    /* And the shaping the store holds now. */
    const bool shaping_kept = !shape.result;
    litryn_linebreak_destroy(breaks.result);
    litryn_linebreak_destroy(was_breaks);
    litryn_typesetting_destroy(shape.result);
#ifdef LITRYN_TEXT_OPTIMIZER
    if (continued && s == LITRYN_OK && lines_kept && shaping_kept)
    {
        litryn_paragraph_reuse_watch_start(q->reuse, &continued->reuse);
        continued->stamp = litryn_paragraph_reuse_stamp(q->reuse);
        continued->report = r;
        continued->report.display = NULL;
        r.continuation = continued;
        continued = NULL;
    }
#else
    (void)lines_kept;
    (void)shaping_kept;
#endif
    litryn_text_layout_continuation_destroy(continued);
    if (s == LITRYN_OK)
    {
        *out = r;
    }
    return s;
#undef RUN
}
