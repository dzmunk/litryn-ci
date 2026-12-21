#include "justification_internal.h"
#include "fragment_measure.h"
#include "integer_ratio.h"
#include "litryn/vector.h"
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Pooled storage of a chunk: each paragraph's lines, opportunities and adjustments contiguous in
 * one block, so a kept result holds exactly its records (no doubled growth, no copy to shrink). */
typedef struct chunk_block
{
    struct chunk_block *next;
    size_t size, used; /* Bytes of the block after its header. */
} chunk_block;

enum
{
    CHUNK_BLOCK = 256 * 1024,
    RECORD_ALIGN = 8
};

/* The records a kept build made, numbered as it numbered them; shared by every result that keeps
 * a segment of them, freed with the last reference. */
struct litryn_justification_chunk
{
    litryn_allocator allocator;
    size_t references;
    chunk_block *blocks; /* Newest first. */
};

struct litryn_justification_result
{
    litryn_allocator allocator;
    const litryn_line_compose_result *composition;
    /* This build's records when it is not kept (a kept build's are copied into its chunk a
     * paragraph at a time, these its scratch), then its segments by paragraph, each with one
     * reference on its chunk if it has one. */
    litryn_vector lines, opportunities, adjustments;
    /* The segments: `one` when there is a single one (most builds are a candidate's line or
     * two), else the vector. */
    litryn_vector segments;
    litryn_justification_segment one;
    size_t segment_count;
    bool flat; /* Every segment is this build's own, numbered as it is here. */
    size_t kept_lines;
    size_t adjusted_spaces; /* See litryn_justification_adjusted_spaces. */
};

/* The word spaces among n adjustments that a justified line moved. */
static size_t adjusted(const litryn_spacing_adjustment *a, size_t n)
{
    size_t count = 0;
    for (size_t i = 0; i < n; ++i)
    {
        count += a[i].kind == LITRYN_SPACING_WORD_SPACE_JUSTIFICATION && a[i].advance_delta != 0;
    }
    return count;
}

static litryn_justification_segment *segments_of(const litryn_justification_result *r)
{
    return r->segment_count == 1 ? (litryn_justification_segment *)&r->one
                                 : (litryn_justification_segment *)r->segments.data;
}

/* A segment being made: kept from the reuse, or this build's records from these offsets. */
typedef struct segment_part
{
    litryn_justification_segment segment;
    size_t line_at, opportunity_at, adjustment_at;
    bool fresh;
} segment_part;

static void chunk_release(const litryn_justification_chunk *c)
{
    litryn_justification_chunk *m = (litryn_justification_chunk *)(void *)c;
    if (m && !--m->references)
    {
        for (chunk_block *k = m->blocks; k;)
        {
            chunk_block *next = k->next;
            litryn_deallocate(m->allocator, k, sizeof(*k) + k->size, _Alignof(chunk_block));
            k = next;
        }
        litryn_deallocate(m->allocator, m, sizeof(*m), _Alignof(litryn_justification_chunk));
    }
}

static size_t round_up(size_t n)
{
    return (n + RECORD_ALIGN - 1) / RECORD_ALIGN * RECORD_ALIGN;
}

/* Copies a paragraph's records into the chunk, contiguous, and points the segment at them. */
static litryn_result chunk_place(litryn_justification_chunk *c, const litryn_vector *lines,
                                 const litryn_vector *opportunities,
                                 const litryn_vector *adjustments, litryn_justification_segment *g)
{
    if (lines->length > SIZE_MAX / 4 / sizeof(litryn_justification_line) ||
        opportunities->length > SIZE_MAX / 4 / sizeof(litryn_spacing_opportunity) ||
        adjustments->length > SIZE_MAX / 4 / sizeof(litryn_spacing_adjustment))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t lb = lines->length * sizeof(litryn_justification_line);
    const size_t ob = opportunities->length * sizeof(litryn_spacing_opportunity);
    const size_t ab = adjustments->length * sizeof(litryn_spacing_adjustment);
    const size_t need = round_up(lb) + round_up(ob) + round_up(ab);
    chunk_block *k = c->blocks;
    if (!k || k->size - k->used < need)
    {
        const size_t size = need > CHUNK_BLOCK ? need : CHUNK_BLOCK;
        TRY(litryn_allocate(c->allocator, sizeof(*k) + size, _Alignof(chunk_block), (void **)&k));
        *k = (chunk_block){.next = c->blocks, .size = size};
        c->blocks = k;
    }
    unsigned char *at = (unsigned char *)(k + 1) + k->used;
    {
        litryn_justification_line *to = (litryn_justification_line *)(void *)at;
        const litryn_justification_line *from = lines->data;
        for (size_t i = 0; i < lines->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->lines = (const litryn_justification_line *)(void *)at;
    at += round_up(lb);
    {
        litryn_spacing_opportunity *to = (litryn_spacing_opportunity *)(void *)at;
        const litryn_spacing_opportunity *from = opportunities->data;
        for (size_t i = 0; i < opportunities->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->opportunities = (const litryn_spacing_opportunity *)(void *)at;
    at += round_up(ob);
    {
        litryn_spacing_adjustment *to = (litryn_spacing_adjustment *)(void *)at;
        const litryn_spacing_adjustment *from = adjustments->data;
        for (size_t i = 0; i < adjustments->length; ++i)
        {
            to[i] = from[i];
        }
    }
    g->adjustments = (const litryn_spacing_adjustment *)(void *)at;
    k->used += need;
    g->chunk = c;
    return LITRYN_OK;
}

typedef struct builder
{
    const litryn_justification_request *request;
    litryn_justification_result *result;
    litryn_justification_report report;
    litryn_line_compose_view input;
    litryn_typesetting_view text;
    size_t scalar;
    litryn_typesetting_reader scalars; /* Of text. */
    litryn_vector parts;
    litryn_justification_chunk *chunk; /* A kept result's: one reference while building. */
    /* The last line built's number in its paragraph: a paragraph's lines are built in order, or
     * all kept. */
    size_t line_in_paragraph;
} builder;

static litryn_result add(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static litryn_result glyph_sum(builder *b, const litryn_line_compose_cluster *c, int64_t *out)
{
    int64_t total = 0;
    const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(&b->input, c->first_glyph);
    for (size_t i = 0; i < c->glyph_count; ++i)
    {
        TRY(add(total, glyphs[i].x_advance, &total));
        ++b->report.work.glyph_advances;
    }
    *out = total;
    return LITRYN_OK;
}

/* The capacities of a maths cluster's first `limit` spaces, each rounded once, summed. */
static litryn_result glue_capacities(const litryn_typesetting_glyph *glyphs, size_t count,
                                     litryn_layout_unit size, litryn_u32 units_per_em,
                                     litryn_layout_unit *stretch, litryn_layout_unit *shrink,
                                     size_t limit)
{
    if ((count && !glyphs) || !stretch || !shrink || !units_per_em ||
        units_per_em > UINT32_MAX / (litryn_u32)LITRYN_MATH_GRID)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u32 grid = units_per_em * (litryn_u32)LITRYN_MATH_GRID;
    *stretch = *shrink = 0;
    size_t seen = 0;
    for (size_t i = 0; i < count && seen < limit; ++i)
    {
        if (!(glyphs[i].flags & LITRYN_TYPESETTING_GLYPH_MATH_GLUE))
        {
            continue;
        }
        litryn_layout_unit x;
        litryn_layout_unit y;
        TRY(litryn_layout_scale_design(glyphs[i].x_offset, size, grid, &x));
        TRY(litryn_layout_scale_design(glyphs[i].y_offset, size, grid, &y));
        if (x < 0 || y < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(add(*stretch, x, stretch));
        TRY(add(*shrink, y, shrink));
        ++seen;
    }
    return LITRYN_OK;
}

litryn_result litryn_math_glue_capacity(const litryn_typesetting_glyph *glyphs, size_t count,
                                        litryn_layout_unit size, litryn_u32 units_per_em,
                                        litryn_layout_unit *stretch, litryn_layout_unit *shrink)
{
    return glue_capacities(glyphs, count, size, units_per_em, stretch, shrink, SIZE_MAX);
}

litryn_result litryn_math_glue_shift(const litryn_typesetting_glyph *glyphs, size_t count,
                                     litryn_layout_unit size, litryn_u32 units_per_em,
                                     litryn_layout_unit delta, unsigned segment,
                                     litryn_layout_unit *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = 0;
    if (!delta || !segment)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit stretch;
    litryn_layout_unit shrink;
    litryn_layout_unit before_stretch;
    litryn_layout_unit before_shrink;
    TRY(glue_capacities(glyphs, count, size, units_per_em, &stretch, &shrink, SIZE_MAX));
    TRY(glue_capacities(glyphs, count, size, units_per_em, &before_stretch, &before_shrink,
                        segment));
    const bool shrinking = delta < 0;
    const litryn_u64 amount = shrinking ? (litryn_u64)0 - (litryn_u64)delta : (litryn_u64)delta;
    const litryn_u64 available = (litryn_u64)(shrinking ? shrink : stretch);
    const litryn_u64 before = (litryn_u64)(shrinking ? before_shrink : before_stretch);
    if (amount > available)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u64 quotient;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio(amount, before, available, &quotient, &remainder));
    *out = shrinking ? -(litryn_layout_unit)quotient : (litryn_layout_unit)quotient;
    return LITRYN_OK;
}

bool litryn_spacing_capacity_valid(litryn_spacing_capacity capacity)
{
    return capacity.stretch >= 0 && capacity.shrink >= 0 &&
           (capacity.adjustable || (!capacity.stretch && !capacity.shrink));
}

litryn_result litryn_spacing_original_kind(const litryn_typesetting_scalar *scalar, size_t start,
                                           size_t length, litryn_spacing_space *out)
{
    if (!scalar || !out || length != 1 || scalar->logical_start != start || scalar->value != 0x20)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (scalar->kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE)
    {
        *out = LITRYN_SPACING_ORDINARY_SPACE;
    }
    else if (scalar->kind == LITRYN_TEXT_ITEM_EXPLICIT_SPACE)
    {
        *out = LITRYN_SPACING_EXPLICIT_SPACE;
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

/* Whether a cluster is one of inline maths holding stretchable spaces (litryn_math_glue). */
static bool math_glue(const builder *b, const litryn_line_compose_cluster *c)
{
    if (!litryn_line_compose_run_at(&b->input, c->run).record->object || !c->glyph_count)
    {
        return false;
    }
    const litryn_typesetting_glyph *last =
        litryn_line_compose_glyphs(&b->input, c->first_glyph) + c->glyph_count - 1;
    return (last->flags & LITRYN_TYPESETTING_GLYPH_MATH_GLUE) != 0;
}

static litryn_result discover(builder *b, size_t line, size_t first, size_t last)
{
    for (size_t i = first; i < last; ++i)
    {
        const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(&b->input, i);
        const litryn_line_compose_cluster *c = &cv;
        ++b->report.work.clusters;
        if (math_glue(b, c))
        {
            const litryn_spacing_opportunity o = {
                .line = line, .cluster = i, .kind = LITRYN_SPACING_MATH_GLUE};
            TRY(litryn_vector_append(&b->result->opportunities, &o, 1));
            continue;
        }
        if (c->display_length != 1 ||
            *litryn_line_compose_text(&b->input, c->display_start) != 0x20)
        {
            continue;
        }
        litryn_spacing_opportunity o = {.line = line, .cluster = i};
        bool mapped = false;
        for (size_t m = c->first_mapping; m < c->first_mapping + c->mapping_count; ++m)
        {
            const litryn_line_compose_mapping mv = litryn_line_compose_mapping_at(&b->input, m);
            const litryn_line_compose_mapping *map = &mv;
            ++b->report.work.mappings;
            /* A zero-display deletion mapping does not supply this byte. */
            if (map->display_start > c->display_start ||
                map->display_start + map->display_length <= c->display_start)
            {
                continue;
            }
            mapped = true;
            o.origin = map->origin;
            if (o.origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL)
            {
                break;
            }
        }
        if (!mapped)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (o.origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL)
        {
            o.space = LITRYN_SPACING_GENERATED_SPACE;
            ++b->report.work.generated_spaces;
        }
        else
        {
            /* Monotonic merge with the existing scalar table, never source decoding
             * or a document index. Generated replacements do not advance it. */
            while (b->scalar < b->text.scalar_count &&
                   litryn_typesetting_scalar_in(
                       litryn_typesetting_reader_piece(&b->scalars, b->scalar), b->scalar)
                           .logical_start < c->logical_start)
            {
                ++b->scalar;
                ++b->report.work.scalars;
            }
            const litryn_typesetting_scalar original =
                b->scalar < b->text.scalar_count
                    ? litryn_typesetting_scalar_in(
                          litryn_typesetting_reader_piece(&b->scalars, b->scalar), b->scalar)
                    : (litryn_typesetting_scalar){0};
            TRY(litryn_spacing_original_kind(b->scalar < b->text.scalar_count ? &original : NULL,
                                             c->logical_start, c->logical_length, &o.space));
            if (o.space == LITRYN_SPACING_ORDINARY_SPACE)
            {
                ++b->report.work.ordinary_spaces;
            }
            else
            {
                ++b->report.work.explicit_spaces;
            }
        }
        TRY(glyph_sum(b, c, &o.design_advance));
        TRY(litryn_vector_append(&b->result->opportunities, &o, 1));
        ++b->report.work.word_spaces;
    }
    return LITRYN_OK;
}

static litryn_result suppress(builder *b, const litryn_line_compose_line *input,
                              litryn_justification_line *line, size_t first, size_t last)
{
    if (input->end != LITRYN_LINEFLOW_SOFT_WRAP)
    {
        return LITRYN_OK;
    }
    litryn_spacing_opportunity *ops = b->result->opportunities.data;
    size_t suffix = last;
    for (size_t i = b->result->opportunities.length; i > line->first_opportunity;)
    {
        litryn_spacing_opportunity *o = &ops[--i];
        if (suffix == first || o->cluster != suffix - 1 || o->kind != LITRYN_SPACING_WORD_SPACE ||
            o->space != LITRYN_SPACING_ORDINARY_SPACE)
        {
            break;
        }
        o->line_end_suppressed = true;
        --suffix;
        ++b->report.work.suppressed_spaces;
    }
    /* A line broken inside inline maths ends at the space after its operator, discarded there as
     * TeX discards glue after a break (math_parse.h); it is no word space, so never adjusted. */
    if (suffix == last && suffix > first &&
        litryn_line_compose_run_at(&b->input,
                                   litryn_line_compose_cluster_at(&b->input, suffix - 1).run)
            .record->math_gap)
    {
        --suffix;
        /* Its stretchable spaces go with it. */
        if (b->result->opportunities.length > line->first_opportunity &&
            ops[b->result->opportunities.length - 1].cluster == suffix)
        {
            ops[b->result->opportunities.length - 1].line_end_suppressed = true;
        }
    }
    if (suffix == last)
    {
        return LITRYN_OK;
    }
    size_t end = input->first_run + input->run_count;
    while (end > input->first_run)
    {
        size_t begin = end - 1;
        const litryn_line_compose_run_ref rr = litryn_line_compose_run_at(&b->input, begin);
        const litryn_line_compose_run *r = rr.record;
        while (begin > input->first_run &&
               litryn_line_compose_run_at(&b->input, begin - 1).measurement_fragment ==
                   rr.measurement_fragment)
        {
            --begin;
        }
        size_t a = litryn_line_compose_run_at(&b->input, begin).first_cluster;
        size_t z = rr.first_cluster + r->cluster_count;
        if (z <= suffix)
        {
            break;
        }
        litryn_fragment_measurement measured;
        size_t retained = suffix > a ? suffix - a : 0;
        TRY(litryn_fragment_measure(&b->input, r, a, z - a, retained, &measured));
        b->report.work.glyph_advances += measured.glyphs_inspected;
        litryn_spacing_adjustment adjustment = {.line = line->input_line,
                                                .cluster = a > suffix ? a : suffix,
                                                .cluster_count = z - (a > suffix ? a : suffix),
                                                .opportunity = SIZE_MAX,
                                                .measurement_fragment = rr.measurement_fragment,
                                                .kind = LITRYN_SPACING_LINE_END_SUPPRESSION,
                                                .advance_delta =
                                                    measured.retained_advance - measured.advance};
        TRY(add(line->effective_natural_advance, adjustment.advance_delta,
                &line->effective_natural_advance));
        if (line->effective_natural_advance < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&b->result->adjustments, &adjustment, 1));
        ++b->report.work.fragments_recomputed;
        end = begin;
    }
    return LITRYN_OK;
}

static bool start_aligned(const builder *b, size_t line)
{
    return b->request->paragraph_count
               ? b->request->paragraph_start_aligned[litryn_line_compose_line_at(&b->input, line)
                                                         .paragraph]
               : b->request->start_aligned;
}

/* Whether line `line` is justified: a nonempty soft line, or any nonempty line of a paragraph
 * whose last and forced lines are justified too (`full-justify`), of a paragraph not start
 * aligned. */
static bool line_justified(const builder *b, size_t line)
{
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(&b->input, line);
    const litryn_line_compose_line *l = &l_at;
    if (start_aligned(b, line) || !l->display_length)
    {
        return false;
    }
    return l->end == LITRYN_LINEFLOW_SOFT_WRAP ||
           (b->request->paragraph_count ? b->request->paragraph_justify_last &&
                                              b->request->paragraph_justify_last[l->paragraph]
                                        : b->request->justify_last);
}

static litryn_result capacities(builder *b, litryn_justification_line *line)
{
    litryn_spacing_opportunity *ops = b->result->opportunities.data;
    for (size_t i = line->first_opportunity; i < b->result->opportunities.length; ++i)
    {
        litryn_spacing_opportunity *o = &ops[i];
        const litryn_line_compose_cluster cv =
            litryn_line_compose_cluster_at(&b->input, o->cluster);
        const litryn_line_compose_cluster *c = &cv;
        const litryn_line_compose_run *r = litryn_line_compose_run_at(&b->input, c->run).record;
        litryn_spacing_capacity capacity = {0};
        if (o->kind == LITRYN_SPACING_MATH_GLUE)
        {
            /* TeX's own stretch and shrink (litryn_math_glue), in justified lines only. */
            if (!start_aligned(b, line->input_line) && !o->line_end_suppressed)
            {
                litryn_layout_unit size;
                TRY(litryn_layout_from_length(r->key.size, &size));
                TRY(litryn_math_glue_capacity(litryn_line_compose_glyphs(&b->input, c->first_glyph),
                                              c->glyph_count, size, r->units_per_em,
                                              &capacity.stretch, &capacity.shrink));
                capacity.adjustable = capacity.stretch || capacity.shrink;
                if (capacity.adjustable)
                {
                    TRY(add(line->math_stretch, capacity.stretch, &line->math_stretch));
                    TRY(add(line->math_shrink, capacity.shrink, &line->math_shrink));
                }
            }
        }
        else if (b->request->policy && !start_aligned(b, line->input_line))
        {
            litryn_spacing_policy_request q = {
                .linebreak = b->input.linebreak,
                .paragraph = litryn_line_compose_line_at(&b->input, line->input_line).paragraph,
                .line_start =
                    litryn_line_compose_line_at(&b->input, line->input_line).logical_start,
                .line_end =
                    litryn_line_compose_line_at(&b->input, line->input_line).consumed_boundary,
                .cluster = o->cluster -
                           litryn_line_compose_run_at(
                               &b->input,
                               litryn_line_compose_line_at(&b->input, line->input_line).first_run)
                               .first_cluster,
                .space = o->space,
                .origin = o->origin,
                .logical_start = c->logical_start,
                .logical_length = c->logical_length,
                .affinity = c->affinity,
                .key = r->key,
                .face = r->face,
                .script = r->script,
                .level = r->level,
                .direction = r->direction,
                .design_advance = o->design_advance,
                .units_per_em = r->units_per_em,
                .line_end_suppressed = o->line_end_suppressed};
            ++b->report.work.policy_calls;
            TRY(b->request->policy(b->request->policy_user, &q, &capacity));
        }
        if (!litryn_spacing_capacity_valid(capacity))
        {
            b->report.outcome = LITRYN_JUSTIFICATION_INVALID_POLICY;
            b->report.line = line->input_line;
            b->report.cluster = o->cluster;
            return LITRYN_OK;
        }
        if (capacity.adjustable && !o->line_end_suppressed)
        {
            o->adjustable = true;
            o->stretch = capacity.stretch;
            o->shrink = capacity.shrink;
            TRY(add(line->total_stretch, o->stretch, &line->total_stretch));
            TRY(add(line->total_shrink, o->shrink, &line->total_shrink));
            ++b->report.work.adjustable_opportunities;
        }
    }
    return LITRYN_OK;
}

static litryn_result distribute(builder *b, litryn_justification_line *line)
{
    if (!line->justified)
    {
        return LITRYN_OK;
    }
    line->requested_adjustment = line->target_advance - line->effective_natural_advance;
    bool shrink = line->requested_adjustment < 0;
    litryn_u64 wanted =
        (litryn_u64)(shrink ? -line->requested_adjustment : line->requested_adjustment);
    litryn_u64 available = (litryn_u64)(shrink ? line->total_shrink : line->total_stretch);
    if (b->request->scaled_first && line->input_line < b->request->scaled_first_count)
    {
        const litryn_layout_unit first = b->request->scaled_first[line->input_line];
        if ((first < 0) != shrink && first)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_u64 taken = (litryn_u64)(first < 0 ? -first : first);
        if (taken > wanted)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        wanted -= taken;
    }
    litryn_u64 amount = wanted < available ? wanted : available;
    if (amount == 0)
    {
        return LITRYN_OK;
    }
    if (shrink)
    {
        ++b->report.work.shrink_distributions;
    }
    else
    {
        ++b->report.work.stretch_distributions;
    }
    const litryn_spacing_opportunity *ops = b->result->opportunities.data;
    litryn_u64 cumulative = 0;
    litryn_u64 previous = 0;
    for (size_t i = line->first_opportunity; i < b->result->opportunities.length; ++i)
    {
        const litryn_spacing_opportunity *o = &ops[i];
        litryn_u64 capacity = (litryn_u64)(shrink ? o->shrink : o->stretch);
        if (capacity == 0)
        {
            continue;
        }
        cumulative += capacity; /* Checked line totals bound every prefix. */
        litryn_u64 quotient;
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio(amount, cumulative, available, &quotient, &remainder));
        litryn_u64 part = quotient - previous;
        if (part > capacity)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_spacing_adjustment adjustment = {
            .line = line->input_line,
            .cluster = o->cluster,
            .cluster_count = 1,
            .opportunity = i,
            .measurement_fragment =
                litryn_line_compose_run_at(
                    &b->input, litryn_line_compose_cluster_at(&b->input, o->cluster).run)
                    .measurement_fragment,
            .kind = o->kind == LITRYN_SPACING_MATH_GLUE ? LITRYN_SPACING_MATH_GLUE_JUSTIFICATION
                                                        : LITRYN_SPACING_WORD_SPACE_JUSTIFICATION,
            .advance_delta = shrink ? -(int64_t)part : (int64_t)part};
        TRY(litryn_vector_append(&b->result->adjustments, &adjustment, 1));
        TRY(add(line->applied_adjustment, adjustment.advance_delta, &line->applied_adjustment));
        previous = quotient;
    }
    if (previous != amount || cumulative != available)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

static litryn_result fitting(builder *b, litryn_justification_line *line)
{
    if (!b->request->fitting ||
        (b->request->paragraph_count &&
         !b->request->paragraph_fitting[litryn_line_compose_line_at(&b->input, line->input_line)
                                            .paragraph]))
    {
        return LITRYN_OK;
    }
    size_t first = SIZE_MAX;
    size_t after = 0;
    const litryn_spacing_adjustment *adjustments = b->result->adjustments.data;
    for (size_t i = line->first_adjustment; i < b->result->adjustments.length; ++i)
    {
        const litryn_spacing_adjustment *a = &adjustments[i];
        if (a->kind != LITRYN_SPACING_LINE_END_SUPPRESSION)
        {
            continue;
        }
        if (!a->cluster_count || a->cluster > b->input.cluster_count ||
            a->cluster_count > b->input.cluster_count - a->cluster)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t end = a->cluster + a->cluster_count;
        if (first == SIZE_MAX)
        {
            first = a->cluster;
            after = end;
        }
        else if (after == a->cluster)
        {
            after = end;
        }
        else if (end == first)
        {
            first = a->cluster;
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_optical_fitting_request q = {.composition = &b->input,
                                              .line = line->input_line,
                                              .first_suppressed = first,
                                              .after_suppressed = after,
                                              .line_in_paragraph = b->line_in_paragraph};
    litryn_optical_fitting_allowance allowance = {0};
    TRY(b->request->fitting(b->request->fitting_user, &q, &allowance));
    if (allowance.left < 0 || allowance.right < 0 ||
        allowance.placement > LITRYN_OPTICAL_FITTING_END ||
        allowance.left > INT64_MAX - allowance.right)
    {
        b->report.outcome = LITRYN_JUSTIFICATION_INVALID_POLICY;
        b->report.line = line->input_line;
        return LITRYN_OK;
    }
    const litryn_line_compose_line input_at =
        litryn_line_compose_line_at(&b->input, line->input_line);
    const litryn_line_compose_line *input = &input_at;
    if (input->paragraph >= b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line->optically_fitted = true;
    line->optical_justify = line->justified && allowance.justify;
    line->optical_left = allowance.left;
    line->optical_right = allowance.right;
    litryn_layout_unit extra;
    if (line->optical_justify)
    {
        TRY(add(allowance.left, allowance.right, &extra));
    }
    else
    {
        extra = litryn_optical_fitting_unjustified(
            &allowance, b->text.paragraphs[input->paragraph].base_level & 1u);
    }
    TRY(add(line->target_advance, extra, &line->target_advance));
    return LITRYN_OK;
}

/* The paragraph's first composed cluster and its measurement fragment, SIZE_MAX none. */
static void paragraph_firsts(const builder *b, size_t first, size_t end, size_t *cluster,
                             size_t *fragment)
{
    *cluster = *fragment = SIZE_MAX;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->input);
    for (size_t li = first; li < end; ++li)
    {
        const litryn_line_compose_line l_at = litryn_line_compose_read_line(&lines, li);
        const litryn_line_compose_line *l = &l_at;
        if (l->run_count)
        {
            const litryn_line_compose_run_ref r =
                litryn_line_compose_run_at(&b->input, l->first_run);
            *cluster = r.first_cluster;
            *fragment = r.measurement_fragment;
            return;
        }
    }
}

/* The earlier result's segment this paragraph keeps, or NULL. */
static const litryn_justification_segment *kept(const builder *b, size_t *run, size_t paragraph,
                                                size_t lines, size_t cluster, size_t fragment)
{
    const litryn_justification_reuse *u = b->request->reuse;
    const size_t was =
        u ? litryn_line_compose_earlier(u->takes, u->take_count, run, paragraph) : SIZE_MAX;
    if (!u || was >= u->earlier_paragraphs)
    {
        return NULL;
    }
    const size_t k = u->segment_of[was];
    if (k == SIZE_MAX)
    {
        return NULL;
    }
    const litryn_justification_segment *g = &u->segments[k];
    if (u->flags[was] != litryn_justification_flags(b->request, paragraph))
    {
        return NULL;
    }
    const bool same = g->line_count == lines &&
                      (g->first_cluster == SIZE_MAX) == (cluster == SIZE_MAX) &&
                      (g->first_fragment == SIZE_MAX) == (fragment == SIZE_MAX);
    return same ? g : NULL;
}

static litryn_result line_body(builder *b, size_t li);

unsigned char litryn_justification_flags(const litryn_justification_request *q, size_t paragraph)
{
    const bool local = q->paragraph_count && paragraph < q->paragraph_count;
    const bool aligned = local ? q->paragraph_start_aligned[paragraph] : q->start_aligned;
    const bool fitted =
        q->fitting && (!q->paragraph_count || (local && q->paragraph_fitting[paragraph]));
    const bool last = q->paragraph_count ? local && q->paragraph_justify_last &&
                                               q->paragraph_justify_last[paragraph]
                                         : q->justify_last;
    return (unsigned char)((aligned ? 1u : 0u) | (fitted ? 2u : 0u) | (last ? 4u : 0u));
}

/* Moves the merge with the scalar table (discover) to the first one line `li` may hold. */
static void seek_scalar(builder *b, size_t li)
{
    const size_t byte = litryn_line_compose_line_at(&b->input, li).logical_start;
    size_t hi = b->text.scalar_count;
    while (b->scalar < hi)
    {
        const size_t mid = b->scalar + (hi - b->scalar) / 2;
        if (litryn_typesetting_scalar_at(&b->text, mid).logical_start < byte)
        {
            b->scalar = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
}

static litryn_result build(builder *b)
{
    if (!b->request->reuse && !b->request->keep)
    {
        /* Nothing to keep: the lines in order, segmented when finished. */
        for (size_t li = 0; li < b->input.line_count; ++li)
        {
            TRY(line_body(b, li));
            if (b->report.outcome != LITRYN_JUSTIFICATION_READY)
            {
                return LITRYN_OK;
            }
        }
        b->report.work.adjustments = b->result->adjustments.length;
        return LITRYN_OK;
    }
    size_t opportunities = 0;
    size_t adjustments = 0;
    size_t run = 0;
    bool passed = false; /* Kept paragraphs, whose scalars the merge has not read. */
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->input);
    for (size_t li = 0; li < b->input.line_count;)
    {
        const size_t paragraph = litryn_line_compose_read_paragraph(&lines, li);
        size_t end = li + 1;
        while (end < b->input.line_count &&
               litryn_line_compose_read_paragraph(&lines, end) == paragraph)
        {
            ++end;
        }
        size_t cluster;
        size_t fragment;
        paragraph_firsts(b, li, end, &cluster, &fragment);
        const litryn_justification_segment *was =
            kept(b, &run, paragraph, end - li, cluster, fragment);
        segment_part x = {0};
        if (was)
        {
            /* Its records as numbered there, moved as far as the paragraph moved. */
            x.segment = *was;
            x.segment.line_delta += li - was->first_line;
            x.segment.opportunity_delta += opportunities - was->first_opportunity;
            x.segment.adjustment_delta += adjustments - was->first_adjustment;
            x.segment.cluster_delta += cluster == SIZE_MAX ? 0 : cluster - was->first_cluster;
            x.segment.fragment_delta += fragment == SIZE_MAX ? 0 : fragment - was->first_fragment;
            b->report.work.lines += end - li;
            b->result->kept_lines += end - li;
            passed = true;
        }
        else
        {
            if (passed)
            {
                seek_scalar(b, li);
                passed = false;
            }
            x.fresh = true;
            x.line_at = b->result->lines.length;
            x.opportunity_at = b->result->opportunities.length;
            x.adjustment_at = b->result->adjustments.length;
            for (size_t k = li; k < end; ++k)
            {
                TRY(line_body(b, k));
                if (b->report.outcome != LITRYN_JUSTIFICATION_READY)
                {
                    return LITRYN_OK;
                }
            }
            x.segment = (litryn_justification_segment){
                .line_count = b->result->lines.length - x.line_at,
                .opportunity_count = b->result->opportunities.length - x.opportunity_at,
                .adjustment_count = b->result->adjustments.length - x.adjustment_at,
                /* Lines, clusters and fragments are numbered as here; the records' own
                 * opportunities and adjustments from this build's first. */
                .opportunity_delta = opportunities - x.opportunity_at,
                .adjustment_delta = adjustments - x.adjustment_at,
                .adjusted_spaces =
                    adjusted((const litryn_spacing_adjustment *)b->result->adjustments.data +
                                 x.adjustment_at,
                             b->result->adjustments.length - x.adjustment_at)};
            if (b->chunk)
            {
                /* Into the chunk; the vectors are this paragraph's scratch (its records were
                 * numbered from their start, the deltas above). */
                TRY(chunk_place(b->chunk, &b->result->lines, &b->result->opportunities,
                                &b->result->adjustments, &x.segment));
                x.fresh = false;
                b->result->lines.length = 0;
                b->result->opportunities.length = 0;
                b->result->adjustments.length = 0;
            }
        }
        x.segment.first_line = li;
        x.segment.first_opportunity = opportunities;
        x.segment.first_adjustment = adjustments;
        x.segment.first_cluster = cluster;
        x.segment.first_fragment = fragment;
        opportunities += x.segment.opportunity_count;
        adjustments += x.segment.adjustment_count;
        TRY(litryn_vector_append(&b->parts, &x, 1));
        li = end;
    }
    b->report.work.adjustments = adjustments;
    return LITRYN_OK;
}

/* One line of this build's records, numbered from this build's first. */
static litryn_result line_body(builder *b, size_t li)
{
    {
        const litryn_line_compose_line input_at = litryn_line_compose_line_at(&b->input, li);
        const litryn_line_compose_line *input = &input_at;
        b->line_in_paragraph =
            !li ? b->request->first_line_in_paragraph
            : litryn_line_compose_line_at(&b->input, li - 1).paragraph == input->paragraph
                ? b->line_in_paragraph + 1
                : 0;
        litryn_justification_line line = {.input_line = li,
                                          .natural_advance = input->natural_advance,
                                          .effective_natural_advance = input->natural_advance,
                                          .target_advance = input->max_inline_advance,
                                          .composition_overfull = input->overfull,
                                          .first_opportunity = b->result->opportunities.length,
                                          .first_adjustment = b->result->adjustments.length,
                                          .justified = line_justified(b, li)};
        size_t first = input->run_count
                           ? litryn_line_compose_run_at(&b->input, input->first_run).first_cluster
                           : 0;
        size_t last = first;
        if (input->run_count)
        {
            const litryn_line_compose_run_ref r =
                litryn_line_compose_run_at(&b->input, input->first_run + input->run_count - 1);
            last = r.first_cluster + r.record->cluster_count;
        }
        TRY(discover(b, li, first, last));
        TRY(suppress(b, input, &line, first, last));
        TRY(fitting(b, &line));
        if (b->report.outcome != LITRYN_JUSTIFICATION_READY)
        {
            return LITRYN_OK;
        }
        TRY(capacities(b, &line));
        if (b->report.outcome != LITRYN_JUSTIFICATION_READY)
        {
            return LITRYN_OK;
        }
        TRY(distribute(b, &line));
        TRY(add(line.effective_natural_advance, line.applied_adjustment, &line.final_advance));
        int64_t check = line.natural_advance;
        const litryn_spacing_adjustment *adjustments = b->result->adjustments.data;
        for (size_t i = line.first_adjustment; i < b->result->adjustments.length; ++i)
        {
            TRY(add(check, adjustments[i].advance_delta, &check));
        }
        if (check != line.final_advance || check < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line.residual = line.justified ? line.target_advance - line.final_advance : 0;
        line.underfull = line.justified && line.residual > 0;
        line.overfull = line.final_advance > line.target_advance;
        line.opportunity_count = b->result->opportunities.length - line.first_opportunity;
        line.adjustment_count = b->result->adjustments.length - line.first_adjustment;
        TRY(litryn_vector_append(&b->result->lines, &line, 1));
        ++b->report.work.lines;
        if (line.justified)
        {
            ++b->report.work.soft_lines;
        }
        else
        {
            ++b->report.work.ragged_lines;
        }
        b->report.work.underfull_lines += line.underfull;
        b->report.work.overfull_lines += line.overfull;
        if (line.opportunity_count > b->report.work.peak_opportunities)
        {
            b->report.work.peak_opportunities = line.opportunity_count;
        }
    }
    return LITRYN_OK;
}

static litryn_result segments_reserve(litryn_justification_result *r, size_t n)
{
    return n > 1 ? litryn_vector_reserve_exact(&r->segments, n) : LITRYN_OK;
}

/* Appends a segment (reserved), with one reference on its chunk. */
static void segments_add(litryn_justification_result *r, size_t n,
                         const litryn_justification_segment *g)
{
    litryn_justification_chunk_retain(g->chunk);
    r->adjusted_spaces += g->adjusted_spaces;
    if (n == 1)
    {
        r->one = *g;
    }
    else
    {
        (void)litryn_vector_append(&r->segments, g, 1);
    }
    ++r->segment_count;
}

/* A build that keeps nothing and is not kept: a segment per paragraph of the composition, its
 * records the result's own, numbered as here. */
static litryn_result segment_fresh(builder *b)
{
    litryn_justification_result *r = b->result;
    const litryn_line_compose_view *c = &b->input;
    size_t n = 0;
    for (size_t li = 0; li < c->line_count; ++li)
    {
        n += !li || litryn_line_compose_line_at(c, li).paragraph !=
                        litryn_line_compose_line_at(c, li - 1).paragraph;
    }
    const litryn_justification_chunk *chunk = NULL;
    const litryn_vector *lv = &r->lines;
    const litryn_vector *ov = &r->opportunities;
    const litryn_vector *av = &r->adjustments;
    litryn_result s = segments_reserve(r, n);
    const litryn_justification_line *lines = lv->data;
    for (size_t li = 0; s == LITRYN_OK && li < c->line_count;)
    {
        size_t end = li + 1;
        while (end < c->line_count && litryn_line_compose_line_at(c, end).paragraph ==
                                          litryn_line_compose_line_at(c, li).paragraph)
        {
            ++end;
        }
        const litryn_justification_line *last = &lines[end - 1];
        litryn_justification_segment g = {
            .chunk = chunk,
            .lines = lines + li,
            .opportunities =
                (const litryn_spacing_opportunity *)ov->data + lines[li].first_opportunity,
            .adjustments = (const litryn_spacing_adjustment *)av->data + lines[li].first_adjustment,
            .line_count = end - li,
            .opportunity_count =
                last->first_opportunity + last->opportunity_count - lines[li].first_opportunity,
            .adjustment_count =
                last->first_adjustment + last->adjustment_count - lines[li].first_adjustment,
            .first_line = li,
            .first_opportunity = lines[li].first_opportunity,
            .first_adjustment = lines[li].first_adjustment};
        g.adjusted_spaces = adjusted(g.adjustments, g.adjustment_count);
        paragraph_firsts(b, li, end, &g.first_cluster, &g.first_fragment);
        segments_add(r, n, &g);
        li = end;
    }
    r->flat = true;
    return s;
}

/* A build that keeps segments or is kept: its parts in order, the fresh ones (of a result that
 * is not kept) pointing into this build's records. */
static litryn_result segment(builder *b)
{
    litryn_justification_result *r = b->result;
    const segment_part *x = b->parts.data;
    const size_t n = b->parts.length;
    const litryn_vector *lv = &r->lines;
    const litryn_vector *ov = &r->opportunities;
    const litryn_vector *av = &r->adjustments;
    litryn_result s = segments_reserve(r, n);
    bool flat = true;
    for (size_t i = 0; s == LITRYN_OK && i < n; ++i)
    {
        litryn_justification_segment g = x[i].segment;
        if (x[i].fresh)
        {
            g.chunk = NULL;
            g.lines = (const litryn_justification_line *)lv->data + x[i].line_at;
            g.opportunities = (const litryn_spacing_opportunity *)ov->data + x[i].opportunity_at;
            g.adjustments = (const litryn_spacing_adjustment *)av->data + x[i].adjustment_at;
        }
        flat &= x[i].fresh;
        segments_add(r, n, &g);
    }
    r->flat = flat;
    return s;
}

bool litryn_justification_keepable(const litryn_justification_result *r)
{
    const litryn_justification_segment *g = r ? segments_of(r) : NULL;
    for (size_t i = 0; r && i < r->segment_count; ++i)
    {
        if (!g[i].chunk)
        {
            return false;
        }
    }
    return r != NULL;
}

size_t litryn_justification_kept_lines(const litryn_justification_result *r)
{
    return r ? r->kept_lines : 0;
}

size_t litryn_justification_adjusted_spaces(const litryn_justification_result *r)
{
    return r ? r->adjusted_spaces : 0;
}

bool litryn_justification_allocated_by(const litryn_justification_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

void litryn_justification_chunk_retain(const litryn_justification_chunk *c)
{
    if (c)
    {
        ++((litryn_justification_chunk *)(void *)c)->references;
    }
}

void litryn_justification_chunk_release(const litryn_justification_chunk *c)
{
    chunk_release(c);
}

bool litryn_justification_equal(const litryn_justification_result *x,
                                const litryn_justification_result *y)
{
    litryn_justification_view a;
    litryn_justification_view b;
    if (litryn_justification_get(x, &a) != LITRYN_OK ||
        litryn_justification_get(y, &b) != LITRYN_OK || a.line_count != b.line_count ||
        a.opportunity_count != b.opportunity_count || a.adjustment_count != b.adjustment_count)
    {
        return false;
    }
    litryn_justification_reader ra = {.view = &a};
    litryn_justification_reader rb = {.view = &b};
    for (size_t i = 0; i < a.line_count; ++i)
    {
        const litryn_justification_line p = litryn_justification_line_at(&ra, i);
        const litryn_justification_line q = litryn_justification_line_at(&rb, i);
        if (p.input_line != q.input_line || p.natural_advance != q.natural_advance ||
            p.effective_natural_advance != q.effective_natural_advance ||
            p.target_advance != q.target_advance || p.total_stretch != q.total_stretch ||
            p.total_shrink != q.total_shrink || p.math_stretch != q.math_stretch ||
            p.math_shrink != q.math_shrink || p.requested_adjustment != q.requested_adjustment ||
            p.applied_adjustment != q.applied_adjustment || p.residual != q.residual ||
            p.final_advance != q.final_advance || p.first_opportunity != q.first_opportunity ||
            p.opportunity_count != q.opportunity_count ||
            p.first_adjustment != q.first_adjustment || p.adjustment_count != q.adjustment_count ||
            p.justified != q.justified || p.underfull != q.underfull || p.overfull != q.overfull ||
            p.composition_overfull != q.composition_overfull ||
            p.optically_fitted != q.optically_fitted || p.optical_justify != q.optical_justify ||
            p.optical_left != q.optical_left || p.optical_right != q.optical_right)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.opportunity_count; ++i)
    {
        const litryn_spacing_opportunity p = litryn_justification_opportunity_at(&ra, i);
        const litryn_spacing_opportunity q = litryn_justification_opportunity_at(&rb, i);
        if (p.line != q.line || p.cluster != q.cluster || p.kind != q.kind || p.space != q.space ||
            p.origin != q.origin || p.design_advance != q.design_advance ||
            p.line_end_suppressed != q.line_end_suppressed || p.adjustable != q.adjustable ||
            p.stretch != q.stretch || p.shrink != q.shrink)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.adjustment_count; ++i)
    {
        const litryn_spacing_adjustment p = litryn_justification_adjustment_at(&ra, i);
        const litryn_spacing_adjustment q = litryn_justification_adjustment_at(&rb, i);
        if (p.line != q.line || p.cluster != q.cluster || p.cluster_count != q.cluster_count ||
            p.opportunity != q.opportunity || p.measurement_fragment != q.measurement_fragment ||
            p.kind != q.kind || p.advance_delta != q.advance_delta)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_spacing_build_view(litryn_allocator allocator,
                                        const litryn_justification_request *request,
                                        const litryn_line_compose_view *view,
                                        litryn_justification_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !view || !view->linebreak || !out ||
        (request->start_aligned && request->policy) ||
        ((request->paragraph_count != 0) != (request->paragraph_start_aligned != NULL)) ||
        ((request->paragraph_count != 0) != (request->paragraph_fitting != NULL)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = {.request = request,
                 .input = *view,

                 .report = {.line = SIZE_MAX, .cluster = SIZE_MAX}};
    litryn_linebreak_view breaks;
    TRY(litryn_linebreak_get(b.input.linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &b.text));
    b.scalars = litryn_typesetting_read(&b.text, LITRYN_TYPESETTING_SCALARS);
    if (request->paragraph_count && request->paragraph_count != b.text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(view);
    for (size_t i = 0; request->paragraph_count && i < view->line_count; ++i)
    {
        if (litryn_line_compose_read_paragraph(&lines, i) >= request->paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!request->composition && view->line_count)
    {
        seek_scalar(&b, 0);
    }
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_justification_result),
                        (void **)&b.result));
    *b.result =
        (litryn_justification_result){.allocator = allocator, .composition = request->composition};
    litryn_result status =
        litryn_vector_init(&b.result->lines, allocator, sizeof(litryn_justification_line),
                           _Alignof(litryn_justification_line));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->opportunities, allocator,
                                    sizeof(litryn_spacing_opportunity),
                                    _Alignof(litryn_spacing_opportunity));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.result->adjustments, allocator, sizeof(litryn_spacing_adjustment),
                               _Alignof(litryn_spacing_adjustment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.result->segments, allocator, sizeof(litryn_justification_segment),
                               _Alignof(litryn_justification_segment));
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_vector_init(&b.parts, allocator, sizeof(segment_part), _Alignof(segment_part));
    }
    if (status == LITRYN_OK && request->keep)
    {
        status = litryn_allocate(allocator, sizeof(*b.chunk), _Alignof(litryn_justification_chunk),
                                 (void **)&b.chunk);
        if (status == LITRYN_OK)
        {
            *b.chunk = (litryn_justification_chunk){.allocator = allocator, .references = 1};
        }
    }
    if (status == LITRYN_OK)
    {
        status = build(&b);
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_JUSTIFICATION_READY)
    {
        status = request->reuse || request->keep ? segment(&b) : segment_fresh(&b);
    }
    chunk_release(b.chunk); /* Its segments hold it. */
    litryn_vector_destroy(&b.parts);
    if (status != LITRYN_OK || b.report.outcome != LITRYN_JUSTIFICATION_READY)
    {
        litryn_justification_destroy(b.result);
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        *out = b.report;
    }
    return status;
}

void litryn_justification_destroy(litryn_justification_result *result)
{
    if (!result)
    {
        return;
    }
    litryn_vector_destroy(&result->lines);
    litryn_vector_destroy(&result->opportunities);
    litryn_vector_destroy(&result->adjustments);
    const litryn_justification_segment *segments = segments_of(result);
    for (size_t i = 0; i < result->segment_count; ++i)
    {
        chunk_release(segments[i].chunk);
    }
    litryn_vector_destroy(&result->segments);
    litryn_deallocate(result->allocator, result, sizeof(*result),
                      _Alignof(litryn_justification_result));
}

litryn_result litryn_justification_get(const litryn_justification_result *result,
                                       litryn_justification_view *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_justification_segment *g = segments_of(result);
    const size_t n = result->segment_count;
    const litryn_justification_segment *last = n ? &g[n - 1] : NULL;
    *out = (litryn_justification_view){
        .composition = result->composition,
        .line_count = last ? last->first_line + last->line_count : 0,
        .opportunity_count = last ? last->first_opportunity + last->opportunity_count : 0,
        .adjustment_count = last ? last->first_adjustment + last->adjustment_count : 0,
        .segments = g,
        .segment_count = n,
        .lines = result->flat ? result->lines.data : NULL,
        .opportunities = result->flat ? result->opportunities.data : NULL,
        .adjustments = result->flat ? result->adjustments.data : NULL};
    return LITRYN_OK;
}
