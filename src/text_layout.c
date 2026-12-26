#include "text_layout.h"
#include "composition_policy.h"
#include "text_decorations.h"
#include "text_layout_internal.h"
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

#ifdef LITRYN_TEXT_OPTIMIZER
/* What every first line's break of a text reads besides its own paragraph (first_line_words): the
 * composition's reuse identity, the frames' narrowest column and whether the text has soft hyphens,
 * which each paragraph signs (`own` words); then, with spans, the narrowest stretch of each number
 * of columns up to a frame's. None (zero words) without such a line; not `known` where a frame
 * differs in columns or has more than there is room for. */
typedef struct first_line_shared
{
    litryn_u64 words[LITRYN_TYPESETTING_FIRST_LINE_WORDS];
    size_t count, own;
    bool known;
} first_line_shared;

/* What a layout keeps of its shaping in its plan store (litryn_paragraph_reuse_shaping): with it
 * the analyses and the paragraph setup made from it. The next layout's are patched from these. */
typedef struct carried_shaping
{
    litryn_paragraph_reuse_record record;
    litryn_allocator allocator;
    litryn_typesetting_result *shaping;
    litryn_linebreak_result *breaks;    /* NULL where the layout ended before it had one. */
    litryn_hyphenation_result *hyphens; /* The same. */
    paragraph_set set;                  /* The same; without rows for none. */
    litryn_vector edits;
    first_line_shared lined; /* What its first lines were chosen by; none of them a probe. */
} carried_shaping;

static void shaping_destroy(litryn_paragraph_reuse_record *x)
{
    carried_shaping *c = (carried_shaping *)(void *)x;
    litryn_driver_sequence_drop(c->set.rows.sequence);
    litryn_vector_destroy(&c->edits);
    litryn_hyphenation_destroy(c->hyphens);
    litryn_linebreak_destroy(c->breaks);
    litryn_typesetting_destroy(c->shaping);
    litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(carried_shaping));
}

static void keep_setup(carried_shaping *c, const paragraph_set *set,
                       const litryn_text_layout_frames *input)
{
    c->set = *set;
    litryn_driver_sequence_hold(c->set.rows.sequence);
    c->set.inputs = input->inputs;
    /* A missing optional copy merely rules out reuse from a sibling pass. */
    if (input->inputs_from &&
        litryn_vector_init(&c->edits, c->allocator, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range)) == LITRYN_OK &&
        litryn_vector_append(&c->edits, input->remade, input->remade_count) == LITRYN_OK)
    {
        c->set.from = input->inputs_from;
        c->set.edits = c->edits.data;
        c->set.edit_count = c->edits.length;
    }
}

/* What a layout keeps in its plan store for the next to carry lines from
 * (litryn_paragraph_reuse_lines): results whose own records only are read, their borrowed chains
 * being gone by then. */
typedef struct carried_lines
{
    litryn_paragraph_reuse_record record;
    litryn_allocator allocator;
    litryn_margin_protrusion_result *protrusion;
    litryn_u64 protrusion_generation;      /* The plans whose spacing it used. */
    litryn_line_geometry_result *geometry; /* Built on `protrusion`; NULL for none. */
    /* The frames' inputs it was laid out from (litryn_text_layout_frames.inputs); zero for none. */
    litryn_u64 inputs;
    litryn_block_layout_result *blocks; /* Built on `geometry`; NULL for none. */
    /* A frame flow's placement (litryn_publishing_flow_request.previous), with the plan store's
     * generation (litryn_paragraph_reuse_generation) whose plans it placed; NULL for none. */
    litryn_publishing_flow_result *flow;
    litryn_u64 flow_generation;
    /* Its glyph runs (litryn_glyph_geometry_runs), with the plan store's generation and the
     * composition's stamp they were made from; NULL for none. */
    const litryn_driver_sequence *runs;
    litryn_u64 runs_generation, runs_stamp;
} carried_lines;

static void lines_destroy(litryn_paragraph_reuse_record *x)
{
    carried_lines *c = (carried_lines *)(void *)x;
    litryn_publishing_flow_destroy(c->flow);
    litryn_block_layout_destroy(c->blocks);
    litryn_line_geometry_destroy(c->geometry);
    litryn_margin_protrusion_destroy(c->protrusion);
    litryn_driver_sequence_drop(c->runs);
    litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(carried_lines));
}

litryn_result litryn_text_layout_reuse_create(litryn_allocator a, litryn_paragraph_reuse **out)
{
    return litryn_paragraph_reuse_create(a, out);
}

void litryn_text_layout_reuse_destroy(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse_destroy(r);
}

litryn_paragraph_reuse *litryn_text_layout_reuse_hold(litryn_paragraph_reuse *r)
{
    return litryn_paragraph_reuse_hold(r);
}

litryn_result litryn_text_layout_reuse_branch(const litryn_paragraph_reuse *r,
                                              litryn_paragraph_reuse **out)
{
    return litryn_paragraph_reuse_branch(r, out);
}

void litryn_text_layout_reuse_partner(litryn_paragraph_reuse *r,
                                      const litryn_paragraph_reuse *lender)
{
    litryn_paragraph_reuse_partner(r, lender);
}

bool litryn_text_layout_reuse_renewed(const litryn_paragraph_reuse *r)
{
    return litryn_paragraph_reuse_renewed(r);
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

/* Whether the cluster at `byte` opens paragraph pi on a first line its first-line indent moves,
 * which stands at no margin and so takes no protrusion (TEXT_COMPOSITION "Optical margin
 * alignment"). */
static bool indented_opening(const composition_context *c, size_t pi, size_t byte)
{
    return pi < c->indent_count && pi < c->shaped.paragraph_count &&
           litryn_text_layout_input(c->inputs, pi)->line_indents[0] &&
           byte == litryn_typesetting_paragraph_at(&c->shaped, pi).logical_start;
}

/* Whether line `line` of paragraph pi stands beside its drop cap, whose side (its paragraph's
 * start: the right in right-to-left text) then hangs nothing (TEXT_COMPOSITION "Optical margin
 * alignment"). */
static bool beside_cap(const composition_context *c, size_t pi, size_t line)
{
    return line && c->cap_record && pi < c->cap_count &&
           line < c->cap_record(c->cap_user, pi)->setup.cap.lines;
}

/* Whether paragraph pi is right to left: its drop cap stands at its right. */
static bool right_to_left(const composition_context *c, size_t pi)
{
    return pi < c->shaped.paragraph_count &&
           (litryn_typesetting_paragraph_at(&c->shaped, pi).base_level & 1u);
}

/* Whether a byte of a paragraph is its drop cap's. */
static bool in_cap(const composition_context *c, size_t pi, size_t byte)
{
    size_t first;
    size_t end;
    cap_runs(c, pi, &first, &end);
    if (first == end)
    {
        return false;
    }
    const litryn_typesetting_run_view a = litryn_typesetting_run_at(&c->shaped, first);
    const litryn_typesetting_run_view z =
        first + 1 == end ? a : litryn_typesetting_run_at(&c->shaped, end - 1);
    return byte >= a.logical_start && byte < z.logical_start + z.record->logical_length;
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

static const litryn_composition_spec *record_policy(const composition_context *c,
                                                    const litryn_text_paragraph_record *p)
{
    return p->paragraph_composition.present ? &p->paragraph_composition : c->defaults;
}

static const litryn_composition_spec *paragraph_policy(const composition_context *c, size_t pi)
{
    return pi < c->items.paragraph_count ? record_policy(c, litryn_text_paragraph_of(&c->items, pi))
                                         : NULL;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* What a search reads of a paragraph's own settings `d` under its policy (LANGUAGE §6): its hyphen
 * limit where it hyphenates automatically, zero where it does not (an authored break is never
 * barred); `balance-lines` where it is ragged; `hyphenate-across` where it hyphenates
 * automatically. */
static void own_scoring(const litryn_composition_spec *policy, const litryn_publishing_paragraph *d,
                        litryn_paragraph_scoring *s)
{
    s->hyphenate_limit = policy->hyphenation ? paragraph_hyphen_limit(d) : 0;
    s->balance = (d->specified & (1u << LITRYN_PUBLISHING_BALANCE_LINES)) && d->balance_lines &&
                 !policy->justify;
    s->across = (d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ACROSS)) && policy->hyphenation
                    ? d->hyphenate_across
                    : 0;
}

/* The `hyphenate-zone` (LANGUAGE §6) of paragraph pi, of settings `d` and that policy, in layout
 * units where it hyphenates automatically, an `em` of its own font size; zero for none. */
static litryn_result hyphenate_zone(const composition_context *c, size_t pi,
                                    const litryn_composition_spec *policy,
                                    const litryn_publishing_paragraph *d, litryn_layout_unit *out)
{
    *out = 0;
    litryn_quantity_length zone = d->hyphenate_zone;
    if (!policy->hyphenation || !(d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_ZONE)))
    {
        return LITRYN_OK;
    }
    if (zone.em.numerator)
    {
        const litryn_typography_context *context = litryn_text_paragraph_context(&c->items, pi);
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
    litryn_text_cursor at = {0};
    const size_t i = litryn_text_cursor_seek_byte(&at, c->items.chunks, byte, false)->index;
    const size_t count = c->items.paragraph_count;
    return i < count ? i : count ? count - 1 : 0;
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
    if (s == LITRYN_OK && c->cap_record && q->paragraph < c->cap_count &&
        c->cap_record(c->cap_user, q->paragraph)->setup.cap.lines > 1 &&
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
    litryn_u32 generation;
} hyphenation_context;

/* A paragraph's hyphenation word rules (LANGUAGE §6) that its provider reads, as one exact
 * key: minimum word (6 bits), letters before and after (5 bits each), capitals kept whole; zero
 * when it sets none. */
static litryn_u64 word_rules_key(const composition_context *c, size_t pi)
{
    if (pi >= c->items.paragraph_count)
    {
        return 0;
    }
    const litryn_publishing_paragraph *d =
        litryn_text_paragraph_of(&c->items, pi)->paragraph_defaults;
#define RULE(field, member) \
    ((d->specified & (1u << LITRYN_PUBLISHING_HYPHENATE_##field)) ? (litryn_u64)d->member : 0u)
    return RULE(MIN_WORD, hyphenate_min_word) | RULE(BEFORE, hyphenate_before) << 6 |
           RULE(AFTER, hyphenate_after) << 11 | RULE(CAPITALIZED, hyphenate_capitals_whole) << 16;
#undef RULE
}

/* Zero belongs to the disabled provider. Each enabled paragraph also
 * depends on the set of available packs, which advances on a host retry. */
static litryn_u64 hyphenation_key(void *user, size_t pi)
{
    const hyphenation_context *c = user;
    const litryn_composition_spec *p = paragraph_policy(c->composition, pi);
    return p && p->hyphenation
               ? 1 | (word_rules_key(c->composition, pi) << 2) | ((litryn_u64)c->generation << 32)
               : 2;
}

/* A word holding an authored soft hyphen breaks only where its author allowed (CSS Text 3's
 * `hyphens: auto`, InDesign and TeX agree), so the product drops the patterns' breaks in it. The
 * generic hyphenation module keeps both kinds; this is the product's choice. */
typedef struct soft_word_filter
{
    litryn_hyphenation_emit_fn emit;
    void *sink;
    const unsigned char *utf8; /* The span's, */
    size_t start, length;      /* and where it lies. */
    size_t word_start, word_length;
    bool known, soft;
} soft_word_filter;

static litryn_result soft_word_emit(void *user, size_t word_start, size_t word_length,
                                    size_t boundary)
{
    soft_word_filter *f = user;
    if (!f->known || word_start != f->word_start || word_length != f->word_length)
    {
        /* A word out of the span is the module's to refuse; pass it on unread. */
        f->known = true;
        f->word_start = word_start;
        f->word_length = word_length;
        f->soft = word_start >= f->start && word_start - f->start <= f->length &&
                  word_length <= f->length - (word_start - f->start) &&
                  litryn_text_soft_hyphen(f->utf8 + (word_start - f->start), word_length);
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
    if (!litryn_text_soft_hyphen(q->utf8, q->logical_length))
    {
        return litryn_hyphenation_liang_provide(&c->liang, q, emit, sink, available);
    }
    soft_word_filter filter = {.emit = emit,
                               .sink = sink,
                               .utf8 = q->utf8,
                               .start = q->logical_start,
                               .length = q->logical_length};
    return litryn_hyphenation_liang_provide(&c->liang, q, soft_word_emit, &filter, available);
}
#endif
#endif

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
         frame = litryn_publishing_next_column_frame(publishing, frame))
    {
        const size_t columns = litryn_publishing_frame_at(model.order, frame).definition->columns;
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

/* The strut of a paragraph's line of text at `size`, or without text, as exact lengths, which with
 * its fonts sizes its drop cap (LANGUAGE §4). */
static litryn_result exact_strut(void *user, size_t paragraph, const litryn_quantity_length *size,
                                 litryn_typesetting_strut *out)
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
                     .logical_start = litryn_text_paragraph_get(&items, paragraph).logical_start,
                     .logical_length = litryn_text_paragraph_get(&items, paragraph).logical_length},
                 &strut);
    if (s == LITRYN_OK && size && strut.leading.em.numerator)
    {
        s = litryn_layout_leading(strut.leading, *size, &strut.above_baseline,
                                  &strut.below_baseline);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (strut.above_baseline < 0 || strut.below_baseline < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_typesetting_strut){.above = litryn_layout_length(strut.above_baseline),
                                      .below = litryn_layout_length(strut.below_baseline),
                                      .leading = strut.leading};
    return LITRYN_OK;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* First-line styles (LANGUAGE §4): what chooses a first line's break besides its paragraph's
 * shaping, for shaping to sign (litryn_typesetting_request.first_line). */
typedef struct first_line_env
{
    const litryn_text_layout_request *request;
    const composition_context *context;
    first_line_shared shared;
} first_line_env;

static litryn_result story_span(const litryn_text_layout_frames *input, unsigned asked,
                                litryn_layout_unit *out);

static litryn_result first_line_words(void *user, size_t paragraph, litryn_u64 *words,
                                      size_t *count)
{
    const first_line_env *e = user;
    const litryn_text_layout_frames *f = e->request->frames;
    const litryn_composition_spec *spec = paragraph_policy(e->context, paragraph);
    size_t n = e->shared.own;
    if (!f || !spec || n > LITRYN_TYPESETTING_FIRST_LINE_WORDS - 32)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memcpy(words, e->shared.words, n * sizeof(*words));
    /* Its first measure: the frames' measure, its indent (with the end indent) and first indent;
     * and how it fits: its own composition, hyphenation and the story's soft hyphens. */
    const bool indented =
        (f->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) && paragraph < f->input_count;
    words[n++] = indented ? (litryn_u64)litryn_text_layout_input(f, paragraph)->indent : 0;
    words[n++] = indented && (f->inputs_has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS)
                     ? (litryn_u64)litryn_text_layout_input(f, paragraph)->line_indents[0]
                     : 0;
    /* Its lanes (`split`), whose width its first line takes: their count and gutter. */
    const litryn_publishing_paragraph *d =
        litryn_text_paragraph_of(&e->context->items, paragraph)->paragraph_defaults;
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
    if ((f->inputs_has & LITRYN_PARAGRAPH_HAS_SPANS) && paragraph < f->input_count &&
        litryn_text_layout_input(f, paragraph)->span_columns > 1)
    {
        const litryn_result s =
            story_span(f, litryn_text_layout_input(f, paragraph)->span_columns, &span);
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
    const litryn_result zoned = hyphenate_zone(e->context, paragraph, spec, d, &zone);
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
    for (size_t frame = model.stories[input->story].first_frame; frame != SIZE_MAX;
         frame = litryn_publishing_next_column_frame(input->publishing, frame))
    {
        const size_t columns = litryn_publishing_frame_at(model.order, frame).definition->columns;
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

static litryn_result first_lines_shared(const litryn_text_layout_frames *input,
                                        const litryn_u64 *identity, size_t words, bool soft,
                                        first_line_shared *out)
{
    litryn_publishing_view model;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    if (input->story >= model.story_count || words > LITRYN_TYPESETTING_FIRST_LINE_WORDS - 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_story *story = &model.stories[input->story];
    const litryn_publishing_thread_columns *columns = &story->columns;
    FRAME_TRY(columns->status);
    *out = (first_line_shared){.known = true};
    memcpy(out->words, identity, words * sizeof(*identity));
    out->words[words] = (litryn_u64)columns->narrowest;
    out->words[words + 1] = soft;
    out->own = out->count = words + 2;
    if (!(input->inputs_has & LITRYN_PARAGRAPH_HAS_SPANS) || story->first_frame == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const unsigned most =
        litryn_publishing_frame_at(model.order, story->first_frame).definition->columns;
    out->known =
        !columns->uneven_span && most <= LITRYN_TYPESETTING_FIRST_LINE_WORDS - out->count + 1;
    for (unsigned n = 2; out->known && n <= most; ++n)
    {
        litryn_layout_unit span;
        FRAME_TRY(story_span(input, n, &span));
        out->words[out->count++] = (litryn_u64)span;
    }
    return LITRYN_OK;
}

/* Whether a paragraph the text's changes leave alone has the first line it had: by the same words,
 * or none, where one of the two texts has no first line at all. */
static bool same_first_lines(const first_line_shared *a, const first_line_shared *b)
{
    return !a->count || !b->count ||
           (a->known && b->known && a->count == b->count &&
            !memcmp(a->words, b->words, a->count * sizeof(*a->words)));
}

static litryn_edit_range input_change(const void *ranges, size_t i)
{
    return ((const litryn_edit_range *)ranges)[i];
}

/* The text's changes since a layout, as shaping takes them. A drop cap's size follows from its
 * paragraph's strut and a first line's end from its indents too, which the frames' inputs hold:
 * with either (`inputs`) those changed are told, among which are the text's, or nothing is. */
static litryn_edit_source shaping_source(const litryn_text_layout_request *q, bool inputs)
{
    litryn_edit_source source = q->text;
    const litryn_text_layout_frames *f = q->frames;
    if (!inputs || !source.from)
    {
        return source;
    }
    bool told = f && f->inputs_from == source.from;
    for (size_t i = 0, at = 0; told && i < source.count; ++i)
    {
        const litryn_edit_range x = source.change(source.ranges, i);
        while (at < f->remade_count && f->remade[at].end < x.end)
        {
            ++at;
        }
        told = at < f->remade_count && f->remade[at].start <= x.start;
    }
    source.from = told ? source.from : 0;
    source.ranges = told ? f->remade : NULL;
    source.count = told ? f->remade_count : 0;
    source.change = told ? input_change : NULL;
    return source;
}

/* The ends of the first lines `shape` probes (LANGUAGE §4), its first_line_probes in paragraph
 * order, each chosen at its first measure. Only paragraphs shaped now are probes. */
static litryn_result choose_first_lines(litryn_allocator a,
                                        const litryn_paragraph_optimizer_request *q,
                                        const litryn_paragraph_interactive_options *options,
                                        const litryn_typesetting_report *shape,
                                        litryn_typesetting_first_line *chosen)
{
    litryn_typesetting_view shaped;
    FRAME_TRY(litryn_typesetting_get(shape->result, &shaped));
    const litryn_edit_range all = {0, 0, shaped.paragraph_count};
    const bool kept = shape->work.kept_paragraphs != 0;
    const litryn_edit_range *runs = kept ? shape->changes : &all;
    const size_t run_count = kept ? shape->change_count : 1;
    const size_t count = shape->work.first_line_probes;
    litryn_paragraph_first_line *asked = NULL;
    FRAME_TRY(litryn_allocate(a, count * sizeof(*asked), _Alignof(litryn_paragraph_first_line),
                              (void **)&asked));
    size_t n = 0;
    size_t grown = 0; /* Modular. */
    for (size_t k = 0; k < run_count; ++k)
    {
        const size_t first = runs[k].start + grown;
        for (size_t i = first; i < first + runs[k].length && n < count; ++i)
        {
            const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&shaped, i);
            if (p.first_line_probe)
            {
                asked[n++] = (litryn_paragraph_first_line){.paragraph = i,
                                                           .hyphenated = p.first_line_face_kept};
            }
        }
        grown += runs[k].length - (runs[k].end - runs[k].start);
    }
    litryn_result s = n == count
                          ? litryn_paragraph_optimizer_first_lines(a, q, options, asked, count)
                          : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t k = 0; s == LITRYN_OK && k < count; ++k)
    {
        const litryn_typesetting_paragraph p =
            litryn_typesetting_paragraph_at(&shaped, asked[k].paragraph);
        if (asked[k].end < p.logical_start || asked[k].end - p.logical_start > p.first_line)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT; /* A break in its first segment. */
            break;
        }
        chosen[k] =
            (litryn_typesetting_first_line){asked[k].paragraph, asked[k].end - p.logical_start};
    }
    litryn_deallocate(a, asked, count * sizeof(*asked), _Alignof(litryn_paragraph_first_line));
    return s;
}

/* Whether a shaping made from another is what its request gives cold, the first lines chosen in it
 * chosen so. */
static litryn_result shaped_as_cold(litryn_allocator a, const litryn_typesetting_request *q,
                                    const litryn_typesetting_result *made, bool *equal)
{
    litryn_typesetting_request cold = *q;
    cold.previous = NULL;
    cold.source = (litryn_edit_source){0};
    cold.retain = q->first_line != NULL; /* Only a retained one's first lines are chosen. */
    litryn_typesetting_report fresh = {0};
    FRAME_TRY(litryn_typesetting_shape(a, &cold, &fresh));
    litryn_vector chosen;
    litryn_result s = litryn_vector_init(&chosen, a, sizeof(litryn_typesetting_first_line),
                                         _Alignof(litryn_typesetting_first_line));
    litryn_typesetting_view shaped;
    s = s == LITRYN_OK ? litryn_typesetting_get(made, &shaped) : s;
    for (size_t i = 0;
         s == LITRYN_OK && fresh.result && q->first_line && i < shaped.paragraph_count; ++i)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&shaped, i);
        if (p.first_line != LITRYN_TYPESETTING_FIRST_LINE_NONE && !p.first_line_probe)
        {
            const litryn_typesetting_first_line line = {i, p.first_line};
            s = litryn_vector_append(&chosen, &line, 1);
        }
    }
    if (s == LITRYN_OK && fresh.result && chosen.length)
    {
        litryn_typesetting_result *probed = fresh.result;
        fresh = (litryn_typesetting_report){0};
        s = litryn_typesetting_choose(a, &cold, probed, chosen.data, chosen.length, &fresh);
        litryn_typesetting_destroy(probed);
    }
    *equal = s == LITRYN_OK && fresh.result && litryn_typesetting_equal(fresh.result, made);
    litryn_typesetting_destroy(fresh.result);
    litryn_vector_destroy(&chosen);
    return s;
}

/* Whether a wrap the text was set around reaches column `column` of its thread: the composer's
 * blocks, those of its own objects among them. */
static bool composed_wrap(const litryn_paragraph_optimizer_view *selected, size_t column)
{
    size_t low = 0;
    size_t high = selected->wrap_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (selected->wraps[middle].region < column)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < selected->wrap_count && selected->wraps[low].region == column;
}

/* `vertical-align` other than top moves a frame's placed
 * lines after composition, which holds where nothing that set a line depends on where it stands:
 * a frame one of whose columns a text wrap reaches, or holding a line on the baseline grid, an
 * object at a column's top or bottom or a spanning paragraph's line, and when justified a table's,
 * a split paragraph's or a drop cap's line, is refused at the frame. */
static litryn_result aligned_frames(const litryn_text_layout_frames *input,
                                    const frame_composition *frames,
                                    const litryn_paragraph_optimizer_view *selected,
                                    const litryn_publishing_flow_view *view,
                                    litryn_text_layout_report *r)
{
    const litryn_paragraph_flow *flow = &frames->composed;
    litryn_publishing_view model;
    FRAME_TRY(litryn_publishing_get(input->publishing, &model));
    for (size_t c = 0; c < view->column_count; ++c)
    {
        const litryn_publishing_flow_column *column = &view->columns[c];
        if (column->area_of ||
            (column->vertical_align == LITRYN_PUBLISHING_ALIGN_TOP && view->grown < 0))
        {
            continue;
        }
        /* An auto-size frame's measured box: a wrap reaching
         * it, or an object at its column's bottom, would stand where its provisional box put
         * nothing. */
        const litryn_publishing_frame *held =
            litryn_publishing_frame_at(model.order, column->box.frame).definition;
        const bool grown = held->grow && held->grow_measured;
        if (held->vertical_align == LITRYN_PUBLISHING_ALIGN_TOP && !grown)
        {
            continue;
        }
        const bool justify = held->vertical_align == LITRYN_PUBLISHING_ALIGN_JUSTIFY;
        /* A shape's outline or a wrap's cuts the column (frame_composition.rooms). */
        const bool cut = !selected->bands && frames->rooms && c < flow->region_count &&
                         (frames->rooms[c].count || frames->rooms[c].wrap_count);
        size_t blocks = 0;
        if (!cut && !input->wraps_ignored && model.wrap_sources.blocks)
        {
            FRAME_TRY(litryn_publishing_wraps(input->publishing, column->box.frame,
                                              column->box.column, NULL, 0, &blocks));
        }
        bool refused = cut || blocks || composed_wrap(selected, c);
        for (size_t k = 0; grown && flow->anchor_count && !refused && k < selected->paragraph_count;
             ++k)
        {
            /* A paragraph with a line in the column that is an object at a column's bottom. */
            const litryn_paragraph_optimizer_paragraph read_p =
                litryn_paragraph_optimizer_paragraph_at(selected->result, k);
            const litryn_paragraph_optimizer_paragraph *p = &read_p;
            refused = p->line_count && p->first_line < column->first_line + column->line_count &&
                      column->first_line < p->first_line + p->line_count &&
                      litryn_paragraph_flow_anchor(flow, p->input_paragraph) == 2;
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
                if (litryn_paragraph_optimizer_paragraph_at(selected->result, middle).first_line <=
                    i)
                {
                    low = middle;
                }
                else
                {
                    high = middle;
                }
            }
            if (low >= selected->paragraph_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_paragraph_optimizer_paragraph selection =
                litryn_paragraph_optimizer_paragraph_at(selected->result, low);
            if (i < selection.first_line || i - selection.first_line >= selection.line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t pi = selection.input_paragraph;
            refused =
                (flow->grid_increment && litryn_paragraph_flow_grid(flow, pi)) ||
                litryn_paragraph_flow_anchor(flow, pi) ||
                ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPANS) && pi < input->input_count &&
                 litryn_text_layout_input(input, pi)->span_columns > 1) ||
                (justify &&
                 (((input->inputs_has & LITRYN_PARAGRAPH_HAS_CELLS) &&
                   litryn_text_layout_input(input, pi)->cell) ||
                  ((input->inputs_has & LITRYN_PARAGRAPH_HAS_SPLITS) && pi < input->input_count &&
                   litryn_text_layout_input(input, pi)->split_lanes) ||
                  litryn_paragraph_flow_cap_at(flow, pi).lines));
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

struct frame_composition;

/* What glyph geometry reads of a layout's frames, the paragraph records of their composition
 * (NULL: none), and its record ids, which a continuation's request gives again. */
static void geometry_frames(litryn_glyph_geometry_request *g, const litryn_text_layout_request *q,
                            const struct frame_composition *frames)
{
    g->record_at = NULL;
    g->record_user = NULL;
    g->record_has = 0;
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames && frames && frames->set.rows.sequence)
    {
        g->record_at = litryn_frame_record_at;
        g->record_user = (void *)frames;
        g->record_has = frames->record_has;
    }
#else
    (void)frames;
#endif
    g->ids = q->ids;
    g->places = q->places;
}

struct litryn_text_layout_continuation
{
    litryn_allocator allocator;
    litryn_text_layout_report report; /* Its display NULL. */
    litryn_text_display_request dq;   /* Its geometry, signer and arrays the ones held here. */
    litryn_text_display_local local;
    size_t story; /* Its frames' story: the graph it read is the request's, made again. */
    /* What the layout kept in its plan store, held here too. The shaping and the frame flow read
     * the realization and the graph the request states, made again. */
    carried_shaping *shaped;
    carried_lines *carried;
    litryn_glyph_geometry_result *glyphs;
    /* What built glyphs, but for what it read of the request's frames (geometry_frames): its
     * pending pages are built from it. */
    litryn_glyph_geometry_request geometry;
    litryn_pagination_result *pages;
    litryn_tracking_result *track;
    litryn_font_expansion_result *expand;
    litryn_justification_result *justify;
    litryn_line_compose_result *compose;
    litryn_text_display_signer *signer;
    unsigned char *placements;
    size_t placement_bytes;
    litryn_text_display_strike *strikes, *underlines, *overlines;
    size_t strike_count, underline_count, overline_count;
    litryn_text_display_color *colors;
    size_t color_count;
    litryn_text_cap_color *cap_colored;
    size_t cap_colored_count;
    litryn_text_display_line *lines_drawn[3];
    size_t line_count[3];
    litryn_text_display_line *strokes;
    size_t stroke_count;
#ifdef LITRYN_TEXT_OPTIMIZER
    frame_composition frames;
    standing_request standing;
    litryn_paragraph_optimizer_result *optimized;
    litryn_paragraph_line_reader plan_reader;
    /* What the flow reads its lines by. */
    litryn_frame_lines flow_reader;
    litryn_frame_selection selection;
#endif
    /* The stand-ins, placements and objects the layout appended to its request's. */
    litryn_vector stand_ins, placed, objects;
};

/* How much the lists a request collects into held before a layout: what one appends past it is
 * given up where the text is set again. */
typedef struct collected
{
    size_t stand_ins, placements, objects;
} collected;

static collected collected_by(const litryn_text_layout_request *q)
{
    return (collected){.stand_ins = q->stand_ins ? q->stand_ins->length : 0,
                       .placements = q->placements ? q->placements->length : 0,
                       .objects = q->objects ? q->objects->length : 0};
}

static void collected_back(const litryn_text_layout_request *q, const collected *was)
{
    if (q->stand_ins)
    {
        q->stand_ins->length = was->stand_ins;
    }
    if (q->placements)
    {
        q->placements->length = was->placements;
    }
    if (q->objects)
    {
        q->objects->length = was->objects;
    }
}

/* What `from` holds past `length`, copied; nothing without it. */
static litryn_result collected_copy(litryn_allocator a, const litryn_vector *from, size_t length,
                                    litryn_vector *out)
{
    if (!from)
    {
        return LITRYN_OK;
    }
    const litryn_result s = litryn_vector_init(out, a, from->element_size, from->alignment);
    return s == LITRYN_OK && from->length > length
               ? litryn_vector_append(
                     out, (const unsigned char *)from->data + length * from->element_size,
                     from->length - length)
               : s;
}

void litryn_text_layout_continuation_destroy(litryn_text_layout_continuation *c)
{
    if (!c)
    {
        return;
    }
    const litryn_allocator a = c->allocator;
    litryn_text_display_signer_destroy(c->signer);
    litryn_glyph_geometry_destroy(c->glyphs);
    litryn_pagination_destroy(c->pages);
    if (c->carried)
    {
        litryn_paragraph_reuse_record_drop(&c->carried->record);
    }
    litryn_tracking_destroy(c->track);
    litryn_font_expansion_destroy(c->expand);
    litryn_justification_destroy(c->justify);
    litryn_line_compose_destroy(c->compose);
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_frame_destroy(&c->frames);
    litryn_standing_destroy(a, &c->standing);
    litryn_paragraph_optimizer_destroy(c->optimized);
#endif
    if (c->shaped)
    {
        litryn_paragraph_reuse_record_drop(&c->shaped->record);
    }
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
                      _Alignof(litryn_text_cap_color));
    for (size_t k = 0; k < 3; ++k)
    {
        litryn_deallocate(a, c->lines_drawn[k], c->line_count[k] * sizeof(*c->lines_drawn[k]),
                          _Alignof(litryn_text_display_line));
    }
    litryn_deallocate(a, c->strokes, c->stroke_count * sizeof(*c->strokes),
                      _Alignof(litryn_text_display_line));
    litryn_vector_destroy(&c->stand_ins);
    litryn_vector_destroy(&c->placed);
    litryn_vector_destroy(&c->objects);
    litryn_deallocate(a, c, sizeof(*c), _Alignof(litryn_text_layout_continuation));
}

bool litryn_text_layout_continuable(const litryn_text_layout_continuation *c,
                                    const litryn_text_layout_request *q)
{
    return c && q && q->previous == c->dq.previous &&
           (q->frames != NULL) == (c->carried->flow != NULL) &&
           (!q->frames || (q->frames->publishing && q->frames->story == c->story)) &&
           (!q->stand_ins || c->stand_ins.element_size == q->stand_ins->element_size) &&
           (!q->placements || c->placed.element_size == q->placements->element_size) &&
           (!q->objects || c->objects.element_size == q->objects->element_size);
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
    dq.source_records = q->source_records;
    dq.verify = q->verify_reuse;
    dq.exact_pages = q->exact_pages;
    dq.exact_set = q->exact_set;
    dq.exact_from = q->exact_from;
    dq.exact_prefix = q->exact_prefix;
    dq.asked_from = q->asked_from;
    dq.asked_end = q->asked_end;
    dq.exact_given = q->exact_given;
    dq.exact_pending = q->exact_pending;
    dq.exact_sources = q->exact_sources;
    dq.exact_source_count = q->exact_source_count;
    dq.sources_read_later = q->sources_read_later;
    dq.local = c->dq.local ? &c->local : NULL;
    /* The realization and graph the layout read are gone with their publication: this
     * request's are the same ones made again, which the shaping, the flow and the signer read
     * from now on. */
    litryn_typesetting_rebind(c->shaped->shaping, q->items);
    if (q->frames)
    {
        litryn_publishing_flow_rebind(c->carried->flow, q->frames->publishing, &c->selection);
    }
    if (q->observe_phase)
    {
        q->observe_phase(q->observe_user, LITRYN_TEXT_LAYOUT_CAPTURE);
    }
    litryn_result s = litryn_text_display_signer_rebind(c->signer, &dq, c->carried->flow);
    /* The pending pages this capture makes exact are built first. */
    litryn_glyph_geometry_view built;
    size_t exact = 0;
    s = s == LITRYN_OK ? litryn_glyph_geometry_get(c->glyphs, &built) : s;
    if (s == LITRYN_OK && (built.built_pages < built.page_count || built.pending))
    {
        litryn_glyph_geometry_request geometry = c->geometry;
#ifdef LITRYN_TEXT_OPTIMIZER
        geometry_frames(&geometry, q, &c->frames);
#else
        geometry_frames(&geometry, q, NULL);
#endif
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
    const collected was = collected_by(q);
    if (s == LITRYN_OK && q->stand_ins && c->stand_ins.length)
    {
        s = litryn_vector_append(q->stand_ins, c->stand_ins.data, c->stand_ins.length);
    }
    if (s == LITRYN_OK && q->placements && c->placed.length)
    {
        s = litryn_vector_append(q->placements, c->placed.data, c->placed.length);
    }
    if (s == LITRYN_OK && q->objects && c->objects.length)
    {
        s = litryn_vector_append(q->objects, c->objects.data, c->objects.length);
    }
    if (s != LITRYN_OK)
    {
        litryn_text_display_destroy(r.display);
        collected_back(q, &was);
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
    /* The first chunk reaching it, or, where it only ends there, the one after. */
    litryn_text_cursor at = {0};
    size_t i = litryn_text_cursor_seek_byte(&at, items.chunks, start, true)->index;
    while (i < items.paragraph_count &&
           litryn_text_paragraph_at(&items, &at, i).logical_start < start)
    {
        ++i;
    }
    return i < items.paragraph_count &&
                   litryn_text_paragraph_at(&items, &at, i).logical_start == start
               ? i
               : SIZE_MAX;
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
    const bool nested = litryn_typography_summary_of(items->typography).nested_scripts;
    litryn_text_cursor at = {0};
    size_t last = SIZE_MAX;
    for (size_t i = 0; nested && i < items->item_count; ++i)
    {
        const litryn_text_item item = litryn_text_item_at(items, &at, i);
        const litryn_typography_context *c = litryn_text_context_at(items, item.context);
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
            const litryn_typography_context *up = litryn_text_context_at(items, k);
            const size_t parent = up ? litryn_typography_parent(items->contexts, up, k) : SIZE_MAX;
            k = parent < k ? parent : SIZE_MAX;
            const litryn_typography_context *holder =
                k != SIZE_MAX ? litryn_text_context_at(items, k) : NULL;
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

/* What the layout appended to its request's lists past `was`, kept with its continuation; without
 * room for it, no continuation is kept. */
static void kept_appended(const litryn_text_layout_request *q, const collected *was,
                          litryn_text_layout_report *out)
{
    litryn_text_layout_continuation *c = out->continuation;
    if (!c)
    {
        return;
    }
    litryn_result s = collected_copy(c->allocator, q->stand_ins, was->stand_ins, &c->stand_ins);
    s = s == LITRYN_OK ? collected_copy(c->allocator, q->placements, was->placements, &c->placed)
                       : s;
    s = s == LITRYN_OK ? collected_copy(c->allocator, q->objects, was->objects, &c->objects) : s;
    if (s != LITRYN_OK)
    {
        litryn_text_layout_continuation_destroy(c);
        out->continuation = NULL;
    }
}

litryn_result litryn_text_layout(litryn_allocator a, const litryn_text_layout_request *q,
                                 litryn_text_layout_report *out)
{
    if (!q || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const collected was = collected_by(q);
    litryn_result s = text_layout(a, q, out);
    litryn_stage_work spent = out->work; /* Every setting's, whichever setting's report stands. */
    if (s != LITRYN_OK || !q->stand_ins || !q->frames)
    {
        if (s == LITRYN_OK)
        {
            kept_appended(q, &was, out);
        }
        return s;
    }
    /* What is found only once the text is composed: a wrap meeting the lines an object at a
     * column's edge moves (WRAP_ANCHOR), the text then set as if no wrap reached it, and a table
     * whose repeated rows leave a column no room (TABLE_ROWS), then set with its header and footer
     * rows standing once, where written.
     * Where the caller records stand-ins, the text is set again from the start, the stand-ins the
     * last setting recorded given up for the next's: each clears one more, so this ends. */
    litryn_text_layout_frames frames = *q->frames;
    litryn_text_layout_request again = *q;
    again.frames = &frames;
    litryn_paragraph_inputs *rows = NULL; /* The frames' inputs, copied once a role is cleared. */
    const size_t n = frames.inputs_has & LITRYN_PARAGRAPH_HAS_KEEPS ? frames.input_count : 0;
    litryn_vector found = {0};
    s = litryn_vector_init(&found, a, sizeof(litryn_text_layout_stand_in),
                           _Alignof(litryn_text_layout_stand_in));
    while (s == LITRYN_OK && !out->display)
    {
        const litryn_text_layout_stand_in refused = {out->refusal, out->logical_start};
        const bool wrap =
            !frames.wraps_ignored && refused.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR;
        size_t first = refused.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_TABLE_ROWS &&
                               (frames.inputs_has & LITRYN_PARAGRAPH_HAS_ROW_ROLES)
                           ? paragraph_starting(q, refused.logical_start)
                           : SIZE_MAX;
        if (first >= n ||
            !(litryn_text_layout_input(&frames, first)->cell & LITRYN_FLOW_TABLE_OPENS))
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
            if (!rows)
            {
                s = n > SIZE_MAX / sizeof(*rows)
                        ? LITRYN_ERROR_LIMIT
                        : litryn_allocate(a, n * sizeof(*rows), _Alignof(litryn_paragraph_inputs),
                                          (void **)&rows);
                if (s != LITRYN_OK)
                {
                    break;
                }
                for (size_t j = 0; j < n; ++j)
                {
                    rows[j] = *litryn_text_layout_input(&frames, j);
                }
                frames.inputs = frames.inputs_from = 0;
                frames.input_at = NULL;
                frames.paragraph_inputs = rows;
            }
            /* Its rows are body rows to the search: none repeats, and its keeps stay. */
            bool repeats = false;
            for (size_t k = first; k < n; ++k)
            {
                repeats |= rows[k].row_role != 0;
                rows[k].row_role = 0;
                if (rows[k].cell & LITRYN_FLOW_TABLE_CLOSES)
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
                any = rows[k].row_role != 0;
            }
            frames.inputs_has = any ? frames.inputs_has | LITRYN_PARAGRAPH_HAS_ROW_ROLES
                                    : frames.inputs_has & ~(unsigned)LITRYN_PARAGRAPH_HAS_ROW_ROLES;
        }
        s = litryn_vector_append(&found, &refused, 1);
        collected_back(q, &was);
        s = s == LITRYN_OK ? litryn_vector_append(q->stand_ins, found.data, found.length) : s;
        if (s == LITRYN_OK)
        {
            s = text_layout(a, &again, out);
            litryn_stage_work_add(&spent, &out->work);
        }
    }
    out->work = spent;
    litryn_vector_destroy(&found);
    litryn_deallocate(a, rows, rows ? n * sizeof(*rows) : 0, _Alignof(litryn_paragraph_inputs));
    if (s == LITRYN_OK)
    {
        kept_appended(q, &was, out);
    }
    return s;
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* The flow and composition have the same line order, including notes.
 * Refit only when a chosen line stood on the other side. The last pass
 * keeps its breaks and reports the first affected paragraph. */
static litryn_result optical_placement(optical_pages *pages, const frame_composition *frames,
                                       const litryn_line_compose_view *lines,
                                       const litryn_publishing_flow_result *placed,
                                       litryn_text_layout_report *report)
{
    const composition_context *context = frames->context;
    litryn_publishing_flow_view flow_view;
    const litryn_publishing_flow_view *flow = &flow_view;
    litryn_publishing_flow_lines places;
    if (litryn_publishing_flow_get(placed, &flow_view) != LITRYN_OK ||
        litryn_publishing_flow_read(placed, &places) != LITRYN_OK ||
        flow->line_count != lines->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t count = 0;
    optical_edge previous = {0};
    litryn_line_compose_line_reader reader = litryn_line_compose_lines_read(lines);
    for (size_t i = 0; i < flow->line_count; ++i)
    {
        const size_t column = litryn_publishing_flow_line_at(&places, i).column;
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
                const litryn_text_paragraph p_at =
                    litryn_text_paragraph_get(&context->items, line->paragraph);
                const litryn_text_paragraph *p = &p_at;
                report->unsettled_alignment = litryn_layout_text_origin(
                    &context->items, p->logical_start, p->logical_start + p->logical_length);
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
        const size_t column = litryn_publishing_flow_line_at(&places, i).column;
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
    const collected was = collected_by(q);
    /* Every pass's work, whichever pass's report stands. */
    litryn_stage_work spent = {0};
    out->work = spent;
    litryn_result s = layout_pass(a, q, out, &optical);
    litryn_stage_work_add(&spent, &out->work);
    while (s == LITRYN_OK && optical.retry)
    {
        collected_back(q, &was);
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
static void count_shaping(litryn_text_layout_report *r, const litryn_typesetting_report *shape,
                          const litryn_linebreak_report *breaks)
{
    litryn_stage_count *c = r->work.stage;
    litryn_stage_count_add(&c[LITRYN_STAGE_SHAPING], &shape->work.counted);
    c[LITRYN_STAGE_SHAPING].made += shape->work.paragraphs;
    r->work.shaper_bytes = litryn_stage_sum(r->work.shaper_bytes, shape->work.shaper_bytes);
    c[LITRYN_STAGE_LINE_BREAKS].made += breaks->work.paragraphs;
    c[LITRYN_STAGE_LINE_BREAKS].copied +=
        breaks->work.copied_paragraphs + breaks->work.shared_ranges;
    c[LITRYN_STAGE_LINE_BREAKS].compared += breaks->work.undivided_comparisons;
}

static void
count_stages(litryn_text_layout_report *r, const litryn_margin_protrusion_report *protrude,
             const litryn_line_geometry_report *lines, const litryn_block_layout_report *blocks,
             const litryn_publishing_flow_result *flow, const litryn_glyph_geometry_report *glyphs)
{
    litryn_stage_count *c = r->work.stage;
    /* Protrusion's, line geometry's and block layout's lines made. */
    c[LITRYN_STAGE_LINE_GEOMETRY].made +=
        protrude->work.lines + lines->work.lines + blocks->work.lines;
    litryn_stage_count_add(&c[LITRYN_STAGE_LINE_GEOMETRY], &lines->work.counted);
    litryn_stage_count_add(&c[LITRYN_STAGE_LINE_GEOMETRY], &blocks->work.counted);
    litryn_publishing_flow_view placed;
    if (flow && litryn_publishing_flow_get(flow, &placed) == LITRYN_OK)
    {
        /* The columns whose lines were found by reading where they stand, and all of them. */
        c[LITRYN_STAGE_PAGINATION].made += placed.sought;
        c[LITRYN_STAGE_PAGINATION].walked += placed.column_count;
    }
    litryn_stage_count_add(&c[LITRYN_STAGE_GLYPH_GEOMETRY], &glyphs->work.counted);
    r->work.runs_made = litryn_stage_sum(r->work.runs_made, glyphs->work.runs_made);
    r->work.runs_rederived = litryn_stage_sum(r->work.runs_rederived, glyphs->work.runs_rederived);
    r->work.runs_redone = litryn_stage_sum(r->work.runs_redone, glyphs->work.runs_redone);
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
    c[LITRYN_STAGE_LINE_BREAKS].copied +=
        hyphens->work.copied_paragraphs + hyphens->work.shared_ranges;
    litryn_stage_count_add(&c[LITRYN_STAGE_COMPOSER], &optimized->counted);
    /* Paragraphs searched, and the justified and expanded lines kept from the last search. */
    c[LITRYN_STAGE_COMPOSER].made += optimized->reuse_misses;
    c[LITRYN_STAGE_COMPOSER].copied +=
        optimized->kept_spacing_lines - optimized->shared_spacing_lines +
        optimized->shared_spacing_ranges + optimized->kept_expansion_lines -
        optimized->shared_expansion_lines + optimized->shared_expansion_ranges;
    r->work.converged_by_offset = litryn_stage_sum(r->work.converged_by_offset,
                                                   optimized->interactive.resume_offset_converged);
    r->work.converged_by_cost =
        litryn_stage_sum(r->work.converged_by_cost, optimized->interactive.resume_ahead_converged);
    r->work.converged_by_completion = litryn_stage_sum(
        r->work.converged_by_completion, optimized->interactive.resume_completion_converged);
    r->work.convergence_ties =
        litryn_stage_sum(r->work.convergence_ties, optimized->interactive.resume_ties);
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
    litryn_text_near near = {0};
    items.near = &near; /* Its passes and its callbacks read paragraphs in order. */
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
                                   .standing_frame = SIZE_MAX,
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
#ifdef LITRYN_TEXT_OPTIMIZER
    const bool framed = q->frames != NULL;
#else
    const bool framed = false;
#endif
    litryn_text_cursor placed = {0};
    for (size_t i = 0; !framed && i < items.paragraph_count; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_at(&items, &placed, i);
        const unsigned specified = p.record->paragraph_defaults->specified;
        if (specified & ((1u << LITRYN_PUBLISHING_SPLIT) | (1u << LITRYN_PUBLISHING_SPAN)))
        {
            const litryn_text_layout_stand_in found = {
                specified & (1u << LITRYN_PUBLISHING_SPLIT)
                    ? LITRYN_TEXT_LAYOUT_REFUSAL_SPLIT_COLUMNS
                    : LITRYN_TEXT_LAYOUT_REFUSAL_SPAN_COLUMNS,
                p.logical_start};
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
        .inputs = q->frames,
        .indent_count = q->frames && (q->frames->inputs_has & LITRYN_PARAGRAPH_HAS_INDENTS) &&
                                (q->frames->inputs_has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS)
                            ? q->frames->input_count
                            : 0};
    if (q->verify_reuse && !litryn_typography_summary_matches(items.typography))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The input rows fold each paragraph's own requests. The same fold
     * over the itemization verifies a splice or supplies an unindexed layout. */
    litryn_u32 features =
        q->frames && q->frames->input_count == items.paragraph_count ? q->frames->features : 0;
    if (!features || q->verify_reuse)
    {
        litryn_u32 found = 0;
        for (size_t i = 0; i < items.paragraph_count; ++i)
        {
            found |= litryn_text_layout_features(
                litryn_text_place_at(&placed, items.chunks, i)->part->paragraph.record);
        }
        if (features && features != found)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        features = found;
    }
#ifndef LITRYN_TEXT_LIANG
    if (features & LITRYN_LAYOUT_HYPHENATE)
    {
        /* Preserve the first refusal when an invalid local policy precedes
         * a request for unavailable hyphenation. */
        if (features & LITRYN_LAYOUT_INVALID)
        {
            for (size_t i = 0; i < items.paragraph_count; ++i)
            {
                const litryn_u32 flags =
                    litryn_text_layout_features(litryn_text_paragraph_of(&items, i));
                if (flags & LITRYN_LAYOUT_INVALID)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (flags & LITRYN_LAYOUT_HYPHENATE)
                {
                    break;
                }
            }
        }
        phase(q, &r, LITRYN_TEXT_LAYOUT_POLICY);
        r.unavailable_policy = true;
        *out = r;
        return LITRYN_OK;
    }
#endif
    if (features & LITRYN_LAYOUT_INVALID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool scales =
        litryn_composition_scales_glyphs(&policy) || (features & LITRYN_LAYOUT_SCALES);
    const bool spaces =
        litryn_composition_spaces_letters(&policy) || (features & LITRYN_LAYOUT_SPACES);
    const bool desired = litryn_composition_desired(&policy) || (features & LITRYN_LAYOUT_DESIRED);
    const bool letters =
        policy.letter_spacing[LITRYN_RANGE_DESIRED] || (features & LITRYN_LAYOUT_LETTERS);
    const bool fitting = (features & LITRYN_LAYOUT_FITTING) != 0;
    const bool inherited = (features & LITRYN_LAYOUT_INHERITED) != 0;
    const bool scoped = (features & LITRYN_LAYOUT_SCOPED) ||
                        (defaults.hyphenation && (features & LITRYN_LAYOUT_HYPHEN_SCOPE));
    policy.justify |= (features & LITRYN_LAYOUT_JUSTIFY) != 0;
    policy.hyphenation |= (features & LITRYN_LAYOUT_HYPHENATE) != 0;
    policy.protrusion |= (features & LITRYN_LAYOUT_PROTRUSION) != 0;
    /* Only a bound thread with this particular optical policy depends on
     * the page map. Its provisional breaks have no ordinary plan key. */
    if (q->frames && (fitting || (inherited && spine_fitting(&defaults))))
    {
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
            effective.keep_continuation = false;
            q = &effective;
        }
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
    /* The shaping this layout's is made from, with its analyses and setup, the plan store's. */
    const litryn_typesetting_result *was_shaped = NULL;
    const litryn_linebreak_result *was_breaks = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    const litryn_hyphenation_result *was_hyphens = NULL;
    const paragraph_set *was_set = NULL;
    litryn_hyphenation_report hyphens = {0};
    /* With probes among its first lines (first_line_env), this layout's first shaping, its analyses
     * and the lines chosen; the second is made from them and `shape` and the others are its. What
     * changed since the store's the first one states, as only a paragraph shaped again is a
     * probe. */
    litryn_typesetting_report probed = {0};
    litryn_linebreak_result *probed_breaks = NULL;
    litryn_hyphenation_report probed_hyphens = {0};
    litryn_typesetting_first_line *chosen = NULL;
    size_t chosen_count = 0;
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
    bool selected_plans = false;
    /* The plan store's last generation plus one before this layout, and its display's local proof
     * when the composition took the edit as one paragraph's (litryn_text_display_local). */
    const litryn_u64 plan_was = litryn_paragraph_reuse_generation(q->reuse);
    litryn_text_display_local display_local = {0};
    litryn_paragraph_line_reader plan_reader = {0};
    bool local = false; /* Which plans' inputs changed is known (litryn_frame_plan_change). */
    frame_composition frames = {.allocator = a, .request = q};
    standing_request standing = {0};
#endif

#ifdef LITRYN_TEXT_OPTIMIZER
    /* The document's own settings: what a paragraph's own change is in its key alone. */
    const litryn_u64 reuse_identity[] = {2,
                                         (litryn_u64)q->measure,
                                         q->resource_namespace,
                                         defaults.present,
                                         defaults.optimized,
                                         defaults.justify,
                                         defaults.hyphenation,
                                         defaults.protrusion,
                                         (litryn_u64)(litryn_i64)defaults.word_spacing[0],
                                         (litryn_u64)(litryn_i64)defaults.word_spacing[1],
                                         (litryn_u64)(litryn_i64)defaults.word_spacing[2],
                                         (litryn_u64)(litryn_i64)defaults.glyph_scaling[0],
                                         (litryn_u64)(litryn_i64)defaults.glyph_scaling[1],
                                         (litryn_u64)(litryn_i64)defaults.glyph_scaling[2],
                                         (litryn_u64)(litryn_i64)defaults.letter_spacing[0],
                                         (litryn_u64)(litryn_i64)defaults.letter_spacing[1],
                                         (litryn_u64)(litryn_i64)defaults.letter_spacing[2],
                                         defaults.scoring[0],
                                         defaults.scoring[1],
                                         defaults.protrusion_amounts};

#endif
    litryn_font_expansion_report expand = {0};
    litryn_tracking_report track = {0};
    litryn_margin_protrusion_report protrude = {0};
    litryn_allocator line_allocator = a;
    const litryn_margin_protrusion_result *was_protrusion = NULL;
    const litryn_line_geometry_result *was_geometry = NULL;
    const litryn_block_layout_result *was_blocks = NULL;
    /* The last layout's line records, carried where the composition's patch kept lines. */
    const carried_lines *was_carried = NULL;
    /* What this one keeps in the plan store, their memory taken before anything is made. */
    carried_shaping *shaping_kept = NULL;
    carried_lines *lines_kept = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->reuse)
    {
        line_allocator = litryn_paragraph_reuse_allocator(q->reuse);
        was_carried = (const carried_lines *)(const void *)litryn_paragraph_reuse_lines(q->reuse);
    }
    if (was_carried)
    {
        was_protrusion = was_carried->protrusion;
        was_geometry = was_carried->geometry;
        was_blocks = was_carried->blocks;
    }
#endif
    litryn_line_geometry_report lines = {0};
    litryn_block_layout_report blocks = {0};
    litryn_pagination_report pages = {0};
    litryn_publishing_flow_result *frame_flow = NULL;
    litryn_u64 flow_generation = 0; /* The plan store's generation frame_flow placed. */
    litryn_frame_lines flow_lines = {0};
    litryn_frame_selection selection = {0}; /* What frame_flow reads its lines by. */
    /* The glyph runs this layout's glyphs hold, the plan store's generation and the composition's
     * patch they were made from, kept in the store (carried_lines). */
    const litryn_driver_sequence *glyph_runs = NULL;
    litryn_u64 runs_generation = 0;
    litryn_line_compose_patch runs_patch = {0};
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
    litryn_text_cap_color *cap_colored = NULL;
    size_t cap_colored_count = 0;
    size_t color_count = 0;
    litryn_text_display_line *lines_drawn[3] = {NULL, NULL, NULL};
    size_t line_count[3] = {0, 0, 0};
    litryn_text_display_line *strokes = NULL;
    size_t stroke_count = 0;
    unsigned char *placements = NULL;
    size_t placement_bytes = 0;
    litryn_text_display_signer *signer = NULL;
    litryn_text_display_request dq = {0};
    litryn_prose_face_space *faces = NULL;
    size_t face_count = 0;
    size_t face_capacity = 0;
    litryn_prose_face_margins *margins = NULL;
    size_t margin_count = 0;
    size_t margin_capacity = 0;
    litryn_vector stated = {0}; /* The paragraphs whose setup was made again. */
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
    /* First-line styles (LANGUAGE §4), set in frames: a first shaping styles each such
     * paragraph's whole first segment (a probe), where its line's end is chosen, and a second one
     * shapes it again styled to there; an unchanged paragraph keeps its own. */
    first_line_env lined = {.request = q, .context = &context, .shared = {.known = true}};
    const bool any_lined = framed && (features & LITRYN_LAYOUT_FIRST_LINE);
    if (any_lined)
    {
        RUN(first_lines_shared(q->frames, reuse_identity,
                               sizeof(reuse_identity) / sizeof(*reuse_identity),
                               litryn_text_sequence_has_soft_hyphens(items.chunks), &lined.shared));
        sq.first_line = first_line_words;
        sq.first_line_user = &lined;
        sq.retain = true; /* So that the second shaping is made from the first. */
    }
    if (q->reuse)
    {
        const carried_shaping *held =
            (const carried_shaping *)(const void *)litryn_paragraph_reuse_shaping(q->reuse);
        if (held)
        {
            was_shaped = held->shaping;
            was_breaks = held->breaks;
            was_hyphens = held->hyphens;
            was_set = held->set.rows.sequence ? &held->set : NULL;
        }
        sq.retain = true;
        sq.source = shaping_source(q, any_lined || (features & LITRYN_LAYOUT_CAP));
        if (held && !same_first_lines(&held->lined, &lined.shared))
        {
            sq.source.from = 0; /* Any first line's end may be another. */
        }
        retained = line_allocator;
        RUN(litryn_allocate(retained, sizeof(*shaping_kept), _Alignof(carried_shaping),
                            (void **)&shaping_kept));
        RUN(litryn_allocate(retained, sizeof(*lines_kept), _Alignof(carried_lines),
                            (void **)&lines_kept));
    }
shaping:
    if (q->reuse)
    {
        /* Above the last display's too: a generation names the lines of one display alone. */
        litryn_text_display_view shown;
        sq.first_generation = litryn_paragraph_reuse_next_generation(
            q->reuse, q->previous && litryn_text_display_get(q->previous, &shown) == LITRYN_OK
                          ? shown.plan_generation
                          : 0);
    }
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    if (chosen)
    {
        RUN(litryn_typesetting_choose(retained, &sq, probed.result, chosen, chosen_count, &shape));
    }
    else
#endif
    {
        sq.previous = was_shaped;
        RUN(litryn_typesetting_shape(retained, &sq, &shape));
    }
    if (!shape.result)
    {
        goto cleanup;
    }
    if (q->verify_reuse &&
        (shape.work.kept_paragraphs || shape.work.replayed_runs || shape.work.spliced_runs))
    {
        bool equal;
        RUN(shaped_as_cold(a, &sq, shape.result, &equal));
        if (!equal)
        {
            mismatch = true;
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            goto cleanup;
        }
    }
    RUN(litryn_typesetting_get(shape.result, &context.shaped));
    context.caps = !q->frames && context.shaped.has_caps;
    if ((spaces || letters) && q->face_metrics)
    {
        RUN(litryn_layout_face_spaces(a, q, &context.shaped, &faces, &face_count, &face_capacity));
        context.faces = faces;
        context.face_count = face_count;
    }
    if (policy.protrusion && q->face_margins)
    {
        RUN(litryn_layout_face_margins(a, q, &context.shaped, &margins, &margin_count,
                                       &margin_capacity));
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
                    litryn_layout_text_origin(&items, u->logical_start, u->logical_end);
            }
        }
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_typesetting_report since = shape; /* What changed since the store's shaping. */
    if (chosen)
    {
        since.changes = probed.changes;
        since.change_count = probed.change_count;
        since.was = probed.was;
        since.previous_generation = probed.previous_generation;
        since.work.kept_paragraphs = probed.work.kept_paragraphs;
    }
    const paragraph_set *prior_setup = q->frames && q->frames->inputs_from ? was_set : NULL;
    if (q->frames)
    {
        frames.context = &context;
        litryn_stage_count *work = &r.work.stage[LITRYN_STAGE_LAYOUT_INPUTS];
        RUN(litryn_frame_setup(&frames, breaks.result, &since, prior_setup, work));
        /* Where the caller records stand-ins, each paragraph that cannot take its lanes or span
         * is set without them, and text a wrap cannot be set beside without its wraps, and the
         * frames are set up again: each clears one more, so this ends. Otherwise the first is
         * refused. */
        while (q->stand_ins && litryn_stands_in(q, &frames))
        {
            RUN(litryn_stand_in(
                a, &standing, &q, &frames,
                litryn_typesetting_paragraph_at(&context.shaped, frames.split_paragraph)
                    .logical_start));
            litryn_frame_destroy(&frames);
            frames = (frame_composition){.allocator = a, .request = q, .context = &context};
            RUN(litryn_frame_setup(&frames, breaks.result, &since, NULL, work));
        }
        context.caps = frames.caps != 0;
        r.line_oriented = frames.line_oriented;
        if (frames.refusal)
        {
            r.refusal = frames.refusal;
            r.refused_frame = frames.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE
                                  ? frames.first_framed
                                  : SIZE_MAX;
            r.logical_start =
                litryn_footnote_refusal(frames.refusal)
                    ? frames.flow.note_marks[0]
                    : litryn_typesetting_paragraph_at(&context.shaped, frames.split_paragraph)
                          .logical_start;
            goto cleanup;
        }
        RUN(litryn_frame_records(&frames));
    }
    RUN(litryn_frame_plan_change(&frames, prior_setup, &since, plan_was, &local));
#endif
    /* A footnote is set at the foot of a column of a story's frames: text set in no thread of
     * frames, a frame's own or a page's repeated text, has no column for it (LANGUAGE §8). */
    if (!q->frames)
    {
        size_t mark;
        RUN(litryn_layout_first_footnote(q, &mark));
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
    const bool soft = litryn_text_sequence_has_soft_hyphens(items.chunks);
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
            liang.generation = litryn_hyphenation_liang_registry_generation(q->hyphenation);
            if (features & (LITRYN_LAYOUT_SCOPED | LITRYN_LAYOUT_WORD_RULES))
            {
                hq.paragraph_key = hyphenation_key;
            }
            else if (items.paragraph_count)
            {
                hq.common_key = hyphenation_key(&liang, 0);
            }
        }
#endif
        RUN(litryn_hyphenation_discover(retained, &hq, &hyphens));
        if (!hyphens.result)
        {
            goto cleanup;
        }
        if (q->verify_reuse && hyphens.work.kept_paragraphs != 0)
        {
            litryn_hyphenation_request cold = hq;
            cold.previous = NULL;
#ifdef LITRYN_TEXT_LIANG
            if (cold.provider == scoped_hyphenation)
            {
                cold.paragraph_key = hyphenation_key;
            }
#endif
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
        phase(q, &r, LITRYN_TEXT_LAYOUT_COMPOSE);
        context.cap_record = q->frames && frames.caps ? litryn_frame_record_at : NULL;
        context.cap_user = &frames;
        context.cap_count = q->frames ? frames.flow.cap_count : 0;
        /* Shaping signs what it reads of a paragraph; hyphenation's word rules and the packs at
         * hand it does not, and the plans read the candidates they give. */
        litryn_typesetting_report planned = since;
        const litryn_hyphenation_report *found = chosen ? &probed_hyphens : &hyphens;
        planned.work.kept_paragraphs = found->work.kept_paragraphs;
        planned.changes = found->changes;
        planned.change_count = found->change_count;
        /* Value identity of the immutable product environment. Shape/run keys,
         * candidates and paragraph inputs are compared independently by the store. */
        litryn_paragraph_optimizer_request oq = {
            .reuse = q->reuse,
            .local_edit = local,
            .edits = local ? frames.changes.data : NULL,
            .edit_count = local ? frames.changes.length : 0,
            .hold = q->hold,
            .hold_paragraphs = q->hold_paragraphs,
            .hold_count = q->hold_count,
            .hold_measure = q->hold_measure,
            .flow = q->frames ? &frames.composed : NULL,
            .line_oriented = frames.line_oriented,
            .observe_work = q->observe_optimizer,
            .observe_work_user = q->observe_optimizer_user,
            .reuse_composition_defaults = &defaults,
            .reuse_protrusion_tables = q->protrusion_tables,
            .reuse_verify = q->verify_reuse,
            .ids = q->ids,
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
            RUN(litryn_frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                                      (void **)&frames.start_aligned));
            RUN(litryn_frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                                      (void **)&frames.fitting));
            RUN(litryn_frame_allocate(&frames, frames.settings_count, sizeof(bool), _Alignof(bool),
                                      (void **)&frames.justify_last));
            RUN(litryn_frame_allocate(&frames, frames.settings_count, sizeof(*frames.scoring),
                                      _Alignof(litryn_paragraph_scoring),
                                      (void **)&frames.scoring));
            oq.uniform_spacing = true;
            for (size_t i = 0; i < frames.settings_count; ++i)
            {
                const litryn_text_paragraph_record *own = litryn_text_paragraph_of(&items, i);
                const litryn_composition_spec *p = record_policy(&context, own);
                frames.start_aligned[i] = !p->justify;
                frames.justify_last[i] = justifies_last(p);
                frames.fitting[i] = p->protrusion;
                frames.scoring[i] = paragraph_scoring(p);
                own_scoring(p, own->paragraph_defaults, &frames.scoring[i]);
                RUN(hyphenate_zone(&context, i, p, own->paragraph_defaults,
                                   &frames.scoring[i].hyphenate_zone));
                if (frames.start_aligned[i] != frames.start_aligned[0] ||
                    frames.justify_last[i] != frames.justify_last[0] ||
                    frames.fitting[i] != frames.fitting[0])
                {
                    oq.uniform_spacing = false;
                }
            }
            oq.paragraph_scoring = frames.scoring;
            oq.paragraph_start_aligned = frames.start_aligned;
            oq.paragraph_justify_last = frames.justify_last;
            oq.paragraph_fitting = frames.fitting;
            oq.settings_count = frames.settings_count;
        }
        if (shape.work.first_line_probes)
        {
            if (chosen)
            {
                RUN(LITRYN_ERROR_INVALID_ARGUMENT); /* The second shaping chose every one. */
            }
            /* The probes' first lines, chosen, then shaped again: the second shaping is made from
             * the probes' and their analyses. */
            litryn_paragraph_optimizer_request probe = oq;
            probe.reuse = NULL;
            probe.reuse_verify = false;
            probe.ids = NULL;
            probe.shaped = NULL;
            probe.observe_work = NULL;
            chosen_count = shape.work.first_line_probes;
            RUN(litryn_allocate(a, chosen_count * sizeof(*chosen),
                                _Alignof(litryn_typesetting_first_line), (void **)&chosen));
            RUN(choose_first_lines(a, &probe, &options, &shape, chosen));
            r.first_line_probes = chosen_count;
            count_shaping(&r, &shape, &breaks);
            probed = shape;
            shape = (litryn_typesetting_report){0};
            was_breaks = probed_breaks = breaks.result;
            breaks = (litryn_linebreak_report){0};
            probed_hyphens = hyphens;
            was_hyphens = probed_hyphens.result;
            hyphens = (litryn_hyphenation_report){0};
            litryn_frame_destroy(&frames);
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
            context.cap_record = NULL;
            context.cap_count = 0;
            context.faces = NULL;
            context.face_count = 0;
            goto shaping;
        }
        if (q->frames)
        {
            RUN(litryn_learn_turned(&frames, &oq, &options,
                                    &r.work.stage[LITRYN_STAGE_LAYOUT_INPUTS]));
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
                r.logical_start =
                    litryn_typesetting_paragraph_at(&context.shaped, optimized.paragraph)
                        .logical_start;
            }
            if (optimized.outcome == LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP && q->frames &&
                optimized.paragraph < context.shaped.paragraph_count)
            {
                /* An object at its column's edge moving lines beside a wrap, at the object. */
                r.refusal = LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_ANCHOR;
                r.logical_start =
                    litryn_typesetting_paragraph_at(&context.shaped, optimized.paragraph)
                        .logical_start;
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
        selected_justification = view.justification;
        selected_expansion = view.expansion;
        selected_tracking = view.tracking;
        /* Only the store's own plan takes can share a composition patch.
         * Carry the spacing proof with that patch, even for a paragraph
         * which was placed again without changing its selected plan. */
        selected_plans = plan_was && was_carried &&
                         was_carried->protrusion_generation == plan_was &&
                         !view.totals->out_of_order;
        r.optimized = true;
        r.reuse_hits = optimized.reuse_hits;
        r.reuse_misses = optimized.reuse_misses;
        r.reuse_partner_hits = optimized.reuse_partner_hits;
        r.reuse_kept = optimized.reuse_kept;
        r.reuse_restacked = optimized.reuse_restacked;
        r.shared_spacing_ranges = optimized.shared_spacing_ranges;
        r.shared_spacing_lines = optimized.shared_spacing_lines;
        r.certified_spacing_lines = optimized.certified_spacing_lines;
        r.kept_spacing_lines = optimized.kept_spacing_lines;
        r.shared_expansion_ranges = optimized.shared_expansion_ranges;
        r.expansion_selected_lines = optimized.interactive.expansion_selected_lines;
        r.shared_expansion_lines = optimized.shared_expansion_lines;
        r.held_selection_lines = optimized.held_selection_lines;
        r.kept_expansion_lines = optimized.kept_expansion_lines;
        r.copied_paragraphs = optimized.copied_paragraphs;
        r.splice = optimized.splice;
        const litryn_edit_index *stretches = &optimized.stretches.paragraphs;
        r.splice_was = litryn_edit_index_replaced(stretches);
        r.splice_count = r.splice_was + litryn_edit_index_moved(stretches, stretches->count);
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
        RUN(litryn_layout_paragraph_diagnostics(q, &items, &view,
                                                policy.hyphenation ? &hyphens : NULL, &r));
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
    litryn_layout_regional_origins(&items, &context.shaped, &r);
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
    /* Tracking publishes only nonzero deltas. The untracked view borrows the
     * expansion's line totals without visiting its lines again. */
    r.tracked_pairs = tracking_view.adjustment_count;
    r.overfull_lines = tracking_view.overfull_lines;
    if (tracking_view.records)
    {
        r.work.stage[LITRYN_STAGE_COMPOSER].walked +=
            tracking_view.adjustment_count + tracking_view.line_count;
    }
    litryn_margin_protrusion_request pq = {.tracking = selected_tracking,
                                           .policy = policy.protrusion ? scoped_protrusion : NULL,
                                           .policy_user = &context,
                                           .previous = was_protrusion};
#ifdef LITRYN_TEXT_OPTIMIZER
    pq.selected_plans = selected_plans;
#endif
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
    litryn_line_compose_view composed_view;
    RUN(litryn_line_compose_get(spacing_view.composition, &composed_view));
    r.optical_edges = protrusion_view.aligned_count;
    r.protrusion_certified_lines = protrude.work.certified_lines;
    r.protrusion_advance_checks = protrude.work.advance_checks;
    r.work.stage[LITRYN_STAGE_LINE_GEOMETRY].walked += protrude.work.adjustments_checked;
    if (q->verify_reuse)
    {
        /* Independently count the nonzero adjustments on aligned edges. */
        size_t edges = 0;
        litryn_typesetting_view shaped_view;
        RUN(litryn_typesetting_get(shape.result, &shaped_view));
        litryn_line_compose_line_reader composed_lines =
            litryn_line_compose_lines_read(&composed_view);
        for (size_t i = 0; i < protrusion_view.adjustment_count; ++i)
        {
            const litryn_margin_protrusion_adjustment av =
                litryn_margin_protrusion_adjustment_at(&protrusion_view, i);
            const litryn_margin_protrusion_adjustment *adjustment = &av;
            const bool rtl =
                (litryn_typesetting_paragraph_at(
                     &shaped_view,
                     litryn_line_compose_read_paragraph(&composed_lines, adjustment->line))
                     .base_level &
                 1u) != 0;
            const bool aligned =
                litryn_justification_line_at(&spacing_reader, adjustment->line).optical_justify ||
                (rtl == (adjustment->side == LITRYN_MARGIN_PROTRUSION_RIGHT));
            edges += aligned && adjustment->amount != 0;
        }
        if (edges != r.optical_edges)
        {
            RUN(LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    const bool stating = q->frames && frames.patched && was_carried && was_set &&
                         was_carried->inputs == was_set->inputs;
#endif
    litryn_line_geometry_request lq = {.protrusion = protrude.result,
                                       .font_metrics = q->metrics,
                                       .font_metrics_user = q->metrics_user,
                                       .strut = q->strut,
                                       .strut_user = q->strut_user,
                                       .previous = was_geometry,
                                       .ids = q->ids,
                                       .verify = q->verify_reuse};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        lq.strut = litryn_frame_strut;
        lq.strut_user = &frames;
        if (stating)
        {
            RUN(litryn_vector_init(&stated, a, sizeof(size_t), _Alignof(size_t)));
            const litryn_edit_range *edits = frames.changes.data;
            size_t shift = 0;
            for (size_t i = 0; i < frames.changes.length; ++i)
            {
                const size_t first = edits[i].start + shift;
                const size_t pair[2] = {first, first + edits[i].length};
                if (edits[i].length)
                {
                    RUN(litryn_vector_append(&stated, pair, 2));
                }
                shift += edits[i].length - (edits[i].end - edits[i].start);
            }
            lq.struts_stated = true;
            lq.strut_ranges = stated.data;
            lq.strut_range_count = stated.length / 2;
        }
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
        cold.ids = NULL;
        litryn_line_geometry_report fresh = {0};
        RUN(litryn_line_geometry_build(a, &cold, &fresh));
        const bool equal = litryn_line_geometry_equal(lines.result, fresh.result);
        litryn_line_geometry_destroy(fresh.result);
        if (!equal)
        {
            RUN(LITRYN_ERROR_INVALID_ARGUMENT);
        }
    }
    litryn_block_layout_request bq = {.geometry = lines.result,
                                      .spacing = q->spacing,
                                      .spacing_user = q->spacing_user,
                                      .previous = was_blocks,
                                      .ids = q->ids,
                                      .verify = q->verify_reuse};
#ifdef LITRYN_TEXT_OPTIMIZER
    if (q->frames)
    {
        bq.spacing = litryn_frame_spacing;
        bq.spacing_user = &frames;
        /* A paragraph's spacing is its inputs' (litryn_frame_spacing). */
        bq.spacing_stated = stating;
        bq.spacing_ranges = stated.data;
        bq.spacing_range_count = stated.length / 2;
    }
#endif
    RUN(litryn_block_layout_build(line_allocator, &bq, &blocks));
    if (!blocks.result)
    {
        goto cleanup;
    }
    if (q->verify_reuse && blocks.work.carried_paragraphs)
    {
        /* The oracle: built without the carried paragraphs, every record the same. */
        litryn_block_layout_request cold = bq;
        cold.previous = NULL;
        cold.ids = NULL;
        litryn_block_layout_report fresh = {0};
        RUN(litryn_block_layout_build(a, &cold, &fresh));
        const bool equal = litryn_block_layout_equal(blocks.result, fresh.result);
        litryn_block_layout_destroy(fresh.result);
        if (!equal)
        {
            RUN(LITRYN_ERROR_INVALID_ARGUMENT);
        }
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
        litryn_publishing_flow_plan plan;
        RUN(litryn_layout_flow_plan(&frames, q, &selected, &flow_lines, &selection, &plan));
        litryn_publishing_flow_request flow_request = {.publishing = q->frames->publishing,
                                                       .story = q->frames->story,
                                                       .layout = blocks.result,
                                                       .plan = &plan};
        /* Every paragraph outside the composition's stretches stands as the plan store's last
         * generation placed it, whose flow is kept. */
        if (optimized.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was && was_carried &&
            was_carried->flow && was_carried->flow_generation == plan_was)
        {
            flow_request.previous = was_carried->flow;
            flow_request.changed = &optimized.stretches.lines;
        }
        /* With a plan store the flow is kept in its allocator for the next layout to read. */
        RUN(litryn_publishing_flow_build(line_allocator, &flow_request, &frame_flow));
        flow_generation = litryn_paragraph_reuse_generation(q->reuse);
        litryn_publishing_flow_view view;
        RUN(litryn_publishing_flow_get(frame_flow, &view));
        if (q->verify_reuse && flow_request.previous)
        {
            /* The oracle: made without it, every column holds the same lines. */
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
        RUN(aligned_frames(q->frames, &frames, &selected, &view, &r));
        if (r.refusal)
        {
            goto cleanup;
        }
        if (context.optical)
        {
            RUN(optical_placement(optical, &frames, &composed_view, frame_flow, &r));
            if (optical->retry)
            {
                goto cleanup;
            }
        }
        r.overset = view.overset;
        r.body_lines = frames.note_line ? frames.note_line : view.line_count;
        r.placed_lines = view.placed_lines;
        r.grown = view.grown;
        if (view.overset)
        {
            /* The first unplaced line: the placed lines come first, the text's and then, once
             * every one of those is placed, the notes'. */
            const size_t first = view.placed_lines;
            /* At the start of the paragraph holding it. */
            for (size_t k = 0; k < selected.paragraph_count && r.overset_start == SIZE_MAX; ++k)
            {
                const litryn_paragraph_optimizer_paragraph read_p =
                    litryn_paragraph_optimizer_paragraph_at(selected.result, k);
                const litryn_paragraph_optimizer_paragraph *p = &read_p;
                if (first >= p->first_line && first - p->first_line < p->line_count &&
                    p->input_paragraph < context.shaped.paragraph_count)
                {
                    r.overset_start =
                        litryn_typesetting_paragraph_at(&context.shaped, p->input_paragraph)
                            .logical_start;
                }
            }
        }
        size_t areas;
        litryn_note_areas_totals(selected.areas, &areas, &r.held_note_lines);
        /* The last frame holding a line: with footnotes a carry may go past the text's. The
         * columns follow the thread, the areas after it. */
        for (size_t k = view.column_count; k > 0; --k)
        {
            const litryn_publishing_flow_column *column = &view.columns[k - 1];
            if (column->line_count)
            {
                r.last_frame = r.last_frame == SIZE_MAX || column->box.frame > r.last_frame
                                   ? column->box.frame
                                   : r.last_frame;
                if (!column->area_of)
                {
                    break;
                }
            }
        }
        if (view.overset)
        {
            size_t text = view.column_count;
            while (text && view.columns[text - 1].area_of)
            {
                --text;
            }
            r.standing_lines = view.placed_lines - (text ? view.columns[text - 1].line_count : 0);
            while (text > 1 && !view.columns[text - 2].line_count)
            {
                --text;
            }
            r.standing_frame = text > 1 ? view.columns[text - 2].box.frame : SIZE_MAX;
        }
        if (q->placed)
        {
            const litryn_text_layout_placed placement = {&view, &composed_view};
            bool go_on = true;
            RUN(q->placed(q->placed_user, &r, &placement, &go_on));
            r.placement_stopped = !go_on;
            if (!go_on)
            {
                goto cleanup;
            }
        }
        /* The text's objects that stand apart from its lines. One whose wrap reaches text that
         * takes none stands in as any wrap does: the text is already set as if it did not. */
        litryn_frame_reached reached;
        RUN(litryn_frame_laid_objects(&frames, &selected, frame_flow, q->objects, &reached));
        if (reached.refused)
        {
            const litryn_text_layout_stand_in stood = {
                frames.object_refusal,
                litryn_typesetting_paragraph_at(&context.shaped, frames.object_refused)
                    .logical_start};
            const bool baseline = stood.refusal == LITRYN_TEXT_LAYOUT_REFUSAL_FRAME_BASELINE;
            if (baseline || !q->stand_ins)
            {
                r.refusal = stood.refusal;
                r.refused_frame = baseline ? frames.first_framed : SIZE_MAX;
                r.logical_start = stood.logical_start;
                goto cleanup;
            }
            RUN(litryn_vector_append(q->stand_ins, &stood, 1));
        }
        if (reached.note != SIZE_MAX && q->stand_ins)
        {
            const litryn_text_layout_stand_in stood = {
                LITRYN_TEXT_LAYOUT_REFUSAL_WRAP_NOTES,
                litryn_typesetting_paragraph_at(&context.shaped, reached.note).logical_start};
            RUN(litryn_vector_append(q->stand_ins, &stood, 1));
        }
    }
    else
#endif
    {
        /* Bound nominal empty-page stepping before pagination allocates or walks it. */
        litryn_block_layout_reader stacked;
        litryn_layout_unit extent;
        RUN(litryn_block_layout_read(blocks.result, &stacked));
        RUN(litryn_block_layout_extent(&stacked, &extent));
        if ((litryn_u64)(extent / q->page_extent) + (extent % q->page_extent != 0 ? 1U : 0U) >
            limits.pages)
        {
            s = LITRYN_ERROR_LIMIT;
            goto cleanup;
        }
        RUN(litryn_pagination_build(a, &(litryn_pagination_request){blocks.result, q->page_extent},
                                    &pages));
        r.body_lines = block_view.line_count;
        r.placed_lines = block_view.line_count;
    }
    /* Where each paragraph's unjustified lines sit: a placement is its own, never inherited. A
     * justified paragraph's justified lines fill their measure; its others take the placement.
     * A caption's one line, where it has one, sits by its figure's (LANGUAGE §8): its 1 + that
     * placement above the two bits of its own (litryn_glyph_geometry_request.placements), decided
     * where each line is placed, after composition. */
    const bool may_place = (features & LITRYN_LAYOUT_PLACEMENT) ||
                           (inherited && (litryn_composition_line_placement(&defaults, false) ||
                                          litryn_composition_line_placement(&defaults, true)));
    for (size_t i = 0; may_place && i < items.paragraph_count && !placements; ++i)
    {
        const litryn_composition_spec *policy_at = paragraph_policy(&context, i);
        if (line_placement(&context, policy_at, i) ||
            litryn_text_paragraph_of(&items, i)->lone_placement)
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
                                        litryn_text_paragraph_of(&items, i)->lone_placement << 2);
    }
    /* What any context of the story draws: a decoration, colour or stroke none has gives no span,
     * and the walk over the story that finds spans is not made for it. */
    const litryn_typography_summary drawn = litryn_typography_summary_of(items.typography);
    /* Decorations and the display request come first: with plan identities, a signer reads them
     * as geometry places each page, and a page matching the story's last display is taken from it
     * instead of built. */
    {
        static const litryn_u32 kinds[LITRYN_TEXT_STRIKE_KINDS] = {
            LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE, LITRYN_TYPOGRAPHY_OVERLINE};
        litryn_text_display_strike *spans[LITRYN_TEXT_STRIKE_KINDS] = {0};
        size_t counts[LITRYN_TEXT_STRIKE_KINDS] = {0};
        if (drawn.decorations & (kinds[0] | kinds[1] | kinds[2]))
        {
            RUN(litryn_text_strike_intervals(a, &items, kinds, spans, counts));
        }
        strikes = spans[0];
        strike_count = counts[0];
        underlines = spans[1];
        underline_count = counts[1];
        overlines = spans[2];
        overline_count = counts[2];
    }
    RUN(litryn_text_cap_colors(a, &items, shape.result, &cap_colored, &cap_colored_count));
    if (drawn.colored || cap_colored_count)
    {
        RUN(litryn_text_color_intervals(a, &items, cap_colored, cap_colored_count, &colors,
                                        &color_count));
    }
    {
        /* By litryn_text_rule_kind: strike, underline, overline. */
        static const litryn_u32 kinds[3] = {LITRYN_TYPOGRAPHY_STRIKE, LITRYN_TYPOGRAPHY_UNDERLINE,
                                            LITRYN_TYPOGRAPHY_OVERLINE};
        for (size_t k = 0; k < 3; ++k)
        {
            if (drawn.decorations & kinds[k])
            {
                RUN(litryn_text_line_intervals(a, &items, kinds[k], &lines_drawn[k],
                                               &line_count[k]));
            }
        }
    }
    if (drawn.stroked)
    {
        RUN(litryn_text_stroke_intervals(a, &items, &strokes, &stroke_count));
    }
    /* Geometry asks the signer about reuse before display capture. */
    dq = (litryn_text_display_request){
        .source_records = q->source_records,
        .verify = q->verify_reuse,
        .ids = q->ids,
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
        RUN(litryn_layout_display_signer(a, q, &optimized, &composed_view, frame_flow, pages.result,
                                         plan_was, &display_local, &plan_reader, &dq, &signer));
    }
#endif
    size_t cap_count = 0;
#ifdef LITRYN_TEXT_OPTIMIZER
    cap_count = frames.flow.cap_count;
#endif
    dq.exact_pages = q->exact_pages;
    dq.exact_set = q->exact_set;
    dq.exact_from = q->exact_from;
    dq.exact_prefix = q->exact_prefix;
    dq.asked_from = q->asked_from;
    dq.asked_end = q->asked_end;
    dq.exact_given = q->exact_given;
    dq.exact_pending = q->exact_pending;
    dq.exact_sources = q->exact_sources;
    dq.exact_source_count = q->exact_source_count;
    dq.sources_read_later = q->sources_read_later;
    dq.note_paragraph = frames.note_paragraph < frames.paragraphs ? frames.note_paragraph : 0;
    litryn_glyph_geometry_request geometry_request = {
        .reuse = signer ? litryn_text_display_sign_page : NULL,
        .take = signer ? litryn_text_display_take_page : NULL,
        .took = signer ? litryn_text_display_took_page : NULL,
        .defer = litryn_text_display_signer_defers(signer) ? litryn_text_display_defer_page : NULL,
        .late =
            litryn_text_display_signer_defers(signer) ? litryn_text_display_sign_deferred : NULL,
        .reuse_user = signer,
        .verify_take = q->verify_reuse,
        /* Pages past those the capture makes exact are left pending (PUBLISHING "Pending
         * pages"); the continuation builds them. */
        .stop = litryn_text_display_stops(&dq) ? litryn_text_display_stop : NULL,
        .stop_user = &dq,
        .pagination = pages.result,
        .flow = frame_flow,
        /* Start alignment follows the paragraph's direction with or without a record. */
        .logical_start = true,
        .placements = placements,
        .placement_count = placements ? items.paragraph_count : 0,
        .cap_count = cap_count};
#ifdef LITRYN_TEXT_OPTIMIZER
    geometry_frames(&geometry_request, q, &frames);
#else
    geometry_frames(&geometry_request, q, NULL);
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    /* The runs the last layout's glyphs held, taken where the composition still holds them, and
     * where its lines may be new: its patch of the composition they were made from (its own, or
     * the one it keeps from the composition the display read, across layouts that made no
     * glyphs), else every line. */
    litryn_edit_range every_line; /* A change of all of them, */
    size_t unmoved = 0;           /* none before it. */
    if (q->reuse && optimized.result && was_carried && was_carried->runs)
    {
        litryn_line_compose_patch patch;
        RUN(litryn_line_compose_patch_get(spacing_view.composition, &patch));
        bool patched = patch.from && patch.from == was_carried->runs_stamp;
        if (!patched)
        {
            RUN(litryn_line_compose_reach_get(spacing_view.composition, &patch));
            patched = patch.from && patch.from == was_carried->runs_stamp;
        }
        if (patched || was_carried->runs_generation == plan_was)
        {
            size_t held[LITRYN_DRIVER_SPACES];
            litryn_driver_sequence_totals(was_carried->runs, held);
            every_line = (litryn_edit_range){.end = held[0], .length = composed_view.line_count};
            geometry_request.runs = was_carried->runs;
            geometry_request.changed_lines =
                patched ? patch.made.lines : (litryn_edit_index){&every_line, &unmoved, 1};
        }
    }
    geometry_request.run_allocator = q->reuse ? litryn_paragraph_reuse_allocator(q->reuse) : a;
    geometry_request.verify_runs = q->verify_reuse;
#endif
    RUN(litryn_glyph_geometry_build(a, &geometry_request, &glyphs));
#ifdef LITRYN_TEXT_OPTIMIZER
    glyph_runs = litryn_glyph_geometry_runs(glyphs.result);
    litryn_driver_sequence_hold(glyph_runs);
    runs_generation = q->reuse ? litryn_paragraph_reuse_generation(q->reuse) : 0;
    RUN(litryn_line_compose_patch_get(spacing_view.composition, &runs_patch));
#endif
    litryn_glyph_geometry_view glyph_view;
    RUN(litryn_glyph_geometry_get(glyphs.result, &glyph_view));
    r.line_usage_count = glyph_view.line_count < LITRYN_COMPOSITION_DIAGNOSTIC_LINES
                             ? glyph_view.line_count
                             : LITRYN_COMPOSITION_DIAGNOSTIC_LINES;
    for (size_t i = 0; i < r.line_usage_count; ++i)
    {
        const litryn_glyph_placed_range *on =
            litryn_glyph_placed_find(glyph_view.placed, NULL, glyph_view.placed_count, i, true);
        if (!on || !litryn_glyph_geometry_page_placed(&glyph_view, on->page))
        {
            r.line_usage_count = i; /* A page out of view: its lines have no places to report. */
            break;
        }
        const litryn_glyph_geometry_line g_at = litryn_glyph_geometry_line_at(&glyph_view, i);
        const litryn_glyph_geometry_line *g = &g_at;
        const litryn_justification_line j_line =
            litryn_justification_line_at(&spacing_reader, g->composition_line);
        const litryn_justification_line *j = &j_line;
        const litryn_tracking_line t_read =
            litryn_tracking_line_at(&tracking_view, g->composition_line);
        const litryn_tracking_line *t = &t_read;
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
                .glyphs = glyphs.result,
                .pages = pages.result,
                .track = track.result,
                .expand = expand.result,
                .justify = justify.result,
                .compose = compose.result,
                .signer = signer,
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
            /* Its runs are walked: what they were walked from is read no more, and goes. */
            continued->geometry.runs = NULL;
            continued->geometry.changed_lines = (litryn_edit_index){0};
            continued->dq.local = dq.local ? &continued->local : NULL;
            continued->plan_reader = (litryn_paragraph_line_reader){.result = continued->optimized};
            continued->dq.plan_user = dq.plan_user ? &continued->plan_reader : NULL;
            continued->flow_reader =
                (litryn_frame_lines){.reader = {.result = continued->optimized}};
            continued->selection = selection;
            continued->selection.lines = &continued->flow_reader;
            continued->selection.frames = selection.frames ? &continued->frames : NULL;
            litryn_publishing_flow_rebind(frame_flow, NULL, &continued->selection);
            (void)litryn_text_display_signer_rebind(signer, &continued->dq, NULL);
            if (q == &standing.request)
            {
                /* The request the text is set by, where something stands in, goes along. */
                q = &continued->standing.request;
                continued->standing.request.frames = &continued->standing.frames;
                continued->frames.request = q;
            }
            glyphs.result = NULL;
            pages.result = NULL;
            track.result = NULL;
            expand.result = NULL;
            justify.result = NULL;
            compose.result = NULL;
            signer = NULL;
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
    count_shaping(&r, &shape, &breaks);
    count_stages(&r, &protrude, &lines, &blocks, frame_flow, &glyphs);
    litryn_vector_destroy(&stated);
#ifdef LITRYN_TEXT_OPTIMIZER
    count_composer(&r, &hyphens, &optimized);
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_deallocate(a, chosen, chosen_count * sizeof(*chosen),
                      _Alignof(litryn_typesetting_first_line));
#endif
    litryn_text_display_signer_destroy(signer);
    litryn_deallocate(a, faces, face_capacity * sizeof(*faces), _Alignof(litryn_prose_face_space));
    litryn_deallocate(a, margins, margin_capacity * sizeof(*margins),
                      _Alignof(litryn_prose_face_margins));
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
                      _Alignof(litryn_text_cap_color));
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
#ifdef LITRYN_TEXT_OPTIMIZER
    /* This layout's line records take the last ones' place in the store. */
    if (lines_kept && s == LITRYN_OK && protrude.result)
    {
        *lines_kept = (carried_lines){
            .record = {.references = 1, .destroy = lines_destroy},
            .allocator = line_allocator,
            .protrusion = protrude.result,
            .protrusion_generation = r.optimized ? litryn_paragraph_reuse_generation(q->reuse) : 0,
            .geometry = lines.result,
            .inputs = q->frames && lines.result ? q->frames->inputs : 0,
            .blocks = blocks.result,
            .flow = frame_flow,
            .flow_generation = flow_generation,
            .runs = glyph_runs,
            .runs_generation = runs_generation,
            .runs_stamp = runs_patch.stamp};
        if (!glyph_runs && was_carried)
        {
            /* A layout that made no glyphs keeps the last ones. */
            lines_kept->runs = was_carried->runs;
            litryn_driver_sequence_hold(lines_kept->runs);
            lines_kept->runs_generation = was_carried->runs_generation;
            lines_kept->runs_stamp = was_carried->runs_stamp;
        }
        protrude.result = NULL;
        lines.result = NULL;
        blocks.result = NULL;
        frame_flow = NULL;
        glyph_runs = NULL;
        litryn_paragraph_reuse_keep_lines(q->reuse, &lines_kept->record);
    }
    else
    {
        litryn_deallocate(line_allocator, lines_kept, lines_kept ? sizeof(*lines_kept) : 0,
                          _Alignof(carried_lines));
        lines_kept = NULL;
    }
    /* And its shaping, with the plans made from it, which the store holds even when a later stage
     * fails: a layout that fails before them leaves both as they were. */
    if (shaping_kept && shape.result && !mismatch && (s == LITRYN_OK || optimized.result))
    {
        *shaping_kept = (carried_shaping){.record = {.references = 1, .destroy = shaping_destroy},
                                          .allocator = retained,
                                          .shaping = shape.result,
                                          .breaks = breaks.result,
                                          .hyphens = hyphens.result,
                                          .lined = lined.shared};
        /* With probes, the next layout finds which: any first line's end may be another. */
        shaping_kept->lined.known = lined.shared.known && !shape.work.first_line_probes;
        const paragraph_set *set = continued ? &continued->frames.set : &frames.set;
        if (s == LITRYN_OK && q->frames && q->frames->inputs && set->rows.sequence)
        {
            keep_setup(shaping_kept, set, q->frames);
        }
        shape.result = NULL;
        breaks.result = NULL;
        hyphens.result = NULL;
        litryn_paragraph_reuse_keep_shaping(q->reuse, &shaping_kept->record);
    }
    else
    {
        litryn_deallocate(retained, shaping_kept, shaping_kept ? sizeof(*shaping_kept) : 0,
                          _Alignof(carried_shaping));
        shaping_kept = NULL;
    }
    litryn_driver_sequence_drop(glyph_runs);
#endif
    litryn_publishing_flow_destroy(frame_flow);
    litryn_block_layout_destroy(blocks.result);
    litryn_line_geometry_destroy(lines.result);
    litryn_margin_protrusion_destroy(protrude.result);
    litryn_tracking_destroy(track.result);
    litryn_font_expansion_destroy(expand.result);
    litryn_justification_destroy(justify.result);
    litryn_line_compose_destroy(compose.result);
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_frame_destroy(&frames);
    litryn_standing_destroy(a, &standing);
    litryn_paragraph_optimizer_destroy(optimized.result);
#endif
#ifdef LITRYN_TEXT_LIANG
    litryn_hyphenation_liang_exceptions_destroy(exceptions);
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_hyphenation_destroy(hyphens.result);
    litryn_hyphenation_destroy(probed_hyphens.result);
    litryn_linebreak_destroy(probed_breaks);
    litryn_typesetting_destroy(probed.result);
#endif
    (void)mismatch;
    litryn_linebreak_destroy(breaks.result);
    litryn_typesetting_destroy(shape.result);
#ifdef LITRYN_TEXT_OPTIMIZER
    if (continued && s == LITRYN_OK && lines_kept && shaping_kept)
    {
        litryn_paragraph_reuse_record_hold(&lines_kept->record);
        litryn_paragraph_reuse_record_hold(&shaping_kept->record);
        continued->carried = lines_kept;
        continued->shaped = shaping_kept;
        continued->report = r;
        continued->report.display = NULL;
        continued->report.continued_inputs = q->frames ? q->frames->inputs : 0;
        r.continuation = continued;
        continued = NULL;
    }
#endif
    litryn_text_layout_continuation_destroy(continued);
    if (s == LITRYN_OK)
    {
        *out = r;
    }
    return s;
#undef RUN
}
