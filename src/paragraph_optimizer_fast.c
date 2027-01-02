#include "font_expansion_internal.h"
#include "lineflow_internal.h"
#include "paragraph_fast.h"
#include "paragraph_optimizer_internal.h"
#include "paragraph_score.h"
#include "paragraph_search_oracle.h"
#include "tracking_internal.h"
#include "typesetting_rows.h"

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_evaluated evaluated;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Exceeds the rounding of joining two measured ranges, so a retirement inequality
 * stays strict in exact layout units along every exchange link. A line's width rounds each
 * measurement group once, a patch's glyphs joined with its run's slice (PARAGRAPH_OPTIMIZATION
 * "Measurement groups"); splitting the line from i to d at m splits one group, the patches at i
 * and d standing on both sides, so with advances of one sign the parts still sum to within one
 * unit of the whole. */
#define RETIREMENT_MARGIN ((litryn_layout_unit)4)

/* What glyph scaling gives the patch at one edge of a line (PARAGRAPH_OPTIMIZATION "Measurement
 * groups"), whatever the rest of the line is. */
typedef struct line_scaling
{
    bool read, refused;                 /* Refused: the policy's answer for it is no limit. */
    litryn_layout_unit stretch, shrink; /* Of its groups, but the one that joins the text (its */
    litryn_u32 origins;                 /* origins; litryn_flow_side.joins). */
} line_scaling;

/* What it gives the runs after a line's first one and before run `end`, zero for none, each of them
 * whole. */
typedef struct whole_scaling
{
    size_t end;
    litryn_layout_unit stretch, shrink;
} whole_scaling;

/* What one edge of a line hangs (protrusion), the policy asked with nothing at the other. */
typedef struct line_hang
{
    bool read, certified;
    litryn_optical_fitting_allowance allowance;
} line_hang;

/* How far into its paragraph one side of a line stands (PARAGRAPH_OPTIMIZATION "Short lines"): its
 * line is as wide as its end is past its start, within SHORT_ROUNDING, each side's patch counted.
 * Not `known` where the index does not hold the lines or they are too wide to add up. */
typedef struct line_place
{
    bool known;
    size_t composed; /* The paragraph's clusters before there that only composition measures. */
    litryn_layout_unit at;
} line_place;

/* What every line from one start has in common, read once, as what every line to one end has is
 * (line_end); a line is worked out from the two (PARAGRAPH_OPTIMIZATION "A line from its two
 * ends"). A line starts with the text itself or with `prefix`, the rest of the word that the line
 * before it breaks: a patch, or the index's text again (`original`), which is no other than none.
 * Without `held` the index does not hold the lines, and they are composed. */
typedef struct line_start
{
    litryn_compose_prefix *prefix;
    bool read, held, original;
    bool rtl;    /* The paragraph's direction. */
    bool spaced; /* The rest ends in a space, which a line without text past it drops. */
    bool safe;   /* What is reshaped before a line's end may reach back to the rest's end. */
    size_t start, floor;   /* The lines' first byte; where the rest ends, `start` without one. */
    size_t text, first;    /* Where their text of the index starts, and its cluster there. */
    litryn_flow_side side; /* Of that text, `run` SIZE_MAX at the paragraph's end. */
    /* The points before that cluster, less what the patch's own spaces give. */
    size_t bad, unsuppressed, suppressed;
    litryn_layout_unit stretch, shrink;
    size_t patch; /* The patch among tracking_sides, SIZE_MAX for none. */
    litryn_layout_unit width;
    litryn_fixed_tracking_span tracking;
    line_scaling scaling;
    whole_scaling whole; /* As far as a line from here asked last (scale_whole). */
    line_hang hang;
    line_place place;
} line_start;

/* The other side, of the lines that end at one candidate, with a patch or (`patch` NULL) none. */
typedef struct line_end
{
    litryn_compose_prepared_boundary *patch;
    bool read, held;
    bool refused; /* The break is certified to have no patch: no line ends here. */
    bool forced;  /* An empty line follows: a forced break ends the paragraph. */
    bool spaces;  /* Letter spacing or desired spacing is among its text's or its patch's. */
    /* The patch is one for every line from `from` on, but after the rest of a word only as `reach`
     * allows (sides_meet). */
    bool bounded;
    size_t from, reach;
    size_t text, last;   /* Where the lines' text of the index stops: one past its last cluster; */
    size_t suffix, kept; /* and the same less the spaces that end the line, which it drops. */
    litryn_flow_side whole,
        side;   /* Of all that text, `run` SIZE_MAX where the paragraph has none */
    bool drops; /* before it; and of the kept, where that is another. */
    /* The points after the last cluster; after the last kept one; and before the first dropped. */
    size_t bad, suppressed, negative;
    size_t unsuppressed;
    litryn_layout_unit stretch, shrink;
    size_t dropped;
    /* From cluster `reset` on, what the lines keep of the text stands at the paragraph's level (UAX
     * #9, rule L1); before it, one past the last cluster that does so of itself. One past the last
     * that would keep its own level at any line's end. */
    size_t reset, based, keeps;
    size_t patched; /* The patch among tracking_sides, SIZE_MAX for none. */
    litryn_layout_unit width, kept_width;
    litryn_fixed_tracking_span tracking;
    line_scaling scaling;
    line_hang hang;
    line_place place; /* Of what the lines keep. */
} line_end;

typedef struct active_group
{
    size_t byte, first, count, best;
    litryn_u64 score, overflow;
    litryn_u32 parts; /* With score, a componentwise ceiling: at least every state's. */
    size_t automatic, discretionaries, lines;
    bool folded, guard;
    bool shared;                  /* Its states have one future, and `best` is set (frontier). */
    bool midpoint;                /* An older group retired against this boundary. */
    litryn_layout_unit shortfall; /* A midpoint's (retirement_point). */
    bool retiring;                /* Retired at the destination being searched (search_segment). */
    /* Retiring: the least overflow its states' lines to the destination have, and where tabs stand
     * in them, the least width of one without what those advance, else INT64_MAX (dead_start). */
    litryn_u64 retiring_overflow;
    litryn_layout_unit retiring_text;
    /* Parked (dead_start): no line from it is admitted to a base end, nor to one whose patch begins
     * at parked_end or later and proves it (dead_from), SIZE_MAX where no patch does: each
     * overflows by parked_bound or more. */
    bool parked;
    size_t parked_end;
    litryn_layout_unit parked_bound;
    size_t best_lines; /* Its candidate's (the root's line count for the root group). */
    bool opens;        /* At a mandatory break: its lines start afresh (line_from). */
    bool stands;       /* A state of it may still set the segment (litryn_optimizer_stands). */
    line_start line;   /* What its lines have in common, read when the first end asks. */
} active_group;

/* What a line's patch gives it: `count` clusters, less a dropped suffix, the first and the last of
 * them in physical order. */
typedef struct tracking_side
{
    litryn_tracking_intrinsic_cluster first, last;
    tracking_total stretch, shrink;
    size_t count;
    litryn_layout_unit space_stretch, space_shrink;
    unsigned char level; /* Of them all. */
    bool edged;          /* Each may be its line's edge: no glyph of the patch advances backward. */
    bool tracked;        /* The letter spacing of its pairs is certified. */
    /* A character of them keeps its level wherever a line ends (UAX #9, rule L1), and after the
     * last such one comes one that takes the paragraph's where its line ends there. */
    bool keeps, resets;
    bool spacing_valid;
    /* Desired spacing (LANGUAGE §6) of the piece's own clusters, as composition sets it (its
     * suppressed suffix taking no word spacing), and its first and last clusters' letter classes,
     * which pair with the clusters it joins. */
    bool desired_valid;
    litryn_layout_unit desired;
    litryn_desired_class desired_first, desired_last;
} tracking_side;

typedef struct cluster_block
{
    void *data;
    size_t size;
} cluster_block;

#define CLUSTER_BLOCK_BYTES ((size_t)1 << 20)

/* bytes at align from block *block_at, else from the next block, which is made (or remade
 * larger) when it cannot hold them: storage that never moves while its paragraph searches. */
static litryn_result cluster_carve(litryn_vector *blocks, size_t *block_at, size_t *used,
                                   size_t bytes, size_t align, void **out)
{
    cluster_block *b = blocks->data;
    size_t k = *block_at;
    size_t at = k < blocks->length ? (*used + align - 1) / align * align : 0;
    if (k >= blocks->length || at > b[k].size || bytes > b[k].size - at)
    {
        k = k < blocks->length ? k + 1 : 0;
        at = 0;
        if (k == blocks->length || b[k].size < bytes)
        {
            const size_t size = bytes > CLUSTER_BLOCK_BYTES ? bytes : CLUSTER_BLOCK_BYTES;
            TRY(litryn_vector_reserve(blocks, blocks->length + 1));
            b = blocks->data;
            cluster_block made = {NULL, size};
            TRY(litryn_allocate(blocks->allocator, size, _Alignof(max_align_t), &made.data));
            if (k == blocks->length)
            {
                TRY(litryn_vector_append(blocks, &made, 1)); /* Reserved: cannot fail. */
            }
            else
            {
                litryn_deallocate(blocks->allocator, b[k].data, b[k].size, _Alignof(max_align_t));
                b[k] = made;
            }
        }
    }
    *block_at = k;
    *out = (unsigned char *)((cluster_block *)blocks->data)[k].data + at;
    *used = at + bytes;
    return LITRYN_OK;
}

static void cluster_blocks_destroy(litryn_vector *blocks)
{
    const cluster_block *b = blocks->data;
    for (size_t k = 0; k < blocks->length; ++k)
    {
        litryn_deallocate(blocks->allocator, b[k].data, b[k].size, _Alignof(max_align_t));
    }
    litryn_vector_destroy(blocks);
}

litryn_result litryn_optimizer_point_storage(litryn_optimizer_fast_index *f, size_t count,
                                             size_t width, size_t alignment, void **out)
{
    if (count > SIZE_MAX / width || alignment > _Alignof(max_align_t))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    return cluster_carve(&f->blocks, &f->block_at, &f->block_used, count * width, alignment, out);
}

static space_point *space_at(const builder *b, size_t i)
{
    const litryn_optimizer_fast_index *f = b->fast;
    if (i < f->first || i >= f->end)
    {
        return NULL;
    }
    if (f->places && (i < f->from || i >= f->to))
    {
        litryn_optimizer_read_points(b, i);
    }
    return &f->entries[i - f->first];
}

static const tracking_point *pair_at(const builder *b, size_t i)
{
    const litryn_optimizer_fast_index *f = b->fast;
    return f->pairs && space_at(b, i) ? &f->pairs[i - f->first] : NULL;
}

static litryn_result tracking_total_difference(tracking_total a, tracking_total z,
                                               tracking_total *out)
{
    litryn_u64 borrow = a.low < z.low;
    if (a.high < z.high || a.high - z.high < borrow)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (tracking_total){.low = a.low - z.low, .high = a.high - z.high - borrow};
    return LITRYN_OK;
}

static litryn_result tracking_total_narrow(tracking_total a, litryn_layout_unit *out)
{
    if (a.high || a.low > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_layout_unit)a.low;
    return LITRYN_OK;
}

static litryn_tracking_intrinsic_cluster intrinsic_cluster(const litryn_shaped_cluster *c)
{
    return (litryn_tracking_intrinsic_cluster){.display_utf8 = c->display_utf8,
                                               .display_length = c->display_length,
                                               .logical_start = c->logical_start,
                                               .logical_length = c->logical_length,
                                               .affinity =
                                                   (litryn_line_compose_affinity)c->affinity,
                                               .origin_mask = c->geometry.origin_mask,
                                               .key = c->geometry.key,
                                               .face = c->geometry.face,
                                               .script = c->geometry.script,
                                               .shaping_direction = c->geometry.shaping_direction,
                                               .final_direction = c->direction,
                                               .final_level = c->level,
                                               .units_per_em = c->geometry.units_per_em,
                                               .design_advance = c->geometry.design_advance,
                                               .natural_advance = c->geometry.base_advance,
                                               .left_glyph = c->left_glyph,
                                               .right_glyph = c->right_glyph};
}

static litryn_result tracking_pair(builder *b, size_t paragraph,
                                   litryn_tracking_intrinsic_cluster left,
                                   litryn_tracking_intrinsic_cluster right,
                                   litryn_tracking_intrinsic_certificate *out)
{
    litryn_tracking_intrinsic_request q = {.paragraph = paragraph,
                                           .typesetting = b->request->typesetting,
                                           .left = left,
                                           .right = right};
    *out = (litryn_tracking_intrinsic_certificate){0};
    TRY(b->options.tracking_intrinsic(b->options.tracking_intrinsic_user, &q, out));
    if (!litryn_tracking_capacity_valid(out->capacity) ||
        (!out->certified &&
         (out->capacity.adjustable || out->capacity.stretch || out->capacity.shrink)))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
        return LITRYN_OK;
    }
    b->report.interactive.tracking_certified_pairs += out->certified;
    b->report.interactive.tracking_uncertified_pairs += !out->certified;
    return LITRYN_OK;
}

/* What letter spacing gives and takes between two neighbours of a line in logical order: it joins
 * those of one level, in that level's physical order, and a border between two levels parts them
 * (TEXT_COMPOSITION "Letter spacing"). */
static litryn_result neighbour_pair(builder *b, size_t paragraph,
                                    const litryn_tracking_intrinsic_cluster *before,
                                    const litryn_tracking_intrinsic_cluster *after, size_t *asked,
                                    litryn_tracking_intrinsic_certificate *out)
{
    *out = (litryn_tracking_intrinsic_certificate){.certified = true};
    if (before->final_level != after->final_level)
    {
        return LITRYN_OK;
    }
    const bool rtl = after->final_level & 1;
    ++*asked;
    return tracking_pair(b, paragraph, rtl ? *after : *before, rtl ? *before : *after, out);
}

static bool uses_originals(const builder *b)
{
    return b->request->tracking_policy || b->request->fitting || b->request->desired ||
           b->options.reconstructed_spacing_intrinsic || b->options.discretionary_intrinsic;
}

/* Whether a paragraph's clusters are indexed for tracking: as uses_originals, except that
 * reconstruction alone needs them only where an ordinary break of the paragraph needs reshaping
 * (boundary_at prepares no other base break), so a paragraph without one costs no index. */
static bool needs_originals(const builder *b, size_t paragraph)
{
    if (b->request->tracking_policy || b->request->fitting || b->request->desired ||
        b->options.discretionary_intrinsic)
    {
        return true;
    }
    return b->options.reconstructed_spacing_intrinsic && paragraph < b->text.paragraph_count &&
           litryn_paragraph_marked(&b->text, paragraph, LITRYN_LINEBREAK_UNSAFE) == paragraph;
}

/* The first cluster in physical order that a patch keeps: its dropped spaces, last in logical
 * order, stand before the others at an odd level. */
static size_t kept_start(const litryn_compose_cluster_view *v)
{
    return v->count && (v->clusters[0].level & 1) ? v->suppressed_count : 0;
}

/* The patch of this number among tracking_sides, NULL for SIZE_MAX and for one of a paragraph left
 * since, whose lines are composed. */
static const tracking_side *side_at(const litryn_optimizer_fast_index *f, size_t patch)
{
    return patch >= f->sides_before && patch - f->sides_before < f->tracking_sides.length
               ? &((const tracking_side *)f->tracking_sides.data)[patch - f->sides_before]
               : NULL;
}

/* The side summary a piece's cluster view was indexed in, if any. */
static const tracking_side *indexed_side(const builder *b, const litryn_compose_cluster_view *v)
{
    return v->clusters ? side_at(b->fast, v->cache_index) : NULL;
}

/* A piece's desired spacing (LANGUAGE §6), by the rule litryn_desired_line applies to the
 * clusters composition makes of it: word spacing on each word space but its suppressed suffix,
 * letter spacing between adjacent eligible clusters of one class. Its first and last are logical,
 * as the original text's beside it are (litryn_flow_desired_class): a valid view holds one level,
 * and one at an odd level holds its clusters in physical order, its logical last first
 * (litryn_compose_prepared_index_clusters), so it is read from its end. */
static litryn_result piece_desired(builder *b, const litryn_compose_cluster_view *v,
                                   tracking_side *out)
{
    out->desired_valid = v->valid && v->clusters;
    const size_t kept = v->count - v->suppressed_count;
    const bool reversed = out->desired_valid && v->count && (v->clusters[0].level & 1);
    litryn_desired_class previous = {0};
    for (size_t i = 0; out->desired_valid && i < v->count; ++i)
    {
        const litryn_shaped_cluster *c = &v->clusters[reversed ? v->count - 1 - i : i];
        const litryn_shaped_fragment *g = &c->geometry;
        const litryn_desired_request q = {.paragraph = b->report.paragraph,
                                          .key = g->key,
                                          .face = g->face,
                                          .script = g->script,
                                          .shaping_direction = g->shaping_direction,
                                          .units_per_em = g->units_per_em};
        litryn_desired_spacing d = {0};
        TRY(b->request->desired(b->request->desired_user, &q, &d));
        const bool space = c->display_length == 1 && c->display_utf8[0] == 0x20;
        litryn_layout_unit amount = 0;
        if (space && i < kept)
        {
            TRY(litryn_desired_space_amount(g->design_advance, &g->key, g->units_per_em, d.word,
                                            &amount));
            TRY(add(out->desired, amount, &out->desired));
        }
        litryn_desired_class here = {0};
        bool eligible = false;
        if (d.letter)
        {
            TRY(litryn_desired_letter_eligible(&g->key, g->units_per_em, g->design_advance,
                                               c->logical_length && c->display_length && !space,
                                               g->origin_mask == LITRYN_FONT_EXPANSION_ORIGINAL,
                                               &eligible));
        }
        if (eligible)
        {
            here = (litryn_desired_class){.face = g->face,
                                          .units_per_em = g->units_per_em,
                                          .size = g->key.size,
                                          .letter = d.letter};
        }
        if (i)
        {
            TRY(litryn_desired_pair(&previous, &here, &amount));
            TRY(add(out->desired, amount, &out->desired));
        }
        else
        {
            out->desired_first = here;
        }
        out->desired_last = here;
        previous = here;
    }
    return LITRYN_OK;
}

static litryn_result original_cluster(builder *b, size_t i, litryn_tracking_intrinsic_cluster *out)
{
    litryn_optimizer_fast_index *f = b->fast;
    const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, i);
    const litryn_typesetting_run_view run = litryn_typesetting_run_at(&b->text, c.run);
    const unsigned char *text =
        litryn_text_bytes_at(&f->items, &f->cursor, c.logical_start, c.logical_length);
    if (!text) /* In two of the text's chunks. */
    {
        void *own;
        TRY(cluster_carve(&f->blocks, &f->block_at, &f->block_used, c.logical_length, 1, &own));
        litryn_text_sequence_copy(f->items.chunks, &f->cursor, c.logical_start, c.logical_length,
                                  own);
        text = own;
    }
    litryn_shaped_cluster geometry = {.display_utf8 = text,
                                      .display_length = c.logical_length,
                                      .logical_start = c.logical_start,
                                      .logical_length = c.logical_length,
                                      .affinity = LITRYN_LINE_COMPOSE_BEFORE,
                                      .level = run.record->level,
                                      .direction = run.record->direction,
                                      .left_glyph = UINT32_MAX,
                                      .right_glyph = UINT32_MAX};
    if (b->request->fitting && b->options.fitting_glyphs && c.glyph_count)
    {
        const litryn_glyph_span glyphs = litryn_typesetting_glyphs(&b->text, c.first_glyph);
        geometry.left_glyph = litryn_glyph_span_at(&glyphs, 0).glyph;
        geometry.right_glyph = litryn_glyph_span_at(&glyphs, c.glyph_count - 1).glyph;
        b->report.interactive.fitting_glyph_visits += c.glyph_count > 1 ? 2u : 1u;
    }
    TRY(litryn_flow_visit_found(f->flow, c.logical_start, i, c.logical_start + c.logical_length,
                                i + 1, tracking_geometry, &geometry.geometry));
    *out = intrinsic_cluster(&geometry);
    ++b->report.interactive.edge_clusters;
    return LITRYN_OK;
}

/* An original cluster at its run's level. Prepared spaces, physical fitting and
 * tracking use the same record. A resumed search may never ask for most of them. */
static litryn_result original_at(builder *b, size_t i,
                                 const litryn_tracking_intrinsic_cluster **out)
{
    litryn_optimizer_fast_index *f = b->fast;
    space_point *p = space_at(b, i);
    *out = NULL;
    if (!p || !p->whole || !f->originals)
    {
        return LITRYN_OK;
    }
    if (!p->original)
    {
        void *data = NULL;
        TRY(cluster_carve(&f->blocks, &f->block_at, &f->block_used,
                          sizeof(litryn_tracking_intrinsic_cluster),
                          _Alignof(litryn_tracking_intrinsic_cluster), &data));
        TRY(original_cluster(b, i, data));
        p->original = data;
    }
    *out = p->original;
    return LITRYN_OK;
}

/* A cluster at the level L1 (UAX #9) gives it at its line's end: the paragraph's. */
static void at_paragraph_level(litryn_tracking_intrinsic_cluster *c, unsigned char base)
{
    c->final_level = base;
    c->final_direction = base & 1U ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
}

/* The pair that original cluster i forms with the one before it. When building retained rows the
 * search has no placed points yet. The same left cluster can be shared with the last pair read in
 * this pass. */
litryn_result litryn_optimizer_original_pair(builder *b, size_t i, original_cursor *cursor,
                                             litryn_tracking_intrinsic_certificate *cert)
{
    const litryn_tracking_intrinsic_cluster *a = NULL;
    const litryn_tracking_intrinsic_cluster *z = NULL;
    litryn_tracking_intrinsic_cluster right;
    if (b->fast->places)
    {
        if (cursor->next != i)
        {
            TRY(original_cluster(b, i - 1, &cursor->previous));
        }
        TRY(original_cluster(b, i, &right));
        a = &cursor->previous;
        z = &right;
    }
    else
    {
        TRY(original_at(b, i - 1, &a));
        TRY(original_at(b, i, &z));
        if (!a || !z)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (a->logical_start + a->logical_length == z->logical_start)
    {
        size_t *const asked = &b->report.interactive.tracking_intrinsic_original_calls;
        TRY(neighbour_pair(b, b->fast->points, a, z, asked, cert));
    }
    if (b->fast->places)
    {
        cursor->previous = right;
        cursor->next = i + 1;
    }
    return LITRYN_OK;
}

static bool same_original_space(const litryn_tracking_intrinsic_cluster *a,
                                const litryn_tracking_intrinsic_cluster *z)
{
#define SAME(field) (a->field == z->field)
    return SAME(logical_start) && SAME(logical_length) && SAME(affinity) && SAME(origin_mask) &&
           litryn_typesetting_same_key(&a->key, &z->key) && SAME(face.value) &&
           SAME(script.tag[0]) && SAME(script.tag[1]) && SAME(script.tag[2]) &&
           SAME(script.tag[3]) && SAME(shaping_direction) && SAME(final_direction) &&
           SAME(final_level) && SAME(units_per_em) && SAME(design_advance);
#undef SAME
}

/* Patch spaces borrow a certificate only after proving the entire ordinary
 * request equals that original space. Generated/mixed/changed spaces stay exact. */
static litryn_result patch_spaces(builder *b, const litryn_compose_cluster_view *v,
                                  bool reconstructed, bool incoming, tracking_side *out)
{
    const size_t kept = kept_start(v);
    out->spacing_valid = v->valid;
    for (size_t i = 0; i < v->count; ++i)
    {
        const litryn_shaped_cluster *c = &v->clusters[i];
        ++b->report.interactive.patch_space_visits;
        bool has_space = false;
        for (size_t byte = 0; byte < c->display_length && !has_space; ++byte)
        {
            ++b->report.interactive.patch_space_byte_visits;
            has_space = c->display_utf8[byte] == ' ';
        }
        if (!has_space)
        {
            continue;
        }
        if (reconstructed)
        {
            /* Only a wholly proved ordinary suppressed suffix is admitted here.
             * Actual shaped metrics enter a separately opted-in certificate. */
            if ((i >= kept && i - kept < v->count - v->suppressed_count) ||
                c->display_length != 1 || c->logical_length != 1 ||
                !b->options.reconstructed_spacing_intrinsic)
            {
                out->spacing_valid = false;
                continue;
            }
            litryn_spacing_intrinsic_request q = {.typesetting = b->request->typesetting,
                                                  .space = LITRYN_SPACING_ORDINARY_SPACE,
                                                  .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                                  .logical_start = c->logical_start,
                                                  .logical_length = c->logical_length,
                                                  .affinity =
                                                      (litryn_line_compose_affinity)c->affinity,
                                                  .key = c->geometry.key,
                                                  .face = c->geometry.face,
                                                  .script = c->geometry.script,
                                                  .level = c->level,
                                                  .direction = c->direction,
                                                  .design_advance = c->geometry.design_advance,
                                                  .units_per_em = c->geometry.units_per_em};
            litryn_spacing_intrinsic_certificate cert = {0};
            ++b->report.interactive.reconstruction_spacing_calls;
            TRY(b->options.reconstructed_spacing_intrinsic(
                b->options.reconstructed_spacing_intrinsic_user, &q, &cert));
            if (!litryn_spacing_capacity_valid(cert.capacity) ||
                (!cert.unsuppressed_valid &&
                 (cert.capacity.adjustable || cert.capacity.stretch || cert.capacity.shrink)))
            {
                b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
                return LITRYN_OK;
            }
            out->spacing_valid &= cert.suppressed_valid;
            continue;
        }
        /* No original space ends a LEFT patch whose summary is read: its replacement ends it
         * (validate_transform puts it at the boundary), generated, never ORIGINAL; an empty one
         * is `empty` and its lines are composed exactly. Every original space it holds has the
         * replacement after it on its line, as an incoming (RIGHT) patch's last space has its
         * line's kept text, which the edge proves (line_between). */
        const bool last = i == (c->level & 1 ? 0 : v->count - 1);
        if (c->display_length != 1 || c->logical_length != 1 ||
            c->geometry.origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        {
            out->spacing_valid = false;
            continue;
        }
        size_t index = litryn_flow_cluster_lower(b->fast->flow, c->logical_start);
        litryn_tracking_intrinsic_cluster actual = intrinsic_cluster(c);
        const litryn_tracking_intrinsic_cluster *original = NULL;
        TRY(original_at(b, index, &original));
        const space_point *space = space_at(b, index);
        if (!original || !space || !same_original_space(&actual, original) ||
            space->unsuppressed_before != space->unsuppressed_after)
        {
            out->spacing_valid = false;
            continue;
        }
        TRY(add(out->space_stretch, space->capacity.stretch, &out->space_stretch));
        TRY(add(out->space_shrink, space->capacity.shrink, &out->space_shrink));
        b->report.interactive.incoming_end_spaces += last && incoming;
    }
    return LITRYN_OK;
}

static bool prepared_spacing(builder *b, const litryn_compose_prepared_boundary *p,
                             litryn_layout_unit *stretch, litryn_layout_unit *shrink)
{
    litryn_compose_cluster_view v = {0};
    litryn_compose_prepared_clusters(p, &v);
    const tracking_side *s = indexed_side(b, &v);
    if (!s)
    {
        return false;
    }
    *stretch = s->space_stretch;
    *shrink = s->space_shrink;
    return s->spacing_valid;
}

litryn_result litryn_optimizer_tracking_prepare(builder *b, litryn_compose_prepared_boundary *p)
{
    litryn_compose_prepared_facts facts;
    litryn_compose_prepared_get(p, &facts);
    TRY(litryn_compose_prepared_index_clusters(p, b->fast->sides_before +
                                                      b->fast->tracking_sides.length));
    litryn_compose_prefix *prefix = NULL;
    TRY(litryn_compose_prepared_prefix(p, &prefix));
    const unsigned char base =
        litryn_typesetting_start_at(&b->text, facts.candidate.paragraph).base_level;
    for (size_t side = 0; side < 2; ++side)
    {
        litryn_compose_cluster_view v = {0};
        if (!side)
        {
            litryn_compose_prepared_clusters(p, &v);
        }
        else if (prefix)
        {
            litryn_compose_prefix_clusters(prefix, &v);
        }
        b->report.interactive.tracking_cluster_queries += b->request->tracking_policy ? v.count : 0;
        b->report.interactive.fitting_patch_clusters += b->request->fitting ? v.count : 0;
        const size_t kept = v.count - v.suppressed_count;
        const litryn_shaped_cluster *clusters = kept ? &v.clusters[kept_start(&v)] : NULL;
        tracking_side s = {.count = kept, .level = v.count ? v.clusters[0].level : base};
        if (kept)
        {
            s.first = intrinsic_cluster(&clusters[0]);
            s.last = intrinsic_cluster(&clusters[kept - 1]);
        }
        if (b->request->fitting || b->request->tracking_policy)
        {
            b->report.interactive.fitting_glyph_visits += b->request->fitting ? v.glyph_count : 0;
            const size_t end = side ? facts.right_end : facts.left_end - v.suppressed_count;
            s.resets = litryn_typesetting_reset_start(
                           &b->text, side ? facts.left_end : facts.left_start, end, &s.keeps) < end;
            /* An embedded patch that ends its line has one level only where L1 leaves its end
             * alone; what follows the rest of a word is its line's to tell (rest_stands). */
            s.tracked = v.valid && (side || s.level == base || (s.keeps && !s.resets));
            s.edged = s.tracked && v.nonbacktracking;
        }
        litryn_result status = patch_spaces(b, &v, facts.reconstruction && !side, side, &s);
        if (status == LITRYN_OK && b->request->desired)
        {
            status = piece_desired(b, &v, &s);
        }
        for (size_t i = 1;
             b->request->tracking_policy && s.tracked && i < kept && status == LITRYN_OK; ++i)
        {
            litryn_tracking_intrinsic_certificate cert;
            ++b->report.interactive.tracking_intrinsic_patch_calls;
            status = tracking_pair(b, b->report.paragraph, intrinsic_cluster(&clusters[i - 1]),
                                   intrinsic_cluster(&clusters[i]), &cert);
            if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                litryn_compose_prefix_destroy(prefix);
                return status;
            }
            s.tracked = cert.certified;
            if (status == LITRYN_OK)
            {
                status = tracking_total_add(
                    &s.stretch, (tracking_total){.low = (litryn_u64)cert.capacity.stretch});
            }
            if (status == LITRYN_OK)
            {
                status = tracking_total_add(
                    &s.shrink, (tracking_total){.low = (litryn_u64)cert.capacity.shrink});
            }
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_push(&b->fast->tracking_sides, &s, sizeof(s));
        }
        if (status != LITRYN_OK)
        {
            litryn_compose_prefix_destroy(prefix);
            return status;
        }
    }
    litryn_compose_prefix_destroy(prefix);
    return LITRYN_OK;
}

/* Whether the rest of a word that starts a line stands there at its own level: L1 (UAX #9) gives an
 * embedded one's end the paragraph's where nothing of its line after it stops that. */
static bool rest_stands(const line_start *from, const line_end *to, size_t kept,
                        const tracking_side *rest, const tracking_side *ending)
{
    return !rest || rest->level == (from->rtl ? 1 : 0) || (rest->keeps && !rest->resets) ||
           (from->first < kept && to->keeps > from->first) ||
           (ending && ending->count && ending->keeps);
}

/* The first or the last cluster of a patch in logical order. */
static const litryn_tracking_intrinsic_cluster *side_end(const tracking_side *s, bool last)
{
    return last != (s->level & 1) ? &s->last : &s->first;
}

/* The letter spacing ranges of a line whose text of the index is [from->first, kept): those of its
 * pieces in logical order, the rest of a word, that text and the patch at its end, and of the pairs
 * that join them. *held false where one is not certified, or where L1 (UAX #9) gives an embedded
 * cluster that the line keeps the paragraph's level. */
static litryn_result line_tracking(builder *b, const line_start *from, const line_end *to,
                                   size_t kept, evaluated *out, bool *held)
{
    if (!b->request->tracking_policy || !litryn_optimizer_adjusted(b, &out->lines[0]))
    {
        return LITRYN_OK;
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    const bool before = from->prefix && !from->original;
    const bool text = from->first < kept;
    const tracking_side *rest = before ? side_at(b->fast, from->patch) : NULL;
    const tracking_side *ending = side_at(b->fast, to->patched);
    *held =
        (!before || rest) && (!to->patch || ending) && rest_stands(from, to, kept, rest, ending);
    if (!*held)
    {
        return LITRYN_OK;
    }
    w->tracking_patch_internal_queries += (size_t)before + (size_t)(to->patch != NULL);
    ++w->tracking_original_range_queries;
    tracking_total stretch = {0};
    tracking_total shrink = {0};
    if (text)
    {
        const tracking_point *first = pair_at(b, from->first);
        const tracking_point *last = pair_at(b, kept - 1);
        if (!first || !last)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Its paragraph searched, so it is kept. */
        }
        *held =
            last->uncertified == first->uncertified && space_at(b, kept - 1)->invalid <= to->reset;
        TRY(tracking_total_difference(last->stretch, first->stretch, &stretch));
        TRY(tracking_total_difference(last->shrink, first->shrink, &shrink));
    }
    const litryn_tracking_intrinsic_cluster *previous = NULL;
    for (size_t i = 0; *held && i < 3; ++i)
    {
        const tracking_side *s = i ? ending : rest;
        if (i == 1 ? !text : !s || !s->count)
        {
            continue;
        }
        const litryn_tracking_intrinsic_cluster *first = NULL;
        const litryn_tracking_intrinsic_cluster *last = NULL;
        if (i == 1)
        {
            TRY(previous ? original_at(b, from->first, &first) : LITRYN_OK);
            TRY(ending ? original_at(b, kept - 1, &last) : LITRYN_OK);
        }
        else
        {
            *held = s->tracked;
            first = side_end(s, false);
            last = side_end(s, true);
            TRY(tracking_total_add(&stretch, s->stretch));
            TRY(tracking_total_add(&shrink, s->shrink));
        }
        if (*held && previous && first)
        {
            litryn_tracking_intrinsic_certificate cert;
            ++w->tracking_cross_pair_queries;
            TRY(neighbour_pair(b, b->report.paragraph, previous, first,
                               &w->tracking_intrinsic_cross_calls, &cert));
            *held = cert.certified;
            TRY(tracking_total_add(&stretch,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.stretch}));
            TRY(tracking_total_add(&shrink,
                                   (tracking_total){.low = (litryn_u64)cert.capacity.shrink}));
        }
        previous = last;
    }
    if (*held)
    {
        TRY(tracking_total_narrow(stretch, &out->tracking[0].stretch));
        TRY(tracking_total_narrow(shrink, &out->tracking[0].shrink));
    }
    w->tracking_fast_edges += *held;
    return LITRYN_OK;
}

/* Asks the policy what a line hangs whose edge clusters are `left` and `right`; with one of them
 * NULL the other's hang alone, and with both of a line that is empty. */
static litryn_result ask_hang(builder *b, size_t paragraph,
                              const litryn_tracking_intrinsic_cluster *left,
                              const litryn_tracking_intrinsic_cluster *right, line_hang *out)
{
    litryn_fitting_intrinsic_request q = {
        .paragraph = paragraph, .typesetting = b->request->typesetting, .empty = !left && !right};
    q.left = left ? *left : q.left;
    q.right = right ? *right : q.right;
    ++b->report.interactive.fitting_queries;
    b->report.interactive.fitting_byte_visits += q.left.display_length + q.right.display_length;
    litryn_fitting_intrinsic_certificate cert = {0};
    TRY(b->options.fitting_intrinsic(b->options.fitting_intrinsic_user, &q, &cert));
    litryn_optical_fitting_allowance *a = &cert.allowance;
    a->left = left || q.empty ? a->left : 0;
    a->right = right || q.empty ? a->right : 0;
    /* Width retirement's exchange holds only while no allowance passes its edge cluster's
     * advance (retirement_applies). */
    if (a->left < 0 || a->right < 0 || a->placement > LITRYN_OPTICAL_FITTING_END ||
        a->left > INT64_MAX - a->right ||
        (!cert.certified && (a->left || a->right || a->justify)) ||
        (left && a->left > left->natural_advance) || (right && a->right > right->natural_advance))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        cert = (litryn_fitting_intrinsic_certificate){0};
    }
    *out = (line_hang){.read = true, .certified = cert.certified, .allowance = cert.allowance};
    return LITRYN_OK;
}

/* A line's pieces in logical order, each at its own place: at `first` the rest of a word, where
 * the line starts with one; the clusters [first, kept) of its text of the index, each at one past
 * its own number; and at one past `kept` the patch at its end, where that keeps a cluster. */
typedef struct line_pieces
{
    const tracking_side *rest, *ending; /* NULL for none. */
    size_t first, kept, reset;          /* The text's clusters, and line_end.reset. */
    unsigned char base;                 /* The paragraph's level. */
} line_pieces;

/* The level of the piece at a place of its line, and the places around it of the same run. */
static unsigned piece_level(const builder *b, const line_pieces *l, size_t place, size_t *from,
                            size_t *past)
{
    *from = place;
    *past = place + 1;
    const tracking_side *patch = place == l->first ? l->rest : place > l->kept ? l->ending : NULL;
    if (patch)
    {
        return patch->level;
    }
    const size_t cluster = place - 1;
    const space_point *const at = cluster < l->reset ? space_at(b, cluster) : NULL;
    if (at == NULL || at->based == place)
    {
        return l->base;
    }
    const litryn_typesetting_run_view r =
        litryn_typesetting_run_at(&b->text, litryn_typesetting_cluster_at(&b->text, cluster).run);
    const size_t end = r.first_cluster + r.cluster_count;
    *from = (r.first_cluster > l->first ? r.first_cluster : l->first) + 1;
    *past = (end < l->reset ? end : l->reset) + 1;
    return r.record->level;
}

/* The cluster at a line's right edge, or at its left, in the order of rule L2 (UAX #9): the last or
 * the first piece in logical order, as the paragraph's direction has it; where that is embedded,
 * the first or the last of the stretch around it above the paragraph's level, as the next level's
 * direction has it; and so on. `own` holds it where the line gives it another level than its
 * run's. */
static litryn_result line_edge(builder *b, const line_pieces *l, bool right,
                               litryn_tracking_intrinsic_cluster *own,
                               const litryn_tracking_intrinsic_cluster **out)
{
    size_t first = l->first + (l->rest == NULL);
    size_t end = l->kept + 1 + (l->ending != NULL);
    size_t place;
    for (unsigned level = l->base;; ++level)
    {
        const bool last = right != (level & 1);
        size_t from;
        size_t past;
        place = last ? end - 1 : first;
        if (piece_level(b, l, place, &from, &past) <= level)
        {
            break;
        }
        while (last && from > first && piece_level(b, l, from - 1, &place, &past) > level)
        {
            from = place;
        }
        while (!last && past < end && piece_level(b, l, past, &from, &place) > level)
        {
            past = place;
        }
        first = last ? from : first;
        end = last ? end : past;
    }
    if (place == l->first || place > l->kept)
    {
        const tracking_side *s = place == l->first ? l->rest : l->ending;
        *out = right ? &s->last : &s->first;
        return LITRYN_OK;
    }
    TRY(original_at(b, place - 1, out));
    if (*out && place > l->reset && (*out)->final_level != l->base)
    {
        *own = **out;
        at_paragraph_level(own, l->base);
        *out = own;
    }
    return *out ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What the line hangs past its measure, added to its target. An edge's hang follows from its own
 * cluster but where one cluster is both edges; and that cluster from its own side of the line but
 * where the text at the side is embedded and no cluster at the paragraph's level parts it from the
 * other side. Else it is asked once a side. A line beside a drop cap (`lines` before it) hangs
 * nothing at the cap's side. *held false where only the composed line's own fitting tells
 * (PARAGRAPH_OPTIMIZATION "Embedded levels"). */
static litryn_result line_protrusion(builder *b, line_start *from, line_end *to, size_t kept,
                                     size_t lines, evaluated *out, bool *held)
{
    out->hang = 0;
    if (!b->request->fitting || !*held)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    const size_t paragraph = out->lines[0].paragraph;
    const size_t first = from->first;
    const bool text = first < kept;
    const bool before = from->prefix && !from->original;
    const bool rtl = from->rtl;
    const tracking_side *rest = before ? side_at(b->fast, from->patch) : NULL;
    const tracking_side *end = side_at(b->fast, to->patched);
    const line_pieces line = {.rest = rest,
                              .ending = end && end->count ? end : NULL,
                              .first = first,
                              .kept = kept,
                              .reset = to->reset < kept ? to->reset : kept,
                              .base = rtl ? 1 : 0};
    /* Ordinary fitting scans all composed runs, the dropped spaces among them. */
    *held = (first >= to->last || to->negative <= first) && (!before || (rest && rest->edged)) &&
            (!to->patch || (end && (end->edged || !end->count))) &&
            rest_stands(from, to, kept, rest, end);
    if (!*held)
    {
        ++w->fitting_fallbacks;
        return LITRYN_OK;
    }
    const size_t pieces = (size_t)before + (line.ending != NULL);
    const bool parted = text && to->based > first;
    const bool starts = parted || (before && rest->level == line.base);
    const bool ends =
        parted || (line.ending ? line.ending->level == line.base : text && line.reset < kept);
    litryn_tracking_intrinsic_cluster own[2];
    const litryn_tracking_intrinsic_cluster *edges[2] = {NULL, NULL}; /* Left and right. */
    line_hang both;
    if (starts && ends && pieces + (text ? kept - first : 0) > 1)
    {
        for (size_t right = 0; right < 2; ++right)
        {
            line_hang *side = right == rtl ? &from->hang : &to->hang;
            if (!side->read)
            {
                TRY(line_edge(b, &line, right, &own[right], &edges[right]));
                TRY(ask_hang(b, paragraph, right ? NULL : edges[0], right ? edges[1] : NULL, side));
            }
        }
        /* Whether it justifies, and where its other lines stand, are the paragraph's. */
        both = to->hang;
        both.certified &= from->hang.certified;
        *(rtl ? &both.allowance.right : &both.allowance.left) =
            rtl ? from->hang.allowance.right : from->hang.allowance.left;
    }
    else
    {
        for (size_t right = 0; right < 2 && (text || pieces); ++right)
        {
            TRY(line_edge(b, &line, right, &own[right], &edges[right]));
        }
        TRY(ask_hang(b, paragraph, edges[0], edges[1], &both));
    }
    *held = both.certified;
    if (!*held)
    {
        w->fitting_fallbacks += b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
        return LITRYN_OK;
    }
    ++w->fitting_certified;
    litryn_optical_fitting_allowance *a = &both.allowance;
    TRY(add(a->left, a->right, &out->hang));
    if (litryn_optimizer_line_place_of(b, lines) == LITRYN_OPTIMIZER_LINE_BESIDE_CAP)
    {
        *(rtl ? &a->right : &a->left) = 0;
    }
    litryn_justification_line *f = &out->facts[0];
    f->optically_fitted = true;
    f->optical_left = a->left;
    f->optical_right = a->right;
    f->optical_justify = !b->request->start_aligned && a->justify &&
                         out->lines[0].display_length != 0 &&
                         litryn_optimizer_adjusted(b, &out->lines[0]);
    return add(f->target_advance,
               f->optical_justify ? a->left + a->right : litryn_optical_fitting_unjustified(a, rtl),
               &f->target_advance);
}

static bool expansion_indexed(const builder *b)
{
    return b->request->expansion_policy && b->options.expansion_intrinsic;
}

/* What glyph scaling a run is certified for, and what that gives it and the runs that start before
 * it in its row, each whole, but for the `unsummed` that no certificate tells of. So many start
 * there before it, and so many after it. */
typedef struct scaled_run
{
    litryn_font_expansion_intrinsic_certificate certificate;
    litryn_u32 before, after;
    litryn_layout_unit stretch, shrink;
    size_t unsummed;
} scaled_run;

static litryn_result scaled_run_add(const builder *b, size_t run, scaled_run *sum)
{
    litryn_shaped_fragment f;
    litryn_layout_unit stretch;
    litryn_layout_unit shrink;
    TRY(litryn_flow_group(b->fast->flow, run, NULL, NULL, &f));
    TRY(litryn_expansion_capacity(f.base_advance, sum->certificate.limit, &stretch, &shrink));
    TRY(add(sum->stretch, stretch, &sum->stretch));
    return add(sum->shrink, shrink, &sum->shrink);
}

static litryn_result certify_scaling(builder *b, const litryn_typesetting_run_view *r,
                                     litryn_font_expansion_intrinsic_certificate *out)
{
    if (r->record->object)
    {
        /* A fixed box (LANGUAGE §5): ordinary analysis asks no policy and gives it none. */
        *out = (litryn_font_expansion_intrinsic_certificate){.certified = true};
        return LITRYN_OK;
    }
    const litryn_font_expansion_intrinsic_request q = {.paragraph = r->paragraph,
                                                       .typesetting = b->request->typesetting,
                                                       .key = r->record->key,
                                                       .face = r->record->face,
                                                       .script = r->record->script,
                                                       .shaping_direction = r->record->direction,
                                                       .units_per_em = r->record->units_per_em,
                                                       .origin_mask =
                                                           LITRYN_FONT_EXPANSION_ORIGINAL};
    litryn_font_expansion_intrinsic_certificate c = {0};
    ++b->report.interactive.expansion_intrinsic_calls;
    TRY(b->options.expansion_intrinsic(b->options.expansion_intrinsic_user, &q, &c));
    if (!litryn_expansion_limit_valid(c.limit) ||
        (!c.certified && (c.limit.adjustable || c.limit.stretch_ppm || c.limit.shrink_ppm)))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        c = (litryn_font_expansion_intrinsic_certificate){0};
    }
    *out = c;
    return LITRYN_OK;
}

/* The runs that start in the row where run `run` does, certified. */
static litryn_result scale_row(builder *b, size_t run)
{
    litryn_optimizer_fast_index *f = b->fast;
    const litryn_shape_row *row = litryn_shape_row_of(b->text.rows, run, &f->scaled_row);
    const size_t first = f->scaled_row.prefix[LITRYN_SHAPE_RUNS];
    scaled_run sum = {.after = row->run_count};
    for (size_t i = first; i < first + row->run_count; ++i, ++sum.before)
    {
        const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
        TRY(certify_scaling(b, &r, &sum.certificate));
        sum.unsummed += !sum.certificate.certified || scaled_run_add(b, i, &sum) != LITRYN_OK;
        --sum.after;
        ((scaled_run *)f->scaled_runs.data)[i] = sum;
    }
    memset((unsigned char *)f->scaled_made.data + first, 1, row->run_count);
    return LITRYN_OK;
}

/* Run `run` of an indexed text. */
static litryn_result scaled_run_at(builder *b, size_t run, const scaled_run **out)
{
    const litryn_optimizer_fast_index *f = b->fast;
    *out = (const scaled_run *)f->scaled_runs.data + run;
    return ((const unsigned char *)f->scaled_made.data)[run] ? LITRYN_OK : scale_row(b, run);
}

litryn_result litryn_optimizer_scaling_of(builder *b, size_t run,
                                          litryn_font_expansion_intrinsic_certificate *out)
{
    *out = (litryn_font_expansion_intrinsic_certificate){0};
    if (!expansion_indexed(b))
    {
        return LITRYN_OK;
    }
    const scaled_run *r;
    TRY(scaled_run_at(b, run, &r));
    *out = r->certificate;
    return LITRYN_OK;
}

/* The widest certified shrink of the runs of clusters [first, end); *certified false where one has
 * none. */
static litryn_result widest_shrink(builder *b, size_t first, size_t end, bool *certified,
                                   litryn_u32 *ppm)
{
    *ppm = 0;
    *certified = true;
    for (size_t i = first; *certified && i < end; ++i)
    {
        litryn_font_expansion_intrinsic_certificate c;
        TRY(litryn_optimizer_scaling_of(b, litryn_typesetting_cluster_at(&b->text, i).run, &c));
        *certified = c.certified;
        *ppm = c.limit.shrink_ppm > *ppm ? c.limit.shrink_ppm : *ppm;
    }
    return LITRYN_OK;
}

/* What the policy gives a measurement group, added; *refused where its answer is no limit. */
static litryn_result ask_scaling(builder *b, const litryn_shaped_fragment *f,
                                 litryn_layout_unit *stretch, litryn_layout_unit *shrink,
                                 bool *refused)
{
    const litryn_font_expansion_policy_request request = {.paragraph = b->report.paragraph,
                                                          .typesetting = b->request->typesetting,
                                                          .key = f->key,
                                                          .face = f->face,
                                                          .script = f->script,
                                                          .shaping_direction = f->shaping_direction,
                                                          .units_per_em = f->units_per_em,
                                                          .origin_mask = f->origin_mask,
                                                          .design_advance = f->design_advance,
                                                          .base_advance = f->base_advance};
    litryn_font_expansion_opportunity o = {0};
    bool valid = false;
    ++b->report.interactive.expansion_policy_calls;
    TRY(litryn_expansion_analyze_fragment(&request, b->request->expansion_policy,
                                          b->request->expansion_user, &o, &valid));
    *refused = !valid;
    if (valid)
    {
        TRY(add(*stretch, o.stretch, stretch));
        TRY(add(*shrink, o.shrink, shrink));
    }
    return LITRYN_OK;
}

/* Reads what glyph scaling gives a patch's measurement groups, the one at `joined` (SIZE_MAX for
 * none) left to each line. */
static litryn_result patch_scaling(builder *b, const litryn_shaped_fragment *groups, size_t count,
                                   size_t joined, line_scaling *out)
{
    *out = (line_scaling){.read = true};
    b->report.interactive.expansion_patch_queries += count;
    for (size_t i = 0; i < count && !out->refused; ++i)
    {
        if (i == joined)
        {
            out->origins = groups[i].origin_mask;
            continue;
        }
        TRY(ask_scaling(b, &groups[i], &out->stretch, &out->shrink, &out->refused));
    }
    return LITRYN_OK;
}

/* The same of the whole patch, whatever text its first glyphs join. */
static litryn_result whole_patch_scaling(builder *b, const litryn_compose_prepared_boundary *patch,
                                         line_scaling *out)
{
    const litryn_shaped_fragment *fragments;
    size_t count;
    litryn_compose_prepared_fragments(patch, &fragments, &count);
    return patch_scaling(b, fragments, count, SIZE_MAX, out);
}

/* What glyph scaling gives the whole runs of a line from `from` whose last run is `last`, in
 * from->whole, which goes on from what the line before asked for; *known false where no certificate
 * tells of one of them. Those of a row are two of its sums apart (scaled_run). */
static litryn_result scale_whole(builder *b, line_start *from, size_t last, bool *known)
{
    whole_scaling w = from->whole;
    if (!w.end || w.end > last)
    {
        w = (whole_scaling){.end = from->side.run + 1};
    }
    *known = true;
    while (w.end < last)
    {
        const scaled_run *r;
        TRY(scaled_run_at(b, w.end, &r));
        const size_t left = last - w.end - 1;
        const size_t more = r->after < left ? r->after : left;
        const scaled_run past = r->before ? r[-1] : (scaled_run){0};
        if (r[more].unsummed != past.unsummed)
        {
            *known = false;
            return LITRYN_OK;
        }
        TRY(add(w.stretch, r[more].stretch - past.stretch, &w.stretch));
        TRY(add(w.shrink, r[more].shrink - past.shrink, &w.shrink));
        w.end += more + 1;
        ++b->report.interactive.expansion_row_sums;
    }
    from->whole = w;
    return LITRYN_OK;
}

/* What glyph scaling gives a line, whose text of the index is `width` wide, of which it keeps some
 * (`text`): its patches' own groups, and each run's slice with the glyphs that join it. A slice
 * that is all the run's own has the run's certificate, and the runs between the first and the last
 * are whole. */
static litryn_result line_scale(builder *b, line_start *from, line_end *to, bool text,
                                litryn_layout_unit width, evaluated *out)
{
    if (!b->request->expansion_policy || !litryn_optimizer_adjusted(b, &out->lines[0]))
    {
        return LITRYN_OK;
    }
    const litryn_shaped_fragment *groups = NULL;
    const litryn_shaped_fragment *joined = NULL; /* The last of them, where the text joins it. */
    size_t count = 0;
    const bool before = from->prefix && !from->original;
    if (before && (!from->scaling.read || !text))
    {
        litryn_compose_prefix_fragments(from->prefix, &groups, &count);
        joined = from->side.joins ? &groups[count - 1] : NULL;
    }
    if (!from->scaling.read)
    {
        TRY(patch_scaling(b, groups, count, from->side.joins ? count - 1 : SIZE_MAX,
                          &from->scaling));
    }
    if (!to->scaling.read)
    {
        const litryn_shaped_fragment *ending = NULL;
        size_t endings = 0;
        if (to->patch)
        {
            litryn_compose_prepared_fragments(to->patch, &ending, &endings);
        }
        TRY(patch_scaling(b, ending, endings, to->side.joins ? 0 : SIZE_MAX, &to->scaling));
    }
    litryn_paragraph_expansion_line *x = &out->expansion[0];
    bool refused = from->scaling.refused || to->scaling.refused;
    TRY(add(from->scaling.stretch, to->scaling.stretch, &x->stretch));
    TRY(add(from->scaling.shrink, to->scaling.shrink, &x->shrink));
    if (!text && joined && !refused)
    {
        TRY(ask_scaling(b, joined, &x->stretch, &x->shrink, &refused));
    }
    const bool indexed = expansion_indexed(b);
    for (size_t run = from->side.run; text && !refused; ++run)
    {
        const litryn_flow_side *a = run == from->side.run ? &from->side : NULL;
        const litryn_flow_side *z = run == to->side.run ? &to->side : NULL;
        const litryn_u32 origins = (a && a->joins ? from->scaling.origins : 0) |
                                   (z && z->joins ? to->scaling.origins : 0) |
                                   LITRYN_FONT_EXPANSION_ORIGINAL;
        const scaled_run *r = NULL;
        TRY(indexed ? scaled_run_at(b, run, &r) : LITRYN_OK);
        ++b->report.interactive.expansion_fragment_queries;
        litryn_shaped_fragment f;
        const bool certified =
            indexed && r->certificate.certified && origins == LITRYN_FONT_EXPANSION_ORIGINAL;
        if (certified && (a || z))
        {
            f.base_advance = !z ? a->part : !a ? z->part : width + a->joined + z->joined;
        }
        else
        {
            TRY(litryn_flow_group(b->fast->flow, run, a, z, &f));
            f.origin_mask = origins;
        }
        if (certified)
        {
            litryn_layout_unit stretch;
            litryn_layout_unit shrink;
            TRY(litryn_expansion_capacity(f.base_advance, r->certificate.limit, &stretch, &shrink));
            TRY(add(x->stretch, stretch, &x->stretch));
            TRY(add(x->shrink, shrink, &x->shrink));
        }
        else
        {
            TRY(ask_scaling(b, &f, &x->stretch, &x->shrink, &refused));
        }
        if (z)
        {
            break;
        }
        bool known = false;
        TRY(a && indexed ? scale_whole(b, from, to->side.run, &known) : LITRYN_OK);
        if (known)
        {
            TRY(add(x->stretch, from->whole.stretch, &x->stretch));
            TRY(add(x->shrink, from->whole.shrink, &x->shrink));
            run = to->side.run - 1;
        }
    }
    out->usable = !refused;
    return LITRYN_OK;
}

/* Lines placed through the index by certified vertical metrics: unequal measures, a drop cap or
 * forced first line (indexed_flow). */
static bool vertical_indexed(const builder *b)
{
    return b->request->flow && b->indexed_flow;
}

static void vertical_join(litryn_paragraph_vertical *into, litryn_paragraph_vertical value)
{
    into->above = value.above > into->above ? value.above : into->above;
    into->below = value.below > into->below ? value.below : into->below;
    into->ascent = value.ascent > into->ascent ? value.ascent : into->ascent;
    into->leading = value.leading > into->leading ? value.leading : into->leading;
}

static void part_join(vertical_part *into, vertical_part value)
{
    vertical_join(&into->extents, value.extents);
    into->leads = into->leads || value.leads;
}

static bool vertical_equal(litryn_paragraph_vertical a, litryn_paragraph_vertical b)
{
    return a.above == b.above && a.below == b.below && a.ascent == b.ascent &&
           a.leading == b.leading;
}

/* Whether a callback's extents are a line's: none negative, their sum in range. */
static bool vertical_sound(litryn_paragraph_vertical v)
{
    return v.above >= 0 && v.below >= 0 && v.ascent >= 0 && v.ascent <= v.above && v.leading >= 0 &&
           v.above <= INT64_MAX - v.below;
}

static litryn_result vertical_certify(builder *b, size_t paragraph,
                                      const litryn_shaped_fragment *fragment,
                                      litryn_paragraph_vertical_certificate *out)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_vertical_intrinsic_request q = {
        .paragraph = paragraph, .typesetting = b->request->typesetting, .fragment = fragment};
    *out = (litryn_paragraph_vertical_certificate){0};
    ++b->report.interactive.vertical_certificate_calls;
    TRY(f->vertical_intrinsic(f->vertical_user, &q, out));
    if (!vertical_sound(out->vertical) || !vertical_sound(out->unled))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* An inline object's run (LANGUAGE §5): its box, not its font, sets its extents, its height
 * above the baseline and maths' depth below it, as composition rounds them
 * (litryn_line_compose_run.object_ascent and object_descent). Lengths composition would refuse are
 * left uncertified, so such a line is composed and refused there. */
static litryn_result vertical_object(builder *b, const litryn_typesetting_run_view *r,
                                     const litryn_shaped_fragment *fragment,
                                     litryn_paragraph_vertical_certificate *out)
{
    *out = (litryn_paragraph_vertical_certificate){0};
    litryn_paragraph_vertical box = {0};
    if (((!r->record->math && !r->record->object_margin) ||
         r->record->object_height.absolute.numerator) &&
        litryn_layout_from_length(r->record->object_height, &box.above) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (r->record->math && r->record->object_depth.absolute.numerator &&
        litryn_layout_from_length(r->record->object_depth, &box.below) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (box.above < 0 || box.below < 0)
    {
        return LITRYN_OK;
    }
    box.ascent = box.above; /* Its content's own height above the baseline. */
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_vertical_intrinsic_request q = {.paragraph = r->paragraph,
                                                           .typesetting = b->request->typesetting,
                                                           .fragment = fragment,
                                                           .object = true,
                                                           .object_extents = box};
    ++b->report.interactive.vertical_certificate_calls;
    TRY(f->vertical_intrinsic(f->vertical_user, &q, out));
    if (!vertical_sound(out->vertical) || !vertical_sound(out->unled))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_INVALID_INTRINSIC_POLICY;
        out->certified = false;
    }
    return LITRYN_OK;
}

/* What every line of the paragraph the index holds has, asked for once. */
static litryn_result vertical_floor(builder *b)
{
    paragraph_vertical_facts *facts = &b->fast->vertical;
    if (facts->asked)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_vertical_certificate floor;
    TRY(vertical_certify(b, b->fast->points, NULL, &floor));
    facts->floor = floor.vertical;
    facts->unled = floor.unled;
    facts->certified = floor.certified;
    facts->asked = true;
    return LITRYN_OK;
}

/* What run i of the text gives its lines' extents. */
static litryn_result vertical_run(builder *b, size_t i, vertical_part *out, bool *certified)
{
    const litryn_typesetting_run_view r = litryn_typesetting_run_at(&b->text, i);
    const litryn_shaped_fragment fragment = {.key = r.record->key,
                                             .face = r.record->face,
                                             .script = r.record->script,
                                             .shaping_direction = r.record->direction,
                                             .units_per_em = r.record->units_per_em,
                                             .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL};
    litryn_paragraph_vertical_certificate c;
    TRY(r.record->object ? vertical_object(b, &r, &fragment, &c)
                         : vertical_certify(b, r.paragraph, &fragment, &c));
    *out = (vertical_part){.extents = c.vertical, .leads = c.leads};
    *certified = c.certified;
    return LITRYN_OK;
}

/* One certificate per shaped run of the paragraph the index holds, [first, end). One whose runs all
 * resolve to one value answers a line in constant time; a mixed one by its table. */
static litryn_result vertical_index(builder *b, size_t first, size_t end)
{
    paragraph_vertical_facts *facts = &b->fast->vertical;
    const size_t n = end - first;
    TRY(vertical_floor(b));
    facts->indexed = true;
    facts->is_uniform = true;
    facts->run_first = first;
    facts->run_count = n;
    size_t depth = 0;
    while (depth + 1 < sizeof(size_t) * 8 && ((size_t)2 << depth) <= n)
    {
        ++depth;
    }
    if (depth + 1 > SIZE_MAX / sizeof(vertical_part) / (n ? n : 1))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    vertical_part *runs = NULL;
    TRY(n ? cluster_carve(&b->fast->blocks, &b->fast->block_at, &b->fast->block_used,
                          n * sizeof(vertical_part), _Alignof(vertical_part), (void **)&runs)
          : LITRYN_OK);
    facts->runs = runs;
    for (size_t i = 0; i < n && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY; ++i)
    {
        bool certified;
        TRY(vertical_run(b, first + i, &runs[i], &certified));
        litryn_paragraph_vertical joined = facts->floor;
        vertical_join(&joined, runs[i].extents);
        if (!runs[i].leads)
        {
            vertical_join(&joined, facts->unled);
        }
        facts->certified = facts->certified && certified;
        facts->is_uniform = facts->is_uniform && (!i || vertical_equal(joined, facts->uniform));
        facts->uniform = joined;
    }
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || !facts->certified ||
        facts->is_uniform)
    {
        return LITRYN_OK;
    }
    vertical_part *levels = NULL;
    TRY(cluster_carve(&b->fast->blocks, &b->fast->block_at, &b->fast->block_used,
                      depth * n * sizeof(vertical_part), _Alignof(vertical_part),
                      (void **)&levels));
    for (size_t k = 1; k <= depth; ++k)
    {
        vertical_part *level = levels + (k - 1) * n;
        const vertical_part *below = k == 1 ? runs : levels + (k - 2) * n;
        const size_t half = (size_t)1 << (k - 1);
        for (size_t i = 0; i + 2 * half <= n; ++i)
        {
            level[i] = below[i];
            part_join(&level[i], below[i + half]);
        }
    }
    facts->levels = levels;
    return LITRYN_OK;
}

/* What the text of bytes [from, to) gives its line's extents, joined into *into. */
static litryn_result vertical_text(builder *b, size_t from, size_t to, vertical_part *into,
                                   bool *certified)
{
    const paragraph_vertical_facts *facts = &b->fast->vertical;
    if (facts->indexed && facts->is_uniform)
    {
        /* Which has `unled` where its runs do not lead. */
        part_join(into, (vertical_part){facts->uniform, true});
        return LITRYN_OK;
    }
    const litryn_flow_engine *flow = b->fast->flow;
    const size_t first =
        litryn_typesetting_cluster_at(&b->text, litryn_flow_cluster_lower(flow, from)).run;
    const size_t last =
        litryn_typesetting_cluster_at(&b->text, litryn_flow_cluster_lower(flow, to) - 1).run;
    if (!facts->indexed)
    {
        for (size_t i = first; i <= last && *certified; ++i)
        {
            vertical_part part;
            TRY(vertical_run(b, i, &part, certified));
            part_join(into, part);
        }
        return LITRYN_OK;
    }
    if (first < facts->run_first || last < first || last - facts->run_first >= facts->run_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A line's runs are its paragraph's. */
    }
    const size_t at = first - facts->run_first;
    const size_t count = last - first + 1;
    if (count == 1)
    {
        part_join(into, facts->runs[at]);
        return LITRYN_OK;
    }
    /* Two overlapping powers of two cover the line's runs: the join is exact. */
    size_t k = 0;
    while (((size_t)2 << k) <= count)
    {
        ++k;
    }
    const vertical_part *level = facts->levels + (k - 1) * facts->run_count;
    part_join(into, level[at]);
    part_join(into, level[at + count - ((size_t)1 << k)]);
    return LITRYN_OK;
}

/* The exact vertical of a line of the paragraph the index holds, [start, end), after `prefix` and
 * with `left` prepared at its end. */
static litryn_result vertical_line(builder *b, size_t start, size_t end,
                                   litryn_compose_prefix *prefix,
                                   litryn_compose_prepared_boundary *left,
                                   litryn_paragraph_vertical *out, bool *certified)
{
    const paragraph_vertical_facts *facts = &b->fast->vertical;
    *certified = false;
    if (!b->request->flow->vertical_intrinsic)
    {
        return LITRYN_OK;
    }
    TRY(vertical_floor(b));
    if (!facts->certified || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    vertical_part result = {.extents = facts->floor};
    size_t from = start;
    size_t to = end;
    const litryn_shaped_fragment *patches[2] = {NULL, NULL};
    size_t counts[2] = {0, 0};
    if (left)
    {
        litryn_compose_prepared_facts p;
        litryn_compose_prepared_get(left, &p);
        TRY(litryn_compose_prepared_measure(b->evaluator, left));
        litryn_compose_prepared_fragments(left, &patches[1], &counts[1]);
        to = p.left_start;
    }
    if (prefix)
    {
        TRY(litryn_compose_prefix_measure(b->evaluator, prefix));
        litryn_compose_prefix_fragments(prefix, &patches[0], &counts[0]);
    }
    if (counts[0])
    {
        litryn_compose_prefix_facts incoming;
        litryn_compose_prefix_get_facts(prefix, &incoming);
        from = incoming.logical_end;
    }
    bool held = true;
    for (size_t side = 0; side < 2; ++side)
    {
        for (size_t i = 0; i < counts[side] && held; ++i)
        {
            litryn_paragraph_vertical_certificate c;
            TRY(vertical_certify(b, b->fast->points, &patches[side][i], &c));
            part_join(&result, (vertical_part){c.vertical, c.leads});
            held = c.certified;
        }
    }
    TRY(held && from < to ? vertical_text(b, from, to, &result, &held) : LITRYN_OK);
    if (!result.leads)
    {
        vertical_join(&result.extents, facts->unled);
    }
    *out = result.extents;
    *certified = held && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_certified_vertical(builder *b, const candidate *c, size_t start,
                                                  litryn_compose_prefix *prefix,
                                                  litryn_compose_prepared_boundary *left,
                                                  litryn_paragraph_vertical *out, bool *certified)
{
    return vertical_line(b, start, c->line.visible_end, prefix, left, out, certified);
}

bool litryn_optimizer_fast_uniform_vertical(const builder *b, size_t paragraph)
{
    /* Unequal measures' (flow_retirement_applies). */
    const paragraph_vertical_facts *facts = b->fast ? &b->fast->vertical : NULL;
    return facts && b->fast->points == paragraph && facts->indexed && facts->certified &&
           facts->is_uniform;
}

litryn_result litryn_optimizer_fast_create(builder *b)
{
    /* Uncertified fitting still uses the complete exact path. Unequal measures use
     * the index only with certified vertical metrics, as each line otherwise needs
     * a real composition for its callback. */
    if (b->request->line_measure_count ||
        (b->request->flow && b->indexed_flow &&
         (!b->request->flow->region_count || !b->request->flow->vertical_intrinsic ||
          b->options.complete_traversal)) ||
        (b->request->fitting && !b->options.fitting_intrinsic) ||
        (b->request->spacing_policy && !b->intrinsic) ||
        (b->request->tracking_policy && !b->options.tracking_intrinsic))
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(b->result->allocator, sizeof(*b->fast),
                        _Alignof(litryn_optimizer_fast_index), (void **)&b->fast));
    *b->fast = (litryn_optimizer_fast_index){0};
    TRY(litryn_vector_init(&b->fast->active, b->result->allocator, sizeof(active_group),
                           _Alignof(active_group)));
    TRY(litryn_vector_init(&b->fast->prepared, b->result->allocator,
                           sizeof(litryn_compose_prepared_boundary *),
                           _Alignof(litryn_compose_prepared_boundary *)));
    TRY(litryn_optimizer_resumption_init(&b->fast->resumption, b->result->allocator));
    TRY(litryn_vector_init(&b->fast->cold, b->result->allocator, sizeof(state), _Alignof(state)));
    TRY(litryn_vector_init(&b->fast->layout, b->result->allocator, sizeof(size_t),
                           _Alignof(size_t)));
    /* The evaluator already measured this input at this measure: one engine serves both. */
    b->fast->flow = litryn_compose_evaluator_flow(b->evaluator, b->request->max_inline_advance);
    b->fast->flow_borrowed = b->fast->flow != NULL;
    if (!b->fast->flow)
    {
        TRY(litryn_flow_create(b->result->allocator, b->request->typesetting,
                               b->request->max_inline_advance, &b->fast->flow));
    }
    litryn_flow_desired_from(b->fast->flow, b->request->desired, b->request->desired_user);

    if (expansion_indexed(b))
    {
        /* Sized for every run; those of a row are written when one is first read. */
        const size_t count = b->text.run_count;
        litryn_vector *runs = &b->fast->scaled_runs;
        litryn_vector *made = &b->fast->scaled_made;
        TRY(litryn_vector_init(runs, b->result->allocator, sizeof(scaled_run),
                               _Alignof(scaled_run)));
        TRY(litryn_vector_reserve_exact(runs, count ? count : 1));
        runs->length = count;
        TRY(litryn_vector_init(made, b->result->allocator, 1, 1));
        TRY(litryn_vector_reserve_exact(made, count ? count : 1));
        made->length = count;
        memset(made->data, 0, made->capacity);
    }
    TRY(litryn_vector_init(&b->fast->blocks, b->result->allocator, sizeof(cluster_block),
                           _Alignof(cluster_block)));
    b->fast->points = SIZE_MAX;
    if (uses_originals(b))
    {
        TRY(litryn_vector_init(&b->fast->tracking_sides, b->result->allocator,
                               sizeof(tracking_side), _Alignof(tracking_side)));
    }
    return LITRYN_OK;
}

/* Whether what a search certifies of the paragraph's spaces stays with the rows of its shaping: not
 * for a few rows, whose certificates cost less than the room to keep them. */
static bool follows_shaping(const builder *b)
{
    return b->fast->rows > 4 && litryn_optimizer_reuse_resuming(b);
}

static litryn_result spacing_points(builder *b, bool keep)
{
    litryn_optimizer_fast_index *f = b->fast;
    if (f->entries || f->first == f->end)
    {
        return LITRYN_OK;
    }
    void *data = NULL;
    TRY(litryn_optimizer_point_storage(f, f->end - f->first, sizeof(space_point),
                                       _Alignof(space_point), &data));
    f->entries = data;
    if (b->request->tracking_policy)
    {
        TRY(litryn_optimizer_point_storage(f, f->end - f->first, sizeof(tracking_point),
                                           _Alignof(tracking_point), &data));
        f->pairs = data;
    }
    return litryn_optimizer_index_spaces(b, keep && follows_shaping(b));
}

/* Destroys the boundaries prepared while searching the paragraph whose points are held, and what
 * was worked out of their patches. */
static void prepared_release(litryn_optimizer_fast_index *f)
{
    litryn_compose_prepared_boundary **prepared = f->prepared.data;
    for (size_t i = 0; i < f->prepared.length; ++i)
    {
        litryn_compose_prepared_destroy(prepared[i]);
    }
    litryn_vector_clear(&f->prepared);
    f->sides_before += f->tracking_sides.length;
    litryn_vector_clear(&f->tracking_sides);
}

/* The next paragraph reuses the storage for these points. */
static void points_release(litryn_optimizer_fast_index *f)
{
    prepared_release(f);
    f->places = NULL;
    f->rows = f->from = f->to = 0;
    f->entries = NULL;
    f->pairs = NULL;
    f->originals = false;
    f->first = 0;
    f->end = 0;
    f->widest = 0;
    f->block_at = 0;
    f->block_used = 0;
    f->points = SIZE_MAX;
    f->vertical = (paragraph_vertical_facts){0};
}

litryn_result litryn_optimizer_fast_paragraph(builder *b, size_t paragraph, bool vertical)
{
    if (!b->fast || paragraph >= b->text.paragraph_count)
    {
        return LITRYN_OK;
    }
    const bool indexed = b->fast->points == paragraph;
    vertical = vertical && vertical_indexed(b) && !(indexed && b->fast->vertical.indexed);
    if (indexed && !vertical)
    {
        return LITRYN_OK;
    }
    if (!indexed)
    {
        points_release(b->fast);
        TRY(litryn_flow_spacing_of(b->fast->flow, paragraph, &b->fast->spacing));
        b->fast->points = paragraph;
    }
    const litryn_typesetting_paragraph shaped =
        litryn_typesetting_paragraph_at(&b->text, paragraph);
    const size_t lo = shaped.first_run;
    const size_t end = lo + shaped.run_count;
    size_t first_cluster = 0;
    size_t end_cluster = 0;
    if (lo < end)
    {
        const litryn_typesetting_run_view first = litryn_typesetting_run_at(&b->text, lo);
        const litryn_typesetting_run_view last =
            end == lo + 1 ? first : litryn_typesetting_run_at(&b->text, end - 1);
        first_cluster = first.first_cluster;
        end_cluster = last.first_cluster + last.cluster_count;
    }
    if (end_cluster > b->text.cluster_count || first_cluster > end_cluster)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!indexed)
    {
        litryn_optimizer_fast_index *f = b->fast;
        const litryn_layout_unit margin = 2 + EXPANSION_JOIN_MARGIN;
        f->bounded = !f->spacing.backward &&
                     (!b->request->expansion_policy || expansion_indexed(b)) &&
                     shaped.run_count < (litryn_u64)(INT64_MAX / margin);
        f->fall = f->bounded ? ((litryn_layout_unit)shaped.run_count + 1) * margin : 0;
        f->scaling_certified = true;
        f->widest_scaling = (litryn_font_expansion_limit){.adjustable = true};
        /* The last cluster of a line takes no fixed letter spacing, and its own where a longer line
         * goes on after it. */
        f->bounded = f->bounded && add(f->fall, -f->spacing.floor, &f->fall) == LITRYN_OK;
        f->first = first_cluster;
        f->end = end_cluster;
        f->originals = needs_originals(b, paragraph);
        b->recall->originals = f->originals;
        b->recall->bounded = f->bounded;
        if (f->originals)
        {
            TRY(litryn_text_itemization_get(b->text.itemization, &f->items));
            f->cursor = (litryn_text_cursor){0};
        }
        f->row = litryn_shape_rows_paragraph(b->text.rows, paragraph);
        f->rows = litryn_shape_rows_paragraph(b->text.rows, paragraph + 1) - f->row;
    }
    if (vertical)
    {
        TRY(vertical_index(b, lo, end));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    return indexed || (follows_shaping(b) && !vertical) ? LITRYN_OK : spacing_points(b, false);
}

void litryn_optimizer_fast_destroy(builder *b)
{
    if (!b->fast)
    {
        return;
    }
    prepared_release(b->fast);
    litryn_vector_destroy(&b->fast->prepared);
    litryn_vector_destroy(&b->fast->scaled_runs);
    litryn_vector_destroy(&b->fast->scaled_made);
    cluster_blocks_destroy(&b->fast->blocks);
    litryn_vector_destroy(&b->fast->tracking_sides);
    if (!b->fast->flow_borrowed)
    {
        litryn_flow_destroy(b->fast->flow);
    }
    litryn_vector_destroy(&b->fast->active);
    litryn_optimizer_resumption_destroy(&b->fast->resumption);
    litryn_vector_destroy(&b->fast->cold);
    litryn_vector_destroy(&b->fast->layout);
    litryn_deallocate(b->result->allocator, b->fast, sizeof(*b->fast),
                      _Alignof(litryn_optimizer_fast_index));
    b->fast = NULL;
}

/* Adds the letter spacing and the desired spacing (LANGUAGE §6) of a line whose text of the index
 * is [from->first, to->last), kept up to `kept`; the widths the index and the patches have lack
 * them. *held false where a patch's desired spacing is not known: the line is composed. */
static litryn_result line_spacing(builder *b, const line_start *from, const line_end *to,
                                  size_t kept, litryn_justification_line *f, bool *held)
{
    const litryn_flow_engine *flow = b->fast->flow;
    const size_t first = from->first;
    const size_t last = to->last;
    const bool before = from->prefix && !from->original;
    litryn_layout_unit amount = 0;
    if (b->fast->spacing.desired)
    {
        /* The line's pieces in order (a patch, the text, a patch): each one's own, and a pair
         * across each join of two. */
        const tracking_side *sides[2] = {before ? side_at(b->fast, from->patch) : NULL,
                                         to->patch ? side_at(b->fast, to->patched) : NULL};
        if ((before && (!sides[0] || !sides[0]->desired_valid)) ||
            (to->patch && (!sides[1] || !sides[1]->desired_valid)))
        {
            *held = false;
            return LITRYN_OK;
        }
        litryn_layout_unit desired;
        TRY(litryn_flow_desired_sum(flow, first, kept, last, &desired));
        const litryn_desired_class none = {0};
        litryn_desired_class firsts[3] = {none, none, none};
        litryn_desired_class lasts[3] = {none, none, none};
        const bool present[3] = {before, first < last, to->patch != NULL};
        for (size_t k = 0; k < 2; ++k)
        {
            if (sides[k])
            {
                TRY(add(desired, sides[k]->desired, &desired));
                firsts[2 * k] = sides[k]->desired_first;
                lasts[2 * k] = sides[k]->desired_last;
            }
        }
        if (present[1])
        {
            TRY(litryn_flow_desired_class(flow, first, &firsts[1]));
            TRY(litryn_flow_desired_class(flow, last - 1, &lasts[1]));
        }
        for (size_t k = 0, previous = SIZE_MAX; k < 3; ++k)
        {
            if (!present[k])
            {
                continue;
            }
            if (previous != SIZE_MAX)
            {
                TRY(litryn_desired_pair(&lasts[previous], &firsts[k], &amount));
                TRY(add(desired, amount, &desired));
            }
            previous = k;
        }
        TRY(add(f->natural_advance, desired, &f->natural_advance));
        TRY(add(f->effective_natural_advance, desired, &f->effective_natural_advance));
    }
    /* A line's last tracked cluster takes none, and a dropped space never has any. */
    litryn_fixed_tracking_span middle;
    const litryn_fixed_tracking_span *line[] = {&from->tracking, &middle, &to->tracking};
    TRY(litryn_flow_tracking_span(flow, first, last, &middle));
    TRY(litryn_fixed_tracking_join(line, 3, &amount));
    TRY(add(f->natural_advance, amount, &f->natural_advance));
    TRY(litryn_flow_tracking_span(flow, first, kept, &middle));
    TRY(litryn_fixed_tracking_join(line, 3, &amount));
    return add(f->effective_natural_advance, amount, &f->effective_natural_advance);
}

static litryn_result prepare_candidate(builder *b, candidate *c)
{
    c->preparation_checked = true;
    const litryn_line_plan_line line = c->line; /* The longest that ends there. */
    litryn_compose_preparation preparation;
    bool reconstructed = !c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY;
    if (reconstructed)
    {
        TRY(litryn_compose_prepare_reconstruction(b->evaluator, &line, &preparation));
    }
    else
    {
        TRY(litryn_compose_prepare(b->evaluator, &line, b->options.discretionary_intrinsic,
                                   b->options.discretionary_intrinsic_user, &preparation));
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    if (reconstructed)
    {
        ++w->reconstruction_preparations;
        w->reconstruction_resolver_calls += preparation.reconstruction_work.resolver_calls;
        w->reconstruction_shaper_calls += preparation.reconstruction_work.shaper_calls;
        w->reconstruction_cluster_visits += preparation.reconstruction_work.clusters_walked;
    }
    w->discretionary_certificate_calls += preparation.certificate_called;
    if (preparation.certificate_called)
    {
        w->discretionary_uncertified += preparation.certificate == LITRYN_DISCRETIONARY_UNCERTIFIED;
        w->discretionary_certified +=
            preparation.certificate == LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM;
        w->discretionary_certified_unavailable +=
            preparation.certificate == LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE;
    }
    w->prepared_boundaries += preparation.attempted;
    w->prepared_boundary_refusals += preparation.outcome != LITRYN_LINE_DISCRETIONARY_READY;
    w->prepared_boundary_retries += preparation.work.retries;
    if (preparation.boundary)
    {
        litryn_result status = litryn_vector_append(&b->fast->prepared, &preparation.boundary, 1);
        if (status != LITRYN_OK)
        {
            litryn_compose_prepared_destroy(preparation.boundary);
            return status;
        }
        c->prepared = preparation.boundary;
        litryn_compose_prepared_facts facts;
        litryn_compose_prepared_get(c->prepared, &facts);
        w->bounded_floor_certificates += facts.bounded_floor_valid;
        w->prepared_prefix_facts += !facts.unavailable;
        /* A LEFT patch that carries spaces borrows their original certificates
         * only through this proof; generated, changed or trailing spaces stay exact. */
        bool incoming_spacing = false;
        if (!facts.unavailable && !reconstructed)
        {
            litryn_compose_prefix *incoming = NULL;
            TRY(litryn_compose_prepared_prefix(c->prepared, &incoming));
            if (incoming)
            {
                litryn_compose_prefix_facts f;
                litryn_compose_prefix_get_facts(incoming, &f);
                incoming_spacing = f.spacing;
                litryn_compose_prefix_destroy(incoming);
            }
        }
        if ((reconstructed || b->request->tracking_policy || b->request->fitting ||
             b->request->desired || facts.spacing || incoming_spacing) &&
            !facts.unavailable)
        {
            TRY(litryn_optimizer_tracking_prepare(b, c->prepared));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
        }
        if (b->request->expansion_policy && !facts.unavailable)
        {
            TRY(litryn_compose_prepared_measure(b->evaluator, c->prepared));
        }
    }
    return LITRYN_OK;
}

/* The prepared boundary the lines ending at candidate c share, made the first time one is asked
 * for; NULL where a line there is only composed. Each asking reads its text: a kept search's
 * frontiers hold what their own lines asked for. */
static litryn_result boundary_at(builder *b, candidate *c, litryn_compose_prepared_boundary **out)
{
    *out = NULL;
    const bool prepares = c->authored || c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                              ? b->options.discretionary_intrinsic != NULL
                              : b->options.reconstructed_spacing_intrinsic && c->unsafe;
    if (!prepares || c->line.end != LITRYN_LINEFLOW_SOFT_WRAP)
    {
        return LITRYN_OK;
    }
    if (!c->preparation_checked)
    {
        TRY(prepare_candidate(b, c));
    }
    *out = b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY ? c->prepared : NULL;
    if (*out)
    {
        size_t start;
        size_t end;
        litryn_compose_prepared_reads(*out, &start, &end);
        litryn_optimizer_resume_patched(&b->fast->resumption, start, end);
    }
    return LITRYN_OK;
}

/* No sum of the places and the spacing of two sides overflows. */
#define SIDE_MOST (INT64_MAX / 32)

static bool side_adds_up(litryn_layout_unit value)
{
    return value >= -SIDE_MOST && value <= SIDE_MOST;
}

/* The place of a side of the index's text with `patch` beside it: `past` is 1 where lines end
 * there and -1 where they start. */
static line_place side_place(const litryn_flow_side *s, int past, litryn_layout_unit patch,
                             litryn_layout_unit stretch, litryn_layout_unit shrink)
{
    line_place place = {.known = s->distance <= (litryn_u64)SIDE_MOST && side_adds_up(s->part) &&
                                 side_adds_up(s->joined) && side_adds_up(patch) &&
                                 side_adds_up(stretch) && side_adds_up(shrink)};
    if (place.known)
    {
        place.at = (litryn_layout_unit)s->distance + past * (s->part - s->joined + patch);
    }
    return place;
}

/* What a refused width leaves: the index does not hold the lines, and each is composed. */
static litryn_result held_side(litryn_result status, bool *held)
{
    *held = status == LITRYN_OK;
    return status == LITRYN_ERROR_LIMIT ? LITRYN_OK : status;
}

/* The rest of a word, as the lines that start with it have it: *side its patch's in the index's
 * terms, NULL for a rest proved to be the text itself. False, and counted why, where the index
 * holds no line after it. */
static litryn_result start_rest(builder *b, size_t paragraph, line_start *out,
                                litryn_compose_prefix_facts *rest, const tracking_side **side,
                                bool *held)
{
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    litryn_flow_engine *flow = b->fast->flow;
    *held = false;
    litryn_compose_prefix_get_facts(out->prefix, rest);
    size_t visits = 0;
    ++w->prefix_identity_queries;
    litryn_compose_prefix_original(b->evaluator, out->prefix, &out->original, &visits);
    w->prefix_identity_visits += visits;
    if (!out->original)
    {
        if (rest->origin != LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY)
        {
            ++w->compact_prefix_fallback_kind;
            return LITRYN_OK;
        }
        /* Its spaces (one ending its run, as a space between Latin and Hebrew text in a
         * left-to-right paragraph ends the Latin run) lend their original certificates when each is
         * proved original. */
        litryn_compose_cluster_view clusters = {0};
        litryn_compose_prefix_clusters(out->prefix, &clusters);
        *side = indexed_side(b, &clusters);
        out->patch = *side ? clusters.cache_index : SIZE_MAX;
        if (!rest->visible || (rest->spacing && (!*side || !(*side)->spacing_valid)))
        {
            ++w->compact_prefix_fallback_spacing;
            return LITRYN_OK;
        }
        if (!rest->bidi)
        {
            ++w->compact_prefix_fallback_bidi;
            return LITRYN_OK;
        }
    }
    size_t at;
    if ((!out->original && !rest->compact) || rest->paragraph != paragraph ||
        rest->logical_start != out->start ||
        !litryn_flow_cluster_find(flow, rest->logical_end, &at))
    {
        ++w->compact_prefix_fallback_topology;
        return LITRYN_OK;
    }
    out->floor = rest->logical_end;
    if (at < b->text.cluster_count)
    {
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, at);
        const litryn_typesetting_run *r = litryn_typesetting_run_at(&b->text, c.run).record;
        out->safe = c.logical_start == out->floor && !r->object &&
                    (r->capabilities & LITRYN_TYPESETTING_CONCAT_SAFETY_VALID) &&
                    !(c.flags & LITRYN_TYPESETTING_UNSAFE_TO_CONCAT);
    }
    *held = true;
    if (out->original)
    {
        /* One measurement group with the text after it, and as wide as the text it is. */
        litryn_layout_unit width;
        TRY(litryn_flow_measure_range(flow, out->start, out->floor, &width));
        *held = rest->tail.run != SIZE_MAX && width == rest->natural_advance;
        const space_point *last = at ? space_at(b, at - 1) : NULL;
        out->spaced = !last || last->ordinary || last->discarded;
        return LITRYN_OK;
    }
    out->text = out->floor;
    out->spaced = rest->spacing;
    out->width = rest->natural_advance;
    out->tracking = rest->tracking;
    return LITRYN_OK;
}

/* Reads what the lines of a paragraph that start at `start`, after `prefix`, have in common. */
static litryn_result start_read(builder *b, size_t paragraph, size_t start,
                                litryn_compose_prefix *prefix, line_start *out)
{
    *out = (line_start){.prefix = prefix,
                        .read = true,
                        .start = start,
                        .floor = start,
                        .text = start,
                        .side = {.run = SIZE_MAX},
                        .patch = SIZE_MAX};
    out->rtl = litryn_typesetting_start_at(&b->text, paragraph).base_level & 1;
    litryn_compose_prefix_facts rest = {0};
    const tracking_side *side = NULL;
    bool held = true;
    TRY(prefix ? start_rest(b, paragraph, out, &rest, &side, &held) : LITRYN_OK);
    if (!held || !litryn_flow_cluster_find(b->fast->flow, out->text, &out->first))
    {
        return LITRYN_OK;
    }
    out->held = true;
    const space_point *p = space_at(b, out->first);
    if (!p)
    {
        return LITRYN_OK; /* The paragraph's end. */
    }
    out->bad = p->bad_before;
    out->unsuppressed = p->unsuppressed_before;
    out->suppressed = p->suppressed_before;
    out->stretch = p->stretch_before;
    out->shrink = p->shrink_before;
    if (side && rest.spacing)
    {
        TRY(add(out->stretch, -side->space_stretch, &out->stretch));
        TRY(add(out->shrink, -side->space_shrink, &out->shrink));
    }
    TRY(held_side(litryn_flow_side_at(b->fast->flow, out->first, true,
                                      prefix && !out->original ? &rest.tail : NULL, &out->side),
                  &out->held));
    if (out->held)
    {
        out->place = side_place(&out->side, -1, out->width, out->stretch, out->shrink);
        out->place.composed = out->bad + out->unsuppressed + out->suppressed;
    }
    return LITRYN_OK;
}

/* A line's end with a patch. *held false, and counted why, where the index holds no line there. */
static litryn_result end_patch(builder *b, const litryn_compose_prepared_facts *p, line_end *out,
                               bool *held)
{
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    *held = false;
    out->text = p->left_start;
    out->from = p->candidate.logical_start;
    out->reach = p->left_floor;
    out->bounded = p->bounded_floor_valid;
    out->refused = p->unavailable;
    if (p->reconstruction)
    {
        /* What of its admission no line's start changes. */
        bool eligible;
        ++w->reconstruction_reuse_queries;
        const litryn_compose_prepared_use use = {.has_left_splice_floor = true,
                                                 .left_splice_floor = out->from};
        TRY(litryn_compose_prepared_can_reuse(b->evaluator, out->patch, &p->candidate, use,
                                              &eligible));
        if (!eligible)
        {
            ++w->prepared_fallback_start;
            return LITRYN_OK;
        }
    }
    if (out->refused)
    {
        *held = true;
        return LITRYN_OK;
    }
    if (p->empty)
    {
        ++w->prepared_fallback_empty;
        return LITRYN_OK;
    }
    if (!p->certified ||
        (p->spacing && !prepared_spacing(b, out->patch, &out->stretch, &out->shrink)))
    {
        ++w->prepared_fallback_spacing;
        return LITRYN_OK;
    }
    out->width = p->left_advance;
    TRY(add(p->left_advance, -p->left_suppression, &out->kept_width));
    out->tracking = p->left_tracking;
    litryn_compose_cluster_view clusters = {0};
    litryn_compose_prepared_clusters(out->patch, &clusters);
    const tracking_side *side = indexed_side(b, &clusters);
    out->patched = side ? clusters.cache_index : SIZE_MAX;
    *held = true;
    return LITRYN_OK;
}

/* Reads what the lines that end at candidate c have in common, the patch there made if it is not
 * yet. */
static litryn_result end_read(builder *b, candidate *c, line_end *out)
{
    litryn_optimizer_fast_index *f = b->fast;
    *out = (line_end){.read = true,
                      .text = c->line.visible_end,
                      .whole = {.run = SIZE_MAX},
                      .side = {.run = SIZE_MAX},
                      .patched = SIZE_MAX};
    litryn_compose_prepared_facts p = {.left_head = {.run = SIZE_MAX},
                                       .left_head_retained = {.run = SIZE_MAX}};
    if (!c->authored && c->line.source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY && !c->unsafe)
    {
        out->forced = c->terminal && c->line.end == LITRYN_LINEFLOW_HARD_BREAK;
    }
    else
    {
        bool held = false;
        TRY(boundary_at(b, c, &out->patch));
        if (out->patch)
        {
            litryn_compose_prepared_get(out->patch, &p);
            TRY(end_patch(b, &p, out, &held));
        }
        if (!held || out->refused)
        {
            out->held = held;
            return LITRYN_OK;
        }
    }
    if (!litryn_flow_cluster_find(f->flow, out->text, &out->last))
    {
        return LITRYN_OK;
    }
    out->held = true;
    out->kept = out->last;
    out->suffix = out->text;
    const space_point *last = out->last ? space_at(b, out->last - 1) : NULL;
    if (!last)
    {
        return LITRYN_OK; /* The paragraph's start. */
    }
    if (!out->patch && c->line.end == LITRYN_LINEFLOW_SOFT_WRAP &&
        (last->ordinary || last->discarded))
    {
        out->suffix = last->suffix;
        out->kept = litryn_flow_cluster_lower(f->flow, out->suffix);
        const space_point *dropped = space_at(b, out->kept);
        if (!dropped)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out->dropped = dropped->suppressed_before;
    }
    out->bad = last->bad_after;
    out->suppressed = last->suppressed_after;
    out->negative = last->negative;
    out->keeps = last->keeps;
    /* What the line drops or its patch keeps after the text resets with it, or keeps it whole. */
    const tracking_side *ending = side_at(f, out->patched);
    out->reset = last->reset < out->kept && !(ending && ending->keeps) ? last->reset : out->kept;
    const space_point *before = out->reset ? space_at(b, out->reset - 1) : NULL;
    out->based = before ? before->based : 0;
    out->spaces = f->spacing.desired || f->spacing.tracked < out->last || out->tracking.any;
    TRY(held_side(litryn_flow_side_at(f->flow, out->last - 1, false, &p.left_head, &out->whole),
                  &out->held));
    const space_point *kept = out->kept ? space_at(b, out->kept - 1) : NULL;
    if (!kept || !out->held)
    {
        return LITRYN_OK;
    }
    out->unsuppressed = kept->unsuppressed_after;
    TRY(add(out->stretch, kept->stretch_after, &out->stretch));
    TRY(add(out->shrink, kept->shrink_after, &out->shrink));
    out->drops = out->kept != out->last || p.left_head_retained.design != p.left_head.design;
    out->side = out->whole;
    if (out->drops)
    {
        TRY(held_side(
            litryn_flow_side_at(f->flow, out->kept - 1, false, &p.left_head_retained, &out->side),
            &out->held));
    }
    if (out->held)
    {
        out->place = side_place(&out->side, 1, out->kept_width, out->stretch, out->shrink);
        out->place.composed = last->bad_after + last->unsuppressed_after + last->suppressed_after;
    }
    return LITRYN_OK;
}

/* Whether one line has these two sides and the index holds it. A break's patch is the same on every
 * line that starts before it, and after the rest of a word where shaping it anew reaches back as
 * far as it did: to `reach`, where the rest ends there or earlier; else to the rest's end, where
 * that is the line's own start or the text may be shaped apart. */
static bool sides_meet(const builder *b, const line_start *from, const line_end *to)
{
    if (!to->patch)
    {
        return from->floor <= to->text && (!from->prefix || from->start < to->text) &&
               !(to->forced && (!from->prefix || b->request->fitting));
    }
    if (from->start < to->from || from->start >= to->text)
    {
        return false;
    }
    return !from->prefix ||
           (to->bounded && from->floor < to->text &&
            (from->floor <= to->reach || from->floor == from->start || from->safe));
}

/* Counts why two sides do not meet. */
static void sides_apart(builder *b, const line_start *from, const line_end *to)
{
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    if (!from->prefix)
    {
        w->prepared_fallback_start += to->patch != NULL;
    }
    else if (to->patch && !to->bounded)
    {
        ++w->compact_prefix_fallback_floor_certificate;
        ++w->prepared_fallback_prefix;
    }
    else if (to->patch && from->floor >= to->text)
    {
        ++w->compact_prefix_fallback_join;
    }
    else
    {
        ++w->compact_prefix_fallback_topology;
    }
}

/* What of the text of a line, both of whose sides the index has, it does not certify: how many
 * clusters; a space among what the line keeps, or among what it drops at its end; and its first
 * space, of which it keeps nothing. */
typedef struct line_uncertified
{
    size_t clusters;
    bool kept, dropped, first;
} line_uncertified;

static line_uncertified uncertified_between(const line_start *from, const line_end *to)
{
    const bool text = to->kept > from->first;
    return (line_uncertified){.clusters = from->first < to->last ? to->bad - from->bad : 0,
                              .kept = text && to->unsuppressed != from->unsuppressed,
                              .dropped = (text ? to->kept : from->first) < to->last &&
                                         to->suppressed != (text ? to->dropped : from->suppressed),
                              .first =
                                  from->spaced && (text ? to->suffix : from->text) <= from->floor};
}

/* Counts a line that the index does not hold for its spaces. */
static void spacing_unheld(builder *b, const line_start *from, const line_end *to)
{
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    w->compact_prefix_fallback_spacing += from->prefix != NULL;
    w->prepared_fallback_spacing += !from->prefix && to->patch;
}

/* Reads the sides of a line from byte `start` after `prefix` to candidate c that are not read yet:
 * its end only where the index holds its start, as that may shape the break there. */
static litryn_result sides_read(builder *b, candidate *c, size_t start,
                                litryn_compose_prefix *prefix, line_start *from, line_end *to)
{
    if (!from->read || !litryn_compose_prefix_equal(from->prefix, prefix))
    {
        TRY(start_read(b, c->line.paragraph, start, prefix, from));
    }
    return from->held && !to->read ? end_read(b, c, to) : LITRYN_OK;
}

/* The line of sides `from` and `to`, from byte `start` after `prefix` and `lines` lines to
 * candidate c, into `out`: every fact a search reads of it, or out->fast false where the index does
 * not hold it and it is composed, *u then what of its text is why. */
static litryn_result line_between(builder *b, candidate *c, size_t start,
                                  litryn_compose_prefix *prefix, size_t lines, line_start *from,
                                  line_end *to, evaluated *out, line_uncertified *u)
{
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    *u = (line_uncertified){0};
    out->fast = false;
    out->composed.prefix = NULL;
    TRY(sides_read(b, c, start, prefix, from, to));
    w->compact_prefix_candidates += prefix != NULL;
    if (!from->held || !to->held)
    {
        return LITRYN_OK;
    }
    if (!sides_meet(b, from, to))
    {
        sides_apart(b, from, to);
        return LITRYN_OK;
    }
    out->compact_prefix = prefix != NULL;
    out->prepared = to->patch;
    out->expansion[0] = (litryn_paragraph_expansion_line){0};
    out->tracking[0] = (litryn_paragraph_tracking_line){0};
    out->facts[0] = (litryn_justification_line){.target_advance = b->search_measure};
    if (to->refused)
    {
        ++w->prepared_unavailable_edges;
        out->count = 0;
        out->usable = false;
        out->fast = true;
        return LITRYN_OK;
    }
    /* Its text of the index is [first, last), of which it keeps [first, kept). */
    const size_t first = from->first;
    const size_t last = to->last;
    const bool text = to->kept > first;
    const size_t kept = text ? to->kept : first;
    if (first < last && (from->side.run == SIZE_MAX || to->whole.run == SIZE_MAX))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A line's text is its searched paragraph's. */
    }
    /* Independent state certificates: an uncertified suppressed space is still
     * eligible internally, and a suppressed-only certificate needs no capacity. */
    *u = uncertified_between(from, to);
    w->uncertified_unsuppressed_edges += !u->clusters && u->kept;
    w->uncertified_suppressed_edges += !u->clusters && !u->kept && u->dropped;
    if (u->clusters || u->kept || u->dropped || u->first)
    {
        spacing_unheld(b, from, to);
        return LITRYN_OK;
    }
    litryn_layout_unit whole = 0;
    litryn_layout_unit width = 0;
    TRY(first < last ? litryn_flow_between(&from->side, &to->whole, &whole) : LITRYN_OK);
    width = text ? whole : 0;
    TRY(text && to->drops ? litryn_flow_between(&from->side, &to->side, &width) : LITRYN_OK);
    litryn_justification_line *f = &out->facts[0];
    TRY(add(from->width, to->width, &f->natural_advance));
    TRY(add(f->natural_advance, whole, &f->natural_advance));
    TRY(add(from->width, to->kept_width, &f->effective_natural_advance));
    TRY(add(f->effective_natural_advance, width, &f->effective_natural_advance));
    if (text)
    {
        TRY(add(to->stretch, -from->stretch, &f->total_stretch));
        TRY(add(to->shrink, -from->shrink, &f->total_shrink));
    }
    bool held = true;
    if (to->spaces || from->tracking.any)
    {
        TRY(line_spacing(b, from, to, kept, f, &held));
        if (!held)
        {
            spacing_unheld(b, from, to);
            return LITRYN_OK;
        }
    }
    const size_t ranges = kept != last ? 2 : 1;
    ++w->space_queries;
    w->range_queries += ranges;
    w->incoming_prefix_space_queries += prefix != NULL;
    w->incoming_prefix_range_queries += prefix ? ranges : 0;
    out->count = 1;
    out->usable = true;
    out->lines[0] = (litryn_line_compose_line){.paragraph = c->line.paragraph,
                                               .max_inline_advance = b->search_measure,
                                               .logical_start = start,
                                               .logical_length = c->line.visible_end - start,
                                               .display_length = c->line.visible_end - start,
                                               .consumed_boundary = c->line.consumed_boundary,
                                               .end = c->line.end};
    TRY(line_tracking(b, from, to, kept, out, &held));
    TRY(line_protrusion(b, from, to, kept, lines, out, &held));
    if (!held)
    {
        return LITRYN_OK;
    }
    TRY(line_scale(b, from, to, text, width, out));
    if (to->forced)
    {
        out->count = 2;
        out->facts[1] = (litryn_justification_line){.target_advance = b->following_measure};
        out->lines[1] = (litryn_line_compose_line){.paragraph = c->line.paragraph,
                                                   .max_inline_advance = b->following_measure,
                                                   .logical_start = c->line.consumed_boundary,
                                                   .consumed_boundary = c->line.consumed_boundary,
                                                   .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        out->expansion[1] = (litryn_paragraph_expansion_line){0};
        out->tracking[1] = (litryn_paragraph_tracking_line){0};
    }
    if (prefix)
    {
        w->prefix_identity_reuses += from->original;
        w->spaced_prefix_lines += from->original && from->spaced;
        ++*(to->patch ? &w->compact_prefix_prepared_edges : &w->compact_prefix_safe_edges);
    }
    w->safe_queries += !prefix && !to->patch;
    if (to->patch)
    {
        ++w->prepared_reuse_edges;
        w->suppressed_patch_lines += !to->kept_width;
        TRY(litryn_compose_prepared_prefix(to->patch, &out->composed.prefix));
    }
    out->fast = true;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_edge(builder *b, candidate *c, size_t start,
                                         litryn_compose_prefix *prefix, size_t line_ordinal,
                                         evaluated *edge)
{
    if (!b->fast->entries)
    {
        TRY(spacing_points(b, false));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    line_start from = {0};
    line_end to = {0};
    line_uncertified u;
    return line_between(b, c, start, prefix, line_ordinal, &from, &to, edge, &u);
}

/* What is left of the word a composed line breaks is its break's own where the two are alike in all
 * a later line reads (litryn_compose_prefix_equal). So whether the index holds the lines after it
 * follows from where the line ends, not from which line ended there. On a refusal the edge holds
 * none. */
litryn_result litryn_optimizer_own_rest(builder *b, candidate *c, evaluated *edge)
{
    if (!edge->composed.prefix)
    {
        return LITRYN_OK;
    }
    litryn_compose_prepared_boundary *boundary;
    litryn_compose_prefix *own = NULL;
    litryn_result status = boundary_at(b, c, &boundary);
    if (status == LITRYN_OK && boundary)
    {
        status = litryn_compose_prepared_prefix(boundary, &own);
    }
    const bool refused =
        status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (refused || litryn_compose_prefix_equal(own, edge->composed.prefix))
    {
        litryn_compose_prefix_destroy(edge->composed.prefix);
        edge->composed.prefix = own;
        return status;
    }
    litryn_compose_prefix_destroy(own);
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_widening(const builder *b, size_t paragraph, bool *widens)
{
    /* Without the index, the engine the search measures this story with. */
    const litryn_flow_engine *flow =
        b->fast ? b->fast->flow
                : litryn_compose_evaluator_flow(b->evaluator, b->request->max_inline_advance);
    litryn_flow_spacing spacing = {.negative = true};
    if (flow)
    {
        TRY(litryn_flow_spacing_of(flow, paragraph, &spacing));
    }
    *widens = !spacing.negative;
    return LITRYN_OK;
}

/* The boundary prepared at the break state s stands at, NULL where it needs none. */
static litryn_result state_boundary(builder *b, const state *s,
                                    litryn_compose_prepared_boundary **out)
{
    *out = s->prepared;
    if (!s->prepare_selected)
    {
        return LITRYN_OK;
    }
    TRY(boundary_at(b, litryn_optimizer_candidate_at(b, s->candidate), out));
    return *out ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT; /* Its search had prepared it. */
}

/* The rest of a broken word that the line after state `s` begins with, NULL without one: the line
 * after a mandatory break reads nothing of the one before. */
static litryn_compose_prefix *prefix_after(const builder *b, const state *s)
{
    return s->candidate == SIZE_MAX || litryn_optimizer_candidate_at(b, s->candidate)->mandatory
               ? NULL
               : s->prefix;
}

litryn_result litryn_optimizer_break_verify(builder *b, const state *s, const state *previous)
{
    litryn_compose_prepared_boundary *boundary = NULL;
    TRY(s->fast_records ? state_boundary(b, s, &boundary) : LITRYN_OK);
    if (!boundary)
    {
        return LITRYN_OK; /* Its line ends at no break that needs one. */
    }
    litryn_paragraph_interactive_work *w = &b->report.interactive;
    const litryn_line_plan_line *line = &s->records[0].selected;
    litryn_compose_prefix *prefix = prefix_after(b, previous);
    litryn_compose_prefix_facts rest = {.logical_end = line->logical_start};
    if (prefix)
    {
        litryn_compose_prefix_get_facts(prefix, &rest);
    }
    const litryn_compose_prepared_use use = {.incoming_prefix = prefix != NULL,
                                             .has_left_splice_floor = true,
                                             .left_splice_floor = rest.logical_end};
    litryn_compose_prepared_facts facts;
    litryn_compose_prepared_get(boundary, &facts);
    w->reconstruction_verifications += facts.reconstruction;
    ++w->selected_certificate_verifications;
    bool matches = false;
    TRY(litryn_compose_prepared_verify(b->evaluator, boundary, line, use,
                                       b->request->discretionary_policy,
                                       b->request->discretionary_user, &matches));
    w->certificate_mismatches += !matches;
    return matches ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_optimizer_fast_heights(builder *b, const state *s, const state *previous,
                                            litryn_optimizer_plan_line *lines)
{
    const candidate *c = litryn_optimizer_candidate_at(b, s->candidate);
    const size_t start = lines[0].value.selected.logical_start;
    litryn_compose_prefix *prefix = prefix_after(b, previous);
    litryn_paragraph_vertical v[LITRYN_OPTIMIZER_EDGE_LINES];
    litryn_compose_prepared_boundary *left = NULL;
    bool certified = s->fast_records;
    TRY(certified ? state_boundary(b, s, &left) : LITRYN_OK);
    TRY(certified
            ? litryn_optimizer_certified_vertical(b, c, start, prefix, left, &v[0], &certified)
            : LITRYN_OK);
    /* The line past a separator that ends its paragraph holds no text. */
    TRY(certified && s->record_count == 2
            ? vertical_line(b, start, start, NULL, NULL, &v[1], &certified)
            : LITRYN_OK);
    if (!certified && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        evaluated e = {0};
        b->report.line_start = start;
        b->report.boundary = c->line.consumed_boundary;
        ++b->report.work.edges;
        ++b->report.work.height_lines;
        TRY(litryn_optimizer_evaluate(b, c, start, prefix, previous->lines, &e));
        litryn_result status = LITRYN_OK;
        if (!e.usable)
        {
            ++b->report.work.refused_edges;
            b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
        }
        else if (e.count != s->record_count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0;
             e.usable && k < e.count && k < LITRYN_OPTIMIZER_EDGE_LINES && status == LITRYN_OK; ++k)
        {
            status = litryn_optimizer_vertical(b->request->flow, &e, k, &v[k]);
        }
        litryn_compose_prefix_destroy(e.composed.prefix);
        TRY(status);
    }
    for (size_t k = 0; k < s->record_count && k < LITRYN_OPTIMIZER_EDGE_LINES &&
                       b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
         ++k)
    {
        lines[k].value.flow = (litryn_paragraph_flow_line){.above = v[k].above,
                                                           .below = v[k].below,
                                                           .ascent = v[k].ascent,
                                                           .leading = v[k].leading};
    }
    return LITRYN_OK;
}

/* Finalize the active frontier once per destination, scanning only already
 * admitted states. With no incoming reconstruction prefix and no fitness
 * demerits, states alike in their hyphen run and whether their line ends in a
 * hyphen (all the consecutive- and final-hyphen demerits read) have identical
 * future facts and increments on every outgoing edge. Keep all stored states (and
 * their stable indices) for replay; only the active expansion is represented by
 * its best ordered predecessor. A componentwise ceiling preserves
 * checked-arithmetic refusal on losing paths. Fitness demerits, adjustment
 * environments (including inactive controls), varying placement and transformed
 * prefixes retain their existing traversal and independent work controls. */
static bool frontier_folds(const builder *b)
{
    const litryn_paragraph_scoring *cost = &b->request->scoring;
    return !b->request->line_measure_count && !b->request->expansion_policy &&
           !b->request->tracking_policy && !b->request->fitting &&
           !b->options.expansion_intrinsic && !b->options.tracking_intrinsic &&
           !b->options.fitting_intrinsic && !cost->adjacent_fitness_demerits;
}

static active_group frontier(builder *b, active_group group)
{
    if (group.count < 2 || !frontier_folds(b))
    {
        return group;
    }
    const state *states = b->states.data;
    group.best = group.first;
    for (size_t i = group.first; i < group.first + group.count; ++i)
    {
        /* A run of hyphenated lines (hyphenate_limit) bars edges from one state and not from
         * another, a line ending in a hyphen costs the next one's hyphen more, and lines beside a
         * drop cap have their own measure, so their futures differ. */
        if (states[i].prefix || states[i].hyphens != states[group.first].hyphens ||
            states[i].discretionary != states[group.first].discretionary ||
            litryn_optimizer_counts_apart(b, states[i].lines, states[group.first].lines))
        {
            return group;
        }
        state value = states[i];
        state best = states[group.best];
        /* The next edge's tie is the predecessor's state index, not its parent. */
        value.predecessor = i;
        best.predecessor = group.best;
        if (litryn_optimizer_better(b, &value, &best))
        {
            group.best = i;
        }
        if (states[i].score > group.score)
        {
            group.score = states[i].score;
        }
        if (states[i].parts > group.parts)
        {
            group.parts = states[i].parts;
        }
        if (states[i].overflow > group.overflow)
        {
            group.overflow = states[i].overflow;
        }
        if (states[i].automatic > group.automatic)
        {
            group.automatic = states[i].automatic;
        }
        if (states[i].discretionaries > group.discretionaries)
        {
            group.discretionaries = states[i].discretionaries;
        }
        if (states[i].lines > group.lines)
        {
            group.lines = states[i].lines;
        }
    }
    const state *best = &states[group.best];
    group.guard = group.score != best->score || group.parts != best->parts ||
                  group.overflow != best->overflow || group.automatic != best->automatic ||
                  group.discretionaries != best->discretionaries || group.lines != best->lines;
    group.folded = !group.guard || group.count > 2;
    group.shared = true;
    return group;
}

/* Fit-first ranks summed overflow before everything else, and overflow is additive
 * and independent of adjustment history. Splitting an overfull line at a legal
 * break therefore strictly lowers a complete path's rank (PARAGRAPH_OPTIMIZATION,
 * "Width retirement"). Glyph scaling's capacity sums along a line only where every run's is
 * certified: a withheld run asks the policy about each slice, which may answer each width
 * differently.
 *
 * Protrusion keeps the exchange. A line's target is its measure T plus the allowances it counts
 * (both edges' when optically justified, else its placement's), each at least 0 and at most its
 * edge cluster's natural advance (ask_hang refuses more). Take the retired line W from i to
 * d, its head A from i to the midpoint m, and the line B from m to d; c is compressed width and
 * e(X) what X's target adds to its T. Which of two clusters stands left of the other follows from
 * the least level between them (UAX #9, rule L2), so A and B are ordered as W orders them, and each
 * edge of W is the edge that A or B has on that side (retirement_edges). A paragraph sets its
 * placement and justification, and A is soft, so justified wherever W is: what W counts at an
 * edge of A's A counts too, and e(W) - e(A) is at most what W hangs at edges of B's. Where B has
 * two clusters that is B's own. Where it has one, W has one edge there, whose allowance is B's or,
 * at the right where B's left leaves less, at most the cluster's advance, which B's two then make
 * up. So e(W) - e(A) <= h, B's two allowances, whichever B counts. With
 * c(W) >= c(A) + c(B) - 1 - s, s the midpoint's shortfall (retirement_point), and A overfull, the
 * split's overflow over(A) + over(B) is below over(W) where c(B) - h - s >= 2 (over(B) = 0) and
 * h + s <= T - 2, T here B's (over(B) > 0): retirement_discharged checks both with
 * RETIREMENT_MARGIN. A line of one cluster takes at its right only what its left leaves, so a head
 * A of one cluster may count less at its right than W: such a line is no midpoint's
 * (retirement_head). Placement that follows a line's page side follows its start, which W and A
 * share.
 *
 * The split has one line more, so each line after W comes one later. From the paragraph's second
 * line on none has a narrower measure than the one before it (litryn_optimizer_line_place), so they
 * overflow no more there, and a hyphenate zone bars no more of them. Beside a drop cap a line hangs
 * nothing at the cap's side: W and A, in one place, alike, and h counts what B's clusters would
 * hang in any (litryn_optimizer_evaluated.hang). */
static bool retirement_applies(const builder *b)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    if (b->options.complete_traversal || b->fast->spacing.backward)
    {
        return false;
    }
    for (int place = 0; place < LITRYN_OPTIMIZER_LINE_PLACES; ++place)
    {
        if (litryn_optimizer_place_measure(b, (litryn_optimizer_line_place)place) <=
            RETIREMENT_MARGIN)
        {
            return false;
        }
    }
    return !q->expansion_policy || b->fast->scaling_certified;
}

/* A candidate as the exchange midpoint m of retired lines: a shape-safe soft base break. */
typedef struct retirement_point
{
    bool usable;
    bool embedded; /* The last cluster a line that ends here keeps is, so a longer one may have both
                    * its edges past m. */
    size_t kept;   /* One past that cluster. */
    /* What a line from before m gains by running on past it, beside the line from m: at least what
     * its compressed width exceeds the sum of its two parts' by, and below zero where it may fall
     * short of them: by `shortfall`, which the line from m must make up at every destination
     * (retirement_discharged); no line does where m is not usable. */
    litryn_layout_unit gain, shortfall;
} retirement_point;

/* Whether each edge of a line running on past m, its text there [.., kept) and from `next` on, is
 * an edge of one of its two parts (retirement_applies), whose clusters have the levels they have in
 * it: the spaces that the line to m drops, `last` the last of them, stand between the two parts, at
 * one level that is above neither neighbour's. */
static bool retirement_edges(const builder *b, const space_point *last, size_t kept, size_t next)
{
    if (last->invalid <= kept)
    {
        return true;
    }
    size_t runs[] = {kept, next - 1, kept - 1, next};
    for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); ++i)
    {
        runs[i] = litryn_typesetting_cluster_at(&b->text, runs[i]).run;
    }
    const unsigned char level = litryn_typesetting_run_at(&b->text, runs[0]).record->level;
    return runs[0] == runs[1] &&
           level <= litryn_typesetting_run_at(&b->text, runs[2]).record->level &&
           level <= litryn_typesetting_run_at(&b->text, runs[3]).record->level;
}

/* Reads m = c. A line that ends at c suppresses its last spaces [kept, next), where they are
 * ordinary or discarded; any other last cluster (a letter, an ideograph, a hyphen, a space of
 * code) it keeps, with every capacity of its own. A longer line sets the suffix at its width less
 * every capacity it brings (word spacing's shrink, glyph scaling's, the letter spacing of the
 * pairs it closes), with its desired spacing, and the shorter line's last tracked cluster takes
 * its fixed letter spacing again (at least the least amount any cluster takes). The sum depends on
 * c alone, so a group kept by an earlier search reads it again (PARAGRAPH_OPTIMIZATION, "Width
 * retirement"). */
static litryn_result retirement_point_at(builder *b, const candidate *c, retirement_point *out)
{
    *out = (retirement_point){.shortfall = INT64_MAX};
    if (c->mandatory || c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY ||
        c->line.end != LITRYN_LINEFLOW_SOFT_WRAP || c->unsafe)
    {
        return LITRYN_OK;
    }
    litryn_flow_engine *flow = b->fast->flow;
    const size_t next = litryn_flow_cluster_lower(flow, c->line.visible_end);
    const space_point *at_last = next ? space_at(b, next - 1) : NULL;
    if (!at_last)
    {
        return LITRYN_OK;
    }
    const size_t kept = at_last->ordinary || at_last->discarded
                            ? litryn_flow_cluster_lower(flow, at_last->suffix)
                            : next;
    const space_point *at_kept = next > kept ? space_at(b, kept) : NULL;
    if (next > kept && !at_kept)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit width = 0;
    litryn_layout_unit gain = 0;
    if (next > kept)
    {
        TRY(litryn_flow_measure_range(flow, at_last->suffix, c->line.visible_end, &width));
        /* Measured apart, it is within one unit of what the line takes for it. */
        gain = width - 1 - (at_last->shrink_after - at_kept->shrink_before);
    }
    const litryn_paragraph_optimizer_request *q = b->request;
    if (q->expansion_policy)
    {
        bool certified;
        litryn_u32 ppm;
        TRY(widest_shrink(b, kept, next, &certified, &ppm));
        if (!certified)
        {
            return LITRYN_OK;
        }
        litryn_layout_unit grown = 0;
        litryn_layout_unit scaled = 0;
        if (width > 0)
        {
            TRY(litryn_expansion_capacity(
                width, (litryn_font_expansion_limit){.adjustable = true, .shrink_ppm = ppm}, &grown,
                &scaled));
        }
        gain -= scaled + EXPANSION_JOIN_MARGIN;
    }
    if (q->tracking_policy)
    {
        const tracking_point *before = kept ? pair_at(b, kept - 1) : NULL;
        const tracking_point *after = pair_at(b, next);
        if (!before || !after || before->uncertified != after->uncertified)
        {
            return LITRYN_OK;
        }
        tracking_total pairs;
        litryn_layout_unit shrink;
        TRY(tracking_total_difference(after->shrink, before->shrink, &pairs));
        TRY(tracking_total_narrow(pairs, &shrink));
        gain -= shrink;
    }
    litryn_fixed_tracking_span suffix;
    TRY(litryn_flow_tracking_span(flow, kept, next, &suffix));
    if (suffix.any)
    {
        return LITRYN_OK; /* No suppressed cluster is tracked today. */
    }
    TRY(add(gain, b->fast->spacing.floor, &gain));
    if (b->fast->spacing.desired)
    {
        litryn_layout_unit desired;
        TRY(litryn_flow_desired_change(flow, kept, next, next - 1, next, &desired));
        TRY(add(gain, desired, &gain));
    }
    /* At its edges, the line to m has no cluster at another level than the longer one does (L1, UAX
     * #9). One whose letter spacing would differ by that is not read from the index
     * (line_tracking), and so retires nothing (retirement_head). */
    const space_point *end = kept ? space_at(b, kept - 1) : NULL;
    if (!end || gain == INT64_MIN ||
        (q->fitting && (end->invalid > at_last->reset || !space_at(b, next) ||
                        !retirement_edges(b, at_last, kept, next))))
    {
        return LITRYN_OK;
    }
    *out = (retirement_point){.usable = true,
                              .embedded = end->based != kept,
                              .kept = kept,
                              .gain = gain,
                              .shortfall = gain < 0 ? -gain : 0};
    return LITRYN_OK;
}

/* What a line that was composed for clusters the index does not certify tells of a longer one. Such
 * a cluster is a tab, or holds a space beside another character and is as wide on every line. A tab
 * goes from where the text before it ends to a stop. So on every line from one start it advances
 * the same, but for one that is open (litryn_line_compose_run.tab_open). On a line from another
 * start it advances otherwise, and at least nothing. */
typedef struct line_tabs
{
    bool certain; /* A longer line has each space it keeps, at no other capacity, */
    bool heads;   /* and its tabs as they are here: it can retire its start. */
    bool never;   /* No line from its start to here or further on retires that start. */
    litryn_layout_unit advance; /* Of all its tabs. */
} line_tabs;

static litryn_result tabs_read(const builder *b, const line_uncertified *u, const line_end *to,
                               const evaluated *e, line_tabs *out)
{
    *out = (line_tabs){0};
    if (!u->clusters)
    {
        return LITRYN_OK;
    }
    bool open = false;
    const litryn_line_compose_line *line = &e->lines[0];
    for (size_t i = line->first_run; i < line->first_run + line->run_count; ++i)
    {
        const litryn_line_compose_run *r = litryn_line_compose_run_at(&e->composed.view, i).record;
        if (r->tab)
        {
            open |= r->tab_open;
            TRY(add(out->advance, r->tab_advance, &out->advance));
        }
    }
    out->certain = !u->kept;
    /* At its end its letter spacing may find pairs at the paragraph's level, which shrink by less
     * there than at their own in a longer line. */
    out->heads = out->certain && !open && space_at(b, to->kept - 1)->invalid <= to->reset;
    out->never = !out->certain;
    return LITRYN_OK;
}

/* Whether m retires a line that ends there, from `start`, as the index measured it, or as it was
 * composed for its tabs, whose advances every longer line has: one keeping a cluster, and
 * with protrusion a second, for a line of one cluster may hang less at its start than a longer one;
 * and one with which a longer line short by the whole measure of the line from m, the next, could
 * not fit. */
static bool retirement_head(const builder *b, const retirement_point *m, size_t start,
                            const evaluated *edge, const line_tabs *tabs)
{
    return m->usable && (edge->fast || tabs->heads) && edge->count == 1 &&
           m->shortfall <= b->following_measure - RETIREMENT_MARGIN &&
           m->kept >
               litryn_flow_cluster_lower(b->fast->flow, start) + (b->request->fitting != NULL);
}

/* Compressed width of an ordinary original range: its advance less the shrink of
 * every space in it, as an interior piece of a longer line. */
static litryn_result compressed_range(const builder *b, size_t from, size_t to,
                                      litryn_layout_unit *out, bool *valid)
{
    litryn_flow_engine *flow = b->fast->flow;
    *out = 0;
    *valid = litryn_flow_cluster_boundary(flow, from) && litryn_flow_cluster_boundary(flow, to);
    const size_t first = *valid ? litryn_flow_cluster_lower(flow, from) : 0;
    const size_t last = *valid ? litryn_flow_cluster_lower(flow, to) : 0;
    if (first >= last)
    {
        return LITRYN_OK;
    }
    const space_point *at_first = space_at(b, first);
    const space_point *at_last = space_at(b, last - 1);
    if (!at_first || !at_last || at_last->bad_after != at_first->bad_before ||
        at_last->unsuppressed_after != at_first->unsuppressed_before)
    {
        *valid = false;
        return LITRYN_OK;
    }
    TRY(litryn_flow_measure_range(flow, from, to, out));
    *out -= at_last->shrink_after - at_first->shrink_before;
    return LITRYN_OK;
}

/* The letter spacing of the pair that a LEFT patch keeping a cluster forms with the text before it,
 * `first` its first cluster in the text: *held false where the pair or one of the patch's own is
 * not certified. */
static litryn_result patch_joined(builder *b, size_t paragraph, size_t first,
                                  const tracking_side *side, bool *held,
                                  litryn_tracking_capacity *out)
{
    const litryn_tracking_intrinsic_cluster *joined = NULL;
    TRY(side->tracked && first ? original_at(b, first - 1, &joined) : LITRYN_OK);
    *held = joined != NULL;
    if (!*held)
    {
        return LITRYN_OK;
    }
    litryn_tracking_intrinsic_certificate cert;
    TRY(neighbour_pair(b, paragraph, joined, side_end(side, false),
                       &b->report.interactive.tracking_intrinsic_cross_calls, &cert));
    *held = cert.certified && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    *out = cert.capacity;
    return LITRYN_OK;
}

/* The most glyph scaling and letter spacing can take from the longer line beyond what they take
 * from the shorter one: all of the patch's (its fragments' glyph scaling, its pairs' letter spacing
 * and the pair joining it to the original text before it), and where an original piece
 * [from, to) is added, the piece's glyph scaling at its runs' largest certified limit with the
 * rounding of joining it, and the letter spacing of the pairs from the shorter line's last kept
 * cluster before it to the piece's end. *valid false when some capacity is not certified there. */
static litryn_result retirement_capacities(builder *b, size_t paragraph,
                                           const litryn_compose_prepared_boundary *patch,
                                           size_t left_start, size_t from, size_t to, bool *valid,
                                           litryn_layout_unit *out)
{
    *out = 0;
    *valid = false;
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_flow_engine *flow = b->fast->flow;
    const size_t piece_first = litryn_flow_cluster_lower(flow, from);
    const size_t piece_end = litryn_flow_cluster_lower(flow, to);
    if (q->expansion_policy)
    {
        line_scaling patched;
        TRY(whole_patch_scaling(b, patch, &patched));
        if (patched.refused)
        {
            return LITRYN_OK;
        }
        bool certified;
        litryn_u32 ppm;
        TRY(widest_shrink(b, piece_first, piece_end, &certified, &ppm));
        if (!certified)
        {
            return LITRYN_OK;
        }
        litryn_layout_unit width = 0;
        litryn_layout_unit grown = 0;
        litryn_layout_unit scaled = 0;
        if (piece_first < piece_end)
        {
            TRY(litryn_flow_measure_range(flow, from, to, &width));
        }
        if (width > 0)
        {
            TRY(litryn_expansion_capacity(
                width, (litryn_font_expansion_limit){.adjustable = true, .shrink_ppm = ppm}, &grown,
                &scaled));
        }
        TRY(add(*out, patched.shrink, out));
        TRY(add(*out, scaled + EXPANSION_JOIN_MARGIN, out));
    }
    if (q->tracking_policy)
    {
        litryn_compose_cluster_view v = {0};
        litryn_compose_prepared_clusters(patch, &v);
        const size_t first = litryn_flow_cluster_lower(flow, left_start);
        const tracking_side *side = indexed_side(b, &v);
        if (!side || !side->tracked || !first)
        {
            return LITRYN_OK;
        }
        litryn_layout_unit amount;
        TRY(tracking_total_narrow(side->shrink, &amount));
        TRY(add(*out, amount, out));
        if (side->count)
        {
            bool held;
            litryn_tracking_capacity joined;
            TRY(patch_joined(b, paragraph, first, side, &held, &joined));
            if (!held)
            {
                return LITRYN_OK;
            }
            TRY(add(*out, joined.shrink, out));
        }
        if (piece_first < piece_end)
        {
            const tracking_point *before = piece_first ? pair_at(b, piece_first - 1) : NULL;
            const tracking_point *after = pair_at(b, piece_end - 1);
            if (!before || !after || before->uncertified != after->uncertified)
            {
                return LITRYN_OK;
            }
            tracking_total pairs;
            TRY(tracking_total_difference(after->shrink, before->shrink, &pairs));
            TRY(tracking_total_narrow(pairs, &amount));
            TRY(add(*out, amount, out));
        }
    }
    *valid = true;
    return LITRYN_OK;
}

/* Desired spacing (LANGUAGE §6) the longer line has beyond the shorter one, exactly: the
 * original text's to the patch's start instead of to the kept end before cluster next, the
 * patch's own and the pair joining the two; added to *gained. */
static litryn_result retirement_desired(builder *b, const litryn_compose_prepared_boundary *patch,
                                        size_t left_start, size_t tail, size_t next, bool *valid,
                                        litryn_layout_unit *gained)
{
    litryn_flow_engine *flow = b->fast->flow;
    litryn_compose_cluster_view v = {0};
    litryn_compose_prepared_clusters(patch, &v);
    const tracking_side *side = indexed_side(b, &v);
    const size_t end = litryn_flow_cluster_lower(flow, left_start);
    *valid = side && side->desired_valid && end && next;
    if (!*valid)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit change;
    TRY(litryn_flow_desired_change(flow, litryn_flow_cluster_lower(flow, tail), end, next - 1,
                                   end - 1, &change));
    TRY(add(*gained, change, gained));
    TRY(add(*gained, side->desired, gained));
    litryn_desired_class last;
    TRY(litryn_flow_desired_class(flow, end - 1, &last));
    TRY(litryn_desired_pair(&last, &side->desired_first, &change));
    return add(*gained, change, gained);
}

/* Whether the retired line can have no more beyond the split (retirement_applies) than the line
 * from the midpoint, `measure` wide, makes up: what that line hangs (`hang`, negative where not
 * known) and the shortfall of the midpoint. */
static bool retirement_covers(litryn_layout_unit measure, litryn_layout_unit hang,
                              litryn_layout_unit shortfall)
{
    const litryn_layout_unit most = measure - RETIREMENT_MARGIN;
    return hang >= 0 && shortfall <= most && hang <= most - shortfall;
}

/* A midpoint's own edge discharges every exchange through it at this destination:
 * it is legal, its line fits within the exchange inequality, and the longer line
 * holds strictly more compressed material, what it may fall `shortfall` short by at the midpoint
 * counted. A certified refusal refuses the longer line too. A line starting inside a certified LEFT
 * patch is composed exactly, yet every retired start lies before that patch and reuses it; the
 * longer line then replaces the midpoint's tail by the patch, which must be strictly wider. */
static litryn_result retirement_discharged(builder *b, const candidate *c, size_t start,
                                           size_t retired_start, litryn_layout_unit shortfall,
                                           const evaluated *edge, const line_tabs *tabs, bool *out,
                                           litryn_layout_unit *estimate)
{
    const litryn_justification_line *f = &edge->facts[0];
    const litryn_layout_unit compressed = f->effective_natural_advance - f->total_shrink;
    *out = false;
    const litryn_paragraph_optimizer_request *q = b->request;
    if (edge->fast || tabs->certain)
    {
        /* Glyph scaling's and letter spacing's capacities shrink the line further; a refusal by
         * a patch's glyph scaling need not refuse the longer line, which has another prefix.
         * Protrusion may let the longer line hang its end where this one hangs its edges. */
        *estimate = compressed - edge->expansion[0].shrink - edge->tracking[0].shrink;
        if (!edge->usable)
        {
            *out = !q->expansion_policy;
            return LITRYN_OK;
        }
        /* The longer line may lose all that its tabs advance here. */
        *estimate -= edge->hang + tabs->advance;
        *out = retirement_covers(b->search_measure, edge->hang, shortfall + tabs->advance) &&
               *estimate - shortfall >= RETIREMENT_MARGIN;
        return LITRYN_OK;
    }
    /* The patch's gain is read in full below: it owes nothing to the midpoint's. */
    if (!edge->usable || !c->prepared || compressed > b->search_measure ||
        !retirement_covers(b->search_measure, edge->hang, 0))
    {
        return LITRYN_OK;
    }
    litryn_compose_prepared_facts p;
    litryn_compose_prepared_get(c->prepared, &p);
    litryn_layout_unit stretch = 0;
    litryn_layout_unit shrink = 0;
    if (!p.certified || p.unavailable || p.empty || p.left_start <= retired_start ||
        (p.spacing && !prepared_spacing(b, c->prepared, &stretch, &shrink)))
    {
        return LITRYN_OK;
    }
    const size_t index = litryn_flow_cluster_lower(b->fast->flow, start);
    const space_point *before = index ? space_at(b, index - 1) : NULL;
    if (!before)
    {
        return LITRYN_OK;
    }
    /* The shorter line ends at the midpoint less the spaces it suppresses there, as a line's
     * measurement suppresses them: only after an ordinary or discarded space. After any other
     * break (a hard hyphen's) it keeps its last cluster, which the longer line has too. */
    const size_t tail = before->ordinary || before->discarded ? before->suffix : start;
    litryn_layout_unit gained = p.left_advance - p.left_suppression - shrink;
    litryn_layout_unit piece = 0;
    bool valid = false;
    TRY(compressed_range(b, p.left_start < tail ? p.left_start : tail,
                         p.left_start < tail ? tail : p.left_start, &piece, &valid));
    /* Fixed letter spacing (LANGUAGE §6): the patch ends the longer line, so its last tracked
     * cluster takes none; a piece taken away counts the most its spacing can add there, one added
     * the least, and the cluster that ended the shorter line takes its own again, at least the
     * least amount any takes, so the gain is never overstated. */
    litryn_fixed_tracking_span span;
    TRY(litryn_flow_tracking_span(
        b->fast->flow,
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? p.left_start : tail),
        litryn_flow_cluster_lower(b->fast->flow, p.left_start < tail ? tail : p.left_start),
        &span));
    TRY(add(gained, p.left_tracking.sum - p.left_tracking.last, &gained));
    TRY(add(gained, b->fast->spacing.floor, &gained));
    const litryn_layout_unit most = span.last < 0 ? span.sum - span.last : span.sum;
    const litryn_layout_unit least = span.last > 0 ? span.sum - span.last : span.sum;
    TRY(add(piece, p.left_start < tail ? most : least, &piece));
    gained += p.left_start < tail ? -piece : piece;
    if (valid && (q->expansion_policy || q->tracking_policy))
    {
        /* A piece taken away takes its capacities with it, which only lowers the shorter line. */
        litryn_layout_unit taken = 0;
        TRY(retirement_capacities(b, c->line.paragraph, c->prepared, p.left_start, tail,
                                  p.left_start < tail ? tail : p.left_start, &valid, &taken));
        gained -= taken;
    }
    if (valid && b->fast->spacing.desired)
    {
        TRY(retirement_desired(b, c->prepared, p.left_start, tail, index, &valid, &gained));
    }
    *estimate = gained - edge->hang;
    *out = valid && *estimate >= RETIREMENT_MARGIN;
    return LITRYN_OK;
}

/* A base end: a shape-safe soft base break or the paragraph's end, whose line ends with an original
 * cluster and holds no patch, so the dead-start bound covers it (dead_start). */
static bool dead_end(const candidate *c)
{
    if (c->authored || c->line.source != LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        return false;
    }
    if (c->line.end == LITRYN_LINEFLOW_PARAGRAPH_END)
    {
        return true;
    }
    return !c->mandatory && c->line.end == LITRYN_LINEFLOW_SOFT_WRAP && !c->unsafe;
}

/* An end the pass admits no line to: an automatic hyphenation break in a pass without hyphenation
 * (litryn_optimizer_break). */
static bool dead_closed(const builder *b, const candidate *c)
{
    return b->hyphen_free && !c->mandatory &&
           c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
}

/* The group retired against a midpoint that no line reached. A longer line to a base end has the
 * same start, its head already overflowing by at least retiring_overflow. Its extension can cost
 * at most fall in compressed width (cluster_fall), its tabs counted as nothing. Each run and the
 * join with the head cost at most two rounding units and one scaling margin (width retirement).
 * What it hangs more is at an edge past the midpoint, at most that cluster's natural advance: at
 * its end alone, or at both where the head's own end is embedded. A last line taking no shrink
 * is no shorter. Letter spacing asks its policy about pairs of the text: a head that keeps
 * nothing past the rest of a word before it would pair that with the longer line's text. Where
 * older groups retired against this one's start, a longer line of theirs holds their own head,
 * which overflows, and then this one's, whose tabs may advance by nothing there: without them it
 * is still wider than all such a line may lose besides, at the join, its first cluster and its
 * edges. */
static bool dead_start(const builder *b, const active_group *g, const retirement_point *m,
                       litryn_layout_unit *bound)
{
    const litryn_optimizer_fast_index *f = b->fast;
    const line_start *head = &g->line;
    if (!f->bounded || f->widest > SIDE_MOST / 2 ||
        (f->pairs && head->prefix && !head->original && m->kept <= head->first))
    {
        return false;
    }
    const litryn_layout_unit over =
        g->retiring_overflow > INT64_MAX ? INT64_MAX : (litryn_layout_unit)g->retiring_overflow;
    const litryn_layout_unit hang = !b->request->fitting ? 0
                                    : m->embedded        ? 2 * f->widest
                                                         : f->widest;
    if (over <= f->fall || over - f->fall <= hang)
    {
        return false;
    }
    *bound = over - f->fall - hang;
    return *bound >= RETIREMENT_MARGIN &&
           (!g->midpoint || (g->retiring_text - 3 * f->widest) / 2 >= f->fall);
}

/* At most four roundings, of half a unit each, part a line's width from the difference of its
 * sides' places: the line measures its slice of a run once, and each side its own part of that run
 * and the width of the whole ones (PARAGRAPH_OPTIMIZATION "Short lines"). */
#define SHORT_ROUNDING ((litryn_layout_unit)2)

/* The least that letter spacing and desired spacing add to a line by a LEFT patch that keeps a
 * cluster: its own, that of the pair it forms with the text before it, and the fixed letter spacing
 * of that text's last cluster, which the line goes on after. *held false where some is not told. */
static litryn_result patch_letters(builder *b, const litryn_compose_prepared_facts *p,
                                   const tracking_side *side, bool *held, litryn_layout_unit *out)
{
    const litryn_optimizer_fast_index *f = b->fast;
    const size_t first = litryn_flow_cluster_lower(f->flow, p->left_start);
    litryn_layout_unit amounts[] = {
        p->left_tracking.sum, -p->left_tracking.last, f->spacing.floor, 0, 0, 0, 0};
    *held = !(b->request->tracking_policy || f->spacing.desired) || (side && first > f->first);
    if (*held && b->request->tracking_policy)
    {
        litryn_tracking_capacity joined = {0};
        TRY(patch_joined(b, p->candidate.paragraph, first, side, held, &joined));
        *held = *held && !side->shrink.high && side->shrink.low <= (litryn_u64)SIDE_MOST;
        amounts[3] = -joined.shrink;
        amounts[4] = *held ? -(litryn_layout_unit)side->shrink.low : 0;
    }
    if (*held && f->spacing.desired)
    {
        litryn_desired_class last;
        TRY(litryn_flow_desired_class(f->flow, first - 1, &last));
        TRY(litryn_desired_pair(&last, &side->desired_first, &amounts[5]));
        amounts[6] = side->desired;
        *held = side->desired_valid;
    }
    *out = 0;
    for (size_t i = 0; i < sizeof(amounts) / sizeof(*amounts); ++i)
    {
        *held = *held && side_adds_up(amounts[i]);
        *out += *held ? amounts[i] : 0;
    }
    return LITRYN_OK;
}

/* A parked head already overflows by at least the margin even after the whole loss allowed for
 * original text (dead_start), what one more cluster hangs at its end among it. A LEFT patch after
 * that head takes the edge from the text before it; where it adds, with its letter spacing, no less
 * than its spaces and glyph scaling can take and the rounding of one more join, or keeps nothing,
 * it cannot rescue the line. *hang is what its own end may hang, which the paragraph's widest
 * cluster must cover, or negative where the end's patch does not prove this. */
litryn_result litryn_optimizer_patch_hang(builder *b, const candidate *c, litryn_layout_unit *hang)
{
    *hang = !c->prepared && dead_end(c) ? 0 : -1;
    if (!c->prepared || c->mandatory)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_compose_prepared_facts p;
    litryn_compose_prepared_get(c->prepared, &p);
    if (!p.certified || !p.bounded_floor_valid || p.empty || p.unavailable ||
        p.candidate.logical_start != b->candidates->start)
    {
        return LITRYN_OK;
    }
    bool one = true; /* It is one for every line from the paragraph's start on (end_patch). */
    const litryn_compose_prepared_use use = {.has_left_splice_floor = true,
                                             .left_splice_floor = p.candidate.logical_start};
    TRY(p.reconstruction
            ? litryn_compose_prepared_can_reuse(b->evaluator, c->prepared, &p.candidate, use, &one)
            : LITRYN_OK);
    litryn_compose_cluster_view view = {0};
    litryn_compose_prepared_clusters(c->prepared, &view);
    const tracking_side *side = indexed_side(b, &view);
    const unsigned char base =
        litryn_typesetting_start_at(&b->text, p.candidate.paragraph).base_level;
    if (!one || (p.spacing && (!side || !side->spacing_valid)) ||
        (q->fitting && (!side || (side->count && (!side->edged || side->level != base)))))
    {
        return LITRYN_OK;
    }
    line_scaling scaled = {0};
    TRY(q->expansion_policy ? whole_patch_scaling(b, c->prepared, &scaled) : LITRYN_OK);
    const bool nothing = side && !side->count;
    const litryn_layout_unit spaces = p.spacing ? side->space_shrink : 0;
    const litryn_layout_unit most = !q->fitting || nothing ? 0
                                    : base & 1             ? side->first.natural_advance
                                                           : side->last.natural_advance;
    bool held = true;
    litryn_layout_unit letters = 0;
    TRY(nothing ? LITRYN_OK : patch_letters(b, &p, side, &held, &letters));
    if (scaled.refused || !held || !side_adds_up(scaled.shrink) || !side_adds_up(spaces) ||
        !side_adds_up(most) || !side_adds_up(p.left_advance) || !side_adds_up(p.left_suppression))
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit join =
        nothing ? 0 : SHORT_ROUNDING + (q->expansion_policy ? EXPANSION_JOIN_MARGIN : 0);
    const litryn_layout_unit adds =
        p.left_advance - p.left_suppression - spaces - scaled.shrink + letters;
    *hang = adds >= join ? most : -1;
    return LITRYN_OK;
}

/* Where the patch of candidate c begins, if a line from a parked start before it overflows there as
 * the start's bound says (litryn_optimizer_patch_hang): SIZE_MAX for a base end, which has none,
 * and 0 where that is not proved. */
static litryn_result dead_from(builder *b, candidate *c, size_t *from)
{
    *from = dead_end(c) ? SIZE_MAX : 0;
    litryn_compose_prepared_boundary *patch = NULL;
    TRY(*from ? LITRYN_OK : boundary_at(b, c, &patch));
    if (patch)
    {
        litryn_compose_prepared_facts p;
        litryn_compose_prepared_get(patch, &p);
        litryn_layout_unit hang;
        TRY(litryn_optimizer_patch_hang(b, c, &hang));
        *from = hang >= 0 && hang <= b->fast->widest ? p.left_start : 0;
    }
    return LITRYN_OK;
}

/* The lines of one search that its pass refuses as too short, told from where their two ends stand
 * (PARAGRAPH_OPTIMIZATION "Short lines"). */
typedef struct short_lines
{
    unsigned widening; /* How many times a line's stretch counts in its width. */
    /* By a line's place among the paragraph's, the least width it is admitted at, none positive
     * where the pass admits every width or the sides' places do not tell the widths; and the most
     * one as short loses to glyph scaling's shrink. */
    litryn_layout_unit least[LITRYN_OPTIMIZER_LINE_PLACES], taken[LITRYN_OPTIMIZER_LINE_PLACES];
    bool scaled; /* Glyph scaling counts: a patch's own is not told. */
    /* The most a line hangs at its two edges, where a midpoint's line may be told from its ends
     * too (short_discharged). */
    bool midpoints;
    litryn_layout_unit hang;
} short_lines;

/* The places lack letter spacing, fixed or desired, and where a glyph advances backward a longer
 * line may be narrower. A justified line's stretch is its spaces' and, at most, the widest
 * certified glyph scaling of its measure; a tracking policy's, or one not certified, is not told
 * from its ends. */
static litryn_result short_lines_of(builder *b, short_lines *out)
{
    const litryn_optimizer_fast_index *f = b->fast;
    const litryn_paragraph_optimizer_request *q = b->request;
    *out = (short_lines){0};
    if (b->options.complete_traversal || f->spacing.tracked != SIZE_MAX || f->spacing.desired ||
        f->spacing.negative)
    {
        return LITRYN_OK;
    }
    const bool certified = !q->expansion_policy || f->scaling_certified;
    for (int place = 0; place < LITRYN_OPTIMIZER_LINE_PLACES; ++place)
    {
        const litryn_layout_unit measure =
            litryn_optimizer_place_measure(b, (litryn_optimizer_line_place)place);
        const litryn_layout_unit least = litryn_optimizer_shortest(b, measure, &out->widening);
        litryn_layout_unit stretched = 0;
        if (measure > SIDE_MOST)
        {
            continue;
        }
        if (q->expansion_policy && certified)
        {
            TRY(litryn_expansion_capacity(measure, f->widest_scaling, &stretched,
                                          &out->taken[place]));
        }
        if (!out->widening ||
            (certified && !q->tracking_policy && stretched <= SIDE_MOST / (litryn_layout_unit)2))
        {
            out->least[place] = least - out->widening * stretched;
        }
    }
    out->scaled = out->widening && q->expansion_policy;
    out->midpoints = certified && !q->tracking_policy && f->widest <= SIDE_MOST / 2;
    out->hang = q->fitting && out->midpoints ? 2 * f->widest : 0;
    return LITRYN_OK;
}

/* Whether the line from midpoint group `g` to an end, in `place` and too short for the pass,
 * discharges the group as retirement_discharged asks of a line the index measures, *estimate the
 * least it can hold: a line whose two edges are the index's own hangs no more there than their
 * widest advances. */
static bool short_discharged(const builder *b, const short_lines *l, const active_group *g,
                             const line_end *to, litryn_optimizer_line_place place,
                             litryn_layout_unit *estimate)
{
    const line_start *from = &g->line;
    *estimate = to->place.at - from->place.at - (to->shrink - from->shrink) - SHORT_ROUNDING -
                l->taken[place] - l->hang;
    return l->midpoints && !from->prefix && to->negative <= from->first &&
           !(to->patch && (b->request->fitting || b->request->expansion_policy)) &&
           retirement_covers(litryn_optimizer_place_measure(b, place), l->hang, g->shortfall) &&
           *estimate - g->shortfall >= RETIREMENT_MARGIN;
}

/* Whether the pass refuses the line from group `g`, its side read, after `lines` others to an end
 * as too short, and it leaves no exchange open (*estimate the least it can hold, where the group is
 * a midpoint). */
static bool too_short(const builder *b, const short_lines *l, const active_group *g, size_t lines,
                      const line_end *to, bool midpoint, litryn_layout_unit *estimate)
{
    const line_start *from = &g->line;
    const litryn_optimizer_line_place place = litryn_optimizer_line_place_of(b, lines);
    const litryn_layout_unit least = l->least[place];
    return least > 0 && from->place.known && to->read && to->place.known &&
           from->place.composed == to->place.composed &&
           to->place.at - from->place.at + l->widening * (to->stretch - from->stretch) <
               least - SHORT_ROUNDING &&
           from->floor < to->suffix && sides_meet(b, from, to) &&
           !(l->scaled && (to->patch || (from->prefix && !from->original))) &&
           (!midpoint || short_discharged(b, l, g, to, place, estimate));
}

/* A line as the uniform search measures it (litryn_optimizer_line_fn): by the index, composed where
 * the index does not hold it. */
static litryn_result uniform_between(builder *b, candidate *c, size_t from, const state *previous,
                                     line_start *head, line_end *tail, evaluated *e,
                                     line_tabs *tabs)
{
    line_uncertified u = {0};
    *tabs = (line_tabs){0};
    const size_t lines = previous->lines;
    b->search_measure = litryn_optimizer_line_measure(b, lines);
    b->following_measure = litryn_optimizer_line_measure(b, lines + 1);
    if (!litryn_optimizer_first_given(b, lines))
    {
        TRY(line_between(b, c, from, previous->prefix, lines, head, tail, e, &u));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || e->fast)
        {
            return LITRYN_OK;
        }
    }
    TRY(litryn_optimizer_evaluate(b, c, from, previous->prefix, lines, e));
    TRY(tabs_read(b, &u, tail, e, tabs));
    if (b->request->fitting)
    {
        /* What a cluster at the drop cap's side hangs elsewhere, its fitting does not tell. */
        const litryn_justification_line *f = &e->facts[0];
        const bool beside =
            litryn_optimizer_line_place_of(b, lines) == LITRYN_OPTIMIZER_LINE_BESIDE_CAP;
        e->hang = f->optically_fitted
                      ? f->optical_left + f->optical_right + (beside ? b->fast->widest : 0)
                      : -1;
    }
    return litryn_optimizer_own_rest(b, c, e);
}

/* The same of a line whose sides no other line of the search is asked with. */
static litryn_result uniform_line(builder *b, candidate *c, size_t from, const state *previous,
                                  evaluated *e)
{
    line_start head = {0};
    line_end tail = {0};
    line_tabs tabs;
    return uniform_between(b, c, from, previous, &head, &tail, e, &tabs);
}

/* PARAGRAPH_OPTIMIZATION "Resumed search". The predecessor of a state the search loaded from a kept
 * frontier that the frontier does not hold. */
#define OUTSIDE (SIZE_MAX - 1)

/* Whether state s has the line it ends (the root ends none). A loaded state has it only where the
 * kept selection does, whether or not the frontier holds its predecessor: a selection reaching one
 * without takes it from the way there (way_lines). */
static bool line_held(const state *s)
{
    return s->record_count != 0;
}

/* State `s` as the lines from group `g` read it: past a mandatory break as
 * litryn_optimizer_line_from has it, in *afresh. */
static const state *line_from(const builder *b, const active_group *g, const state *s,
                              state *afresh)
{
    if (!g->opens)
    {
        return s;
    }
    *afresh = litryn_optimizer_line_from(b, s);
    return afresh;
}

/* Whether the lines from group g hold the same before byte `end`, and text past it may be shaped
 * anew on each alike: the rest of a word that they begin with is one for all, ends before `end` and
 * may be shaped apart from what follows (sides_meet). */
static bool rest_ends_before(const builder *b, const active_group *g, size_t end)
{
    const line_start *head = &g->line;
    for (size_t i = g->first; i < g->first + g->count; ++i)
    {
        state afresh;
        const state *s = line_from(b, g, &((const state *)b->states.data)[i], &afresh);
        if (!litryn_compose_prefix_equal(s->prefix, head->prefix))
        {
            return false;
        }
    }
    return !head->prefix || (head->safe && head->floor < end);
}

/* What a kept state holds of the word its line breaks, which the kept search did not keep, nothing
 * where it held nothing: its break's own, or else (LITRYN_KEPT_PREPARED not set) what that line
 * leaves, composed again from the candidate it starts at, with what `prior`, its predecessor's
 * (loaded before it, or NULL), holds. */
static litryn_result kept_prefix(builder *b, const litryn_optimizer_kept_state *kept,
                                 const litryn_compose_prefix *prior, state *s)
{
    candidate *c = litryn_optimizer_candidate_at(b, s->candidate);
    evaluated edge = {0};
    const size_t set = kept->flags & LITRYN_KEPT_TWO_LINES ? 2 : 1;
    if (!(kept->flags & LITRYN_KEPT_PREFIX))
    {
        return LITRYN_OK;
    }
    if (kept->lines < set)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (kept->flags & LITRYN_KEPT_PREPARED)
    {
        litryn_compose_prepared_boundary *boundary;
        TRY(boundary_at(b, c, &boundary));
        TRY(boundary ? litryn_compose_prepared_prefix(boundary, &edge.composed.prefix) : LITRYN_OK);
    }
    else
    {
        const size_t from =
            kept->from == SIZE_MAX
                ? b->candidates->start
                : litryn_optimizer_candidate_at(b, kept->from)->line.consumed_boundary;
        TRY(litryn_optimizer_evaluate(b, c, from, prior, kept->lines - set, &edge));
    }
    s->prefix = edge.composed.prefix;
    return s->prefix || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A kept selection's state as this search has it: its step moved by `z`, and its lines, a plan's
 * as the step's line count tells them (`of`), moved too. */
static litryn_result kept_state_of(const builder *b, const litryn_optimizer_plan_lines *of,
                                   const litryn_optimizer_kept_step *step,
                                   const litryn_optimizer_resume_shift *z, size_t predecessor,
                                   state *out)
{
    const size_t at = step->candidate + z->candidates;
    const size_t count = step->record_count;
    const size_t end = of->line + step->lines;
    size_t held;
    const litryn_optimizer_plan_line *ls = litryn_optimizer_reuse_plan_lines(b, of->plan, &held);
    if (at >= b->candidates->count || count > LITRYN_OPTIMIZER_EDGE_LINES || end > held ||
        count > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    state s = {.predecessor = predecessor,
               .candidate = at,
               .automatic = step->automatic + z->automatic,
               .discretionaries = step->discretionaries + z->discretionaries,
               .lines = step->lines + z->lines,
               .fitness = (litryn_paragraph_fitness)step->fitness,
               .discretionary = step->flags & LITRYN_KEPT_DISCRETIONARY,
               .hyphens = step->hyphens,
               .retired = step->flags & LITRYN_KEPT_RETIRED,
               .tolerance = (litryn_paragraph_tolerance)step->tolerance,
               .record_count = count,
               .fast_records = step->flags & LITRYN_KEPT_FAST,
               .prepare_selected = step->flags & LITRYN_KEPT_PREPARED};
    for (size_t k = 0; k < count && k < LITRYN_OPTIMIZER_EDGE_LINES; ++k)
    {
        litryn_paragraph_optimizer_line l = ls[end - count + k].value;
        litryn_paragraph_expansion_line e = ls[end - count + k].expansion;
        litryn_paragraph_tracking_line t = ls[end - count + k].tracking;
        /* Its places, moved. */
        l.selected.paragraph = b->candidates->paragraph;
        l.selected.logical_start += of->start;
        l.selected.visible_end += of->start;
        l.selected.consumed_boundary += of->start;
        l.cumulative_overflow += of->totals.overflow + z->overflow;
        litryn_optimizer_add_score(&l.cumulative_demerits, &l.cumulative_demerit_parts,
                                   of->totals.score, of->totals.parts);
        litryn_optimizer_add_score(&l.cumulative_demerits, &l.cumulative_demerit_parts, z->score,
                                   z->parts);
        l.flow = (litryn_paragraph_flow_line){0};
        l.origin = (litryn_line_origin){0};
        e.line = t.line = 0;
        s.records[k] = l;
        s.expansion_records[k] = e;
        s.tracking_records[k] = t;
        s.score = l.cumulative_demerits;
        s.parts = l.cumulative_demerit_parts;
        s.overflow = l.cumulative_overflow;
    }
    *out = s;
    return LITRYN_OK;
}

/* Whether one of `count` states from `first` may still set the segment entered at `entry`. */
static bool any_stands(const builder *b, const state *entry, size_t first, size_t count)
{
    const state *states = b->states.data;
    bool stands = count && !b->hyphen_free;
    for (size_t i = first; !stands && i < first + count; ++i)
    {
        stands = litryn_optimizer_stands(b, entry, states[i].score, states[i].overflow);
    }
    return stands;
}

/* The head's selection up to the step before place `index` of its checkpoint `entry`: one state,
 * that step's, taken (litryn_optimizer_state.taken) for all of them, *at where it is; zero, the
 * root, where there is no step before. */
static litryn_result take_prefix(builder *b, const litryn_optimizer_resumption *x, size_t entry,
                                 size_t index, size_t *at)
{
    const litryn_optimizer_resume_shift none = {0};
    litryn_optimizer_kept_step step;
    *at = 0;
    if (!litryn_optimizer_resume_step_before(x->head, &entry, &index, &step))
    {
        return LITRYN_OK;
    }
    state s;
    TRY(kept_state_of(b, &x->head_lines, &step, &none, 0, &s));
    s.taken = true;
    *at = b->states.length;
    ++b->report.interactive.resumed_states;
    return litryn_vector_append(&b->states, &s, 1);
}

/* Loads the head's checkpoint x->head_entry: the root, one state for the head's selection before it
 * (take_prefix) and its frontier, whose states take their prefixes again; the frontier's state the
 * selection crosses the checkpoint from is the selection's, with its line, and so is each before it
 * whose prefix that one's reads; the others have none (line_held), and follow their predecessor
 * where the frontier holds it (OUTSIDE where not). */
static litryn_result load_head(builder *b, litryn_optimizer_resumption *x, const state *root,
                               size_t *reached, size_t *retired_start, bool *retired_any)
{
    const litryn_optimizer_resume *r = x->head;
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(r, x->head_entry, &f);
    const size_t start = b->candidates->start;
    TRY(litryn_vector_append(&b->states, root, 1));
    /* A frontier state's place among the states: the root's, or the loaded ones' in order. */
    const bool rooted =
        f.group_count && litryn_optimizer_kept_group_at(&f, 0).candidate == SIZE_MAX;
    /* The selection's steps among the frontier's states: the one it crosses the checkpoint from,
     * and back from it each one's predecessor that is there too (where its prefix began). */
    const litryn_optimizer_resume_shift none = {0};
    const litryn_optimizer_kept_step unselected = {.candidate = SIZE_MAX};
    litryn_vector_clear(&x->path);
    for (size_t i = 0; i < f.state_count; ++i)
    {
        TRY(litryn_vector_append(&x->path, &unselected, 1));
    }
    litryn_optimizer_kept_step *steps = x->path.data;
    size_t entry = x->head_entry;
    size_t index = 0;
    for (size_t p = f.crossing; p >= rooted && p < f.state_count;)
    {
        const litryn_optimizer_kept_state ks = litryn_optimizer_kept_state_at(&f, p);
        if (!litryn_optimizer_resume_step_before(r, &entry, &index, &steps[p]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        p = ks.flags & LITRYN_KEPT_FROM_PREFIX && ks.prior < p ? ks.prior : SIZE_MAX;
    }
    /* Those before them, which one state stands for. */
    size_t previous;
    TRY(take_prefix(b, x, entry, index, &previous));
    x->loaded = b->states.length;
    x->crossed = f.crossing >= f.state_count ? SIZE_MAX
                 : rooted && f.crossing == 0 ? 0
                                             : x->loaded + f.crossing - rooted;
    litryn_vector_clear(&x->frontier);
    size_t k = 0;
    for (size_t g = 0; g < f.group_count; ++g)
    {
        const litryn_optimizer_kept_group kg = litryn_optimizer_kept_group_at(&f, g);
        if (kg.candidate == SIZE_MAX)
        {
            /* The paragraph's start: the root. */
            if (kg.count != 1 || g != 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const active_group group = {
                .byte = start, .count = 1, .best_lines = root->lines, .stands = true};
            TRY(litryn_vector_append(&b->fast->active, &group, 1));
            ++k;
            continue;
        }
        if (kg.candidate >= f.candidate)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        candidate *c = litryn_optimizer_candidate_at(b, kg.candidate);
        c->first_state = b->states.length;
        c->state_count = kg.count;
        for (size_t i = 0; i < kg.count; ++i, ++k)
        {
            const litryn_optimizer_kept_state ks = litryn_optimizer_kept_state_at(&f, k);
            TRY(litryn_vector_append(&x->frontier, &ks, 1));
            state s;
            const bool follows = ks.flags & LITRYN_KEPT_FROM_PREFIX && ks.prior < k;
            const bool selected = steps[k].candidate != SIZE_MAX;
            const size_t from = follows    ? x->loaded + ks.prior - rooted
                                : selected ? previous
                                           : OUTSIDE;
            if (selected)
            {
                TRY(kept_state_of(b, &x->head_lines, &steps[k], &none, from, &s));
            }
            else
            {
                s = (state){.predecessor = from,
                            .candidate = kg.candidate,
                            .score = ks.score,
                            .parts = ks.parts,
                            .overflow = ks.overflow,
                            .automatic = ks.automatic,
                            .discretionaries = ks.discretionaries,
                            .lines = ks.lines,
                            .fitness = (litryn_paragraph_fitness)ks.fitness,
                            .discretionary = ks.flags & LITRYN_KEPT_DISCRETIONARY,
                            .hyphens = ks.hyphens,
                            .retired = ks.flags & LITRYN_KEPT_RETIRED};
            }
            if (s.candidate != kg.candidate || s.lines != ks.lines || s.score != ks.score)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (ks.flags & LITRYN_KEPT_PREFIX)
            {
                const state *prior = NULL;
                if (ks.flags & LITRYN_KEPT_FROM_PREFIX)
                {
                    if (ks.prior >= k || (rooted && !ks.prior))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    prior = &((const state *)b->states.data)[x->loaded + ks.prior - rooted];
                }
                TRY(kept_prefix(b, &ks, prior ? prior->prefix : NULL, &s));
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    litryn_compose_prefix_destroy(s.prefix);
                    return LITRYN_OK;
                }
            }
            const litryn_result status = litryn_vector_append(&b->states, &s, 1);
            if (status != LITRYN_OK)
            {
                litryn_compose_prefix_destroy(s.prefix);
                return status;
            }
        }
        litryn_optimizer_line_window_mark(b, c);
        active_group group = {.byte = c->line.consumed_boundary,
                              .first = c->first_state,
                              .count = c->state_count,
                              .midpoint = kg.midpoint,
                              .best_lines = c->best_lines,
                              .opens = c->mandatory,
                              .stands = any_stands(b, root, c->first_state, c->state_count)};
        if (kg.midpoint)
        {
            retirement_point point;
            TRY(retirement_point_at(b, c, &point));
            group.shortfall = point.shortfall;
        }
        group = frontier(b, group);
        TRY(litryn_vector_append(&b->fast->active, &group, 1));
    }
    x->loaded_count = b->states.length - x->loaded;
    *reached = f.reached;
    *retired_any = f.retired_start != LITRYN_KEPT_BEFORE;
    *retired_start = *retired_any ? f.retired_start + start : 0;
    b->report.interactive.resumed_states += x->loaded_count;
    return LITRYN_OK;
}

/* State n's place among the states of the open starts before group `below` (UINT32_MAX: not
 * there). */
static litryn_u32 prior_of(const builder *b, size_t n, size_t below)
{
    const active_group *groups = b->fast->active.data;
    size_t at = 0;
    for (size_t g = 0; g < below; ++g)
    {
        if (n >= groups[g].first && n - groups[g].first < groups[g].count)
        {
            return at + (n - groups[g].first) < UINT32_MAX
                       ? (litryn_u32)(at + (n - groups[g].first))
                       : UINT32_MAX;
        }
        at += groups[g].count;
    }
    return UINT32_MAX;
}

/* Whether the prefix a line ended with is composed only from its predecessor's: the patch the line
 * began with reaches the patch it ends with, or parts a cluster of the text (a ligature broken by a
 * hyphen), where no line begins without it. Else the line's end is composed alike without it. */
static bool reads_prior(const builder *b, const litryn_compose_prefix *prior,
                        const litryn_compose_prefix *prefix)
{
    if (!prior)
    {
        return false;
    }
    litryn_compose_prefix_facts in;
    litryn_compose_prefix_facts out;
    litryn_compose_prefix_get_facts(prior, &in);
    litryn_compose_prefix_get_facts(prefix, &out);
    return in.logical_end > out.logical_start ||
           !litryn_flow_cluster_boundary(b->fast->flow, in.logical_start);
}

/* Keeps the frontier before candidate ci (litryn_optimizer_resume_mark): each open start and its
 * states, those loaded as the head keeps them. */
static litryn_result mark_frontier(builder *b, litryn_optimizer_resumption *x, size_t ci,
                                   size_t reached, size_t retired_start)
{
    const active_group *groups = b->fast->active.data;
    const size_t group_count = b->fast->active.length;
    const litryn_optimizer_kept_state *loaded = x->frontier.data;
    size_t count = 0;
    for (size_t g = 0; g < group_count; ++g)
    {
        const state *states = b->states.data;
        const active_group *group = &groups[g];
        const litryn_optimizer_kept_group kg = {.candidate = states[group->first].candidate,
                                                .count = group->count,
                                                .midpoint = group->midpoint};
        TRY(litryn_vector_append(&x->groups, &kg, 1));
        for (size_t i = group->first; i < group->first + group->count; ++i, ++count)
        {
            TRY(litryn_vector_append(&x->live, &i, 1));
            const state *s = &states[i];
            if (i >= x->loaded && i < x->loaded + x->loaded_count)
            {
                litryn_optimizer_kept_state k = loaded[i - x->loaded];
                k.prior =
                    k.flags & LITRYN_KEPT_FROM_PREFIX ? prior_of(b, s->predecessor, g) : UINT32_MAX;
                TRY(litryn_vector_append(&x->states, &k, 1));
                continue;
            }
            const state *p = s->predecessor < b->states.length ? &states[s->predecessor] : NULL;
            unsigned char flags =
                (unsigned char)((s->discretionary ? LITRYN_KEPT_DISCRETIONARY : 0) |
                                (s->retired ? LITRYN_KEPT_RETIRED : 0));
            size_t from = SIZE_MAX;
            litryn_compose_prefix_facts made = {0};
            if (s->prefix)
            {
                litryn_compose_prefix_get_facts(s->prefix, &made);
                flags |= LITRYN_KEPT_PREFIX;
            }
            if (made.origin == LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY)
            {
                flags |= LITRYN_KEPT_PREPARED;
            }
            else if (s->prefix)
            {
                if (!p)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                flags |=
                    (unsigned char)((reads_prior(b, p->prefix, s->prefix) ? LITRYN_KEPT_FROM_PREFIX
                                                                          : 0) |
                                    (s->lines - p->lines == 2 ? LITRYN_KEPT_TWO_LINES : 0));
                from = p->candidate;
            }
            const litryn_optimizer_kept_state k = {.score = s->score,
                                                   .overflow = s->overflow,
                                                   .automatic = s->automatic,
                                                   .discretionaries = s->discretionaries,
                                                   .lines = s->lines,
                                                   .from = from,
                                                   .parts = s->parts,
                                                   .hyphens = s->hyphens,
                                                   .prior = flags & LITRYN_KEPT_FROM_PREFIX
                                                                ? prior_of(b, s->predecessor, g)
                                                                : UINT32_MAX,
                                                   .fitness = (unsigned char)s->fitness,
                                                   .flags = flags};
            TRY(litryn_vector_append(&x->states, &k, 1));
        }
    }
    return litryn_optimizer_resume_mark(x, ci, reached, retired_start, group_count, count);
}

/* The tail's selection from its checkpoint x->joined on, moved by x->joined_offset, its first state
 * following state `previous`, the one that selection crosses the checkpoint from; its last, at the
 * part's last candidate, is the search's only end, taken (litryn_optimizer_state.taken) for all of
 * them.
 * Where the tail's search reached no end, neither does this one. */
static litryn_result take_suffix(builder *b, litryn_optimizer_resumption *x, size_t previous)
{
    const litryn_optimizer_resume *t = x->tail;
    const size_t last = litryn_optimizer_candidates_last(b);
    candidate *c = litryn_optimizer_candidate_at(b, last);
    if (!litryn_optimizer_resume_selected(t))
    {
        /* The tail's search reached no end, and from a frontier this one's but for one offset
         * neither does this one. */
        c->first_state = b->states.length;
        c->state_count = 0;
        return LITRYN_OK;
    }
    litryn_optimizer_kept_step step;
    state s;
    size_t entry = litryn_optimizer_resume_checkpoints(t);
    size_t index = 0;
    if (!litryn_optimizer_resume_step_before(t, &entry, &index, &step) || entry < x->joined ||
        step.candidate + x->joined_offset.candidates != last)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(kept_state_of(b, &x->tail_lines, &step, &x->joined_offset, previous, &s));
    if (s.lines <= ((const state *)b->states.data)[previous].lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s.taken = true;
    TRY(litryn_vector_append(&b->states, &s, 1));
    c->first_state = b->states.length - 1;
    c->state_count = 1;
    ++b->report.interactive.resumed_states;
    return LITRYN_OK;
}

/* The states of the kept selection that taken state s stands for before it, in order, appended to
 * `into`. */
static litryn_result taken_states(builder *b, const state *s, litryn_vector *into)
{
    const litryn_optimizer_resumption *x = &b->fast->resumption;
    const bool before = litryn_optimizer_taken_before(x, s);
    if (!before && (!x->tail || x->joined == SIZE_MAX))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_optimizer_resume_shift none = {0};
    const litryn_optimizer_resume_shift *z = before ? &none : &x->joined_offset;
    size_t entry = before ? 0 : x->joined;
    size_t index = 0;
    litryn_optimizer_kept_step step;
    while (litryn_optimizer_resume_next_step(before ? x->head : x->tail, &entry, &index, &step) &&
           step.candidate + z->candidates < s->candidate)
    {
        state k;
        TRY(kept_state_of(b, before ? &x->head_lines : &x->tail_lines, &step, z, SIZE_MAX, &k));
        TRY(litryn_vector_append(into, &k, 1));
    }
    return LITRYN_OK;
}

/* The line of a kept path from state j to candidate ci (PARAGRAPH_OPTIMIZATION "Least
 * completions", "Ways"), composed and admitted as the search admits it; the kept search admitted it
 * from the same state's slot over the same text, so its refusal is an error. */
static litryn_result path_line(builder *b, size_t j, size_t ci)
{
    candidate *c = litryn_optimizer_candidate_at(b, ci);
    const state from = litryn_optimizer_line_from(b, &((const state *)b->states.data)[j]);
    const state *previous = &from;
    const size_t byte =
        previous->candidate == SIZE_MAX
            ? b->candidates->start
            : litryn_optimizer_candidate_at(b, previous->candidate)->line.consumed_boundary;
    ++b->report.work.edges;
    b->report.line_start = byte;
    b->report.boundary = c->line.consumed_boundary;
    litryn_optimizer_bar bar;
    TRY(litryn_optimizer_break(b, ci, byte, previous, uniform_line, &bar));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    if (bar.barred)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    evaluated edge = {0};
    litryn_result status = uniform_line(b, c, byte, previous, &edge);
    if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return status;
    }
    if (edge.fast && !edge.prepared && !edge.compact_prefix)
    {
        ++b->report.interactive.safe_edges;
    }
    else if (!edge.fast)
    {
        ++b->report.interactive.exact_edges;
    }
    state next = litryn_optimizer_state_after(previous, j, ci, &edge);
    status = edge.usable ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t k = 0; k < edge.count && k < LITRYN_OPTIMIZER_EDGE_LINES && status == LITRYN_OK;
         ++k)
    {
        status = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                             &edge.expansion[k], &edge.tracking[k], &next, k);
    }
    if (status == LITRYN_OK && !litryn_optimizer_tolerated(b, &next))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_optimizer_admit(b, c, &next);
    }
    litryn_compose_prefix_destroy(edge.composed.prefix);
    return status;
}

/* The lines of a kept path from state *at through its candidates (x->chain), composed one edge
 * each; *at then the state it ends in. */
static litryn_result path_lines(builder *b, const litryn_optimizer_resumption *x, size_t *at)
{
    const size_t *chain = x->chain.data;
    for (size_t k = 0; k < x->chain.length; ++k)
    {
        const size_t ci = chain[k];
        const size_t from = ((const state *)b->states.data)[*at].candidate;
        if (ci >= b->candidates->count || (from != SIZE_MAX && ci <= from))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        candidate *c = litryn_optimizer_candidate_at(b, ci);
        c->first_state = b->states.length;
        c->state_count = 0;
        TRY(path_line(b, *at, ci));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (c->state_count != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *at = c->first_state;
    }
    return LITRYN_OK;
}

/* Converged at the tail's checkpoint x->converged: from its state x->completion on, where that is
 * not the one the tail's selection crosses it from, the lines of that state's kept completion
 * (PARAGRAPH_OPTIMIZATION "Least completions"), composed to the part's last candidate or to the
 * checkpoint where it meets that selection; from there on that selection. */
static litryn_result take_tail(builder *b, litryn_optimizer_resumption *x)
{
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(x->tail, x->converged, &f);
    const litryn_optimizer_kept_mark *m =
        &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
    const size_t place = x->completion != SIZE_MAX ? x->completion : f.crossing;
    size_t at = place < m->state_count ? ((const size_t *)x->live.data)[m->state_at + place] : 0;
    if (x->completion != SIZE_MAX)
    {
        TRY(litryn_optimizer_resume_completion(x));
        TRY(path_lines(b, x, &at));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        const state *end = &((const state *)b->states.data)[at];
        if (x->joined == SIZE_MAX)
        {
            return end->candidate == litryn_optimizer_candidates_last(b)
                       ? LITRYN_OK
                       : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_optimizer_resume_join(x, end));
    }
    return take_suffix(b, x, at);
}

/* The selection crosses the checkpoint the search resumed at from state n, which the head's
 * selection does not (PARAGRAPH_OPTIMIZATION "Ways"): the lines of the way there composed from the
 * state where that selection leaves it, the last of them n's, whose totals the frontier kept. */
static litryn_result way_lines(builder *b, litryn_optimizer_resumption *x, size_t n)
{
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(x->head, x->head_entry, &f);
    TRY(litryn_optimizer_resume_way(x, n ? n - x->loaded + f.state_count - x->loaded_count : 0));
    litryn_optimizer_resume_checkpoint(x->head, x->left, &f);
    /* The head's selection before that checkpoint. */
    size_t at;
    TRY(take_prefix(b, x, x->left, 0, &at));
    if (at)
    {
        const litryn_optimizer_kept_state ks = litryn_optimizer_kept_state_at(&f, f.crossing);
        TRY(kept_prefix(b, &ks, NULL, &((state *)b->states.data)[at]));
    }
    ++b->report.interactive.resume_ways;
    b->report.interactive.resume_way_lines += x->chain.length;
    TRY(path_lines(b, x, &at));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    state *states = b->states.data;
    state *loaded = &states[n];
    const state *own = &states[at];
    if (loaded->candidate != own->candidate || loaded->lines != own->lines ||
        loaded->score != own->score || loaded->parts != own->parts ||
        loaded->overflow != own->overflow)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_prefix *const prefix = loaded->prefix; /* Held for it. */
    *loaded = *own;
    loaded->prefix = prefix;
    x->crossed = n;
    return LITRYN_OK;
}

/* The selection to its least end at candidate `last`, traced back into b->reverse. Where it crosses
 * the checkpoint it resumed at from another state than the head's selection does, *other that state
 * and nothing traced; else *other SIZE_MAX. */
static litryn_result trace(builder *b, const litryn_optimizer_resumption *x, size_t *other)
{
    *other = SIZE_MAX;
    litryn_vector_clear(&b->reverse);
    const candidate *terminal =
        litryn_optimizer_candidate_at(b, litryn_optimizer_candidates_last(b));
    if (!terminal->state_count)
    {
        return LITRYN_OK;
    }
    const state *states = b->states.data;
    size_t best = terminal->first_state;
    for (size_t i = best + 1; i < terminal->first_state + terminal->state_count; ++i)
    {
        if (litryn_optimizer_better(b, &states[i], &states[best]))
        {
            best = i;
        }
    }
    bool crossed = x->head_entry == SIZE_MAX;
    for (size_t i = best;; i = states[i].predecessor)
    {
        const bool crosses = !crossed && (i == 0 || states[i].candidate < x->candidate);
        if (crosses && i != x->crossed)
        {
            litryn_vector_clear(&b->reverse);
            *other = i;
            return LITRYN_OK;
        }
        crossed = crossed || crosses;
        if (i == 0)
        {
            return LITRYN_OK;
        }
        if (!line_held(&states[i]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&b->reverse, &i, 1));
    }
}

/* The tail's chunk at this checkpoint reads only settled bytes. Can its width bound and
 * the parked heads close every edge in it? The last head ends at 'through'. No line may begin with
 * a rest of a word that reaches past its head (rest_ends_before). Each midpoint must cover both
 * possible hangs (retirement_discharged). */
static litryn_result parked_interval(builder *b, litryn_optimizer_resumption *x, size_t tail,
                                     size_t ci, size_t through, size_t *end)
{
    *end = ci;
    const litryn_optimizer_fast_index *index = b->fast;
    if (!index->bounded || b->request->scoring.hyphenate_zone > 0 || !side_adds_up(index->widest))
    {
        return LITRYN_OK;
    }
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(x->tail, tail, &f);
    const size_t back = f.back + x->shift.bytes + b->candidates->start;
    if (f.patch_hang < 0 || f.patch_hang > index->widest || f.back == SIZE_MAX || back < through)
    {
        return LITRYN_OK;
    }
    const litryn_layout_unit hangs = b->request->fitting ? index->widest + f.patch_hang : 0;
    const active_group *groups = index->active.data;
    state least = {.hyphens = UINT32_MAX};
    for (size_t i = 0; i < index->active.length; ++i)
    {
        const active_group *g = &groups[i];
        if (!g->parked || !g->line.held || g->parked_end > back)
        {
            return LITRYN_OK;
        }
        for (size_t j = g->first; j < g->first + g->count; ++j)
        {
            state afresh;
            const state *s = line_from(b, g, &((const state *)b->states.data)[j], &afresh);
            if (g->midpoint &&
                !retirement_covers(litryn_optimizer_line_measure(b, s->lines), hangs, g->shortfall))
            {
                return LITRYN_OK;
            }
            least = s->hyphens < least.hyphens ? *s : least;
        }
    }
    /* Keep exactly the byte interval a search from scratch would read: some line must still ask for
     * every end that was prepared. With no zone, one that may end at the first may at each, but for
     * automatic hyphens, which are barred together: with one barred from a column's end no search
     * is kept. */
    const size_t stop = f.end + x->shift.candidates;
    litryn_optimizer_bar bar = {.barred = least.hyphens == UINT32_MAX};
    if (!bar.barred)
    {
        TRY(litryn_optimizer_break(b, ci, groups->byte, &least, uniform_line, &bar));
        bar.barred |= litryn_optimizer_hyphens_barred(b, &least) &&
                      litryn_optimizer_candidates_hyphened(b, ci, stop - 1);
    }
    if (bar.barred)
    {
        return LITRYN_OK;
    }
    ((litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1].covered = tail + 1;
    *end = stop;
    return LITRYN_OK;
}

/* The state a segment is entered in. */
static state root_of(const state *summary)
{
    return (state){.predecessor = SIZE_MAX,
                   .candidate = SIZE_MAX,
                   .score = summary->score,
                   .parts = summary->parts,
                   .overflow = summary->overflow,
                   .automatic = summary->automatic,
                   .discretionaries = summary->discretionaries,
                   .lines = summary->lines,
                   .fitness = LITRYN_PARAGRAPH_DECENT};
}

/* A search of a segment begins: at its start with `root` open, or where the head's search is
 * resumed (load_head); candidate *from is the first it looks at. */
static litryn_result search_begin(builder *b, const state *root, litryn_optimizer_resumption *x,
                                  size_t *from, size_t *reached, size_t *retired_start,
                                  bool *retired_any)
{
    litryn_optimizer_clear_states(b);
    litryn_optimizer_candidates_forget(b);
    litryn_vector_clear(&b->fast->active);
    if (x->keep)
    {
        litryn_optimizer_resume_begin(x);
        x->searched = b->candidates->count;
        x->dead = false;
    }
    ++b->report.work.states;
    *from = 0;
    *reached = root->lines;
    if (x->keep && x->head && x->head_entry != SIZE_MAX)
    {
        *from = x->candidate;
        return load_head(b, x, root, reached, retired_start, retired_any);
    }
    TRY(litryn_vector_append(&b->states, root, 1));
    const active_group group = {
        .byte = b->candidates->start, .count = 1, .best_lines = *reached, .stands = true};
    return litryn_vector_append(&b->fast->active, &group, 1);
}

/* An end of a line whose start's side the others read too (litryn_optimizer_end_fn). */
static litryn_result uniform_end(builder *b, candidate *c, size_t from, const state *previous,
                                 void *head, evaluated *e)
{
    line_end tail;
    line_tabs tabs;
    tail.read = false;
    return uniform_between(b, c, from, previous, head, &tail, e, &tabs);
}

/* A segment composed line by line (PARAGRAPH_OPTIMIZATION "Line by line"): the one open start is
 * the last line's end. Kept and resumed as the search below is. */
static litryn_result line_search(builder *b, const state *summary,
                                 litryn_paragraph_optimizer_paragraph *paragraph,
                                 litryn_optimizer_resumption *x)
{
    size_t from;
    size_t reached;
    size_t none;
    bool any;
    const state root = root_of(summary);
    TRY(search_begin(b, &root, x, &from, &reached, &none, &any));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    active_group *open = b->fast->active.data;
    while (from < b->candidates->count)
    {
        size_t tail;
        if (x->keep && litryn_optimizer_resume_due(x, from, reached, false, &tail))
        {
            TRY(mark_frontier(b, x, from, reached, SIZE_MAX));
            if (tail != SIZE_MAX && litryn_optimizer_resume_converges(b, x, from, tail))
            {
                ++b->report.interactive.resume_offset_converged;
                return take_tail(b, x);
            }
        }
        litryn_optimizer_looked looked;
        TRY(litryn_optimizer_next_line(b, from, litryn_optimizer_candidates_mandatory(b, from),
                                       open->byte, uniform_line, uniform_end, &open->line,
                                       &looked));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || !looked.found)
        {
            return LITRYN_OK;
        }
        litryn_optimizer_resume_looked(x, &looked);
        const size_t made = b->states.length - 1;
        from = ((const state *)b->states.data)[made].candidate;
        candidate *c = litryn_optimizer_candidate_at(b, from++);
        litryn_optimizer_line_window_mark(b, c);
        reached = c->best_lines;
        *open = (active_group){.byte = c->line.consumed_boundary,
                               .first = made,
                               .count = 1,
                               .best_lines = reached,
                               .opens = c->mandatory,
                               .stands = true};
    }
    if (b->states.length > paragraph->peak_active_states)
    {
        paragraph->peak_active_states = b->states.length;
    }
    return LITRYN_OK;
}

/* Separate active-group traversal; source groups are retained in creation order.
 * An overfull edge to a retirement midpoint retires that predecessor group for every
 * later destination. Each still-active midpoint's own edge discharges the exchange
 * at that destination; an edge that cannot do so restarts the segment with complete
 * traversal. A restart keeps all prepared boundaries. No line crosses a mandatory break, which
 * only a paragraph with first lines of its own has before the segment's end: every group before
 * it closes there.
 * A complete segment's score permits strict nonnegative-score pruning
 * only at its endpoint. */
static litryn_result search_segment(builder *b, const state *summary,
                                    litryn_paragraph_optimizer_paragraph *paragraph,
                                    litryn_optimizer_bound kind, litryn_optimizer_resumption *x,
                                    litryn_optimizer_bound *restart)
{
    const bool retire = kind >= LITRYN_OPTIMIZER_GAINING;
    /* Without retirement a start is open while the window of lines holds it (PARAGRAPH_
     * OPTIMIZATION "Window of lines"): its best state within that many lines of the latest
     * reached break's. */
    size_t from;
    size_t reached;
    size_t retired = 0;
    size_t retired_start = 0;
    bool retired_any = false; /* Whether a group retired: then retired_start is the last's byte. */
    const state root = root_of(summary);
    const size_t last = litryn_optimizer_candidates_last(b);
    TRY(search_begin(b, &root, x, &from, &reached, &retired_start, &retired_any));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    bool bounded = false;
    litryn_u64 bound = 0;
    litryn_u32 bound_parts = 0;
    litryn_u64 overflow_bound = 0;

    litryn_optimizer_oracle_retired oracle_retired[64];
    size_t oracle_count = 0;
    short_lines shorts;
    TRY(short_lines_of(b, &shorts));
    evaluated edge = {0}; /* The line looked at; each sets all that is read of it. */
    line_tabs tabs = {0};
    size_t checked = last; /* The last end a parked group composes (dead_end), once known. */
    bool checked_known = false;
    size_t parked_at = SIZE_MAX;
    for (size_t ci = from; ci <= last; ++ci)
    {
        size_t tail = SIZE_MAX;
        if (x->keep && litryn_optimizer_resume_due(x, ci, reached, parked_at != SIZE_MAX, &tail))
        {
            /* A checkpoint (PARAGRAPH_OPTIMIZATION "Resumed search"): where this frontier is the
             * tail's but for one offset, the rest of the search is the tail's. */
            TRY(mark_frontier(b, x, ci, reached,
                              retired_any ? retired_start - b->candidates->start : SIZE_MAX));
            if (tail != SIZE_MAX && parked_at != SIZE_MAX && !b->hyphen_free && x->key_local)
            {
                size_t stop;
                TRY(parked_interval(b, x, tail, ci, parked_at, &stop));
                if (stop > ci)
                {
                    ci = stop - 1;
                    if (ci == last)
                    {
                        ++b->report.interactive.dead_passes;
                        return LITRYN_OK;
                    }
                    continue;
                }
            }
            if (tail != SIZE_MAX && litryn_optimizer_resume_converges(b, x, ci, tail))
            {
                ++*(x->completion != SIZE_MAX ? &b->report.interactive.resume_completion_converged
                    : x->ahead_converged      ? &b->report.interactive.resume_ahead_converged
                                              : &b->report.interactive.resume_offset_converged);
                /* The tail's search restarted past here, and so does this one. */
                if (!litryn_optimizer_resume_selected(x->tail) &&
                    litryn_optimizer_resume_restarted(x->tail))
                {
                    *restart = litryn_optimizer_resume_restarted(x->tail);
                    return LITRYN_OK;
                }
                return take_tail(b, x);
            }
        }
        candidate *c = litryn_optimizer_candidate_at(b, ci);
        c->first_state = b->states.length;
        c->state_count = 0;
        const size_t logged_from = x->edges.length;
        active_group *groups = b->fast->active.data;
        const size_t active = b->fast->active.length;
        bool midpoint = false;
        retirement_point point = {0}; /* This candidate's, once a line to it overflowed. */
        bool point_read = false;
        const size_t retired_before = retired;
        const size_t retired_start_before = retired_start;
        const bool retired_any_before = retired_any;
        const size_t oracle_before = oracle_count;
        b->report.interactive.width_skipped_edges += retired;
        size_t dead = 0; /* dead_from, once a parked group is looked at. */
        bool dead_read = false;
        /* Whether no line runs on past here: at a mandatory break, and a first line at its end
         * where that is given, which no other line comes before. */
        const bool ends = c->mandatory || c->line.consumed_boundary == b->first_end;
        line_end ending; /* Of the lines that end here, once one is looked at. */
        ending.read = false;
        /* Parked groups after the others (dead_start): where no other line reaches an end that
         * dead_from tells, their lines there overflow, and at a base end would retire them into the
         * groups restored below, so they compose none; where one does, they retire as any group. */
        size_t visits = active;
        for (size_t at = 0; at < visits; ++at)
        {
            const size_t gi = at < active ? at : at - active;
            if (groups[gi].parked != (at >= active))
            {
                visits = 2 * active;
                continue;
            }
            active_group *group = &groups[gi];
            if (group->parked && dead_closed(b, c))
            {
                continue; /* Every line here is refused. */
            }
            if (group->parked && !c->state_count && !dead_read)
            {
                TRY(dead_from(b, c, &dead));
                dead_read = true;
            }
            if (group->parked && !c->state_count && group->parked_end <= dead)
            {
                TRY(litryn_optimizer_oracle_dead(b, ci, group->byte, group->first, group->count,
                                                 group->parked_bound));
                b->report.interactive.dead_skipped_edges += group->folded ? 1 : group->count;
                continue;
            }
            /* Nothing longer is left to retire of a line that must end here. */
            bool overfull = retire && !ends;
            litryn_u64 group_overflow = UINT64_MAX;    /* The least its overfull lines have, */
            litryn_layout_unit group_text = INT64_MAX; /* and hold beside their tabs. */
            edge.composed.prefix = NULL;
            const litryn_compose_prefix *cached = NULL;
            size_t cached_lines = 0;
            bool have = false;
            /* The terminal endpoint retains its original bound-pruning order,
             * including which losing paths are inspected for arithmetic errors. */
            const bool folded = group->folded && ci != last;
            /* Its members share the future of the one expanded (frontier_folds). */
            for (size_t m = group->first; folded && x->logging && m < group->first + group->count;
                 ++m)
            {
                TRY(litryn_optimizer_resume_alias(x, m, group->best));
            }
            /* A midpoint's lines each prove the exchanges through it. */
            const bool exchange = retire && group->midpoint;
            bool refused = false;         /* The line is too short, */
            litryn_layout_unit least = 0; /* and holds at least this. */
            for (size_t entry = 0; entry < (folded ? 1 : group->count); ++entry)
            {
                const size_t j = folded ? group->best : group->first + entry;
                /* Read in place: only admission below appends a state (and may move them). */
                state afresh;
                const state *previous =
                    line_from(b, group, &((const state *)b->states.data)[j], &afresh);
                ++b->report.work.edges;
                b->report.line_start = group->byte;
                b->report.boundary = c->line.consumed_boundary;
                litryn_optimizer_bar bar;
                const litryn_result asked =
                    litryn_optimizer_break(b, ci, group->byte, previous, uniform_line, &bar);
                if (asked != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    return asked;
                }
                if (bar.barred)
                {
                    /* A midpoint group's edge a hyphenate zone bars needs no discharge: the
                     * hyphen's word then starts past the midpoint m, and the line from m to the
                     * word's start leaves the zone or less empty. The retired group's line there
                     * holds that line and an overfull one, less a shortfall of at most the measure,
                     * so it leaves no more empty: the hyphen is barred from the retired group too
                     * (PARAGRAPH_OPTIMIZATION). */
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                if (!have || !litryn_compose_prefix_equal(cached, previous->prefix) ||
                    litryn_optimizer_counts_apart(b, cached_lines, previous->lines))
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    edge.composed.prefix = NULL;
                    have = true;
                    cached = previous->prefix;
                    cached_lines = previous->lines;
                    litryn_result status = LITRYN_OK;
                    refused = false;
                    if (!ends)
                    {
                        status =
                            sides_read(b, c, group->byte, previous->prefix, &group->line, &ending);
                        if (status != LITRYN_OK ||
                            b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                        {
                            return status;
                        }
                        refused = too_short(b, &shorts, group, previous->lines, &ending, exchange,
                                            &least);
                    }
                    if (!refused)
                    {
                        status = uniform_between(b, c, group->byte, previous, &group->line, &ending,
                                                 &edge, &tabs);
                    }
                    if (status != LITRYN_OK ||
                        b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        return status;
                    }
                    if (b->options.retirement_oracle && !refused && edge.fast && edge.usable &&
                        edge.count == 1)
                    {
                        status = litryn_optimizer_oracle_facts(b, ci, group->byte, previous->prefix,
                                                               previous->lines, &edge);
                        if (status != LITRYN_OK)
                        {
                            litryn_compose_prefix_destroy(edge.composed.prefix);
                            return status;
                        }
                    }
                }
                if (refused)
                {
                    ++b->report.work.refused_edges;
                    ++b->report.interactive.short_skipped_edges;
                    overfull = false;
                    TRY(litryn_optimizer_oracle_short(b, ci, group->byte, j, 1));
                    TRY(exchange
                            ? litryn_optimizer_oracle_discharges(b, oracle_retired, oracle_count,
                                                                 group->byte, ci, true, least, 0)
                            : LITRYN_OK);
                    continue;
                }
                if (edge.fast && !edge.prepared && !edge.compact_prefix)
                {
                    ++b->report.interactive.safe_edges;
                }
                else if (!edge.fast)
                {
                    ++b->report.interactive.exact_edges;
                }
                bool discharged = !exchange;
                if (!discharged)
                {
                    litryn_layout_unit estimate = 0;
                    litryn_result status =
                        retirement_discharged(b, c, group->byte, retired_start, group->shortfall,
                                              &edge, &tabs, &discharged, &estimate);
                    if (status == LITRYN_OK && discharged)
                    {
                        status = litryn_optimizer_oracle_discharges(
                            b, oracle_retired, oracle_count, group->byte, ci,
                            edge.fast || tabs.certain, estimate, tabs.advance);
                    }
                    if (status != LITRYN_OK ||
                        b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return status;
                    }
                }
                if (!discharged)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    ++b->report.interactive.width_restarts;
                    /* Without the breaks a line may fall short at, the exchange may hold; where
                     * this one gains, it fails there too. */
                    *restart =
                        group->shortfall ? LITRYN_OPTIMIZER_GAINING : LITRYN_OPTIMIZER_WINDOWED;
                    x->searched = ci + 1;
                    return LITRYN_OK;
                }
                if (!edge.usable)
                {
                    ++b->report.work.refused_edges;
                    overfull = false;
                    continue;
                }
                /* The bound prunes scoring only after required policy inspection.
                 * Even a losing edge can return a fatal operational error. The bound is the best
                 * total this search reached at its end: as better() it compares only states
                 * descending from one frontier, never an absolute total from outside them. */
                if (ci == last && bounded &&
                    (previous->overflow > overflow_bound ||
                     (previous->overflow == overflow_bound &&
                      (previous->score > bound ||
                       (previous->score == bound && previous->parts > bound_parts)))))
                {
                    ++b->report.interactive.bound_prunes;
                    continue;
                }
                litryn_u64 most_score = 0; /* Of the states folded into this one. */
                litryn_u64 most_overflow = 0;
                if (folded && group->guard)
                {
                    litryn_result guarded = LITRYN_OK;
                    ++b->report.work.edges;
                    state ceiling = {.score = group->score,
                                     .parts = group->parts,
                                     .overflow = group->overflow,
                                     .automatic = group->automatic,
                                     .discretionaries = group->discretionaries,
                                     .lines = group->lines};
                    for (size_t k = 0;
                         k < edge.count && k < LITRYN_OPTIMIZER_EDGE_LINES && guarded == LITRYN_OK;
                         ++k)
                    {
                        guarded = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                                              &edge.expansion[k], &edge.tracking[k],
                                                              &ceiling, k);
                    }
                    if (guarded != LITRYN_OK)
                    {
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        return guarded;
                    }
                    most_score = ceiling.score;
                    most_overflow = ceiling.overflow;
                }
                state next = litryn_optimizer_state_after(previous, j, ci, &edge);
                litryn_result status = LITRYN_OK;
                for (size_t k = 0;
                     k < edge.count && k < LITRYN_OPTIMIZER_EDGE_LINES && status == LITRYN_OK; ++k)
                {
                    status = litryn_optimizer_score_line(b, c, &edge.facts[k], &edge.lines[k],
                                                         &edge.expansion[k], &edge.tracking[k],
                                                         &next, k);
                }
                overfull = overfull && status == LITRYN_OK && next.records[0].overflow != 0;
                if (overfull && next.records[0].overflow < group_overflow)
                {
                    group_overflow = next.records[0].overflow;
                }
                if (overfull && tabs.advance)
                {
                    const litryn_layout_unit text =
                        litryn_optimizer_line_measure(b, previous->lines) - tabs.advance;
                    group_text = text < group_text ? text : group_text;
                }
                if (overfull)
                {
                    if (!point_read)
                    {
                        status = retirement_point_at(b, c, &point);
                        point.usable &= kind == LITRYN_OPTIMIZER_RETIRING || point.gain >= 0;
                        point_read = true;
                    }
                    overfull = retirement_head(b, &point, group->byte, &edge, &tabs);
                    if (status == LITRYN_OK && point.usable && tabs.never)
                    {
                        /* Its start would stay open to the end of the segment. */
                        litryn_compose_prefix_destroy(edge.composed.prefix);
                        ++b->report.interactive.width_restarts;
                        *restart = LITRYN_OPTIMIZER_WINDOWED;
                        x->searched = ci + 1;
                        return LITRYN_OK;
                    }
                }
                if (status == LITRYN_OK && !litryn_optimizer_tolerated(b, &next))
                {
                    continue;
                }
                if (status == LITRYN_OK)
                {
                    /* The totals it compares, which a later search's offset must not overflow
                     * (litryn_optimizer_resume_converges). */
                    litryn_optimizer_resume_most(x, next.score, next.overflow);
                    litryn_optimizer_resume_most(x, most_score, most_overflow);
                }
                if (status == LITRYN_OK && x->logging)
                {
                    status = litryn_optimizer_resume_log(x, j, previous, &next);
                }
                if (status == LITRYN_OK)
                {
                    status = litryn_optimizer_admit(b, c, &next);
                }
                if (status == LITRYN_OK && x->logging)
                {
                    litryn_optimizer_resume_logged(x, b->admitted);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(edge.composed.prefix);
                    return status;
                }
                /* A logging search finds every state's cost to go: no edge into the end is left
                 * uninspected (PARAGRAPH_OPTIMIZATION "Cost to go"). */
                if (ci == last && !x->logging &&
                    (!bounded || next.overflow < overflow_bound ||
                     (next.overflow == overflow_bound &&
                      (next.score < bound || (next.score == bound && next.parts < bound_parts)))))
                {
                    bounded = true;
                    bound = next.score;
                    bound_parts = next.parts;
                    overflow_bound = next.overflow;
                }
            }
            litryn_compose_prefix_destroy(edge.composed.prefix);
            if (overfull)
            {
                ++b->report.work.edges;
                ++b->report.interactive.width_retired_groups;
                ++retired;
                /* The last of them in the text: parked groups come after the others. */
                if (!retired_any || group->byte > retired_start)
                {
                    retired_start = group->byte;
                }
                retired_any = true;
                midpoint = true;
                if (oracle_count < sizeof(oracle_retired) / sizeof(oracle_retired[0]))
                {
                    oracle_retired[oracle_count].byte = group->byte;
                    oracle_retired[oracle_count].state = group->folded ? group->best : group->first;
                    oracle_retired[oracle_count].joined = point.gain;
                    oracle_retired[oracle_count++].midpoint = ci;
                }
                groups[gi].retiring = true;
                groups[gi].retiring_overflow = group_overflow;
                groups[gi].retiring_text = group_text;
            }
        }
        /* A tolerance pass refuses the overfull line that retires a group, so a midpoint no
         * other line reaches has no state, nor any edge to discharge the exchange: the groups
         * it would retire stay (PARAGRAPH_OPTIMIZATION "Tolerance passes"). */
        const bool restored = midpoint && !c->state_count;
        if (restored)
        {
            ++b->report.interactive.width_unreached_midpoints;
            b->report.interactive.width_retired_groups -= retired - retired_before;
            retired = retired_before;
            retired_start = retired_start_before;
            retired_any = retired_any_before;
            oracle_count = oracle_before;
            midpoint = false;
        }
        TRY(litryn_optimizer_resume_slots(x, (const state *)b->states.data + c->first_state,
                                          c->state_count));
        litryn_optimizer_order_states(b, c);
        litryn_optimizer_resume_ordered(x, logged_from,
                                        (const state *)b->states.data + c->first_state,
                                        c->first_state, c->state_count);
        litryn_optimizer_line_window_mark(b, c);
        reached = c->state_count ? c->best_lines : reached;
        const bool stands = any_stands(b, &root, c->first_state, c->state_count);
        if (ci == last && !stands)
        {
            c->state_count = 0; /* An end no path that may set the segment reaches is none. */
        }
        if (ends)
        {
            retired = retired_start = oracle_count = 0;
            retired_any = false;
        }
        size_t kept = 0;
        for (size_t gi = 0; gi < active && !ends; ++gi)
        {
            if (kind == LITRYN_OPTIMIZER_WINDOWED &&
                !litryn_optimizer_line_window_open(groups[gi].best_lines, reached,
                                                   LITRYN_OPTIMIZER_LINE_WINDOW))
            {
                ++b->report.interactive.line_window_closed_starts;
                continue;
            }
            /* In a pass refusing an overfull line, a group whose midpoint no line reached stays,
             * parked where every line from it to a later base end overflows (PARAGRAPH_OPTIMIZATION
             * "Dead starts"). */
            if (restored && groups[gi].retiring && !groups[gi].parked &&
                b->pass != LITRYN_OPTIMIZER_PASS_ANY)
            {
                groups[gi].parked = dead_start(b, &groups[gi], &point, &groups[gi].parked_bound);
                const size_t end = c->line.consumed_boundary;
                groups[gi].parked_end = rest_ends_before(b, &groups[gi], end) ? end : SIZE_MAX;
                b->report.interactive.dead_starts += groups[gi].parked;
            }
            if (restored || !groups[gi].retiring)
            {
                if (kept != gi)
                {
                    groups[kept] = groups[gi];
                }
                groups[kept++].retiring = false;
            }
        }
        b->fast->active.length = kept;
        bool parked = false; /* Whether a start that may set the segment is. */
        bool open = stands;
        for (size_t gi = 0; !open && gi < kept; ++gi)
        {
            parked = parked || groups[gi].stands;
            open = groups[gi].stands && !groups[gi].parked;
        }
        if (!parked || open)
        {
            parked_at = SIZE_MAX;
        }
        else if (parked_at == SIZE_MAX)
        {
            parked_at = c->line.consumed_boundary;
        }
        if (parked && !open && ci != last && !checked_known && !b->hyphen_free)
        {
            /* The last end the dead-start bound does not cover. */
            checked_known = true;
            checked = last;
            while (checked > ci && dead_end(litryn_optimizer_candidate_at(b, checked)))
            {
                const size_t plain = litryn_optimizer_candidates_plain(b, checked);
                checked = plain > ci ? plain - 1 : ci;
            }
        }
        if (!open && ci != last && (!parked || b->hyphen_free || checked <= ci))
        {
            /* No open start nor state that may set the segment, and every later end a base end no
             * parked group reaches, or one the pass admits no line to: the pass ends failed here
             * (PARAGRAPH_OPTIMIZATION "Dead starts"). The pass without hyphenation ends here
             * whatever the later ends are: the next pass admits every line it does. */
            for (size_t j = ci + 1; b->options.retirement_oracle && j <= last; ++j)
            {
                /* Only parked starts have a width bound. In the pass without hyphenation a start
                 * that cannot win on score may still have lines that fit. */
                const bool covered = dead_end(litryn_optimizer_candidate_at(b, j));
                for (size_t gi = 0; covered && gi < kept; ++gi)
                {
                    if (groups[gi].parked)
                    {
                        TRY(litryn_optimizer_oracle_dead(b, j, groups[gi].byte, groups[gi].first,
                                                         groups[gi].count,
                                                         groups[gi].parked_bound));
                    }
                }
            }
            ++b->report.interactive.dead_passes;
            x->searched = ci + 1;
            x->dead = true;
            return LITRYN_OK;
        }
        active_group group = {.byte = c->line.consumed_boundary,
                              .first = c->first_state,
                              .count = c->state_count,
                              .midpoint = midpoint,
                              .shortfall = midpoint ? point.shortfall : 0,
                              .best_lines = c->best_lines,
                              .opens = c->mandatory,
                              .stands = stands};
        if (group.count)
        {
            group = frontier(b, group);
            TRY(litryn_vector_append(&b->fast->active, &group, 1));
        }
        if (b->states.length > paragraph->peak_active_states)
        {
            paragraph->peak_active_states = b->states.length;
        }
    }
    return LITRYN_OK;
}

litryn_optimizer_range litryn_optimizer_fast_reads(const builder *b, const candidate *c, bool patch)
{
    const litryn_line_plan_line *l = &c->line;
    size_t near = l->visible_end < l->consumed_boundary ? l->visible_end : l->consumed_boundary;
    size_t far = l->visible_end > l->consumed_boundary ? l->visible_end : l->consumed_boundary;
    if (patch && c->prepared)
    {
        size_t start;
        size_t end;
        litryn_compose_prepared_reads(c->prepared, &start, &end);
        near = start < near ? start : near;
        far = end > far ? end : far;
    }
    const state *states = b->states.data;
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        if (states[i].prefix)
        {
            litryn_compose_prefix_facts f;
            litryn_compose_prefix_get_facts(states[i].prefix, &f);
            near = f.logical_start < near ? f.logical_start : near;
            far = f.logical_end > far ? f.logical_end : far;
        }
    }
    return (litryn_optimizer_range){.start = near, .end = far};
}

/* A selected state's facts: those the verify control compares, which hold no state's number. */
static bool same_selected(const state *x, const state *y)
{
    bool same = x->candidate == y->candidate && x->automatic == y->automatic &&
                x->discretionaries == y->discretionaries && x->lines == y->lines &&
                x->score == y->score && x->overflow == y->overflow && x->parts == y->parts &&
                x->fitness == y->fitness && x->discretionary == y->discretionary &&
                x->hyphens == y->hyphens && x->retired == y->retired &&
                x->tolerance == y->tolerance && x->record_count == y->record_count &&
                x->fast_records == y->fast_records &&
                (x->prepared || x->prepare_selected) == (y->prepared || y->prepare_selected);
    for (size_t k = 0; same && k < x->record_count && k < LITRYN_OPTIMIZER_EDGE_LINES; ++k)
    {
        const litryn_paragraph_optimizer_line *a = &x->records[k];
        const litryn_paragraph_optimizer_line *c = &y->records[k];
        same = a->selected.logical_start == c->selected.logical_start &&
               a->selected.visible_end == c->selected.visible_end &&
               a->selected.consumed_boundary == c->selected.consumed_boundary &&
               a->selected.end == c->selected.end && a->selected.source == c->selected.source &&
               a->selected.continuation == c->selected.continuation && a->badness == c->badness &&
               a->line_demerits == c->line_demerits &&
               a->cumulative_demerits == c->cumulative_demerits &&
               a->cumulative_demerit_parts == c->cumulative_demerit_parts &&
               a->overflow == c->overflow && a->cumulative_overflow == c->cumulative_overflow &&
               a->final_advance == c->final_advance && a->natural_advance == c->natural_advance &&
               a->stretch == c->stretch && a->shrink == c->shrink && a->residual == c->residual &&
               a->fitness == c->fitness && a->tolerance == c->tolerance &&
               a->fitting_target == c->fitting_target &&
               x->expansion_records[k].applied == y->expansion_records[k].applied &&
               x->expansion_records[k].demerits == y->expansion_records[k].demerits &&
               x->tracking_records[k].applied == y->tracking_records[k].applied &&
               x->tracking_records[k].demerits == y->tracking_records[k].demerits;
    }
    return same;
}

/* The search of the paragraph's composer. */
static litryn_result composer_search(builder *b, const state *summary,
                                     litryn_paragraph_optimizer_paragraph *paragraph,
                                     litryn_optimizer_bound kind, litryn_optimizer_resumption *x,
                                     litryn_optimizer_bound *restart)
{
    const litryn_result status = litryn_optimizer_line_oriented(b, b->candidates->paragraph)
                                     ? line_search(b, summary, paragraph, x)
                                     : search_segment(b, summary, paragraph, kind, x, restart);
    litryn_optimizer_resume_ended(x);
    return status;
}

/* One search of the part taken, resumed from the part's kept search where it can be, its selection
 * traced (b->reverse) and kept for the next, with its lines, the path's next ones (b->found).
 * With reuse_verify a resumed search is checked against the same search from the part's start,
 * keeping its checkpoints: every frontier, selected state and line equal (PARAGRAPH_OPTIMIZATION
 * "Resumed search"). */
static litryn_result resumed_search(builder *b, const state *summary,
                                    litryn_paragraph_optimizer_paragraph *paragraph,
                                    litryn_optimizer_bound kind, litryn_optimizer_bound *restart)
{
    litryn_optimizer_resumption *x = &b->fast->resumption;
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = NULL;
    /* Width retirement decides from widths alone, and without the window of lines no start
     * closes by another state's total: every decision past a checkpoint reads its states' keys,
     * but for better() between two paths into one slot (PARAGRAPH_OPTIMIZATION "Cost to go"). */
    x->key_local = kind >= LITRYN_OPTIMIZER_GAINING;
    x->converged = x->joined = SIZE_MAX;
    x->layout = NULL;
    x->layout_count = 0;
    litryn_optimizer_resume_find(b, summary, kind, x);
    TRY(composer_search(b, summary, paragraph, kind, x, restart));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    x->restarted = *restart;
    size_t other = SIZE_MAX;
    if (*restart)
    {
        /* Kept to where it restarts, with no selection. */
        litryn_vector_clear(&b->reverse);
    }
    else
    {
        TRY(trace(b, x, &other));
        if (other != SIZE_MAX)
        {
            TRY(way_lines(b, x, other));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            TRY(trace(b, x, &other));
        }
    }
    TRY(litryn_optimizer_resume_found(b, x));
    if (!x->keep || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    TRY(litryn_optimizer_resume_keep(b, x));
    if (!b->request->reuse_verify || (!x->head && !x->tail) || !x->kept)
    {
        return LITRYN_OK;
    }
    /* The search from the paragraph's start, keeping the resumed one's checkpoints. */
    litryn_vector *cold = &b->fast->cold;
    litryn_vector *layout = &b->fast->layout;
    litryn_vector_clear(cold);
    litryn_vector_clear(layout);
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const state s = ((const state *)b->states.data)[((const size_t *)b->reverse.data)[i - 1]];
        if (s.taken)
        {
            TRY(taken_states(b, &s, cold));
        }
        TRY(litryn_vector_append(cold, &s, 1));
    }
    const litryn_optimizer_resume *resumed = x->kept;
    for (size_t i = 0; i < litryn_optimizer_resume_checkpoints(resumed); ++i)
    {
        litryn_optimizer_kept_frontier f;
        litryn_optimizer_resume_checkpoint(resumed, i, &f);
        TRY(litryn_vector_append(layout, &f.candidate, 1));
    }
    x->kept = NULL;
    x->head = x->tail = NULL;
    x->head_entry = x->converged = x->joined = SIZE_MAX;
    x->settled = SIZE_MAX;
    x->layout = layout->data;
    x->layout_count = layout->length;
    const litryn_optimizer_bound restarted = *restart;
    const size_t searched = x->searched;
    *restart = LITRYN_OPTIMIZER_COMPLETE;
    litryn_result status = composer_search(b, summary, paragraph, kind, x, restart);
    bool same = status == LITRYN_OK && *restart == restarted &&
                b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (same && restarted)
    {
        litryn_vector_clear(&b->reverse);
    }
    else if (same)
    {
        status = trace(b, x, &other);
        same = status == LITRYN_OK;
    }
    if (same)
    {
        status = litryn_optimizer_resume_keep(b, x);
        const size_t ended = x->dead && x->searched < searched ? x->searched : SIZE_MAX;
        same = status == LITRYN_OK && litryn_optimizer_resume_equal(resumed, x->kept, ended) &&
               b->reverse.length == cold->length;
    }
    const size_t *path = b->reverse.data;
    for (size_t i = 0; same && i < b->reverse.length; ++i)
    {
        same = same_selected(&((const state *)cold->data)[i],
                             &((const state *)b->states.data)[path[b->reverse.length - 1 - i]]);
    }
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = (litryn_optimizer_resume *)resumed;
    x->layout = NULL;
    if (status != LITRYN_OK)
    {
        return status;
    }
    return same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What each uniform search of the paragraph set free is first made with. */
static litryn_result first_bound(builder *b, litryn_optimizer_bound *out)
{
    TRY(spacing_points(b, b->recall->keep)); /* They tell whether glyph scaling is certified. */
    /* A complete traversal searches a protruded paragraph in full, the definition width
     * retirement must equal; where retirement does not apply otherwise, the window of lines. A
     * line composed by itself has one start open. */
    *out = litryn_optimizer_line_oriented(b, b->candidates->paragraph) ? LITRYN_OPTIMIZER_COMPLETE
           : retirement_applies(b)                                     ? LITRYN_OPTIMIZER_RETIRING
           : (b->request->fitting || b->fast->spacing.backward) && !b->options.complete_traversal
               ? LITRYN_OPTIMIZER_WINDOWED
               : LITRYN_OPTIMIZER_COMPLETE;
    return LITRYN_OK;
}

static litryn_result segment(builder *b, state *summary,
                             litryn_paragraph_optimizer_paragraph *paragraph)
{
    /* A search among what its lines meet selects over their places, in the exact traversal. */
    if (!b->selecting)
    {
        return litryn_optimizer_exact_segment(b, summary, paragraph);
    }
    litryn_optimizer_bound kind;
    TRY(first_bound(b, &kind));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    litryn_optimizer_resumption *x = &b->fast->resumption;
    for (;;)
    {
        litryn_optimizer_bound restart = LITRYN_OPTIMIZER_COMPLETE;
        TRY(resumed_search(b, summary, paragraph, kind, &restart));
        if (!restart)
        {
            break;
        }
        /* Searched again where retirement's exchange did not hold: with fewer breaks to retire at,
         * then in the window of lines, which restarts nothing. The search that restarted is kept as
         * any other: the next search of the part resumes it to where it restarts. */
        litryn_optimizer_resume_add(&b->recall->searches, x);
        kind = restart;
    }
    if (b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        TRY(litryn_optimizer_finish_segment(b, summary));
    }
    /* Its search, kept with the plan the paragraph sets for the next search of the part in the
     * same pass, whether this pass sets the part or finds no feasible breaks. */
    litryn_optimizer_resume_add(&b->recall->searches, x);
    return LITRYN_OK;
}

litryn_result litryn_paragraph_optimizer_build_interactive(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_paragraph_optimizer_report *out)
{
    return litryn_optimizer_build_common(allocator, request, options, true, segment, out, NULL, 0,
                                         NULL);
}

/* The opportunities of one searched line against what its search certified of them. */
static litryn_result verify_line(builder *b, const litryn_line_compose_view *composed,
                                 litryn_justification_reader *reader, size_t line, size_t first,
                                 size_t count)
{
    for (size_t i = first; i < first + count; ++i)
    {
        const litryn_spacing_opportunity opportunity =
            litryn_justification_opportunity_at(reader, i);
        const litryn_spacing_opportunity *o = &opportunity;
        if (o->line != line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o->line_end_suppressed)
        {
            continue;
        }
        const size_t index = litryn_flow_cluster_lower(
            b->fast->flow, litryn_line_compose_cluster_at(composed, o->cluster).logical_start);
        litryn_spacing_capacity expected;
        TRY(litryn_optimizer_certified_space(b, index, &expected));
        if (expected.adjustable != o->adjustable || expected.stretch != o->stretch ||
            expected.shrink != o->shrink)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* Whether the line's values are those its search gave it in this build. */
static bool fast_selected(const litryn_paragraph_optimizer_result *r, size_t line)
{
    size_t index;
    const litryn_paragraph_optimizer_line *ls = r->lines.data;
    return !litryn_plan_ranges_held(&r->held_lines, line, &index) && ls[index].fast_selection;
}

/* The glyph scaling of the text that line keeps as it was shaped, against its runs' certificates;
 * that of a piece shaped again at a break is the ordinary policy's, never certified. */
static litryn_result verify_expansion(builder *b, const litryn_line_compose_view *composed,
                                      const litryn_font_expansion_view *v, size_t line)
{
    litryn_font_expansion_reader reader = {.view = v};
    const litryn_font_expansion_line l = litryn_font_expansion_line_at(&reader, line);
    for (size_t i = 0; i < l.opportunity_count; ++i)
    {
        const litryn_font_expansion_opportunity opportunity =
            litryn_font_expansion_opportunity_at(&reader, l.first_opportunity + i);
        const litryn_font_expansion_opportunity *o = &opportunity;
        if (o->line != line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o->origin_mask != LITRYN_FONT_EXPANSION_ORIGINAL)
        {
            continue;
        }
        const litryn_line_compose_cluster first =
            litryn_line_compose_cluster_at(composed, o->first_cluster);
        if (!litryn_line_compose_run_at(composed, first.run).record->shape)
        {
            continue;
        }
        size_t cluster = litryn_flow_cluster_lower(b->fast->flow, first.logical_start);
        if (cluster >= b->text.cluster_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_font_expansion_intrinsic_certificate c;
        TRY(litryn_optimizer_scaling_of(b, litryn_typesetting_cluster_at(&b->text, cluster).run,
                                        &c));
        if (c.certified &&
            (c.limit.adjustable != o->adjustable || c.limit.stretch_ppm != o->stretch_ppm ||
             c.limit.shrink_ppm != o->shrink_ppm))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

static litryn_result verify_tracking(builder *b, const litryn_line_compose_view *composed,
                                     const litryn_tracking_view *v, size_t line)
{
    litryn_tracking_reader reader = {.view = v};
    litryn_tracking_work ignored = {0};
    const litryn_tracking_line l = litryn_tracking_line_at(&reader, line);
    for (size_t i = 0; i < l.opportunity_count; ++i)
    {
        const litryn_tracking_opportunity opportunity =
            litryn_tracking_opportunity_at(&reader, l.first_opportunity + i);
        const litryn_tracking_opportunity *o = &opportunity;
        if (o->line != line)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_tracking_intrinsic_cluster sides[2];
        const size_t clusters[2] = {o->left_cluster, o->right_cluster};
        for (size_t k = 0; k < 2; ++k)
        {
            litryn_tracking_cluster described;
            TRY(litryn_tracking_describe(composed, clusters[k], &described, &ignored));
            const litryn_tracking_cluster *c = &described;
            sides[k] =
                (litryn_tracking_intrinsic_cluster){.display_utf8 = c->display_utf8,
                                                    .display_length = c->display_length,
                                                    .logical_start = c->logical_start,
                                                    .logical_length = c->logical_length,
                                                    .affinity = c->affinity,
                                                    .origin_mask = c->origin_mask,
                                                    .key = c->key,
                                                    .face = c->face,
                                                    .script = c->script,
                                                    .shaping_direction = c->shaping_direction,
                                                    .final_direction = c->final_direction,
                                                    .final_level = c->final_level,
                                                    .units_per_em = c->units_per_em,
                                                    .design_advance = c->design_advance,
                                                    .natural_advance = c->natural_advance};
        }
        litryn_tracking_intrinsic_certificate cert;
        ++b->report.interactive.selected_tracking_verifications;
        TRY(tracking_pair(b, litryn_line_compose_line_at(composed, o->line).paragraph, sides[0],
                          sides[1], &cert));
        if (!cert.certified || cert.capacity.adjustable != o->adjustable ||
            cert.capacity.stretch != o->stretch || cert.capacity.shrink != o->shrink ||
            b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            ++b->report.interactive.tracking_certificate_mismatches;
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_fast_verify(builder *b, const litryn_line_compose_view *composed,
                                           const litryn_justification_view *v,
                                           const litryn_font_expansion_view *expansion,
                                           const litryn_tracking_view *tracking)
{
    if (!b->fast)
    {
        return LITRYN_OK;
    }
    litryn_justification_reader reader = {.view = v};
    for (size_t line = 0; line < v->line_count; ++line)
    {
        if (!fast_selected(b->result, line))
        {
            continue;
        }
        const litryn_justification_line l = litryn_justification_line_at(&reader, line);
        TRY(verify_line(b, composed, &reader, line, l.first_opportunity, l.opportunity_count));
        TRY(expansion->set && expansion_indexed(b) ? verify_expansion(b, composed, expansion, line)
                                                   : LITRYN_OK);
        TRY(tracking->set && b->options.tracking_intrinsic
                ? verify_tracking(b, composed, tracking, line)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}
