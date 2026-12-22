#include "line_compose_internal.h"
#include "line_discretionary_internal.h"
#include "lineflow_internal.h"
#include "tab_stop.h"
#include <string.h>
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK || b->report.outcome != LITRYN_LINE_COMPOSE_READY) \
            return status_; \
    } while (0)
#define TRY_PLAIN(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Where a paragraph's records start in each array of a composition built from a plan, and its
 * logical start: what copying it into a later composition rebases by. One more entry closes the
 * last paragraph. fragments counts the shaping runs final runs number their measurement groups by.
 */
typedef struct paragraph_base
{
    size_t bytes, lines, mappings, fragments, runs, glyphs, clusters, bidi, visual, logical;
} paragraph_base;

/* A result is also a chunk: its arrays of the piece kinds (bytes, mappings, runs, glyphs,
 * clusters, visual, lines, bidi, paragraphs) hold the records it composed, which later results may
 * take by reference. */
struct litryn_line_compose_result
{
    litryn_allocator allocator;
    const litryn_linebreak_result *input;
    litryn_vector bytes, paragraphs, lines, mappings, runs, glyphs, clusters, bidi, visual;
    /* paragraph_base per paragraph record it composed and one more, numbered as it numbers its
     * own records, from a plan; else empty. */
    litryn_vector bases;
    /* Once it takes records from another result: its paragraphs and what its records number (the
     * base of a paragraph past its last). */
    size_t paragraph_count;
    paragraph_base total;
    /* The pieces its records of the piece kinds stand in when it takes any from another result,
     * and the results holding them, each with one more chunk reference; else both empty and its
     * own arrays are its records. */
    litryn_vector pieces, held;
    /* Once built: its counts of clusters and glyphs; whether some runs read theirs from shaping
     * (litryn_line_compose_run.shape_clusters), its arrays then holding the others'; the shaping
     * chunks they read, each held once for each time listed; its run index for clusters, then
     * glyphs (litryn_line_compose_piece.run_index); and the one piece a view of it reads when it
     * takes no records from another result. */
    size_t cluster_total, glyph_total;
    bool shared;
    litryn_vector shapes, run_index[2];
    litryn_line_compose_piece whole;
    size_t references;               /* Holders of the result. */
    size_t chunk_references;         /* Pieces of other results in its arrays. */
    litryn_line_compose_patch patch; /* Its stamp, and what its last build kept. */
    /* The patch of the build its origin names (the first whose lines its lines equal). */
    litryn_line_compose_patch origin_patch;
    /* From the result its request's reach stamped (litryn_line_compose_reach_get). */
    litryn_line_compose_patch reach;
};

/* A built result's records of the piece kinds as one piece numbered as it numbers them. */
static litryn_line_compose_piece chunk_piece(const litryn_line_compose_result *r)
{
    const size_t glyphs = r->shared ? r->glyph_total : r->glyphs.length;
    const size_t clusters = r->shared ? r->cluster_total : r->clusters.length;
    return (litryn_line_compose_piece){.bytes = r->bytes.data,
                                       .mappings = r->mappings.data,
                                       .runs = r->runs.data,
                                       .glyphs = r->glyphs.data,
                                       .clusters = r->clusters.data,
                                       .visual = r->visual.data,
                                       .lines = r->lines.data,
                                       .bidi_runs = r->bidi.data,
                                       .paragraphs = r->paragraphs.data,
                                       .end = {r->bytes.length, r->mappings.length, r->runs.length,
                                               glyphs, clusters, r->visual.length, r->lines.length,
                                               r->bidi.length, r->paragraphs.length},
                                       .chunk = r,
                                       .shared = r->shared,
                                       .run_index = {r->run_index[0].data, r->run_index[1].data}};
}

typedef struct patch_state
{
    litryn_line_reconstruct_result *reconstruction;
    litryn_line_discretionary_result *discretionary;
    litryn_line_reconstruct_view r;
    litryn_line_discretionary_view d;
} patch_state;

typedef struct builder
{
    const litryn_line_compose_request *request;
    litryn_line_compose_result *result;
    bool joined; /* The result is the patched one (join). */
    litryn_line_compose_report report;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    litryn_flow_engine *engine;
    litryn_vector bidi_scratch, final_runs;
    litryn_line_discretionary_scratch discretionary; /* Every discretionary this builder builds. */
    patch_state active, pending;
    bool borrowed_active, planned;
    /* The search's evaluator: it measures lines, so tabs take no leaders (they paint, and change
     * no width). */
    bool measuring;
    bool borrowed_engine; /* request->engine: neither its work counted nor destroyed here. */
    /* A count or index past the 32-bit record width (LITRYN_LINE_COMPOSE_NONE): refused at the end.
     */
    bool too_wide;
    const litryn_line_plan_line *selected;
    /* The line being composed: its paragraph, and for its desired spacing (LANGUAGE §6) the
     * end of its clusters and the first of its suppressed suffix (the end for none). */
    size_t line_paragraph, desired_end, desired_suppressed;
    /* The line's open measurement group (PARAGRAPH_OPTIMIZATION "Measurement groups"): its runs'
     * original typesetting run, and whether the last run appended may take the next one. */
    size_t group_run;
    bool group_open;
    int64_t group_design;           /* The open group's design advances so far, */
    litryn_layout_unit group_width; /* and their rounded magnitude. */
} builder;

/* A cluster record's 32-bit count or index; anything at or past LITRYN_LINE_COMPOSE_NONE marks the
 * composition for refusal (LITRYN_ERROR_LIMIT) instead of being truncated into a result. */
static litryn_u32 narrow(builder *b, size_t value)
{
    if (value >= LITRYN_LINE_COMPOSE_NONE)
    {
        b->too_wide = true;
        return 0;
    }
    return (litryn_u32)value;
}

static litryn_result refuse(builder *b, litryn_line_compose_outcome outcome)
{
    b->report.outcome = outcome;
    return LITRYN_OK;
}

static void patch_destroy(patch_state *p)
{
    litryn_line_reconstruct_destroy(p->reconstruction);
    litryn_line_discretionary_destroy(p->discretionary);
    *p = (patch_state){0};
}

static bool patch_present(const patch_state *p)
{
    return p->reconstruction || p->discretionary;
}

static size_t patch_start(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].logical_start : p->d.patches[side].logical_start;
}

static size_t patch_end(const patch_state *p, size_t side)
{
    return patch_start(p, side) + (p->reconstruction ? p->r.patches[side].logical_length
                                                     : p->d.patches[side].logical_length);
}

static litryn_layout_unit patch_width(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].natural_advance
                             : p->d.patches[side].natural_advance;
}

/* A patch's fixed letter spacing (LANGUAGE §6), by the rule litryn_fixed_tracking_line applies
 * to the clusters copy_patch makes of it. Read for an evaluator's preparation too, whatever its
 * builder's last outcome, so no TRY here. */
static litryn_result patch_tracking(const builder *b, const patch_state *p, size_t side,
                                    litryn_fixed_tracking_span *out)
{
    *out = (litryn_fixed_tracking_span){0};
    if (p->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &p->r.patches[side];
        const litryn_typesetting_run_view state_at =
            litryn_typesetting_run_at(&b->text, x->original_run);
        const litryn_typesetting_run_view *state = &state_at;
        const litryn_typesetting_cluster *clusters = p->r.clusters + x->first_cluster;
        if (!x->logical_length || state->record->drop_cap || state->record->object ||
            (x->cluster_count == 1 && (clusters[0].flags & LITRYN_TYPESETTING_CLUSTER_TAB)))
        {
            return LITRYN_OK;
        }
        litryn_layout_unit amount = 0;
        const litryn_result status = litryn_fixed_tracking_amount(&state->record->key, &amount);
        if (status != LITRYN_OK)
        {
            return status;
        }
        int64_t design = 0; /* The advance of the unit so far: JOINED clusters go on into it. */
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &clusters[i];
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                design += p->r.glyphs[g].x_advance;
            }
            if (c->flags & LITRYN_TYPESETTING_CLUSTER_JOINED)
            {
                continue;
            }
            if (design && !(c->logical_length == 1 && b->input.utf8[c->logical_start] == 0x20))
            {
                out->sum += amount;
                out->last = amount;
                out->any = true;
            }
            design = 0;
        }
        return LITRYN_OK;
    }
    const litryn_line_discretionary_view *v = &p->d;
    const litryn_line_discretionary_patch *x = &v->patches[side];
    for (size_t i = x->first_run; i < x->first_run + x->run_count; ++i)
    {
        const litryn_line_discretionary_run *r = &v->runs[i];
        litryn_layout_unit amount = 0;
        const litryn_result status = litryn_fixed_tracking_amount(&r->key, &amount);
        if (status != LITRYN_OK)
        {
            return status;
        }
        int64_t design = 0; /* The advance of the unit so far: JOINED clusters go on into it. */
        for (size_t j = r->first_cluster; j < r->first_cluster + r->cluster_count; ++j)
        {
            const litryn_line_discretionary_cluster *c = &v->clusters[j];
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                design += v->glyphs[g].x_advance;
            }
            if (c->flags & LITRYN_TYPESETTING_CLUSTER_JOINED)
            {
                continue;
            }
            if (design && !(c->display_length == 1 && v->display_utf8[c->display_start] == 0x20))
            {
                out->sum += amount;
                out->last = amount;
                out->any = true;
            }
            design = 0;
        }
    }
    return LITRYN_OK;
}

static bool patch_prefix_safe(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].prefix_splice_safe
                             : p->d.patches[side].prefix_splice_safe;
}

static bool patch_suffix_safe(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].suffix_splice_safe
                             : p->d.patches[side].suffix_splice_safe;
}

static size_t patch_bytes(const patch_state *p, size_t side)
{
    return p->reconstruction ? p->r.patches[side].logical_length
                             : p->d.patches[side].display_length;
}

static litryn_result map_original(builder *b, size_t start, size_t length)
{
    if (length == 0)
    {
        return LITRYN_OK;
    }
    litryn_line_compose_mapping m = {.line = b->result->lines.length,
                                     .display_start = b->result->bytes.length,
                                     .display_length = length,
                                     .origin = LITRYN_LINE_DISCRETIONARY_ORIGINAL,
                                     .logical_start = start,
                                     .logical_length = length};
    return litryn_vector_push(&b->result->mappings, &m, sizeof(m));
}

static bool same_key(const litryn_typesetting_key *a, const litryn_typesetting_key *b)
{
    return a->family.offset == b->family.offset && a->family.length == b->family.length &&
           a->language.offset == b->language.offset && a->language.length == b->language.length &&
           a->weight == b->weight && a->width == b->width &&
           litryn_typesetting_same_features(a, b) && litryn_typesetting_same_tracking(a, b) &&
           litryn_typesetting_same_position(a, b) && litryn_typesetting_same_transform(a, b) &&
           a->style == b->style && a->size.absolute.numerator == b->size.absolute.numerator &&
           a->size.absolute.denominator == b->size.absolute.denominator &&
           a->size.absolute.negative == b->size.absolute.negative &&
           a->size.em.numerator == b->size.em.numerator &&
           a->size.em.denominator == b->size.em.denominator &&
           a->size.em.negative == b->size.em.negative;
}

/* Whether a run of original typesetting run `original` is measured with that run's other glyphs
 * on its line (PARAGRAPH_OPTIMIZATION "Measurement groups"): ordinary text, set as that run is
 * (key, face, level, direction, script, units per em and capabilities); never a tab, an inline
 * object or a drop cap. */
static bool joinable(const builder *b, const litryn_line_compose_run *r, size_t original)
{
    if (original >= b->text.run_count || r->tab || r->object || r->drop_cap)
    {
        return false;
    }
    const litryn_typesetting_run_view o_at = litryn_typesetting_run_at(&b->text, original);
    const litryn_typesetting_run_view *o = &o_at;
    return !o->record->object && !o->record->tab_space && !o->record->drop_cap &&
           same_key(&r->key, &o->record->key) && r->face.value == o->record->face.value &&
           r->level == o->record->level && r->direction == o->record->direction &&
           r->shaping_direction == o->record->direction &&
           !memcmp(r->script.tag, o->record->script.tag, 4) &&
           r->units_per_em == o->record->units_per_em && r->capabilities == o->record->capabilities;
}

/* The run about to be appended: its measurement group, the last run's where both are joinable
 * runs of one original run on this line, else its own. */
static void group_assign(builder *b, litryn_line_compose_run *r, size_t original)
{
    const bool join = joinable(b, r, original);
    const litryn_line_compose_run *runs = b->result->runs.data;
    const size_t n = b->result->runs.length;
    const bool joined =
        join && b->group_open && b->group_run == original && n && runs[n - 1].line == r->line;
    r->measurement_fragment = joined ? runs[n - 1].measurement_fragment : n;
    if (!joined)
    {
        b->group_design = 0;
        b->group_width = 0;
    }
    b->group_open = join;
    b->group_run = original;
}

static litryn_result run_design(const builder *b, const litryn_line_compose_run *r, int64_t *out)
{
    const litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
    int64_t sum = 0;
    for (size_t i = r->first_glyph; i < r->first_glyph + r->glyph_count; ++i)
    {
        int64_t a = glyphs[i].x_advance;
        if ((a > 0 && sum > INT64_MAX - a) || (a < 0 && sum < INT64_MIN - a))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += a;
    }
    *out = sum;
    return LITRYN_OK;
}

static litryn_result scaled_magnitude(const litryn_line_compose_run *r, int64_t design,
                                      litryn_layout_unit *out)
{
    litryn_layout_unit size;
    litryn_layout_unit value;
    TRY_PLAIN(litryn_layout_from_length(r->key.size, &size));
    TRY_PLAIN(litryn_layout_scale_advance(design, size, r->units_per_em, &value));
    if (value == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = value < 0 ? -value : value;
    return LITRYN_OK;
}

/* Run k's share of its line's width: a tab's or an object's own advance; otherwise its
 * measurement group measured through it less measured before it, so a group's runs together add
 * the group's glyphs measured once. */
static litryn_result width_add(builder *b, size_t k, litryn_layout_unit *width)
{
    const litryn_line_compose_run *runs = b->result->runs.data;
    const litryn_line_compose_run *r = &runs[k];
    litryn_layout_unit value;
    if (r->tab || r->object)
    {
        /* A tab's is set by its line's stops (tab_fold), none before; an object's is its width,
         * never its glyph's (LANGUAGE §5). */
        value = r->tab ? r->tab_advance : r->object_advance;
    }
    else
    {
        int64_t before = 0;
        for (size_t j = k; j > 0 && runs[j - 1].line == r->line &&
                           runs[j - 1].measurement_fragment == r->measurement_fragment;
             --j)
        {
            int64_t d;
            TRY_PLAIN(run_design(b, &runs[j - 1], &d));
            if ((d > 0 && before > INT64_MAX - d) || (d < 0 && before < INT64_MIN - d))
            {
                return LITRYN_ERROR_LIMIT;
            }
            before += d;
        }
        int64_t own;
        TRY_PLAIN(run_design(b, r, &own));
        if ((own > 0 && before > INT64_MAX - own) || (own < 0 && before < INT64_MIN - own))
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit through;
        litryn_layout_unit prior = 0;
        TRY_PLAIN(scaled_magnitude(r, before + own, &through));
        if (before)
        {
            TRY_PLAIN(scaled_magnitude(r, before, &prior));
        }
        value = through - prior;
    }
    if ((value > 0 && *width > INT64_MAX - value) || (value < 0 && *width < INT64_MIN - value))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width += value;
    return LITRYN_OK;
}

/* One run of a patch measured as copy_patch's runs are (group_assign's rule within the patch): it
 * joins the open group or starts one; *width grows by its share. */
static litryn_result patch_group(const builder *b, const litryn_line_compose_run *r,
                                 size_t original, int64_t design, litryn_flow_join *group,
                                 litryn_layout_unit *width)
{
    const bool join = joinable(b, r, original);
    litryn_layout_unit before = 0;
    if (join && group->run == original)
    {
        if ((design > 0 && group->design > INT64_MAX - design) ||
            (design < 0 && group->design < INT64_MIN - design))
        {
            return LITRYN_ERROR_LIMIT;
        }
        design += group->design;
        before = group->width;
    }
    litryn_layout_unit value;
    TRY_PLAIN(scaled_magnitude(r, design, &value));
    const litryn_layout_unit added = value - before;
    if ((added > 0 && *width > INT64_MAX - added) || (added < 0 && *width < INT64_MIN - added))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width += added;
    *group =
        (litryn_flow_join){.run = join ? original : SIZE_MAX, .design = design, .width = value};
    return LITRYN_OK;
}

static litryn_result glyph_design(const litryn_typesetting_glyph *glyphs, size_t first,
                                  size_t count, int64_t *out)
{
    int64_t design = 0;
    for (size_t g = first; g < first + count; ++g)
    {
        const int64_t a = glyphs[g].x_advance;
        if ((a > 0 && design > INT64_MAX - a) || (a < 0 && design < INT64_MIN - a))
        {
            return LITRYN_ERROR_LIMIT;
        }
        design += a;
    }
    *out = design;
    return LITRYN_OK;
}

/* A patch side's width as its line measures it (PARAGRAPH_OPTIMIZATION "Measurement groups"): its
 * runs' groups each measured once; and its first and last groups as the joins beside the original
 * text (run SIZE_MAX where that group is not joinable). */
static litryn_result patch_measure(const builder *b, const patch_state *p, size_t side,
                                   litryn_layout_unit *width, litryn_flow_join *head,
                                   litryn_flow_join *tail)
{
    *width = 0;
    *head = *tail = (litryn_flow_join){.run = SIZE_MAX};
    litryn_flow_join group = {.run = SIZE_MAX};
    if (p->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &p->r.patches[side];
        if (x->logical_length == 0)
        {
            return LITRYN_OK;
        }
        const litryn_typesetting_run_view state_at =
            litryn_typesetting_run_at(&b->text, x->original_run);
        const litryn_typesetting_run_view *state = &state_at;
        const litryn_typesetting_cluster *clusters = p->r.clusters + x->first_cluster;
        const litryn_line_compose_run r = {
            .key = state->record->key,
            .face = state->record->face,
            .level = state->record->level,
            .direction = state->record->direction,
            .shaping_direction = state->record->direction,
            .script = state->record->script,
            .units_per_em = x->units_per_em,
            .capabilities = x->capabilities,
            .tab = x->cluster_count == 1 && (clusters[0].flags & LITRYN_TYPESETTING_CLUSTER_TAB),
            .object = state->record->object,
            .drop_cap = state->record->drop_cap};
        int64_t design;
        TRY_PLAIN(glyph_design(p->r.glyphs, x->first_glyph, x->glyph_count, &design));
        TRY_PLAIN(patch_group(b, &r, x->original_run, design, &group, width));
        *head = *tail = group;
        return LITRYN_OK;
    }
    const litryn_line_discretionary_view *v = &p->d;
    const litryn_line_discretionary_patch *x = &v->patches[side];
    bool head_open = true;
    for (size_t i = x->first_run; i < x->first_run + x->run_count; ++i)
    {
        const litryn_line_discretionary_run *d = &v->runs[i];
        const litryn_line_compose_run r = {.key = d->key,
                                           .face = d->face,
                                           .level = d->level,
                                           .direction = d->direction,
                                           .shaping_direction = d->direction,
                                           .script = d->script,
                                           .units_per_em = d->units_per_em,
                                           .capabilities = d->capabilities};
        int64_t design;
        TRY_PLAIN(glyph_design(v->glyphs, d->first_glyph, d->glyph_count, &design));
        const size_t open = group.run;
        TRY_PLAIN(patch_group(b, &r, x->original_run, design, &group, width));
        /* The head is the first group for as long as each run joins it. */
        head_open = head_open && (i == x->first_run || (open != SIZE_MAX && group.run == open));
        if (head_open)
        {
            *head = group;
        }
        *tail = group;
    }
    return LITRYN_OK;
}

/* The run just appended (group_assign before it): width_add's share, from the open group's
 * running sums rather than its earlier runs. */
static litryn_result append_width(builder *b, litryn_layout_unit *width)
{
    const size_t k = b->result->runs.length - 1;
    const litryn_line_compose_run *r = (const litryn_line_compose_run *)b->result->runs.data + k;
    if (r->tab || r->object)
    {
        return width_add(b, k, width);
    }
    int64_t own;
    TRY_PLAIN(run_design(b, r, &own));
    if ((own > 0 && b->group_design > INT64_MAX - own) ||
        (own < 0 && b->group_design < INT64_MIN - own))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_layout_unit through;
    TRY_PLAIN(scaled_magnitude(r, b->group_design + own, &through));
    const litryn_layout_unit value = through - b->group_width;
    if ((value > 0 && *width > INT64_MAX - value) || (value < 0 && *width < INT64_MIN - value))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width += value;
    b->group_design += own;
    b->group_width = through;
    return LITRYN_OK;
}

/* A run's desired spacing (LANGUAGE §6), from the request's source; none without one. */
static litryn_result run_desired(builder *b, size_t paragraph, litryn_line_compose_run *run)
{
    run->desired = (litryn_desired_spacing){0};
    if (!b->request->desired)
    {
        return LITRYN_OK;
    }
    const litryn_desired_request q = {.paragraph = paragraph,
                                      .key = run->key,
                                      .face = run->face,
                                      .script = run->script,
                                      .shaping_direction = run->shaping_direction,
                                      .units_per_em = run->units_per_em,
                                      .tab = run->tab,
                                      .drop_cap = run->drop_cap != 0};
    return b->request->desired(b->request->desired_user, &q, &run->desired);
}

/* Copy a whole-cluster original/reconstructed shape fragment. Its glyph slice is
 * contiguous in backend order even when logical clusters are RTL. */
/* `clusters` and `glyphs` are records as one shaping numbered them, their logical offsets moved
 * by `logical` to be this composition's input's (litryn_typesetting_piece). */
static litryn_result copy_logical(builder *b, const litryn_typesetting_run_view *state,
                                  const litryn_typesetting_cluster *clusters, size_t count,
                                  const litryn_typesetting_glyph *glyphs, size_t logical,
                                  const void *shape, size_t start, size_t end, litryn_u32 upem,
                                  litryn_u32 capabilities, litryn_layout_unit *width)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (count == 0 || (litryn_u32)(clusters[0].logical_start + logical) != start ||
        (litryn_u32)(clusters[count - 1].logical_start + logical) +
                clusters[count - 1].logical_length !=
            end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t base = b->result->bytes.length;
    size_t first_glyph = SIZE_MAX;
    size_t glyph_count = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (clusters[i].first_glyph < first_glyph)
        {
            first_glyph = clusters[i].first_glyph;
        }
        if (clusters[i].glyph_count > SIZE_MAX - glyph_count)
        {
            return LITRYN_ERROR_LIMIT;
        }
        glyph_count += clusters[i].glyph_count;
    }
    litryn_line_compose_run run = {.line = b->result->lines.length,
                                   .display_start = base,
                                   .display_length = end - start,
                                   .key = state->record->key,
                                   .face = state->record->face,
                                   .level = state->record->level,
                                   .direction = state->record->direction,
                                   .shaping_direction = state->record->direction,
                                   .script = state->record->script,
                                   .units_per_em = upem,
                                   .capabilities = capabilities,
                                   .first_glyph = b->result->glyphs.length,
                                   .glyph_count = glyph_count,
                                   .first_cluster = b->result->clusters.length,
                                   .cluster_count = count,
                                   .measurement_fragment = b->result->runs.length,
                                   .tab = count == 1 &&
                                          (clusters[0].flags & LITRYN_TYPESETTING_CLUSTER_TAB),
                                   .tab_space = state->record->tab_space,
                                   .tab_stops = state->record->tab_stops,
                                   .object = state->record->object,
                                   .drop_cap = state->record->drop_cap};
    if (shape && glyph_count && !run.tab && !run.object)
    {
        /* Read from shaping once built, if its records still equal these (share). */
        run.shape = shape;
        run.shape_clusters = clusters;
        run.shape_glyphs = glyphs + first_glyph;
    }
    if (run.object)
    {
        if (count != 1)
        {
            return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
        }
        if (state->record->math)
        {
            /* A piece of inline maths: its ends rounded once each (litryn_layout_from_span). */
            TRY(litryn_layout_from_span(state->record->math_start, state->record->math_end,
                                        &run.object_advance));
            run.math_gap = state->record->math_gap;
        }
        else if (!state->record->object_margin) /* A margin note's cell is empty. */
        {
            TRY(litryn_layout_from_length(state->record->object_width, &run.object_advance));
        }
        /* Maths may stand wholly below or above its baseline, or set no ink at all: a zero
         * height or depth is none (litryn_layout_from_length admits positive lengths only); a
         * margin note's box in its line is empty. */
        if ((!state->record->math && !state->record->object_margin) ||
            state->record->object_height.absolute.numerator)
        {
            TRY(litryn_layout_from_length(state->record->object_height, &run.object_ascent));
        }
        if (state->record->math && state->record->object_depth.absolute.numerator)
        {
            TRY(litryn_layout_from_length(state->record->object_depth, &run.object_descent));
        }
    }
    TRY(run_desired(b, state->paragraph, &run));
    size_t mapping = b->result->mappings.length;
    TRY(map_original(b, start, end - start));
    TRY(litryn_vector_append(&b->result->bytes, b->input.utf8 + start, end - start));
    TRY(litryn_vector_append(&b->result->glyphs, glyph_count ? glyphs + first_glyph : NULL,
                             glyph_count));
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_cluster *c = &clusters[i];
        const size_t at = (litryn_u32)(c->logical_start + logical);
        litryn_line_compose_cluster out = {
            .run = narrow(b, b->result->runs.length),
            .display_start = base + at - start,
            .display_length = narrow(b, c->logical_length),
            .first_glyph = narrow(b, run.first_glyph + c->first_glyph - first_glyph),
            .glyph_count = narrow(b, c->glyph_count),
            .flags = c->flags,
            .first_mapping = narrow(b, mapping),
            .mapping_count = 1,
            .logical_start = at,
            .logical_length = narrow(b, c->logical_length),
            .bidi_run = LITRYN_LINE_COMPOSE_NONE};
        for (size_t j = out.first_glyph; j < out.first_glyph + out.glyph_count; ++j)
        {
            ((litryn_typesetting_glyph *)b->result->glyphs.data)[j].cluster =
                narrow(b, b->result->clusters.length);
        }
        TRY(litryn_vector_push(&b->result->clusters, &out, sizeof(out)));
    }
    group_assign(b, &run, state->index);
    TRY(litryn_vector_push(&b->result->runs, &run, sizeof(run)));
    return append_width(b, width);
}

static litryn_result copy_initial(builder *b, size_t start, size_t end, litryn_layout_unit *width)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (start > end || !litryn_flow_cluster_boundary(b->engine, start) ||
        !litryn_flow_cluster_boundary(b->engine, end))
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t first = litryn_flow_cluster_lower(b->engine, start);
    size_t last = litryn_flow_cluster_lower(b->engine, end);
    while (first < last)
    {
        /* A run's clusters and glyphs are one piece's. */
        const litryn_typesetting_piece *piece =
            litryn_typesetting_seek(&b->text, LITRYN_TYPESETTING_CLUSTERS, first);
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, first);
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c.run);
        const litryn_typesetting_run_view *r = &r_at;
        size_t next = r->first_cluster + r->record->cluster_count;
        if (next > last)
        {
            next = last;
        }
        const litryn_typesetting_cluster end_cluster =
            litryn_typesetting_cluster_at(&b->text, next - 1);
        const size_t finish = end_cluster.logical_start + end_cluster.logical_length;
        TRY(copy_logical(b, r,
                         piece->clusters + (first - piece->delta[LITRYN_TYPESETTING_CLUSTERS]),
                         next - first, piece->glyphs, piece->logical, piece->chunk, c.logical_start,
                         finish, r->record->units_per_em, r->record->capabilities, width));
        first = next;
    }
    return LITRYN_OK;
}

static void association_map(litryn_line_compose_cluster *c, const litryn_line_compose_mapping *m,
                            size_t *lo, size_t *hi, size_t *anchor)
{
    if (m->logical_length == 0)
    {
        *anchor = m->logical_start;
        c->affinity = m->affinity;
        return;
    }
    size_t a = m->logical_start;
    size_t z = a + m->logical_length;
    if (m->origin == LITRYN_LINE_DISCRETIONARY_ORIGINAL)
    {
        size_t begin = c->display_start > m->display_start ? c->display_start : m->display_start;
        size_t end = c->display_start + c->display_length;
        if (end > m->display_start + m->display_length)
        {
            end = m->display_start + m->display_length;
        }
        a += begin - m->display_start;
        z = a + end - begin;
    }
    if (a < *lo)
    {
        *lo = a;
    }
    if (z > *hi)
    {
        *hi = z;
    }
}

static litryn_result association_finish(litryn_line_compose_cluster *c, size_t lo, size_t hi,
                                        size_t anchor)
{
    if (lo == SIZE_MAX)
    {
        if (anchor == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->logical_start = anchor;
        c->logical_length = 0;
    }
    else
    {
        if (hi - lo >= LITRYN_LINE_COMPOSE_NONE)
        {
            return LITRYN_ERROR_LIMIT; /* Past the record width (LITRYN_LINE_COMPOSE_NONE). */
        }
        c->logical_start = lo;
        c->logical_length = (litryn_u32)(hi - lo);
    }
    return LITRYN_OK;
}

static litryn_result association(builder *b, litryn_line_compose_cluster *c)
{
    const litryn_line_compose_mapping *maps = b->result->mappings.data;
    size_t lo = SIZE_MAX;
    size_t hi = 0;
    size_t anchor = SIZE_MAX;
    for (size_t i = c->first_mapping; i < c->first_mapping + c->mapping_count; ++i)
    {
        association_map(c, &maps[i], &lo, &hi, &anchor);
    }
    return association_finish(c, lo, hi, anchor);
}

static litryn_result copy_patch(builder *b, const patch_state *p, size_t side,
                                litryn_layout_unit *width)
{
    if (p->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &p->r.patches[side];
        if (x->logical_length == 0)
        {
            return LITRYN_OK;
        }
        const litryn_typesetting_run_view original =
            litryn_typesetting_run_at(&b->text, x->original_run);
        return copy_logical(b, &original, p->r.clusters + x->first_cluster, x->cluster_count,
                            p->r.glyphs, 0, NULL, x->logical_start,
                            x->logical_start + x->logical_length, x->units_per_em, x->capabilities,
                            width);
    }
    const litryn_line_discretionary_view *v = &p->d;
    const litryn_line_discretionary_patch *x = &v->patches[side];
    size_t base = b->result->bytes.length;
    size_t map_base = b->result->mappings.length;
    TRY(litryn_vector_append(&b->result->bytes,
                             x->display_length ? v->display_utf8 + x->display_start : NULL,
                             x->display_length));
    for (size_t i = x->first_mapping; i < x->first_mapping + x->mapping_count; ++i)
    {
        const litryn_line_discretionary_mapping *m = &v->mappings[i];
        litryn_line_compose_mapping out = {
            .line = b->result->lines.length,
            .display_start = base + m->display_start - x->display_start,
            .display_length = m->display_length,
            .origin = m->origin,
            .logical_start = m->logical_start,
            .logical_length = m->logical_length,
            .affinity = side == 0 ? LITRYN_LINE_COMPOSE_BEFORE : LITRYN_LINE_COMPOSE_AFTER};
        TRY(litryn_vector_push(&b->result->mappings, &out, sizeof(out)));
    }
    for (size_t i = x->first_run; i < x->first_run + x->run_count; ++i)
    {
        const litryn_line_discretionary_run *r = &v->runs[i];
        litryn_line_compose_run run = {.line = b->result->lines.length,
                                       .display_start = base + r->display_start - x->display_start,
                                       .display_length = r->display_length,
                                       .key = r->key,
                                       .face = r->face,
                                       .level = r->level,
                                       .direction = r->direction,
                                       .shaping_direction = r->direction,
                                       .script = r->script,
                                       .units_per_em = r->units_per_em,
                                       .capabilities = r->capabilities,
                                       .first_glyph = b->result->glyphs.length,
                                       .glyph_count = r->glyph_count,
                                       .first_cluster = b->result->clusters.length,
                                       .cluster_count = r->cluster_count,
                                       .measurement_fragment = b->result->runs.length};
        TRY(run_desired(b, b->line_paragraph, &run));
        TRY(litryn_vector_append(&b->result->glyphs,
                                 r->glyph_count ? v->glyphs + r->first_glyph : NULL,
                                 r->glyph_count));
        for (size_t j = r->first_cluster; j < r->first_cluster + r->cluster_count; ++j)
        {
            const litryn_line_discretionary_cluster *c = &v->clusters[j];
            litryn_line_compose_cluster out = {
                .run = narrow(b, b->result->runs.length),
                .display_start = base + c->display_start - x->display_start,
                .display_length = narrow(b, c->display_length),
                .first_glyph = narrow(b, run.first_glyph + c->first_glyph - r->first_glyph),
                .glyph_count = narrow(b, c->glyph_count),
                .flags = c->flags,
                .first_mapping = narrow(b, map_base + c->first_mapping - x->first_mapping),
                .mapping_count = narrow(b, c->mapping_count),
                .bidi_run = LITRYN_LINE_COMPOSE_NONE};
            TRY(association(b, &out));
            for (size_t k = out.first_glyph; k < out.first_glyph + out.glyph_count; ++k)
            {
                ((litryn_typesetting_glyph *)b->result->glyphs.data)[k].cluster =
                    narrow(b, b->result->clusters.length);
            }
            TRY(litryn_vector_push(&b->result->clusters, &out, sizeof(out)));
        }
        group_assign(b, &run, x->original_run);
        TRY(litryn_vector_push(&b->result->runs, &run, sizeof(run)));
        TRY(append_width(b, width));
    }
    return LITRYN_OK;
}

static litryn_result reconstruct(builder *b, const litryn_flow_selection *s, size_t start,
                                 size_t floor)
{
    litryn_lineflow_report handoff = {.linebreak = b->request->linebreak,
                                      .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                                      .paragraph = b->report.paragraph,
                                      .line_start = start,
                                      .boundary = s->boundary,
                                      .reason = s->reason};
    bool bounded = patch_present(&b->active) || b->planned;
    ++b->report.work.deferred_handoffs;
    b->report.reason = s->reason;
    b->report.boundary = s->boundary;
    if (s->reason == LITRYN_LINEFLOW_UNSAFE_SHAPING)
    {
        if (!b->request->resolve_font || !b->request->shape)
        {
            b->report.reconstruction = LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED;
            return refuse(b, LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED);
        }
        litryn_line_reconstruct_request q = {.linebreak = b->request->linebreak,
                                             .handoff = handoff,
                                             .has_left_splice_floor = bounded,
                                             .left_splice_floor = floor,
                                             .resolve_font = b->request->resolve_font,
                                             .font_user = b->request->font_user,
                                             .shape = b->request->shape,
                                             .shape_user = b->request->shape_user};
        litryn_line_reconstruct_report r;
        ++b->report.work.reconstructions;
        TRY(litryn_line_reconstruct_build(b->result->allocator, &q, &r));
        b->report.reconstruction = r.outcome;
        b->report.work.patch_retries += r.work.retries;
        if (r.outcome != LITRYN_LINE_RECONSTRUCT_READY)
        {
            return refuse(b, r.outcome == LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED
                                 ? LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED
                                 : LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED);
        }
        b->pending.reconstruction = r.result;
        TRY(litryn_line_reconstruct_get(r.result, &b->pending.r));
    }
    else
    {
        if (!b->request->policy || !b->request->resolve_font || !b->request->shape)
        {
            b->report.discretionary = !b->request->policy
                                          ? LITRYN_LINE_DISCRETIONARY_POLICY_UNAVAILABLE
                                          : LITRYN_LINE_DISCRETIONARY_SHAPER_REJECTED;
            return refuse(b, LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED);
        }
        litryn_line_discretionary_request q = {.linebreak = b->request->linebreak,
                                               .handoff = handoff,
                                               .has_left_splice_floor = bounded,
                                               .left_splice_floor = floor,
                                               .policy = b->request->policy,
                                               .policy_user = b->request->policy_user,
                                               .resolve_font = b->request->resolve_font,
                                               .font_user = b->request->font_user,
                                               .shape = b->request->shape,
                                               .shape_user = b->request->shape_user,
                                               .scratch = &b->discretionary};
        litryn_line_discretionary_report r;
        ++b->report.work.discretionaries;
        if (b->selected && b->selected->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
        {
            TRY(litryn_discretionary_automatic(b->result->allocator, &q, b->selected->word_start,
                                               b->selected->word_length, &r));
        }
        else
        {
            TRY(litryn_line_discretionary_build(b->result->allocator, &q, &r));
        }
        b->report.discretionary = r.outcome;
        b->report.work.patch_retries += r.work.retries;
        if (r.outcome != LITRYN_LINE_DISCRETIONARY_READY)
        {
            return refuse(b, r.outcome == LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED
                                 ? LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED
                                 : LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED);
        }
        b->pending.discretionary = r.result;
        TRY(litryn_line_discretionary_get(r.result, &b->pending.d));
    }
    if (patch_start(&b->pending, 0) < floor ||
        (patch_present(&b->active) && patch_start(&b->pending, 0) == floor &&
         (!patch_suffix_safe(&b->active, 1) || !patch_prefix_safe(&b->pending, 0))))
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    return LITRYN_OK;
}

static size_t logical_lower(const litryn_line_compose_cluster *c, size_t first, size_t last,
                            size_t byte)
{
    while (first < last)
    {
        size_t mid = first + (last - first) / 2;
        if (c[mid].logical_start < byte)
        {
            first = mid + 1;
        }
        else
        {
            last = mid;
        }
    }
    return first;
}

static litryn_result attach_bidi(builder *b, litryn_line_compose_bidi_run *r, size_t first,
                                 size_t last)
{
    litryn_line_compose_cluster *clusters = b->result->clusters.data;
    size_t end = r->logical_start + r->logical_length;
    size_t lo = r->synthetic ? first : logical_lower(clusters, first, last, r->logical_start);
    if (!r->synthetic && lo > first &&
        clusters[lo - 1].logical_start + clusters[lo - 1].logical_length > r->logical_start)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    size_t hi = lo;
    while (hi < last && (r->synthetic || clusters[hi].logical_start <= end))
    {
        ++hi;
    }
    r->first_visual_cluster = b->result->visual.length;
    for (size_t i = lo; i < hi; ++i)
    {
        size_t ci = (r->level & 1U) ? hi - 1 - (i - lo) : i;
        litryn_line_compose_cluster *c = &clusters[ci];
        bool included = r->synthetic;
        if (!included && c->logical_length)
        {
            included = c->logical_start < end;
            if (included && c->logical_start + c->logical_length > end)
            {
                return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
            }
        }
        else if (!included)
        {
            included = c->affinity == LITRYN_LINE_COMPOSE_BEFORE
                           ? c->logical_start > r->logical_start && c->logical_start <= end
                           : c->logical_start >= r->logical_start && c->logical_start < end;
        }
        if (!included)
        {
            continue;
        }
        if (c->bidi_run != LITRYN_LINE_COMPOSE_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->bidi_run = narrow(b, b->result->bidi.length);
        litryn_line_compose_visual_cluster v = {.cluster = narrow(b, ci)};
        TRY(litryn_vector_push(&b->result->visual, &v, sizeof(v)));
    }
    r->visual_cluster_count = b->result->visual.length - r->first_visual_cluster;
    return litryn_vector_push(&b->result->bidi, r, sizeof(*r));
}

static litryn_result final_bidi(builder *b, litryn_line_compose_line *line, size_t first_cluster)
{
    size_t last = b->result->clusters.length;
    line->first_bidi_run = b->result->bidi.length;
    line->first_visual_cluster = b->result->visual.length;
    if (line->logical_length)
    {
        litryn_vector_clear(&b->bidi_scratch);
        TRY(litryn_flow_bidi(b->engine, line->paragraph, b->result->lines.length,
                             line->logical_start, line->logical_length, &b->bidi_scratch));
        const litryn_lineflow_bidi_run *runs = b->bidi_scratch.data;
        for (size_t i = 0; i < b->bidi_scratch.length; ++i)
        {
            litryn_line_compose_bidi_run r = {.line = b->result->lines.length,
                                              .logical_start = runs[i].logical_start,
                                              .logical_length = runs[i].logical_length,
                                              .level = runs[i].level,
                                              .direction = runs[i].direction};
            TRY(attach_bidi(b, &r, first_cluster, last));
        }
    }
    else if (first_cluster < last)
    {
        const litryn_line_compose_run *first =
            &((litryn_line_compose_run *)b->result->runs.data)[line->first_run];
        litryn_line_compose_bidi_run r = {.line = b->result->lines.length,
                                          .logical_start = line->logical_start,
                                          .level = first->level,
                                          .direction = first->direction,
                                          .synthetic = true};
        TRY(attach_bidi(b, &r, first_cluster, last));
    }
    line->bidi_run_count = b->result->bidi.length - line->first_bidi_run;
    line->visual_cluster_count = b->result->visual.length - line->first_visual_cluster;
    if (line->visual_cluster_count != last - first_cluster)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    /* L1 can split a shaping run's final level. Keep its measurement group, glyph
     * storage and logical cluster order, while publishing exact final run levels. */
    size_t first_run = b->final_runs.length;
    litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_line_compose_bidi_run *bidi = b->result->bidi.data;
    const litryn_line_compose_run *runs = b->result->runs.data;
    for (size_t i = line->first_run; i < b->result->runs.length; ++i)
    {
        const litryn_line_compose_run *old = &runs[i];
        size_t at = old->first_cluster;
        size_t finish = at + old->cluster_count;
        while (at < finish)
        {
            size_t next = at + 1;
            unsigned char level = bidi[clusters[at].bidi_run].level;
            while (next < finish && bidi[clusters[next].bidi_run].level == level)
            {
                ++next;
            }
            litryn_line_compose_run r = *old;
            r.shape_clusters =
                old->shape_clusters ? old->shape_clusters + (at - old->first_cluster) : NULL;
            r.level = level;
            r.direction = (level & 1U) ? LITRYN_TYPESETTING_RTL : LITRYN_TYPESETTING_LTR;
            r.display_start = clusters[at].display_start;
            r.display_length = clusters[next - 1].display_start +
                               clusters[next - 1].display_length - r.display_start;
            r.first_cluster = at;
            r.cluster_count = next - at;
            r.first_glyph = SIZE_MAX;
            r.glyph_count = 0;
            for (size_t j = at; j < next; ++j)
            {
                if (clusters[j].first_glyph < r.first_glyph)
                {
                    r.first_glyph = clusters[j].first_glyph;
                }
                r.glyph_count += clusters[j].glyph_count;
                clusters[j].run = narrow(b, b->final_runs.length);
            }
            r.shape_glyphs = r.shape_clusters && r.glyph_count
                                 ? old->shape_glyphs + (r.first_glyph - old->first_glyph)
                                 : NULL;
            r.shape_clusters = r.shape_glyphs ? r.shape_clusters : NULL;
            r.shape = r.shape_clusters ? r.shape : NULL;
            TRY(litryn_vector_append(&b->final_runs, &r, 1));
            at = next;
        }
    }
    line->first_run = first_run;
    line->run_count = b->final_runs.length - first_run;
    return LITRYN_OK;
}

/* The composition being built, as a view of its records so far. */
static litryn_line_compose_view building_view(const builder *b)
{
    return (litryn_line_compose_view){.linebreak = b->result->input,
                                      .display_utf8 = b->result->bytes.data,
                                      .display_length = b->result->bytes.length,
                                      .runs = b->result->runs.data,
                                      .run_count = b->result->runs.length,
                                      .glyph_array = b->result->glyphs.data,
                                      .glyph_count = b->result->glyphs.length,
                                      .cluster_array = b->result->clusters.data,
                                      .cluster_count = b->result->clusters.length,
                                      .mappings = b->result->mappings.data,
                                      .mapping_count = b->result->mappings.length};
}

/* The fixed letter spacing (LANGUAGE §6) of run r's clusters before cluster `end`, added; its
 * line's last tracked cluster, `last`, takes none. */
static litryn_result cluster_tracking(builder *b, const litryn_line_compose_view *v,
                                      const litryn_line_compose_run *r, size_t ci, size_t last,
                                      litryn_layout_unit *width)
{
    litryn_layout_unit amounts[3] = {0};
    TRY(litryn_fixed_tracking_cluster(v, ci, last, &amounts[0]));
    if (r->desired.word || r->desired.letter)
    {
        TRY(litryn_desired_cluster(v, ci, b->desired_end, ci >= b->desired_suppressed, &amounts[1],
                                   &amounts[2]));
    }
    for (size_t i = 0; i < 3; ++i)
    {
        const litryn_layout_unit amount = amounts[i];
        if ((amount > 0 && *width > INT64_MAX - amount) ||
            (amount < 0 && *width < INT64_MIN - amount))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *width += amount;
    }
    return LITRYN_OK;
}

static litryn_result tracking_add(builder *b, const litryn_line_compose_run *r, size_t end,
                                  size_t last, litryn_layout_unit *width)
{
    if (!litryn_fixed_tracking_asked(r) && !r->desired.word && !r->desired.letter)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_view v = building_view(b);
    for (size_t ci = r->first_cluster; ci < r->first_cluster + r->cluster_count && ci < end; ++ci)
    {
        TRY(cluster_tracking(b, &v, r, ci, last, width));
    }
    return LITRYN_OK;
}

/* The distance across run r from its edge facing its tab to its cluster c's edge facing it,
 * added: from its left edge to c's in a left-to-right paragraph, from its right edge to c's when
 * `right`. A run holds its clusters in logical order, shown reversed at an odd level, and glyph
 * geometry places them from its left edge, rounding each place once from the run's design units;
 * so the distance from the left is the clusters left of c scaled once, and from the right the
 * whole run's less those through c, each so scaled. Those clusters' fixed letter spacing, `last`
 * taking none, and desired spacing (LANGUAGE §6) are added. */
static litryn_result decimal_side(builder *b, const litryn_line_compose_run *r, size_t c,
                                  bool right, size_t last, litryn_layout_unit *width)
{
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_typesetting_glyph *glyphs = b->result->glyphs.data;
    const litryn_line_compose_view v = building_view(b);
    const bool tracked = litryn_fixed_tracking_asked(r) || r->desired.word || r->desired.letter;
    const bool reversed = r->level & 1u;
    int64_t before = 0;
    int64_t through = 0;
    int64_t whole = 0;
    for (size_t k = 0; k < r->cluster_count; ++k)
    {
        /* Left to right on the page. */
        const size_t ci = r->first_cluster + (reversed ? r->cluster_count - 1 - k : k);
        const bool left = reversed ? ci > c : ci < c;
        for (size_t g = clusters[ci].first_glyph;
             g < clusters[ci].first_glyph + clusters[ci].glyph_count; ++g)
        {
            const int64_t a = glyphs[g].x_advance;
            if ((a > 0 && whole > INT64_MAX - a) || (a < 0 && whole < INT64_MIN - a))
            {
                return LITRYN_ERROR_LIMIT;
            }
            whole += a;
        }
        before = left ? whole : before;
        through = left || ci == c ? whole : through;
        if (tracked && (right ? !left && ci != c : left))
        {
            TRY(cluster_tracking(b, &v, r, ci, last, width));
        }
    }
    litryn_layout_unit size;
    litryn_layout_unit value;
    TRY(litryn_layout_from_length(r->key.size, &size));
    if (right)
    {
        litryn_layout_unit all;
        litryn_layout_unit part;
        TRY(litryn_layout_scale_advance(whole, size, r->units_per_em, &all));
        TRY(litryn_layout_scale_advance(through, size, r->units_per_em, &part));
        if ((part < 0 && all > INT64_MAX + part) || (part > 0 && all < INT64_MIN + part))
        {
            return LITRYN_ERROR_LIMIT;
        }
        value = all - part;
    }
    else
    {
        TRY(litryn_layout_scale_advance(before, size, r->units_per_em, &value));
    }
    if (value < 0 || *width > INT64_MAX - value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width += value;
    return LITRYN_OK;
}

/* The width a decimal stop's text, runs [from, to) after its tab, holds between the tab and its
 * first full stop (logically first), added: measured on the page from the tab, so that full stop's
 * edge facing the tab stands at the stop in either direction (LANGUAGE §4). The whole text's
 * width when it has none. The runs between show in UAX #9 L2's order within the tab's segment,
 * the tab at the paragraph's level `base`: two runs keep their logical order on the page from the
 * start edge exactly when the lowest level from one to the other, both included, has base's
 * parity, as each reversal at a level up to that lowest one swaps them; within the full stop's
 * run, decimal_side measures on the page. */
static litryn_result decimal_prefix(builder *b, size_t from, size_t to, unsigned char base,
                                    size_t last, litryn_layout_unit *width)
{
    const litryn_line_compose_run *runs = b->result->runs.data;
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    size_t point_run = to;
    size_t point = SIZE_MAX;
    for (size_t k = from; k < to && point_run == to; ++k)
    {
        for (size_t c = runs[k].first_cluster; c < runs[k].first_cluster + runs[k].cluster_count;
             ++c)
        {
            if ((clusters[c].flags & LITRYN_TYPESETTING_CLUSTER_DECIMAL) &&
                (point == SIZE_MAX || clusters[c].logical_start < clusters[point].logical_start))
            {
                point_run = k;
                point = c;
            }
        }
    }
    if (point_run == to)
    {
        for (size_t k = from; k < to; ++k)
        {
            TRY(width_add(b, k, width));
            TRY(tracking_add(b, &runs[k], SIZE_MAX, last, width));
        }
        return LITRYN_OK;
    }
    unsigned char low = runs[point_run].level;
    for (size_t k = point_run; k-- > from;)
    {
        low = runs[k].level < low ? runs[k].level : low;
        if (((low ^ base) & 1u) == 0)
        {
            TRY(width_add(b, k, width));
            TRY(tracking_add(b, &runs[k], SIZE_MAX, last, width));
        }
    }
    low = runs[point_run].level;
    for (size_t k = point_run + 1; k < to; ++k)
    {
        low = runs[k].level < low ? runs[k].level : low;
        if ((low ^ base) & 1u)
        {
            TRY(width_add(b, k, width));
            TRY(tracking_add(b, &runs[k], SIZE_MAX, last, width));
        }
    }
    return decimal_side(b, &runs[point_run], point, base & 1u, last, width);
}

/* The leader of tab run ri (LANGUAGE §4), whose gap runs from pen, measured from its line's
 * content start, for advance: as many whole repetitions of the leader as fit there on a grid of
 * its width from the content start, shaped in the tab's own font and size, the rest of the gap
 * left empty. They are glyphs of the tab's cluster after its space (litryn_line_compose_run),
 * placed by glyph geometry; the glyphs of the line's later runs move up. None when the tab's font
 * cannot set the leader, or without a shaper. */
static litryn_result tab_leader(builder *b, size_t ri, litryn_layout_unit pen,
                                litryn_layout_unit advance, const unsigned char *leader,
                                size_t length)
{
    if (!length || pen < 0 || advance <= 0)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_run run = ((const litryn_line_compose_run *)b->result->runs.data)[ri];
    litryn_discretionary_leader q = {.utf8 = leader,
                                     .length = length,
                                     .key = run.key,
                                     .face = run.face,
                                     .script = run.script,
                                     .resolve_font = b->request->resolve_font,
                                     .font_user = b->request->font_user,
                                     .shape = b->request->shape,
                                     .shape_user = b->request->shape_user};
    TRY(litryn_typography_get_text(b->input.typography, run.key.family, &q.family));
    TRY(litryn_typography_get_text(b->input.typography, run.key.language, &q.language));
    TRY(litryn_typesetting_key_features(b->input.typography, &run.key, &q.features));
    litryn_vector shaped;
    TRY(litryn_vector_init(&shaped, b->result->allocator, sizeof(litryn_typesetting_shaper_glyph),
                           _Alignof(litryn_typesetting_shaper_glyph)));
    litryn_u32 upem = 0;
    bool found = false;
    litryn_result status = litryn_discretionary_shape_leader(&q, &shaped, &upem, &found);
    const litryn_typesetting_shaper_glyph *wire = shaped.data;
    const size_t m = found ? shaped.length : 0;
    /* Each glyph's place in a repetition, and the repetition's width, in design units. */
    int64_t design = 0;
    bool usable = status == LITRYN_OK && m && upem == run.units_per_em;
    for (size_t g = 0; usable && g < m; ++g)
    {
        /* Its place, design and its own offset, is stored as a 32-bit offset. */
        const int64_t place = design + wire[g].x_offset;
        usable = wire[g].x_advance >= 0 && design <= INT32_MAX - wire[g].x_advance &&
                 place >= INT32_MIN && place <= INT32_MAX;
        design += usable ? wire[g].x_advance : 0;
    }
    litryn_layout_unit size = 0;
    litryn_layout_unit width = 0;
    if (status == LITRYN_OK && usable)
    {
        status = litryn_layout_from_length(run.key.size, &size);
    }
    if (status == LITRYN_OK && usable)
    {
        status = litryn_layout_scale_advance(design, size, run.units_per_em, &width);
    }
    /* Whole repetitions on the grid: from the first multiple of width at or after pen to the
     * last that ends by the gap's end. */
    size_t repetitions = 0;
    litryn_layout_unit first = 0;
    if (status == LITRYN_OK && usable && width > 0 && pen <= INT64_MAX - advance)
    {
        const litryn_layout_unit from = pen / width + (pen % width != 0);
        const litryn_layout_unit to = (pen + advance) / width;
        if (to > from && (size_t)(to - from) <= (SIZE_MAX - 1) / m)
        {
            repetitions = (size_t)(to - from);
            first = from * width;
        }
    }
    const size_t added = repetitions * m;
    litryn_typesetting_glyph *glyphs = NULL;
    const size_t tail = b->result->glyphs.length;
    if (status == LITRYN_OK && added > SIZE_MAX - tail)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK && added)
    {
        /* Room for them at the end, then the later glyphs move up past them. */
        const litryn_typesetting_glyph none = {0};
        status = litryn_vector_reserve(&b->result->glyphs, tail + added);
        for (size_t k = 0; status == LITRYN_OK && k < added; ++k)
        {
            status = litryn_vector_append(&b->result->glyphs, &none, 1);
        }
        glyphs = b->result->glyphs.data;
    }
    if (status == LITRYN_OK && added)
    {
        litryn_line_compose_run *runs = b->result->runs.data;
        litryn_line_compose_cluster *clusters = b->result->clusters.data;
        litryn_line_compose_run *r = &runs[ri];
        const size_t at = r->first_glyph + r->glyph_count;
        memmove(glyphs + at + added, glyphs + at, (tail - at) * sizeof(*glyphs));
        const litryn_u32 cluster = narrow(b, r->first_cluster);
        for (size_t k = 0; k < repetitions; ++k)
        {
            int64_t x = 0;
            for (size_t g = 0; g < m; ++g)
            {
                glyphs[at + k * m + g] =
                    (litryn_typesetting_glyph){.glyph = (litryn_u32)wire[g].glyph,
                                               .x_offset = (int32_t)(x + wire[g].x_offset),
                                               .y_offset = (int32_t)wire[g].y_offset,
                                               .cluster = cluster};
                x += wire[g].x_advance;
            }
        }
        r->glyph_count += added;
        /* From the gap's left: its start edge's grid, mirrored in a right-to-left line, whose
         * gap starts at its right. */
        r->leader_start =
            litryn_typesetting_paragraph_at(&b->text, b->line_paragraph).base_level & 1u
                ? advance - (first - pen) - (litryn_layout_unit)repetitions * width
                : first - pen;
        r->leader_width = width;
        r->leader_first = narrow(b, r->glyph_count - added);
        r->leader_glyphs = narrow(b, m);
        clusters[r->first_cluster].glyph_count =
            narrow(b, clusters[r->first_cluster].glyph_count + added);
        for (size_t i = ri + 1; i < b->result->runs.length; ++i)
        {
            runs[i].first_glyph += added;
        }
        for (size_t i = r->first_cluster + r->cluster_count; i < b->result->clusters.length; ++i)
        {
            clusters[i].first_glyph = narrow(b, clusters[i].first_glyph + added);
        }
    }
    litryn_vector_destroy(&shaped);
    return status;
}

/* Each tab of the line from its first run (LANGUAGE §4): the distance from the pen, measured
 * from the line's content start, to the next stop; none for a tab ending its line. Stops fall every
 * four spaces of the tab's own font and size. Its advance is kept on its run, in layout units;
 * *added is their sum, which the line's width and the index's both lack. The pen counts the fixed
 * letter spacing before it, the line's last tracked cluster, `last`, taking none, and the desired
 * spacing before it (LANGUAGE §6). */
static litryn_result tab_fold(builder *b, size_t first_run, litryn_layout_unit measure, size_t last,
                              litryn_layout_unit *added)
{
    *added = 0;
    litryn_layout_unit pen = 0;
    litryn_line_compose_run *runs = b->result->runs.data;
    for (size_t i = first_run; i < b->result->runs.length; ++i)
    {
        litryn_line_compose_run *r = &runs[i];
        if (!r->tab)
        {
            TRY(width_add(b, i, &pen));
            TRY(tracking_add(b, r, SIZE_MAX, last, &pen));
            continue;
        }
        litryn_layout_unit size;
        litryn_layout_unit space;
        TRY(litryn_layout_from_length(r->key.size, &size));
        TRY(litryn_layout_scale_advance(r->tab_space, size, r->units_per_em, &space));
        if (space < 0 || space > INT64_MAX / 4)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_layout_unit advance = 0;
        size_t index = SIZE_MAX;
        litryn_tab_stops stops;
        if (!litryn_tab_table_stops(b->text.tab_lists, r->tab_stops, &stops))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A tab ending its line takes no advance, as trailing spaces take none, and no leader. */
        if (i + 1 < b->result->runs.length)
        {
            litryn_layout_unit stop;
            unsigned align;
            if (!litryn_tab_stop_next(&stops, space, measure, pen, &stop, &align, &index))
            {
                return LITRYN_ERROR_LIMIT;
            }
            /* The text after it, to the next tab or the line's end, for an end or centre stop;
             * to its first full stop for a decimal one, its order on the page from its paragraph's
             * level, at which the tab stands (UAX #9 L1). */
            size_t to = i + 1;
            while (to < b->result->runs.length && !runs[to].tab)
            {
                ++to;
            }
            litryn_layout_unit following = 0;
            if (align == LITRYN_TAB_ALIGN_DECIMAL)
            {
                TRY(decimal_prefix(
                    b, i + 1, to,
                    litryn_typesetting_paragraph_at(&b->text, b->line_paragraph).base_level, last,
                    &following));
            }
            for (size_t k = i + 1;
                 align != LITRYN_TAB_ALIGN_START && align != LITRYN_TAB_ALIGN_DECIMAL && k < to;
                 ++k)
            {
                TRY(width_add(b, k, &following));
                TRY(tracking_add(b, &runs[k], SIZE_MAX, last, &following));
            }
            advance = litryn_tab_advance(pen, stop, align, following);
        }
        r->tab_advance = advance;
        if (index < stops.count && stops.stop[index].leader_length && advance > 0 && !b->measuring)
        {
            TRY(tab_leader(b, i, pen, advance, stops.text + stops.stop[index].leader,
                           stops.stop[index].leader_length));
            runs = b->result->runs.data;
        }
        if (pen > INT64_MAX - advance || *added > INT64_MAX - advance)
        {
            return LITRYN_ERROR_LIMIT;
        }
        pen += advance;
        *added += advance;
    }
    return LITRYN_OK;
}

static size_t scalar_at(const builder *b, size_t byte);

/* The first of a soft-wrapped line's suppressed suffix, as justification suppresses it: its
 * trailing ordinary original word spaces; the end for any other line. */
static size_t suppressed_suffix(const builder *b, size_t first, size_t end, bool soft)
{
    if (!soft)
    {
        return end;
    }
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const litryn_line_compose_mapping *mappings = b->result->mappings.data;
    const unsigned char *bytes = b->result->bytes.data;
    size_t k = end;
    /* The space a break inside inline maths ends its line with (justification suppresses it). */
    if (k > first &&
        ((const litryn_line_compose_run *)b->result->runs.data)[clusters[k - 1].run].math_gap)
    {
        return k - 1;
    }
    while (k > first)
    {
        const litryn_line_compose_cluster *c = &clusters[k - 1];
        if (c->display_length != 1 || bytes[c->display_start] != 0x20)
        {
            break;
        }
        bool generated = false;
        for (size_t m = c->first_mapping; m < c->first_mapping + c->mapping_count; ++m)
        {
            const litryn_line_compose_mapping *map = &mappings[m];
            if (map->display_start <= c->display_start &&
                map->display_start + map->display_length > c->display_start)
            {
                generated = map->origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL;
                break;
            }
        }
        const size_t at = scalar_at(b, c->logical_start);
        if (generated || at >= b->text.scalar_count ||
            litryn_typesetting_scalar_at(&b->text, at).logical_start != c->logical_start ||
            litryn_typesetting_scalar_at(&b->text, at).value != 0x20 ||
            litryn_typesetting_scalar_at(&b->text, at).kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE)
        {
            break;
        }
        --k;
    }
    return k;
}

static litryn_result compose_line(builder *b, litryn_lineflow_line selection, bool transformed,
                                  litryn_layout_unit measure)
{
    b->line_paragraph = selection.paragraph;
    litryn_line_compose_line line = {.paragraph = selection.paragraph,
                                     .logical_start = selection.logical_start,
                                     .logical_length = selection.logical_length,
                                     .consumed_boundary = selection.consumed_boundary,
                                     .end = selection.end,
                                     .display_start = b->result->bytes.length,
                                     .max_inline_advance =
                                         measure ? measure : b->request->max_inline_advance,
                                     .first_run = b->result->runs.length,
                                     .first_mapping = b->result->mappings.length};
    size_t first_cluster = b->result->clusters.length;
    size_t start = line.logical_start;
    size_t end = start + line.logical_length;
    b->group_open = false;
    /* The width the patches and the index give, each run's slice of the line measured once with
     * the patch glyphs beside it (patch_measure, litryn_flow_width_joined). */
    litryn_layout_unit expected = 0;
    litryn_layout_unit middle = 0;
    litryn_layout_unit right_width = 0;
    litryn_layout_unit left_width = 0;
    litryn_flow_join before = {.run = SIZE_MAX};
    litryn_flow_join after = {.run = SIZE_MAX};
    litryn_flow_join unused;
    if (patch_present(&b->active))
    {
        if (patch_start(&b->active, 1) != start || patch_end(&b->active, 1) > end ||
            !patch_suffix_safe(&b->active, 1))
        {
            return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
        }
        TRY(patch_measure(b, &b->active, 1, &right_width, &unused, &before));
        TRY(copy_patch(b, &b->active, 1, &line.natural_advance));
        start = patch_end(&b->active, 1);
        ++b->report.work.prefix_lines;
    }
    size_t suffix = transformed ? patch_start(&b->pending, 0) : end;
    if (suffix < start)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    if (transformed)
    {
        TRY(patch_measure(b, &b->pending, 0, &left_width, &after, &unused));
    }
    TRY(litryn_flow_width_joined(b->engine, start, suffix, &before, &after, &middle));
    if ((middle > 0 && right_width > INT64_MAX - middle) ||
        (middle < 0 && right_width < INT64_MIN - middle) ||
        right_width + middle > INT64_MAX - left_width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected = right_width + middle + left_width;
    TRY(copy_initial(b, start, suffix, &line.natural_advance));
    if (transformed)
    {
        TRY(copy_patch(b, &b->pending, 0, &line.natural_advance));
    }
    /* The fixed letter spacing and desired spacing (LANGUAGE §6) and the tabs' advances, which
     * neither sum has yet: one fold over the line's runs gives both. */
    litryn_layout_unit tracking = 0;
    size_t last = SIZE_MAX;
    const litryn_line_compose_view building = building_view(b);
    TRY(litryn_fixed_tracking_line(&building, line.first_run,
                                   b->result->runs.length - line.first_run, &tracking, &last));
    b->desired_end = b->result->clusters.length;
    b->desired_suppressed = suppressed_suffix(b, first_cluster, b->desired_end,
                                              selection.end == LITRYN_LINEFLOW_SOFT_WRAP);
    TRY(litryn_desired_line(&building, first_cluster, b->desired_end, b->desired_suppressed,
                            &line.desired_advance));
    if ((line.desired_advance > 0 && tracking > INT64_MAX - line.desired_advance) ||
        (line.desired_advance < 0 && tracking < INT64_MIN - line.desired_advance))
    {
        return LITRYN_ERROR_LIMIT;
    }
    tracking += line.desired_advance;
    litryn_layout_unit tabs = 0;
    TRY(tab_fold(b, line.first_run, line.max_inline_advance, last, &tabs));
    if (expected > INT64_MAX - tabs || line.natural_advance > INT64_MAX - tabs)
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected += tabs;
    line.natural_advance += tabs;
    if ((tracking > 0 &&
         (expected > INT64_MAX - tracking || line.natural_advance > INT64_MAX - tracking)) ||
        (tracking < 0 &&
         (expected < INT64_MIN - tracking || line.natural_advance < INT64_MIN - tracking)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    expected += tracking;
    line.natural_advance += tracking;
    if (expected != line.natural_advance)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line.overfull = line.natural_advance > line.max_inline_advance;
    line.display_length = b->result->bytes.length - line.display_start;
    line.mapping_count = b->result->mappings.length - line.first_mapping;
    TRY(final_bidi(b, &line, first_cluster));
    TRY(litryn_vector_append(&b->result->lines, &line, 1));
    ++b->report.work.lines;
    if (line.overfull)
    {
        ++b->report.work.overfull;
    }
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    b->active = (patch_state){0};
    b->borrowed_active = false;
    if (transformed)
    {
        b->active = b->pending;
        b->pending = (patch_state){0};
        size_t bytes = patch_bytes(&b->active, 1);
        size_t count = b->active.reconstruction ? b->active.r.patches[1].cluster_count
                                                : b->active.d.patches[1].cluster_count;
        if (bytes > b->report.work.peak_active_bytes)
        {
            b->report.work.peak_active_bytes = bytes;
        }
        if (count > b->report.work.peak_active_clusters)
        {
            b->report.work.peak_active_clusters = count;
        }
    }
    return LITRYN_OK;
}

static size_t scalar_at(const builder *b, size_t byte)
{
    size_t lo = 0;
    size_t hi = b->text.scalar_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (litryn_typesetting_scalar_at(&b->text, mid).logical_start < byte)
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

/* Opportunity `i` of the analysis, one of paragraph `p`'s. */
static litryn_linebreak_opportunity opportunity(const litryn_linebreak_paragraph *p, size_t i)
{
    return litryn_linebreak_paragraph_opportunity(p, i - p->first_opportunity);
}

static litryn_result selected_line(builder *b, const litryn_line_plan_line *p,
                                   litryn_layout_unit continuation_measure)
{
    if (p->paragraph >= b->breaks.paragraph_count || p->continuation || p->measure < 0 ||
        continuation_measure < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_linebreak_paragraph paragraph_value =
        litryn_linebreak_paragraph_at(&b->breaks, p->paragraph);
    const litryn_linebreak_paragraph *paragraph = &paragraph_value;
    size_t end = paragraph->logical_start + paragraph->logical_length;
    if (p->logical_start < paragraph->logical_start || p->visible_end < p->logical_start ||
        p->consumed_boundary < p->visible_end || p->consumed_boundary > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->report.paragraph = p->paragraph;
    b->report.line_start = p->logical_start;
    b->report.boundary = p->consumed_boundary;
    b->selected = p;
    bool transformed = false, terminal = false, separator = false;
    litryn_flow_selection selection = {.boundary = p->consumed_boundary};
    if (p->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        if (p->source_index < paragraph->first_opportunity ||
            p->source_index - paragraph->first_opportunity >= paragraph->opportunity_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_linebreak_opportunity o_value = opportunity(paragraph, p->source_index);
        const litryn_linebreak_opportunity *o = &o_value;
        litryn_lineflow_end reason = o->hard_break         ? LITRYN_LINEFLOW_HARD_BREAK
                                     : o->separator_length ? LITRYN_LINEFLOW_UNICODE_FORCED_BREAK
                                     : o->terminal         ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                           : LITRYN_LINEFLOW_SOFT_WRAP;
        if (o->logical_boundary != p->consumed_boundary ||
            p->visible_end != (o->separator_length ? o->separator_start : o->logical_boundary) ||
            p->end != reason)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t si = scalar_at(b, o->logical_boundary);
        bool shy = si > 0 && litryn_typesetting_scalar_at(&b->text, si - 1).value == 0xad &&
                   litryn_typesetting_scalar_at(&b->text, si - 1).logical_start >= p->logical_start;
        transformed = shy || o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE;
        selection.reason = shy ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING;
        terminal = o->terminal;
        separator = o->separator_length != 0;
    }
    else if (p->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
    {
        if (p->end != LITRYN_LINEFLOW_SOFT_WRAP || p->visible_end != p->consumed_boundary ||
            p->consumed_boundary <= p->logical_start || p->consumed_boundary >= end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        transformed = true;
        selection.reason = LITRYN_LINEFLOW_SOFT_HYPHEN;
    }
    else
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t floor = patch_present(&b->active) ? patch_end(&b->active, 1) : p->logical_start;
    if (floor > p->visible_end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    if (transformed)
    {
        TRY(reconstruct(b, &selection, p->logical_start, floor));
    }
    else
    {
        ++b->report.work.safe_selections;
    }
    litryn_lineflow_line line = {.paragraph = p->paragraph,
                                 .logical_start = p->logical_start,
                                 .logical_length = p->visible_end - p->logical_start,
                                 .consumed_boundary = p->consumed_boundary,
                                 .end = p->end};
    TRY(compose_line(b, line, transformed, p->measure));
    if (terminal && (separator || (patch_present(&b->active) && patch_bytes(&b->active, 1))))
    {
        line = (litryn_lineflow_line){.paragraph = p->paragraph,
                                      .logical_start = p->consumed_boundary,
                                      .consumed_boundary = p->consumed_boundary,
                                      .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        TRY(compose_line(b, line, false, continuation_measure));
    }
    if (terminal)
    {
        patch_destroy(&b->active);
    }
    b->selected = NULL;
    return LITRYN_OK;
}

static litryn_result build_paragraph(builder *, size_t);

/* This composition's array lengths as the next paragraph starts, and that paragraph's logical
 * start: its paragraph_base. */
static paragraph_base base_now(const builder *b, size_t logical)
{
    const litryn_line_compose_result *r = b->result;
    return (paragraph_base){.bytes = r->bytes.length,
                            .lines = r->lines.length,
                            .mappings = r->mappings.length,
                            .fragments = r->runs.length,
                            .runs = b->final_runs.length,
                            .glyphs = r->glyphs.length,
                            .clusters = r->clusters.length,
                            .bidi = r->bidi.length,
                            .visual = r->visual.length,
                            .logical = logical};
}

/* Where an earlier composition's paragraph is: the chunk holding its records of each piece kind,
 * and what that chunk's numbers add to become the composition's (zero for its own records). */
typedef struct paragraph_source
{
    const litryn_line_compose_result *chunk;
    paragraph_base delta;
    size_t input_paragraphs; /* litryn_line_compose_piece.input_paragraphs */
    size_t record;           /* Its record's place among the chunk's. */
    size_t end;              /* Past the last of o's paragraphs the chunk holds there. */
    paragraph_base from, to; /* Its bases and the next, as the chunk numbers them. */
} paragraph_source;

static paragraph_base piece_delta(const litryn_line_compose_piece *p)
{
    return (paragraph_base){.bytes = p->delta[LITRYN_LINE_COMPOSE_BYTES],
                            .lines = p->delta[LITRYN_LINE_COMPOSE_LINES],
                            .mappings = p->delta[LITRYN_LINE_COMPOSE_MAPPINGS],
                            .fragments = p->fragments,
                            .runs = p->delta[LITRYN_LINE_COMPOSE_RUNS],
                            .glyphs = p->delta[LITRYN_LINE_COMPOSE_GLYPHS],
                            .clusters = p->delta[LITRYN_LINE_COMPOSE_CLUSTERS],
                            .bidi = p->delta[LITRYN_LINE_COMPOSE_BIDI],
                            .visual = p->delta[LITRYN_LINE_COMPOSE_VISUAL],
                            .logical = p->logical};
}

/* Paragraph q of o: a piece holds every record of one or more whole paragraphs. */
static paragraph_source locate(const litryn_line_compose_result *o, size_t q)
{
    const litryn_line_compose_piece *ps = o->pieces.data;
    size_t lo = 0;
    size_t hi = o->pieces.length;
    if (!hi)
    {
        return (paragraph_source){.chunk = o, .record = q, .end = o->paragraphs.length};
    }
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (ps[mid].first[LITRYN_LINE_COMPOSE_PARAGRAPHS] <= q)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return (paragraph_source){.chunk = ps[lo].chunk,
                              .delta = piece_delta(&ps[lo]),
                              .input_paragraphs = ps[lo].input_paragraphs,
                              .record = q - ps[lo].delta[LITRYN_LINE_COMPOSE_PARAGRAPHS],
                              .end = ps[lo].end[LITRYN_LINE_COMPOSE_PARAGRAPHS]};
}

/* o's paragraphs. */
static size_t paragraphs_of(const litryn_line_compose_result *o)
{
    return o->pieces.length ? o->paragraph_count : o->paragraphs.length;
}

static paragraph_base base_sub(paragraph_base x, paragraph_base y)
{
    return (paragraph_base){x.bytes - y.bytes,         x.lines - y.lines, x.mappings - y.mappings,
                            x.fragments - y.fragments, x.runs - y.runs,   x.glyphs - y.glyphs,
                            x.clusters - y.clusters,   x.bidi - y.bidi,   x.visual - y.visual,
                            x.logical - y.logical};
}

static paragraph_base base_add(paragraph_base x, paragraph_base y)
{
    return (paragraph_base){x.bytes + y.bytes,         x.lines + y.lines, x.mappings + y.mappings,
                            x.fragments + y.fragments, x.runs + y.runs,   x.glyphs + y.glyphs,
                            x.clusters + y.clusters,   x.bidi + y.bidi,   x.visual + y.visual,
                            x.logical + y.logical};
}

static bool base_equal(paragraph_base x, paragraph_base y)
{
    return x.bytes == y.bytes && x.lines == y.lines && x.mappings == y.mappings &&
           x.fragments == y.fragments && x.runs == y.runs && x.glyphs == y.glyphs &&
           x.clusters == y.clusters && x.bidi == y.bidi && x.visual == y.visual &&
           x.logical == y.logical;
}

/* Earlier paragraphs [q, q + n) of o, which one chunk holds (n at most src->end - q): that chunk,
 * the bases there of q and of the paragraph past them, ordered, and their records of each piece
 * kind within the chunk. */
static bool paragraphs_in(const litryn_line_compose_result *o, size_t q, size_t n,
                          paragraph_source *src)
{
    if (q >= paragraphs_of(o) || n == 0)
    {
        return false;
    }
    *src = locate(o, q);
    const litryn_line_compose_result *c = src->chunk;
    if (src->end <= q || n > src->end - q || src->record + n >= c->bases.length)
    {
        return false;
    }
    const paragraph_base f = ((const paragraph_base *)c->bases.data)[src->record];
    const paragraph_base t = ((const paragraph_base *)c->bases.data)[src->record + n];
    src->from = f;
    src->to = t;
    const litryn_line_compose_piece whole = chunk_piece(c);
    return f.bytes <= t.bytes && t.bytes <= c->bytes.length && f.mappings <= t.mappings &&
           t.mappings <= c->mappings.length && f.fragments <= t.fragments && f.runs <= t.runs &&
           t.runs <= c->runs.length && f.glyphs <= t.glyphs &&
           t.glyphs <= whole.end[LITRYN_LINE_COMPOSE_GLYPHS] && f.clusters <= t.clusters &&
           t.clusters <= whole.end[LITRYN_LINE_COMPOSE_CLUSTERS] && f.visual <= t.visual &&
           t.visual <= c->visual.length && f.lines <= t.lines && t.lines <= c->lines.length &&
           f.bidi <= t.bidi && t.bidi <= c->bidi.length;
}

/* Earlier paragraph q of o (paragraphs_in, one paragraph). */
static bool paragraph_in(const litryn_line_compose_result *o, size_t q, paragraph_source *src)
{
    return paragraphs_in(o, q, 1, src);
}

/* The base of o's paragraph q, as o numbers its records: past its last paragraph, its totals. */
static bool base_of(const litryn_line_compose_result *o, size_t q, paragraph_base *out)
{
    if (q == paragraphs_of(o))
    {
        *out = o->pieces.length ? o->total
                                : ((const paragraph_base *)o->bases.data)[o->bases.length - 1];
        return o->pieces.length || o->bases.length;
    }
    paragraph_source src;
    if (!paragraph_in(o, q, &src))
    {
        return false;
    }
    *out = base_add(src.from, src.delta);
    return true;
}

/* Earlier paragraph q's lines must be the plan's for input paragraph pi from `at`, as many, and
 * under the reuse's `verify` the same relative to their paragraphs; *count is their number. */
static litryn_result lines_match(const builder *b, const litryn_line_compose_result *o,
                                 const litryn_line_plan *plan, size_t at, size_t pi, size_t q,
                                 size_t *count_out)
{
    paragraph_source src;
    if (!paragraph_in(o, q, &src))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* As the chunk holding them numbers them. */
    const paragraph_base from = src.from;
    const paragraph_base to = src.to;
    const size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
    const size_t count = to.lines - from.lines;
    const litryn_line_compose_line *was =
        (const litryn_line_compose_line *)src.chunk->lines.data + from.lines;
    if (count > plan->line_count - at ||
        (at + count < plan->line_count &&
         litryn_line_plan_at(plan, at + count).line.paragraph == pi) ||
        (count && (litryn_line_plan_at(plan, at).line.paragraph != pi ||
                   litryn_line_plan_at(plan, at + count - 1).line.paragraph != pi)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; b->request->reuse->verify && k < count; ++k)
    {
        const litryn_line_selection selection = litryn_line_plan_at(plan, at + k);
        const litryn_line_plan_line *l = &selection.line;
        const litryn_line_compose_line *x = &was[k];
        if (l->paragraph != pi || l->logical_start < start || x->logical_start < from.logical ||
            l->consumed_boundary < start || x->consumed_boundary < from.logical ||
            l->logical_start - start != x->logical_start - from.logical ||
            l->consumed_boundary - start != x->consumed_boundary - from.logical ||
            l->end != x->end ||
            x->max_inline_advance != (l->measure ? l->measure : b->request->max_inline_advance) ||
            !litryn_line_origin_equal(x->origin, selection.origin))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *count_out = count;
    return LITRYN_OK;
}

/* A run of paragraphs taken by reference: *lines is their earlier lines' number. Inside the plan's
 * paragraphs (`at` given) they are the plan's from *at on, which they pass: under the reuse's
 * `verify` each paragraph's lines as lines_match checks them, else as many lines of the run's
 * paragraphs and the next line past them. */
static litryn_result run_lines(const builder *b, const litryn_line_compose_result *o,
                               const litryn_line_plan *plan, size_t *at,
                               const litryn_line_compose_take *run, size_t *lines)
{
    *lines = 0;
    if (at && b->request->reuse->verify)
    {
        for (size_t k = 0; k < run->count; ++k)
        {
            size_t count = 0;
            TRY(lines_match(b, o, plan, *at, run->paragraph + k, run->earlier + k, &count));
            *at += count;
            *lines += count;
        }
        return LITRYN_OK;
    }
    paragraph_base from;
    paragraph_base to;
    if (!base_of(o, run->earlier, &from) || !base_of(o, run->earlier + run->count, &to) ||
        to.lines < from.lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = to.lines - from.lines;
    if (at)
    {
        const size_t end = run->paragraph + run->count;
        if (count > plan->line_count - *at ||
            (count && (litryn_line_plan_at(plan, *at).line.paragraph < run->paragraph ||
                       litryn_line_plan_at(plan, *at + count - 1).line.paragraph >= end)) ||
            (*at + count < plan->line_count &&
             litryn_line_plan_at(plan, *at + count).line.paragraph < end))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *at += count;
    }
    *lines = count;
    return LITRYN_OK;
}

/* Earlier composition paragraph q as input paragraph pi: its plan lines (from *at) must be q's
 * lines in count, extent and end, relative to their paragraphs; then every record of q is appended
 * with each index moved from q's base to this composition's and each logical offset from q's start
 * to pi's. Shaping runs are numbered on as composing pi would number them. */
static litryn_result copy_paragraph(builder *b, const litryn_line_plan *plan, size_t *at, size_t pi,
                                    size_t q)
{
    const litryn_line_compose_result *o = b->request->reuse->previous;
    if (patch_present(&b->active) || patch_present(&b->pending))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t count = 0;
    TRY(lines_match(b, o, plan, *at, pi, q, &count));
    paragraph_source src;
    if (!paragraph_in(o, q, &src))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* As the chunk holding them numbers them, which its records use. */
    const paragraph_base cf = src.from;
    const paragraph_base ct = src.to;
    const litryn_line_compose_result *c = src.chunk;
    const size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
    const paragraph_base now = base_now(b, start);
#define CMOVE(value, field) ((value) - cf.field + now.field)
/* Each array's slice is appended at once, then rebased in place. */
#define SLICE(into, from_items, first, last, T, out) \
    do \
    { \
        const size_t base_ = (into)->length; \
        TRY(litryn_vector_append((into), (const T *)(from_items) + (first), (last) - (first))); \
        (out) = (T *)(into)->data + base_; \
    } while (0)
    TRY(litryn_vector_append(&b->result->bytes, (const unsigned char *)c->bytes.data + cf.bytes,
                             ct.bytes - cf.bytes));
    litryn_line_compose_line *lines;
    SLICE(&b->result->lines, c->lines.data, cf.lines, ct.lines, litryn_line_compose_line, lines);
    for (size_t k = 0; k < count; ++k)
    {
        litryn_line_compose_line *x = &lines[k];
        x->paragraph = pi;
        x->logical_start = CMOVE(x->logical_start, logical);
        x->consumed_boundary = CMOVE(x->consumed_boundary, logical);
        x->display_start = CMOVE(x->display_start, bytes);
        x->first_run = CMOVE(x->first_run, runs);
        x->first_mapping = CMOVE(x->first_mapping, mappings);
        x->first_bidi_run = CMOVE(x->first_bidi_run, bidi);
        x->first_visual_cluster = CMOVE(x->first_visual_cluster, visual);
        x->origin = litryn_line_plan_at(plan, *at + k).origin;
    }
    litryn_line_compose_mapping *maps;
    SLICE(&b->result->mappings, c->mappings.data, cf.mappings, ct.mappings,
          litryn_line_compose_mapping, maps);
    for (size_t i = 0; i < ct.mappings - cf.mappings; ++i)
    {
        litryn_line_compose_mapping *x = &maps[i];
        x->line = CMOVE(x->line, lines);
        x->display_start = CMOVE(x->display_start, bytes);
        x->logical_start = CMOVE(x->logical_start, logical);
    }
    litryn_line_compose_run *runs;
    SLICE(&b->final_runs, c->runs.data, cf.runs, ct.runs, litryn_line_compose_run, runs);
    for (size_t i = 0; i < ct.runs - cf.runs; ++i)
    {
        litryn_line_compose_run *x = &runs[i];
        x->line = CMOVE(x->line, lines);
        x->display_start = CMOVE(x->display_start, bytes);
        x->first_glyph = CMOVE(x->first_glyph, glyphs);
        x->first_cluster = CMOVE(x->first_cluster, clusters);
        x->measurement_fragment = CMOVE(x->measurement_fragment, fragments);
    }
    /* The shaping runs composing pi would have made: only their count is ever read again. */
    const size_t fragments = ct.fragments - cf.fragments;
    if (fragments)
    {
        TRY(litryn_vector_reserve(&b->result->runs, b->result->runs.length + fragments));
        memset((litryn_line_compose_run *)b->result->runs.data + b->result->runs.length, 0,
               fragments * sizeof(litryn_line_compose_run));
        b->result->runs.length += fragments;
    }
    litryn_typesetting_glyph *glyphs;
    litryn_line_compose_cluster *clusters;
    if (c->shared)
    {
        /* Its records as the chunk numbers them, some read from shaping. */
        const litryn_line_compose_piece whole = chunk_piece(c);
        TRY(litryn_vector_reserve(&b->result->glyphs,
                                  b->result->glyphs.length + ct.glyphs - cf.glyphs));
        TRY(litryn_vector_reserve(&b->result->clusters,
                                  b->result->clusters.length + ct.clusters - cf.clusters));
        glyphs = (litryn_typesetting_glyph *)b->result->glyphs.data + b->result->glyphs.length;
        clusters =
            (litryn_line_compose_cluster *)b->result->clusters.data + b->result->clusters.length;
        for (size_t i = cf.glyphs; i < ct.glyphs; ++i)
        {
            glyphs[i - cf.glyphs] = litryn_line_compose_chunk_glyph(&whole, i);
        }
        for (size_t i = cf.clusters; i < ct.clusters; ++i)
        {
            clusters[i - cf.clusters] = litryn_line_compose_chunk_cluster(&whole, i);
        }
        b->result->glyphs.length += ct.glyphs - cf.glyphs;
        b->result->clusters.length += ct.clusters - cf.clusters;
    }
    else
    {
        SLICE(&b->result->glyphs, c->glyphs.data, cf.glyphs, ct.glyphs, litryn_typesetting_glyph,
              glyphs);
        SLICE(&b->result->clusters, c->clusters.data, cf.clusters, ct.clusters,
              litryn_line_compose_cluster, clusters);
    }
    for (size_t i = 0; i < ct.glyphs - cf.glyphs; ++i)
    {
        glyphs[i].cluster = narrow(b, CMOVE((size_t)glyphs[i].cluster, clusters));
    }
    for (size_t i = 0; i < ct.clusters - cf.clusters; ++i)
    {
        litryn_line_compose_cluster *x = &clusters[i];
        x->run = narrow(b, CMOVE((size_t)x->run, runs));
        x->display_start = CMOVE(x->display_start, bytes);
        x->logical_start = CMOVE(x->logical_start, logical);
        x->first_glyph = narrow(b, CMOVE((size_t)x->first_glyph, glyphs));
        x->first_mapping = narrow(b, CMOVE((size_t)x->first_mapping, mappings));
        if (x->bidi_run != LITRYN_LINE_COMPOSE_NONE)
        {
            x->bidi_run = narrow(b, CMOVE((size_t)x->bidi_run, bidi));
        }
    }
    litryn_line_compose_bidi_run *bidi;
    SLICE(&b->result->bidi, c->bidi.data, cf.bidi, ct.bidi, litryn_line_compose_bidi_run, bidi);
    for (size_t i = 0; i < ct.bidi - cf.bidi; ++i)
    {
        litryn_line_compose_bidi_run *x = &bidi[i];
        x->line = CMOVE(x->line, lines);
        x->logical_start = CMOVE(x->logical_start, logical);
        x->first_visual_cluster = CMOVE(x->first_visual_cluster, visual);
    }
    litryn_line_compose_visual_cluster *visual;
    SLICE(&b->result->visual, c->visual.data, cf.visual, ct.visual,
          litryn_line_compose_visual_cluster, visual);
    for (size_t i = 0; i < ct.visual - cf.visual; ++i)
    {
        visual[i].cluster = narrow(b, CMOVE((size_t)visual[i].cluster, clusters));
    }
#undef SLICE
#undef CMOVE
    const litryn_lineflow_paragraph record = {
        .input_paragraph = pi, .first_line = now.lines, .line_count = count};
    TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    *at += count;
    b->report.work.lines += count;
    ++b->report.work.paragraphs;
    ++b->report.work.copied_paragraphs;
    return LITRYN_OK;
}

static litryn_result piece_hold(litryn_vector *held, const litryn_line_compose_result *chunk)
{
    litryn_line_compose_result *const *hs = held->data;
    for (size_t i = held->length; i-- > 0;)
    {
        if (hs[i] == chunk)
        {
            return LITRYN_OK;
        }
    }
    return litryn_vector_append(held, &chunk, 1);
}

/* The composition from its paragraphs: each composed one's records from this build's arrays (its
 * own bases `own`, one per paragraph and one more), each taken one's from the earlier composition
 * o by reference, the pieces their records stand in, lines and bidi runs among them; and its
 * paragraph records and bases, numbered as its own. Everything that can fail is done before the
 * result changes. */
/* x, then y: the lines x kept, those y kept again. A line in both fronts stays in place; one in
 * x's tail that y's tail moves again moves by both differences (modular, as each is); every other
 * line is in neither part. */
static litryn_line_compose_patch patch_then(const litryn_line_compose_patch *x,
                                            const litryn_line_compose_patch *y)
{
    /* The middle result's lines from `u` on are in x's tail and in y's. */
    const size_t u = x->tail_to > y->tail_from ? x->tail_to : y->tail_from;
    return (litryn_line_compose_patch){
        .stamp = y->stamp,
        .origin = y->origin,
        .from = x->from,
        .from_origin = x->from_origin,
        .front_lines = x->front_lines < y->front_lines ? x->front_lines : y->front_lines,
        .front_logical = x->front_logical && y->front_logical,
        .tail_from = u - x->lines,
        .tail_to = u + y->lines,
        .lines = x->lines + y->lines,
        .clusters = x->clusters + y->clusters,
        .fragments = x->fragments + y->fragments,
        .glyphs = x->glyphs + y->glyphs,
        .mappings = x->mappings + y->mappings,
        .bytes = x->bytes + y->bytes,
        .logical = x->logical + y->logical,
        .tail_logical = x->tail_logical && y->tail_logical};
}

/* The patch from the result stamped `reach` a build keeps that patched o by p (every line kept
 * when `same`): p itself when o is that result, else what o keeps from it (its reach, its own
 * patch, or its origin's, whose lines are o's) then p. */
static litryn_line_compose_patch reached(const litryn_line_compose_result *o,
                                         const litryn_line_compose_patch *p, bool same,
                                         litryn_u64 reach)
{
    if (!reach || !p->from || p->from == reach)
    {
        return p->from && p->from == reach ? *p : (litryn_line_compose_patch){0};
    }
    litryn_line_compose_patch was = o->reach.from == reach   ? o->reach
                                    : o->patch.from == reach ? o->patch
                                    : o->origin_patch.from == reach
                                        ? o->origin_patch
                                        : (litryn_line_compose_patch){0};
    if (!was.from || !same)
    {
        return was.from ? patch_then(&was, p) : was;
    }
    was.stamp = p->stamp;
    was.origin = p->origin;
    return was;
}

static litryn_result assemble(builder *b, const litryn_line_compose_result *o,
                              const paragraph_base *own)
{
    litryn_line_compose_result *t = b->result;
    const size_t now = b->breaks.paragraph_count;
    const litryn_line_compose_take *takes = b->request->reuse->takes;
    const size_t take_count = b->request->reuse->take_count;
    const size_t was = paragraphs_of(o);
    litryn_allocator a = t->allocator;
    litryn_vector pieces = {0};
    litryn_vector held = {0};
    litryn_result s = litryn_vector_init(&pieces, a, sizeof(litryn_line_compose_piece),
                                         _Alignof(litryn_line_compose_piece));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&held, a, sizeof(litryn_line_compose_result *),
                               _Alignof(litryn_line_compose_result *));
    }
    bool front_logical = true;
    bool tail_logical = true;
    size_t tail_shift = 0;
    /* The paragraphs taken from the same places from the front, and from the back. */
    size_t front = 0;
    for (size_t k = 0; k < take_count && takes[k].paragraph == front && takes[k].earlier == front;
         ++k)
    {
        front += takes[k].count;
    }
    size_t back = 0;
    for (size_t k = take_count; k-- > 0;)
    {
        if (takes[k].paragraph + takes[k].count != now - back ||
            takes[k].earlier + takes[k].count != was - back)
        {
            break;
        }
        back += takes[k].count;
    }
    back = back < now - front ? back : now - front;
    back = back < was - front ? back : was - front;
    paragraph_base at = {0};
    paragraph_base tail_now = {0}; /* This composition's base of its first paragraph in back. */
    size_t record = 0;             /* Of its own records, the next. */
    size_t taken = 0;
    size_t k = 0;    /* The next take, */
    size_t into = 0; /* and how many of its paragraphs are passed. */
    for (size_t pi = 0, n = 1; s == LITRYN_OK && pi < now; pi += n)
    {
        at.logical = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
        if (pi == now - back)
        {
            tail_now = at;
        }
        /* The paragraphs from pi that one chunk holds in order, apart from the front and back. */
        const size_t stop = pi < front ? front : pi < now - back ? now - back : now;
        paragraph_source src = {.chunk = t, .record = record};
        const bool take = k < take_count && takes[k].paragraph + into == pi;
        const size_t q = take ? takes[k].earlier + into : SIZE_MAX;
        if (!take)
        {
            n = (k < take_count ? takes[k].paragraph : now) - pi;
            n = n < stop - pi ? n : stop - pi;
            src.from = own[record];
            src.to = own[record + n];
            record += n;
        }
        else
        {
            const paragraph_source first = locate(o, q);
            n = takes[k].count - into;
            n = n < stop - pi ? n : stop - pi;
            n = first.end > q && n > first.end - q ? first.end - q : n;
            /* As many as their logical offsets keep apart as they were, else one. */
            if (!paragraphs_in(o, q, n, &src) ||
                (n > 1 &&
                 src.to.logical - src.from.logical !=
                     (pi + n < now ? litryn_typesetting_paragraph_at(&b->text, pi + n).logical_start
                                   : b->input.utf8_length) -
                         at.logical))
            {
                n = 1;
                if (!paragraph_in(o, q, &src))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
            }
            into += n;
            if (into == takes[k].count)
            {
                ++k;
                into = 0;
            }
            /* Of the paragraphs' logical offsets, from their source's. */
            const size_t shift = at.logical - (src.from.logical + src.delta.logical);
            if (pi < front)
            {
                front_logical = front_logical && shift == 0;
            }
            else if (pi >= now - back)
            {
                tail_logical = tail_logical && (pi == now - back || shift == tail_shift);
                tail_shift = shift;
            }
            taken += n;
        }
        /* The chunk's numbers to this composition's (a composed paragraph's logical offsets are
         * at its place), and what its records' input paragraphs add. */
        const paragraph_base chunk_delta = base_sub(at, src.from);
        const size_t input_now = q == SIZE_MAX ? 0 : src.input_paragraphs + (pi - q);
        const size_t record_delta = pi - src.record;
        const paragraph_base next = base_add(at, base_sub(src.to, src.from));
        litryn_line_compose_piece *last =
            pieces.length ? (litryn_line_compose_piece *)pieces.data + pieces.length - 1 : NULL;
        if (last && last->chunk == src.chunk && base_equal(piece_delta(last), chunk_delta) &&
            last->input_paragraphs == input_now &&
            last->delta[LITRYN_LINE_COMPOSE_PARAGRAPHS] == record_delta)
        {
            last->end[LITRYN_LINE_COMPOSE_BYTES] = next.bytes;
            last->end[LITRYN_LINE_COMPOSE_MAPPINGS] = next.mappings;
            last->end[LITRYN_LINE_COMPOSE_RUNS] = next.runs;
            last->end[LITRYN_LINE_COMPOSE_GLYPHS] = next.glyphs;
            last->end[LITRYN_LINE_COMPOSE_CLUSTERS] = next.clusters;
            last->end[LITRYN_LINE_COMPOSE_VISUAL] = next.visual;
            last->end[LITRYN_LINE_COMPOSE_LINES] = next.lines;
            last->end[LITRYN_LINE_COMPOSE_BIDI] = next.bidi;
            last->end[LITRYN_LINE_COMPOSE_PARAGRAPHS] = pi + n;
        }
        else
        {
            const litryn_line_compose_result *c = src.chunk;
            const litryn_line_compose_piece piece = {
                .bytes = c->bytes.data,
                .mappings = c->mappings.data,
                .runs = c->runs.data,
                .glyphs = c->glyphs.data,
                .clusters = c->clusters.data,
                .visual = c->visual.data,
                .lines = c->lines.data,
                .bidi_runs = c->bidi.data,
                .paragraphs = c->paragraphs.data,
                .shared = c->shared,
                .run_index = {c->run_index[0].data, c->run_index[1].data},
                .first = {at.bytes, at.mappings, at.runs, at.glyphs, at.clusters, at.visual,
                          at.lines, at.bidi, pi},
                .end = {next.bytes, next.mappings, next.runs, next.glyphs, next.clusters,
                        next.visual, next.lines, next.bidi, pi + n},
                .delta = {chunk_delta.bytes, chunk_delta.mappings, chunk_delta.runs,
                          chunk_delta.glyphs, chunk_delta.clusters, chunk_delta.visual,
                          chunk_delta.lines, chunk_delta.bidi, record_delta},
                .fragments = chunk_delta.fragments,
                .logical = chunk_delta.logical,
                .input_paragraphs = input_now,
                .chunk = c};
            s = litryn_vector_append(&pieces, &piece, 1);
            if (s == LITRYN_OK && c != t)
            {
                s = piece_hold(&held, c);
            }
        }
        at = next;
    }
    at.logical = b->input.utf8_length;
    if (back == 0)
    {
        tail_now = at;
    }
    paragraph_base head = {0};
    paragraph_base tail = {0};
    if (s == LITRYN_OK && (!base_of(o, front, &head) || !base_of(o, was - back, &tail)))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK &&
        (at.glyphs >= LITRYN_LINE_COMPOSE_NONE || at.clusters >= LITRYN_LINE_COMPOSE_NONE ||
         at.runs >= LITRYN_LINE_COMPOSE_NONE || at.mappings >= LITRYN_LINE_COMPOSE_NONE ||
         at.bidi >= LITRYN_LINE_COMPOSE_NONE))
    {
        s = LITRYN_ERROR_LIMIT; /* The clusters' 32-bit indexes. */
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&pieces);
        litryn_vector_destroy(&held);
        return s;
    }
    /* Nothing fails from here. */
    litryn_line_compose_result *const *hs = held.data;
    for (size_t i = 0; i < held.length; ++i)
    {
        ++hs[i]->chunk_references;
    }
    t->pieces = pieces;
    t->held = held;
    t->paragraph_count = now;
    t->total = at;
    const litryn_u64 patched = o->patch.stamp;
    const litryn_u64 stamp = b->request->stamp;
    if (stamp && patched && front + back)
    {
        const paragraph_base moved = base_sub(tail_now, tail);
        /* Every line kept in place: this result's lines are the patched one's. */
        const bool same = front == now && now == was && front_logical;
        const litryn_u64 was_origin = o->patch.origin ? o->patch.origin : patched;
        t->patch = (litryn_line_compose_patch){.stamp = stamp,
                                               .origin = same ? was_origin : stamp,
                                               .from = patched,
                                               .from_origin = was_origin,
                                               .front_lines = head.lines,
                                               .front_logical = front_logical,
                                               .tail_from = tail.lines,
                                               .tail_to = tail.lines + moved.lines,
                                               .lines = moved.lines,
                                               .clusters = moved.clusters,
                                               .fragments = moved.fragments,
                                               .glyphs = moved.glyphs,
                                               .mappings = moved.mappings,
                                               .bytes = moved.bytes,
                                               .logical = back ? tail_shift : 0,
                                               .tail_logical = tail_logical};
        t->origin_patch = same && o->origin_patch.stamp ? o->origin_patch : t->patch;
        t->reach = reached(o, &t->patch, same, b->request->reach);
        b->joined = true;
    }
    b->report.work.copied_paragraphs += taken;
    b->report.work.paragraphs += taken;
    return LITRYN_OK;
}

static litryn_result build_plan(builder *b, const litryn_line_plan *plan, bool mixed)
{
    if (plan->linebreak != b->request->linebreak || !litryn_line_plan_valid(plan))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->planned = true;
    const litryn_line_compose_reuse *reuse = b->request->reuse;
    const size_t now = b->breaks.paragraph_count;
    const litryn_line_compose_take *takes = reuse ? reuse->takes : NULL;
    const size_t take_count = reuse ? reuse->take_count : 0;
    const size_t plan_from = reuse && reuse->plan_to ? reuse->plan_from : 0;
    const size_t plan_to = reuse && reuse->plan_to ? reuse->plan_to : now;
    if (reuse && (mixed || !reuse->previous || (take_count && !takes) || plan_from > plan_to ||
                  plan_to > now))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t t = 0; t < take_count; ++t)
    {
        const litryn_line_compose_take *x = &takes[t];
        const size_t was = paragraphs_of(reuse->previous);
        if (!x->count || x->paragraph > now || x->count > now - x->paragraph || x->earlier > was ||
            x->count > was - x->earlier ||
            (t && x->paragraph < takes[t - 1].paragraph + takes[t - 1].count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The earlier composition's paragraphs taken by reference (its pieces), not copied. */
    const litryn_line_compose_result *shared =
        reuse && reuse->share &&
                litryn_line_compose_same_allocator(reuse->previous, b->result->allocator)
            ? reuse->previous
            : NULL;
    if (shared && shared->bases.length == 0)
    {
        shared = NULL;
    }
    /* Every paragraph is composed: about one byte, cluster and glyph out per one in, and a few
     * more per line for a hyphen or a replacement. Reserving that once spares growth copying
     * the arrays again and again (about 200 MB per composition at 440 pages); a capacity changes
     * no result, so an estimate that falls short only grows as before. A composition sharing an
     * earlier one's paragraphs composes only the others. */
    const size_t lines = plan->line_count;
    if (!shared && lines <= (SIZE_MAX - b->input.utf8_length) / 8 &&
        lines <= (SIZE_MAX - b->text.glyph_count) / 4 &&
        lines <= (SIZE_MAX - b->text.cluster_count) / 2)
    {
        TRY(litryn_vector_reserve_exact(&b->result->bytes, b->input.utf8_length + 8 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->glyphs, b->text.glyph_count + 4 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->clusters, b->text.cluster_count + 2 * lines));
        TRY(litryn_vector_reserve_exact(&b->result->lines, lines));
        TRY(litryn_vector_reserve_exact(&b->result->paragraphs, b->breaks.paragraph_count));
    }
    size_t at = 0;
    size_t t = 0;
    for (size_t pi = 0; pi < now; ++pi)
    {
        const bool planned = pi >= plan_from && pi < plan_to;
        if (t < take_count && takes[t].paragraph == pi)
        {
            const litryn_line_compose_take *run = &takes[t++];
            if (shared)
            {
                /* Taken by reference: they add no record of their own. */
                if (patch_present(&b->active) || patch_present(&b->pending))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                size_t count = 0;
                /* Take a contiguous run once. Validate exactly its intersection
                 * with the available plan, including under full verification. */
                const size_t end = pi + run->count;
                const size_t first = pi > plan_from ? pi : plan_from;
                const size_t past = end < plan_to ? end : plan_to;
                const bool all = first == pi && past == end;
                TRY(run_lines(b, shared, plan, all ? &at : NULL, run, &count));
                if (!all && first < past)
                {
                    const litryn_line_compose_take part = {.paragraph = first,
                                                           .earlier = run->earlier + (first - pi),
                                                           .count = past - first};
                    size_t inside;
                    TRY(run_lines(b, shared, plan, &at, &part, &inside));
                }
                b->report.work.lines += count;
            }
            else if (!planned || run->count > plan_to - pi)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A copy reads its plan lines. */
            }
            for (size_t k = 0; !shared && k < run->count; ++k)
            {
                const paragraph_base base =
                    base_now(b, litryn_typesetting_paragraph_at(&b->text, pi + k).logical_start);
                TRY(litryn_vector_append(&b->result->bases, &base, 1));
                TRY(copy_paragraph(b, plan, &at, pi + k, run->earlier + k));
            }
            pi += run->count - 1;
            continue;
        }
        if (!planned)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const paragraph_base base =
            base_now(b, litryn_typesetting_paragraph_at(&b->text, pi).logical_start);
        TRY(litryn_vector_append(&b->result->bases, &base, 1));
        if (mixed && (at == plan->line_count || litryn_line_plan_at(plan, at).line.paragraph > pi))
        {
            b->planned = false;
            TRY(build_paragraph(b, pi));
            b->planned = true;
            continue;
        }
        const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&b->breaks, pi);
        const litryn_linebreak_paragraph *p = &p_value;
        size_t start = p->logical_start;
        size_t oi = p->first_opportunity;
        litryn_lineflow_paragraph record = {.input_paragraph = pi,
                                            .first_line = b->result->lines.length};
        bool finished = false;
        while (!finished)
        {
            if (at == plan->line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_line_selection selection = litryn_line_plan_at(plan, at++);
            const litryn_line_plan_line *l = &selection.line;
            if (l->paragraph != pi || l->logical_start != start || l->continuation)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            while (oi < p->first_opportunity + p->opportunity_count &&
                   opportunity(p, oi).logical_boundary < l->consumed_boundary)
            {
                if (opportunity(p, oi).kind == LITRYN_LINEBREAK_MANDATORY)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++oi;
            }
            if (oi == p->first_opportunity + p->opportunity_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t before = b->result->lines.length;
            const litryn_line_selection next =
                at < plan->line_count ? litryn_line_plan_at(plan, at) : (litryn_line_selection){0};
            const litryn_layout_unit following = next.line.continuation ? next.line.measure : 0;
            TRY(selected_line(b, l, following));
            litryn_line_compose_line *made = (litryn_line_compose_line *)b->result->lines.data;
            made[before].origin = selection.origin;
            if (b->result->lines.length - before == 2)
            {
                if (at == plan->line_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                made[before + 1].origin = next.origin;
                const litryn_line_plan_line *extra = &next.line;
                ++at;
                if (!extra->continuation || extra->paragraph != pi ||
                    extra->logical_start != l->consumed_boundary ||
                    extra->visible_end != l->consumed_boundary ||
                    extra->consumed_boundary != l->consumed_boundary ||
                    extra->end != LITRYN_LINEFLOW_PARAGRAPH_END || extra->source != l->source ||
                    extra->source_index != l->source_index)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            finished = l->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
                       opportunity(p, l->source_index).terminal;
            if (!finished && l->consumed_boundary <= start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            start = l->consumed_boundary;
            if (l->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
            {
                oi = l->source_index + 1;
            }
            if (!finished && l->end != LITRYN_LINEFLOW_SOFT_WRAP)
            {
                patch_destroy(&b->active);
            }
        }
        record.line_count = b->result->lines.length - record.first_line;
        TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
        ++b->report.work.paragraphs;
    }
    if (shared && (patch_present(&b->active) || patch_present(&b->pending)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (at != plan->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const paragraph_base end = base_now(b, b->input.utf8_length);
    TRY(litryn_vector_append(&b->result->bases, &end, 1));
    litryn_vector_destroy(&b->result->runs);
    b->result->runs = b->final_runs;
    b->final_runs = (litryn_vector){0};
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    if (shared && take_count)
    {
        TRY(assemble(b, shared, b->result->bases.data));
    }
    return LITRYN_OK;
}

static litryn_result build_paragraph(builder *b, size_t pi)
{
    const litryn_linebreak_paragraph p_value = litryn_linebreak_paragraph_at(&b->breaks, pi);
    const litryn_linebreak_paragraph *p = &p_value;
    litryn_lineflow_paragraph record = {.input_paragraph = pi,
                                        .first_line = b->result->lines.length};
    size_t first = p->first_opportunity;
    size_t start = p->logical_start;
    b->report.paragraph = pi;
    for (size_t last = first; last < p->first_opportunity + p->opportunity_count; ++last)
    {
        const litryn_linebreak_opportunity terminal_value = opportunity(p, last);
        const litryn_linebreak_opportunity *terminal = &terminal_value;
        if (terminal->kind != LITRYN_LINEBREAK_MANDATORY)
        {
            continue;
        }
        TRY(litryn_flow_segment(b->engine, first, last));
        while (first <= last)
        {
            b->report.line_start = start;
            size_t prefix_end = patch_present(&b->active) ? patch_end(&b->active, 1) : start;
            litryn_layout_unit prefix_width = 0;
            litryn_flow_join before = {.run = SIZE_MAX};
            if (patch_present(&b->active))
            {
                litryn_flow_join unused;
                TRY(patch_measure(b, &b->active, 1, &prefix_width, &unused, &before));
            }
            while (first <= last && opportunity(p, first).logical_boundary < prefix_end)
            {
                if (opportunity(p, first).kind == LITRYN_LINEBREAK_MANDATORY)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++first;
            }
            if (first > last)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_flow_selection s;
            TRY(litryn_flow_select(b->engine, pi, start, first, last, prefix_end, prefix_width,
                                   &before, &s));
            b->report.boundary = s.boundary;
            if (s.outcome == LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY)
            {
                return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
            }
            bool transformed = s.outcome == LITRYN_LINEFLOW_RESHAPE_REQUIRED;
            if (transformed)
            {
                TRY(reconstruct(b, &s, start, prefix_end));
                const litryn_linebreak_opportunity o_value = opportunity(p, s.opportunity);
                const litryn_linebreak_opportunity *o = &o_value;
                s.line = (litryn_lineflow_line){.paragraph = pi,
                                                .logical_start = start,
                                                .logical_length = s.boundary - start,
                                                .consumed_boundary = s.boundary,
                                                .end = o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                                                                   : LITRYN_LINEFLOW_SOFT_WRAP};
            }
            else
            {
                ++b->report.work.safe_selections;
            }
            TRY(compose_line(b, s.line, transformed, 0));
            if (s.opportunity == last)
            {
                bool extra = terminal->terminal &&
                             (terminal->separator_length != 0 ||
                              (patch_present(&b->active) && patch_bytes(&b->active, 1) != 0));
                if (extra)
                {
                    litryn_lineflow_line empty = {.paragraph = pi,
                                                  .logical_start = terminal->logical_boundary,
                                                  .consumed_boundary = terminal->logical_boundary,
                                                  .end = LITRYN_LINEFLOW_PARAGRAPH_END};
                    TRY(compose_line(b, empty, false, 0));
                }
                patch_destroy(&b->active);
                start = terminal->logical_boundary;
                first = last + 1;
                break;
            }
            if (s.line.consumed_boundary <= start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            start = s.line.consumed_boundary;
            first = s.opportunity + 1;
        }
    }
    record.line_count = b->result->lines.length - record.first_line;
    TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    ++b->report.work.paragraphs;
    return LITRYN_OK;
}

static litryn_result build(builder *b)
{
    for (size_t pi = 0; pi < b->breaks.paragraph_count; ++pi)
    {
        TRY(build_paragraph(b, pi));
    }
    litryn_vector_destroy(&b->result->runs);
    b->result->runs = b->final_runs;
    b->final_runs = (litryn_vector){0};
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    return LITRYN_OK;
}

static litryn_result initialize(builder *b, litryn_allocator allocator)
{
    TRY(litryn_linebreak_get(b->request->linebreak, &b->breaks));
    TRY(litryn_typesetting_get(b->breaks.typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    TRY(litryn_allocate(allocator, sizeof(*b->result), _Alignof(litryn_line_compose_result),
                        (void **)&b->result));
    *b->result = (litryn_line_compose_result){
        .allocator = allocator, .input = b->request->linebreak, .references = 1};
    TRY(litryn_vector_init(&b->result->bases, allocator, sizeof(paragraph_base),
                           _Alignof(paragraph_base)));
    litryn_vector *v[] = {&b->result->bytes,    &b->result->paragraphs, &b->result->lines,
                          &b->result->mappings, &b->result->runs,       &b->result->glyphs,
                          &b->result->clusters, &b->result->bidi,       &b->result->visual,
                          &b->bidi_scratch,     &b->final_runs};
    const size_t sizes[] = {1,
                            sizeof(litryn_lineflow_paragraph),
                            sizeof(litryn_line_compose_line),
                            sizeof(litryn_line_compose_mapping),
                            sizeof(litryn_line_compose_run),
                            sizeof(litryn_typesetting_glyph),
                            sizeof(litryn_line_compose_cluster),
                            sizeof(litryn_line_compose_bidi_run),
                            sizeof(litryn_line_compose_visual_cluster),
                            sizeof(litryn_lineflow_bidi_run),
                            sizeof(litryn_line_compose_run)};
    const size_t align[] = {1,
                            _Alignof(litryn_lineflow_paragraph),
                            _Alignof(litryn_line_compose_line),
                            _Alignof(litryn_line_compose_mapping),
                            _Alignof(litryn_line_compose_run),
                            _Alignof(litryn_typesetting_glyph),
                            _Alignof(litryn_line_compose_cluster),
                            _Alignof(litryn_line_compose_bidi_run),
                            _Alignof(litryn_line_compose_visual_cluster),
                            _Alignof(litryn_lineflow_bidi_run),
                            _Alignof(litryn_line_compose_run)};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < 11 && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(v[i], allocator, sizes[i], align[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_line_discretionary_scratch_init(&b->discretionary, allocator);
    }
    if (status == LITRYN_OK && b->request->engine)
    {
        b->engine = b->request->engine;
        b->borrowed_engine = true;
        status =
            litryn_flow_serves(b->engine, b->request->linebreak, b->request->max_inline_advance)
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (status == LITRYN_OK)
    {
        status = (b->request->lazy_engine ? litryn_flow_create_lazy : litryn_flow_create)(
            allocator, b->request->linebreak, b->request->max_inline_advance, &b->engine);
    }
    return status;
}

static bool cluster_same(const litryn_line_compose_cluster *a, const litryn_line_compose_cluster *b)
{
    return a->display_start == b->display_start && a->logical_start == b->logical_start &&
           a->run == b->run && a->display_length == b->display_length &&
           a->first_glyph == b->first_glyph && a->glyph_count == b->glyph_count &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->logical_length == b->logical_length && a->bidi_run == b->bidi_run &&
           a->flags == b->flags && a->affinity == b->affinity;
}

static bool glyph_same(const litryn_typesetting_glyph *a, const litryn_typesetting_glyph *b)
{
    return a->glyph == b->glyph && a->x_advance == b->x_advance && a->y_advance == b->y_advance &&
           a->x_offset == b->x_offset && a->y_offset == b->y_offset && a->flags == b->flags &&
           a->cluster == b->cluster;
}

/* Whether run k of a built result can read its records from shaping: every cluster and glyph
 * equals what the shaping records it was copied from make of them, its numbers taken from its
 * first cluster and glyph. */
static bool shares(litryn_line_compose_result *r, size_t k)
{
    litryn_line_compose_run *x = (litryn_line_compose_run *)r->runs.data + k;
    if (!x->shape_clusters)
    {
        return false;
    }
    const litryn_line_compose_cluster *own =
        (const litryn_line_compose_cluster *)r->clusters.data + x->first_cluster;
    const litryn_typesetting_glyph *glyphs =
        (const litryn_typesetting_glyph *)r->glyphs.data + x->first_glyph;
    const litryn_typesetting_cluster *s = x->shape_clusters;
    x->logical_shift = own[0].logical_start - s[0].logical_start;
    x->display_shift = own[0].display_start - s[0].logical_start;
    x->glyph_shift = (litryn_u32)(own[0].first_glyph - s[0].first_glyph);
    x->mapping = own[0].first_mapping;
    x->mapping_count = own[0].mapping_count;
    x->bidi = own[0].bidi_run;
    x->affinity = own[0].affinity;
    x->cluster_shift = (litryn_u32)(glyphs[0].cluster - x->shape_glyphs[0].cluster);
    for (size_t i = 0; i < x->cluster_count; ++i)
    {
        const litryn_line_compose_cluster c = litryn_line_compose_shaped_cluster(x, k, s[i]);
        if (!cluster_same(&c, &own[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < x->glyph_count; ++i)
    {
        litryn_typesetting_glyph g = x->shape_glyphs[i];
        g.cluster = (litryn_u32)(g.cluster + x->cluster_shift);
        if (!glyph_same(&g, &glyphs[i]))
        {
            return false;
        }
    }
    return true;
}

/* A built result's runs that can read their clusters and glyphs from shaping do (shares), the
 * shaping chunks they read held; its arrays keep only the others' records, and its run index is
 * made. A run that cannot keeps its own and forgets the shaping records it was copied from, which
 * nothing holds for it. Runs must hold their clusters and glyphs in order, one after another,
 * else none shares. Every allocation is made before anything changes: one that fails fails the
 * build. */
static litryn_result share(litryn_line_compose_result *r)
{
    litryn_line_compose_run *runs = r->runs.data;
    const size_t n = r->runs.length;
    r->cluster_total = r->clusters.length;
    r->glyph_total = r->glyphs.length;
    size_t c = 0;
    size_t g = 0;
    bool tiles = true;
    for (size_t k = 0; k < n; ++k)
    {
        tiles &= runs[k].first_cluster == c && runs[k].first_glyph == g && runs[k].cluster_count;
        c += runs[k].cluster_count;
        g += runs[k].glyph_count;
    }
    tiles &= c == r->clusters.length && g == r->glyphs.length;
    size_t own_clusters = 0;
    size_t own_glyphs = 0;
    size_t listed = 0;
    const void *last = NULL;
    for (size_t k = 0; k < n; ++k)
    {
        if (!tiles || !shares(r, k))
        {
            runs[k].shape_clusters = NULL;
            runs[k].shape_glyphs = NULL;
            runs[k].shape = NULL;
            own_clusters += runs[k].cluster_count;
            own_glyphs += runs[k].glyph_count;
        }
        else if (runs[k].shape != last)
        {
            last = runs[k].shape;
            ++listed;
        }
    }
    if (!listed)
    {
        return LITRYN_OK;
    }
    litryn_vector clusters = {0};
    litryn_vector glyphs = {0};
    litryn_vector shapes = {0};
    litryn_vector index[2] = {{0}};
    const size_t blocks[2] = {c / LITRYN_LINE_COMPOSE_BLOCK + 1, g / LITRYN_LINE_COMPOSE_BLOCK + 1};
    litryn_result s =
        litryn_vector_init(&clusters, r->allocator, sizeof(litryn_line_compose_cluster),
                           _Alignof(litryn_line_compose_cluster));
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&clusters, own_clusters) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&glyphs, r->allocator, sizeof(litryn_typesetting_glyph),
                                            _Alignof(litryn_typesetting_glyph))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&glyphs, own_glyphs) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&shapes, r->allocator, sizeof(const void *),
                                            _Alignof(const void *))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&shapes, listed) : s;
    for (size_t i = 0; i < 2; ++i)
    {
        s = s == LITRYN_OK ? litryn_vector_init(&index[i], r->allocator, sizeof(litryn_u32),
                                                _Alignof(litryn_u32))
                           : s;
        s = s == LITRYN_OK ? litryn_vector_reserve_exact(&index[i], blocks[i]) : s;
    }
    if (s != LITRYN_OK)
    {
        litryn_vector *made[] = {&clusters, &glyphs, &shapes, &index[0], &index[1]};
        for (size_t i = 0; i < sizeof(made) / sizeof(*made); ++i)
        {
            litryn_vector_destroy(made[i]);
        }
        return s;
    }
    /* Nothing fails from here. */
    const litryn_line_compose_cluster *was_clusters = r->clusters.data;
    const litryn_typesetting_glyph *was_glyphs = r->glyphs.data;
    last = NULL;
    for (size_t k = 0; k < n; ++k)
    {
        litryn_line_compose_run *x = &runs[k];
        if (x->shape_clusters)
        {
            if (x->shape != last)
            {
                last = x->shape;
                litryn_typesetting_chunk_hold(last);
                (void)litryn_vector_append(&shapes, &last, 1);
            }
            continue;
        }
        x->own_cluster = (litryn_u32)clusters.length;
        x->own_glyph = (litryn_u32)glyphs.length;
        (void)litryn_vector_append(&clusters, was_clusters + x->first_cluster, x->cluster_count);
        (void)litryn_vector_append(&glyphs, was_glyphs + x->first_glyph, x->glyph_count);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_u32 *to = index[i].data;
        size_t at = 0;
        for (size_t j = 0; j < blocks[i]; ++j)
        {
            const size_t first = j * LITRYN_LINE_COMPOSE_BLOCK;
            while (at + 1 < n &&
                   (i ? runs[at + 1].first_glyph : runs[at + 1].first_cluster) <= first)
            {
                ++at;
            }
            to[j] = (litryn_u32)at;
        }
        index[i].length = blocks[i];
        r->run_index[i] = index[i];
    }
    litryn_vector_destroy(&r->clusters);
    litryn_vector_destroy(&r->glyphs);
    r->clusters = clusters;
    r->glyphs = glyphs;
    r->shapes = shapes;
    r->shared = true;
    return LITRYN_OK;
}

/* A built result's arrays where growth left them an eighth or more unused (doubling runs of 536
 * bytes each left 44% of them at 400 pages), its own pieces reading them again. A copy that fails
 * fails the build, as any of its allocations does. */
static litryn_result trim(litryn_line_compose_result *r)
{
    TRY_PLAIN(share(r));
    litryn_vector *arrays[] = {&r->bytes,    &r->mappings, &r->runs,  &r->glyphs,
                               &r->clusters, &r->bidi,     &r->visual};
    for (size_t i = 0; i < sizeof(arrays) / sizeof(*arrays); ++i)
    {
        if (arrays[i]->capacity - arrays[i]->length >= arrays[i]->length / 8 + 1)
        {
            const litryn_result status = litryn_vector_shrink_exact(arrays[i]);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
    }
    litryn_line_compose_piece *p = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        if (p[i].chunk == r)
        {
            p[i].bytes = r->bytes.data;
            p[i].mappings = r->mappings.data;
            p[i].runs = r->runs.data;
            p[i].glyphs = r->glyphs.data;
            p[i].clusters = r->clusters.data;
            p[i].visual = r->visual.data;
            p[i].lines = r->lines.data;
            p[i].bidi_runs = r->bidi.data;
            p[i].paragraphs = r->paragraphs.data;
            p[i].shared = r->shared;
            p[i].run_index[0] = r->run_index[0].data;
            p[i].run_index[1] = r->run_index[1].data;
        }
    }
    r->whole = chunk_piece(r);
    return LITRYN_OK;
}

static litryn_result build_internal(litryn_allocator allocator,
                                    const litryn_line_compose_request *request,
                                    const litryn_line_plan *plan, bool mixed,
                                    litryn_line_compose_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !out || !request->linebreak ||
        request->max_inline_advance <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder storage = {
        .request = request,
        .report = {.paragraph = SIZE_MAX, .line_start = SIZE_MAX, .boundary = SIZE_MAX}};
    builder *b = &storage;
    litryn_result status = initialize(b, allocator);
    if (status == LITRYN_OK)
    {
        status = plan ? build_plan(b, plan, mixed) : build(b);
    }
    if (status == LITRYN_OK && b->too_wide)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    patch_destroy(&b->active);
    patch_destroy(&b->pending);
    litryn_vector_destroy(&b->bidi_scratch);
    litryn_vector_destroy(&b->final_runs);
    litryn_line_discretionary_scratch_destroy(&b->discretionary);
    if (b->engine && !b->borrowed_engine)
    {
        b->report.work.flow = litryn_flow_work(b->engine);
        litryn_flow_destroy(b->engine);
    }
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        status = trim(b->result);
    }
    if (status != LITRYN_OK || b->report.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        litryn_line_compose_destroy(b->result);
    }
    else
    {
        if (!b->joined)
        {
            b->result->patch =
                (litryn_line_compose_patch){.stamp = request->stamp, .origin = request->stamp};
            b->result->origin_patch = b->result->patch;
            b->result->reach = (litryn_line_compose_patch){0};
        }
        b->report.result = b->result;
        b->report.work.runs = b->result->runs.length;
        b->report.work.glyphs = b->result->glyph_total;
        b->report.work.clusters = b->result->cluster_total;
        b->report.work.mappings = b->result->mappings.length;
        b->report.work.display_bytes = b->result->bytes.length;
        b->report.work.visual_clusters = b->result->visual.length;
    }
    if (status == LITRYN_OK)
    {
        *out = b->report;
    }
    return status;
}

void litryn_line_compose_retain(litryn_line_compose_result *r)
{
    if (r)
    {
        ++r->references;
    }
}

bool litryn_line_compose_same_allocator(const litryn_line_compose_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

static bool run_equal(litryn_line_compose_run_ref x, litryn_line_compose_run_ref y)
{
    const litryn_line_compose_run *a = x.record;
    const litryn_line_compose_run *b = y.record;
    return x.line == y.line && x.display_start == y.display_start &&
           x.first_glyph == y.first_glyph && x.first_cluster == y.first_cluster &&
           x.measurement_fragment == y.measurement_fragment &&
           a->display_length == b->display_length && same_key(&a->key, &b->key) &&
           a->face.value == b->face.value && a->level == b->level && a->direction == b->direction &&
           a->shaping_direction == b->shaping_direction &&
           memcmp(a->script.tag, b->script.tag, sizeof(a->script.tag)) == 0 &&
           a->units_per_em == b->units_per_em && a->capabilities == b->capabilities &&
           a->glyph_count == b->glyph_count && a->cluster_count == b->cluster_count &&
           a->tab == b->tab && a->tab_advance == b->tab_advance && a->tab_space == b->tab_space &&
           a->tab_stops.list == b->tab_stops.list &&
           a->tab_stops.size_numerator == b->tab_stops.size_numerator &&
           a->tab_stops.size_denominator == b->tab_stops.size_denominator &&
           a->leader_start == b->leader_start && a->leader_width == b->leader_width &&
           a->leader_first == b->leader_first && a->leader_glyphs == b->leader_glyphs &&
           a->object == b->object && a->object_advance == b->object_advance &&
           a->object_ascent == b->object_ascent && a->object_descent == b->object_descent &&
           a->math_gap == b->math_gap && a->drop_cap == b->drop_cap &&
           a->desired.word == b->desired.word && a->desired.letter == b->desired.letter;
}

static bool line_equal(const litryn_line_compose_line *a, const litryn_line_compose_line *b)
{
    return a->paragraph == b->paragraph && a->logical_start == b->logical_start &&
           a->logical_length == b->logical_length && a->consumed_boundary == b->consumed_boundary &&
           a->end == b->end && a->display_start == b->display_start &&
           a->display_length == b->display_length && a->natural_advance == b->natural_advance &&
           a->max_inline_advance == b->max_inline_advance &&
           a->desired_advance == b->desired_advance && a->overfull == b->overfull &&
           a->first_run == b->first_run && a->run_count == b->run_count &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->first_bidi_run == b->first_bidi_run && a->bidi_run_count == b->bidi_run_count &&
           a->first_visual_cluster == b->first_visual_cluster &&
           a->visual_cluster_count == b->visual_cluster_count &&
           litryn_line_origin_equal(a->origin, b->origin);
}

static bool bidi_equal(const litryn_line_compose_bidi_run *a, const litryn_line_compose_bidi_run *b)
{
    return a->line == b->line && a->logical_start == b->logical_start &&
           a->logical_length == b->logical_length && a->level == b->level &&
           a->direction == b->direction && a->shaping_direction == b->shaping_direction &&
           a->synthetic == b->synthetic && a->first_visual_cluster == b->first_visual_cluster &&
           a->visual_cluster_count == b->visual_cluster_count;
}

bool litryn_line_compose_equal(const litryn_line_compose_result *ra,
                               const litryn_line_compose_result *rb)
{
    litryn_line_compose_view a;
    litryn_line_compose_view b;
    if (!ra || !rb || litryn_line_compose_get(ra, &a) != LITRYN_OK ||
        litryn_line_compose_get(rb, &b) != LITRYN_OK || a.display_length != b.display_length ||
        a.paragraph_count != b.paragraph_count || a.line_count != b.line_count ||
        a.mapping_count != b.mapping_count || a.run_count != b.run_count ||
        a.glyph_count != b.glyph_count || a.cluster_count != b.cluster_count ||
        a.bidi_run_count != b.bidi_run_count || a.visual_cluster_count != b.visual_cluster_count)
    {
        return false;
    }
    for (size_t i = 0; i < a.paragraph_count; ++i)
    {
        const litryn_lineflow_paragraph xp = litryn_line_compose_paragraph_at(&a, i);
        const litryn_lineflow_paragraph yp = litryn_line_compose_paragraph_at(&b, i);
        const litryn_lineflow_paragraph *x = &xp;
        const litryn_lineflow_paragraph *y = &yp;
        if (x->input_paragraph != y->input_paragraph || x->first_line != y->first_line ||
            x->line_count != y->line_count)
        {
            return false;
        }
    }
    litryn_line_compose_line_reader la = litryn_line_compose_lines_read(&a);
    litryn_line_compose_line_reader lb = litryn_line_compose_lines_read(&b);
    for (size_t i = 0; i < a.line_count; ++i)
    {
        const litryn_line_compose_line x = litryn_line_compose_read_line(&la, i);
        const litryn_line_compose_line y = litryn_line_compose_read_line(&lb, i);
        if (!line_equal(&x, &y))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.bidi_run_count; ++i)
    {
        const litryn_line_compose_bidi_run x = litryn_line_compose_bidi_at(&a, i);
        const litryn_line_compose_bidi_run y = litryn_line_compose_bidi_at(&b, i);
        if (!bidi_equal(&x, &y))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.display_length; ++i)
    {
        if (*litryn_line_compose_text(&a, i) != *litryn_line_compose_text(&b, i))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.mapping_count; ++i)
    {
        const litryn_line_compose_mapping x = litryn_line_compose_mapping_at(&a, i);
        const litryn_line_compose_mapping y = litryn_line_compose_mapping_at(&b, i);
        if (x.line != y.line || x.display_start != y.display_start ||
            x.display_length != y.display_length || x.origin != y.origin ||
            x.logical_start != y.logical_start || x.logical_length != y.logical_length ||
            x.affinity != y.affinity)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.run_count; ++i)
    {
        if (!run_equal(litryn_line_compose_run_at(&a, i), litryn_line_compose_run_at(&b, i)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.glyph_count; ++i)
    {
        const litryn_typesetting_glyph x = litryn_line_compose_glyph_at(&a, i);
        const litryn_typesetting_glyph y = litryn_line_compose_glyph_at(&b, i);
        if (x.glyph != y.glyph || x.x_advance != y.x_advance || x.y_advance != y.y_advance ||
            x.x_offset != y.x_offset || x.y_offset != y.y_offset || x.flags != y.flags ||
            x.cluster != y.cluster)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.cluster_count; ++i)
    {
        const litryn_line_compose_cluster x = litryn_line_compose_cluster_at(&a, i);
        const litryn_line_compose_cluster y = litryn_line_compose_cluster_at(&b, i);
        if (x.display_start != y.display_start || x.logical_start != y.logical_start ||
            x.run != y.run || x.display_length != y.display_length ||
            x.first_glyph != y.first_glyph || x.glyph_count != y.glyph_count ||
            x.first_mapping != y.first_mapping || x.mapping_count != y.mapping_count ||
            x.logical_length != y.logical_length || x.bidi_run != y.bidi_run ||
            x.flags != y.flags || x.affinity != y.affinity)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.visual_cluster_count; ++i)
    {
        if (litryn_line_compose_visual_at(&a, i) != litryn_line_compose_visual_at(&b, i))
        {
            return false;
        }
    }
    return true;
}

/* Its arrays and itself, once neither a holder nor another result's piece needs them. */
static void chunk_release(litryn_line_compose_result *r)
{
    if (r->references || r->chunk_references)
    {
        return;
    }
    const void *const *shapes = r->shapes.data;
    for (size_t i = 0; i < r->shapes.length; ++i)
    {
        litryn_typesetting_chunk_let_go(shapes[i]);
    }
    litryn_vector *v[] = {&r->bytes,       &r->mappings, &r->runs,   &r->glyphs,
                          &r->clusters,    &r->visual,   &r->lines,  &r->bidi,
                          &r->paragraphs,  &r->bases,    &r->shapes, &r->run_index[0],
                          &r->run_index[1]};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_compose_result));
}

void litryn_line_compose_destroy(litryn_line_compose_result *r)
{
    if (!r || --r->references)
    {
        return;
    }
    litryn_line_compose_result *const *hs = r->held.data;
    for (size_t i = 0; i < r->held.length; ++i)
    {
        --hs[i]->chunk_references;
        chunk_release(hs[i]);
    }
    litryn_vector *v[] = {&r->pieces, &r->held};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    chunk_release(r);
}

litryn_result litryn_line_compose_patch_get(const litryn_line_compose_result *r,
                                            litryn_line_compose_patch *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->patch;
    return LITRYN_OK;
}

litryn_result litryn_line_compose_origin_patch_get(const litryn_line_compose_result *r,
                                                   litryn_line_compose_patch *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->patch.stamp ? r->origin_patch : r->patch;
    return LITRYN_OK;
}

litryn_result litryn_line_compose_reach_get(const litryn_line_compose_result *r,
                                            litryn_line_compose_patch *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->reach;
    return LITRYN_OK;
}

litryn_result litryn_line_compose_get(const litryn_line_compose_result *r,
                                      litryn_line_compose_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_compose_view){.linebreak = r->input,
                                      .paragraph_count = r->paragraphs.length,
                                      .line_count = r->lines.length,
                                      .bidi_run_count = r->bidi.length,
                                      .pieces = r->pieces.data,
                                      .piece_count = r->pieces.length,
                                      .result = r};
    if (r->pieces.length)
    {
        const paragraph_base end = r->total;
        out->paragraph_count = r->paragraph_count;
        out->line_count = end.lines;
        out->bidi_run_count = end.bidi;
        out->display_length = end.bytes;
        out->mapping_count = end.mappings;
        out->run_count = end.runs;
        out->glyph_count = end.glyphs;
        out->cluster_count = end.clusters;
        out->visual_cluster_count = end.visual;
        return LITRYN_OK;
    }
    out->paragraph_array = r->paragraphs.data;
    out->line_array = r->lines.data;
    out->bidi_array = r->bidi.data;
    out->display_utf8 = r->bytes.data;
    out->display_length = r->bytes.length;
    out->mappings = r->mappings.data;
    out->mapping_count = r->mappings.length;
    out->runs = r->runs.data;
    out->run_count = r->runs.length;
    out->visual_clusters = r->visual.data;
    out->visual_cluster_count = r->visual.length;
    if (r->shared)
    {
        /* Clusters and glyphs read through its runs, as its one piece. */
        out->pieces = &r->whole;
        out->piece_count = 1;
        out->glyph_count = r->glyph_total;
        out->cluster_count = r->cluster_total;
        return LITRYN_OK;
    }
    out->glyph_array = r->glyphs.data;
    out->glyph_count = r->glyphs.length;
    out->cluster_array = r->clusters.data;
    out->cluster_count = r->clusters.length;
    return LITRYN_OK;
}

struct litryn_compose_prefix
{
    size_t references;
    litryn_allocator allocator;
    patch_state patch;
    litryn_vector signature, fragments;
    size_t left_fragments;
    bool measured, clusters_indexed;
    bool original_checked, original_equivalent;
    litryn_vector clusters;
    litryn_compose_cluster_view cluster_views[2];
    unsigned char base_level;
    litryn_compose_prefix_facts facts;
};

struct litryn_compose_evaluator
{
    litryn_allocator allocator;
    litryn_line_compose_request request;
    builder b;
};

static void prefix_facts(litryn_compose_prefix *p, const builder *b, size_t paragraph,
                         bool prepared)
{
    p->base_level = litryn_typesetting_paragraph_at(&b->text, paragraph).base_level;
    const patch_state *patch = &p->patch;
    litryn_compose_prefix_facts f = {
        .origin = patch->reconstruction ? LITRYN_COMPOSE_PREFIX_RECONSTRUCTION
                  : prepared            ? LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY
                                        : LITRYN_COMPOSE_PREFIX_EXACT_DISCRETIONARY,
        .paragraph = paragraph,
        .logical_start = patch_start(patch, 1),
        .logical_end = patch_end(patch, 1),
        .suffix_safe = patch_suffix_safe(patch, 1)};
    litryn_flow_join head;
    const bool measured =
        patch_measure(b, patch, 1, &f.natural_advance, &head, &f.tail) == LITRYN_OK;
    if (patch->discretionary)
    {
        const litryn_line_discretionary_view *v = &patch->d;
        const litryn_line_discretionary_patch *r = &v->patches[1];
        f.run_count = r->run_count;
        f.cluster_count = r->cluster_count;
        f.visible = r->display_length && r->cluster_count && r->run_count;
        for (size_t i = 0; i < r->display_length; ++i)
        {
            f.spacing |= v->display_utf8[r->display_start + i] == 0x20;
        }
        /* One level throughout: the paragraph's, or (text against its paragraph's direction)
         * an embedded one, which no line's L1 changes, the patch holding no whitespace. */
        const size_t at = scalar_at(b, f.logical_start);
        unsigned char level = at < b->text.scalar_count
                                  ? litryn_typesetting_scalar_at(&b->text, at).level
                                  : litryn_typesetting_paragraph_at(&b->text, paragraph).base_level;
        f.bidi =
            !f.spacing || level == litryn_typesetting_paragraph_at(&b->text, paragraph).base_level;
        for (size_t i = at; i < b->text.scalar_count &&
                            litryn_typesetting_scalar_at(&b->text, i).logical_start < f.logical_end;
             ++i)
        {
            f.bidi &= litryn_typesetting_scalar_at(&b->text, i).level == level;
        }
        for (size_t i = 0; i < r->run_count; ++i)
        {
            f.bidi &= v->runs[r->first_run + i].level == level;
        }
        /* These mapping bounds, constant level and AFTER insertion affinity
         * put every kept cluster wholly within the first final logical bidi run.
         * The candidate must extend beyond physical start; empty logical lines
         * and anchors at the suffix edge are conservatively exact. */
        f.topology = true;
        for (size_t i = 0; i < r->mapping_count; ++i)
        {
            const litryn_line_discretionary_mapping *m = &v->mappings[r->first_mapping + i];
            f.topology &= m->logical_start >= f.logical_start &&
                          m->logical_start <= f.logical_end &&
                          m->logical_length <= f.logical_end - m->logical_start;
            if (m->display_length && !m->logical_length && m->logical_start == f.logical_end &&
                f.logical_end != f.logical_start)
            {
                f.topology = false;
            }
        }
        for (size_t i = 0; i < r->cluster_count; ++i)
        {
            f.topology &= v->clusters[r->first_cluster + i].mapping_count != 0;
        }
    }
    /* A width the layout cannot hold, refused where it is measured: such lines compose exactly. */
    f.visible = f.visible && measured;
    /* Spaces need not keep a patch from the compact route: the optimizer proves each original. */
    f.compact = prepared && f.visible && f.bidi && f.topology && f.suffix_safe;
    if (patch_tracking(b, patch, 1, &f.tracking) != LITRYN_OK)
    {
        /* No amount (a size the layout cannot hold, refused where it is measured): lines that
         * start with this patch compose exactly. */
        f.tracking = (litryn_fixed_tracking_span){0};
        f.compact = f.visible = false;
    }
    p->facts = f;
}

void litryn_compose_prefix_get_facts(const litryn_compose_prefix *p,
                                     litryn_compose_prefix_facts *out)
{
    *out = p->facts;
}

/* A reconstructed or unchanged discretionary RIGHT keeps ORIGINAL bytes and one
 * measurement fragment. Reuse requires exact original glyph/cluster geometry. Splice flags
 * remain those of the retained patch; no future floor is changed by this proof. */
void litryn_compose_prefix_original(litryn_compose_evaluator *e, litryn_compose_prefix *p,
                                    bool *out, size_t *visits)
{
    *visits = 0;
    if (p->original_checked)
    {
        *out = p->original_equivalent;
        return;
    }
    p->original_checked = true;
    *out = false;
    if (!p->facts.suffix_safe)
    {
        return;
    }
    if ((p->patch.reconstruction && (!p->patch.r.patches || p->patch.r.patch_count != 2)) ||
        (!p->patch.reconstruction &&
         (!p->patch.discretionary || !p->patch.d.patches || p->patch.d.patch_count != 2)))
    {
        return;
    }
    const litryn_typesetting_view *text = &e->b.text;
    const litryn_line_reconstruct_patch *r =
        p->patch.reconstruction ? &p->patch.r.patches[1] : NULL;
    const litryn_line_discretionary_patch *d = r ? NULL : &p->patch.d.patches[1];
    size_t run_index = r ? r->original_run : d->original_run;
    size_t cluster_count = r ? r->cluster_count : d->cluster_count;
    const litryn_typesetting_run_view run_at = litryn_typesetting_run_at(text, run_index);
    const litryn_typesetting_run_view *run = &run_at;
    litryn_u32 upem = r ? r->units_per_em : 0;
    if (d)
    {
        if (d->run_count != 1 || d->mapping_count != 1 || d->logical_length != d->display_length)
        {
            return;
        }
        const litryn_line_discretionary_mapping *m = &p->patch.d.mappings[d->first_mapping];
        if (m->origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL ||
            m->logical_start != d->logical_start || m->logical_length != d->logical_length ||
            m->display_start != d->display_start || m->display_length != d->display_length)
        {
            return;
        }
        const litryn_line_discretionary_run *dr = &p->patch.d.runs[d->first_run];
        upem = dr->units_per_em;
        if (dr->face.value != run->record->face.value || dr->level != run->record->level ||
            dr->direction != run->record->direction)
        {
            return;
        }
        *visits += d->display_length;
        if (memcmp(p->patch.d.display_utf8 + d->display_start, e->b.input.utf8 + d->logical_start,
                   d->display_length))
        {
            return;
        }
    }
    if (p->facts.logical_start == p->facts.logical_end || !cluster_count ||
        upem != run->record->units_per_em ||
        !litryn_flow_cluster_boundary(e->b.engine, p->facts.logical_start) ||
        !litryn_flow_cluster_boundary(e->b.engine, p->facts.logical_end))
    {
        return;
    }
    size_t first = litryn_flow_cluster_lower(e->b.engine, p->facts.logical_start);
    size_t after = litryn_flow_cluster_lower(e->b.engine, p->facts.logical_end);
    if (after - first != cluster_count)
    {
        return;
    }
    for (size_t i = 0; i < cluster_count; ++i)
    {
        const litryn_typesetting_cluster a_value = litryn_typesetting_cluster_at(text, first + i);
        const litryn_typesetting_cluster *a = &a_value;
        litryn_typesetting_cluster other;
        const litryn_typesetting_glyph *glyphs;
        if (r)
        {
            other = p->patch.r.clusters[r->first_cluster + i];
            glyphs = p->patch.r.glyphs;
        }
        else
        {
            const litryn_line_discretionary_cluster *dc =
                &p->patch.d.clusters[d->first_cluster + i];
            /* A patch's own cluster in the shaping record's form: positions within the story's
             * bytes and the patch's glyphs, both below the 32 bits shaping checked. */
            other = (litryn_typesetting_cluster){
                .logical_start =
                    (litryn_u32)(d->logical_start + dc->display_start - d->display_start),
                .logical_length = (litryn_u32)dc->display_length,
                .first_glyph = (litryn_u32)dc->first_glyph,
                .glyph_count = (litryn_u32)dc->glyph_count};
            glyphs = p->patch.d.glyphs;
        }
        ++*visits;
        if (a->run != run_index || a->logical_start != other.logical_start ||
            a->logical_length != other.logical_length || a->glyph_count != other.glyph_count)
        {
            return;
        }
        for (size_t j = 0; j < a->glyph_count; ++j)
        {
            ++*visits;
            const litryn_typesetting_glyph ag_value =
                litryn_typesetting_glyph_at(text, a->first_glyph + j);
            const litryn_typesetting_glyph *ag = &ag_value;
            const litryn_typesetting_glyph *zg = &glyphs[other.first_glyph + j];
            if (ag->glyph != zg->glyph || ag->x_advance != zg->x_advance ||
                ag->y_advance != zg->y_advance || ag->x_offset != zg->x_offset ||
                ag->y_offset != zg->y_offset)
            {
                return;
            }
        }
    }
    for (size_t i = scalar_at(&e->b, p->facts.logical_start);
         i < text->scalar_count &&
         litryn_typesetting_scalar_at(text, i).logical_start < p->facts.logical_end;
         ++i)
    {
        ++*visits;
        /* One level, its run's: the paragraph's, or an embedded one (text against its
         * paragraph's direction), which no line's L1 changes in a prefix ending in no space. */
        if (litryn_typesetting_scalar_at(text, i).level != run->record->level)
        {
            return;
        }
    }
    p->original_equivalent = *out = true;
}

/* Counted (*counted when counting) or appended to the signature. */
#define VALUE(value) \
    do \
    { \
        litryn_u64 value_ = (litryn_u64)(value); \
        if (counted) \
        { \
            ++*counted; \
            break; \
        } \
        litryn_result status_ = litryn_vector_push(&p->signature, &value_, sizeof(value_)); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

static litryn_result signature_values(litryn_compose_prefix *p, size_t *counted)
{
    const patch_state *s = &p->patch;
    VALUE(s->reconstruction != NULL);
    VALUE(patch_start(s, 1));
    VALUE(patch_end(s, 1));
    VALUE(patch_width(s, 1));
    VALUE(patch_prefix_safe(s, 1));
    VALUE(patch_suffix_safe(s, 1));
    const litryn_typesetting_glyph *glyphs;
    size_t first;
    size_t count;
    size_t cluster_base;
    if (s->reconstruction)
    {
        const litryn_line_reconstruct_patch *x = &s->r.patches[1];
        VALUE(x->original_run);
        VALUE(x->units_per_em);
        VALUE(x->capabilities);
        VALUE(x->cluster_count);
        first = x->first_glyph;
        count = x->glyph_count;
        cluster_base = x->first_cluster;
        glyphs = s->r.glyphs;
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &s->r.clusters[cluster_base + i];
            VALUE(c->logical_start);
            VALUE(c->logical_length);
            VALUE(c->first_glyph - first);
            VALUE(c->glyph_count);
            VALUE(c->flags);
        }
    }
    else
    {
        const litryn_line_discretionary_patch *x = &s->d.patches[1];
        VALUE(x->original_run);
        VALUE(x->display_length);
        for (size_t i = 0; i < x->display_length; ++i)
        {
            VALUE(s->d.display_utf8[x->display_start + i]);
        }
        VALUE(x->mapping_count);
        for (size_t i = 0; i < x->mapping_count; ++i)
        {
            const litryn_line_discretionary_mapping *m = &s->d.mappings[x->first_mapping + i];
            VALUE(m->display_start - x->display_start);
            VALUE(m->display_length);
            VALUE(m->origin);
            VALUE(m->logical_start);
            VALUE(m->logical_length);
        }
        first = x->run_count ? s->d.runs[x->first_run].first_glyph : 0;
        count = 0;
        cluster_base = x->first_cluster;
        glyphs = s->d.glyphs;
        VALUE(x->run_count);
        for (size_t i = 0; i < x->run_count; ++i)
        {
            const litryn_line_discretionary_run *r = &s->d.runs[x->first_run + i];
            VALUE(r->display_start - x->display_start);
            VALUE(r->display_length);
            VALUE(r->key.family.offset);
            VALUE(r->key.family.length);
            VALUE(r->key.language.offset);
            VALUE(r->key.language.length);
            VALUE(r->key.features_on);
            VALUE(r->key.features_off);
            VALUE(r->key.features.offset);
            VALUE(r->key.features.length);
            VALUE(r->key.tracking.numerator);
            VALUE(r->key.tracking.denominator);
            VALUE(r->key.tracking.negative);
            VALUE(r->key.position);
            VALUE(r->key.shift.numerator);
            VALUE(r->key.shift.denominator);
            VALUE(r->key.shift.negative);
            {
                const litryn_quantity_rational transforms[] = {
                    r->key.baseline_shift.absolute, r->key.baseline_shift.em,
                    r->key.horizontal_scale, r->key.vertical_scale, r->key.slant};
                for (size_t t = 0; t < sizeof(transforms) / sizeof(*transforms); ++t)
                {
                    VALUE(transforms[t].numerator);
                    VALUE(transforms[t].denominator);
                    VALUE(transforms[t].negative);
                }
            }
            VALUE(r->key.size.absolute.numerator);
            VALUE(r->key.size.absolute.denominator);
            VALUE(r->key.size.absolute.negative);
            VALUE(r->key.size.em.numerator);
            VALUE(r->key.size.em.denominator);
            VALUE(r->key.size.em.negative);
            VALUE(r->key.weight);
            VALUE(r->key.width);
            VALUE(r->key.style);
            VALUE(r->face.value);
            VALUE(r->level);
            VALUE(r->direction);
            for (size_t j = 0; j < 4; ++j)
            {
                VALUE(r->script.tag[j]);
            }
            VALUE(r->units_per_em);
            VALUE(r->capabilities);
            VALUE(r->first_glyph - first);
            VALUE(r->glyph_count);
            VALUE(r->first_cluster - cluster_base);
            VALUE(r->cluster_count);
            count += r->glyph_count;
        }
        VALUE(x->cluster_count);
        for (size_t i = 0; i < x->cluster_count; ++i)
        {
            const litryn_line_discretionary_cluster *c = &s->d.clusters[cluster_base + i];
            VALUE(c->run - x->first_run);
            VALUE(c->display_start - x->display_start);
            VALUE(c->display_length);
            VALUE(c->first_glyph - first);
            VALUE(c->glyph_count);
            VALUE(c->flags);
            VALUE(c->first_mapping - x->first_mapping);
            VALUE(c->mapping_count);
        }
    }
    VALUE(count);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_typesetting_glyph *g = &glyphs[first + i];
        VALUE(g->glyph);
        VALUE(g->x_advance);
        VALUE(g->y_advance);
        VALUE(g->x_offset);
        VALUE(g->y_offset);
        VALUE(g->flags);
        VALUE(g->cluster - cluster_base);
    }
    return LITRYN_OK;
}

#undef VALUE

/* The signature in one allocation: its values counted, then written. */
static litryn_result prefix_signature(litryn_compose_prefix *p)
{
    size_t count = 0;
    litryn_result status = signature_values(p, &count);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&p->signature, p->signature.length + count);
    }
    return status == LITRYN_OK ? signature_values(p, NULL) : status;
}

void litryn_compose_prefix_destroy(litryn_compose_prefix *p)
{
    if (!p)
    {
        return;
    }
    if (--p->references != 0)
    {
        return;
    }
    patch_destroy(&p->patch);
    litryn_vector_destroy(&p->fragments);
    litryn_vector_destroy(&p->clusters);
    litryn_vector_destroy(&p->signature);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_compose_prefix));
}

bool litryn_compose_prefix_equal(const litryn_compose_prefix *a, const litryn_compose_prefix *b)
{
    if (a == b)
    {
        return true;
    }
    if (!a || !b)
    {
        return false;
    }
    return a->signature.length == b->signature.length &&
           !memcmp(a->signature.data, b->signature.data, a->signature.length * sizeof(litryn_u64));
}

size_t litryn_compose_prefix_end(const litryn_compose_prefix *p)
{
    return p ? patch_end(&p->patch, 1) : 0;
}

void litryn_compose_evaluator_destroy(litryn_compose_evaluator *e)
{
    if (!e)
    {
        return;
    }
    builder *b = &e->b;
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    patch_destroy(&b->pending);
    litryn_vector_destroy(&b->bidi_scratch);
    litryn_vector_destroy(&b->final_runs);
    litryn_line_discretionary_scratch_destroy(&b->discretionary);
    litryn_flow_destroy(b->engine);
    litryn_line_compose_destroy(b->result);
    litryn_deallocate(e->allocator, e, sizeof(*e), _Alignof(litryn_compose_evaluator));
}

litryn_flow_engine *litryn_compose_evaluator_flow(litryn_compose_evaluator *e,
                                                  litryn_layout_unit measure)
{
    return e && e->request.max_inline_advance == measure ? e->b.engine : NULL;
}

litryn_result litryn_compose_evaluator_create(litryn_allocator allocator,
                                              const litryn_line_compose_request *request,
                                              litryn_compose_evaluator **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->linebreak ||
        request->max_inline_advance <= 0 || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_evaluator *e;
    litryn_result status =
        litryn_allocate(allocator, sizeof(*e), _Alignof(litryn_compose_evaluator), (void **)&e);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *e = (litryn_compose_evaluator){.allocator = allocator, .request = *request};
    e->b.request = &e->request;
    e->b.measuring = true;
    status = initialize(&e->b, allocator);
    if (status != LITRYN_OK)
    {
        litryn_compose_evaluator_destroy(e);
        return status;
    }
    *out = e;
    return LITRYN_OK;
}

litryn_result litryn_compose_evaluate(litryn_compose_evaluator *e,
                                      const litryn_line_plan_line *line,
                                      const litryn_compose_prefix *prefix,
                                      litryn_layout_unit continuation_measure,
                                      litryn_compose_evaluation *out)
{
    if (!e || !line || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    builder *b = &e->b;
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    patch_destroy(&b->pending);
    b->active = prefix ? prefix->patch : (patch_state){0};
    b->borrowed_active = prefix != NULL;
    b->planned = true;
    b->report = (litryn_line_compose_report){0};
    litryn_line_compose_result *r = b->result;
    litryn_vector *v[] = {&r->bytes,  &r->paragraphs,   &r->lines,     &r->mappings,
                          &r->runs,   &r->glyphs,       &r->clusters,  &r->bidi,
                          &r->visual, &b->bidi_scratch, &b->final_runs};
    for (size_t i = 0; i < 11; ++i)
    {
        litryn_vector_clear(v[i]);
    }
    litryn_result status = selected_line(b, line, continuation_measure);
    litryn_compose_evaluation result = {.report = b->report};
    if (status == LITRYN_OK && b->report.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        status = litryn_line_compose_get(r, &result.view);
        result.view.runs = b->final_runs.data;
        result.view.run_count = b->final_runs.length;
        if (status == LITRYN_OK && patch_present(&b->active) &&
            (patch_end(&b->active, 1) != patch_start(&b->active, 1) || patch_bytes(&b->active, 1)))
        {
            litryn_compose_prefix *p = NULL;
            status = litryn_allocate(e->allocator, sizeof(*p), _Alignof(litryn_compose_prefix),
                                     (void **)&p);
            if (status == LITRYN_OK)
            {
                *p = (litryn_compose_prefix){
                    .references = 1, .allocator = e->allocator, .patch = b->active};
                prefix_facts(p, b, line->paragraph, false);
                b->active = (patch_state){0};
                status = litryn_vector_init(&p->signature, e->allocator, sizeof(litryn_u64),
                                            _Alignof(litryn_u64));
                if (status == LITRYN_OK)
                {
                    status = prefix_signature(p);
                }
                if (status != LITRYN_OK)
                {
                    litryn_compose_prefix_destroy(p);
                }
                else
                {
                    result.prefix = p;
                }
            }
        }
    }
    if (!b->borrowed_active)
    {
        patch_destroy(&b->active);
    }
    b->active = (patch_state){0};
    b->borrowed_active = false;
    patch_destroy(&b->pending);
    if (status == LITRYN_OK)
    {
        *out = result;
    }
    return status;
}

litryn_result litryn_compose_prefix_retain(litryn_compose_prefix *p)
{
    if (p && p->references == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (p)
    {
        ++p->references;
    }
    return LITRYN_OK;
}

#undef TRY
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

struct litryn_compose_prepared_boundary
{
    litryn_allocator allocator;
    litryn_vector bytes;
    litryn_line_discretionary_transform transform;
    litryn_compose_prepared_facts facts;
    litryn_compose_prefix *owner;
};

/* Both canonical preparation and selected verification use discretionary's exact
 * admission/request constructor, with the same no-prefix floor as selected_line. */
static litryn_line_discretionary_request boundary_request(litryn_compose_evaluator *e,
                                                          const litryn_line_plan_line *line)
{
    return (litryn_line_discretionary_request){
        .linebreak = e->request.linebreak,
        .handoff = {.linebreak = e->request.linebreak,
                    .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                    .reason = LITRYN_LINEFLOW_SOFT_HYPHEN,
                    .paragraph = line->paragraph,
                    .line_start = line->logical_start,
                    .boundary = line->consumed_boundary},
        .has_left_splice_floor = true,
        .left_splice_floor = line->logical_start,
        .policy = e->request.policy,
        .policy_user = e->request.policy_user,
        .resolve_font = e->request.resolve_font,
        .font_user = e->request.font_user,
        .shape = e->request.shape,
        .shape_user = e->request.shape_user,
        .scratch = &e->b.discretionary};
}

void litryn_compose_prepared_destroy(litryn_compose_prepared_boundary *p)
{
    if (!p)
    {
        return;
    }
    litryn_compose_prefix_destroy(p->owner);
    litryn_vector_destroy(&p->bytes);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_compose_prepared_boundary));
}

static litryn_line_reconstruct_request reconstruction_request(const litryn_compose_evaluator *e,
                                                              const litryn_line_plan_line *line,
                                                              litryn_compose_prepared_use use)
{
    return (litryn_line_reconstruct_request){
        .linebreak = e->request.linebreak,
        .handoff = {.linebreak = e->request.linebreak,
                    .outcome = LITRYN_LINEFLOW_RESHAPE_REQUIRED,
                    .reason = LITRYN_LINEFLOW_UNSAFE_SHAPING,
                    .paragraph = line->paragraph,
                    .line_start = line->logical_start,
                    .boundary = line->consumed_boundary},
        .has_left_splice_floor = use.has_left_splice_floor,
        .left_splice_floor = use.left_splice_floor,
        .resolve_font = e->request.resolve_font,
        .font_user = e->request.font_user,
        .shape = e->request.shape,
        .shape_user = e->request.shape_user};
}

litryn_result litryn_compose_prepare_reconstruction(litryn_compose_evaluator *e,
                                                    const litryn_line_plan_line *line,
                                                    litryn_compose_preparation *out)
{
    if (!e || !line || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_preparation result = {.attempted = true};
    litryn_compose_prepared_use use = {.has_left_splice_floor = true,
                                       .left_splice_floor = line->logical_start};
    litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
    if (!q.shape || !q.resolve_font)
    {
        *out = result;
        return LITRYN_OK;
    }
    litryn_line_reconstruct_report r;
    TRY(litryn_line_reconstruct_build(e->allocator, &q, &r));
    result.reconstruction_work = r.work;
    if (!r.result)
    {
        *out = result;
        return LITRYN_OK;
    }
    litryn_compose_prepared_boundary *p = NULL;
    litryn_result status = litryn_allocate(e->allocator, sizeof(*p),
                                           _Alignof(litryn_compose_prepared_boundary), (void **)&p);
    if (status != LITRYN_OK)
    {
        litryn_line_reconstruct_destroy(r.result);
        return status;
    }
    *p = (litryn_compose_prepared_boundary){
        .allocator = e->allocator,
        .facts = {.candidate = *line, .reconstruction = true, .bounded_floor_valid = true}};
    litryn_compose_prefix *owner = NULL;
    status = litryn_allocate(e->allocator, sizeof(*owner), _Alignof(litryn_compose_prefix),
                             (void **)&owner);
    if (status != LITRYN_OK)
    {
        litryn_line_reconstruct_destroy(r.result);
        litryn_compose_prepared_destroy(p);
        return status;
    }
    *owner = (litryn_compose_prefix){
        .references = 1, .allocator = e->allocator, .patch = {.reconstruction = r.result}};
    p->owner = owner;
    status = litryn_line_reconstruct_get(r.result, &owner->patch.r);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&owner->signature, e->allocator, sizeof(litryn_u64),
                                    _Alignof(litryn_u64));
    }
    if (status == LITRYN_OK)
    {
        status = prefix_signature(owner);
    }
    if (status != LITRYN_OK)
    {
        litryn_compose_prepared_destroy(p);
        return status;
    }
    prefix_facts(owner, &e->b, line->paragraph, true);
    status = patch_tracking(&e->b, &owner->patch, 0, &p->facts.left_tracking);
    if (status != LITRYN_OK)
    {
        litryn_compose_prepared_destroy(p);
        return status;
    }
    const litryn_line_reconstruct_patch *left = &owner->patch.r.patches[0];
    const litryn_line_reconstruct_patch *right = &owner->patch.r.patches[1];
    p->facts.left_start = left->logical_start;
    p->facts.left_end = left->logical_start + left->logical_length;
    p->facts.right_end = right->logical_start + right->logical_length;
    {
        litryn_flow_join tail;
        status = patch_measure(&e->b, &owner->patch, 0, &p->facts.left_advance, &p->facts.left_head,
                               &tail);
        p->facts.left_head_retained = p->facts.left_head;
        if (status != LITRYN_OK)
        {
            litryn_compose_prepared_destroy(p);
            return status;
        }
    }
    p->facts.prefix_safe = left->prefix_splice_safe;
    p->facts.suffix_safe = right->suffix_splice_safe;
    p->facts.empty = !left->cluster_count;
    /* Narrow LTR/base-level original mapping subset. Other direction/topology
     * remains exact; this does not restrict the generic reconstruction service. */
    bool valid = owner->base_level == 0;
    for (size_t i = scalar_at(&e->b, left->logical_start);
         i < e->b.text.scalar_count &&
         litryn_typesetting_scalar_at(&e->b.text, i).logical_start < p->facts.right_end;
         ++i)
    {
        valid &= litryn_typesetting_scalar_at(&e->b.text, i).level == 0;
    }
    valid &= litryn_typesetting_run_at(&e->b.text, left->original_run).record->level == 0 &&
             litryn_typesetting_run_at(&e->b.text, right->original_run).record->level == 0;
    owner->facts.bidi = valid;
    p->facts.certified = valid && p->facts.prefix_safe && p->facts.suffix_safe &&
                         line->logical_start < left->logical_start;
    for (size_t i = left->logical_start; i < p->facts.left_end; ++i)
    {
        p->facts.spacing |= e->b.input.utf8[i] == ' ';
    }
    result.boundary = p;
    *out = result;
    return LITRYN_OK;
}

static litryn_result copy_transform(litryn_compose_prepared_boundary *p,
                                    const litryn_line_discretionary_transform *t)
{
    if ((t->left.length && !t->left.utf8) || (t->right.length && !t->right.utf8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (t->left.length > SIZE_MAX - t->right.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_append(&p->bytes, t->left.utf8, t->left.length));
    TRY(litryn_vector_append(&p->bytes, t->right.utf8, t->right.length));
    p->transform = *t;
    p->transform.left.utf8 = p->bytes.data;
    p->transform.right.utf8 =
        p->bytes.data ? (const unsigned char *)p->bytes.data + t->left.length : NULL;
    return LITRYN_OK;
}

static litryn_result prepare_transform(litryn_compose_evaluator *e,
                                       const litryn_line_discretionary_request *q,
                                       const litryn_discretionary_context *context,
                                       litryn_compose_prepared_boundary *p,
                                       litryn_compose_preparation *out)
{
    const litryn_line_plan_line *line = &p->facts.candidate;
    litryn_line_discretionary_report r;
    out->attempted = true;
    TRY(litryn_discretionary_transform_build(
        e->allocator, q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION, line->word_start,
        line->word_length, &p->transform, &r));
    out->outcome = r.outcome;
    out->work = r.work;
    if (!r.result)
    {
        return LITRYN_OK;
    }
    litryn_compose_prefix *owner = NULL;
    litryn_result status = litryn_allocate(e->allocator, sizeof(*owner),
                                           _Alignof(litryn_compose_prefix), (void **)&owner);
    if (status != LITRYN_OK)
    {
        litryn_line_discretionary_destroy(r.result);
        return status;
    }
    *owner = (litryn_compose_prefix){
        .references = 1, .allocator = e->allocator, .patch = {.discretionary = r.result}};
    p->owner = owner;
    TRY(litryn_line_discretionary_get(r.result, &owner->patch.d));
    TRY(litryn_vector_init(&owner->signature, e->allocator, sizeof(litryn_u64),
                           _Alignof(litryn_u64)));
    TRY(prefix_signature(owner));
    prefix_facts(owner, &e->b, line->paragraph, true);
    status = patch_tracking(&e->b, &owner->patch, 0, &p->facts.left_tracking);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_line_discretionary_view *v = &owner->patch.d;
    const litryn_line_discretionary_patch *left = &v->patches[0];
    p->facts.left_start = left->logical_start;
    p->facts.left_end = left->logical_start + left->logical_length;
    p->facts.right_end = patch_end(&owner->patch, 1);
    {
        litryn_flow_join tail;
        status = patch_measure(&e->b, &owner->patch, 0, &p->facts.left_advance, &p->facts.left_head,
                               &tail);
        p->facts.left_head_retained = p->facts.left_head;
        if (status != LITRYN_OK)
        {
            litryn_compose_prepared_destroy(p);
            return status;
        }
    }
    p->facts.prefix_safe = left->prefix_splice_safe;
    p->facts.suffix_safe = v->patches[1].suffix_splice_safe;
    p->facts.empty = !left->display_length || !left->cluster_count || !p->transform.left.length;
    /* Reject even a space inside an atomic wider cluster. This stronger predicate
     * proves no patch space can be inspected by ordinary spacing policy. */
    for (size_t i = 0; i < left->display_length; ++i)
    {
        p->facts.spacing |= v->display_utf8[left->display_start + i] == 0x20;
    }
    /* One level throughout: the paragraph's, or (text against its paragraph's direction) an
     * embedded one, which L1 leaves alone but in whitespace ending the line: a patch holding a
     * space must end inside a word (automatic hyphenation), as an authored break may follow one. */
    const unsigned char base =
        litryn_typesetting_paragraph_at(&context->text, line->paragraph).base_level;
    const size_t at = scalar_at(&e->b, left->logical_start);
    const unsigned char level = at < context->text.scalar_count
                                    ? litryn_typesetting_scalar_at(&context->text, at).level
                                    : base;
    bool bidi = !p->facts.spacing || level == base ||
                line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    for (size_t i = at;
         i < context->text.scalar_count &&
         litryn_typesetting_scalar_at(&context->text, i).logical_start < p->facts.left_end;
         ++i)
    {
        bidi &= litryn_typesetting_scalar_at(&context->text, i).level == level;
    }
    for (size_t i = 0; i < left->run_count; ++i)
    {
        bidi &= v->runs[left->first_run + i].level == level;
    }
    /* Constant-level association cannot cross a final L1/L2 level boundary;
     * context/bytes/font requests and retry probes are unchanged above a strict floor. */
    p->facts.certified = bidi && p->facts.prefix_safe && p->facts.suffix_safe &&
                         v->patches[1].prefix_splice_safe &&
                         line->logical_start < left->logical_start &&
                         context->policy.left_transform_floor <= left->logical_start;
    return LITRYN_OK;
}

litryn_result litryn_compose_prepare(litryn_compose_evaluator *e, const litryn_line_plan_line *line,
                                     litryn_discretionary_intrinsic_policy_fn intrinsic, void *user,
                                     litryn_compose_preparation *out)
{
    if (!e || !line || !intrinsic || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_compose_preparation result = {0};
    litryn_line_discretionary_request q = boundary_request(e, line);
    litryn_discretionary_context context;
    TRY(litryn_discretionary_inspect(&q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                     line->word_start, line->word_length, &context));
    result.outcome = context.outcome;
    if (context.outcome != LITRYN_LINE_DISCRETIONARY_READY || !e->request.policy ||
        !e->request.resolve_font || !e->request.shape)
    {
        *out = result;
        return LITRYN_OK;
    }
    const litryn_line_discretionary_policy_request *r = &context.policy;
    litryn_discretionary_intrinsic_request request = {.paragraph = r->paragraph,
                                                      .boundary = r->boundary,
                                                      .trigger_start = r->trigger_start,
                                                      .trigger_length = r->trigger_length,
                                                      .trigger = r->trigger,
                                                      .text = r->text,
                                                      .logical_utf8 = r->logical_utf8,
                                                      .logical_length = r->logical_length,
                                                      .left_run = r->left_run,
                                                      .right_run = r->right_run,
                                                      .left_language = r->left_language,
                                                      .right_language = r->right_language};
    litryn_discretionary_intrinsic_certificate certificate = {0};
    result.certificate_called = true;
    TRY(intrinsic(user, &request, &certificate));
    result.certificate = certificate.kind;
    if (certificate.kind == LITRYN_DISCRETIONARY_UNCERTIFIED)
    {
        *out = result;
        return LITRYN_OK;
    }
    if (certificate.kind != LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE &&
        certificate.kind != LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (certificate.kind == LITRYN_DISCRETIONARY_CERTIFIED_TRANSFORM)
    {
        TRY(litryn_discretionary_validate_transform(&context, &certificate.transform,
                                                    &result.outcome));
        if (result.outcome != LITRYN_LINE_DISCRETIONARY_READY)
        {
            *out = result;
            return LITRYN_OK;
        }
    }
    litryn_compose_prepared_boundary *p = NULL;
    TRY(litryn_allocate(e->allocator, sizeof(*p), _Alignof(litryn_compose_prepared_boundary),
                        (void **)&p));
    *p = (litryn_compose_prepared_boundary){
        .allocator = e->allocator,
        .facts = {.candidate = *line,
                  .left_start = r->trigger_start,
                  .unavailable = certificate.kind == LITRYN_DISCRETIONARY_CERTIFIED_UNAVAILABLE,
                  .bounded_floor_valid = certificate.bounded_floor_valid}};
    litryn_result status = litryn_vector_init(&p->bytes, e->allocator, 1, 1);
    if (status == LITRYN_OK && !p->facts.unavailable)
    {
        status = copy_transform(p, &certificate.transform);
        if (status == LITRYN_OK)
        {
            status = prepare_transform(e, &q, &context, p, &result);
        }
    }
    if (status != LITRYN_OK || result.outcome != LITRYN_LINE_DISCRETIONARY_READY)
    {
        litryn_compose_prepared_destroy(p);
    }
    else
    {
        result.boundary = p;
    }
    if (status == LITRYN_OK)
    {
        *out = result;
    }
    return status;
}

void litryn_compose_prepared_get(const litryn_compose_prepared_boundary *p,
                                 litryn_compose_prepared_facts *out)
{
    *out = p->facts;
}

litryn_result litryn_compose_prepared_prefix(const litryn_compose_prepared_boundary *p,
                                             litryn_compose_prefix **out)
{
    litryn_compose_prefix *owner = p->owner;
    if (owner && (patch_end(&owner->patch, 1) != patch_start(&owner->patch, 1) ||
                  patch_bytes(&owner->patch, 1)))
    {
        TRY(litryn_compose_prefix_retain(owner));
        *out = owner;
    }
    else
    {
        *out = NULL;
    }
    return LITRYN_OK;
}

static bool replacement_equal(const litryn_line_discretionary_replacement *a,
                              const litryn_line_discretionary_replacement *b)
{
    return a->logical_start == b->logical_start && a->logical_length == b->logical_length &&
           a->length == b->length &&
           (!a->length || (a->utf8 && b->utf8 && !memcmp(a->utf8, b->utf8, a->length)));
}

static litryn_result prepared_context(litryn_compose_evaluator *e,
                                      const litryn_compose_prepared_boundary *p,
                                      const litryn_line_plan_line *line,
                                      litryn_compose_prepared_use use,
                                      litryn_discretionary_context *context, bool *eligible)
{
    *eligible = false;
    const litryn_line_plan_line *canonical = &p->facts.candidate;
    if (line->paragraph != canonical->paragraph || line->source != canonical->source ||
        line->source_index != canonical->source_index ||
        line->visible_end != canonical->visible_end ||
        line->consumed_boundary != canonical->consumed_boundary || line->end != canonical->end ||
        line->word_start != canonical->word_start || line->word_length != canonical->word_length ||
        line->logical_start < canonical->logical_start ||
        line->logical_start >= p->facts.left_start ||
        (use.incoming_prefix && (!p->facts.bounded_floor_valid || !use.has_left_splice_floor ||
                                 use.left_splice_floor >= p->facts.left_start)))
    {
        return LITRYN_OK;
    }
    litryn_line_discretionary_request q = boundary_request(e, line);
    q.has_left_splice_floor = use.has_left_splice_floor;
    q.left_splice_floor = use.left_splice_floor;
    TRY(litryn_discretionary_inspect(&q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                     line->word_start, line->word_length, context));
    if (context->outcome != LITRYN_LINE_DISCRETIONARY_READY ||
        context->policy.left_transform_floor > p->facts.left_start)
    {
        return LITRYN_OK;
    }
    /* Bounded reuse admits exactly the requested EGC/concat floor. Run-floor
     * promotion or a floor at the splice stays exact. Both physical starts are
     * strictly before LEFT: identical context, retry probes and BOT/EOT flags. */
    if (use.incoming_prefix && context->policy.left_transform_floor != use.left_splice_floor)
    {
        return LITRYN_OK;
    }
    *eligible = true;
    return LITRYN_OK;
}

static bool reconstruction_candidate(const litryn_compose_prepared_boundary *p,
                                     const litryn_line_plan_line *line)
{
    const litryn_line_plan_line *a = &p->facts.candidate;
    return line->paragraph == a->paragraph && line->source == a->source &&
           line->source_index == a->source_index && line->visible_end == a->visible_end &&
           line->consumed_boundary == a->consumed_boundary && line->end == a->end &&
           line->word_start == a->word_start && line->word_length == a->word_length;
}

litryn_result litryn_compose_prepared_can_reuse(litryn_compose_evaluator *e,
                                                const litryn_compose_prepared_boundary *p,
                                                const litryn_line_plan_line *line,
                                                litryn_compose_prepared_use use, bool *eligible)
{
    if (p->facts.reconstruction)
    {
        if (!reconstruction_candidate(p, line))
        {
            *eligible = false;
            return LITRYN_OK;
        }
        litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
        return litryn_line_reconstruct_can_reuse(p->owner->patch.reconstruction, &q, eligible);
    }
    litryn_discretionary_context context;
    return prepared_context(e, p, line, use, &context, eligible);
}

static bool reconstruction_equal(const litryn_line_reconstruct_view *a,
                                 const litryn_line_reconstruct_view *z)
{
    if (a->linebreak != z->linebreak || a->paragraph != z->paragraph ||
        a->boundary != z->boundary || a->patch_count != z->patch_count ||
        a->glyph_count != z->glyph_count || a->cluster_count != z->cluster_count)
    {
        return false;
    }
#define SAME(field) (x->field == y->field)
    for (size_t i = 0; i < a->patch_count; ++i)
    {
        const litryn_line_reconstruct_patch *x = &a->patches[i];
        const litryn_line_reconstruct_patch *y = &z->patches[i];
        if (!(SAME(original_run) && SAME(logical_start) && SAME(logical_length) && SAME(side) &&
              SAME(first_glyph) && SAME(glyph_count) && SAME(first_cluster) &&
              SAME(cluster_count) && SAME(units_per_em) && SAME(capabilities) &&
              SAME(natural_advance) && SAME(prefix_splice_safe) && SAME(suffix_splice_safe)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->glyph_count; ++i)
    {
        const litryn_typesetting_glyph *x = &a->glyphs[i];
        const litryn_typesetting_glyph *y = &z->glyphs[i];
        if (!(SAME(glyph) && SAME(cluster) && SAME(x_advance) && SAME(y_advance) &&
              SAME(x_offset) && SAME(y_offset) && SAME(flags)))
        {
            return false;
        }
    }
    for (size_t i = 0; i < a->cluster_count; ++i)
    {
        const litryn_typesetting_cluster *x = &a->clusters[i];
        const litryn_typesetting_cluster *y = &z->clusters[i];
        if (!(SAME(run) && SAME(logical_start) && SAME(logical_length) && SAME(first_glyph) &&
              SAME(glyph_count) && SAME(flags)))
        {
            return false;
        }
    }
#undef SAME
    return true;
}

litryn_result litryn_compose_prepared_verify(litryn_compose_evaluator *e,
                                             const litryn_compose_prepared_boundary *p,
                                             const litryn_line_plan_line *line,
                                             litryn_compose_prepared_use use,
                                             litryn_line_discretionary_policy_fn policy, void *user,
                                             bool *matches)
{
    if (p->facts.reconstruction)
    {
        if (!reconstruction_candidate(p, line))
        {
            *matches = false;
            return LITRYN_OK;
        }
        litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
        bool eligible = false;
        TRY(litryn_line_reconstruct_can_reuse(p->owner->patch.reconstruction, &q, &eligible));
        *matches = false;
        if (!eligible)
        {
            return LITRYN_OK;
        }
        litryn_line_reconstruct_report r;
        TRY(litryn_line_reconstruct_build(e->allocator, &q, &r));
        if (!r.result)
        {
            return LITRYN_OK;
        }
        litryn_line_reconstruct_view view;
        litryn_result status = litryn_line_reconstruct_get(r.result, &view);
        if (status == LITRYN_OK)
        {
            *matches = reconstruction_equal(&p->owner->patch.r, &view);
        }
        litryn_line_reconstruct_destroy(r.result);
        return status;
    }
    litryn_discretionary_context context;
    bool eligible = false;
    TRY(prepared_context(e, p, line, use, &context, &eligible));
    if (!eligible)
    {
        *matches = false;
        return LITRYN_OK;
    }
    litryn_line_discretionary_transform t = {0};
    bool available = false;
    TRY(policy(user, &context.policy, &t, &available));
    *matches = available && replacement_equal(&t.left, &p->transform.left) &&
               replacement_equal(&t.right, &p->transform.right);
    return LITRYN_OK;
}

/* Measurement fragments are the kept patch runs' measurement groups, exactly as copy_patch
 * publishes them (group_assign). Cached only on explicit request, preserving no-expansion
 * allocations. */
litryn_result litryn_compose_prepared_measure(litryn_compose_evaluator *e,
                                              litryn_compose_prepared_boundary *p)
{
    litryn_compose_prefix *owner = p->owner;
    if (!owner || owner->measured)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_init(&owner->fragments, owner->allocator, sizeof(litryn_shaped_fragment),
                           _Alignof(litryn_shaped_fragment)));
    const litryn_line_discretionary_view *v = &owner->patch.d;
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_line_discretionary_patch *patch = &v->patches[side];
        litryn_flow_join group = {.run = SIZE_MAX};
        bool held = false;
        for (size_t i = patch->first_run; i < patch->first_run + patch->run_count; ++i)
        {
            const litryn_line_discretionary_run *r = &v->runs[i];
            if (!r->cluster_count)
            {
                continue;
            }
            const litryn_line_compose_run run = {.key = r->key,
                                                 .face = r->face,
                                                 .level = r->level,
                                                 .direction = r->direction,
                                                 .shaping_direction = r->direction,
                                                 .script = r->script,
                                                 .units_per_em = r->units_per_em,
                                                 .capabilities = r->capabilities};
            litryn_shaped_fragment f = {.key = r->key,
                                        .face = r->face,
                                        .script = r->script,
                                        .shaping_direction = r->direction,
                                        .units_per_em = r->units_per_em};
            TRY(glyph_design(v->glyphs, r->first_glyph, r->glyph_count, &f.design_advance));
            for (size_t ci = r->first_cluster; ci < r->first_cluster + r->cluster_count; ++ci)
            {
                const litryn_line_discretionary_cluster *c = &v->clusters[ci];
                for (size_t mi = c->first_mapping; mi < c->first_mapping + c->mapping_count; ++mi)
                {
                    const litryn_line_discretionary_mapping *m = &v->mappings[mi];
                    if (m->display_start < c->display_start + c->display_length &&
                        m->display_start + m->display_length > c->display_start)
                    {
                        f.origin_mask |= UINT32_C(1) << m->origin;
                    }
                }
            }
            const size_t open = group.run;
            litryn_layout_unit unused = 0;
            TRY(patch_group(&e->b, &run, patch->original_run, f.design_advance, &group, &unused));
            litryn_shaped_fragment *last = owner->fragments.data;
            if (held && open != SIZE_MAX && group.run == open)
            {
                /* One group with the fragment before it. */
                last += owner->fragments.length - 1;
                last->design_advance = group.design;
                last->base_advance = group.width;
                last->origin_mask |= f.origin_mask;
                continue;
            }
            f.base_advance = group.width;
            TRY(litryn_vector_append(&owner->fragments, &f, 1));
            held = true;
        }
        if (!side)
        {
            owner->left_fragments = owner->fragments.length;
        }
    }
    owner->measured = true;
    return LITRYN_OK;
}

void litryn_compose_prepared_fragments(const litryn_compose_prepared_boundary *p,
                                       const litryn_shaped_fragment **out, size_t *count)
{
    *out = p->owner->fragments.data;
    *count = p->owner->left_fragments;
}

void litryn_compose_prefix_fragments(const litryn_compose_prefix *p,
                                     const litryn_shaped_fragment **out, size_t *count)
{
    *out = p->fragments.data ? (const litryn_shaped_fragment *)p->fragments.data + p->left_fragments
                             : NULL;
    *count = p->fragments.length - p->left_fragments;
}

/* Reconstructed sides each have exactly one original measurement fragment.
 * Preserve full metrics for inspection and separately measure the retained suffix
 * after ordinary-space suppression. No sum of individually rounded clusters. */
static litryn_result reconstruction_index(litryn_compose_prepared_boundary *p, size_t slot)
{
    litryn_compose_prefix *owner = p->owner;
    const litryn_line_reconstruct_view *v = &owner->patch.r;
    litryn_linebreak_view breaks;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    TRY(litryn_linebreak_get(v->linebreak, &breaks));
    TRY(litryn_typesetting_get(breaks.typesetting, &text));
    TRY(litryn_text_itemization_get(text.itemization, &input));
    TRY(litryn_vector_init(&owner->fragments, owner->allocator, sizeof(litryn_shaped_fragment),
                           _Alignof(litryn_shaped_fragment)));
    for (size_t side = 0; side < 2; ++side)
    {
        const litryn_line_reconstruct_patch *patch = &v->patches[side];
        const litryn_typesetting_run_view r_at =
            litryn_typesetting_run_at(&text, patch->original_run);
        const litryn_typesetting_run_view *r = &r_at;
        litryn_compose_cluster_view view = {.count = patch->cluster_count,
                                            .cache_index = slot + side,
                                            .valid = p->facts.certified,
                                            .nonbacktracking = true};
        litryn_shaped_fragment f = {.key = r->record->key,
                                    .face = r->record->face,
                                    .script = r->record->script,
                                    .shaping_direction = r->record->direction,
                                    .units_per_em = patch->units_per_em,
                                    .origin_mask = UINT32_C(1)};
        size_t scalar = 0;
        /* One binary lower-bound, then one forward scalar pass per side. */
        size_t high = text.scalar_count;
        while (scalar < high)
        {
            size_t mid = scalar + (high - scalar) / 2;
            if (litryn_typesetting_scalar_at(&text, mid).logical_start < patch->logical_start)
            {
                scalar = mid + 1;
            }
            else
            {
                high = mid;
            }
        }
        const size_t patch_scalar = scalar;
        size_t trailing = 0;
        int64_t trailing_design = 0;
        for (size_t i = 0; i < patch->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &v->clusters[patch->first_cluster + i];
            litryn_shaped_cluster value = {
                .display_utf8 = input.utf8 + c->logical_start,
                .display_length = c->logical_length,
                .logical_start = c->logical_start,
                .logical_length = c->logical_length,
                .affinity = side ? LITRYN_LINE_COMPOSE_AFTER : LITRYN_LINE_COMPOSE_BEFORE,
                .level = r->record->level,
                .direction = r->record->direction,
                .geometry = f,
                .left_glyph = c->glyph_count ? v->glyphs[c->first_glyph].glyph : UINT32_MAX,
                .right_glyph = c->glyph_count ? v->glyphs[c->first_glyph + c->glyph_count - 1].glyph
                                              : UINT32_MAX};
            value.geometry.design_advance = 0;
            for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
            {
                ++view.glyph_count;
                int64_t a = v->glyphs[g].x_advance;
                view.nonbacktracking &= a >= 0;
                if ((a > 0 && value.geometry.design_advance > INT64_MAX - a) ||
                    (a < 0 && value.geometry.design_advance < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                value.geometry.design_advance += a;
            }
            int64_t a = value.geometry.design_advance;
            if ((a > 0 && f.design_advance > INT64_MAX - a) ||
                (a < 0 && f.design_advance < INT64_MIN - a))
            {
                return LITRYN_ERROR_LIMIT;
            }
            f.design_advance += a;
            litryn_layout_unit size;
            TRY(litryn_layout_from_length(r->record->key.size, &size));
            TRY(litryn_layout_scale_advance(a, size, patch->units_per_em,
                                            &value.geometry.base_advance));
            if (value.geometry.base_advance < 0)
            {
                view.valid = false;
            }
            while (scalar < text.scalar_count &&
                   litryn_typesetting_scalar_at(&text, scalar).logical_start < c->logical_start)
            {
                ++scalar;
            }
            const litryn_typesetting_scalar s_value =
                scalar < text.scalar_count ? litryn_typesetting_scalar_at(&text, scalar)
                                           : (litryn_typesetting_scalar){0};
            const litryn_typesetting_scalar *s = scalar < text.scalar_count ? &s_value : NULL;
            bool single = s && s->logical_start == c->logical_start &&
                          s->logical_length == c->logical_length && s->level == 0;
            view.valid &= single;
            if (single && s->value == 0x20 && s->kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE)
            {
                ++trailing;
                if ((a > 0 && trailing_design > INT64_MAX - a) ||
                    (a < 0 && trailing_design < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                trailing_design += a;
            }
            else
            {
                trailing = 0;
                trailing_design = 0;
            }
            TRY(litryn_vector_append(&owner->clusters, &value, 1));
        }
        view.valid &= view.nonbacktracking;
        view.suppressed_count = side ? 0 : trailing;
        /* A LEFT patch that is all suppressed spaces (a break after a space the next letter kerns
         * with) measures nothing; where suppression would reach on into the original middle (an
         * ordinary space just before it, which prose's collapsed spaces never leave) it stays
         * exact. */
        if (!side && trailing == view.count &&
            (patch_scalar == 0 || patch_scalar > text.scalar_count ||
             (litryn_typesetting_scalar_at(&text, patch_scalar - 1).value == 0x20 &&
              litryn_typesetting_scalar_at(&text, patch_scalar - 1).kind ==
                  LITRYN_TEXT_ITEM_ORDINARY_SPACE)))
        {
            view.valid = false;
        }
        litryn_layout_unit size;
        TRY(litryn_layout_from_length(r->record->key.size, &size));
        if (!side)
        {
            if ((trailing_design > 0 && f.design_advance < INT64_MIN + trailing_design) ||
                (trailing_design < 0 && f.design_advance > INT64_MAX + trailing_design))
            {
                return LITRYN_ERROR_LIMIT;
            }
            f.design_advance -= trailing_design;
        }
        TRY(litryn_layout_scale_advance(f.design_advance, size, patch->units_per_em,
                                        &f.base_advance));
        if (!side)
        {
            if (f.base_advance < 0 || f.base_advance > patch->natural_advance)
            {
                view.valid = false;
            }
            else
            {
                p->facts.left_suppression = patch->natural_advance - f.base_advance;
                /* One group, its retained clusters measured with the original text before it. */
                p->facts.left_head_retained.design = f.design_advance;
                p->facts.left_head_retained.width = f.base_advance;
            }
        }
        TRY(litryn_vector_append(&owner->fragments, &f, 1));
        if (!side)
        {
            owner->left_fragments = owner->fragments.length;
        }
        owner->cluster_views[side] = view;
    }
    p->facts.certified &= owner->cluster_views[0].valid && owner->cluster_views[1].valid;
    owner->measured = true;
    return LITRYN_OK;
}

litryn_result litryn_compose_prepared_index_clusters(litryn_compose_prepared_boundary *p,
                                                     size_t slot)
{
    litryn_compose_prefix *owner = p->owner;
    if (!owner || owner->clusters_indexed)
    {
        return LITRYN_OK;
    }
    if (slot == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_vector_init(&owner->clusters, owner->allocator, sizeof(litryn_shaped_cluster),
                           _Alignof(litryn_shaped_cluster)));
    if (p->facts.reconstruction)
    {
        TRY(reconstruction_index(p, slot));
    }
    else
    {
        const litryn_line_discretionary_view *v = &owner->patch.d;
        for (size_t side = 0; side < 2; ++side)
        {
            const litryn_line_discretionary_patch *patch = &v->patches[side];
            litryn_compose_cluster_view view = {.count = patch->cluster_count,
                                                .nonbacktracking = true,
                                                .cache_index = slot + side,
                                                .valid =
                                                    side ? owner->facts.bidi : p->facts.certified};
            /* A patch at one level (proved above), its clusters stored in its own direction:
             * the paragraph's, or an embedded run's against it. */
            const unsigned char level =
                patch->run_count ? v->runs[patch->first_run].level : owner->base_level;
            for (size_t k = 0; k < patch->cluster_count; ++k)
            {
                size_t ci = patch->first_cluster + (level & 1 ? patch->cluster_count - 1 - k : k);
                const litryn_line_discretionary_cluster *c = &v->clusters[ci];
                const litryn_line_discretionary_run *r = &v->runs[c->run];
                litryn_shaped_cluster out = {
                    .display_utf8 = v->display_utf8 + c->display_start,
                    .display_length = c->display_length,
                    .level = r->level,
                    .direction = r->direction,
                    .left_glyph = c->glyph_count ? v->glyphs[c->first_glyph].glyph : UINT32_MAX,
                    .right_glyph = c->glyph_count
                                       ? v->glyphs[c->first_glyph + c->glyph_count - 1].glyph
                                       : UINT32_MAX,
                    .geometry = {.key = r->key,
                                 .face = r->face,
                                 .script = r->script,
                                 .shaping_direction = r->direction,
                                 .units_per_em = r->units_per_em}};
                view.valid &= c->display_length && r->level == level;
                int64_t design = 0;
                for (size_t g = c->first_glyph; g < c->first_glyph + c->glyph_count; ++g)
                {
                    ++view.glyph_count;
                    int64_t a = v->glyphs[g].x_advance;
                    view.nonbacktracking &= a >= 0;
                    if ((a > 0 && design > INT64_MAX - a) || (a < 0 && design < INT64_MIN - a))
                    {
                        return LITRYN_ERROR_LIMIT;
                    }
                    design += a;
                }
                out.geometry.design_advance = design;
                litryn_layout_unit size;
                litryn_layout_unit scaled;
                TRY(litryn_layout_from_length(r->key.size, &size));
                TRY(litryn_layout_scale_advance(design, size, r->units_per_em, &scaled));
                if (scaled == INT64_MIN)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                out.geometry.base_advance = scaled < 0 ? -scaled : scaled;
                if (c->display_length >= LITRYN_LINE_COMPOSE_NONE)
                {
                    return LITRYN_ERROR_LIMIT; /* Past the record width. */
                }
                litryn_line_compose_cluster association_cluster = {
                    .display_start = c->display_start,
                    .display_length = (litryn_u32)c->display_length};
                size_t lo = SIZE_MAX;
                size_t hi = 0;
                size_t anchor = SIZE_MAX;
                for (size_t mi = c->first_mapping; mi < c->first_mapping + c->mapping_count; ++mi)
                {
                    const litryn_line_discretionary_mapping *m = &v->mappings[mi];
                    litryn_line_compose_mapping map = {
                        .display_start = m->display_start,
                        .display_length = m->display_length,
                        .logical_start = m->logical_start,
                        .logical_length = m->logical_length,
                        .origin = m->origin,
                        .affinity = side ? LITRYN_LINE_COMPOSE_AFTER : LITRYN_LINE_COMPOSE_BEFORE};
                    association_map(&association_cluster, &map, &lo, &hi, &anchor);
                    if (m->display_length &&
                        m->display_start < c->display_start + c->display_length &&
                        m->display_start + m->display_length > c->display_start)
                    {
                        out.geometry.origin_mask |= UINT32_C(1) << m->origin;
                    }
                }
                TRY(association_finish(&association_cluster, lo, hi, anchor));
                out.logical_start = association_cluster.logical_start;
                out.logical_length = association_cluster.logical_length;
                out.affinity = (unsigned char)association_cluster.affinity;
                TRY(litryn_vector_append(&owner->clusters, &out, 1));
            }
            owner->cluster_views[side] = view;
        }
    }
    owner->cluster_views[0].clusters = owner->clusters.data;
    owner->cluster_views[1].clusters =
        owner->clusters.data
            ? (const litryn_shaped_cluster *)owner->clusters.data + owner->cluster_views[0].count
            : NULL;
    owner->clusters_indexed = true;
    return LITRYN_OK;
}

void litryn_compose_prepared_clusters(const litryn_compose_prepared_boundary *p,
                                      litryn_compose_cluster_view *out)
{
    *out = p->owner->cluster_views[0];
}

void litryn_compose_prefix_clusters(const litryn_compose_prefix *p,
                                    litryn_compose_cluster_view *out)
{
    *out = p->cluster_views[1];
}

litryn_result litryn_compose_build_internal(litryn_allocator allocator,
                                            const litryn_line_compose_request *request,
                                            const litryn_line_plan *plan,
                                            litryn_line_compose_report *out)
{
    return build_internal(allocator, request, plan, false, out);
}
