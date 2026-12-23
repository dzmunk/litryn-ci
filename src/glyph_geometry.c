#include "glyph_geometry.h"
#include "fragment_measure.h"
#include "glyph_inputs.h"
#include "glyph_order.h"
#include "glyph_origins.h"
#include "turn_map.h"
#include <stdlib.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)
#define REQUIRE(test) \
    do \
    { \
        if (!(test)) \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
    } while (0)

/* The block a turned table cell's line turns in (litryn_paragraph_record.cell_turn): its
 * cell's content edges across and its lines' extent down, and its quarter turns (zero: none). */
typedef struct cell_block
{
    litryn_layout_unit start, end, top, bottom, measure;
    unsigned char turn;
} cell_block;

struct litryn_glyph_geometry_result
{
    litryn_allocator allocator;
    litryn_glyph_geometry_view view;
    size_t glyph_capacity, cluster_capacity; /* The story's: no ordinal passes them. */
    /* While a run is made (emit_run), the records of its lines, held whole until they are packed:
     * a line's from line_clusters[line] and line_glyphs[line], a turn beside each glyph when a
     * line may be turned; room for clusters_held and glyphs_held of them. */
    litryn_glyph_geometry_cluster *clusters;
    litryn_glyph_geometry_glyph *glyphs;
    litryn_glyph_turn *turns;
    litryn_u32 *line_clusters, *line_glyphs;
    size_t glyphs_held, clusters_held;
    /* The view's runs, run_capacity of them allocated; line_runs per line. */
    litryn_glyph_run_use *runs;
    size_t run_capacity;
    litryn_glyph_line_run *line_runs;
    litryn_record_ids *ids;
    /* The runs' chunks (litryn_glyph_geometry_request.runs), made with run_allocator, which makes
     * the runs too; and per line the line of the last result whose run it took and whether it took
     * that run whole (view.taken_lines and view.runs_taken, NULL without that result). */
    litryn_driver_sequence *sequence;
    litryn_allocator run_allocator;
    size_t *taken_lines;
    bool *runs_taken;
    /* While a page is pending, what its lines' records are built from besides the request:
     * builder.line_path, builder.line_cell and builder.turned (the view's turns are NULL where the
     * built pages hold no glyph). */
    size_t *line_path;
    cell_block *line_cell;
    bool turned;
    /* What the pending pages take from an earlier result, which the view names for no pending
     * page (view.reused): per page its kept page, and per line of such a page its glyph count;
     * SIZE_MAX where none. litryn_glyph_geometry_complete names them again. */
    size_t *pending_reused;
    size_t *pending_glyphs;
    /* Per page, what of a pending page is asked when it is built (page_undecided). NULL: nothing
     * was left. */
    unsigned char *deferred;
};

/* What a pending page left undecided (litryn_glyph_geometry_result.deferred). */
enum page_undecided
{
    PAGE_DECIDED,
    /* Left pending undecided (litryn_glyph_geometry_request.defer): its reuse (`late`). */
    PAGE_DEFERRED
};

/* What take named for a page: whether it took lines, and the earlier page and lines. */
typedef struct page_take
{
    bool taken;
    size_t page;
    const litryn_glyph_geometry_line *lines;
} page_take;

typedef struct cluster_fact
{
    bool suppressed, word, tracked, visited;
    size_t suppression, expansion, visual;
    int64_t design_before, y_before;
    litryn_layout_unit shape, word_delta, tracking_delta, boundary, size;
    litryn_layout_unit
        math_delta;           /* Its maths spaces' share of justification (LANGUAGE "Maths"). */
    litryn_layout_unit fixed; /* Its fixed letter spacing (LANGUAGE §6), never scaled. */
    /* Its desired word and letter spacing (LANGUAGE §6), never scaled. */
    litryn_layout_unit desired_word, desired_letter;
    bool rtl; /* A right-to-left cluster's spacing stands before its glyphs. */
    int orientation;
    litryn_u64 numerator, denominator;
} cluster_fact;

/* A cell spanning rows, in thread_topology: the lowest its lines reach, and how many of its rows
 * are still to open. */
typedef struct span_below
{
    litryn_layout_unit lowest;
    unsigned rows;
} span_below;

typedef struct builder
{
    litryn_glyph_geometry_result *result;
    litryn_glyph_geometry_work work;
    litryn_pagination_view pages;
    litryn_publishing_flow_view flow;
    litryn_publishing_flow_lines flow_lines;
    litryn_publishing_view model;
    litryn_glyph_column_position *order;
    /* Block layout's paragraphs and lines, read through blocks (blocks_read's). */
    litryn_block_layout_reader blocks_read, *blocks;
    litryn_line_geometry_view geometry;
    /* The current reader of geometry's paragraphs and lines. After thread_topology the
     * block reader's line cursor is free to follow the notes while geometry_read follows text. */
    litryn_line_geometry_reader geometry_read, *geometry_reader;
    litryn_margin_protrusion_view protrusion;
    litryn_tracking_view tracking;
    litryn_font_expansion_view expansion;
    litryn_justification_view spacing;
    litryn_glyph_inputs inputs;
    litryn_line_compose_view composed;
    /* The facts of the line being emitted: its clusters from fact_base, fact_count of them, in
     * storage for the longest line emitted so far. */
    cluster_fact *facts;
    size_t fact_base, fact_count, fact_capacity;
    litryn_typesetting_view shaped;
    /* litryn_glyph_geometry_request.record_at, record_user and record_has. */
    litryn_paragraph_record_fn record_at;
    void *record_user;
    unsigned record_has;
    const unsigned char *placements;
    size_t placement_count;
    size_t cap_count;
    litryn_glyph_geometry_reuse_fn reuse;
    litryn_glyph_geometry_take_fn take;
    litryn_glyph_geometry_page_fn took, defer;
    void *reuse_user;
    litryn_vector ranges; /* With take: the page's ranges of input lines. */
    /* Per page, what take named for it (page_take), read when its reuse is decided. */
    litryn_vector takes;
    litryn_glyph_geometry_stop_fn stop; /* NULL: every page is built. */
    void *stop_user;
    litryn_glyph_geometry_places places;
    /* Per output line, its path frame's flow column, else SIZE_MAX;
     * NULL when the flow has no path. */
    size_t *line_path;
    /* Per output line, the block it turns in (cell_block); NULL when no cell is turned. */
    cell_block *line_cell;
    /* The cells of a column spanning rows whose rows are not all opened (span_below). */
    litryn_vector spanning;
    /* The clusters numbered while pages are taken or kept for building (decide_page); while a
     * run is made, where its next records are stored and the numbers they take, counted from
     * its first line's. */
    size_t decided_clusters, cluster_at, glyph_at, emit_clusters, emit_glyphs;
    /* The room runs are packed in. */
    litryn_glyph_run_scratch run_scratch;
    /* The runs (litryn_glyph_geometry_request.runs): the last ones, what the composition no
     * longer holds of them, where new ones stand, and the oracle. */
    const litryn_driver_sequence *last_runs;
    litryn_edit_range changed_lines;
    /* Per page: whether its lines' runs hold records (built, and taken from no earlier page). */
    bool *records_page;
    /* The first line of each run, listed at a walk's first read (run_read), and the value read. */
    litryn_vector run_starts;
    litryn_layout_unit read_value[2];
    const litryn_glyph_placed_range *at_range; /* The range read last (range_at). */
    /* The sequence being walked (NULL while every chunk is made), and whether the walk is the
     * build's first, whose runs made the first time are named by their origin. */
    const litryn_driver_sequence *walked;
    /* The first walk's change, sorted: runs the last sequence holds that are made again here. */
    const litryn_u64 *changing;
    size_t changing_count;
    size_t *positions;
    size_t position_count;
    bool threaded;
    bool logical_start;
    bool verify_take;
    bool check_inputs; /* Every line's inputs checked at once, not where they are read. */
    /* An index past the 32-bit record width: refused at the end of the build. */
    bool too_wide;
    bool verify_runs;
    bool starts_known;
    bool first_walk;
    /* Whether the sequence walked is of these lines (use_runs's second walk). */
    bool same_lines;
    bool turned; /* A line's glyphs may be turned: turns are held beside the glyphs. */
} builder;

/* An input paragraph's record (litryn_glyph_geometry_request.record_at), all zero without
 * records. */
static const litryn_paragraph_record *record(const builder *b, size_t paragraph)
{
    static const litryn_paragraph_record none = {0};
    return b->record_at ? b->record_at(b->record_user, paragraph) : &none;
}

/* A record's 32-bit index; at or past UINT32_MAX marks the build for refusal (LITRYN_ERROR_LIMIT)
 * instead of being truncated into a result. */
static litryn_u32 narrow(builder *b, size_t value)
{
    if (value >= UINT32_MAX)
    {
        b->too_wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

static bool range(size_t first, size_t count, size_t total)
{
    return first <= total && count <= total - first;
}

static litryn_result add(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static litryn_result subtract(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a - b;
    return LITRYN_OK;
}

/* Storage for `count` records; zeroed unless `unset`, for records each written before it is read.
 */
static litryn_result allocate_records(litryn_allocator a, size_t count, size_t size,
                                      size_t alignment, bool unset, void **out)
{
    if (count > SIZE_MAX / size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!count)
    {
        *out = NULL;
        return LITRYN_OK;
    }
    TRY(litryn_allocate(a, count * size, alignment, out));
    if (!unset)
    {
        memset(*out, 0, count * size);
    }
    return LITRYN_OK;
}

static litryn_result allocate(litryn_allocator a, size_t count, size_t size, size_t alignment,
                              void **out)
{
    return allocate_records(a, count, size, alignment, false, out);
}

static litryn_u64 gcd(litryn_u64 a, litryn_u64 b)
{
    while (b)
    {
        litryn_u64 r = a % b;
        a = b;
        b = r;
    }
    return a;
}

static bool same_identity(const litryn_line_compose_run *a, const litryn_line_compose_run *b)
{
    return a->key.family.offset == b->key.family.offset &&
           a->key.family.length == b->key.family.length &&
           a->key.language.offset == b->key.language.offset &&
           a->key.language.length == b->key.language.length && a->key.weight == b->key.weight &&
           a->key.width == b->key.width && litryn_typesetting_same_features(&a->key, &b->key) &&
           litryn_typesetting_same_tracking(&a->key, &b->key) &&
           litryn_typesetting_same_position(&a->key, &b->key) &&
           litryn_typesetting_same_transform(&a->key, &b->key) && a->key.style == b->key.style &&
           a->key.size.absolute.numerator == b->key.size.absolute.numerator &&
           a->key.size.absolute.denominator == b->key.size.absolute.denominator &&
           a->key.size.absolute.negative == b->key.size.absolute.negative &&
           a->key.size.em.numerator == b->key.size.em.numerator &&
           a->key.size.em.denominator == b->key.size.em.denominator &&
           a->key.size.em.negative == b->key.size.em.negative && a->face.value == b->face.value &&
           memcmp(a->script.tag, b->script.tag, 4) == 0 &&
           a->shaping_direction == b->shaping_direction && a->units_per_em == b->units_per_em &&
           a->capabilities == b->capabilities;
}

static litryn_result retrieve(builder *b, const litryn_glyph_geometry_request *q)
{
    const litryn_block_layout_result *layout;
    b->threaded = q->flow != NULL;
    if (b->threaded)
    {
        TRY(litryn_publishing_flow_get(q->flow, &b->flow));
        TRY(litryn_publishing_flow_read(q->flow, &b->flow_lines));
        REQUIRE(b->flow.first_width_mismatch == SIZE_MAX);
        TRY(litryn_publishing_get(b->flow.publishing, &b->model));
        layout = b->flow.layout;
    }
    else
    {
        TRY(litryn_pagination_get(q->pagination, &b->pages));
        layout = b->pages.layout;
    }
    TRY(litryn_block_layout_read(layout, &b->blocks_read));
    b->blocks = &b->blocks_read;
    TRY(litryn_line_geometry_get(b->blocks->geometry, &b->geometry));
    b->geometry_read = (litryn_line_geometry_reader){.view = &b->geometry};
    b->geometry_reader = &b->geometry_read;
    TRY(litryn_margin_protrusion_get(b->geometry.protrusion, &b->protrusion));
    TRY(litryn_tracking_get(b->protrusion.tracking, &b->tracking));
    TRY(litryn_font_expansion_get(b->tracking.expansion, &b->expansion));
    b->inputs.expansion = (litryn_font_expansion_reader){.view = &b->expansion};
    TRY(litryn_justification_get(b->expansion.justification, &b->spacing));
    b->inputs.spacing = (litryn_justification_reader){.view = &b->spacing};
    TRY(litryn_line_compose_get(b->spacing.composition, &b->composed));
    b->inputs.composition = litryn_line_compose_lines_read(&b->composed);
    b->inputs.protrusion = &b->protrusion;
    b->inputs.tracking = &b->tracking;
    litryn_linebreak_view breaks;
    TRY(litryn_linebreak_get(b->composed.linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &b->shaped));
    size_t n = b->composed.line_count;
    REQUIRE((b->threaded ? b->flow.line_count : b->pages.line_count) == n &&
            b->blocks->line_count == n && b->geometry.line_count == n &&
            b->protrusion.line_count == n && b->tracking.line_count == n &&
            b->expansion.line_count == n && b->spacing.line_count == n);
#define STORAGE(view, field, count) REQUIRE(!(view).count || (view).field)
    STORAGE(b->pages, pages, page_count);
    STORAGE(b->pages, lines, line_count);
    REQUIRE(!n || b->tracking.records ||
            (b->tracking.untracked && b->tracking.untracked->directory == b->expansion.directory &&
             b->tracking.untracked->line_count == n));
    STORAGE(b->tracking, adjustments, adjustment_count);
    STORAGE(b->tracking, opportunities, opportunity_count);
    STORAGE(b->expansion, directory, line_count);
    REQUIRE(!b->spacing.line_count || (b->spacing.segment_count && b->spacing.directory));
#undef STORAGE
    /* A composition's records are its arrays or its pieces. */
#define STORAGE(view, field, count) REQUIRE(!(view).count || (view).field || (view).piece_count)
    STORAGE(b->composed, runs, run_count);
    STORAGE(b->composed, cluster_array, cluster_count);
    STORAGE(b->composed, glyph_array, glyph_count);
    STORAGE(b->composed, visual_clusters, visual_cluster_count);
#undef STORAGE
    REQUIRE(b->composed.visual_cluster_count == b->composed.cluster_count);
    return LITRYN_OK;
}

/* Establish range ownership a line and a run at a time: the line, run and adjustment partitions
 * and the page placement. Without check_inputs, only the partitions' totals: each
 * line geometry reads is checked as it reads it (litryn_glyph_inputs_read), and a page taken reads
 * none. What a line's clusters and glyphs hold is checked by line_facts, for the lines geometry
 * emits; a line taken from a previous display reads none of them. All index-based accesses below
 * use these bounds. Parallel lower builders are required to publish explicit matching input
 * identities. */
static litryn_result topology(builder *b)
{
    const litryn_line_compose_view *c = &b->composed;
    TRY(litryn_glyph_inputs_check(&b->inputs, b->check_inputs));
    b->work.spacing_adjustments = b->spacing.adjustment_count;
    b->work.expansion_adjustments = b->expansion.adjustment_count;
    b->work.tracking_adjustments = b->tracking.adjustment_count;
    if (b->threaded)
    {
        return LITRYN_OK; /* Finite placement is checked separately below. */
    }
    size_t lines = 0;
    int64_t flow = 0;
    litryn_block_layout_stack stack = {0};
    for (size_t pi = 0; pi < b->pages.page_count; ++pi)
    {
        const litryn_pagination_page *p = &b->pages.pages[pi];
        REQUIRE(p->first_line == lines && range(lines, p->line_count, c->line_count));
        REQUIRE(p->flow_start == flow && p->flow_end > flow &&
                p->block_extent == p->flow_end - flow && p->blank == !p->line_count);
        for (size_t li = lines; li < lines + p->line_count; ++li)
        {
            const litryn_pagination_line *pl = &b->pages.lines[li];
            REQUIRE(pl->page == pi && pl->input_line == li);
            litryn_block_layout_line bl_at;
            TRY(litryn_block_layout_stacked_line(b->blocks, &stack, pl->input_line, &bl_at));
            const litryn_block_layout_line *bl = &bl_at;
            REQUIRE(bl->input_line == li && bl->paragraph == pl->paragraph &&
                    bl->paragraph < b->blocks->paragraph_count);
            const litryn_line_geometry_line glv =
                litryn_line_geometry_line_at(b->geometry_reader, bl->input_line);
            const litryn_line_geometry_line *gl = &glv;
            REQUIRE(gl->input_line == li && gl->paragraph == bl->paragraph &&
                    gl->paragraph < b->geometry.paragraph_count);
            const size_t input_paragraph =
                litryn_line_geometry_read_paragraph(b->geometry_reader, gl->paragraph)
                    .input_paragraph;
            REQUIRE(input_paragraph == litryn_line_compose_line_at(c, gl->input_line).paragraph);
            REQUIRE(bl->block_start >= flow && bl->block_end <= p->flow_end &&
                    bl->block_start <= bl->baseline && bl->baseline <= bl->block_end);
            REQUIRE(pl->block_start == bl->block_start - flow &&
                    pl->baseline == bl->baseline - flow && pl->block_end == bl->block_end - flow);
            const litryn_block_layout_paragraph bp_at =
                litryn_block_layout_paragraph_at(b->blocks, bl->paragraph);
            const litryn_block_layout_paragraph *bp = &bp_at;
            REQUIRE(bp->input_paragraph == input_paragraph);
            int64_t translated;
            int64_t content;
            TRY(add(stack.start, bp->content_start, &content));
            TRY(add(content, gl->block_start, &translated));
            REQUIRE(translated == bl->block_start);
            TRY(add(content, gl->baseline, &translated));
            REQUIRE(translated == bl->baseline);
            TRY(add(content, gl->block_end, &translated));
            REQUIRE(translated == bl->block_end);
            const litryn_margin_protrusion_line mv =
                litryn_margin_protrusion_line_at(&b->protrusion, gl->input_line);
            const litryn_margin_protrusion_line *m = &mv;
            REQUIRE(gl->logical_inline_advance == m->logical_final_advance &&
                    gl->optical_inline_advance == m->optical_advance &&
                    gl->left_protrusion == m->left_protrusion &&
                    gl->right_protrusion == m->right_protrusion);
            REQUIRE(m->logical_final_advance ==
                    litryn_tracking_line_at(&b->tracking, li).final_advance);
            REQUIRE(m->left_protrusion >= 0 && m->right_protrusion >= 0);
            TRY(subtract(m->logical_final_advance, m->left_protrusion, &translated));
            TRY(subtract(translated, m->right_protrusion, &translated));
            REQUIRE(translated >= 0 && translated == m->optical_advance);
        }
        lines += p->line_count;
        flow = p->flow_end;
    }
    int64_t extent;
    TRY(litryn_block_layout_extent(b->blocks, &extent));
    REQUIRE(lines == c->line_count && flow == extent);
    return LITRYN_OK;
}

/* A cluster of the line whose facts are current; NULL when the index is outside it. */
static cluster_fact *fact(builder *b, size_t ci)
{
    return ci >= b->fact_base && ci - b->fact_base < b->fact_count ? &b->facts[ci - b->fact_base]
                                                                   : NULL;
}

/* One line's clusters, glyphs and spacing, expansion and tracking adjustments, checked against the
 * ranges topology established and indexed into the facts of that line only. */
static litryn_result line_facts(builder *b, size_t li)
{
    const litryn_line_compose_view *c = &b->composed;
    litryn_glyph_line_input input;
    TRY(litryn_glyph_inputs_read(&b->inputs, li, &input));
    const litryn_line_compose_line *l = &input.line;
    b->fact_base = l->run_count ? litryn_line_compose_run_at(c, l->first_run).first_cluster : 0;
    b->fact_count = l->visual_cluster_count;
    if (b->fact_count > b->fact_capacity)
    {
        /* Storage for the longest line emitted so far. */
        cluster_fact *grown;
        TRY(allocate(b->result->allocator, b->fact_count, sizeof(*b->facts), _Alignof(cluster_fact),
                     (void **)&grown));
        litryn_deallocate(b->result->allocator, b->facts, b->fact_capacity * sizeof(*b->facts),
                          _Alignof(cluster_fact));
        b->facts = grown;
        b->fact_capacity = b->fact_count;
    }
    if (b->fact_count)
    {
        memset(b->facts, 0, b->fact_count * sizeof(*b->facts));
    }
    for (size_t ri = l->first_run; ri < l->first_run + l->run_count; ++ri)
    {
        const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(c, ri);
        const litryn_line_compose_run *r = r_ref.record;
        size_t run_glyphs = 0;
        litryn_line_compose_reader read = litryn_line_compose_read(c);
        litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
        for (size_t ci = r_ref.first_cluster; ci < r_ref.first_cluster + r->cluster_count; ++ci)
        {
            const litryn_line_compose_cluster cl = litryn_line_compose_read_cluster(&read, ci);
            REQUIRE(cl.run == ri && range(cl.first_glyph, cl.glyph_count, c->glyph_count));
            REQUIRE(cl.first_glyph >= r_ref.first_glyph &&
                    range(cl.first_glyph - r_ref.first_glyph, cl.glyph_count, r->glyph_count));
            REQUIRE(range(cl.display_start, cl.display_length, c->display_length));
            for (size_t gi = 0; gi < cl.glyph_count; ++gi)
            {
                REQUIRE(
                    litryn_line_compose_read_glyph(&glyph_reader, cl.first_glyph + gi).cluster ==
                    ci);
            }
            REQUIRE(run_glyphs <= r->glyph_count - cl.glyph_count);
            run_glyphs += cl.glyph_count;
            cluster_fact *f = fact(b, ci);
            REQUIRE(f);
            f->suppression = SIZE_MAX;
            f->expansion = SIZE_MAX;
        }
        REQUIRE(run_glyphs == r->glyph_count);
    }
    for (size_t vi = 0; vi < l->visual_cluster_count; ++vi)
    {
        cluster_fact *f = fact(b, litryn_line_compose_visual_at(c, l->first_visual_cluster + vi));
        REQUIRE(f && !f->visited);
        f->visited = true;
        f->visual = vi;
    }
    const litryn_justification_line owner = input.fit;
    for (size_t i = owner.first_adjustment; i < owner.first_adjustment + owner.adjustment_count;
         ++i)
    {
        const litryn_spacing_adjustment adjustment =
            litryn_justification_adjustment_at(&b->inputs.spacing, i);
        const litryn_spacing_adjustment *a = &adjustment;
        REQUIRE(a->line == li && a->cluster_count &&
                range(a->cluster, a->cluster_count, c->cluster_count));
        if (a->kind == LITRYN_SPACING_LINE_END_SUPPRESSION)
        {
            REQUIRE(a->opportunity == SIZE_MAX);
            litryn_line_compose_reader read = litryn_line_compose_read(c);
            for (size_t ci = a->cluster; ci < a->cluster + a->cluster_count; ++ci)
            {
                cluster_fact *f = fact(b, ci);
                REQUIRE(f && !f->suppressed && !f->word);
                REQUIRE(
                    litryn_line_compose_run_at(c, litryn_line_compose_read_cluster(&read, ci).run)
                        .measurement_fragment == a->measurement_fragment);
                f->suppressed = true;
                f->suppression = i;
            }
        }
        else
        {
            const bool maths = a->kind == LITRYN_SPACING_MATH_GLUE_JUSTIFICATION;
            REQUIRE((maths || a->kind == LITRYN_SPACING_WORD_SPACE_JUSTIFICATION) &&
                    a->cluster_count == 1);
            cluster_fact *f = fact(b, a->cluster);
            REQUIRE(f && !f->word && !f->suppressed &&
                    a->opportunity < b->spacing.opportunity_count);
            const litryn_spacing_opportunity opportunity =
                litryn_justification_opportunity_at(&b->inputs.spacing, a->opportunity);
            const litryn_spacing_opportunity *o = &opportunity;
            REQUIRE(o->line == a->line && o->cluster == a->cluster && !o->line_end_suppressed &&
                    (o->kind == LITRYN_SPACING_MATH_GLUE) == maths);
            f->word = true;
            if (maths)
            {
                f->math_delta = a->advance_delta;
            }
            else
            {
                f->word_delta = a->advance_delta;
            }
        }
    }
    const litryn_font_expansion_line e_line =
        litryn_font_expansion_line_at(&b->inputs.expansion, li);
    const litryn_font_expansion_line *e = &e_line;
    for (size_t i = e->first_adjustment; i < e->first_adjustment + e->adjustment_count; ++i)
    {
        const litryn_font_expansion_adjustment adjustment =
            litryn_font_expansion_adjustment_at(&b->inputs.expansion, i);
        const litryn_font_expansion_adjustment *a = &adjustment;
        REQUIRE(a->line == li && a->cluster_count &&
                range(a->first_cluster, a->cluster_count, c->cluster_count));
        REQUIRE(a->scale_numerator && a->scale_denominator &&
                gcd(a->scale_numerator, a->scale_denominator) == 1 &&
                a->opportunity < b->expansion.opportunity_count);
        const litryn_font_expansion_opportunity opportunity =
            litryn_font_expansion_opportunity_at(&b->inputs.expansion, a->opportunity);
        const litryn_font_expansion_opportunity *o = &opportunity;
        REQUIRE(o->line == a->line && o->measurement_fragment == a->measurement_fragment &&
                o->first_cluster == a->first_cluster && o->cluster_count == a->cluster_count &&
                o->base_advance == a->base_advance);
        litryn_line_compose_reader read = litryn_line_compose_read(c);
        for (size_t ci = a->first_cluster; ci < a->first_cluster + a->cluster_count; ++ci)
        {
            cluster_fact *f = fact(b, ci);
            REQUIRE(f && !f->suppressed && f->expansion == SIZE_MAX);
            REQUIRE(litryn_line_compose_run_at(c, litryn_line_compose_read_cluster(&read, ci).run)
                        .measurement_fragment == a->measurement_fragment);
            f->expansion = i;
        }
    }
    const litryn_tracking_line t_read = litryn_tracking_read_line(&b->tracking, li, e);
    const litryn_tracking_line *t = &t_read;
    for (size_t i = t->first_adjustment; i < t->first_adjustment + t->adjustment_count; ++i)
    {
        const litryn_tracking_adjustment *a = &b->tracking.adjustments[i];
        REQUIRE(a->line == li && a->left_cluster < c->cluster_count &&
                a->right_cluster < c->cluster_count &&
                a->opportunity < b->tracking.opportunity_count);
        const litryn_tracking_opportunity *o = &b->tracking.opportunities[a->opportunity];
        REQUIRE(o->line == a->line && o->left_cluster == a->left_cluster &&
                o->right_cluster == a->right_cluster);
        cluster_fact *left = fact(b, a->left_cluster);
        cluster_fact *right = fact(b, a->right_cluster);
        REQUIRE(left && right && !left->tracked && !left->suppressed && !right->suppressed);
        REQUIRE(litryn_line_compose_cluster_at(c, a->left_cluster).display_length &&
                litryn_line_compose_cluster_at(c, a->right_cluster).display_length &&
                left->visual + 1 == right->visual);
        left->tracked = true;
        left->tracking_delta = a->advance_delta;
    }
    return LITRYN_OK;
}

static litryn_result transform(const cluster_fact *f, litryn_u32 upem, int64_t design, int64_t *out)
{
    int64_t value;
    TRY(litryn_layout_scale_design(design, f->size, upem, &value));
    if (f->orientation < 0)
    {
        TRY(subtract(0, value, &value));
    }
    return litryn_layout_scale_ratio(value, f->numerator, f->denominator, out);
}

static litryn_result fragments(builder *b, size_t li, int64_t *natural, int64_t *effective)
{
    const litryn_line_compose_view *c = &b->composed;
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(c, li);
    const litryn_line_compose_line *l = &l_at;
    size_t previous = 0;
    bool have = false;
    for (size_t ri = l->first_run; ri < l->first_run + l->run_count;)
    {
        const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(c, ri);
        const litryn_line_compose_run *r = r_ref.record;
        REQUIRE(!have || r_ref.measurement_fragment > previous);
        previous = r_ref.measurement_fragment;
        have = true;
        size_t end = ri + 1;
        size_t count = r->cluster_count;
        while (end < l->first_run + l->run_count &&
               litryn_line_compose_run_at(c, end).measurement_fragment ==
                   r_ref.measurement_fragment)
        {
            REQUIRE(same_identity(r, litryn_line_compose_run_at(c, end).record));
            count += litryn_line_compose_run_at(c, end).record->cluster_count;
            ++end;
        }
        size_t first = r_ref.first_cluster;
        size_t retained = count;
        size_t suppression = SIZE_MAX;
        for (size_t i = 0; i < count; ++i)
        {
            const cluster_fact *f = fact(b, first + i);
            REQUIRE(f);
            if (f->suppressed && suppression == SIZE_MAX)
            {
                retained = i;
                suppression = f->suppression;
            }
            if (suppression != SIZE_MAX)
            {
                REQUIRE(f->suppressed && f->suppression == suppression);
            }
        }
        litryn_fragment_measurement m;
        TRY(litryn_fragment_measure(c, r, first, count, retained, &m));
        TRY(add(*natural, m.advance, natural));
        TRY(add(*effective, m.retained_advance, effective));
        if (suppression != SIZE_MAX)
        {
            const litryn_spacing_adjustment adjustment =
                litryn_justification_adjustment_at(&b->inputs.spacing, suppression);
            const litryn_spacing_adjustment *a = &adjustment;
            int64_t delta;
            TRY(subtract(m.retained_advance, m.advance, &delta));
            REQUIRE(a->cluster == first + retained && a->cluster_count == count - retained &&
                    a->advance_delta == delta);
        }
        cluster_fact common = {.orientation = 1, .numerator = 1, .denominator = 1};
        TRY(litryn_layout_from_length(r->key.size, &common.size));
        int64_t signed_width;
        TRY(litryn_layout_scale_design(m.retained_design_advance, common.size, r->units_per_em,
                                       &signed_width));
        common.orientation = signed_width < 0 ? -1 : 1;
        size_t expansion = retained ? fact(b, first)->expansion : SIZE_MAX;
        if (expansion != SIZE_MAX)
        {
            const litryn_font_expansion_adjustment adjustment =
                litryn_font_expansion_adjustment_at(&b->inputs.expansion, expansion);
            const litryn_font_expansion_adjustment *a = &adjustment;
            REQUIRE(a->first_cluster == first && a->cluster_count == retained &&
                    a->base_advance == m.retained_advance);
            common.numerator = a->scale_numerator;
            common.denominator = a->scale_denominator;
            int64_t endpoint;
            int64_t expected;
            TRY(transform(&common, r->units_per_em, m.retained_design_advance, &endpoint));
            TRY(add(m.retained_advance, a->advance_delta, &expected));
            REQUIRE(endpoint == expected);
            ++b->work.expanded_fragments;
        }
        /* Glyph storage preserves backend order even when final runs subdivide
         * a fragment. Vertical pens follow that storage, not visual/logical order. */
        size_t first_glyph = SIZE_MAX;
        size_t glyph_count = 0;
        for (size_t k = ri; k < end; ++k)
        {
            const litryn_line_compose_run_ref run = litryn_line_compose_run_at(c, k);
            if (run.first_glyph < first_glyph)
            {
                first_glyph = run.first_glyph;
            }
            glyph_count += run.record->glyph_count;
        }
        REQUIRE(range(first_glyph, glyph_count, c->glyph_count));
        int64_t y = 0;
        litryn_line_compose_glyph_reader glyph_reader = litryn_line_compose_read_glyphs(c);
        litryn_line_compose_reader cluster_reader = litryn_line_compose_read(c);
        for (size_t g = 0; g < glyph_count; ++g)
        {
            size_t gi = first_glyph + g;
            const litryn_typesetting_glyph glyph =
                litryn_line_compose_read_glyph(&glyph_reader, gi);
            size_t ci = glyph.cluster;
            REQUIRE(ci >= first && ci < first + count);
            cluster_fact *f = fact(b, ci);
            if (f->suppressed)
            {
                continue;
            }
            if (gi == litryn_line_compose_read_cluster(&cluster_reader, ci).first_glyph)
            {
                f->y_before = y;
            }
            TRY(add(y, glyph.y_advance, &y));
        }
        int64_t design = 0;
        int64_t boundary = 0;
        litryn_line_compose_reader read = litryn_line_compose_read(c);
        for (size_t i = 0; i < retained; ++i)
        {
            size_t ci = first + i;
            cluster_fact *f = fact(b, ci);
            REQUIRE(f->expansion == expansion);
            f->size = common.size;
            f->orientation = common.orientation;
            f->numerator = common.numerator;
            f->denominator = common.denominator;
            f->design_before = design;
            f->boundary = boundary;
            const litryn_line_compose_cluster cl = litryn_line_compose_read_cluster(&read, ci);
            const litryn_typesetting_glyph *glyphs = litryn_line_compose_glyphs(c, cl.first_glyph);
            for (size_t g = 0; g < cl.glyph_count; ++g)
            {
                TRY(add(design, glyphs[g].x_advance, &design));
            }
            int64_t next;
            TRY(transform(f, r->units_per_em, design, &next));
            TRY(subtract(next, boundary, &f->shape));
            boundary = next;
            if (r->tab)
            {
                /* A tab's glyph advances nothing; its line's stop sets it (LANGUAGE §4). */
                f->shape = r->tab_advance;
            }
            else if (r->object)
            {
                f->shape = r->object_advance; /* Its width, never its glyph's (LANGUAGE §5). */
            }
        }
        ++b->work.measurement_fragments;
        ri = end;
    }
    return LITRYN_OK;
}

/* A glyph's paint scale times `scale`, kept in lowest terms. */
static litryn_result scale_product(litryn_glyph_geometry_glyph *glyph,
                                   litryn_quantity_rational scale)
{
    litryn_u64 n = glyph->horizontal_scale_numerator;
    litryn_u64 d = glyph->horizontal_scale_denominator;
    litryn_u64 sn = scale.numerator;
    litryn_u64 sd = scale.denominator;
    REQUIRE(n && d && sn && sd && !scale.negative);
    litryn_u64 k = gcd(n, sd);
    n /= k;
    sd /= k;
    k = gcd(sn, d);
    sn /= k;
    d /= k;
    if (n > UINT64_MAX / sn || d > UINT64_MAX / sd)
    {
        return LITRYN_ERROR_LIMIT;
    }
    glyph->horizontal_scale_numerator = n * sn;
    glyph->horizontal_scale_denominator = d * sd;
    return LITRYN_OK;
}

static litryn_result emit_glyphs(builder *b, size_t ci, size_t output_cluster,
                                 litryn_glyph_geometry_cluster *out, int64_t baseline)
{
    const litryn_line_compose_cluster cl = litryn_line_compose_cluster_at(&b->composed, ci);
    const litryn_line_compose_run *r = litryn_line_compose_run_at(&b->composed, cl.run).record;
    const cluster_fact *f = fact(b, ci);
    int64_t x = f->design_before;
    int64_t y = f->y_before;
    int64_t previous_x = f->boundary;
    int64_t previous_y;
    TRY(litryn_layout_scale_design(y, f->size, r->units_per_em, &previous_y));
    /* A synthesized prose script stands on its shifted baseline (LANGUAGE §12), and text with a
     * baseline-shift on its own (§6). */
    int64_t raised;
    TRY(litryn_layout_raise(r->key.size, r->key.shift, r->key.baseline_shift, &raised));
    TRY(subtract(baseline, raised, &baseline));
    size_t emitted = 0;
    const litryn_typesetting_glyph *cluster_glyphs =
        litryn_line_compose_glyphs(&b->composed, cl.first_glyph);
    for (size_t g = 0; g < cl.glyph_count; ++g)
    {
        const size_t gi = cl.first_glyph + g;
        const litryn_typesetting_glyph *in = &cluster_glyphs[g];
        if (r->object &&
            (in->flags & (LITRYN_TYPESETTING_GLYPH_MATH_RULE | LITRYN_TYPESETTING_GLYPH_MATH_GLUE)))
        {
            /* A maths rule, which text display draws as a rule, or a maths space: never a glyph. */
            continue;
        }
        litryn_glyph_geometry_glyph glyph = {.source_glyph = narrow(b, gi),
                                             .source_cluster = narrow(b, ci),
                                             .page = out->page,
                                             .line = out->line,
                                             .cluster = narrow(b, output_cluster),
                                             .glyph = in->glyph,
                                             .face = r->face,
                                             .horizontal_scale_numerator = f->numerator,
                                             .horizontal_scale_denominator = f->denominator};
        if (r->key.horizontal_scale.numerator)
        {
            /* `horizontal-scale` (LANGUAGE §6): its advances came scaled from shaping
             * (litryn_shape_collect); its outline takes the exact ratio, times any expansion. */
            TRY(scale_product(&glyph, r->key.horizontal_scale));
        }
        int64_t position;
        int64_t local;
        int64_t next_x;
        int64_t next_y;
        TRY(add(x, in->x_offset, &position));
        TRY(transform(f, r->units_per_em, position, &position));
        TRY(subtract(position, f->boundary, &local));
        TRY(add(out->inline_start, local, &glyph.inline_origin));
        TRY(add(y, in->y_offset, &position));
        TRY(litryn_layout_scale_design(position, f->size, r->units_per_em, &position));
        TRY(subtract(baseline, position, &glyph.block_origin));
        TRY(add(x, in->x_advance, &x));
        TRY(add(y, in->y_advance, &y));
        TRY(transform(f, r->units_per_em, x, &next_x));
        TRY(litryn_layout_scale_design(y, f->size, r->units_per_em, &next_y));
        TRY(subtract(next_x, previous_x, &glyph.inline_advance));
        TRY(subtract(previous_y, next_y, &glyph.block_advance));
        const bool tab_space = r->tab && !(r->leader_glyphs && g >= r->leader_first);
        if (!tab_space && r->object && (in->flags & LITRYN_TYPESETTING_GLYPH_MATH))
        {
            /* A maths glyph (LANGUAGE §12): its place on the maths grid from its piece's start
             * on the baseline, materialized once, moved by the piece's spaces before it in a
             * justified line; it advances nothing. */
            REQUIRE(r->units_per_em <= UINT32_MAX / (litryn_u32)LITRYN_MATH_GRID);
            const litryn_u32 grid = r->units_per_em * (litryn_u32)LITRYN_MATH_GRID;
            litryn_layout_unit dx;
            litryn_layout_unit dy;
            TRY(litryn_layout_scale_design(in->x_offset, f->size, grid, &dx));
            TRY(litryn_layout_scale_design(in->y_offset, f->size, grid, &dy));
            if (f->math_delta)
            {
                litryn_layout_unit moved;
                TRY(litryn_math_glue_shift(
                    cluster_glyphs, cl.glyph_count, f->size, r->units_per_em, f->math_delta,
                    in->flags >> LITRYN_TYPESETTING_GLYPH_GLUE_SHIFT, &moved));
                TRY(add(dx, moved, &dx));
            }
            TRY(add(out->inline_start, dx, &glyph.inline_origin));
            TRY(subtract(baseline, dy, &glyph.block_origin));
            glyph.inline_advance = glyph.block_advance = 0;
            glyph.horizontal_scale_numerator = glyph.horizontal_scale_denominator = 1;
        }
        else if (tab_space || r->object)
        {
            /* The space takes the tab's advance or the inline object's width. */
            glyph.inline_advance = f->shape;
        }
        else if (r->tab)
        {
            /* A leader glyph (LANGUAGE §4): its repetition's place on the grid, then its own
             * place in the repetition, which x_offset gave. */
            const int64_t repetition = (int64_t)((g - r->leader_first) / r->leader_glyphs);
            REQUIRE(r->leader_width > 0 &&
                    repetition <= (INT64_MAX - r->leader_start) / r->leader_width);
            TRY(add(glyph.inline_origin, r->leader_start + repetition * r->leader_width,
                    &glyph.inline_origin));
        }
        previous_x = next_x;
        previous_y = next_y;
        REQUIRE(b->emit_glyphs < b->result->glyph_capacity && b->glyph_at < b->result->glyphs_held);
        b->result->glyphs[b->glyph_at++] = glyph;
        ++b->emit_glyphs;
        ++emitted;
    }
    out->glyph_count = narrow(b, emitted);
    return LITRYN_OK;
}

/* Its paragraph's drop cap (LANGUAGE §4) at a line, from its line geometry record: the cap's
 * lines, zero for none; and the line's place in its paragraph. */
static unsigned line_cap(const builder *b, size_t geometry_line, size_t paragraph, size_t *ordinal)
{
    const litryn_line_geometry_paragraph p =
        litryn_line_geometry_read_paragraph(b->geometry_reader, paragraph);
    *ordinal = geometry_line - p.first_line;
    const size_t pi = p.input_paragraph;
    return pi < b->cap_count && pi < b->shaped.paragraph_count ? record(b, pi)->setup.cap.lines : 0;
}

/* How far a line's content stands from its start edge: optical fitting, or its placement. */
static litryn_result line_offset(builder *b, size_t page, size_t ci_line,
                                 const litryn_glyph_line_input *input, bool rtl,
                                 litryn_layout_unit *out)
{
    const litryn_line_compose_line *l = &input->line;
    const litryn_margin_protrusion_line *m = &input->margin;
    litryn_layout_unit origin = 0;
    if (b->logical_start && rtl)
    {
        TRY(subtract(l->max_inline_advance, m->logical_final_advance, &origin));
    }
    const litryn_justification_line *fitted = &input->fit;
    if (fitted->optically_fitted)
    {
        REQUIRE(fitted->optical_left == m->left_protrusion &&
                fitted->optical_right == m->right_protrusion);
        if (fitted->optical_justify || !rtl)
        {
            origin = -m->left_protrusion;
        }
        else
        {
            TRY(subtract(l->max_inline_advance, m->logical_final_advance, &origin));
            TRY(add(origin, m->right_protrusion, &origin));
        }
        if (!l->visual_cluster_count)
        {
            origin = 0;
        }
    }
    /* An explicit placement replaces the start edge, in either direction, on every line but a
     * justified one (`center-justify`'s last line). A fitted line's edges hang as its aligned
     * edges do, as TeX's margin kerns set them: an end-aligned line's end edge past its end, a
     * centred line centred between its hangs. A line wider than its measure (its optical advance,
     * when fitted) stays at that edge: nothing is pushed out of the region's start. */
    /* A paragraph's only line takes its lone placement, where it has one. */
    const unsigned char placed =
        l->paragraph < b->placement_count ? b->placements[l->paragraph] : 0;
    const unsigned single = (placed >> 2) & 7u;
    const bool lone =
        single &&
        (!ci_line ||
         litryn_line_compose_line_at(&b->composed, ci_line - 1).paragraph != l->paragraph) &&
        (ci_line + 1 >= b->composed.line_count ||
         litryn_line_compose_line_at(&b->composed, ci_line + 1).paragraph != l->paragraph);
    unsigned placement = lone ? single - 1 : placed & 3u;
    const bool by_side = lone ? placement >= LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE
                              : (placed & LITRYN_GLYPH_PLACEMENT_BY_SIDE) != 0;
    const bool left_page = by_side && page < b->model.page_count &&
                           litryn_publishing_page_definition_at(b->model.order, page)->side ==
                               LITRYN_PUBLISHING_SIDE_LEFT;
    if (lone && placement >= LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE)
    {
        REQUIRE(placement <= LITRYN_TYPOGRAPHY_ALIGN_INSIDE);
        const bool right = (placement == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE) != left_page;
        placement = right != rtl ? 2 : 0;
    }
    else if (!lone && (placed & LITRYN_GLYPH_PLACEMENT_BY_SIDE) && left_page)
    {
        REQUIRE(placement == 0 || placement == 2);
        placement = 2 - placement;
    }
    if (placement && !fitted->justified)
    {
        const litryn_layout_unit left = fitted->optically_fitted ? m->left_protrusion : 0;
        const litryn_layout_unit right = fitted->optically_fitted ? m->right_protrusion : 0;
        int64_t slack = 0;
        TRY(subtract(l->max_inline_advance, m->logical_final_advance, &slack));
        TRY(add(slack, left, &slack));
        TRY(add(slack, right, &slack));
        if (slack >= 0)
        {
            TRY(subtract(placement == 1 ? slack / 2 : rtl ? 0 : slack, left, &origin));
        }
    }
    *out = origin;
    return LITRYN_OK;
}

/* Where a line goes: everything its record holds but its clusters and glyphs. */
static litryn_result place_line(builder *b, size_t page, const litryn_pagination_line *pl,
                                litryn_layout_unit left, litryn_glyph_geometry_line *placed)
{
    ++b->work.counted.made;
    const size_t geometry_line = pl->input_line; /* A block layout's line is its geometry's. */
    const litryn_line_geometry_line geometry =
        litryn_line_geometry_line_at(b->geometry_reader, geometry_line);
    const size_t ci_line = geometry.input_line;
    litryn_glyph_line_input input;
    TRY(litryn_glyph_inputs_read(&b->inputs, ci_line, &input));
    const litryn_line_compose_line *l = &input.line;
    const litryn_margin_protrusion_line *m = &input.margin;
    REQUIRE(l->paragraph < b->shaped.paragraph_count);
    litryn_glyph_geometry_line out = {
        .input_line = pl->input_line,
        .composition_line = ci_line,
        .page = page,
        .paragraph = geometry.paragraph,
        .right_to_left =
            (litryn_typesetting_paragraph_at(&b->shaped, l->paragraph).base_level & 1u) != 0,
        .logical_start = l->logical_start,
        .logical_length = l->logical_length,
        .block_start = pl->block_start,
        .baseline = pl->baseline,
        .block_end = pl->block_end,
        .logical_inline_advance = m->logical_final_advance,
        .optical_inline_advance = m->optical_advance,
        .left_protrusion = m->left_protrusion,
        .right_protrusion = m->right_protrusion,
        .left_source = m->left_source,
        .right_source = m->right_source,
        .cluster_count = l->visual_cluster_count};
    TRY(line_offset(b, page, ci_line, &input, out.right_to_left, &out.inline_origin));
    TRY(add(out.inline_origin, left, &out.inline_origin));
    size_t ordinal = 0;
    const unsigned cap = b->cap_count || (b->record_has & LITRYN_PARAGRAPH_HAS_INDENTS)
                             ? line_cap(b, geometry_line, geometry.paragraph, &ordinal)
                             : 0;
    if (ordinal && ordinal < cap && !out.right_to_left)
    {
        /* A drop cap's next lines start after it (LANGUAGE §4); a right-to-left paragraph's
         * end short of it, at their measure's end, which it narrows. */
        TRY(add(out.inline_origin, record(b, l->paragraph)->setup.cap.width, &out.inline_origin));
    }
    const litryn_paragraph_record *paragraph = record(b, l->paragraph);
    if (b->record_has & LITRYN_PARAGRAPH_HAS_INDENTS)
    {
        REQUIRE(l->paragraph < b->shaped.paragraph_count);
        const litryn_layout_unit *inset = paragraph->insets;
        if (paragraph->hanging_end)
        {
            TRY(subtract(paragraph->hanging_end, m->logical_final_advance, &out.inline_origin));
            TRY(add(out.inline_origin, left, &out.inline_origin));
            TRY(add(out.inline_origin, inset[0], &out.inline_origin));
        }
        else
        {
            /* The end indent narrows at the end edge, the first indent (signed) the first line
             * at the start edge (LANGUAGE §4): only a left-to-right line moves by the start
             * side's, only a right-to-left one by the end side's. */
            const litryn_layout_unit *lines = paragraph->setup.line_indents;
            litryn_layout_unit shift = inset[0];
            if (!out.right_to_left)
            {
                shift = paragraph->setup.indent;
                TRY(subtract(shift, inset[1], &shift));
                TRY(subtract(shift, lines[1], &shift));
                TRY(add(shift, !ordinal ? lines[0] : 0, &shift));
            }
            else
            {
                TRY(add(shift, lines[1], &shift));
            }
            TRY(add(out.inline_origin, shift, &out.inline_origin));
        }
    }
    if (paragraph->side.object || paragraph->side.table)
    {
        const litryn_glyph_side_offset offset = paragraph->side;
        const bool left_page = page < b->model.page_count &&
                               litryn_publishing_page_definition_at(b->model.order, page)->side ==
                                   LITRYN_PUBLISHING_SIDE_LEFT;
        if (offset.object && (offset.object < 0) == left_page)
        {
            TRY(left_page ? subtract(out.inline_origin, offset.object, &out.inline_origin)
                          : add(out.inline_origin, offset.object, &out.inline_origin));
        }
        if (offset.table && (offset.table < 0) == left_page)
        {
            TRY(left_page ? subtract(0, offset.table, &out.nudge[0])
                          : add(0, offset.table, &out.nudge[0]));
            TRY(add(out.inline_origin, out.nudge[0], &out.inline_origin));
        }
    }
    {
        /* Moved from its place as a whole (a captioned figure's nudge): what the flow placed is
         * as without it. */
        const litryn_layout_unit *nudge = paragraph->nudges;
        TRY(add(out.nudge[0], nudge[0], &out.nudge[0]));
        out.nudge[1] = nudge[1];
        TRY(add(out.inline_origin, nudge[0], &out.inline_origin));
        TRY(add(out.block_start, nudge[1], &out.block_start));
        TRY(add(out.baseline, nudge[1], &out.baseline));
        TRY(add(out.block_end, nudge[1], &out.block_end));
    }
    *placed = out;
    return LITRYN_OK;
}

/* A page about to be placed, holding the input lines of `ranges` (count of them, in paint order):
 * its clusters counted, and what the request's take names for it (*t). */
static litryn_result ask_take(builder *b, litryn_glyph_geometry_page *p, const size_t (*ranges)[2],
                              size_t count, page_take *t)
{
    *t = (page_take){.page = SIZE_MAX};
    if (!b->take || b->turned)
    {
        return LITRYN_OK;
    }
    /* An input line is its composition line and its block layout's (topology). */
    size_t clusters = 0;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->composed);
    for (size_t r = 0; r < count; ++r)
    {
        REQUIRE(ranges[r][0] <= b->composed.line_count &&
                ranges[r][1] <= b->composed.line_count - ranges[r][0] &&
                b->blocks->line_count == b->composed.line_count);
        const size_t start = litryn_line_compose_visual_before(&lines, ranges[r][0]);
        const size_t end = litryn_line_compose_visual_before(&lines, ranges[r][0] + ranges[r][1]);
        REQUIRE(start <= end && end <= b->composed.visual_cluster_count &&
                clusters <= b->result->cluster_capacity &&
                end - start <= b->result->cluster_capacity - clusters);
        clusters += end - start;
    }
    p->cluster_count = clusters;
    TRY(b->take(b->reuse_user, p->input_page, p, ranges, count, &t->page, &t->lines));
    t->taken = t->lines != NULL;
    REQUIRE(t->taken || t->page == SIZE_MAX);
    return LITRYN_OK;
}

/* A page's ranges (litryn_glyph_geometry_view.placed), one after another: the first, NULL for a
 * page without lines. */
static const litryn_glyph_placed_range *page_ranges(const builder *b,
                                                    const litryn_glyph_geometry_page *p)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    return p->line_count
               ? litryn_glyph_placed_find(v->placed, NULL, v->placed_count, p->first_line, true)
               : NULL;
}

/* Whether `r` is a range of page p, after its first (page_ranges). */
static bool range_of(const builder *b, const litryn_glyph_geometry_page *p,
                     const litryn_glyph_placed_range *r)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    return r && r < v->placed + v->placed_count && r->page == p->input_page;
}

/* The earlier lines take named for a page written in its lines' place, each its placement with its
 * numbers this result's; under verify_take compared with its lines as placed instead. */
static litryn_result take_lines(builder *b, const litryn_glyph_geometry_page *p,
                                const litryn_glyph_geometry_line *was)
{
    litryn_glyph_geometry_line *out =
        (litryn_glyph_geometry_line *)b->result->view.lines + p->first_line;
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&b->composed);
    size_t k = 0;
    for (const litryn_glyph_placed_range *r = page_ranges(b, p); range_of(b, p, r); ++r)
    {
        for (size_t input = r->composition; input < r->composition + r->count; ++input, ++k)
        {
            REQUIRE(k < p->line_count);
            const litryn_line_compose_line l_at = litryn_line_compose_read_line(&lines, input);
            const litryn_line_compose_line *l = &l_at;
            const litryn_glyph_geometry_line *x = &was[k];
            REQUIRE(x->cluster_count == l->visual_cluster_count &&
                    x->logical_length == l->logical_length && !x->turned);
            litryn_glyph_geometry_line line = *x;
            line.input_line = input;
            line.composition_line = input;
            line.page = p->input_page;
            line.paragraph = l->paragraph; /* Its block layout's paragraph is its composition's. */
            line.logical_start = l->logical_start;
            line.first_cluster = 0;
            line.first_glyph = 0;
            line.glyph_count = 0;
            REQUIRE(!b->verify_take || litryn_glyph_geometry_line_equal(&out[k], &line));
            out[k] = line;
        }
    }
    REQUIRE(k == p->line_count);
    return LITRYN_OK;
}

/* The line of a path frame's line that stands on its path (`path-align`):
 * its baseline, its ascender line (its faces' largest ascender at size above the baseline), its
 * descender line or midway between those two, truncated toward zero. An inline object's extents
 * are not a face's. */
static litryn_result anchor_line(const builder *b, const litryn_glyph_geometry_line *line,
                                 unsigned align, litryn_layout_unit *out)
{
    *out = line->baseline;
    if (align == LITRYN_PUBLISHING_PATH_BASELINE)
    {
        return LITRYN_OK;
    }
    REQUIRE(line->input_line < b->blocks->line_count);
    const size_t at = line->input_line;
    REQUIRE(at < b->geometry.line_count);
    const litryn_line_geometry_line gv = litryn_line_geometry_line_at(b->geometry_reader, at);
    const litryn_line_geometry_line *g = &gv;
    REQUIRE(g->first_fragment <= b->geometry.fragment_count &&
            g->fragment_count <= b->geometry.fragment_count - g->first_fragment);
    /* A line with no run has the extents of the face typed text takes. */
    litryn_layout_unit ascender = g->fragment_count ? 0 : g->content_ascent;
    litryn_layout_unit descender = g->fragment_count ? 0 : g->content_descent;
    for (size_t k = g->first_fragment; k < g->first_fragment + g->fragment_count; ++k)
    {
        const litryn_line_geometry_fragment fv =
            litryn_line_geometry_fragment_at(b->geometry_reader, k);
        const litryn_line_geometry_fragment *f = &fv;
        if (!f->object)
        {
            ascender = f->ascent > ascender ? f->ascent : ascender;
            descender = f->descent > descender ? f->descent : descender;
        }
    }
    litryn_layout_unit shift = align == LITRYN_PUBLISHING_PATH_ASCENDER    ? -ascender
                               : align == LITRYN_PUBLISHING_PATH_DESCENDER ? descender
                                                                           : 0;
    if (align == LITRYN_PUBLISHING_PATH_CENTER)
    {
        litryn_layout_unit span;
        TRY(subtract(descender, ascender, &span));
        shift = span / 2;
    }
    return add(line->baseline, shift, out);
}

/* How a cluster stands at a place of its path where the path's unit direction is t
 * (litryn_publishing_path_effect): the images of its inline and block axes. */
static litryn_result path_axes(const litryn_publishing_path *path, const int64_t point[2],
                               const int64_t t[2], int64_t axes[4])
{
    const int64_t one = INT64_C(1) << 32;
    const int64_t s = t[0] < 0 ? -one : one;
    /* n = (-ty, tx), the rainbow's block axis. */
    const int64_t rainbow[4] = {t[0], t[1], -t[1], t[0]};
    memcpy(axes, rainbow, sizeof(rainbow));
    switch (path->effect)
    {
        case LITRYN_PUBLISHING_PATH_SKEW:
            axes[2] = 0;
            axes[3] = s;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_PATH_RIBBON:
            axes[0] = s;
            axes[1] = 0;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_PATH_STAIR:
            axes[0] = axes[3] = one;
            axes[1] = axes[2] = 0;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_PATH_GRAVITY:
        {
            int64_t dx;
            int64_t dy;
            int64_t g[2];
            TRY(subtract(path->centre[0], point[0], &dx));
            TRY(subtract(path->centre[1], point[1], &dy));
            if (!dx && !dy)
            {
                return LITRYN_OK; /* At the centre: rainbow. */
            }
            TRY(litryn_path_unit(dx, dy, g));
            int64_t along;
            int64_t across;
            TRY(litryn_turn_product(g[0], rainbow[2], &along));
            TRY(litryn_turn_product(g[1], rainbow[3], &across));
            if (along + across < 0)
            {
                g[0] = -g[0];
                g[1] = -g[1];
            }
            axes[0] = g[1];
            axes[1] = -g[0];
            axes[2] = g[0];
            axes[3] = g[1];
            return LITRYN_OK;
        }
        default:
            REQUIRE(path->effect == LITRYN_PUBLISHING_PATH_RAINBOW);
            return LITRYN_OK;
    }
}

/* How the point `middle` along a path frame's line, on its anchor line (anchor_line), stands:
 * at path-start + m (or path-end - m read backwards), m the point's distance from the line's
 * unbent start, its axes those its effect gives the chord's direction there (path_axes). */
static litryn_result path_turn(const builder *b, const litryn_publishing_flow_column *column,
                               int64_t middle, int64_t anchor, litryn_glyph_turn *out)
{
    const litryn_publishing_path *path = &column->path;
    REQUIRE(column->chord_count &&
            column->chord_first + column->chord_count <= b->flow.chord_count);
    int64_t x;
    int64_t at;
    int64_t point[2];
    int64_t direction[2];
    TRY(subtract(middle, column->box.left, &x));
    TRY(path->reversed ? subtract(path->end, x, &at) : add(path->start, x, &at));
    TRY(litryn_path_place(b->flow.chords + column->chord_first, column->chord_count, at,
                          path->reversed, point, direction));
    *out = (litryn_glyph_turn){.place = {point[0], point[1]}, .anchor = {middle, anchor}};
    return path_axes(path, point, direction, out->axes);
}

/* A path frame's line bent onto its path: each cluster's advance
 * midpoint m (its start plus half its advance, truncated toward zero), from the line's unbent
 * start, on its anchor line (anchor_line) stands at path-start + m (or path-end - m read
 * backwards), its axes those its effect gives the chord's direction there (path_axes); each of its
 * glyphs keeps its offset (u, v) from that midpoint and the anchor line through them:
 * (a u + c v, b u + d v), rainbow's (tx u - ty v, ty u + tx v). A place before the path's start
 * or past its end (an overfull line) follows its first or last chord on. */
static litryn_result bend(builder *b, size_t li, const litryn_glyph_geometry_line *line,
                          const litryn_publishing_flow_column *column)
{
    litryn_glyph_geometry_result *v = b->result;
    litryn_layout_unit anchor;
    TRY(anchor_line(b, line, column->path.align, &anchor));
    const size_t count = line->cluster_count;
    if (!count)
    {
        return LITRYN_OK;
    }
    /* The line's records, from its first cluster and glyph. */
    REQUIRE(v->clusters && v->line_clusters);
    REQUIRE(!line->glyph_count || (v->turns && v->glyphs && v->line_glyphs));
    const litryn_glyph_geometry_cluster *clusters = v->clusters + v->line_clusters[li];
    litryn_glyph_geometry_glyph *glyphs = line->glyph_count ? v->glyphs + v->line_glyphs[li] : NULL;
    litryn_glyph_turn *turns = line->glyph_count ? v->turns + v->line_glyphs[li] : NULL;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_glyph_geometry_cluster *c = &clusters[k];
        if (!c->glyph_count)
        {
            continue;
        }
        /* Half its advance from its start, truncated toward zero. */
        int64_t advance;
        int64_t middle;
        TRY(subtract(c->inline_end, c->inline_start, &advance));
        TRY(add(c->inline_start, advance / 2, &middle));
        litryn_glyph_turn turn;
        TRY(path_turn(b, column, middle, anchor, &turn));
        REQUIRE(glyphs && turns && c->first_glyph >= line->first_glyph &&
                c->first_glyph - line->first_glyph <= line->glyph_count &&
                c->glyph_count <= line->glyph_count - (c->first_glyph - line->first_glyph));
        for (size_t g = c->first_glyph - line->first_glyph;
             g < c->first_glyph - line->first_glyph + c->glyph_count; ++g)
        {
            litryn_glyph_geometry_glyph *glyph = &glyphs[g];
            int64_t at[2];
            TRY(litryn_turn_point(turn.axes, turn.place, turn.anchor, glyph->inline_origin,
                                  glyph->block_origin, at));
            glyph->inline_origin = at[0];
            glyph->block_origin = at[1];
            turns[g] = turn;
        }
    }
    return LITRYN_OK;
}

/* How the point (x, y) of a turned table cell's line stands (litryn_glyph_geometry_request
 * .cell_turns). Half a turn is about the cell's block's centre; a quarter stands the block (its
 * measure long, its lines' depth across) at the cell's left from its top, three quarters at its
 * right. */
static litryn_result cell_turn(const cell_block *cell, int64_t x, int64_t y, litryn_glyph_turn *out)
{
    REQUIRE(cell->turn && cell->turn < 4);
    const int64_t one = INT64_C(1) << 32;
    int64_t along;
    int64_t across;
    TRY(subtract(x, cell->start, &along));
    TRY(subtract(y, cell->top, &across));
    *out = (litryn_glyph_turn){.anchor = {x, y}};
    if (cell->turn == 2)
    {
        out->axes[0] = out->axes[3] = -one;
        TRY(subtract(cell->end, along, &out->place[0]));
        return subtract(cell->bottom, across, &out->place[1]);
    }
    const int64_t quarter = cell->turn == 1 ? one : -one;
    out->axes[1] = -quarter;
    out->axes[2] = quarter;
    if (cell->turn == 1)
    {
        TRY(add(cell->start, across, &out->place[0]));
        TRY(add(cell->top, cell->measure, &out->place[1]));
        return subtract(out->place[1], along, &out->place[1]);
    }
    TRY(subtract(cell->end, across, &out->place[0]));
    return add(cell->top, along, &out->place[1]);
}

/* A turned table cell's line: each glyph's origin turned with its cell's block, and the glyph with
 * it; its clusters stay unturned. */
static litryn_result turn_cell(builder *b, size_t li, const litryn_glyph_geometry_line *line,
                               const cell_block *cell)
{
    litryn_glyph_geometry_result *v = b->result;
    /* The line's records, from its first cluster and glyph. */
    litryn_glyph_geometry_glyph *glyphs = line->glyph_count ? v->glyphs + v->line_glyphs[li] : NULL;
    litryn_glyph_turn *turns = line->glyph_count && v->turns ? v->turns + v->line_glyphs[li] : NULL;
    const litryn_glyph_geometry_cluster *clusters =
        line->cluster_count ? v->clusters + v->line_clusters[li] : NULL;
    REQUIRE(turns || !line->glyph_count);
    for (size_t g = 0; g < line->glyph_count; ++g)
    {
        litryn_glyph_geometry_glyph *glyph = &glyphs[g];
        /* Its cluster's anchor (litryn_glyph_turn). */
        REQUIRE(glyph->cluster >= line->first_cluster &&
                glyph->cluster - line->first_cluster < line->cluster_count);
        const litryn_glyph_geometry_cluster *k = &clusters[glyph->cluster - line->first_cluster];
        int64_t advance;
        int64_t middle;
        int64_t at[2];
        TRY(subtract(k->inline_end, k->inline_start, &advance));
        TRY(add(k->inline_start, advance / 2, &middle));
        TRY(cell_turn(cell, middle, line->baseline, &turns[g]));
        TRY(litryn_turn_point(turns[g].axes, turns[g].place, turns[g].anchor, glyph->inline_origin,
                              glyph->block_origin, at));
        glyph->inline_origin = at[0];
        glyph->block_origin = at[1];
    }
    return LITRYN_OK;
}

/* The output lines [first, end) of one column: each turned cell's lines (cell_turn), which stand
 * together in its row's column, and the block they turn in, from the first's start to the last's
 * end and between the cell's content edges. */
static litryn_result cell_blocks(builder *b, const litryn_publishing_flow_column *column,
                                 size_t first, size_t end)
{
    const litryn_glyph_geometry_line *lines = b->result->view.lines;
    for (size_t i = first; i < end;)
    {
        const size_t input =
            litryn_line_compose_line_at(&b->composed, lines[i].composition_line).paragraph;
        const litryn_paragraph_record *paragraph = record(b, input);
        const unsigned char turn = paragraph->setup.cell ? paragraph->cell_turn : 0;
        size_t last = i;
        size_t last_input = input;
        while (turn && last + 1 < end)
        {
            const size_t next =
                litryn_line_compose_line_at(&b->composed, lines[last + 1].composition_line)
                    .paragraph;
            /* One cell's: the same paragraph, or the next of a cell not closed by the one before.
             */
            const litryn_paragraph_record *after = record(b, next);
            if (next != last_input &&
                ((record(b, last_input)->setup.cell & LITRYN_PUBLISHING_CELL_CLOSES) ||
                 (after->setup.cell & LITRYN_PUBLISHING_CELL_OPENS)))
            {
                break;
            }
            REQUIRE(after->cell_turn == turn);
            last_input = next;
            ++last;
        }
        const litryn_publishing_flow_line flow_line =
            litryn_publishing_flow_line_at(&b->flow_lines, column->first_line + (i - first));
        cell_block cell = {.turn = turn};
        if (turn)
        {
            litryn_layout_unit left;
            TRY(add(flow_line.left, lines[i].nudge[0], &left));
            TRY(add(left, paragraph->cell_edges[0], &cell.start));
            TRY(add(left, paragraph->cell_edges[1], &cell.end));
            cell.top = lines[i].block_start;
            cell.bottom = lines[last].block_end;
            cell.measure = paragraph->setup.cell_measure;
            REQUIRE(((turn & 1u) != 0) == (cell.measure > 0));
        }
        for (size_t k = i; k <= last; ++k)
        {
            b->line_cell[k] = cell;
            ((litryn_glyph_geometry_line *)b->result->view.lines)[k].turned |= turn != 0;
            ((litryn_glyph_geometry_line *)b->result->view.lines)[k].turn_measure = cell.measure;
        }
        i = last + 1;
    }
    return LITRYN_OK;
}

/* A page's lines placed, each range's where its flow column or uniform page puts them. */
static litryn_result set_lines(builder *b, const litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)b->result->view.lines;
    size_t set = 0;
    for (const litryn_glyph_placed_range *r = page_ranges(b, p); range_of(b, p, r); ++r)
    {
        const litryn_publishing_flow_column *column =
            b->threaded ? &b->flow.columns[r->column] : NULL;
        b->geometry_reader = column && column->area_of ? &b->blocks->lines : &b->geometry_read;
        REQUIRE(range(r->line, r->count, b->result->view.line_count));
        for (size_t li = r->line; li < r->line + r->count; ++li)
        {
            litryn_layout_unit left = 0;
            litryn_pagination_line at;
            if (column)
            {
                const litryn_publishing_flow_line line = litryn_publishing_flow_line_at(
                    &b->flow_lines, column->first_line + (li - r->line));
                left = line.left;
                at = (litryn_pagination_line){.input_line = line.input_line,
                                              .page = p->input_page,
                                              .block_start = line.block_start,
                                              .baseline = line.baseline,
                                              .block_end = line.block_end};
            }
            else
            {
                at = b->pages.lines[li];
            }
            TRY(place_line(b, p->input_page, &at, left, &lines[li]));
            if (column && column->chord_count)
            {
                REQUIRE(b->line_path);
                lines[li].turned = true;
                b->line_path[li] = r->column;
            }
        }
        if (b->line_cell)
        {
            TRY(cell_blocks(b, column, r->line, r->line + r->count));
        }
        set += r->count;
    }
    b->geometry_reader = &b->geometry_read;
    return set == p->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A page's lines written: those take named for it, or placed; under verify_take both, compared. */
static litryn_result settle_page(builder *b, const litryn_glyph_geometry_page *p,
                                 const page_take *t)
{
    TRY(!t->taken || b->verify_take ? set_lines(b, p) : LITRYN_OK);
    TRY(t->taken ? take_lines(b, p, t->lines) : LITRYN_OK);
    if (b->result->view.unplaced)
    {
        ((bool *)b->result->view.unplaced)[p->input_page] = false;
    }
    return LITRYN_OK;
}

/* Page pi's lines placed where they are not yet (litryn_glyph_geometry_view.unplaced), and
 * numbered from the page's. */
static litryn_result place_page(builder *b, size_t pi)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    if (litryn_glyph_geometry_page_placed(v, pi))
    {
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_page *p = &v->pages[pi];
    const page_take none = {.page = SIZE_MAX};
    TRY(settle_page(b, p, &none));
    size_t cluster = p->first_cluster;
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        litryn_glyph_geometry_line *line = (litryn_glyph_geometry_line *)v->lines + li;
        line->first_cluster = cluster;
        line->first_glyph = p->first_glyph;
        cluster += line->cluster_count;
    }
    return cluster == p->first_cluster + p->cluster_count ? LITRYN_OK
                                                          : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* How each turned line holding no cluster stands (litryn_glyph_geometry_view.empty_turns). */
static litryn_result empty_turns(builder *b)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    size_t count = 0;
    for (size_t li = 0; b->turned && li < v->line_count; ++li)
    {
        count += v->lines[li].turned && !v->lines[li].cluster_count;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    void *storage = NULL;
    TRY(allocate(b->result->allocator, count, sizeof(litryn_glyph_line_turn),
                 _Alignof(litryn_glyph_line_turn), &storage));
    litryn_glyph_line_turn *out = storage;
    v->empty_turns = out;
    v->empty_turn_count = count;
    for (size_t li = 0; li < v->line_count; ++li)
    {
        const litryn_glyph_geometry_line *line = &v->lines[li];
        if (!line->turned || line->cluster_count)
        {
            continue;
        }
        out->line = li;
        if (b->line_path && b->line_path[li] != SIZE_MAX)
        {
            const litryn_publishing_flow_column *column = &b->flow.columns[b->line_path[li]];
            litryn_layout_unit anchor;
            TRY(anchor_line(b, line, column->path.align, &anchor));
            TRY(path_turn(b, column, line->inline_origin, anchor, &out->turn));
        }
        else
        {
            TRY(cell_turn(&b->line_cell[li], line->inline_origin, line->baseline, &out->turn));
        }
        ++out;
    }
    return LITRYN_OK;
}

/* Where a drop cap stands (LANGUAGE §4) on input line `line`, which is its composition line and its
 * block layout's (topology), on page `page`, when it is the cap's first (*cap): how far
 * its glyphs stand back from the line's start edge, and how far below its baseline. */
static litryn_result cap_place(builder *b, size_t line, size_t page, bool *cap,
                               litryn_layout_unit *shift, litryn_layout_unit *drop)
{
    *cap = false;
    *shift = *drop = 0;
    if (!b->cap_count)
    {
        return LITRYN_OK;
    }
    const litryn_line_geometry_line g = litryn_line_geometry_line_at(b->geometry_reader, line);
    size_t ordinal;
    const unsigned lines = line_cap(b, line, g.paragraph, &ordinal);
    *cap = lines && !ordinal;
    if (!*cap)
    {
        return LITRYN_OK;
    }
    litryn_glyph_line_input input;
    TRY(litryn_glyph_inputs_read(&b->inputs, line, &input));
    const litryn_line_compose_line l = input.line;
    REQUIRE(l.paragraph < b->shaped.paragraph_count);
    const bool rtl =
        (litryn_typesetting_paragraph_at(&b->shaped, l.paragraph).base_level & 1u) != 0;
    TRY(line_offset(b, page, line, &input, rtl, shift));
    if (rtl)
    {
        TRY(add(*shift, litryn_tracking_line_at(&b->tracking, line).final_advance, shift));
        TRY(subtract(*shift, l.max_inline_advance, shift));
    }
    const litryn_layout_unit pitch = record(b, l.paragraph)->setup.cap.pitch;
    REQUIRE(pitch > 0 && pitch <= INT64_MAX / (int64_t)lines);
    *drop = (int64_t)(lines - 1) * pitch;
    return LITRYN_OK;
}

/* A placed line's clusters and glyphs, after the ones already emitted. */
static litryn_result emit_line(builder *b, size_t li, size_t *glyph_count)
{
    litryn_glyph_geometry_line out = b->result->view.lines[li];
    const size_t ci_line = out.composition_line;
    const size_t page = out.page;
    const litryn_line_compose_line l_at = litryn_line_compose_line_at(&b->composed, ci_line);
    const litryn_line_compose_line *l = &l_at;
    out.first_cluster = b->emit_clusters;
    out.first_glyph = b->emit_glyphs;
    REQUIRE(b->cluster_at <= UINT32_MAX && b->glyph_at <= UINT32_MAX);
    b->result->line_clusters[li] = (litryn_u32)b->cluster_at;
    b->result->line_glyphs[li] = (litryn_u32)b->glyph_at;
    int64_t natural = 0;
    int64_t effective = 0;
    TRY(line_facts(b, ci_line));
    TRY(fragments(b, ci_line, &natural, &effective));
    /* Fixed letter spacing (LANGUAGE §6): after each tracked cluster but its line's last, on its
     * logical after side, in every width since composition and never scaled. */
    litryn_layout_unit fixed_total = 0;
    size_t fixed_last = SIZE_MAX;
    TRY(litryn_fixed_tracking_line(&b->composed, l->first_run, l->run_count, &fixed_total,
                                   &fixed_last));
    int64_t fixed_sum = 0;
    for (size_t ri = l->first_run; fixed_total && ri < l->first_run + l->run_count; ++ri)
    {
        const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(&b->composed, ri);
        const litryn_line_compose_run *r = r_ref.record;
        for (size_t ci = r_ref.first_cluster; ci < r_ref.first_cluster + r->cluster_count; ++ci)
        {
            cluster_fact *f = fact(b, ci);
            REQUIRE(f);
            TRY(litryn_fixed_tracking_cluster(&b->composed, ci, fixed_last, &f->fixed));
            REQUIRE(!f->fixed || !f->suppressed);
            f->rtl = (r->level & 1u) != 0;
            TRY(add(fixed_sum, f->fixed, &fixed_sum));
        }
    }
    REQUIRE(fixed_sum == fixed_total);
    TRY(add(natural, fixed_total, &natural));
    TRY(add(effective, fixed_total, &effective));
    /* Desired spacing (LANGUAGE §6): each cluster's again, from its line's runs, a suppressed
     * space taking none; together they are what composition added to the line's width. */
    int64_t desired_sum = 0;
    if (l->run_count)
    {
        const litryn_line_compose_run_ref back_ref =
            litryn_line_compose_run_at(&b->composed, l->first_run + l->run_count - 1);
        const litryn_line_compose_run *back = back_ref.record;
        const size_t line_end = l->run_count ? back_ref.first_cluster + back->cluster_count : 0;
        for (size_t ri = l->first_run; ri < l->first_run + l->run_count; ++ri)
        {
            const litryn_line_compose_run_ref r_ref = litryn_line_compose_run_at(&b->composed, ri);
            const litryn_line_compose_run *r = r_ref.record;
            if (!r->desired.word && !r->desired.letter)
            {
                continue;
            }
            for (size_t ci = r_ref.first_cluster; ci < r_ref.first_cluster + r->cluster_count; ++ci)
            {
                cluster_fact *f = fact(b, ci);
                REQUIRE(f);
                TRY(litryn_desired_cluster(&b->composed, ci, line_end, f->suppressed,
                                           &f->desired_word, &f->desired_letter));
                f->rtl = (r->level & 1u) != 0;
                TRY(add(desired_sum, f->desired_word, &desired_sum));
                TRY(add(desired_sum, f->desired_letter, &desired_sum));
            }
        }
    }
    REQUIRE(desired_sum == l->desired_advance);
    TRY(add(natural, desired_sum, &natural));
    TRY(add(effective, desired_sum, &effective));
    int64_t pen = out.inline_origin;
    int64_t words = 0;
    int64_t tracks = 0;
    int64_t shapes = 0;
    /* A drop cap (LANGUAGE §4) stands at its first line's start edge, whatever the line's
     * placement or fitting, on the baseline its lines less one pitch below. A right-to-left
     * paragraph's cap is its line's last cluster on the page (its first letters, at its level):
     * its end moves to the measure's right end, where the line ends at its final advance. */
    bool cap = false;
    litryn_layout_unit cap_shift = 0;
    litryn_layout_unit cap_drop = 0;
    TRY(cap_place(b, ci_line, page, &cap, &cap_shift, &cap_drop));
    litryn_layout_unit cap_baseline;
    TRY(add(out.baseline, cap_drop, &cap_baseline));
    litryn_line_compose_reader read = litryn_line_compose_read(&b->composed);
    for (size_t vi = 0; vi < l->visual_cluster_count; ++vi)
    {
        size_t ci = litryn_line_compose_visual_at(&b->composed, l->first_visual_cluster + vi);
        const litryn_line_compose_cluster cl = litryn_line_compose_read_cluster(&read, ci);
        const cluster_fact *f = fact(b, ci);
        REQUIRE(f);
        litryn_glyph_geometry_cluster cluster = {.source_cluster = narrow(b, ci),
                                                 .page = narrow(b, page),
                                                 .line = narrow(b, li),
                                                 .visual_ordinal = narrow(b, vi),
                                                 .inline_start = pen,
                                                 .shape_advance = f->shape,
                                                 .word_space_delta = f->word_delta,
                                                 .math_glue_delta = f->math_delta,
                                                 .tracking_delta = f->tracking_delta,
                                                 .fixed_tracking = f->fixed,
                                                 .desired_word_space = f->desired_word,
                                                 .desired_letter_spacing = f->desired_letter,
                                                 .suppressed = f->suppressed,
                                                 .display_empty = !cl.display_length,
                                                 .first_glyph = narrow(b, b->emit_glyphs)};
        if (f->suppressed)
        {
            REQUIRE(!f->word && !f->tracked && !f->shape);
            ++b->work.suppressed_clusters;
            b->work.suppressed_glyphs += cl.glyph_count;
        }
        else if (cl.display_length)
        {
            const bool capital =
                cap && litryn_line_compose_run_at(&b->composed, cl.run).record->drop_cap;
            if (capital)
            {
                TRY(subtract(cluster.inline_start, cap_shift, &cluster.inline_start));
            }
            /* A right-to-left cluster's spacing is on its left, before its glyphs. */
            const litryn_layout_unit start = cluster.inline_start;
            if (f->rtl)
            {
                TRY(add(cluster.inline_start, f->fixed, &cluster.inline_start));
                TRY(add(cluster.inline_start, f->desired_letter, &cluster.inline_start));
            }
            TRY(emit_glyphs(b, ci, b->emit_clusters, &cluster,
                            capital ? cap_baseline : out.baseline));
            cluster.inline_start = start;
            ++b->work.effective_clusters;
        }
        if (!cl.display_length)
        {
            ++b->work.empty_display_clusters;
        }
        if (f->shape < 0)
        {
            ++b->work.backtracking_clusters;
        }
        TRY(add(pen, f->shape, &pen));
        TRY(add(pen, f->word_delta, &pen));
        TRY(add(pen, f->math_delta, &pen));
        TRY(add(pen, f->tracking_delta, &pen));
        TRY(add(pen, f->fixed, &pen));
        TRY(add(pen, f->desired_word, &pen));
        TRY(add(pen, f->desired_letter, &pen));
        TRY(add(words, f->word_delta, &words));
        TRY(add(words, f->math_delta, &words)); /* Justification's applied adjustment holds both. */
        TRY(add(tracks, f->tracking_delta, &tracks));
        TRY(add(shapes, f->shape, &shapes));
        cluster.inline_end = pen;
        if (cap && litryn_line_compose_run_at(&b->composed, cl.run).record->drop_cap &&
            !f->suppressed && cl.display_length)
        {
            TRY(subtract(cluster.inline_end, cap_shift, &cluster.inline_end));
        }
        REQUIRE(b->cluster_at < b->result->clusters_held);
        b->result->clusters[b->cluster_at++] = cluster;
        ++b->emit_clusters;
    }
    const litryn_justification_line j_line =
        litryn_justification_line_at(&b->inputs.spacing, ci_line);
    const litryn_justification_line *j = &j_line;
    const litryn_font_expansion_line e_line =
        litryn_font_expansion_line_at(&b->inputs.expansion, ci_line);
    const litryn_font_expansion_line *e = &e_line;
    const litryn_tracking_line t_read = litryn_tracking_read_line(&b->tracking, ci_line, e);
    const litryn_tracking_line *t = &t_read;
    int64_t justified;
    int64_t expanded;
    int64_t tracked;
    int64_t expansion_sum = 0;
    for (size_t i = e->first_adjustment; i < e->first_adjustment + e->adjustment_count; ++i)
    {
        TRY(add(expansion_sum,
                litryn_font_expansion_adjustment_at(&b->inputs.expansion, i).advance_delta,
                &expansion_sum));
    }
    TRY(add(effective, words, &justified));
    TRY(add(justified, expansion_sum, &expanded));
    TRY(add(expanded, tracks, &tracked));
    REQUIRE(natural == l->natural_advance && natural == j->natural_advance &&
            effective == j->effective_natural_advance);
    REQUIRE(justified == j->final_advance && words == j->applied_adjustment);
    REQUIRE(e->justified_advance == justified && expanded == e->final_advance &&
            expansion_sum == e->applied_expansion);
    REQUIRE(t->expansion_final_advance == expanded && tracked == t->final_advance &&
            tracks == t->applied_tracking);
    int64_t expected_shapes;
    TRY(add(effective, expansion_sum, &expected_shapes));
    TRY(subtract(expected_shapes, fixed_total, &expected_shapes));
    TRY(subtract(expected_shapes, desired_sum, &expected_shapes));
    int64_t expected_pen;
    TRY(add(out.inline_origin, t->final_advance, &expected_pen));
    REQUIRE(shapes == expected_shapes && pen == expected_pen);
    out.glyph_count = b->emit_glyphs - out.first_glyph;
    if (b->line_path && b->line_path[li] != SIZE_MAX)
    {
        TRY(bend(b, li, &out, &b->flow.columns[b->line_path[li]]));
    }
    if (b->line_cell && b->line_cell[li].turn)
    {
        TRY(turn_cell(b, li, &out, &b->line_cell[li]));
    }
    if (out.cluster_count > b->work.peak_clusters_per_line)
    {
        b->work.peak_clusters_per_line = out.cluster_count;
    }
    if (out.glyph_count > b->work.peak_glyphs_per_line)
    {
        b->work.peak_glyphs_per_line = out.glyph_count;
    }
    *glyph_count = out.glyph_count;
    return LITRYN_OK;
}

/* The glyphs a line can hold: its composition's (a suppressed cluster's emit none). */
static size_t line_glyph_bound(const builder *b, const litryn_line_compose_line *l)
{
    size_t n = 0;
    for (size_t ri = l->first_run; ri < l->first_run + l->run_count; ++ri)
    {
        n += litryn_line_compose_run_at(&b->composed, ri).record->glyph_count;
    }
    return n;
}

/* A decided page's clusters numbered after those decided before it. */
static litryn_result number_page(builder *b, litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)b->result->view.lines;
    p->first_cluster = b->decided_clusters;
    if (!litryn_glyph_geometry_page_placed(&b->result->view, p->input_page))
    {
        /* Counted as it was asked of take. */
        REQUIRE(range(p->first_cluster, p->cluster_count, b->result->cluster_capacity));
        return LITRYN_OK;
    }
    p->cluster_count = 0;
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        lines[li].first_cluster = b->decided_clusters + p->cluster_count;
        REQUIRE(lines[li].first_cluster <= b->result->cluster_capacity &&
                lines[li].cluster_count <= b->result->cluster_capacity - lines[li].first_cluster);
        p->cluster_count += lines[li].cluster_count;
    }
    return LITRYN_OK;
}

/* Page p left pending with `what` of it undecided (page_undecided), asked when it is built. */
static litryn_result leave_undecided(litryn_glyph_geometry_result *r,
                                     const litryn_glyph_geometry_page *p, enum page_undecided what)
{
    if (!r->deferred)
    {
        TRY(allocate(r->allocator, r->view.page_count, 1, 1, (void **)&r->deferred));
        memset(r->deferred, PAGE_DECIDED, r->view.page_count);
    }
    r->deferred[p->input_page] = (unsigned char)what;
    return LITRYN_OK;
}

static litryn_result decide_page(builder *b, litryn_glyph_geometry_page *p, bool taken,
                                 size_t taken_page, const litryn_glyph_geometry_line *taken_lines)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    size_t previous = SIZE_MAX;
    const litryn_glyph_geometry_line *was = NULL;
    TRY(number_page(b, p));
    if (v->reused)
    {
        /* Named for the stop where it was taken (take_noted); decided here. */
        ((size_t *)v->reused)[p->input_page] = SIZE_MAX;
    }
    if (taken && !b->verify_take)
    {
        /* Its reuse was named when it was taken. */
        previous = taken_page;
        was = taken_lines;
        ++b->work.taken_pages;
        ++b->work.counted.copied;
        if (b->took)
        {
            TRY(b->took(b->reuse_user, p->input_page, p, lines + p->first_line));
        }
    }
    else if (b->reuse)
    {
        TRY(b->reuse(b->reuse_user, p->input_page, p, lines + p->first_line, &previous, &was));
        REQUIRE(previous == SIZE_MAX || was || !p->line_count);
    }
    if (previous != SIZE_MAX)
    {
        for (size_t k = 0; k < p->line_count; ++k)
        {
            litryn_glyph_geometry_line *l = &lines[p->first_line + k];
            REQUIRE(was[k].cluster_count == l->cluster_count);
            l->glyph_count = was[k].glyph_count;
        }
        REQUIRE(v->reused);
        ((size_t *)v->reused)[p->input_page] = previous;
        ++b->work.reused_pages;
        b->work.counted.copied += taken ? 0 : 1;
        b->decided_clusters += p->cluster_count;
        return LITRYN_OK;
    }
    b->decided_clusters += p->cluster_count;
    return LITRYN_OK;
}

/* A decided page numbered after the pages before it: a page taken from an earlier one keeps that
 * one's glyph counts, and a built page's lines have theirs from their runs (walk_runs). */
static litryn_result fill_page(builder *b, litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    p->first_cluster = v->cluster_count;
    p->first_glyph = v->glyph_count;
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        litryn_glyph_geometry_line *l = &lines[li];
        REQUIRE(l->cluster_count <= b->result->cluster_capacity - v->cluster_count &&
                l->glyph_count <= b->result->glyph_capacity - v->glyph_count);
        l->first_cluster = v->cluster_count;
        l->first_glyph = v->glyph_count;
        v->cluster_count += l->cluster_count;
        v->glyph_count += l->glyph_count;
    }
    p->cluster_count = v->cluster_count - p->first_cluster;
    p->glyph_count = v->glyph_count - p->first_glyph;
    return LITRYN_OK;
}

/* A decided page left pending (litryn_glyph_geometry_view.built_pages): it names no earlier page
 * or line, though what it takes is held
 * (litryn_glyph_geometry_result.pending_reused) for its completion. */
static void pend_decided(builder *b, const litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    if (!litryn_glyph_geometry_page_placed(v, p->input_page))
    {
        return; /* Left undecided. */
    }
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    size_t *reused = (size_t *)v->reused;
    const bool kept = reused && reused[p->input_page] != SIZE_MAX;
    if (kept)
    {
        r->pending_reused[p->input_page] = reused[p->input_page];
        reused[p->input_page] = SIZE_MAX;
        --b->work.reused_pages;
    }
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        if (kept)
        {
            r->pending_glyphs[li] = lines[li].glyph_count;
        }
        lines[li].glyph_count = 0;
    }
}

/* A page left undecided (leave_undecided), decided as it is to be built: the request's `late`
 * asked, recorded as what a decided pending page takes (pending_reused, pending_glyphs). */
static litryn_result decide_late(const litryn_glyph_geometry_request *q,
                                 litryn_glyph_geometry_result *r,
                                 const litryn_glyph_geometry_page *p)
{
    if (!q->late || !r->pending_reused)
    {
        r->deferred[p->input_page] = PAGE_DECIDED;
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_line *lines = r->view.lines + p->first_line;
    size_t previous = SIZE_MAX;
    const litryn_glyph_geometry_line *was = NULL;
    TRY(q->late(q->reuse_user, p->input_page, p, lines, &previous, &was));
    REQUIRE(previous == SIZE_MAX || was || !p->line_count);
    if (previous != SIZE_MAX)
    {
        for (size_t k = 0; k < p->line_count; ++k)
        {
            REQUIRE(was[k].cluster_count == lines[k].cluster_count);
            r->pending_glyphs[p->first_line + k] = was[k].glyph_count;
        }
        r->pending_reused[p->input_page] = previous;
    }
    r->deferred[p->input_page] = PAGE_DECIDED;
    return LITRYN_OK;
}

/* A pending page named again what it takes from an earlier result, to be built. */
static void unpend(litryn_glyph_geometry_result *r, const litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_view *v = &r->view;
    if (!r->pending_reused)
    {
        return;
    }
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    if (v->reused)
    {
        ((size_t *)v->reused)[p->input_page] = r->pending_reused[p->input_page];
    }
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        lines[li].glyph_count =
            r->pending_glyphs[li] != SIZE_MAX ? r->pending_glyphs[li] : lines[li].glyph_count;
    }
}

/* The reverse of unpend, where a completion fails. */
static void repend(litryn_glyph_geometry_result *r, const litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_view *v = &r->view;
    if (!r->pending_reused)
    {
        return;
    }
    if (v->reused)
    {
        ((size_t *)v->reused)[p->input_page] = SIZE_MAX;
    }
}

static void release_pending(litryn_glyph_geometry_result *r)
{
    litryn_deallocate(r->allocator, r->pending_reused,
                      r->pending_reused ? r->view.page_count * sizeof(size_t) : 0,
                      _Alignof(size_t));
    litryn_deallocate(r->allocator, r->pending_glyphs,
                      r->pending_glyphs ? r->view.line_count * sizeof(size_t) : 0,
                      _Alignof(size_t));
    r->pending_reused = NULL;
    r->pending_glyphs = NULL;
}

/* A built page after pages a completion built, its glyphs numbered after theirs: its lines' first
 * glyphs move, its records held where they are. */
static void renumber_page(builder *b, litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    const size_t moved_to = v->glyph_count;
    const size_t moved_from = p->first_glyph;
    p->first_glyph = moved_to;
    for (size_t li = p->first_line; moved_to != moved_from && li < p->first_line + p->line_count;
         ++li)
    {
        /* Its runs' records are relative to the line: they move with it. */
        litryn_glyph_geometry_line *l = &lines[li];
        l->first_glyph = l->first_glyph - moved_from + moved_to;
    }
    v->cluster_count += p->cluster_count;
    v->glyph_count += p->glyph_count;
}

/* A pending page numbered after the pages before it: its clusters counted, no glyph. */
static litryn_result pend_page(builder *b, litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    p->first_cluster = v->cluster_count;
    p->first_glyph = v->glyph_count;
    if (!litryn_glyph_geometry_page_placed(v, p->input_page))
    {
        REQUIRE(range(p->first_cluster, p->cluster_count, b->result->cluster_capacity));
        v->cluster_count += p->cluster_count;
        return LITRYN_OK;
    }
    for (size_t li = p->first_line; li < p->first_line + p->line_count; ++li)
    {
        litryn_glyph_geometry_line *l = &lines[li];
        REQUIRE(l->cluster_count <= b->result->cluster_capacity - v->cluster_count);
        l->first_cluster = v->cluster_count;
        l->first_glyph = v->glyph_count;
        l->glyph_count = 0;
        v->cluster_count += l->cluster_count;
    }
    p->cluster_count = v->cluster_count - p->first_cluster;
    p->glyph_count = 0;
    return LITRYN_OK;
}

/* What take named for a page, kept for its decision; the earlier page is named in the view's reuse
 * while the stop is found, which reads it. */
static litryn_result take_noted(builder *b, const litryn_glyph_geometry_page *p, const page_take *t)
{
    TRY(litryn_vector_append(&b->takes, t, 1));
    litryn_glyph_geometry_view *v = &b->result->view;
    if (v->reused)
    {
        ((size_t *)v->reused)[p->input_page] = t->page;
    }
    return LITRYN_OK;
}

/* Where the build stops (builder.stop), found once take was asked of every page and before any
 * page's reuse is: pages [0, built_pages) are built but the pending ones. */
static litryn_result find_stop(builder *b)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    v->built_pages = v->page_count;
    if (!b->stop)
    {
        return LITRYN_OK;
    }
    v->built_pages = 0; /* None while the stop is decided. */
    litryn_glyph_geometry_result *r = b->result;
    bool *pending = NULL;
    TRY(allocate(r->allocator, v->page_count, sizeof(bool), _Alignof(bool), (void **)&pending));
    if (pending)
    {
        memset(pending, 0, v->page_count * sizeof(bool));
    }
    size_t built = v->page_count;
    litryn_result stopped = b->stop(b->stop_user, v, &built, pending);
    stopped =
        stopped == LITRYN_OK && built > v->page_count ? LITRYN_ERROR_INVALID_ARGUMENT : stopped;
    size_t holes = 0;
    for (size_t pi = 0; stopped == LITRYN_OK && pending && pi < built; ++pi)
    {
        holes += pending[pi];
    }
    if (stopped != LITRYN_OK || !holes)
    {
        litryn_deallocate(r->allocator, pending, v->page_count * sizeof(bool), _Alignof(bool));
        pending = NULL;
        TRY(stopped);
    }
    v->pending = pending;
    v->built_pages = built;
    return LITRYN_OK;
}

/* A page left pending undecided: numbered as a decided page is, its reuse not asked but the
 * request's defer told (litryn_glyph_geometry_request.defer); litryn_glyph_geometry_complete
 * asks it when it builds the page. */
static litryn_result defer_page(builder *b, litryn_glyph_geometry_page *p)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    TRY(number_page(b, p));
    if (v->reused)
    {
        ((size_t *)v->reused)[p->input_page] = SIZE_MAX; /* Named for the stop alone. */
    }
    TRY(leave_undecided(r, p, PAGE_DEFERRED));
    TRY(b->defer(b->reuse_user, p->input_page, p,
                 litryn_glyph_geometry_page_placed(v, p->input_page) ? v->lines + p->first_line
                                                                     : NULL));
    b->decided_clusters += p->cluster_count;
    return LITRYN_OK;
}

/* A paragraph boundary in the flow's line order. Empty paragraphs share a boundary.
 * Block layout adds spacing but keeps the line geometry's paragraph and line numbers. */
static size_t paragraph_boundary(builder *b, size_t paragraph)
{
    return paragraph == b->geometry.paragraph_count
               ? b->geometry.line_count
               : litryn_line_geometry_read_paragraph(b->geometry_reader, paragraph).first_line;
}

/* The pages holding lines of paragraphs [first, end) placed. */
static litryn_result place_paragraphs(builder *b, size_t first, size_t end)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    REQUIRE(first <= end && end <= b->geometry.paragraph_count);
    size_t line = paragraph_boundary(b, first);
    const size_t past = paragraph_boundary(b, end);
    while (line < past)
    {
        const litryn_glyph_placed_range *r = litryn_glyph_geometry_placed(v, line);
        if (!r)
        {
            break; /* Overset, as is every line after it. */
        }
        TRY(place_page(b, r->page));
        line = r->composition + r->count;
    }
    return LITRYN_OK;
}

/* The lines the request reads beside built page pi's (litryn_glyph_geometry_places.together)
 * placed. */
static litryn_result place_together(builder *b, size_t pi)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    if (!v->unplaced || !b->places.together)
    {
        return LITRYN_OK;
    }
    const litryn_glyph_geometry_page *p = &v->pages[pi];
    for (const litryn_glyph_placed_range *r = page_ranges(b, p); range_of(b, p, r); ++r)
    {
        /* A paragraph between its first and its last stands on it whole. */
        const size_t edges[2] = {
            litryn_line_compose_line_at(&b->composed, r->composition).paragraph,
            litryn_line_compose_line_at(&b->composed, r->composition + r->count - 1).paragraph};
        for (size_t k = 0; k < (edges[0] == edges[1] ? 1u : 2u); ++k)
        {
            size_t first = edges[k];
            size_t end = edges[k];
            TRY(b->places.together(b->places.user, edges[k], &first, &end));
            REQUIRE(first == end || (first <= edges[k] && end > edges[k]));
            TRY(first < end ? place_paragraphs(b, first, end) : LITRYN_OK);
        }
    }
    return LITRYN_OK;
}

/* The lines the request reads wherever they stand placed, and those before an overset line. */
static litryn_result place_anywhere(builder *b)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    if (!v->unplaced)
    {
        return LITRYN_OK;
    }
    for (size_t at = 0; b->places.anywhere && at < b->geometry.paragraph_count; ++at)
    {
        const size_t from = at;
        TRY(b->places.anywhere(b->places.user, from, &at));
        if (at >= b->geometry.paragraph_count)
        {
            break;
        }
        REQUIRE(at >= from);
        TRY(place_paragraphs(b, at, at + 1));
    }
    return v->line_count && v->line_count < b->composed.line_count
               ? place_page(b, v->placed[v->placed_count - 1].page)
               : LITRYN_OK;
}

/* Every page asked of take: with the request's defer, the stop found from the takes, then each page
 * in order placed, where it is not yet, and its reuse decided if it is built, else left pending
 * undecided (defer_page); without it, every page's reuse decided in order, then the stop found
 * from those decisions. */
static litryn_result decide_pages(builder *b)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_page *pages = (litryn_glyph_geometry_page *)v->pages;
    const page_take *takes = b->takes.data;
    REQUIRE(b->takes.length == v->page_count);
    if (!b->defer)
    {
        for (size_t pi = 0; pi < v->page_count; ++pi)
        {
            const page_take *t = &takes[pi];
            TRY(decide_page(b, &pages[pi], t->taken, t->page, t->lines));
        }
        return find_stop(b);
    }
    TRY(find_stop(b));
    for (size_t pi = 0; pi < v->page_count; ++pi)
    {
        const page_take *t = &takes[pi];
        if (!litryn_glyph_geometry_built(v, pi))
        {
            TRY(defer_page(b, &pages[pi]));
            continue;
        }
        TRY(litryn_glyph_geometry_page_placed(v, pi) ? LITRYN_OK : settle_page(b, &pages[pi], t));
        TRY(decide_page(b, &pages[pi], t->taken, t->page, t->lines));
    }
    for (size_t pi = 0; v->unplaced && pi < v->built_pages; ++pi)
    {
        TRY(litryn_glyph_geometry_built(v, pi) ? place_together(b, pi) : LITRYN_OK);
    }
    return place_anywhere(b);
}

/* The records held for the lines being built, given back. */
static void release_records(litryn_glyph_geometry_result *r)
{
    litryn_deallocate(r->allocator, r->clusters, r->clusters_held * sizeof(*r->clusters),
                      _Alignof(litryn_glyph_geometry_cluster));
    litryn_deallocate(r->allocator, r->glyphs, r->glyphs_held * sizeof(*r->glyphs),
                      _Alignof(litryn_glyph_geometry_glyph));
    litryn_deallocate(r->allocator, r->turns, r->turns ? r->glyphs_held * sizeof(*r->turns) : 0,
                      _Alignof(litryn_glyph_turn));
    r->clusters = NULL;
    r->glyphs = NULL;
    r->turns = NULL;
    r->clusters_held = r->glyphs_held = 0;
}

/* The runs of the result, run_count of them, released from `from` on. */
static void release_runs(litryn_glyph_geometry_result *r, size_t from)
{
    for (size_t i = from; i < r->view.run_count; ++i)
    {
        litryn_glyph_run_release(r->runs[i].run);
    }
    r->view.run_count = from < r->view.run_count ? from : r->view.run_count;
}

/* Where the records of composition lines [first, first + count) count their source clusters and
 * glyphs from: the least cluster and glyph of those lines, read from them alone, so a run of the
 * same lines elsewhere in a later composition counts from that one's (zero for lines holding
 * none). */
static void run_bases(const builder *b, size_t first, size_t count, litryn_glyph_run_use *use)
{
    *use = (litryn_glyph_run_use){.source_cluster = SIZE_MAX, .source_glyph = SIZE_MAX};
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_line_compose_line l = litryn_line_compose_line_at(&b->composed, first + k);
        for (size_t ri = l.first_run; ri < l.first_run + l.run_count; ++ri)
        {
            const litryn_line_compose_run_ref at = litryn_line_compose_run_at(&b->composed, ri);
            use->source_cluster =
                at.first_cluster < use->source_cluster ? at.first_cluster : use->source_cluster;
            use->source_glyph =
                at.first_glyph < use->source_glyph ? at.first_glyph : use->source_glyph;
        }
    }
    use->source_cluster = use->source_cluster == SIZE_MAX ? 0 : use->source_cluster;
    use->source_glyph = use->source_glyph == SIZE_MAX ? 0 : use->source_glyph;
}

/* The origin of a composition line (litryn_line_origin). */
static litryn_line_origin line_origin(const builder *b, size_t line)
{
    return litryn_line_compose_line_at(&b->composed, line).origin;
}

/* The range composition line `line` stands in, the last one read while it holds it; NULL for a
 * line placed nowhere. */
static const litryn_glyph_placed_range *range_at(builder *b, size_t line)
{
    const litryn_glyph_placed_range *r = b->at_range;
    if (!r || line - r->composition >= r->count)
    {
        r = litryn_glyph_geometry_placed(&b->result->view, line);
        b->at_range = r ? r : b->at_range;
    }
    return r;
}

/* The line placed from composition line `line`, SIZE_MAX for none. */
static size_t line_of(builder *b, size_t line)
{
    const litryn_glyph_placed_range *r = range_at(b, line);
    return r ? r->line + (line - r->composition) : SIZE_MAX;
}

/* Room for the records of composition lines [first, first + count), emitted together and numbered
 * from zero. */
static litryn_result hold_room(builder *b, size_t first, size_t count)
{
    litryn_glyph_geometry_result *r = b->result;
    size_t clusters = 0;
    size_t glyphs = 0;
    for (size_t line = first; line < first + count; ++line)
    {
        TRY(litryn_glyph_inputs_read(&b->inputs, line, NULL));
        const litryn_line_compose_line l = litryn_line_compose_line_at(&b->composed, line);
        REQUIRE(l.visual_cluster_count <= r->cluster_capacity - clusters);
        clusters += l.visual_cluster_count;
        glyphs += line_glyph_bound(b, &l);
    }
    b->cluster_at = b->glyph_at = b->emit_clusters = b->emit_glyphs = 0;
    if (clusters <= r->clusters_held && glyphs <= r->glyphs_held)
    {
        /* An upright glyph's turn is zero: none is left from the run made before. */
        if (r->turns && glyphs)
        {
            memset(r->turns, 0, glyphs * sizeof(*r->turns));
        }
        return LITRYN_OK;
    }
    clusters = clusters > r->clusters_held ? clusters : r->clusters_held;
    glyphs = glyphs > r->glyphs_held ? glyphs : r->glyphs_held;
    release_records(r);
    void *storage = NULL;
    /* Each record whole as it is built; a held glyph past those emitted is never read. */
    litryn_result s =
        allocate_records(r->allocator, clusters, sizeof(litryn_glyph_geometry_cluster),
                         _Alignof(litryn_glyph_geometry_cluster), true, &storage);
    r->clusters = storage;
    storage = NULL;
    s = s == LITRYN_OK ? allocate_records(r->allocator, glyphs, sizeof(litryn_glyph_geometry_glyph),
                                          _Alignof(litryn_glyph_geometry_glyph), true, &storage)
                       : s;
    r->glyphs = storage;
    storage = NULL;
    /* A path frame's glyphs are turned, and a turned table cell's (cell_turns); every other
     * upright. */
    s = s == LITRYN_OK && b->turned ? allocate(r->allocator, glyphs, sizeof(litryn_glyph_turn),
                                               _Alignof(litryn_glyph_turn), &storage)
                                    : s;
    r->turns = storage;
    r->clusters_held = clusters;
    r->glyphs_held = glyphs;
    if (s != LITRYN_OK)
    {
        release_records(r);
    }
    return s;
}

/* A run of composition lines [first, first + count), each placed and emitted, numbered `id`: a
 * line on a page whose runs hold records takes its glyph count from it. */
static litryn_result emit_run(builder *b, size_t first, size_t count, litryn_u64 id,
                              litryn_glyph_run **out)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)r->view.lines;
    REQUIRE(count && count <= LITRYN_GLYPH_RUN_LINES);
    for (size_t k = 0; k < count; ++k)
    {
        /* A run reaching a pending page is made whole: that page's lines are placed. */
        const litryn_glyph_placed_range *at = range_at(b, first + k);
        REQUIRE(at);
        TRY(place_page(b, at->page));
    }
    TRY(hold_room(b, first, count));
    litryn_glyph_run_input in[LITRYN_GLYPH_RUN_LINES];
    litryn_glyph_run_use use;
    run_bases(b, first, count, &use);
    for (size_t k = 0; k < count; ++k)
    {
        const size_t li = line_of(b, first + k);
        REQUIRE(li != SIZE_MAX);
        const litryn_glyph_geometry_line *l = &lines[li];
        const size_t cluster_base = b->emit_clusters;
        const size_t glyph_base = b->emit_glyphs;
        size_t glyphs = 0;
        TRY(emit_line(b, li, &glyphs));
        ++b->work.counted.made;
        in[k] = (litryn_glyph_run_input){
            .place = {.page = l->page,
                      .line = li,
                      .first_cluster = cluster_base,
                      .first_glyph = glyph_base,
                      .inline_origin = l->inline_origin,
                      .baseline = l->baseline,
                      .source_cluster = use.source_cluster,
                      .source_glyph = use.source_glyph},
            .clusters = r->clusters && l->cluster_count ? r->clusters + r->line_clusters[li] : NULL,
            .cluster_count = l->cluster_count,
            .glyphs = r->glyphs && glyphs ? r->glyphs + r->line_glyphs[li] : NULL,
            .glyph_count = glyphs,
            .turns = r->turns ? r->turns + r->line_glyphs[li] : NULL};
    }
    b->run_scratch.allocator = r->allocator;
    TRY(litryn_glyph_run_make(r->run_allocator, NULL, in, count, r->turns != NULL, &b->run_scratch,
                              out));
    (*out)->id = id;
    for (size_t k = 0; k < count; ++k)
    {
        litryn_glyph_geometry_line *l = &lines[in[k].place.line];
        l->glyph_count = b->records_page[l->page] ? in[k].glyph_count : l->glyph_count;
    }
    return LITRYN_OK;
}

/* How a chunk of the runs holds its run: by reference. */
static void run_hold(void *user, const void *record)
{
    (void)user;
    litryn_glyph_run_retain((litryn_glyph_run *)(void *)record);
}

static void run_drop(void *user, const void *record)
{
    (void)user;
    litryn_glyph_run_release((litryn_glyph_run *)(void *)record);
}

static const litryn_driver_records run_records = {.hold = run_hold, .drop = run_drop};

/* What a run's records read of where its lines stand: where a drop cap on its first line stands
 * (cap_place), *reads false when none does. */
static litryn_result run_reads(builder *b, size_t first, size_t count, litryn_layout_unit value[2],
                               bool *reads)
{
    *reads = false;
    value[0] = value[1] = 0;
    for (size_t line = first; b->cap_count && line < first + count && !*reads; ++line)
    {
        const litryn_glyph_placed_range *at = range_at(b, line);
        REQUIRE(at);
        TRY(cap_place(b, line, at->page, reads, &value[0], &value[1]));
    }
    return LITRYN_OK;
}

/* A run's first composition line and its id (run_read). */
typedef struct run_start
{
    litryn_u64 identity;
    size_t line;
} run_start;

static int by_start(const void *x, const void *y)
{
    const run_start *a = x;
    const run_start *c = y;
    return (a->identity > c->identity) - (a->identity < c->identity);
}

/* The stage's read: what the whole run `name` reads now (run_reads), unknown where it stands
 * whole nowhere. Its lines are found by the first line of each run, listed once a walk. */
static litryn_result run_read(void *user, litryn_u64 name, const unsigned char **value,
                              size_t *length, bool *known)
{
    builder *b = user;
    const litryn_glyph_geometry_view *v = &b->result->view;
    *known = false;
    if (!b->starts_known)
    {
        litryn_vector_clear(&b->run_starts);
        for (size_t line = 0; line < v->line_count; ++line)
        {
            const run_start at = {.identity = litryn_glyph_run_start(&b->composed, line),
                                  .line = line};
            if (at.identity)
            {
                TRY(litryn_vector_append(&b->run_starts, &at, 1));
            }
        }
        if (b->run_starts.length > 1)
        {
            qsort(b->run_starts.data, b->run_starts.length, sizeof(run_start), by_start);
        }
        b->starts_known = true;
    }
    const run_start key = {.identity = name};
    const run_start *at =
        b->run_starts.length
            ? bsearch(&key, b->run_starts.data, b->run_starts.length, sizeof(run_start), by_start)
            : NULL;
    size_t count;
    if (!at || litryn_glyph_whole_run(&b->composed, v, at->line, &count) != name)
    {
        return LITRYN_OK;
    }
    bool reads;
    TRY(run_reads(b, at->line, count, b->read_value, &reads));
    *known = reads;
    *value = (const unsigned char *)b->read_value;
    *length = sizeof(b->read_value);
    return LITRYN_OK;
}

static void run_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const litryn_glyph_run *r = chunk->record;
    *shape = r ? r->shape : 0;
}

static litryn_result run_equal(void *user, const litryn_driver_chunk *made,
                               const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    const litryn_glyph_run *x = made->record;
    const litryn_glyph_run *y = candidate->record;
    *equal = x && y ? litryn_glyph_run_equal(x, y) : !x && !y;
    return LITRYN_OK;
}

static int by_id(const void *x, const void *y)
{
    const litryn_u64 a = *(const litryn_u64 *)x;
    const litryn_u64 c = *(const litryn_u64 *)y;
    return (a > c) - (a < c);
}

/* Whether the first walk makes the run named identity again. */
static bool changing(const builder *b, litryn_u64 identity, size_t position)
{
    size_t lo = 0;
    size_t hi = b->position_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (b->positions[mid] == position)
        {
            return true;
        }
        if (b->positions[mid] < position)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return b->changing_count &&
           bsearch(&identity, b->changing, b->changing_count, sizeof(litryn_u64), by_id);
}

/* A replacement can move a whole run within it or from an earlier
 * replacement in this walk. Keep the record when
 * every origin stands once in order and the run reads no placement.
 * An extra line continuing an origin over a break still needs a make. */
static litryn_result retain_run(builder *b, litryn_driver_build *build,
                                const litryn_driver_chunk *prior, size_t line, size_t count,
                                bool *retained)
{
    *retained = false;
    if (!prior->record || prior->read_count || prior->count[0] != count)
    {
        return LITRYN_OK;
    }
    const litryn_line_origin o = line_origin(b, line);
    litryn_u32 start;
    litryn_u32 finish;
    litryn_line_origin_run(o.lines, o.index, &start, &finish);
    bool reads = false;
    litryn_layout_unit value[2];
    TRY(run_reads(b, line, count, value, &reads));
    if (reads || count != finish - start)
    {
        return LITRYN_OK;
    }
    if (b->verify_runs)
    {
        litryn_glyph_run *check = NULL;
        TRY(emit_run(b, line, count, 0, &check));
        const bool same = litryn_glyph_run_equal(check, prior->record);
        litryn_glyph_run_release(check);
        REQUIRE(same);
    }
    TRY(litryn_driver_build_retain(build, prior));
    *retained = true;
    return LITRYN_OK;
}

/* The stage's make: the chunks standing now where chunks [at, *end) of the walked sequence stood,
 * from the line its bases give, to the line starting a run that sequence holds as a later chunk
 * (*end raised to it) or the last line. A run some earlier chunk of the walk holds cannot stand
 * here too: *made false. A chunk holds its run when one of its lines stands on a page whose runs
 * hold records (records_page), or, made for the oracle, when the chunk it checks holds one. */
static litryn_result run_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                              unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    builder *b = user;
    (void)prefix;
    const litryn_glyph_geometry_view *v = &b->result->view;
    const litryn_driver_sequence *walked = b->walked;
    const size_t chunks = walked ? litryn_driver_sequence_count(walked) : 0;
    litryn_driver_chunk next = {.identity = 0};
    if (*end < chunks)
    {
        TRY(litryn_driver_sequence_chunk(walked, *end, &next));
    }
    bool checked_record = false;
    if (why & LITRYN_DRIVER_VERIFY)
    {
        litryn_driver_chunk checked;
        TRY(litryn_driver_sequence_chunk(walked, at, &checked));
        checked_record = checked.record != NULL;
        if (checked_record && bases[0] >= v->line_count)
        {
            /* Overset now: no line of it stands anywhere for its records to be made from. */
            *made = true;
            TRY(litryn_driver_build_chunk(build, checked.identity, checked.count, NULL));
            return litryn_driver_build_record(build, checked.record);
        }
    }
    /* A walk of a sequence of these same lines (use_runs) makes again just the chunks it
     * names, ending where the next one starts. */
    size_t stop_line = SIZE_MAX;
    if (b->same_lines && *end < chunks)
    {
        litryn_driver_chunk first;
        TRY(litryn_driver_sequence_chunk(walked, at, &first));
        stop_line = bases[0] + (next.base[0] - first.base[0]);
    }
    const bool walking = walked && !(why & LITRYN_DRIVER_VERIFY);
    litryn_driver_cursor cursor = {0};
    *made = true;
    for (size_t line = bases[0]; line < b->composed.line_count && line < stop_line;)
    {
        if ((why & LITRYN_DRIVER_VERIFY) && line > bases[0])
        {
            return LITRYN_OK; /* The one chunk checked. */
        }
        size_t count;
        const litryn_u64 identity = litryn_glyph_chunk_at(&b->composed, v, line, &count);
        if (identity && identity == next.identity && !(why & LITRYN_DRIVER_VERIFY))
        {
            return LITRYN_OK;
        }
        /* The same old chunk answers whether to stop, whether a record can
         * be taken inside the range and whether a new run needs a fresh id. */
        litryn_driver_chunk prior;
        const bool found =
            walking && litryn_driver_cursor_read_unique(walked, &cursor, identity, &prior);
        const size_t held = found && (prior.index < at || prior.index >= *end) &&
                                    !changing(b, identity, prior.index)
                                ? prior.index
                                : SIZE_MAX;
        if (held != SIZE_MAX && held >= *end)
        {
            *end = held;
            return LITRYN_OK;
        }
        if (held != SIZE_MAX && held < at)
        {
            *made = false;
            return LITRYN_OK;
        }
        const size_t counts[LITRYN_DRIVER_SPACES] = {count};
        TRY(litryn_driver_build_chunk(build, identity, counts, NULL));
        bool records = checked_record;
        for (size_t k = 0; !(why & LITRYN_DRIVER_VERIFY) && k < count && !records; ++k)
        {
            const litryn_glyph_placed_range *stood = range_at(b, line + k);
            records = stood && b->records_page[stood->page];
        }
        /* A deferred chunk keeps just its identity and line count. Claim
         * that occurrence directly, with the same checks as a held run. */
        const bool available = found && prior.index < *end &&
                               (prior.index >= at || litryn_driver_build_displaced(build, &prior));
        if (!records && available && !prior.record && !prior.id && !prior.read_count &&
            prior.count[0] == count)
        {
            TRY(litryn_driver_build_retain(build, &prior));
        }
        if (records)
        {
            bool retained = false;
            if (available)
            {
                TRY(retain_run(b, build, &prior, line, count, &retained));
            }
            if (retained)
            {
                line += count;
                continue;
            }
            /* A run made the first time is named by its origin; one made again, or of lines
             * without one, takes a new id. */
            litryn_u64 id = identity;
            const bool known =
                walking && walked == b->last_runs
                    ? found
                    : identity && b->first_walk && b->last_runs &&
                          litryn_driver_sequence_named(b->last_runs, identity) != SIZE_MAX;
            if (!identity || !b->first_walk || known)
            {
                TRY(litryn_record_id_take(b->result->ids, &id));
            }
            litryn_glyph_run *run = NULL;
            TRY(emit_run(b, line, count, (why & LITRYN_DRIVER_VERIFY) ? 0 : id, &run));
            const litryn_result s = litryn_driver_build_record(build, run);
            litryn_glyph_run_release(run); /* The build holds it now, or it is gone. */
            TRY(s);
            if (id && !(why & LITRYN_DRIVER_VERIFY))
            {
                TRY(litryn_driver_build_id(build, id));
            }
            bool reads;
            litryn_layout_unit value[2];
            TRY(run_reads(b, line, count, value, &reads));
            if (reads && identity)
            {
                TRY(litryn_driver_build_read(build, identity, 0, value, sizeof(value)));
            }
        }
        line += count;
    }
    /* Past the last line: every later chunk of the walked sequence is replaced. */
    *end = stop_line == SIZE_MAX && !(why & LITRYN_DRIVER_VERIFY) && chunks > *end ? chunks : *end;
    return LITRYN_OK;
}

static litryn_driver_stage runs_stage(builder *b)
{
    return (litryn_driver_stage){.user = b,
                                 .read = run_read,
                                 .make = run_make,
                                 .shape = run_shape,
                                 .equal = run_equal,
                                 .verify = b->verify_runs};
}

/* Every chunk of the runs made, from the first line. */
static litryn_result make_runs(builder *b, litryn_driver_sequence **out)
{
    litryn_driver_build build;
    TRY(litryn_driver_build_init_records(&build, b->result->run_allocator, 0, NULL, &run_records,
                                         NULL));
    const litryn_driver_sequence *walked = b->walked;
    b->walked = NULL;
    size_t end = 0;
    bool made = false;
    const size_t bases[LITRYN_DRIVER_SPACES] = {0};
    litryn_result s = run_make(b, &build, 0, &end, LITRYN_DRIVER_NAMED, NULL, bases, &made);
    b->walked = walked;
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, out) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

/* A walk of `last` for the chunks `change` names; NULL in *out where it could not be made alone.
 * Its work counted. */
static litryn_result walk(builder *b, const litryn_driver_sequence *last,
                          const litryn_vector *change, litryn_driver_sequence **out)
{
    const litryn_driver_change named = {.identities = change->data,
                                        .count = change->length,
                                        .positions = b->positions,
                                        .position_count = b->position_count};
    const litryn_driver_stage stage = runs_stage(b);
    litryn_driver_report report;
    b->walked = last;
    b->starts_known = false;
    litryn_result s = litryn_driver_walk(b->result->allocator, last, &named, &stage, &report, out);
    b->walked = NULL;
    TRY(s);
    litryn_driver_report_count(&report, &b->work.counted);
    b->work.runs_made += report.made;
    b->work.runs_taken += report.taken;
    b->work.runs_backdated += report.backdated;
    return LITRYN_OK;
}

/* The old run at the first line replaced, including when no new line stands there.
 * The driver walks from this run to the first kept origin or the end of the sequence. */
static litryn_u64 replaced_run(const builder *b, size_t line, litryn_u64 before)
{
    const size_t at = litryn_driver_sequence_find(b->last_runs, 0, line);
    litryn_driver_chunk stood;
    if (at < litryn_driver_sequence_count(b->last_runs) &&
        litryn_driver_sequence_chunk(b->last_runs, at, &stood) == LITRYN_OK && stood.identity &&
        stood.base[0] <= line && line - stood.base[0] < stood.count[0])
    {
        return stood.identity;
    }
    return before;
}

/* When two surviving origins become adjacent, the old chunks between them were
 * removed. Name just the first one: run_make consumes the interval to the next origin.
 * A missing right neighbour at the end of the sequence has the same rule. */
static litryn_result removed_runs(builder *b, litryn_vector *change, size_t left, size_t right)
{
    if (left != SIZE_MAX && right != SIZE_MAX && left + 1 < right)
    {
        litryn_driver_chunk first;
        TRY(litryn_driver_sequence_chunk(b->last_runs, left + 1, &first));
        if (first.identity)
        {
            TRY(litryn_vector_append(change, &first.identity, 1));
        }
    }
    return LITRYN_OK;
}

/* Near the composition's patch (request.changed_lines), what the walk of the last runs makes
 * again: the runs of no origin (id 0); the runs of the lines just before and just after the
 * patch's lines where the patch's lines continue them (a run whole outside the patch is
 * its lines as they were, and is taken); and inside the patch, before each run the last sequence
 * does not hold, the run before it there, or for the patch's first such run the last sequence's
 * run that stood at its first line, so the walk makes from each until it meets a run the last
 * sequence holds (run_make), the runs the patch removed replaced. A run inside the patch that the
 * last sequence holds is taken: its lines' origins prove them the lines it was made of. A line far
 * from the patch turned or upright now that was not is not seen here: the sequence then does not
 * stand and the change is found over every line (change_whole). With no patch, every line is the
 * patch's. */
static litryn_result change_near(builder *b, litryn_vector *change)
{
    const size_t composed = b->composed.line_count;
    const size_t after = b->changed_lines.start + b->changed_lines.length;
    const size_t from = b->changed_lines.start < composed ? b->changed_lines.start : composed;
    const size_t to = after < composed ? after : composed;
    const litryn_u64 zero = 0;
    TRY(litryn_vector_append(change, &zero, 1));
    /* A run the placed lines end within is whole no more: its lines are anonymous. */
    const size_t placed = b->result->view.line_count;
    if (placed && placed < composed)
    {
        const litryn_u64 cut = litryn_line_origin_run_id(line_origin(b, placed));
        TRY(cut && cut == litryn_line_origin_run_id(line_origin(b, placed - 1))
                ? litryn_vector_append(change, &cut, 1)
                : LITRYN_OK);
    }
    if (!from)
    {
        const litryn_u64 first = replaced_run(b, from, 0);
        TRY(first ? litryn_vector_append(change, &first, 1) : LITRYN_OK);
    }
    const size_t end = to < composed ? to + 1 : composed;
    litryn_u64 previous = 0;
    bool previous_inside = false;
    const bool removed = b->changed_lines.start < b->changed_lines.end &&
                         b->changed_lines.length < b->changed_lines.end - b->changed_lines.start;
    size_t left = SIZE_MAX;
    for (size_t line = from ? from - 1 : 0; line < end; ++line)
    {
        ++b->work.counted.compared;
        const litryn_u64 id = litryn_line_origin_run_id(line_origin(b, line));
        if (!id || id == previous)
        {
            left = id ? left : SIZE_MAX;
            previous = id;
            previous_inside = previous_inside || (line >= from && line < to);
            continue;
        }
        /* A run's lines follow one another: on to its last line where that line is the run's. */
        const litryn_line_origin o = line_origin(b, line);
        litryn_u32 run_first;
        litryn_u32 run_end;
        litryn_line_origin_run(o.lines, o.index, &run_first, &run_end);
        const size_t last = line + (run_end - o.index) - 1;
        size_t skip = line;
        if (last > line && last < end)
        {
            const litryn_line_origin z = line_origin(b, last);
            skip = litryn_line_origin_run_id(z) == id && z.index == run_end - 1 ? last - 1 : line;
        }
        const size_t held = removed || (line >= from && line < to)
                                ? litryn_driver_sequence_named(b->last_runs, id)
                                : SIZE_MAX;
        if (removed)
        {
            TRY(removed_runs(b, change, left, held));
            left = held;
        }
        /* Inside the patch a run the last sequence holds keeps its lines (their origins prove
         * them the lines it holds): only the run before a new one is made again, and the walk
         * makes on from there until it meets a run held. */
        if (line < from ? last >= from : line >= to ? run_first < o.index : false)
        {
            TRY(litryn_vector_append(change, &id, 1));
        }
        else if (line >= from && line < to && held == SIZE_MAX)
        {
            /* The patch's first new run starts the walk where the last sequence's named run
             * stood at its line (the lines before the patch are those the last sequence holds);
             * where none of its own did, from the run before it, as every later new run does. */
            const litryn_u64 start = previous_inside ? previous : replaced_run(b, line, previous);
            TRY(start ? litryn_vector_append(change, &start, 1) : LITRYN_OK);
        }
        previous = id;
        previous_inside = line >= from && line < to;
        line = skip;
    }
    if (to == composed && removed)
    {
        TRY(removed_runs(b, change, left, litryn_driver_sequence_count(b->last_runs)));
    }
    return LITRYN_OK;
}

/* Over every line, what the walk of the last runs makes again: the runs of no origin (id 0), the
 * runs these lines no longer hold, those before a run they followed (with the run before them),
 * those continued over more or fewer breaks or composed again (the patch), and the run before
 * each run these lines hold that the last do not (made from there on). */
static litryn_result change_whole(builder *b, litryn_vector *change)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    const litryn_u64 zero = 0;
    litryn_driver_reader reader = {0};
    /* Whole runs have unique origins. Follow the previous sequence in order,
     * marking old positions directly so a move needs no sort of identities. */
    litryn_driver_cursor cursor = {0};
    const size_t chunks = litryn_driver_sequence_count(b->last_runs);
    void *marks = NULL;
    TRY(allocate(b->result->allocator, chunks, sizeof(size_t), _Alignof(size_t), &marks));
    size_t *through = marks;
    size_t previous_index = SIZE_MAX;
    litryn_result s = litryn_vector_append(change, &zero, 1);
    litryn_u64 previous = 0;
    size_t last_named = 0;
    bool any_named = false;
    for (size_t line = 0, count = 0; s == LITRYN_OK && line < b->composed.line_count; line += count)
    {
        const litryn_u64 id = litryn_glyph_chunk_at(&b->composed, v, line, &count);
        ++b->work.counted.compared;
        const litryn_u64 before = previous;
        previous = id;
        if (!id)
        {
            /* The change already names all anonymous chunks. Where a new
             * one opens a gap, start at the old chunk just after the left
             * anchor. It may already be named for removal. At the end,
             * include the anchor itself so there is a chunk to remake. */
            const size_t left = previous_index;
            previous_index = SIZE_MAX;
            if (chunks && (!line || left != SIZE_MAX))
            {
                const size_t at = !line ? 0 : left + 1 < chunks ? left + 1 : left;
                litryn_u64 old;
                s = litryn_driver_identity_at(b->last_runs, &reader, at, &old);
                if (s == LITRYN_OK && old)
                {
                    s = litryn_vector_append(change, &old, 1);
                }
            }
            continue;
        }
        litryn_driver_chunk was;
        const size_t named =
            chunks && litryn_driver_cursor_read_unique(b->last_runs, &cursor, id, &was) ? was.index
                                                                                        : SIZE_MAX;
        previous_index = named;
        if (named != SIZE_MAX)
        {
            /* The two sides of a transposition form one replacement. Keep
             * their records by identity inside it. Store the end of each
             * crossed interval at its start and merge them in the walk below. */
            if (any_named && named <= last_named)
            {
                through[named] = last_named + 1;
                continue;
            }
            through[named] = named + 1;
        }
        bool composed = false;
        for (size_t k = line; named != SIZE_MAX && k < line + count && !composed; ++k)
        {
            composed =
                k >= b->changed_lines.start && k - b->changed_lines.start < b->changed_lines.length;
        }
        if (s == LITRYN_OK && named != SIZE_MAX && (was.count[0] != count || composed))
        {
            /* Composed again, or continued over more or fewer breaks: made again. */
            s = litryn_vector_append(change, &id, 1);
        }
        if (s != LITRYN_OK || named != SIZE_MAX)
        {
            any_named = any_named || named != SIZE_MAX;
            last_named = named != SIZE_MAX ? named : last_named;
            continue;
        }
        litryn_u64 first = 0;
        if (!line && litryn_driver_sequence_count(b->last_runs))
        {
            s = litryn_driver_identity_at(b->last_runs, &reader, 0, &first);
        }
        const litryn_u64 from = line ? before : first;
        s = s == LITRYN_OK && from ? litryn_vector_append(change, &from, 1) : s;
    }
    size_t past = 0;
    for (size_t k = 0; s == LITRYN_OK && k < chunks; ++k)
    {
        ++b->work.counted.compared;
        if (through[k] > k + 1 && through[k] > past)
        {
            past = through[k];
        }
        if (through[k] && k >= past)
        {
            continue;
        }
        /* Compact the old positions in place. Sending their identities
         * would make the driver search its index for the same positions. */
        through[b->position_count++] = k;
    }
    b->positions = through;
    return s;
}

/* The composition lines whose pages need run records, a stretch at a time: ranges that follow one
 * another there share one cursor, so a run crossing a page break is visited once. */
typedef struct record_lines
{
    size_t range, first, end;
} record_lines;

static bool next_record_lines(const builder *b, record_lines *span)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    span->first = span->end;
    for (; span->range < v->placed_count; ++span->range)
    {
        const litryn_glyph_placed_range *r =
            &v->placed[v->placed_order ? v->placed_order[span->range] : span->range];
        if (!b->records_page[r->page])
        {
            if (span->first != span->end)
            {
                break;
            }
            continue;
        }
        if (span->first == span->end)
        {
            span->first = r->composition;
        }
        span->end = r->composition + r->count;
    }
    return span->first != span->end;
}

static litryn_result begin_runs(builder *b, const litryn_driver_sequence *s, size_t line,
                                litryn_driver_cursor *cursor)
{
    ++b->work.run_seeks;
    return litryn_driver_cursor_begin(s, litryn_driver_sequence_find(s, 0, line), cursor);
}

/* Whether a sequence stands for the lines: as many as composed, and each chunk holding a line of a
 * page whose runs hold records a whole run of the composition's origins known by its id, or of
 * lines starting none, holding its run. */
static litryn_result runs_stand(builder *b, const litryn_driver_sequence *s, bool *stands)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    size_t totals[LITRYN_DRIVER_SPACES];
    litryn_driver_sequence_totals(s, totals);
    *stands = totals[0] == b->composed.line_count;
    record_lines span = {0};
    while (*stands && next_record_lines(b, &span))
    {
        litryn_driver_cursor c;
        TRY(begin_runs(b, s, span.first, &c));
        litryn_driver_chunk chunk;
        for (; *stands && litryn_driver_cursor_chunk(&c, &chunk) && chunk.base[0] < span.end;
             litryn_driver_cursor_next(&c))
        {
            size_t count = 0;
            const litryn_u64 id = litryn_glyph_whole_run(&b->composed, v, chunk.base[0], &count);
            *stands = chunk.count[0] && chunk.identity == id && (!id || count == chunk.count[0]);
        }
    }
    return LITRYN_OK;
}

/* The chunks of `s` holding a line of a page whose runs hold records but holding no run: each
 * one's identity appended to `names`, zero once for those known by zero. */
static litryn_result recordless(builder *b, const litryn_driver_sequence *s, litryn_vector *names)
{
    size_t last = SIZE_MAX;
    bool zero = false;
    record_lines span = {0};
    while (next_record_lines(b, &span))
    {
        litryn_driver_cursor c;
        TRY(begin_runs(b, s, span.first, &c));
        litryn_driver_chunk chunk;
        for (; litryn_driver_cursor_chunk(&c, &chunk) && chunk.base[0] < span.end;
             litryn_driver_cursor_next(&c))
        {
            if (!chunk.record && chunk.index != last && (chunk.identity || !zero))
            {
                last = chunk.index;
                zero = zero || !chunk.identity;
                TRY(litryn_vector_append(names, &chunk.identity, 1));
            }
        }
    }
    return LITRYN_OK;
}

/* The previous sequence may still hold this origin even when the run's
 * records had to be rebuilt. A stored plan can also carry a hint from a
 * much earlier build. Try that only if its own origin is absent.
 * Neither lookup proves the display records are equal. */
static size_t candidate_line(builder *b, size_t line, litryn_driver_cursor *cursor,
                             const litryn_driver_chunk *prior, bool named)
{
    litryn_line_origin was = line_origin(b, line);
    litryn_driver_chunk other;
    /* The caller already looked up a named chunk for the whole run. */
    if (!named && litryn_driver_cursor_read_unique(b->last_runs, cursor,
                                                   litryn_line_origin_run_id(was), &other))
    {
        prior = &other;
    }
    if (!prior)
    {
        was = (litryn_line_origin){
            .making = was.kept_making, .index = was.kept_index, .lines = was.kept_lines};
        if (!litryn_driver_cursor_read_unique(b->last_runs, cursor, litryn_line_origin_run_id(was),
                                              &other))
        {
            return SIZE_MAX;
        }
        prior = &other;
    }
    litryn_u32 first;
    litryn_u32 end;
    litryn_line_origin_run(was.lines, was.index, &first, &end);
    if (prior->count[0] != end - first)
    {
        ++b->work.kept_lines_unnamed;
        return SIZE_MAX;
    }
    return prior->base[0] + (was.index - first);
}

/* Run `run` used by composition lines [first, first + count): appended to the view's runs (*use its
 * index), held, its records counting from those lines' least cluster and glyph (run_bases). */
static litryn_result add_use(builder *b, size_t first, size_t count, const litryn_glyph_run *run,
                             litryn_u32 *use)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    REQUIRE(v->run_count < UINT32_MAX);
    if (v->run_count == r->run_capacity)
    {
        const size_t capacity = r->run_capacity ? 2 * r->run_capacity : 16;
        REQUIRE(capacity <= SIZE_MAX / sizeof(*r->runs));
        litryn_glyph_run_use *runs = NULL;
        TRY(litryn_allocate(r->allocator, capacity * sizeof(*runs), _Alignof(litryn_glyph_run_use),
                            (void **)&runs));
        if (v->run_count)
        {
            memcpy(runs, r->runs, v->run_count * sizeof(*runs));
        }
        litryn_deallocate(r->allocator, r->runs, r->run_capacity * sizeof(*runs),
                          _Alignof(litryn_glyph_run_use));
        r->runs = runs;
        r->run_capacity = capacity;
        v->runs = runs;
    }
    litryn_glyph_run_use u;
    run_bases(b, first, count, &u);
    u.run = (litryn_glyph_run *)(void *)run;
    litryn_glyph_run_retain(u.run);
    r->runs[v->run_count] = u;
    *use = (litryn_u32)v->run_count++;
    return LITRYN_OK;
}

/* The runs of `*s` holding the lines of the pages whose runs hold records (records_page) made
 * where they hold none (a second walk naming them), then each such line given its run
 * (line_runs, the view's runs) and glyph count, and its line in the last result where its run was
 * taken from it or its origin names a candidate (taken_lines). */
static litryn_result use_runs(builder *b, litryn_driver_sequence **s)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    litryn_glyph_geometry_line *lines = (litryn_glyph_geometry_line *)v->lines;
    litryn_vector names;
    TRY(litryn_vector_init(&names, r->allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    litryn_result status = recordless(b, *s, &names);
    if (status == LITRYN_OK && names.length)
    {
        litryn_driver_sequence *named = NULL;
        b->same_lines = true;
        status = walk(b, *s, &names, &named);
        b->same_lines = false;
        b->work.runs_named += names.length;
        status = status == LITRYN_OK && !named ? LITRYN_ERROR_INVALID_ARGUMENT : status;
        if (status == LITRYN_OK)
        {
            litryn_driver_sequence_drop(*s);
            *s = named;
        }
    }
    litryn_vector_destroy(&names);
    TRY(status);
    litryn_driver_cursor prior = {0};
    record_lines span = {0};
    while (next_record_lines(b, &span))
    {
        litryn_driver_cursor c;
        TRY(begin_runs(b, *s, span.first, &c));
        litryn_driver_chunk chunk;
        for (; litryn_driver_cursor_chunk(&c, &chunk) && chunk.base[0] < span.end;
             litryn_driver_cursor_next(&c))
        {
            const litryn_glyph_run *run = chunk.record;
            REQUIRE(run && run->line_count == chunk.count[0]);
            /* Its use: the one a line of it already holds, else a new one. */
            litryn_u32 use = UINT32_MAX;
            for (size_t k = 0; k < chunk.count[0] && use == UINT32_MAX; ++k)
            {
                const size_t li = line_of(b, chunk.base[0] + k);
                REQUIRE(li != SIZE_MAX);
                use = r->line_runs[li].run;
            }
            if (use == UINT32_MAX)
            {
                TRY(add_use(b, chunk.base[0], chunk.count[0], run, &use));
            }
            litryn_driver_chunk last;
            const bool found = r->taken_lines && litryn_driver_cursor_read_unique(
                                                     b->last_runs, &prior, chunk.identity, &last);
            const size_t was = found && last.record == run ? last.base[0] : SIZE_MAX;
            const size_t from = chunk.base[0] > span.first ? chunk.base[0] : span.first;
            const size_t to = chunk.base[0] + chunk.count[0] < span.end
                                  ? chunk.base[0] + chunk.count[0]
                                  : span.end;
            for (size_t line = from; line < to; ++line)
            {
                const size_t k = line - chunk.base[0];
                const size_t li = line_of(b, line);
                r->line_runs[li] = (litryn_glyph_line_run){.run = use, .line = (litryn_u32)k};
                REQUIRE(run->lines[k].cluster_count == lines[li].cluster_count);
                lines[li].glyph_count = run->lines[k].glyph_count;
                if (r->taken_lines)
                {
                    r->taken_lines[li] = was != SIZE_MAX
                                             ? was + k
                                             : candidate_line(b, line, &prior, found ? &last : NULL,
                                                              chunk.identity != 0);
                    r->runs_taken[li] = was != SIZE_MAX;
                }
            }
        }
    }
    return LITRYN_OK;
}

/* The last runs walked with the change `find` finds: *out the sequence when it stands for the
 * lines (runs_stand), else NULL. Verify's refusal of a run taken counts as not standing: the
 * change found over every line is verified again. */
static litryn_result walk_changed(builder *b, litryn_result (*find)(builder *, litryn_vector *),
                                  litryn_driver_sequence **out)
{
    *out = NULL;
    litryn_vector change;
    TRY(litryn_vector_init(&change, b->result->allocator, sizeof(litryn_u64),
                           _Alignof(litryn_u64)));
    litryn_driver_sequence *s = NULL;
    litryn_result status = find(b, &change);
    if (status == LITRYN_OK)
    {
        qsort(change.data, change.length, sizeof(litryn_u64), by_id);
        b->changing = change.data;
        b->changing_count = change.length;
        status = walk(b, b->last_runs, &change, &s);
        b->changing = NULL;
        b->changing_count = 0;
    }
    if (b->positions)
    {
        litryn_deallocate(b->result->allocator, b->positions,
                          litryn_driver_sequence_count(b->last_runs) * sizeof(size_t),
                          _Alignof(size_t));
        b->positions = NULL;
        b->position_count = 0;
    }
    litryn_vector_destroy(&change);
    if (status == LITRYN_ERROR_INVALID_ARGUMENT && b->verify_runs && find == change_near)
    {
        return LITRYN_OK;
    }
    TRY(status);
    bool stands = false;
    status = s ? runs_stand(b, s, &stands) : LITRYN_OK;
    if (status != LITRYN_OK || !stands)
    {
        litryn_driver_sequence_drop(s);
        return status;
    }
    *out = s;
    return LITRYN_OK;
}

/* The runs of every line (litryn_glyph_geometry_request.runs): walked from the request's, or
 * made, and given to the lines of the pages built. A walk whose sequence does not stand for the
 * lines (runs_stand) is made whole again, counted (runs_redone). */
static litryn_result walk_runs(builder *b)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    TRY(allocate(r->allocator, v->page_count, sizeof(bool), _Alignof(bool),
                 (void **)&b->records_page));
    for (size_t pi = 0; pi < v->page_count; ++pi)
    {
        b->records_page[pi] =
            litryn_glyph_geometry_built(v, pi) && (!v->reused || v->reused[pi] == SIZE_MAX);
    }
    if (b->last_runs)
    {
        TRY(allocate(r->allocator, v->line_count, sizeof(size_t), _Alignof(size_t),
                     (void **)&r->taken_lines));
        for (size_t li = 0; li < v->line_count; ++li)
        {
            r->taken_lines[li] = SIZE_MAX;
        }
        v->taken_lines = r->taken_lines;
        TRY(allocate(r->allocator, v->line_count, sizeof(bool), _Alignof(bool),
                     (void **)&r->runs_taken));
        if (v->line_count) /* None allocated for none. */
        {
            memset(r->runs_taken, 0, v->line_count * sizeof(bool));
        }
        v->runs_taken = r->runs_taken;
    }
    litryn_driver_sequence *s = NULL;
    b->first_walk = true;
    if (b->last_runs && litryn_driver_sequence_count(b->last_runs))
    {
        /* Near the patch; else over every line, counted; else made whole, counted. A walk of no
         * runs has none to take: the runs are made. */
        TRY(walk_changed(b, change_near, &s));
        if (!s)
        {
            ++b->work.runs_rederived;
            TRY(walk_changed(b, change_whole, &s));
        }
        b->work.runs_redone += !s;
        if (!s && b->verify_runs)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Verify proves a walk always stands. */
        }
    }
    if (!s)
    {
        TRY(make_runs(b, &s));
    }
    b->first_walk = false;
    litryn_result status = use_runs(b, &s);
    /* Verify proves every run's id its own: no two lines of the composition share an origin. */
    for (size_t i = 0; status == LITRYN_OK && b->verify_runs && i < litryn_driver_sequence_count(s);
         ++i)
    {
        litryn_driver_chunk c;
        status = litryn_driver_sequence_chunk(s, i, &c);
        if (status == LITRYN_OK && c.identity && litryn_driver_sequence_named(s, c.identity) != i)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_driver_sequence_drop(s);
        return status;
    }
    r->sequence = s;
    return LITRYN_OK;
}

/* Every page decided: the runs walked (walk_runs), then every page numbered in order, those past
 * the stop left pending. */
static litryn_result fill_pages(builder *b)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    litryn_glyph_geometry_page *pages = (litryn_glyph_geometry_page *)v->pages;
    litryn_glyph_geometry_result *r = b->result;
    if ((v->built_pages < v->page_count || v->pending) && v->reused)
    {
        TRY(allocate(r->allocator, v->page_count, sizeof(size_t), _Alignof(size_t),
                     (void **)&r->pending_reused));
        litryn_result s = allocate(r->allocator, v->line_count, sizeof(size_t), _Alignof(size_t),
                                   (void **)&r->pending_glyphs);
        if (s != LITRYN_OK)
        {
            release_pending(r);
            return s;
        }
        for (size_t i = 0; i < v->page_count; ++i)
        {
            r->pending_reused[i] = SIZE_MAX;
        }
        for (size_t i = 0; i < v->line_count; ++i)
        {
            r->pending_glyphs[i] = SIZE_MAX;
        }
    }
    for (size_t pi = 0; pi < v->page_count; ++pi)
    {
        if (!litryn_glyph_geometry_built(v, pi))
        {
            pend_decided(b, &pages[pi]);
        }
    }
    TRY(walk_runs(b));
    release_records(r);
    litryn_glyph_run_scratch_release(&b->run_scratch);
    for (size_t pi = 0; pi < v->page_count; ++pi)
    {
        TRY(litryn_glyph_geometry_built(v, pi) ? fill_page(b, &pages[pi])
                                               : pend_page(b, &pages[pi]));
    }
    return LITRYN_OK;
}

/* A line's records in the layers its geometry is made from, each checked to be of that line. */
typedef struct line_inputs
{
    litryn_line_geometry_line geometry;
    litryn_line_geometry_paragraph paragraph;
    litryn_line_compose_line composed;
    const litryn_paragraph_record *record;
    size_t ordinal; /* The line's place in its paragraph. */
    bool marker;    /* A list's marker, which takes no extent. */
} line_inputs;

static litryn_result read_inputs(builder *b, size_t line, line_inputs *out)
{
    line_inputs in = {.geometry = litryn_line_geometry_line_at(b->geometry_reader, line),
                      .composed = litryn_line_compose_read_line(&b->inputs.composition, line)};
    const size_t paragraph = in.geometry.paragraph;
    /* Block layout adds spacing to these very lines. Its paragraph and input indices come directly
     * from this geometry. Verify the projection separately when checking the placement against the
     * full build. */
    REQUIRE(in.geometry.input_line == line && paragraph < b->geometry.paragraph_count &&
            paragraph < b->blocks->paragraph_count);
    in.paragraph = litryn_line_geometry_read_paragraph(b->geometry_reader, paragraph);
    REQUIRE(in.paragraph.input_paragraph == in.composed.paragraph &&
            in.paragraph.first_line <= line &&
            line - in.paragraph.first_line < in.paragraph.line_count);
    if (b->verify_take)
    {
        const litryn_block_layout_line bl = litryn_block_layout_line_at(b->blocks, line);
        REQUIRE(bl.input_line == line && bl.paragraph == paragraph &&
                litryn_block_layout_paragraph_at(b->blocks, paragraph).input_paragraph ==
                    in.paragraph.input_paragraph);
    }
    in.ordinal = line - in.paragraph.first_line;
    in.record = record(b, in.composed.paragraph);
    in.marker = (b->record_has & LITRYN_PARAGRAPH_HAS_INDENTS) && in.record->hanging_end;
    *out = in;
    return LITRYN_OK;
}

/* A line's box `width` less what its paragraph's indents, first indent and drop cap take of it. */
static litryn_result line_measure(const builder *b, const line_inputs *in, litryn_layout_unit width,
                                  litryn_layout_unit *out)
{
    const litryn_paragraph_setup *setup = &in->record->setup;
    litryn_layout_unit indent = b->record_has & LITRYN_PARAGRAPH_HAS_INDENTS ? setup->indent : 0;
    if (setup->cell && setup->cell_measure)
    {
        /* A quarter-turned cell's lines are measured at its measure less their indents. */
        TRY(add(setup->cell_measure, indent, &width));
    }
    if (in->composed.paragraph < b->cap_count && in->ordinal && in->ordinal < setup->cap.lines)
    {
        /* A drop cap narrows its next lines (litryn_paragraph_flow.cap_lines). */
        TRY(add(indent, setup->cap.width, &indent));
    }
    if ((b->record_has & LITRYN_PARAGRAPH_HAS_LINE_INDENTS) && !in->marker)
    {
        /* A first indent narrows its paragraph's first line (LANGUAGE §4). */
        TRY(add(indent, in->ordinal ? 0 : setup->line_indents[0], &indent));
        REQUIRE(indent >= 0);
    }
    *out = width > indent ? width - indent : 1;
    return LITRYN_OK;
}

/* A line's advances and protrusions, the same in its geometry, its margins and its tracking. */
static litryn_result check_advance(builder *b, size_t line, const litryn_line_geometry_line *gl)
{
    const litryn_margin_protrusion_line m = litryn_margin_protrusion_line_at(&b->protrusion, line);
    REQUIRE(gl->logical_inline_advance == m.logical_final_advance &&
            gl->optical_inline_advance == m.optical_advance &&
            gl->left_protrusion == m.left_protrusion &&
            gl->right_protrusion == m.right_protrusion &&
            m.logical_final_advance == litryn_tracking_line_at(&b->tracking, line).final_advance &&
            m.left_protrusion >= 0 && m.right_protrusion >= 0);
    int64_t optical;
    TRY(subtract(m.logical_final_advance, m.left_protrusion, &optical));
    TRY(subtract(optical, m.right_protrusion, &optical));
    REQUIRE(optical >= 0 && optical == m.optical_advance);
    return LITRYN_OK;
}

/* Lines [from, end) of a flow that holds none (litryn_publishing_flow_view.lines): each in its
 * column's box, below the line before it there. Such a flow has no lanes, wraps, cells or anchored
 * objects. */
static litryn_result followed_lines(builder *b, size_t from, size_t end)
{
    const litryn_publishing_flow_view *f = &b->flow;
    size_t column = SIZE_MAX;
    litryn_layout_unit previous = 0;
    end = end < f->placed_lines ? end : f->placed_lines;
    for (size_t i = from ? from - 1 : 0; i < end; ++i)
    {
        const litryn_publishing_flow_line line = litryn_publishing_flow_line_at(&b->flow_lines, i);
        REQUIRE(line.column < f->column_count);
        const litryn_publishing_flow_column *c = &f->columns[line.column];
        b->geometry_reader = c->area_of ? &b->blocks->lines : &b->geometry_read;
        line_inputs in;
        TRY(read_inputs(b, i, &in));
        if (i >= from)
        {
            const litryn_publishing_column_box *box = &c->box;
            const litryn_line_geometry_line *gl = &in.geometry;
            const litryn_layout_unit floor = column == line.column ? previous : box->top;
            litryn_layout_unit measure;
            TRY(line_measure(b, &in, box->right - box->left, &measure));
            REQUIRE(i >= c->first_line && i - c->first_line < c->line_count &&
                    (column == line.column) == (i > c->first_line) && !in.record->setup.cell &&
                    !in.record->setup.anchor && !line.lane && !line.wrapped &&
                    line.left == box->left && line.right == box->right && line.top == box->top &&
                    line.bottom == box->bottom && line.required_measure == measure &&
                    in.composed.max_inline_advance == measure);
            /* A column's first line may rise above its top by its frame's first baseline
             * (`first-baseline`), its baseline in it; an area's does not. */
            REQUIRE(gl->block_start >= 0 && gl->baseline >= gl->block_start &&
                    gl->block_end >= gl->baseline &&
                    (line.block_start >= floor ||
                     (!c->area_of && line.block_start < box->top && line.baseline >= box->top)) &&
                    line.baseline - line.block_start == gl->baseline - gl->block_start &&
                    line.block_end - line.baseline == gl->block_end - gl->baseline &&
                    (in.marker ||
                     (line.block_end <= box->bottom && line.block_end - box->top <= c->used)));
            TRY(check_advance(b, i, gl));
        }
        column = line.column;
        previous = in.marker ? line.block_start : line.block_end;
    }
    b->geometry_reader = &b->geometry_read;
    return LITRYN_OK;
}

/* Finite flow has already checked the complete block chain. Recheck the exact
 * placed prefix and lower identities before publishing any page-local geometry: every column's
 * place in the thread, and the boxes and lines of the columns holding lines the flow placed, not
 * taken from the last flow where it checked them (every column's under verify_take). A flow that
 * holds no lines makes each from its column when it is read: those of the paragraphs it placed one
 * by one are checked, the others as it moved them. */
static litryn_result thread_topology(builder *b)
{
    const litryn_publishing_flow_view *f = &b->flow;
    REQUIRE(f->story < b->model.story_count && f->placed_lines <= f->line_count &&
            f->overset == (f->placed_lines < f->line_count) && (!f->column_count || f->columns));
    TRY(litryn_glyph_order_columns(b->result->allocator, &b->model, f, &b->order));
    /* Translate the two placement boundaries once. Looking up the paragraphs of each
     * column's first and last line would search the layout again for every column. */
    size_t from = 0;
    size_t end = f->line_count;
    if (f->taken_paragraphs)
    {
        REQUIRE(f->placed_from <= f->placed_end && f->placed_end <= b->geometry.paragraph_count);
        from = paragraph_boundary(b, f->placed_from);
        end = paragraph_boundary(b, f->placed_end);
    }
    size_t next = 0;
    for (size_t ci = 0; ci < f->column_count; ++ci)
    {
        const litryn_publishing_flow_column *column = &f->columns[ci];
        const litryn_publishing_column_box *box = &column->box;
        REQUIRE(column->first_line == next && range(next, column->line_count, f->placed_lines));
        const bool placed = !column->line_count || (next < end && next + column->line_count > from);
        if (b->verify_take && f->taken_paragraphs && column->line_count)
        {
            const size_t last = next + column->line_count - 1;
            REQUIRE(placed ==
                    (litryn_block_layout_line_at(b->blocks, next).paragraph < f->placed_end &&
                     litryn_block_layout_line_at(b->blocks, last).paragraph >= f->placed_from));
        }
        if (!b->verify_take && !placed)
        {
            next += column->line_count;
            continue;
        }
        /* A band's region (`span`) has the one box its descriptor gives; a column its own. */
        litryn_publishing_column_box expected;
        const litryn_publishing_flow_region *region = &column->region;
        if (region->columns)
        {
            REQUIRE(region->frame == box->frame && region->first_column == box->column);
            TRY(litryn_publishing_region_materialize(
                f->publishing, box->frame, region->first_column, region->columns, region->measure,
                region->from_right, region->top, region->extent, &expected));
        }
        else
        {
            TRY(litryn_publishing_column_materialize(f->publishing, box->frame, box->column,
                                                     &expected));
        }
        /* A footnote area (litryn_publishing_flow_plan.areas) is its column's foot. */
        REQUIRE(!column->area_of || (!region->columns && column->area_of <= ci &&
                                     f->columns[column->area_of - 1].box.frame == box->frame &&
                                     f->columns[column->area_of - 1].box.column == box->column));
        REQUIRE(box->page == expected.page && box->left == expected.left &&
                (column->area_of ? box->right <= expected.right && box->right > box->left
                                 : box->right == expected.right) &&
                (column->area_of ? box->top >= expected.top : box->top == expected.top) &&
                (column->area_of ? box->bottom <= expected.bottom && box->top < box->bottom
                                 : box->bottom == expected.bottom) &&
                column->used >= 0 && column->used <= box->bottom - box->top - column->reserve);
        if (!f->lines)
        {
            next += column->line_count;
            continue;
        }
        litryn_layout_unit previous = box->top;
        /* A column's first line may rise above its top by its frame's first baseline
         * (`first-baseline`, litryn_paragraph_setup.first_metrics, first_floor), its
         * baseline in it. */
        const bool rising = !column->area_of;
        /* A split paragraph's lines in a lane (litryn_publishing_flow_split) run down their lane
         * from its band's top; what follows starts below the band, at `below`. */
        litryn_layout_unit band = INT64_MIN;
        litryn_layout_unit below = box->top;
        /* Text on both sides of a wrap: a wrapped line's row, the band of the
         * line that opened it and the right end of its last stretch, in its paragraph; a later
         * stretch of the row stands within the band, right of it. */
        litryn_layout_unit row_top = INT64_MIN;
        litryn_layout_unit row_bottom = INT64_MIN;
        litryn_layout_unit row_right = INT64_MIN;
        size_t row_paragraph = SIZE_MAX;
        /* A table row's cells each start at its top, no higher than the lowest line before the
         * row (LANGUAGE §8), and what follows a table starts below its lowest line. A cell
         * spanning rows stands beside them: its lines are the floor of the row after its last
         * (each pending its rows still to open), and of what follows the table. A quarter-turned
         * cell's lines stack past its row's end: after its last, the floor is the lowest end. */
        litryn_layout_unit row_floor = box->top;
        litryn_layout_unit lowest = box->top;
        span_below *below_rows = NULL;
        size_t spans = 0;
        bool spanning = false, after_span = false, turned = false;
        for (size_t i = 0; i < column->line_count; ++i, ++next)
        {
            const litryn_publishing_flow_line line_at =
                litryn_publishing_flow_line_at(&b->flow_lines, next);
            const litryn_publishing_flow_line *line = &line_at;
            line_inputs in;
            TRY(read_inputs(b, next, &in));
            const litryn_line_geometry_line *gl = &in.geometry;
            const size_t composed_paragraph = in.composed.paragraph;
            const litryn_paragraph_record *paragraph = in.record;
            const bool marker = in.marker;
            const bool block = paragraph->setup.anchor;
            /* The box it is set in: its column, or its lane within the column. */
            /* A line beside a text wrap has its interval as its box, in no lane. */
            const bool lane =
                !line->wrapped && (line->left != box->left || line->right != box->right ||
                                   line->top != box->top || line->bottom != box->bottom);
            const bool seat = line->wrapped && row_paragraph == composed_paragraph &&
                              line->block_start < previous && line->block_start >= row_top &&
                              line->block_end <= row_bottom && line->left >= row_right;
            REQUIRE(line->left >= box->left && line->right <= box->right &&
                    line->left < line->right && line->top >= box->top &&
                    line->bottom <= box->bottom && line->top <= line->bottom &&
                    (lane || !line->lane) && !(lane && marker));
            /* What follows a band starts below it; a new band starts once the cell it may open
             * has set where its row's cells start (below). */
            if (band != INT64_MIN && (!lane || line->top != band))
            {
                previous = below > previous ? below : previous;
                band = lane ? band : INT64_MIN;
            }
            /* A quarter-turned cell's lines (its cell measure) stack from its row's top unbounded
             * by the column; they set no row's end. */
            const litryn_layout_unit quarter =
                paragraph->setup.cell ? paragraph->setup.cell_measure : 0;
            litryn_layout_unit measure;
            TRY(line_measure(b, &in, line->right - line->left, &measure));
            REQUIRE(line->input_line == next && line->column == ci &&
                    line->required_measure == measure && in.composed.max_inline_advance == measure);
            const unsigned char cell = paragraph->setup.cell;
            const unsigned row_span = cell ? paragraph->setup.row_span : 0;
            const bool opens =
                cell && (!next || litryn_line_compose_line_at(&b->composed, next - 1).paragraph !=
                                      composed_paragraph);
            if (opens && (cell & LITRYN_PUBLISHING_ROW_OPENS))
            {
                /* Spanning cells whose rows are all opened are below; the rest stand beside. */
                for (size_t k = 0; k < spans;)
                {
                    if (!below_rows[k].rows)
                    {
                        lowest = below_rows[k].lowest > lowest ? below_rows[k].lowest : lowest;
                        below_rows[k] = below_rows[--spans];
                        continue;
                    }
                    --below_rows[k++].rows;
                }
                row_floor = after_span || turned || lowest > previous ? lowest : previous;
            }
            if (opens && (cell & LITRYN_PUBLISHING_CELL_OPENS))
            {
                previous = row_floor;
                spanning = row_span > 1;
                if (spanning)
                {
                    const span_below opened = {.lowest = row_floor, .rows = row_span - 1};
                    if (spans == b->spanning.length)
                    {
                        TRY(litryn_vector_append(&b->spanning, &opened, 1));
                    }
                    below_rows = b->spanning.data;
                    below_rows[spans++] = opened;
                }
            }
            if (!cell)
            {
                for (size_t k = 0; k < spans; ++k)
                {
                    lowest = below_rows[k].lowest > lowest ? below_rows[k].lowest : lowest;
                }
                spans = 0;
                spanning = after_span = false;
                previous = turned || lowest > previous ? lowest : previous;
            }
            if (lane && line->top != band)
            {
                band = line->top;
                REQUIRE(band >= previous);
                previous = band;
            }
            REQUIRE(gl->block_start >= 0 && gl->baseline >= gl->block_start &&
                    gl->block_end >= gl->baseline &&
                    (line->block_start >= previous || block || seat ||
                     (rising && line->block_start < box->top && line->baseline >= box->top)) &&
                    line->baseline >= line->block_start && line->block_end >= line->baseline &&
                    (marker || quarter || line->block_end <= box->bottom) &&
                    line->baseline - line->block_start == gl->baseline - gl->block_start &&
                    line->block_end - line->baseline == gl->block_end - gl->baseline &&
                    (marker || quarter || line->block_end - box->top <= column->used));
            TRY(check_advance(b, next, gl));
            /* A marker takes no extent: the next line starts at its position. A lane's lines stay
             * in their band and the next lane starts at its top again. A table's lines leave the
             * lowest end reached, its row's, a cell's band's bottom among them. */
            if (lane)
            {
                REQUIRE(line->block_end <= line->bottom);
                below = line->bottom;
                previous = line->block_end;
                lowest = cell && !spanning && line->bottom > lowest ? line->bottom : lowest;
                /* The next line starts a later lane of this band, at its top; a line in no lane
                 * (lane zero) follows the band even when the band stands at the column's top. */
                const litryn_publishing_flow_line after =
                    i + 1 < column->line_count
                        ? litryn_publishing_flow_line_at(&b->flow_lines, next + 1)
                        : *line;
                if (after.lane && after.lane != line->lane && after.top == band)
                {
                    REQUIRE(after.lane == line->lane + 1);
                    previous = band;
                }
            }
            else if (cell && spanning)
            {
                /* A spanning cell's line: below the rows it spans, not beside them. */
                previous = line->block_end;
                below_rows[spans - 1].lowest = line->block_end > below_rows[spans - 1].lowest
                                                   ? line->block_end
                                                   : below_rows[spans - 1].lowest;
                after_span = true;
            }
            else if (seat)
            {
                row_right = line->right; /* The row's bottom stays what follows' floor. */
            }
            else if (!block)
            {
                if (line->wrapped && !marker)
                {
                    row_top = line->block_start;
                    row_bottom = line->block_end;
                    row_right = line->right;
                    row_paragraph = composed_paragraph;
                }
                else
                {
                    row_paragraph = SIZE_MAX;
                }
                previous = marker ? line->block_start : line->block_end;
                lowest = !marker && !quarter && line->block_end > lowest ? line->block_end : lowest;
                after_span = false;
            }
            turned = quarter != 0;
        }
    }
    REQUIRE(next == f->placed_lines);
    if (!f->lines)
    {
        for (size_t k = 0; !b->verify_take && k < f->placed_run_count; ++k)
        {
            TRY(followed_lines(b, paragraph_boundary(b, f->placed_runs[2 * k]),
                               paragraph_boundary(b, f->placed_runs[2 * k + 1])));
        }
        return b->verify_take ? followed_lines(b, 0, f->line_count) : LITRYN_OK;
    }
    for (; next < f->line_count; ++next)
    {
        const litryn_publishing_flow_line line_at =
            litryn_publishing_flow_line_at(&b->flow_lines, next);
        const litryn_publishing_flow_line *line = &line_at;
        REQUIRE(line->input_line == next && line->column == SIZE_MAX && !line->block_start &&
                !line->baseline && !line->block_end && !line->required_measure && !line->left &&
                !line->top && !line->right && !line->bottom && !line->lane);
    }
    return LITRYN_OK;
}

static size_t column_index(const builder *b, size_t at)
{
    return b->order ? b->order[at].column : at;
}

/* Where the composition's lines stand (litryn_glyph_geometry_view.placed): each flow column's or
 * uniform page's lines a range, in line order. A flow's columns hold its placed lines in
 * composition order (thread_topology), so its ranges in column order are in that order. */
static litryn_result place_ranges(builder *b)
{
    litryn_glyph_geometry_result *r = b->result;
    litryn_glyph_geometry_view *v = &r->view;
    const size_t most = b->threaded ? b->flow.column_count : b->pages.page_count;
    size_t count = 0;
    for (size_t i = 0; i < most; ++i)
    {
        count += (b->threaded ? b->flow.columns[i].line_count : b->pages.pages[i].line_count) != 0;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_glyph_placed_range *ranges = NULL;
    TRY(allocate(r->allocator, count, sizeof(*ranges), _Alignof(litryn_glyph_placed_range),
                 (void **)&ranges));
    v->placed = ranges;
    v->placed_count = count;
    /* Each column's range index, then the ranges in column order. */
    size_t *order = NULL;
    if (b->order)
    {
        TRY(allocate(r->allocator, count, sizeof(*order), _Alignof(size_t), (void **)&order));
        v->placed_order = order;
    }
    size_t *at = NULL;
    TRY(order ? allocate(r->allocator, most, sizeof(*at), _Alignof(size_t), (void **)&at)
              : LITRYN_OK);
    size_t line = 0;
    for (size_t i = 0, k = 0; i < most; ++i)
    {
        const size_t ci = b->threaded ? column_index(b, i) : i;
        const litryn_publishing_flow_column *column = b->threaded ? &b->flow.columns[ci] : NULL;
        const size_t held = column ? column->line_count : b->pages.pages[i].line_count;
        if (at)
        {
            at[ci] = held ? k : SIZE_MAX;
        }
        if (held)
        {
            ranges[k++] = (litryn_glyph_placed_range){
                .composition = column ? column->first_line : b->pages.pages[i].first_line,
                .line = line,
                .count = held,
                .page = column ? column->box.page : i,
                .column = column ? ci : 0};
        }
        line += held;
    }
    for (size_t i = 0, k = 0; at && i < most; ++i)
    {
        if (at[i] != SIZE_MAX)
        {
            order[k++] = at[i];
        }
    }
    litryn_deallocate(r->allocator, at, at ? most * sizeof(*at) : 0, _Alignof(size_t));
    b->work.counted.walked += count;
    return line == v->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Page p's record kept once take was asked of it, its lines written now unless they wait for the
 * stop (litryn_glyph_geometry_view.unplaced). */
static litryn_result add_page(builder *b, litryn_glyph_geometry_page *p, const size_t (*ranges)[2],
                              size_t count)
{
    litryn_glyph_geometry_view *v = &b->result->view;
    page_take t;
    TRY(ask_take(b, p, ranges, count, &t));
    TRY(v->unplaced ? LITRYN_OK : settle_page(b, p, &t));
    TRY(take_noted(b, p, &t));
    ((litryn_glyph_geometry_page *)v->pages)[p->input_page] = *p;
    return LITRYN_OK;
}

/* The flow's pages in order, each holding its frames' columns' lines in paint order. */
static litryn_result thread_pages(builder *b)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    size_t line = 0;
    size_t next = 0;
    for (size_t page = 0; page < b->model.page_count; ++page)
    {
        litryn_glyph_geometry_page p = {.input_page = page, .first_line = line};
        TRY(litryn_layout_from_length(
            litryn_publishing_page_definition_at(b->model.order, page)->paper->height,
            &p.block_extent));
        REQUIRE(p.block_extent > 0);
        b->ranges.length = 0;
        for (; next < b->flow.column_count; ++next)
        {
            const litryn_publishing_flow_column *column = &b->flow.columns[column_index(b, next)];
            if (column->box.page != page)
            {
                break;
            }
            REQUIRE(range(line, column->line_count, v->line_count));
            line += column->line_count;
            if (b->take && column->line_count)
            {
                const size_t held[2] = {column->first_line, column->line_count};
                TRY(litryn_vector_append(&b->ranges, held, 1));
            }
        }
        p.line_count = line - p.first_line;
        p.blank = !p.line_count;
        TRY(add_page(b, &p, (const size_t (*)[2])b->ranges.data, b->ranges.length));
    }
    return line == v->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result uniform_pages(builder *b)
{
    for (size_t pi = 0; pi < b->pages.page_count; ++pi)
    {
        const litryn_pagination_page *in = &b->pages.pages[pi];
        litryn_glyph_geometry_page p = {.input_page = pi,
                                        .first_line = in->first_line,
                                        .line_count = in->line_count,
                                        .block_extent = in->block_extent,
                                        .blank = in->blank,
                                        .overfull = in->overfull};
        const size_t held[1][2] = {{in->first_line, in->line_count}};
        TRY(add_page(b, &p, held, in->line_count ? 1 : 0));
    }
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    const litryn_glyph_geometry_view *v = &b->result->view;
    TRY(b->threaded ? thread_pages(b) : uniform_pages(b));
    TRY(decide_pages(b));
    TRY(fill_pages(b));
    TRY(empty_turns(b));
    b->work.pages = v->page_count;
    b->work.lines = v->line_count;
    b->work.visual_clusters = v->cluster_count;
    b->work.glyphs = v->glyph_count;
    return LITRYN_OK;
}

void litryn_glyph_geometry_destroy(litryn_glyph_geometry_result *r)
{
    if (!r)
    {
        return;
    }
#define FREE(field, count, type) \
    litryn_deallocate(r->allocator, (void *)r->view.field, (count) * sizeof(type), _Alignof(type))
    FREE(pages, r->view.page_count, litryn_glyph_geometry_page);
    FREE(lines, r->view.line_count, litryn_glyph_geometry_line);
    FREE(placed, r->view.placed_count, litryn_glyph_placed_range);
    if (r->view.placed_order)
    {
        FREE(placed_order, r->view.placed_count, size_t);
    }
    if (r->view.reused)
    {
        FREE(reused, r->view.page_count, size_t);
    }
    if (r->view.unplaced)
    {
        FREE(unplaced, r->view.page_count, bool);
    }
    if (r->taken_lines)
    {
        FREE(taken_lines, r->view.line_count, size_t);
    }
    if (r->runs_taken)
    {
        FREE(runs_taken, r->view.line_count, bool);
    }
    if (r->view.empty_turns)
    {
        FREE(empty_turns, r->view.empty_turn_count, litryn_glyph_line_turn);
    }
#undef FREE
    release_records(r);
    release_runs(r, 0);
    litryn_driver_sequence_drop(r->sequence);
    litryn_deallocate(r->allocator, r->runs, r->run_capacity * sizeof(*r->runs),
                      _Alignof(litryn_glyph_run *));
    litryn_deallocate(r->allocator, r->line_runs, r->view.line_count * sizeof(*r->line_runs),
                      _Alignof(litryn_glyph_line_run));
    litryn_deallocate(r->allocator, r->line_clusters, r->view.line_count * sizeof(litryn_u32),
                      _Alignof(litryn_u32));
    litryn_deallocate(r->allocator, r->line_glyphs, r->view.line_count * sizeof(litryn_u32),
                      _Alignof(litryn_u32));
    litryn_deallocate(r->allocator, r->line_path,
                      r->line_path ? r->view.line_count * sizeof(size_t) : 0, _Alignof(size_t));
    litryn_deallocate(r->allocator, r->line_cell,
                      r->line_cell ? r->view.line_count * sizeof(cell_block) : 0,
                      _Alignof(cell_block));
    release_pending(r);
    litryn_deallocate(r->allocator, r->deferred, r->deferred ? r->view.page_count : 0, 1);
    litryn_deallocate(r->allocator, (void *)r->view.pending,
                      r->view.pending ? r->view.page_count * sizeof(bool) : 0, _Alignof(bool));
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_glyph_geometry_result));
}

/* A builder of the request's inputs, nothing retrieved yet. */
static builder builder_of(const litryn_glyph_geometry_request *q)
{
    return (builder){.logical_start = q->logical_start,
                     .record_at = q->record_at,
                     .record_user = q->record_user,
                     .record_has = q->record_at ? q->record_has : 0,
                     .placements = q->placements,
                     .placement_count = q->placement_count,
                     .cap_count = q->record_at ? q->cap_count : 0,
                     .reuse = q->reuse,
                     .take = q->reuse ? q->take : NULL,
                     .check_inputs = !q->reuse || !q->take || q->verify_take,
                     .took = q->reuse && q->take ? q->took : NULL,
                     .defer = q->reuse ? q->defer : NULL,
                     .verify_take = q->verify_take,
                     .reuse_user = q->reuse_user,
                     .stop = q->stop,
                     .stop_user = q->stop_user,
                     .places = q->places,
                     .last_runs = q->runs,
                     .changed_lines = q->runs ? q->changed_lines : (litryn_edit_range){0},
                     .verify_runs = q->verify_runs};
}

const litryn_driver_sequence *litryn_glyph_geometry_runs(const litryn_glyph_geometry_result *r)
{
    return r ? r->sequence : NULL;
}

litryn_result litryn_glyph_geometry_build(litryn_allocator a,
                                          const litryn_glyph_geometry_request *q,
                                          litryn_glyph_geometry_report *out)
{
    if (!q || ((q->pagination != NULL) == (q->flow != NULL)) || !out ||
        !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder b = builder_of(q);
    TRY(retrieve(&b, q));
    TRY(litryn_vector_init(&b.spanning, a, sizeof(span_below), _Alignof(span_below)));
    TRY(litryn_vector_init(&b.ranges, a, 2 * sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&b.takes, a, sizeof(page_take), _Alignof(page_take)));
    TRY(litryn_vector_init(&b.run_starts, a, sizeof(run_start), _Alignof(run_start)));
    TRY(allocate(a, 1, sizeof(*b.result), _Alignof(litryn_glyph_geometry_result),
                 (void **)&b.result));
    b.result->allocator = a;
    b.result->run_allocator = litryn_allocator_is_valid(q->run_allocator) ? q->run_allocator : a;
    b.result->view.pagination = q->pagination;
    b.result->view.flow = q->flow;
    b.result->view.layout = b.threaded ? b.flow.layout : b.pages.layout;
    b.result->view.page_count = b.threaded ? b.model.page_count : b.pages.page_count;
    b.result->view.line_count = b.threaded ? b.flow.placed_lines : b.pages.line_count;
    b.result->cluster_capacity = b.composed.cluster_count;
    b.result->glyph_capacity = b.composed.glyph_count;
    litryn_result status;
#define ALLOCATE(field, count, type, unset) \
    do \
    { \
        void *storage = NULL; \
        status = allocate_records(a, count, sizeof(type), _Alignof(type), unset, &storage); \
        if (status != LITRYN_OK) \
            goto done; \
        b.result->view.field = storage; \
    } while (0)
#define ALLOC(field, count, type) ALLOCATE(field, count, type, false)
    ALLOC(pages, b.result->view.page_count, litryn_glyph_geometry_page);
    /* Each written before it is read: with the page it is placed on. */
    ALLOCATE(lines, b.result->view.line_count, litryn_glyph_geometry_line, true);
    /* Where each line's records are held while its run is made (emit_run), and in which run they
     * are then. */
    status = allocate_records(a, b.result->view.line_count, sizeof(litryn_u32),
                              _Alignof(litryn_u32), true, (void **)&b.result->line_clusters);
    status = status == LITRYN_OK
                 ? allocate_records(a, b.result->view.line_count, sizeof(litryn_u32),
                                    _Alignof(litryn_u32), true, (void **)&b.result->line_glyphs)
                 : status;
    status =
        status == LITRYN_OK
            ? allocate_records(a, b.result->view.line_count, sizeof(litryn_glyph_line_run),
                               _Alignof(litryn_glyph_line_run), true, (void **)&b.result->line_runs)
            : status;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < b.result->view.line_count; ++i)
    {
        b.result->line_clusters[i] = b.result->line_glyphs[i] = UINT32_MAX;
        b.result->line_runs[i] = (litryn_glyph_line_run){.run = UINT32_MAX};
    }
    b.result->view.line_runs = b.result->line_runs;
    b.result->ids = q->ids;
    if (q->reuse)
    {
        ALLOC(reused, b.result->view.page_count, size_t);
        for (size_t i = 0; i < b.result->view.page_count; ++i)
        {
            ((size_t *)b.result->view.reused)[i] = SIZE_MAX;
        }
    }
    const bool turned_cells = b.threaded && (b.record_has & LITRYN_PARAGRAPH_HAS_TURNED_CELL);
    b.turned = b.threaded && (b.flow.chord_count || turned_cells);
    b.result->view.turned = b.turned;
    if (b.take && b.defer && !b.turned)
    {
        ALLOCATE(unplaced, b.result->view.page_count, bool, true);
        if (b.result->view.page_count)
        {
            memset((bool *)b.result->view.unplaced, 1, b.result->view.page_count * sizeof(bool));
        }
    }
    if (turned_cells)
    {
        status = allocate(a, b.result->view.line_count, sizeof(cell_block), _Alignof(cell_block),
                          (void **)&b.line_cell);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (b.line_cell)
        {
            memset(b.line_cell, 0, b.result->view.line_count * sizeof(cell_block));
        }
    }
    if (b.threaded && b.flow.chord_count)
    {
        status = allocate(a, b.result->view.line_count, sizeof(size_t), _Alignof(size_t),
                          (void **)&b.line_path);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        for (size_t i = 0; i < b.result->view.line_count; ++i)
        {
            b.line_path[i] = SIZE_MAX;
        }
    }
#undef ALLOC
#undef ALLOCATE
    status = topology(&b);
    status = status == LITRYN_OK && b.threaded ? thread_topology(&b) : status;
    status = status == LITRYN_OK ? place_ranges(&b) : status;
    status = status == LITRYN_OK ? build(&b) : status;
    if (status == LITRYN_OK && b.too_wide)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK &&
        (b.result->view.built_pages < b.result->view.page_count || b.result->view.pending))
    {
        b.result->line_path = b.line_path;
        b.result->line_cell = b.line_cell;
        b.result->turned = b.turned;
        b.line_path = NULL;
        b.line_cell = NULL;
    }
done:
    litryn_deallocate(a, b.line_cell,
                      b.result && b.line_cell ? b.result->view.line_count * sizeof(cell_block) : 0,
                      _Alignof(cell_block));
    litryn_deallocate(a, b.line_path, b.result ? b.result->view.line_count * sizeof(size_t) : 0,
                      _Alignof(size_t));
    if (b.order)
    {
        litryn_deallocate(a, b.order, b.flow.column_count * sizeof(*b.order),
                          _Alignof(litryn_glyph_column_position));
    }
    litryn_deallocate(a, b.facts, b.fact_capacity * sizeof(*b.facts), _Alignof(cluster_fact));
    litryn_vector_destroy(&b.spanning);
    litryn_vector_destroy(&b.ranges);
    litryn_vector_destroy(&b.takes);
    litryn_vector_destroy(&b.run_starts);
    litryn_deallocate(a, b.records_page, b.records_page ? b.result->view.page_count : 0,
                      _Alignof(bool));
    litryn_glyph_run_scratch_release(&b.run_scratch);
    if (status != LITRYN_OK)
    {
        litryn_glyph_geometry_destroy(b.result);
        return status;
    }
    *out = (litryn_glyph_geometry_report){.result = b.result, .work = b.work};
    return LITRYN_OK;
}

litryn_result litryn_glyph_geometry_complete(const litryn_glyph_geometry_request *q,
                                             litryn_glyph_geometry_result *r, size_t pages,
                                             const bool *kept)
{
    if (!q || !r || (q->pagination != NULL) == (q->flow != NULL) ||
        q->pagination != r->view.pagination || q->flow != r->view.flow)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_glyph_geometry_view *v = &r->view;
    const size_t to = pages < v->page_count ? pages : v->page_count;
    /* Page pi is built now: pending, before `to` and not kept pending. */
#define BUILDS(pi) (!litryn_glyph_geometry_built(v, (pi)) && (pi) < to && !(kept && kept[(pi)]))
    size_t from = 0;
    while (from < to && !BUILDS(from))
    {
        ++from;
    }
    if (from == to)
    {
        return LITRYN_OK;
    }
    builder b = builder_of(q);
    b.reuse = NULL;
    b.take = NULL;
    b.stop = NULL;
    /* The runs walked are the result's: the request's earlier ones may be gone. */
    b.last_runs = NULL;
    TRY(retrieve(&b, q));
    REQUIRE((b.threaded ? b.model.page_count : b.pages.page_count) == v->page_count &&
            (b.threaded ? b.flow.placed_lines : b.pages.line_count) == v->line_count &&
            b.composed.cluster_count == r->cluster_capacity &&
            b.composed.glyph_count == r->glyph_capacity && r->sequence);
    b.result = r;
    r->ids = q->ids;
    b.line_path = r->line_path;
    b.line_cell = r->line_cell;
    b.turned = r->turned;
    TRY(topology(&b));
    litryn_glyph_geometry_page *page = (litryn_glyph_geometry_page *)v->pages;
    litryn_glyph_geometry_line *line = (litryn_glyph_geometry_line *)v->lines;
    for (size_t pi = from; pi < to; ++pi)
    {
        if (BUILDS(pi))
        {
            TRY(place_page(&b, pi));
            TRY(r->deferred && r->deferred[pi] ? decide_late(q, r, &page[pi]) : LITRYN_OK);
            TRY(place_together(&b, pi));
        }
    }
    /* The pages as they stand, for a failure to put back, their lines' glyph numbers with them. */
    const size_t first_line = page[from].first_line;
    const size_t page_span = v->page_count - from;
    const size_t counts[2] = {v->cluster_count, v->glyph_count};
    const size_t runs_before = v->run_count;
    litryn_glyph_geometry_page *saved_pages = NULL;
    litryn_driver_sequence *runs = r->sequence;
    litryn_driver_sequence_hold(runs);
    litryn_result s =
        litryn_vector_init(&b.spanning, r->allocator, sizeof(span_below), _Alignof(span_below));
    s = s == LITRYN_OK ? litryn_vector_init(&b.run_starts, r->allocator, sizeof(run_start),
                                            _Alignof(run_start))
                       : s;
    s = s == LITRYN_OK ? allocate(r->allocator, page_span, sizeof(*saved_pages),
                                  _Alignof(litryn_glyph_geometry_page), (void **)&saved_pages)
                       : s;
    s = s == LITRYN_OK ? allocate(r->allocator, v->page_count, sizeof(bool), _Alignof(bool),
                                  (void **)&b.records_page)
                       : s;
    if (s == LITRYN_OK)
    {
        if (page_span)
        {
            memcpy(saved_pages, page + from, page_span * sizeof(*saved_pages));
        }
        for (size_t pi = 0; pi < v->page_count; ++pi)
        {
            if (BUILDS(pi))
            {
                unpend(r, &page[pi]);
            }
            /* Only the pages built now are given runs: the others hold theirs. */
            b.records_page[pi] = BUILDS(pi) && (!v->reused || v->reused[pi] == SIZE_MAX);
        }
        s = use_runs(&b, &runs);
        release_records(r);
        litryn_glyph_run_scratch_release(&b.run_scratch);
        v->cluster_count = page[from].first_cluster;
        v->glyph_count = page[from].first_glyph;
        for (size_t pi = from; s == LITRYN_OK && pi < v->page_count; ++pi)
        {
            if (litryn_glyph_geometry_built(v, pi))
            {
                renumber_page(&b, &page[pi]);
                continue;
            }
            s = BUILDS(pi) ? fill_page(&b, &page[pi]) : pend_page(&b, &page[pi]);
        }
        s = s == LITRYN_OK && b.too_wide ? LITRYN_ERROR_LIMIT : s;
        bool *now = (bool *)v->pending;
        if (s == LITRYN_OK && !now && kept)
        {
            /* Pages kept pending before the old stop: flags of their own. */
            s = allocate(r->allocator, v->page_count, sizeof(bool), _Alignof(bool), (void **)&now);
            if (s == LITRYN_OK && now)
            {
                memset(now, 0, v->page_count * sizeof(bool));
            }
        }
        if (s == LITRYN_OK)
        {
            const size_t built = to > v->built_pages ? to : v->built_pages;
            size_t holes = 0;
            for (size_t pi = 0; now && pi < built; ++pi)
            {
                /* Pending: kept so before `to`, else as it was. */
                now[pi] = pi < to ? !litryn_glyph_geometry_built(v, pi) && kept && kept[pi]
                                  : !litryn_glyph_geometry_built(v, pi);
                holes += now[pi];
            }
            v->built_pages = built;
            v->pending = now;
            if (v->pending && !holes)
            {
                litryn_deallocate(r->allocator, (void *)v->pending, v->page_count * sizeof(bool),
                                  _Alignof(bool));
                v->pending = NULL;
            }
            if (v->built_pages == v->page_count && !v->pending)
            {
                /* Every page built: what pending pages were built from is released. */
                litryn_deallocate(r->allocator, r->line_path,
                                  r->line_path ? v->line_count * sizeof(size_t) : 0,
                                  _Alignof(size_t));
                litryn_deallocate(r->allocator, r->line_cell,
                                  r->line_cell ? v->line_count * sizeof(cell_block) : 0,
                                  _Alignof(cell_block));
                r->line_path = NULL;
                r->line_cell = NULL;
                release_pending(r);
            }
            litryn_driver_sequence_drop(r->sequence);
            r->sequence = runs;
            runs = NULL;
        }
        else
        {
            if (now != v->pending)
            {
                litryn_deallocate(r->allocator, now, now ? v->page_count * sizeof(bool) : 0,
                                  _Alignof(bool));
            }
            for (size_t pi = from; pi < to; ++pi)
            {
                if (BUILDS(pi))
                {
                    repend(r, &page[pi]);
                }
            }
            /* The lines given runs here hold none again. */
            for (size_t li = first_line; li < v->line_count; ++li)
            {
                r->line_runs[li] =
                    r->line_runs[li].run >= runs_before && r->line_runs[li].run != UINT32_MAX
                        ? (litryn_glyph_line_run){.run = UINT32_MAX}
                        : r->line_runs[li];
            }
            release_runs(r, runs_before);
            for (size_t pi = from; pi < v->page_count; ++pi)
            {
                const litryn_glyph_geometry_page *was = &saved_pages[pi - from];
                const bool built = litryn_glyph_geometry_built(v, pi);
                for (size_t li = was->first_line; litryn_glyph_geometry_page_placed(v, pi) &&
                                                  li < was->first_line + was->line_count;
                     ++li)
                {
                    line[li].first_glyph =
                        was->first_glyph +
                        (built ? line[li].first_glyph - page[pi].first_glyph : 0);
                    line[li].glyph_count = built ? line[li].glyph_count : 0;
                }
                page[pi] = *was;
            }
            v->cluster_count = counts[0];
            v->glyph_count = counts[1];
        }
    }
    litryn_driver_sequence_drop(runs);
    litryn_deallocate(r->allocator, saved_pages, page_span * sizeof(*saved_pages),
                      _Alignof(litryn_glyph_geometry_page));
    litryn_deallocate(r->allocator, b.records_page, b.records_page ? v->page_count : 0,
                      _Alignof(bool));
    litryn_deallocate(r->allocator, b.facts, b.fact_capacity * sizeof(*b.facts),
                      _Alignof(cluster_fact));
    litryn_vector_destroy(&b.spanning);
    litryn_vector_destroy(&b.run_starts);
#undef BUILDS
    return s;
}

litryn_result litryn_glyph_geometry_get(const litryn_glyph_geometry_result *r,
                                        litryn_glyph_geometry_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->view;
    return LITRYN_OK;
}

/* Where line-space x of a bent line stands along its path (litryn_glyph_geometry_path_outline). */
static litryn_result path_at(const litryn_publishing_path *path, int64_t left, int64_t x,
                             int64_t *at)
{
    int64_t into;
    TRY(subtract(x, left, &into));
    return path->reversed ? subtract(path->end, into, at) : add(path->start, into, at);
}

/* Line-space (x, y) of a bent line onto its path (litryn_glyph_geometry_path_outline): at a vertex
 * the mean of its images by the chords either side. */
static litryn_result path_point(const litryn_publishing_path *path, const litryn_path_chord *chords,
                                size_t count, int64_t left, int64_t anchor, int64_t x, int64_t y,
                                int64_t out[2])
{
    int64_t at;
    int64_t w;
    TRY(path_at(path, left, x, &at));
    TRY(subtract(y, anchor, &w));
    /* The chord holding it, the later one at a vertex; then, at a vertex, the earlier one too
     * (the chords before it, the last followed on to its end). */
    size_t low = 0;
    size_t high = count;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (chords[middle].start <= at)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    const bool vertex = low > 0 && chords[low].start == at;
    int64_t image[2][2];
    for (size_t side = 0; side < (vertex ? 2u : 1u); ++side)
    {
        int64_t point[2];
        int64_t turn[2];
        int64_t axes[4];
        int64_t offset[2];
        TRY(litryn_path_place(chords, side ? low : count, at, path->reversed, point, turn));
        TRY(path_axes(path, point, turn, axes));
        TRY(litryn_turn_apply(axes, 0, w, offset));
        TRY(add(point[0], offset[0], &image[side][0]));
        TRY(add(point[1], offset[1], &image[side][1]));
    }
    if (vertex)
    {
        litryn_turn_mean(image[0], image[1], out);
    }
    else
    {
        out[0] = image[0][0];
        out[1] = image[0][1];
    }
    return LITRYN_OK;
}

/* y on the straight segment from (x0, y0) to (x1, y1) at x strictly between x0 and x1, truncated
 * toward zero from y0. */
static litryn_result segment_y(int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t x,
                               int64_t *out)
{
    if (y0 == y1)
    {
        *out = y0;
        return LITRYN_OK;
    }
    int64_t dx;
    int64_t dy;
    int64_t into;
    TRY(subtract(x1, x0, &dx));
    TRY(subtract(y1, y0, &dy));
    TRY(subtract(x, x0, &into));
    const uint64_t a = dy < 0 ? 0 - (uint64_t)dy : (uint64_t)dy;
    const uint64_t b = into < 0 ? 0 - (uint64_t)into : (uint64_t)into;
    const uint64_t d = dx < 0 ? 0 - (uint64_t)dx : (uint64_t)dx;
    /* floor(a b / d) by long division of the two-word product; b < d, so it is below a. */
    const uint64_t a0 = a & 0xFFFFFFFFu;
    const uint64_t a1 = a >> 32;
    const uint64_t b0 = b & 0xFFFFFFFFu;
    const uint64_t b1 = b >> 32;
    const uint64_t p00 = a0 * b0;
    const uint64_t p01 = a0 * b1;
    const uint64_t p10 = a1 * b0;
    const uint64_t middle = (p00 >> 32) + (p01 & 0xFFFFFFFFu) + (p10 & 0xFFFFFFFFu);
    const uint64_t low = (p00 & 0xFFFFFFFFu) | (middle << 32);
    const uint64_t high = a1 * b1 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
    REQUIRE(b < d && high < d);
    uint64_t rest = high;
    uint64_t q = 0;
    for (int bit = 63; bit >= 0; --bit)
    {
        const bool carry = rest >> 63;
        rest = rest << 1 | (low >> bit & 1u);
        q <<= 1;
        if (carry || rest >= d)
        {
            rest -= d;
            q |= 1u;
        }
    }
    REQUIRE(q <= (uint64_t)INT64_MAX);
    /* into and dx share a sign, so the step has dy's. */
    return add(y0, dy < 0 ? -(int64_t)q : (int64_t)q, out);
}

/* The cuts of the straight segment from `from` to `to` (litryn_glyph_geometry_path_outline): a line
 * to each vertex strictly between them, in the order it runs. */
static litryn_result path_cuts(const litryn_publishing_path *path, const litryn_path_chord *chords,
                               size_t count, int64_t left, int64_t anchor, const int64_t from[2],
                               const int64_t to[2], litryn_vector *out)
{
    if (from[0] == to[0])
    {
        return LITRYN_OK;
    }
    const bool rightward = to[0] > from[0];
    for (size_t c = 1; c < count; ++c)
    {
        const size_t k = rightward != path->reversed ? c : count - c;
        int64_t x;
        TRY(path->reversed ? subtract(path->end, chords[k].start, &x)
                           : subtract(chords[k].start, path->start, &x));
        TRY(add(left, x, &x));
        if (rightward ? x <= from[0] || x >= to[0] : x >= from[0] || x <= to[0])
        {
            continue;
        }
        int64_t y;
        int64_t at[2];
        TRY(segment_y(from[0], from[1], to[0], to[1], x, &y));
        TRY(path_point(path, chords, count, left, anchor, x, y, at));
        const litryn_path_segment cut = {.verb = LITRYN_PATH_LINE, .x = {at[0]}, .y = {at[1]}};
        TRY(litryn_vector_append(out, &cut, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_glyph_geometry_path_outline(const litryn_publishing_path *path,
                                                 const litryn_path_chord *chords, size_t count,
                                                 int64_t left, int64_t anchor,
                                                 const litryn_path_segment *in, size_t in_count,
                                                 litryn_vector *out)
{
    if (!path || !chords || !count || (!in && in_count) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    static const size_t points[] = {1, 1, 2, 3, 0};
    const size_t kept = out->length;
    int64_t pen[2] = {0, 0};
    int64_t start[2] = {0, 0};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < in_count; ++i)
    {
        const litryn_path_segment *s = &in[i];
        if ((unsigned)s->verb > LITRYN_PATH_CLOSE)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (s->verb == LITRYN_PATH_LINE || s->verb == LITRYN_PATH_CLOSE)
        {
            const int64_t to[2] = {s->verb == LITRYN_PATH_LINE ? s->x[0] : start[0],
                                   s->verb == LITRYN_PATH_LINE ? s->y[0] : start[1]};
            r = path_cuts(path, chords, count, left, anchor, pen, to, out);
        }
        litryn_path_segment bent = {.verb = s->verb};
        for (size_t k = 0; r == LITRYN_OK && k < points[s->verb]; ++k)
        {
            int64_t at[2];
            r = path_point(path, chords, count, left, anchor, s->x[k], s->y[k], at);
            if (r == LITRYN_OK)
            {
                bent.x[k] = at[0];
                bent.y[k] = at[1];
            }
        }
        r = r == LITRYN_OK ? litryn_vector_append(out, &bent, 1) : r;
        if (s->verb == LITRYN_PATH_MOVE)
        {
            start[0] = s->x[0];
            start[1] = s->y[0];
        }
        if (points[s->verb])
        {
            pen[0] = s->x[points[s->verb] - 1];
            pen[1] = s->y[points[s->verb] - 1];
        }
        else
        {
            pen[0] = start[0];
            pen[1] = start[1];
        }
    }
    if (r != LITRYN_OK)
    {
        out->length = kept;
    }
    return r;
}
