#include "line_compose_internal.h"
#include "blocks.h"
#include "line_discretionary_internal.h"
#include "line_records.h"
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

/* What stands before a line as a result or a chunk numbers it: the records of each piece kind, and
 * the shaping runs that final runs number their measurement groups by. */
typedef struct line_base
{
    size_t kind[LITRYN_LINE_COMPOSE_KINDS];
    size_t fragments;
} line_base;

/* What a build kept of another result, gap after gap: a patch's runs and shifts, which every result
 * whose patch says the same holds together. */
typedef struct kept_lines
{
    litryn_allocator allocator;
    size_t references;
    litryn_stretch_list runs;
    litryn_vector shift; /* litryn_line_compose_shift, one more than the runs. */
    /* The paragraphs and lines up to the last gap's end, there and here: of all of them once
     * every gap is given (kept_close). */
    size_t was[2], now[2];
    litryn_paragraph_stretches made;
} kept_lines;

/* A patch, and what holds its runs (NULL when it has none). */
typedef struct held_patch
{
    litryn_line_compose_patch is;
    kept_lines *kept;
} held_patch;

/* A result is also a chunk: its arrays of the piece kinds (bytes, mappings, runs, glyphs,
 * clusters, visual, lines, bidi, paragraphs) hold the records it composed, which later results may
 * take by reference. */
struct litryn_line_compose_result
{
    litryn_allocator allocator;
    const litryn_typesetting_result *input;
    litryn_vector bytes, paragraphs, lines, mappings, runs, glyphs, clusters, bidi, visual;
    size_t fragments; /* The shaping runs its lines had. */
    /* The pieces its records stand in when it takes any from another result, each holding its
     * chunk, and what they hold together. */
    litryn_vector pieces;
    line_base total;
    /* The shaping its lines' runs read, in the lines' order (shape_owner). */
    litryn_blocks shapes;
    /* Once built: its counts of clusters and glyphs; whether some runs read theirs from shaping
     * (litryn_line_compose_run.shape), its arrays then holding the others'; its
     * run index for clusters, then glyphs (litryn_line_compose_piece.run_index); and its own
     * records as one piece, which a view of it reads when it takes none from another result. */
    size_t cluster_total, glyph_total;
    bool in_order; /* Each visual cluster shows the cluster of its number, and `visual` has none. */
    bool shared;
    litryn_vector run_index[2];
    litryn_line_compose_piece whole;
    size_t references;       /* Holders of the result. */
    size_t chunk_references; /* Pieces reading its arrays. */
    held_patch patch;        /* Its stamp, and what its last build kept. */
    /* The patch of the build its origin names (the first whose lines its lines equal). */
    held_patch origin_patch;
    /* From the result its request's reach stamped (litryn_line_compose_patch_from). */
    held_patch reach;
    litryn_line_records *records[LITRYN_LINE_STAGES]; /* The stages' of its own lines. */
    litryn_vector run_records; /* run_slot: those of its own lines, by their first lines. */
    void (*run_drop)(const struct litryn_run_record *);
};

typedef struct run_slot
{
    size_t line;
    const struct litryn_run_record *record;
} run_slot;

/* How many visual clusters a result has, one a cluster: none stands for them where each shows the
 * cluster of its own number (share). */
static size_t visual_length(const litryn_line_compose_result *r)
{
    return r->in_order ? r->cluster_total : r->visual.length;
}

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
                                               glyphs, clusters, visual_length(r), r->lines.length,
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
    litryn_line_compose_report report;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    litryn_flow_engine *engine;
    litryn_vector bidi_scratch, final_runs;
    litryn_line_discretionary_scratch discretionary; /* Every discretionary this builder builds. */
    patch_state active, pending;
    bool borrowed_active, planned;
    size_t planned_paragraphs; /* A plan's: the first so many of the text. */
    /* The search's evaluator: it measures lines, so tabs take no leaders (they paint, and change
     * no width). */
    bool measuring;
    bool borrowed_engine; /* request->engine: neither its work counted nor destroyed here. */
    /* A count or index past the 32-bit record width (LITRYN_LINE_COMPOSE_NONE): refused at the end.
     */
    bool too_wide;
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
        litryn_text_cursor own = {0};
        litryn_text_cursor *const text = litryn_text_view_cursor(&b->input, &own);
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
            if (design && !(c->logical_length == 1 &&
                            litryn_text_byte_at(&b->input, text, c->logical_start) == 0x20))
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
           litryn_typesetting_same_key(&r->key, &o->record->key) &&
           r->face.value == o->record->face.value && r->level == o->record->level &&
           r->direction == o->record->direction && r->shaping_direction == o->record->direction &&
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

/* Copy a whole-cluster original/reconstructed shape fragment. Its clusters and their glyphs
 * are in logical order (litryn_shape_publish), so both are one range in either direction.
 * A storage cut inside a shaping run is no break in the measured run. */
static litryn_result copy_logical(builder *b, const litryn_typesetting_run_view *state,
                                  const litryn_typesetting_view *view, size_t first, size_t count,
                                  size_t start, size_t end, litryn_u32 upem,
                                  litryn_u32 capabilities, litryn_layout_unit *width)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (!count)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    litryn_typesetting_reader reader = litryn_typesetting_read(view, LITRYN_TYPESETTING_CLUSTERS);
    const litryn_typesetting_piece *piece = litryn_typesetting_reader_piece(&reader, first);
    const litryn_typesetting_cluster a = litryn_typesetting_cluster_in(piece, first);
    litryn_typesetting_stand own = {0};
    const bool together = first + count <= piece->end[LITRYN_TYPESETTING_CLUSTERS];
    const litryn_typesetting_piece *last =
        together
            ? piece
            : litryn_typesetting_seek(view, &own, LITRYN_TYPESETTING_CLUSTERS, first + count - 1);
    const litryn_typesetting_cluster z = litryn_typesetting_cluster_in(last, first + count - 1);
    if (a.logical_start != start || (size_t)z.logical_start + z.logical_length != end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY);
    }
    const size_t base = b->result->bytes.length;
    const size_t first_glyph = a.first_glyph;
    const size_t past = (size_t)z.first_glyph + z.glyph_count;
    const size_t glyph_count = past - first_glyph;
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
                                   .tab = count == 1 && (a.flags & LITRYN_TYPESETTING_CLUSTER_TAB),
                                   .tab_space = state->record->tab_space,
                                   .tab_stops = state->record->tab_stops,
                                   .object = state->record->object,
                                   .drop_cap = state->record->drop_cap};
    if (piece->packed && glyph_count && !run.tab && !run.object && together)
    {
        /* Read from shaping once built, if its records still equal these (share). */
        run.shape = piece->packed;
        run.shape_cluster = (litryn_u32)(first - piece->first[LITRYN_TYPESETTING_CLUSTERS]);
        run.shape_glyph = (litryn_u32)(first_glyph - piece->first[LITRYN_TYPESETTING_GLYPHS]);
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
    litryn_text_cursor text = {0};
    TRY(litryn_text_sequence_append(b->input.chunks, litryn_text_view_cursor(&b->input, &text),
                                    start, end - start, &b->result->bytes));
    if (glyph_count)
    {
        TRY(litryn_vector_reserve(&b->result->glyphs, b->result->glyphs.length + glyph_count));
        for (size_t g = first_glyph; g < past;)
        {
            const litryn_typesetting_piece *span =
                litryn_typesetting_seek(view, &own, LITRYN_TYPESETTING_GLYPHS, g);
            const size_t end_of = span->end[LITRYN_TYPESETTING_GLYPHS];
            for (const size_t next = end_of < past ? end_of : past; g < next; ++g)
            {
                const litryn_typesetting_glyph glyph =
                    litryn_stored_glyph(span->bytes[LITRYN_TYPESETTING_GLYPHS], span->columns,
                                        g - span->first[LITRYN_TYPESETTING_GLYPHS]);
                TRY(litryn_vector_push(&b->result->glyphs, &glyph, sizeof(glyph)));
            }
        }
    }
    for (size_t i = first; i < first + count; ++i)
    {
        const litryn_typesetting_cluster value =
            litryn_typesetting_cluster_in(litryn_typesetting_reader_piece(&reader, i), i);
        const litryn_typesetting_cluster *c = &value;
        const size_t at = c->logical_start;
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
        const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(&b->text, first);
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, c.run);
        const litryn_typesetting_run_view *r = &r_at;
        size_t next = r->first_cluster + r->cluster_count;
        if (next > last)
        {
            next = last;
        }
        const litryn_typesetting_cluster end_cluster =
            litryn_typesetting_cluster_at(&b->text, next - 1);
        const size_t finish = end_cluster.logical_start + end_cluster.logical_length;
        TRY(copy_logical(b, r, &b->text, first, next - first, c.logical_start, finish,
                         r->record->units_per_em, r->record->capabilities, width));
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
        const litryn_typesetting_piece piece = {
            .bytes = {[LITRYN_TYPESETTING_GLYPHS] = (const unsigned char *)p->r.glyphs,
                      [LITRYN_TYPESETTING_CLUSTERS] = (const unsigned char *)p->r.clusters},
            .columns = litryn_typesetting_array_columns,
            .end = {[LITRYN_TYPESETTING_GLYPHS] = p->r.glyph_count,
                    [LITRYN_TYPESETTING_CLUSTERS] = p->r.cluster_count}};
        const litryn_typesetting_view patch = {
            .only = &piece, .glyph_count = p->r.glyph_count, .cluster_count = p->r.cluster_count};
        return copy_logical(b, &original, &patch, x->first_cluster, x->cluster_count,
                            x->logical_start, x->logical_start + x->logical_length, x->units_per_em,
                            x->capabilities, width);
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

/* The patches of break `s` for the line from `start`, `planned` as a plan has it or NULL. */
static litryn_result reconstruct(builder *b, const litryn_flow_selection *s,
                                 const litryn_line_plan_line *planned, size_t start, size_t floor)
{
    litryn_lineflow_report handoff = {.typesetting = b->request->typesetting,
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
        litryn_line_reconstruct_request q = {.typesetting = b->request->typesetting,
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
        litryn_line_discretionary_request q = {.typesetting = b->request->typesetting,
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
        if (planned && planned->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
        {
            TRY(litryn_discretionary_automatic(b->result->allocator, &q, &r));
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
            if (r.shape && r.glyph_count)
            {
                r.shape_cluster += (litryn_u32)(at - old->first_cluster);
                r.shape_glyph += (litryn_u32)(r.first_glyph - old->first_glyph);
            }
            else
            {
                r.shape = NULL;
            }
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
    return (litryn_line_compose_view){.typesetting = b->result->input,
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

/* Whether a run holds ordinary spaces alone. */
static bool spaces_alone(const builder *b, const litryn_line_compose_run *r)
{
    const litryn_line_compose_cluster *clusters = b->result->clusters.data;
    const unsigned char *bytes = b->result->bytes.data;
    for (size_t c = r->first_cluster; c < r->first_cluster + r->cluster_count; ++c)
    {
        if (clusters[c].display_length != 1 || bytes[clusters[c].display_start] != 0x20)
        {
            return false;
        }
    }
    return true;
}

/* The width a decimal stop's text, runs [from, to) after its tab, holds between the tab and its
 * first full stop (logically first), added: measured on the page from the tab, so that full stop's
 * edge facing the tab stands at the stop in either direction (LANGUAGE §4). The whole text's
 * width when it has none. The runs between show in UAX #9 L2's order within the tab's segment,
 * the tab at the paragraph's level `base`: two runs keep their logical order on the page from the
 * start edge exactly when the lowest level from one to the other, both included, has base's
 * parity, as each reversal at a level up to that lowest one swaps them; within the full stop's
 * run, decimal_side measures on the page. *open: whether text after run `to` could add to it. None
 * does past a run at `base` that has the full stop or follows it, but the line's last may be there
 * as the spaces that end a line are (UAX #9 L1). */
static litryn_result decimal_prefix(builder *b, size_t from, size_t to, unsigned char base,
                                    size_t last, litryn_layout_unit *width, bool *open)
{
    *open = true;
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
    *open = low != base;
    for (size_t k = point_run + 1; k < to; ++k)
    {
        low = runs[k].level < low ? runs[k].level : low;
        *open &= low != base || (k + 1 == to && spaces_alone(b, &runs[k]));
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
        r->leader_start = litryn_typesetting_start_at(&b->text, b->line_paragraph).base_level & 1u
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
 * from the line's content start, to the next stop; none for a tab ending its line, whose rest the
 * line keeps where no soft wrap ends it. Stops fall every four spaces of the tab's own font and
 * size. Its advance is kept on its run, in layout units; *added is their sum, which the line's
 * width and the index's both lack. The pen counts the fixed letter spacing before it, the line's
 * last tracked cluster, `last`, taking none, and the desired spacing before it (LANGUAGE §6). */
static litryn_result tab_fold(builder *b, litryn_line_compose_line *line, size_t last,
                              litryn_layout_unit *added)
{
    *added = 0;
    const litryn_layout_unit measure = line->max_inline_advance;
    litryn_layout_unit pen = 0;
    litryn_line_compose_run *runs = b->result->runs.data;
    for (size_t i = line->first_run; i < b->result->runs.length; ++i)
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
        bool open = false;
        size_t index = SIZE_MAX;
        litryn_layout_unit stop;
        unsigned align;
        litryn_tab_stops stops;
        if (!litryn_tab_table_stops(b->text.tab_lists, r->tab_stops, &stops))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool found = litryn_tab_stop_next(
            &stops, space, measure, pen,
            (litryn_typesetting_start_at(&b->text, b->line_paragraph).base_level & 1u) != 0, &stop,
            &align, &index);
        if (i + 1 == b->result->runs.length)
        {
            /* A tab ending its line takes no advance, as trailing spaces take none, and no
             * leader. */
            const litryn_layout_unit end = found && stop < measure ? stop : measure;
            line->tab_rest = line->end != LITRYN_LINEFLOW_SOFT_WRAP && end > pen ? end - pen : 0;
            index = SIZE_MAX;
        }
        else
        {
            if (!found)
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
                    litryn_typesetting_start_at(&b->text, b->line_paragraph).base_level, last,
                    &following, &open));
            }
            open |= align == LITRYN_TAB_ALIGN_END || align == LITRYN_TAB_ALIGN_CENTER;
            for (size_t k = i + 1;
                 align != LITRYN_TAB_ALIGN_START && align != LITRYN_TAB_ALIGN_DECIMAL && k < to;
                 ++k)
            {
                TRY(width_add(b, k, &following));
                TRY(tracking_add(b, &runs[k], SIZE_MAX, last, &following));
            }
            advance = litryn_tab_advance(pen, stop, align, following);
            open &= advance > 0 && to == b->result->runs.length;
        }
        r->tab_advance = advance;
        r->tab_open = open;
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
        const size_t at = litryn_typesetting_scalar_lower(&b->text, c->logical_start);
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
    TRY(tab_fold(b, &line, last, &tabs));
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

/* How a plan's line ends: the break it is made for, whether that takes patches, and whether it ends
 * the paragraph, at a separator or not. */
typedef struct line_end
{
    litryn_flow_selection selection;
    bool transformed, terminal, separator;
} line_end;

static litryn_result line_end_of(builder *b, const litryn_line_plan_line *p, line_end *out)
{
    if (p->paragraph >= b->text.paragraph_count || p->continuation || p->measure < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_typesetting_paragraph paragraph =
        litryn_typesetting_paragraph_at(&b->text, p->paragraph);
    size_t end = paragraph.logical_start + paragraph.logical_length;
    if (p->logical_start < paragraph.logical_start || p->visible_end < p->logical_start ||
        p->consumed_boundary < p->visible_end || p->consumed_boundary > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->report.paragraph = p->paragraph;
    b->report.line_start = p->logical_start;
    b->report.boundary = p->consumed_boundary;
    *out = (line_end){.selection = {.boundary = p->consumed_boundary}};
    if (p->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY)
    {
        litryn_linebreak_opportunity o_value;
        if (!litryn_linebreak_at(&b->text, p->paragraph, p->consumed_boundary, &o_value) ||
            p->visible_end != o_value.visible_end || p->end != litryn_lineflow_end_of(&o_value))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_linebreak_opportunity *o = &o_value;
        size_t si = litryn_typesetting_scalar_lower(&b->text, o->logical_boundary);
        bool shy = si > 0 && litryn_typesetting_scalar_at(&b->text, si - 1).value == 0xad &&
                   litryn_typesetting_scalar_at(&b->text, si - 1).logical_start >= p->logical_start;
        out->transformed = shy || o->safety == LITRYN_LINEBREAK_REQUIRES_RESHAPE;
        out->selection.reason = shy ? LITRYN_LINEFLOW_SOFT_HYPHEN : LITRYN_LINEFLOW_UNSAFE_SHAPING;
        out->terminal = o->terminal;
        out->separator = o->hard_break;
        return LITRYN_OK;
    }
    if (p->source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ||
        p->end != LITRYN_LINEFLOW_SOFT_WRAP || p->visible_end != p->consumed_boundary ||
        p->consumed_boundary <= p->logical_start || p->consumed_boundary >= end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->transformed = true;
    out->selection.reason = LITRYN_LINEFLOW_SOFT_HYPHEN;
    return LITRYN_OK;
}

static litryn_result selected_line(builder *b, const litryn_line_plan_line *p,
                                   litryn_layout_unit continuation_measure)
{
    if (continuation_measure < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    line_end e;
    TRY(line_end_of(b, p, &e));
    size_t floor = patch_present(&b->active) ? patch_end(&b->active, 1) : p->logical_start;
    if (floor > p->visible_end)
    {
        return refuse(b, LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED);
    }
    if (e.transformed)
    {
        TRY(reconstruct(b, &e.selection, p, p->logical_start, floor));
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
    TRY(compose_line(b, line, e.transformed, p->measure));
    if (e.terminal && (e.separator || (patch_present(&b->active) && patch_bytes(&b->active, 1))))
    {
        line = (litryn_lineflow_line){.paragraph = p->paragraph,
                                      .logical_start = p->consumed_boundary,
                                      .consumed_boundary = p->consumed_boundary,
                                      .end = LITRYN_LINEFLOW_PARAGRAPH_END};
        TRY(compose_line(b, line, false, continuation_measure));
    }
    if (e.terminal)
    {
        patch_destroy(&b->active);
    }
    return LITRYN_OK;
}

/* What the break of line p, taken as it was, leaves right of it for the line composed next: the
 * same whatever is left of it (litryn_line_compose_reuse). */
static litryn_result right_of(builder *b, const litryn_line_plan_line *p)
{
    line_end e;
    TRY(line_end_of(b, p, &e));
    if (e.transformed)
    {
        TRY(reconstruct(b, &e.selection, p, p->logical_start, p->logical_start));
        b->active = b->pending;
        b->pending = (patch_state){0};
    }
    return LITRYN_OK;
}

/* What stands before line i of a built result's own, i at most their number, as it numbers them:
 * the line's own numbers and its first run's, which an empty line has in common with the next one.
 * A line shows as many visual clusters as it has clusters. */
static line_base chunk_base(const litryn_line_compose_result *c, size_t i)
{
    line_base b = {.fragments = c->fragments};
    memcpy(b.kind, c->whole.end, sizeof(b.kind));
    if (i == c->lines.length)
    {
        return b;
    }
    const litryn_line_compose_line *l = (const litryn_line_compose_line *)c->lines.data + i;
    if (l->first_run < c->runs.length)
    {
        const litryn_line_compose_run *r =
            (const litryn_line_compose_run *)c->runs.data + l->first_run;
        b.kind[LITRYN_LINE_COMPOSE_GLYPHS] = r->first_glyph;
        b.fragments = r->measurement_fragment;
    }
    b.kind[LITRYN_LINE_COMPOSE_BYTES] = l->display_start;
    b.kind[LITRYN_LINE_COMPOSE_MAPPINGS] = l->first_mapping;
    b.kind[LITRYN_LINE_COMPOSE_RUNS] = l->first_run;
    b.kind[LITRYN_LINE_COMPOSE_CLUSTERS] = l->first_visual_cluster;
    b.kind[LITRYN_LINE_COMPOSE_VISUAL] = l->first_visual_cluster;
    b.kind[LITRYN_LINE_COMPOSE_LINES] = i;
    b.kind[LITRYN_LINE_COMPOSE_BIDI] = l->first_bidi_run;
    return b;
}

litryn_line_compose_view litryn_line_compose_pieces(const litryn_line_compose_result *r)
{
    const bool own = !r->pieces.length;
    return (litryn_line_compose_view){
        .pieces = own ? &r->whole : r->pieces.data,
        .piece_count = own ? 1 : r->pieces.length,
        .line_count = own ? r->lines.length : r->total.kind[LITRYN_LINE_COMPOSE_LINES],
        .paragraph_count =
            own ? r->paragraphs.length : r->total.kind[LITRYN_LINE_COMPOSE_PARAGRAPHS],
        .result = r};
}

/* What stands before line i of a result, i at most its lines, its paragraphs' records left out. */
static line_base result_base(const litryn_line_compose_result *r, size_t i)
{
    const litryn_line_compose_view v = litryn_line_compose_pieces(r);
    if (r->pieces.length && i == v.line_count)
    {
        return r->total;
    }
    const litryn_line_compose_piece *p = litryn_line_compose_seek(&v, LITRYN_LINE_COMPOSE_LINES, i);
    line_base b = chunk_base(p->chunk, i - p->delta[LITRYN_LINE_COMPOSE_LINES]);
    for (size_t k = 0; k < LITRYN_LINE_COMPOSE_KINDS; ++k)
    {
        b.kind[k] += p->delta[k];
    }
    b.fragments += p->fragments;
    return b;
}

/* By how much records moved that stood past `then` and stand past `now`, their logical offsets by
 * `logical`. */
static litryn_line_compose_shift moved(const line_base *now, const line_base *then, size_t logical)
{
    const size_t *a = now->kind;
    const size_t *z = then->kind;
    return (litryn_line_compose_shift){
        .clusters = a[LITRYN_LINE_COMPOSE_CLUSTERS] - z[LITRYN_LINE_COMPOSE_CLUSTERS],
        .fragments = now->fragments - then->fragments,
        .glyphs = a[LITRYN_LINE_COMPOSE_GLYPHS] - z[LITRYN_LINE_COMPOSE_GLYPHS],
        .mappings = a[LITRYN_LINE_COMPOSE_MAPPINGS] - z[LITRYN_LINE_COMPOSE_MAPPINGS],
        .bytes = a[LITRYN_LINE_COMPOSE_BYTES] - z[LITRYN_LINE_COMPOSE_BYTES],
        .logical = logical};
}

/* Whether the takes are what they say (litryn_line_compose_take): ascending and apart, within the
 * plan and the earlier composition, whole paragraphs with all their lines there, and other lines
 * of the one paragraph. */
static bool takes_valid(const builder *b, const litryn_line_plan *plan)
{
    const litryn_line_compose_reuse *u = b->request->reuse;
    const litryn_line_compose_view v = litryn_line_compose_pieces(u->previous);
    const size_t now = b->planned_paragraphs;
    for (size_t t = 0; t < u->take_count; ++t)
    {
        const litryn_line_compose_take *x = &u->takes[t];
        const size_t paragraphs = x->count ? x->count : 1;
        if (!x->lines || x->paragraph > now || paragraphs > now - x->paragraph ||
            x->earlier > v.paragraph_count || paragraphs > v.paragraph_count - x->earlier ||
            x->line > plan->line_count || x->lines > plan->line_count - x->line ||
            x->earlier_line > v.line_count || x->lines > v.line_count - x->earlier_line)
        {
            return false;
        }
        const litryn_line_compose_take *last = t ? x - 1 : NULL;
        if (last &&
            (x->line < last->line + last->lines || x->paragraph < last->paragraph + last->count ||
             (x->count && x->paragraph == last->paragraph)))
        {
            return false;
        }
        const litryn_line_compose_line a = litryn_line_compose_line_at(&v, x->earlier_line);
        const litryn_line_compose_line z =
            litryn_line_compose_line_at(&v, x->earlier_line + x->lines - 1);
        if (a.paragraph != x->earlier || z.paragraph != x->earlier + paragraphs - 1)
        {
            return false;
        }
        const litryn_lineflow_paragraph first = litryn_line_compose_paragraph_at(&v, x->earlier);
        const litryn_lineflow_paragraph end =
            litryn_line_compose_paragraph_at(&v, x->earlier + paragraphs - 1);
        if (x->count && (x->earlier_line != first.first_line ||
                         x->earlier_line + x->lines != end.first_line + end.line_count))
        {
            return false;
        }
    }
    return true;
}

/* Whether the plan's lines are a take's: under the reuse's `verify` each as it was, moved, else,
 * unless the caller holds their plans, in the paragraphs it names. */
static bool take_matches(const builder *b, const litryn_line_plan *plan,
                         const litryn_line_compose_take *x)
{
    const size_t end = x->line + x->lines;
    const size_t past = x->paragraph + (x->count ? x->count : 1);
    if (!b->request->reuse->verify)
    {
        return x->held || (litryn_line_plan_at(plan, x->line).line.paragraph == x->paragraph &&
                           litryn_line_plan_at(plan, end - 1).line.paragraph == past - 1 &&
                           (!x->count || end == plan->line_count ||
                            litryn_line_plan_at(plan, end).line.paragraph >= past));
    }
    const litryn_line_compose_view v = litryn_line_compose_pieces(b->request->reuse->previous);
    litryn_line_compose_line_reader was = litryn_line_compose_lines_read(&v);
    for (size_t k = 0; k < x->lines; ++k)
    {
        const litryn_line_selection s = litryn_line_plan_at(plan, x->line + k);
        const litryn_line_plan_line *l = &s.line;
        const litryn_line_compose_line w = litryn_line_compose_read_line(&was, x->earlier_line + k);
        const bool same = litryn_line_origin_equal(s.origin, w.origin);
        const bool known = s.origin.making && s.origin.kept_making == w.origin.making &&
                           s.origin.kept_index == w.origin.index &&
                           s.origin.kept_lines == w.origin.lines;
        if (l->paragraph - x->paragraph != w.paragraph - x->earlier ||
            l->visible_end - l->logical_start != w.logical_length ||
            l->consumed_boundary - l->logical_start != w.consumed_boundary - w.logical_start ||
            l->end != w.end ||
            w.max_inline_advance != (l->measure ? l->measure : b->request->max_inline_advance) ||
            (!same && (x->count || !known)))
        {
            return false;
        }
    }
    return true;
}

static const litryn_line_compose_shift unmoved = {0};

static void kept_drop(kept_lines *k)
{
    if (k && !--k->references)
    {
        litryn_stretch_list_destroy(&k->runs);
        litryn_vector_destroy(&k->shift);
        litryn_deallocate(k->allocator, k, sizeof(*k), _Alignof(kept_lines));
    }
}

/* Nothing given yet: a gap of none before the first run. */
static litryn_result kept_open(litryn_allocator allocator, kept_lines **out)
{
    kept_lines *k;
    TRY_PLAIN(litryn_allocate(allocator, sizeof(*k), _Alignof(kept_lines), (void **)&k));
    *k = (kept_lines){.allocator = allocator, .references = 1};
    litryn_result s = litryn_stretch_list_init(&k->runs, allocator);
    s = s == LITRYN_OK ? litryn_vector_init(&k->shift, allocator, sizeof(litryn_line_compose_shift),
                                            _Alignof(litryn_line_compose_shift))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_append(&k->shift, &unmoved, 1) : s;
    if (s != LITRYN_OK)
    {
        kept_drop(k);
        return s;
    }
    *out = k;
    return LITRYN_OK;
}

/* A run from the last gap's end to `from` there and `to` here, then a gap moved by `shift`. */
static litryn_result kept_run(kept_lines *k, const size_t from[2], const size_t to[2],
                              const litryn_line_compose_shift *shift)
{
    const litryn_edit_range paragraphs = {k->was[0], from[0], to[0] - k->now[0]};
    const litryn_edit_range lines = {k->was[1], from[1], to[1] - k->now[1]};
    TRY_PLAIN(litryn_stretch_list_add(&k->runs, paragraphs, lines));
    return litryn_vector_append(&k->shift, shift, 1);
}

/* The next paragraphs kept and their lines, `count` of each: `from` there on, `to` here on, moved
 * by `shift`. They go on the last gap where they stand beside it moved alike. */
static litryn_result kept_gap(kept_lines *k, const size_t from[2], const size_t to[2],
                              const size_t count[2], const litryn_line_compose_shift *shift)
{
    const litryn_line_compose_shift *last =
        (const litryn_line_compose_shift *)k->shift.data + k->shift.length - 1;
    if (from[0] != k->was[0] || from[1] != k->was[1] || to[0] != k->now[0] || to[1] != k->now[1] ||
        shift->clusters != last->clusters || shift->fragments != last->fragments ||
        shift->glyphs != last->glyphs || shift->mappings != last->mappings ||
        shift->bytes != last->bytes || shift->logical != last->logical)
    {
        TRY_PLAIN(kept_run(k, from, to, shift));
    }
    for (size_t i = 0; i < 2; ++i)
    {
        k->was[i] = from[i] + count[i];
        k->now[i] = to[i] + count[i];
    }
    return LITRYN_OK;
}

/* Every gap given, of `was` paragraphs and lines there and `now` here: what is past the last one is
 * a run. */
static litryn_result kept_close(kept_lines *k, const size_t was[2], const size_t now[2])
{
    if (k->was[0] != was[0] || k->was[1] != was[1] || k->now[0] != now[0] || k->now[1] != now[1])
    {
        TRY_PLAIN(kept_run(k, was, now, &unmoved));
    }
    for (size_t i = 0; i < 2; ++i)
    {
        k->was[i] = was[i];
        k->now[i] = now[i];
    }
    return litryn_stretch_list_settle(&k->runs, was, now, &k->made);
}

/* The patch `is` of k's runs, which it holds with k's other holders. */
static held_patch patch_hold(litryn_line_compose_patch is, kept_lines *k)
{
    ++k->references;
    is.made = k->made;
    is.shift = k->shift.data;
    return (held_patch){.is = is, .kept = k};
}

static void patch_drop(held_patch *p)
{
    kept_drop(p->kept);
    *p = (held_patch){0};
}

/* x, then y: the lines x kept that y kept again, and their paragraphs, moved by both (modular, as
 * each is). Every paragraph kept has lines, so the lines say where two gaps meet; one that keeps
 * only lines stands at a gap's side in one patch or both. */
static litryn_result patch_then(const held_patch *x, const held_patch *y, held_patch *out)
{
    kept_lines *k;
    TRY_PLAIN(kept_open(x->kept->allocator, &k));
    litryn_result s = LITRYN_OK;
    size_t i = 0;
    size_t j = 0;
    while (s == LITRYN_OK && i <= x->is.made.lines.count && j <= y->is.made.lines.count)
    {
        /* The paragraphs, and lines, of the result between them that x's gap i and y's gap j
         * hold. */
        const litryn_edit_index *const xs[2] = {&x->is.made.paragraphs, &x->is.made.lines};
        const litryn_edit_index *const ys[2] = {&y->is.made.paragraphs, &y->is.made.lines};
        size_t from[2];
        size_t to[2];
        size_t count[2];
        size_t ends[2][2];
        for (size_t c = 0; c < 2; ++c)
        {
            const litryn_edit_gap a = litryn_edit_index_gap(xs[c], i, x->kept->was[c]);
            const litryn_edit_gap b = litryn_edit_index_gap(ys[c], j, y->kept->was[c]);
            const size_t first = a.to > b.from ? a.to : b.from;
            ends[0][c] = a.to + a.count;
            ends[1][c] = b.from + b.count;
            const size_t end = ends[0][c] < ends[1][c] ? ends[0][c] : ends[1][c];
            from[c] = first - a.to + a.from;
            to[c] = first - b.from + b.to;
            count[c] = first < end ? end - first : 0;
        }
        if (count[1])
        {
            const litryn_line_compose_shift *u = &x->is.shift[i];
            const litryn_line_compose_shift *v = &y->is.shift[j];
            const litryn_line_compose_shift both = {.clusters = u->clusters + v->clusters,
                                                    .fragments = u->fragments + v->fragments,
                                                    .glyphs = u->glyphs + v->glyphs,
                                                    .mappings = u->mappings + v->mappings,
                                                    .bytes = u->bytes + v->bytes,
                                                    .logical = u->logical + v->logical};
            s = kept_gap(k, from, to, count, &both);
        }
        /* Gap i no later than j. */
        const bool passed =
            ends[0][1] < ends[1][1] || (ends[0][1] == ends[1][1] && ends[0][0] <= ends[1][0]);
        i += passed;
        j += !passed;
    }
    s = s == LITRYN_OK ? kept_close(k, x->kept->was, y->kept->now) : s;
    if (s == LITRYN_OK)
    {
        *out = patch_hold((litryn_line_compose_patch){.stamp = y->is.stamp,
                                                      .origin = y->is.origin,
                                                      .from = x->is.from,
                                                      .from_origin = x->is.from_origin},
                          k);
    }
    kept_drop(k);
    return s;
}

/* The lines still have their origin's patch when every build since then
 * kept them in place. Prefer the patch composed through to this build if
 * the request kept one from that same result. */
static const held_patch *patch_from(const litryn_line_compose_result *r, litryn_u64 previous)
{
    return !r || !previous                       ? NULL
           : r->reach.is.from == previous        ? &r->reach
           : r->patch.is.from == previous        ? &r->patch
           : r->origin_patch.is.from == previous ? &r->origin_patch
                                                 : NULL;
}

/* The patch from the result stamped `reach` a build keeps that patched o by p (every paragraph
 * kept in place when `same`): p itself when o is that result, else what o keeps from it (its
 * reach, its own patch, or its origin's, whose lines are o's) then p. */
static litryn_result reached(const litryn_line_compose_result *o, const held_patch *p, bool same,
                             litryn_u64 reach, held_patch *out)
{
    *out = (held_patch){0};
    const held_patch *was = !reach || !p->is.from ? NULL
                            : p->is.from == reach ? p
                                                  : patch_from(o, reach);
    if (!was)
    {
        return LITRYN_OK;
    }
    if (was != p && !same)
    {
        return patch_then(was, p, out);
    }
    *out = patch_hold(was->is, was->kept);
    out->is.stamp = p->is.stamp;
    out->is.origin = p->is.origin;
    return LITRYN_OK;
}

/* A shaping row that runs read, and how many lines begin in it; `before` when the line before those
 * reads it too. NULL for lines that read none. */
typedef struct shape_owner
{
    const void *shape;
    size_t lines;
    bool before;
} shape_owner;

static litryn_block_metric shape_measure(const void *entry)
{
    const shape_owner *owner = entry;
    return (litryn_block_metric){.sum = {owner->lines}};
}

static void shape_hold(void *entry)
{
    const shape_owner *owner = entry;
    if (owner->shape)
    {
        litryn_typesetting_chunk_hold(owner->shape);
    }
}

static void shape_drop(void *entry)
{
    const shape_owner *owner = entry;
    litryn_typesetting_chunk_let_go(owner->shape);
}

/* The rows that r's own lines [line, end) read, next. */
static litryn_result shapes_made(litryn_line_compose_result *r, size_t line, size_t end)
{
    const litryn_line_compose_line *lines = r->lines.data;
    const litryn_line_compose_run *runs = r->runs.data;
    shape_owner at = {0};
    for (; line < end; ++line)
    {
        const litryn_line_compose_line *l = &lines[line];
        bool counted = false;
        for (size_t i = l->first_run; i < l->first_run + l->run_count; ++i)
        {
            if (runs[i].shape && runs[i].shape != at.shape)
            {
                if (at.lines || at.before)
                {
                    TRY_PLAIN(litryn_blocks_append(&r->shapes, &at));
                }
                at = (shape_owner){.shape = runs[i].shape, .before = counted};
            }
            at.lines += !counted;
            counted = true;
        }
        at.lines += !counted;
    }
    return at.lines || at.before ? litryn_blocks_append(&r->shapes, &at) : LITRYN_OK;
}

/* The rows that lines [line, line + lines) of an earlier result read, next. */
static litryn_result shapes_taken(litryn_blocks *to, const litryn_blocks *was, size_t line,
                                  size_t lines)
{
    const size_t end = line + lines;
    const size_t last = litryn_blocks_find(was, 0, end - 1);
    size_t i = litryn_blocks_find(was, 0, line);
    while (line < end)
    {
        size_t before[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(was, i, before);
        if (before[0] == line && i < last)
        {
            /* Whole entries up to the one with the last line. */
            TRY_PLAIN(litryn_blocks_share(to, was, i, last - i));
            litryn_blocks_prefix(was, last, before);
            line = before[0];
            i = last;
            continue;
        }
        shape_owner at = *(const shape_owner *)litryn_blocks_get(was, i++);
        const size_t past = before[0] + at.lines;
        at.before = at.before && before[0] == line;
        at.lines = (past < end ? past : end) - line;
        TRY_PLAIN(litryn_blocks_append(to, &at));
        line += at.lines;
        if (past > end)
        {
            return LITRYN_OK;
        }
    }
    /* What the last line reads past its own entry. */
    for (bool more = true; more && i < was->count; ++i)
    {
        shape_owner next = *(const shape_owner *)litryn_blocks_get(was, i);
        more = next.before && !next.lines;
        next.lines = 0;
        TRY_PLAIN(next.before ? litryn_blocks_append(to, &next) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Lines [lines[0], lines[1]) of a result's own and its records of paragraphs [records[0],
 * records[1]) go on in r's pieces, which hold `at` so far: in the last one where they follow its
 * own moved alike. The logical offsets move by `logical`, the paragraphs named by `input`, and
 * `origin` is the piece's (litryn_line_compose_piece). */
static litryn_result piece_add(litryn_line_compose_result *r, line_base *at,
                               const litryn_line_compose_result *chunk, const size_t lines[2],
                               const size_t records[2], size_t logical, size_t input,
                               litryn_line_origin origin)
{
    line_base from = chunk_base(chunk, lines[0]);
    line_base to = chunk_base(chunk, lines[1]);
    from.kind[LITRYN_LINE_COMPOSE_PARAGRAPHS] = records[0];
    to.kind[LITRYN_LINE_COMPOSE_PARAGRAPHS] = records[1];
    litryn_line_compose_piece p = chunk->whole;
    p.fragments = at->fragments - from.fragments;
    p.logical = logical;
    p.input_paragraphs = input;
    p.origin = origin;
    for (size_t k = 0; k < LITRYN_LINE_COMPOSE_KINDS; ++k)
    {
        p.first[k] = at->kind[k];
        p.delta[k] = at->kind[k] - from.kind[k];
        p.end[k] = to.kind[k] + p.delta[k];
        at->kind[k] = p.end[k];
    }
    at->fragments = to.fragments + p.fragments;
    litryn_line_compose_piece *last =
        r->pieces.length ? (litryn_line_compose_piece *)r->pieces.data + r->pieces.length - 1
                         : NULL;
    if (last && last->chunk == chunk && last->fragments == p.fragments &&
        last->logical == logical && last->input_paragraphs == input &&
        !memcmp(last->delta, p.delta, sizeof(p.delta)) &&
        litryn_line_origin_equal(
            litryn_line_origin_on(last->origin, p.first[LITRYN_LINE_COMPOSE_LINES] -
                                                    last->first[LITRYN_LINE_COMPOSE_LINES]),
            origin))
    {
        memcpy(last->end, p.end, sizeof(p.end));
        return LITRYN_OK;
    }
    TRY_PLAIN(litryn_vector_append(&r->pieces, &p, 1));
    ++((litryn_line_compose_result *)(void *)chunk)->chunk_references;
    return LITRYN_OK;
}

/* Record i of a kind, or the nearest one piece p has or ends at. */
static size_t within(const litryn_line_compose_piece *p, unsigned kind, size_t i)
{
    return i < p->first[kind] ? p->first[kind] : i > p->end[kind] ? p->end[kind] : i;
}

/* Lines [lines[0], lines[1]) of an earlier result and its records of paragraphs [records[0],
 * records[1]) go on in r's pieces (piece_add), by those they stand in there. */
static litryn_result pieces_take(litryn_line_compose_result *r, line_base *at,
                                 const litryn_line_compose_view *was, const size_t lines[2],
                                 const size_t records[2], size_t logical, size_t input,
                                 litryn_line_origin origin)
{
    enum
    {
        LINES = LITRYN_LINE_COMPOSE_LINES,
        PARAGRAPHS = LITRYN_LINE_COMPOSE_PARAGRAPHS
    };

    const litryn_line_compose_piece *p = litryn_line_compose_seek(was, LINES, lines[0]);
    const litryn_line_compose_piece *const past = was->pieces + was->piece_count;
    for (; p < past && (p->first[LINES] < lines[1] || p->first[PARAGRAPHS] < records[1]); ++p)
    {
        const size_t first = within(p, LINES, lines[0]);
        const size_t end = within(p, LINES, lines[1]);
        const size_t record = within(p, PARAGRAPHS, records[0]);
        const size_t close = within(p, PARAGRAPHS, records[1]);
        if (first == end && record == close)
        {
            continue;
        }
        const size_t here[2] = {first - p->delta[LINES], end - p->delta[LINES]};
        const size_t held[2] = {record - p->delta[PARAGRAPHS], close - p->delta[PARAGRAPHS]};
        TRY_PLAIN(piece_add(
            r, at, p->chunk, here, held, p->logical + logical, p->input_paragraphs + input,
            origin.making ? litryn_line_origin_on(origin, first - lines[0])
                          : litryn_line_origin_on(p->origin, first - p->first[LINES])));
    }
    return LITRYN_OK;
}

/* How many lines from one of origin o on are its run's. */
static size_t run_rest(litryn_line_origin o)
{
    litryn_u32 first = 0;
    litryn_u32 end = 0;
    if (o.index >= o.lines)
    {
        return SIZE_MAX;
    }
    litryn_line_origin_run(o.lines, o.index, &first, &end);
    return end - o.index;
}

static const litryn_line_origin no_origin = {0};

/* Some lines of a paragraph composed anew, taken. Those of a run are named one way in the plan and
 * one way in the earlier result, the same or not (litryn_line_origin). `told` is NULL or what
 * the patch tells of: of these lines those of the same name. */
static litryn_result lines_taken(builder *b, const litryn_line_plan *plan,
                                 const litryn_line_compose_take *x, line_base *at, kept_lines *told)
{
    const litryn_line_compose_result *o = b->request->reuse->previous;
    const litryn_line_compose_view was = litryn_line_compose_pieces(o);
    /* Where the paragraph's own record stands: before these lines or past them. */
    const size_t past = at->kind[LITRYN_LINE_COMPOSE_PARAGRAPHS] - x->paragraph;
    const size_t records[2] = {x->earlier + past, x->earlier + past};
    const size_t logical = litryn_line_plan_at(plan, x->line).line.logical_start -
                           litryn_line_compose_line_at(&was, x->earlier_line).logical_start;
    const line_base there = result_base(o, x->earlier_line);
    const litryn_line_compose_shift shift = moved(at, &there, logical);
    for (size_t k = 0, n = 0; k < x->lines; k += n)
    {
        const litryn_line_origin now = litryn_line_plan_at(plan, x->line + k).origin;
        const litryn_line_origin had =
            litryn_line_compose_line_at(&was, x->earlier_line + k).origin;
        const size_t rest[2] = {run_rest(now), run_rest(had)};
        const bool same = litryn_line_origin_equal(now, had);
        n = x->lines - k;
        n = rest[0] < n ? rest[0] : n;
        n = rest[1] < n ? rest[1] : n;
        if (!same && !now.making)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t lines[2] = {x->earlier_line + k, x->earlier_line + k + n};
        if (same && told && records[0] >= told->was[0] && lines[0] >= told->was[1])
        {
            const size_t from[2] = {records[0], lines[0]};
            const size_t to[2] = {x->paragraph + past, x->line + k};
            const size_t count[2] = {0, n};
            TRY_PLAIN(kept_gap(told, from, to, count, &shift));
        }
        TRY_PLAIN(pieces_take(b->result, at, &was, lines, records, logical,
                              x->paragraph - x->earlier, same ? no_origin : now));
    }
    return LITRYN_OK;
}

/* Whole paragraphs taken, as many together as their logical offsets keep as far apart as they
 * were. `told` is NULL or what the patch tells of. */
static litryn_result paragraphs_taken(builder *b, const litryn_line_compose_take *x, line_base *at,
                                      kept_lines *told)
{
    const litryn_line_compose_result *o = b->request->reuse->previous;
    const litryn_line_compose_view was = litryn_line_compose_pieces(o);
    size_t line = x->earlier_line;
    for (size_t into = 0, n = 0; into < x->count; into += n)
    {
        const size_t q = x->earlier + into;
        const size_t pi = x->paragraph + into;
        n = x->count - into;
        /* A paragraph taken again, or from before one taken already, is told of no more: a run of
         * them ends where the next is neither. */
        const bool tell = told && q >= told->was[0] && line >= told->was[1];
        if (told && !tell)
        {
            const size_t again = q < told->was[0] ? told->was[0] - q : 1;
            n = again < n ? again : n;
        }
        const size_t logical = litryn_typesetting_start_at(&b->text, pi).logical_start -
                               litryn_line_compose_line_at(&was, line).logical_start;
        litryn_lineflow_paragraph last = litryn_line_compose_paragraph_at(&was, q + n - 1);
        if (litryn_typesetting_start_at(&b->text, pi + n - 1).logical_start -
                litryn_line_compose_line_at(&was, last.first_line).logical_start !=
            logical)
        {
            n = 1;
            last = litryn_line_compose_paragraph_at(&was, q);
        }
        const size_t end = last.first_line + last.line_count;
        if (tell)
        {
            const line_base there = result_base(o, line);
            const litryn_line_compose_shift shift = moved(at, &there, logical);
            const size_t from[2] = {q, line};
            const size_t to[2] = {pi, at->kind[LITRYN_LINE_COMPOSE_LINES]};
            const size_t count[2] = {n, end - line};
            TRY_PLAIN(kept_gap(told, from, to, count, &shift));
        }
        const size_t lines[2] = {line, end};
        const size_t records[2] = {q, q + n};
        TRY_PLAIN(pieces_take(b->result, at, &was, lines, records, logical, pi - q, no_origin));
        line = end;
    }
    return LITRYN_OK;
}

/* The records of a result that takes lines: its own between theirs, by pieces, and the shaping its
 * lines read. A composed paragraph's record stands with the first line composed of it, or past its
 * lines when they are all taken. */
static litryn_result pieces_join(builder *b, const litryn_line_plan *plan, kept_lines *told)
{
    litryn_line_compose_result *r = b->result;
    const litryn_line_compose_reuse *u = b->request->reuse;
    const litryn_line_compose_line *own = r->lines.data;
    line_base at = {0};
    size_t made[2] = {0}; /* Its own lines and paragraphs' records so far. */
    for (size_t t = 0; t <= u->take_count; ++t)
    {
        const litryn_line_compose_take *x = t < u->take_count ? &u->takes[t] : NULL;
        const size_t line =
            made[0] + (x ? x->line : plan->line_count) - at.kind[LITRYN_LINE_COMPOSE_LINES];
        size_t paragraphs = x ? x->paragraph : b->planned_paragraphs;
        if (x && !x->count &&
            (at.kind[LITRYN_LINE_COMPOSE_PARAGRAPHS] > paragraphs ||
             (line > made[0] && own[line - 1].paragraph == x->paragraph)))
        {
            ++paragraphs;
        }
        const size_t record = made[1] + paragraphs - at.kind[LITRYN_LINE_COMPOSE_PARAGRAPHS];
        if (line > made[0] || record > made[1])
        {
            const size_t lines[2] = {made[0], line};
            const size_t records[2] = {made[1], record};
            TRY_PLAIN(piece_add(r, &at, r, lines, records, 0, 0, no_origin));
            TRY_PLAIN(shapes_made(r, made[0], line));
            made[0] = line;
            made[1] = record;
        }
        if (x)
        {
            TRY_PLAIN(shapes_taken(&r->shapes, &u->previous->shapes, x->earlier_line, x->lines));
            TRY_PLAIN(x->count ? paragraphs_taken(b, x, &at, told)
                               : lines_taken(b, plan, x, &at, told));
            b->report.work.copied_paragraphs += x->count;
            b->report.work.copied_lines += x->lines;
            b->report.work.copied_runs += !t || x[-1].line + x[-1].lines != x->line ||
                                          x[-1].earlier_line + x[-1].lines != x->earlier_line;
        }
    }
    r->total = at;
    b->report.work.paragraphs += b->report.work.copied_paragraphs;
    b->report.work.lines += b->report.work.copied_lines;
    /* The clusters' 32-bit indexes. */
    return at.kind[LITRYN_LINE_COMPOSE_GLYPHS] >= LITRYN_LINE_COMPOSE_NONE ||
                   at.kind[LITRYN_LINE_COMPOSE_CLUSTERS] >= LITRYN_LINE_COMPOSE_NONE ||
                   at.kind[LITRYN_LINE_COMPOSE_RUNS] >= LITRYN_LINE_COMPOSE_NONE ||
                   at.kind[LITRYN_LINE_COMPOSE_MAPPINGS] >= LITRYN_LINE_COMPOSE_NONE ||
                   at.kind[LITRYN_LINE_COMPOSE_BIDI] >= LITRYN_LINE_COMPOSE_NONE
               ? LITRYN_ERROR_LIMIT
               : LITRYN_OK;
}

/* The first of a build's run records whose lines begin at `line` or after it. */
static size_t run_slot_from(const litryn_vector *slots, size_t line)
{
    const run_slot *slot = slots->data;
    size_t low = 0;
    for (size_t high = slots->length; low < high;)
    {
        const size_t middle = low + (high - low) / 2;
        if (slot[middle].line < line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* `previous` without the run records of its lines that a result made from it does not keep, those
 * in the runs of `made`. No later layout asks for them; one that uses a record holds it. */
static void runs_left(const litryn_line_compose_result *previous, const litryn_edit_index *made)
{
    const litryn_line_compose_view v = litryn_line_compose_pieces(previous);
    for (size_t k = 0; k < made->count; ++k)
    {
        const size_t past = made->range[k].end;
        for (size_t line = made->range[k].start; line < past;)
        {
            const litryn_line_compose_piece *p =
                litryn_line_compose_seek(&v, LITRYN_LINE_COMPOSE_LINES, line);
            litryn_line_compose_result *chunk = (litryn_line_compose_result *)(void *)p->chunk;
            const size_t next =
                p->end[LITRYN_LINE_COMPOSE_LINES] < past ? p->end[LITRYN_LINE_COMPOSE_LINES] : past;
            const size_t moved = p->delta[LITRYN_LINE_COMPOSE_LINES];
            litryn_vector *slots = &chunk->run_records;
            const size_t from = run_slot_from(slots, line - moved);
            const size_t to = run_slot_from(slots, next - moved);
            run_slot *slot = slots->data;
            for (size_t i = from; i < to; ++i)
            {
                chunk->run_drop(slot[i].record);
            }
            if (to > from)
            {
                memmove(slot + from, slot + to, (slots->length - to) * sizeof(*slot));
                slots->length -= to - from;
            }
            line = next;
        }
    }
}

/* A built result from its own records, as one piece already, and those it takes
 * (litryn_line_compose_reuse); and its stamp and, for a consumer of the result they come from, what
 * it kept of that one, when both have stamps. */
static litryn_result assemble(builder *b, const litryn_line_plan *plan)
{
    litryn_line_compose_result *r = b->result;
    const litryn_line_compose_reuse *u = plan ? b->request->reuse : NULL;
    const litryn_u64 stamp = b->request->stamp;
    TRY_PLAIN(litryn_blocks_init_held(&r->shapes, r->allocator, sizeof(shape_owner), shape_measure,
                                      shape_hold, shape_drop));
    r->patch.is = (litryn_line_compose_patch){.stamp = stamp, .origin = stamp};
    r->origin_patch.is = r->patch.is;
    if (!u || !u->take_count)
    {
        TRY_PLAIN(shapes_made(r, 0, r->lines.length));
        return litryn_blocks_finish(&r->shapes);
    }
    const litryn_line_compose_result *o = u->previous;
    const litryn_u64 patched = o->patch.is.stamp;
    kept_lines *kept = NULL;
    if (stamp && patched)
    {
        TRY_PLAIN(kept_open(r->allocator, &kept));
    }
    litryn_result s = pieces_join(b, plan, kept);
    s = s == LITRYN_OK ? litryn_blocks_finish(&r->shapes) : s;
    if (s == LITRYN_OK && kept && kept->was[1])
    {
        const litryn_line_compose_view was = litryn_line_compose_pieces(o);
        const size_t there[2] = {was.paragraph_count, was.line_count};
        const size_t here[2] = {b->planned_paragraphs, plan->line_count};
        s = kept_close(kept, there, here);
        if (s == LITRYN_OK)
        {
            runs_left(o, &kept->made.lines);
            /* Every line kept in place: this result's lines are the patched one's. */
            const bool same = !kept->made.lines.count;
            const litryn_u64 origin = o->patch.is.origin ? o->patch.is.origin : patched;
            r->patch = patch_hold((litryn_line_compose_patch){.stamp = stamp,
                                                              .origin = same ? origin : stamp,
                                                              .from = patched,
                                                              .from_origin = origin},
                                  kept);
            const held_patch *first =
                same && o->origin_patch.is.stamp ? &o->origin_patch : &r->patch;
            r->origin_patch = first->kept ? patch_hold(first->is, first->kept) : *first;
            s = reached(o, &r->patch, same, b->request->reach, &r->reach);
        }
    }
    kept_drop(kept);
    return s;
}

/* Every line is composed: the final runs take the place of the shaping runs they were cut from. */
static void runs_final(builder *b)
{
    b->result->fragments = b->result->runs.length;
    litryn_vector_destroy(&b->result->runs);
    b->result->runs = b->final_runs;
    b->final_runs = (litryn_vector){0};
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
}

/* A paragraph's lines from the plan's line *at on, those taken passed over (takes from *t on).
 * Its record's first line is numbered as its place among the result's own lines says
 * (pieces_join). */
static litryn_result plan_paragraph(builder *b, const litryn_line_plan *plan, size_t pi, size_t *at,
                                    size_t *t)
{
    const litryn_line_compose_reuse *u = b->request->reuse;
    const size_t takes = u ? u->take_count : 0;
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&b->text, pi);
    const size_t first = *at;
    size_t start = p.logical_start;
    litryn_row_records breaks = litryn_linebreak_from(&b->text, pi, start);
    litryn_linebreak_opportunity o;
    bool more = litryn_linebreak_next(&breaks, &o);
    litryn_lineflow_paragraph record = {.input_paragraph = pi};
    bool recorded = false;
    for (bool finished = false; !finished;)
    {
        const bool taken = *t < takes && u->takes[*t].line == *at && !u->takes[*t].count;
        if (!taken && !recorded)
        {
            record.first_line = b->result->lines.length - (*at - first);
            recorded = true;
        }
        if (*at == plan->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (taken)
        {
            const litryn_line_compose_take *x = &u->takes[(*t)++];
            if (x->paragraph != pi || !take_matches(b, plan, x))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *at += x->lines;
            const litryn_line_plan_line l = litryn_line_plan_at(plan, *at - 1).line;
            if (*at < plan->line_count && litryn_line_plan_at(plan, *at).line.continuation)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* It is composed with the line before. */
            }
            patch_destroy(&b->active);
            start = l.consumed_boundary;
            finished = start == p.logical_start + p.logical_length;
            if (!finished && (*t == takes || u->takes[*t].line != *at))
            {
                TRY(l.end == LITRYN_LINEFLOW_SOFT_WRAP ? right_of(b, &l) : LITRYN_OK);
                breaks = litryn_linebreak_from(&b->text, pi, start);
                more = litryn_linebreak_next(&breaks, &o);
            }
            continue;
        }
        const litryn_line_selection selection = litryn_line_plan_at(plan, (*at)++);
        const litryn_line_plan_line *l = &selection.line;
        if (l->paragraph != pi || l->logical_start != start || l->continuation)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* It passes over no hard break. */
        for (; more && o.logical_boundary < l->consumed_boundary;
             more = litryn_linebreak_next(&breaks, &o))
        {
            if (o.hard_break && o.logical_boundary > start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        const size_t before = b->result->lines.length;
        const litryn_line_selection next =
            *at < plan->line_count ? litryn_line_plan_at(plan, *at) : (litryn_line_selection){0};
        const litryn_layout_unit following = next.line.continuation ? next.line.measure : 0;
        TRY(selected_line(b, l, following));
        litryn_line_compose_line *made = (litryn_line_compose_line *)b->result->lines.data;
        made[before].origin = selection.origin;
        if (b->result->lines.length - before == 2)
        {
            if (*at == plan->line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            made[before + 1].origin = next.origin;
            const litryn_line_plan_line *extra = &next.line;
            ++*at;
            if (!extra->continuation || extra->paragraph != pi ||
                extra->logical_start != l->consumed_boundary ||
                extra->visible_end != l->consumed_boundary ||
                extra->consumed_boundary != l->consumed_boundary ||
                extra->end != LITRYN_LINEFLOW_PARAGRAPH_END || extra->source != l->source)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        finished = l->source == LITRYN_LINE_PLAN_BASE_OPPORTUNITY &&
                   l->consumed_boundary == p.logical_start + p.logical_length;
        if (!finished && l->consumed_boundary <= start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        start = l->consumed_boundary;
        if (!finished && l->end != LITRYN_LINEFLOW_SOFT_WRAP)
        {
            patch_destroy(&b->active);
        }
    }
    if (!recorded)
    {
        record.first_line = b->result->lines.length - (*at - first);
    }
    record.line_count = *at - first;
    TRY(litryn_vector_append(&b->result->paragraphs, &record, 1));
    ++b->report.work.paragraphs;
    return LITRYN_OK;
}

/* Room for the plan's paragraphs of which no line is taken: about one byte, cluster and glyph out
 * per one in, and a few more per line for a hyphen or a replacement. Reserving that once spares
 * growth copying the arrays again and again; a capacity changes no result, so what falls short only
 * grows. */
static litryn_result composed_room(builder *b, const litryn_line_plan *plan)
{
    const litryn_line_compose_reuse *u = b->request->reuse;
    const litryn_line_compose_take *x = u ? u->takes : NULL;
    const litryn_line_compose_take *const end = u ? x + u->take_count : NULL;
    size_t bytes = 0;
    size_t glyphs = 0;
    size_t clusters = 0;
    size_t paragraphs = 0;
    size_t lines = plan->line_count;
    for (size_t pi = 0; pi < b->planned_paragraphs; ++pi)
    {
        size_t past = pi;
        for (; x != end && x->paragraph == pi; ++x)
        {
            lines -= x->lines;
            past = pi + (x->count ? x->count : 1);
        }
        if (past > pi)
        {
            pi = past - 1;
            continue;
        }
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&b->text, pi);
        bytes += p.logical_length;
        glyphs += p.glyph_count;
        clusters += p.cluster_count;
        ++paragraphs;
    }
    if (!paragraphs || lines > SIZE_MAX / 16 || bytes > SIZE_MAX / 2 || glyphs > SIZE_MAX / 2 ||
        clusters > SIZE_MAX / 2)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve_exact(&b->result->bytes, bytes + 8 * lines));
    TRY(litryn_vector_reserve_exact(&b->result->glyphs, glyphs + 4 * lines));
    TRY(litryn_vector_reserve_exact(&b->result->clusters, clusters + 2 * lines));
    TRY(litryn_vector_reserve_exact(&b->result->lines, lines));
    return litryn_vector_reserve_exact(&b->result->paragraphs, paragraphs);
}

static litryn_result build_plan(builder *b, const litryn_line_plan *plan)
{
    if (plan->typesetting != b->request->typesetting || !litryn_line_plan_valid(plan))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    b->planned = true;
    const litryn_line_compose_reuse *reuse = b->request->reuse;
    const size_t takes = reuse ? reuse->take_count : 0;
    b->planned_paragraphs = plan->paragraph_count ? plan->paragraph_count : b->text.paragraph_count;
    if (b->planned_paragraphs > b->text.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (reuse && (!reuse->previous || (takes && !reuse->takes) ||
                  !litryn_line_compose_same_allocator(reuse->previous, b->result->allocator) ||
                  !takes_valid(b, plan)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(composed_room(b, plan));
    size_t at = 0;
    size_t t = 0;
    for (size_t pi = 0; pi < b->planned_paragraphs; ++pi)
    {
        if (t < takes && reuse->takes[t].count && reuse->takes[t].paragraph == pi)
        {
            /* Taken paragraphs add no record of their own. */
            const litryn_line_compose_take *x = &reuse->takes[t++];
            if (x->line != at || !take_matches(b, plan, x))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            at += x->lines;
            pi += x->count - 1;
        }
        else
        {
            TRY(plan_paragraph(b, plan, pi, &at, &t));
        }
    }
    if (at != plan->line_count || t != takes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    runs_final(b);
    return LITRYN_OK;
}

static litryn_result build_paragraph(builder *b, size_t pi)
{
    litryn_lineflow_paragraph record = {.input_paragraph = pi,
                                        .first_line = b->result->lines.length};
    size_t first = 0;
    size_t start = litryn_typesetting_start_at(&b->text, pi).logical_start;
    b->report.paragraph = pi;
    for (bool finished = false; !finished;)
    {
        size_t last;
        TRY(litryn_flow_segment(b->engine, pi, first, &last));
        const litryn_linebreak_opportunity terminal = litryn_flow_opportunity(b->engine, last);
        finished = terminal.terminal;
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
            while (first < last &&
                   litryn_flow_opportunity(b->engine, first).logical_boundary < prefix_end)
            {
                ++first;
            }
            if (terminal.logical_boundary < prefix_end)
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
                TRY(reconstruct(b, &s, NULL, start, prefix_end));
                s.line = (litryn_lineflow_line){
                    .paragraph = pi,
                    .logical_start = start,
                    .logical_length = s.boundary - start,
                    .consumed_boundary = s.boundary,
                    .end = litryn_flow_opportunity(b->engine, s.opportunity).terminal
                               ? LITRYN_LINEFLOW_PARAGRAPH_END
                               : LITRYN_LINEFLOW_SOFT_WRAP};
            }
            else
            {
                ++b->report.work.safe_selections;
            }
            TRY(compose_line(b, s.line, transformed, 0));
            if (s.opportunity == last)
            {
                if (finished && (terminal.hard_break ||
                                 (patch_present(&b->active) && patch_bytes(&b->active, 1) != 0)))
                {
                    litryn_lineflow_line empty = {.paragraph = pi,
                                                  .logical_start = terminal.logical_boundary,
                                                  .consumed_boundary = terminal.logical_boundary,
                                                  .end = LITRYN_LINEFLOW_PARAGRAPH_END};
                    TRY(compose_line(b, empty, false, 0));
                }
                patch_destroy(&b->active);
                start = terminal.logical_boundary;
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
    for (size_t pi = 0; pi < b->text.paragraph_count; ++pi)
    {
        TRY(build_paragraph(b, pi));
    }
    runs_final(b);
    return LITRYN_OK;
}

static litryn_result initialize(builder *b, litryn_allocator allocator)
{
    TRY(litryn_typesetting_get(b->request->typesetting, &b->text));
    TRY(litryn_text_itemization_get(b->text.itemization, &b->input));
    TRY(litryn_allocate(allocator, sizeof(*b->result), _Alignof(litryn_line_compose_result),
                        (void **)&b->result));
    *b->result = (litryn_line_compose_result){
        .allocator = allocator, .input = b->request->typesetting, .references = 1};
    TRY(litryn_vector_init(&b->result->pieces, allocator, sizeof(litryn_line_compose_piece),
                           _Alignof(litryn_line_compose_piece)));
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
            litryn_flow_serves(b->engine, b->request->typesetting, b->request->max_inline_advance)
                ? LITRYN_OK
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_flow_create(allocator, b->request->typesetting,
                                    b->request->max_inline_advance, &b->engine);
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
    if (!x->shape)
    {
        return false;
    }
    const litryn_line_compose_cluster *own =
        (const litryn_line_compose_cluster *)r->clusters.data + x->first_cluster;
    const litryn_typesetting_glyph *glyphs =
        (const litryn_typesetting_glyph *)r->glyphs.data + x->first_glyph;
    const litryn_typesetting_cluster s = litryn_line_compose_shape_cluster(x, 0);
    const litryn_glyph_span shaped = litryn_line_compose_shape_glyphs(x, 0);
    x->logical_shift = own[0].logical_start - s.logical_start;
    x->display_shift = own[0].display_start - s.logical_start;
    x->glyph_shift = (litryn_u32)(own[0].first_glyph - s.first_glyph);
    x->mapping = own[0].first_mapping;
    x->mapping_count = own[0].mapping_count;
    x->bidi = own[0].bidi_run;
    x->affinity = own[0].affinity;
    x->cluster_shift = (litryn_u32)(glyphs[0].cluster - litryn_glyph_span_at(&shaped, 0).cluster);
    for (size_t i = 0; i < x->cluster_count; ++i)
    {
        const litryn_line_compose_cluster c =
            litryn_line_compose_shaped_cluster(x, k, litryn_line_compose_shape_cluster(x, i));
        if (!cluster_same(&c, &own[i]))
        {
            return false;
        }
    }
    for (size_t i = 0; i < x->glyph_count; ++i)
    {
        litryn_typesetting_glyph g = litryn_glyph_span_at(&shaped, i);
        g.cluster = (litryn_u32)(g.cluster + x->cluster_shift);
        if (!glyph_same(&g, &glyphs[i]))
        {
            return false;
        }
    }
    return true;
}

/* A built result's runs that can read their clusters and glyphs from shaping do (shares), the
 * shaping chunks they read are held by hold_records; its arrays keep the rest and its run index is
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
    bool shared = false;
    for (size_t k = 0; k < n; ++k)
    {
        if (!tiles || !shares(r, k))
        {
            runs[k].shape = NULL;
            own_clusters += runs[k].cluster_count;
            own_glyphs += runs[k].glyph_count;
        }
        else
        {
            shared = true;
        }
    }
    if (!shared)
    {
        return LITRYN_OK;
    }
    litryn_vector clusters = {0};
    litryn_vector glyphs = {0};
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
    for (size_t i = 0; i < 2; ++i)
    {
        s = s == LITRYN_OK ? litryn_vector_init(&index[i], r->allocator, sizeof(litryn_u32),
                                                _Alignof(litryn_u32))
                           : s;
        s = s == LITRYN_OK ? litryn_vector_reserve_exact(&index[i], blocks[i]) : s;
    }
    if (s != LITRYN_OK)
    {
        litryn_vector *made[] = {&clusters, &glyphs, &index[0], &index[1]};
        for (size_t i = 0; i < sizeof(made) / sizeof(*made); ++i)
        {
            litryn_vector_destroy(made[i]);
        }
        return s;
    }
    /* Nothing fails from here. */
    const litryn_line_compose_cluster *was_clusters = r->clusters.data;
    const litryn_typesetting_glyph *was_glyphs = r->glyphs.data;
    for (size_t k = 0; k < n; ++k)
    {
        litryn_line_compose_run *x = &runs[k];
        if (x->shape)
        {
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
    r->shared = true;
    const litryn_line_compose_visual_cluster *visual = r->visual.data;
    r->in_order = r->visual.length == r->cluster_total;
    for (size_t i = 0; r->in_order && i < r->visual.length; ++i)
    {
        r->in_order = visual[i].cluster == i;
    }
    if (r->in_order)
    {
        litryn_vector_destroy(&r->visual);
    }
    return LITRYN_OK;
}

/* A built result's arrays where growth left them an eighth or more unused (doubling runs of 536
 * bytes each left 44% of them at 400 pages), then as the one piece they are. A copy that fails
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
    r->whole = chunk_piece(r);
    return LITRYN_OK;
}

litryn_result litryn_compose_build_internal(litryn_allocator allocator,
                                            const litryn_line_compose_request *request,
                                            const litryn_line_plan *plan,
                                            litryn_line_compose_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !out || !request->typesetting ||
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
        status = plan ? build_plan(b, plan) : build(b);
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
        status = status == LITRYN_OK ? assemble(b, plan) : status;
    }
    if (status != LITRYN_OK || b->report.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        litryn_line_compose_destroy(b->result);
    }
    else
    {
        b->report.result = b->result;
        b->report.work.runs = b->result->runs.length;
        b->report.work.glyphs = b->result->glyph_total;
        b->report.work.clusters = b->result->cluster_total;
        b->report.work.mappings = b->result->mappings.length;
        b->report.work.display_bytes = b->result->bytes.length;
        b->report.work.visual_clusters = visual_length(b->result);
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

static bool run_equal(litryn_line_compose_run_ref x, litryn_line_compose_run_ref y)
{
    const litryn_line_compose_run *a = x.record;
    const litryn_line_compose_run *b = y.record;
    return x.line == y.line && x.display_start == y.display_start &&
           x.first_glyph == y.first_glyph && x.first_cluster == y.first_cluster &&
           x.measurement_fragment == y.measurement_fragment &&
           a->display_length == b->display_length &&
           litryn_typesetting_key_alike(&a->key, &b->key) && a->face.value == b->face.value &&
           a->level == b->level && a->direction == b->direction &&
           a->shaping_direction == b->shaping_direction &&
           memcmp(a->script.tag, b->script.tag, sizeof(a->script.tag)) == 0 &&
           a->units_per_em == b->units_per_em && a->capabilities == b->capabilities &&
           a->glyph_count == b->glyph_count && a->cluster_count == b->cluster_count &&
           a->tab == b->tab && a->tab_open == b->tab_open && a->tab_advance == b->tab_advance &&
           a->tab_space == b->tab_space && a->tab_stops.list == b->tab_stops.list &&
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
           a->desired_advance == b->desired_advance && a->tab_rest == b->tab_rest &&
           a->overfull == b->overfull && a->first_run == b->first_run &&
           a->run_count == b->run_count && a->first_mapping == b->first_mapping &&
           a->mapping_count == b->mapping_count && a->first_bidi_run == b->first_bidi_run &&
           a->bidi_run_count == b->bidi_run_count &&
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
    litryn_vector *v[] = {&r->bytes,      &r->mappings,     &r->runs,        &r->glyphs,
                          &r->clusters,   &r->visual,       &r->lines,       &r->bidi,
                          &r->paragraphs, &r->run_index[0], &r->run_index[1]};
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
    for (size_t i = 0; i < LITRYN_LINE_STAGES; ++i)
    {
        litryn_line_records_destroy(r->records[i]);
    }
    for (size_t i = 0; i < r->run_records.length; ++i)
    {
        r->run_drop(((const run_slot *)r->run_records.data)[i].record);
    }
    litryn_vector_destroy(&r->run_records);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_line_compose_result));
}

const litryn_line_records *litryn_line_compose_records(const litryn_line_compose_result *r,
                                                       litryn_line_stage stage)
{
    return r->records[stage];
}

void litryn_line_compose_keep_records(const litryn_line_compose_result *r, litryn_line_stage stage,
                                      litryn_line_records *records)
{
    ((litryn_line_compose_result *)(void *)r)->records[stage] = records;
}

litryn_line_compose_own litryn_line_compose_own_line(const litryn_line_compose_result *r,
                                                     size_t line)
{
    const litryn_line_compose_view v = litryn_line_compose_pieces(r);
    const litryn_line_compose_piece *p =
        litryn_line_compose_seek(&v, LITRYN_LINE_COMPOSE_LINES, line);
    return (litryn_line_compose_own){.chunk = p->chunk,
                                     .line = line - p->delta[LITRYN_LINE_COMPOSE_LINES]};
}

const struct litryn_run_record *litryn_line_compose_run_record(const litryn_line_compose_own *own)
{
    const litryn_vector *slots = &own->chunk->run_records;
    const run_slot *slot = slots->data;
    const size_t at = run_slot_from(slots, own->line);
    return at < slots->length && slot[at].line == own->line ? slot[at].record : NULL;
}

litryn_result litryn_line_compose_keep_run(const litryn_line_compose_own *own,
                                           const struct litryn_run_record *record,
                                           void (*drop)(const struct litryn_run_record *))
{
    litryn_line_compose_result *r = (litryn_line_compose_result *)(void *)own->chunk;
    litryn_vector *slots = &r->run_records;
    if (!slots->element_size)
    {
        TRY_PLAIN(litryn_vector_init(slots, r->allocator, sizeof(run_slot), _Alignof(run_slot)));
    }
    const size_t at = run_slot_from(slots, own->line);
    run_slot *slot = slots->data;
    r->run_drop = drop;
    if (at < slots->length && slot[at].line == own->line)
    {
        drop(slot[at].record);
        slot[at].record = record;
        return LITRYN_OK;
    }
    const run_slot made = {.line = own->line, .record = record};
    TRY_PLAIN(litryn_vector_append(slots, &made, 1));
    slot = slots->data;
    memmove(slot + at + 1, slot + at, (slots->length - 1 - at) * sizeof(*slot));
    slot[at] = made;
    return LITRYN_OK;
}

bool litryn_line_compose_same_allocator(const litryn_line_compose_result *r, litryn_allocator a)
{
    return r && litryn_allocator_same(r->allocator, a);
}

void litryn_line_compose_destroy(litryn_line_compose_result *r)
{
    if (!r)
    {
        return;
    }
    if (r->references > 1)
    {
        --r->references;
        return;
    }
    /* While its pieces of its own records go, the result itself is still held. */
    const litryn_line_compose_piece *pieces = r->pieces.data;
    for (size_t i = 0; i < r->pieces.length; ++i)
    {
        litryn_line_compose_result *chunk = (litryn_line_compose_result *)(void *)pieces[i].chunk;
        --chunk->chunk_references;
        chunk_release(chunk);
    }
    litryn_vector_destroy(&r->pieces);
    litryn_blocks_destroy(&r->shapes);
    patch_drop(&r->patch);
    patch_drop(&r->origin_patch);
    patch_drop(&r->reach);
    --r->references;
    chunk_release(r);
}

litryn_result litryn_line_compose_patch_get(const litryn_line_compose_result *r,
                                            litryn_line_compose_patch *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->patch.is;
    return LITRYN_OK;
}

const litryn_line_compose_patch *litryn_line_compose_patch_from(const litryn_line_compose_result *r,
                                                                litryn_u64 previous)
{
    const held_patch *patch = patch_from(r, previous);
    return patch ? &patch->is : NULL;
}

litryn_result litryn_line_compose_get(const litryn_line_compose_result *r,
                                      litryn_line_compose_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_line_compose_view){.typesetting = r->input,
                                      .paragraph_count = r->paragraphs.length,
                                      .line_count = r->lines.length,
                                      .bidi_run_count = r->bidi.length,
                                      .pieces = r->pieces.data,
                                      .piece_count = r->pieces.length,
                                      .result = r};
    if (r->pieces.length)
    {
        const size_t *end = r->total.kind;
        out->paragraph_count = end[LITRYN_LINE_COMPOSE_PARAGRAPHS];
        out->line_count = end[LITRYN_LINE_COMPOSE_LINES];
        out->bidi_run_count = end[LITRYN_LINE_COMPOSE_BIDI];
        out->display_length = end[LITRYN_LINE_COMPOSE_BYTES];
        out->mapping_count = end[LITRYN_LINE_COMPOSE_MAPPINGS];
        out->run_count = end[LITRYN_LINE_COMPOSE_RUNS];
        out->glyph_count = end[LITRYN_LINE_COMPOSE_GLYPHS];
        out->cluster_count = end[LITRYN_LINE_COMPOSE_CLUSTERS];
        out->visual_cluster_count = end[LITRYN_LINE_COMPOSE_VISUAL];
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
    out->visual_cluster_count = visual_length(r);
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
    litryn_vector crossing; /* The text of those that lie in two of the text's chunks. */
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

/* Whether every run of a patch's display has the level of the one run of the text it stands in. */
static bool one_level(const litryn_typesetting_view *text, size_t original,
                      const litryn_line_discretionary_run *runs, size_t count)
{
    const unsigned char level = litryn_typesetting_run_at(text, original).record->level;
    size_t i = 0;
    while (i < count && runs[i].level == level)
    {
        ++i;
    }
    return i == count;
}

static void prefix_facts(litryn_compose_prefix *p, const builder *b, size_t paragraph,
                         bool prepared)
{
    p->base_level = litryn_typesetting_start_at(&b->text, paragraph).base_level;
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
        /* One level throughout, as its original run has: the paragraph's or an embedded one. */
        f.bidi = one_level(&b->text, r->original_run, &v->runs[r->first_run], r->run_count);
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
        litryn_text_cursor at = {0};
        if (!litryn_text_sequence_is(e->b.input.chunks, litryn_text_view_cursor(&e->b.input, &at),
                                     d->logical_start, p->patch.d.display_utf8 + d->display_start,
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
    for (size_t i = litryn_typesetting_scalar_lower(&e->b.text, p->facts.logical_start);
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
    litryn_vector_destroy(&p->crossing);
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

size_t litryn_compose_evaluator_spaced(const litryn_compose_evaluator *e)
{
    return e->b.engine ? litryn_flow_work(e->b.engine).spaced_clusters : 0;
}

litryn_result litryn_compose_evaluator_create(litryn_allocator allocator,
                                              const litryn_line_compose_request *request,
                                              litryn_compose_evaluator **out)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !request->typesetting ||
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
        .typesetting = e->request.typesetting,
        .handoff = {.typesetting = e->request.typesetting,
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
        .typesetting = e->request.typesetting,
        .handoff = {.typesetting = e->request.typesetting,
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
    p->facts.left_floor = litryn_typesetting_run_at(&e->b.text, left->original_run).logical_start;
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
    /* Each of its patches stands at one level, its original run's. */
    p->facts.certified =
        p->facts.prefix_safe && p->facts.suffix_safe && line->logical_start < left->logical_start;
    litryn_text_cursor own = {0};
    litryn_text_cursor *const text = litryn_text_view_cursor(&e->b.input, &own);
    for (size_t i = left->logical_start; i < p->facts.left_end; ++i)
    {
        p->facts.spacing |= litryn_text_byte_at(&e->b.input, text, i) == ' ';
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
    TRY(litryn_discretionary_transform_build(e->allocator, q,
                                             line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                             &p->transform, &r));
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
    /* Association at one level cannot cross a final L2 level boundary; what L1 does at the patch's
     * end is its reader's to ask (litryn_optimizer_tracking_prepare). Context, bytes, font requests
     * and retry probes are unchanged above a strict floor. */
    p->facts.certified =
        one_level(&e->b.text, left->original_run, &v->runs[left->first_run], left->run_count) &&
        p->facts.prefix_safe && p->facts.suffix_safe && v->patches[1].prefix_splice_safe &&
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
                                     &context));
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
                  .left_floor = r->left_transform_floor,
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

void litryn_compose_prepared_reads(const litryn_compose_prepared_boundary *p, size_t *start,
                                   size_t *end)
{
    *start = p->facts.left_start;
    *end = p->facts.left_end > p->facts.right_end ? p->facts.left_end : p->facts.right_end;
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

/* Whether `line` ends at the break it was prepared for. */
static bool prepared_break(const litryn_compose_prepared_boundary *p,
                           const litryn_line_plan_line *line)
{
    const litryn_line_plan_line *a = &p->facts.candidate;
    return line->paragraph == a->paragraph && line->source == a->source &&
           line->visible_end == a->visible_end && line->consumed_boundary == a->consumed_boundary &&
           line->end == a->end;
}

/* And starts where that line did or later, before what the break sets anew. */
static bool prepared_line(const litryn_compose_prepared_boundary *p,
                          const litryn_line_plan_line *line, litryn_compose_prepared_use use)
{
    return prepared_break(p, line) && line->logical_start >= p->facts.candidate.logical_start &&
           line->logical_start < p->facts.left_start &&
           (!use.incoming_prefix || (p->facts.bounded_floor_valid && use.has_left_splice_floor &&
                                     use.left_splice_floor < p->facts.left_start));
}

static litryn_result prepared_context(litryn_compose_evaluator *e,
                                      const litryn_compose_prepared_boundary *p,
                                      const litryn_line_plan_line *line,
                                      litryn_compose_prepared_use use,
                                      litryn_discretionary_context *context, bool *eligible)
{
    *eligible = false;
    if (!prepared_line(p, line, use))
    {
        return LITRYN_OK;
    }
    litryn_line_discretionary_request q = boundary_request(e, line);
    q.has_left_splice_floor = use.has_left_splice_floor;
    q.left_splice_floor = use.left_splice_floor;
    TRY(litryn_discretionary_inspect(&q, line->source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION,
                                     context));
    if (context->outcome != LITRYN_LINE_DISCRETIONARY_READY ||
        context->policy.left_transform_floor > p->facts.left_start)
    {
        return LITRYN_OK;
    }
    /* Bounded reuse admits the requested EGC/concat floor, or, where the rest of a word ends
     * before the run the prepared line was shaped back to, that run's start. A floor at the splice
     * stays exact. Both physical starts are strictly before LEFT: identical context, retry probes
     * and BOT/EOT flags. */
    if (use.incoming_prefix && context->policy.left_transform_floor != use.left_splice_floor &&
        context->policy.left_transform_floor != p->facts.left_floor)
    {
        return LITRYN_OK;
    }
    *eligible = true;
    return LITRYN_OK;
}

litryn_result litryn_compose_prepared_can_reuse(litryn_compose_evaluator *e,
                                                const litryn_compose_prepared_boundary *p,
                                                const litryn_line_plan_line *line,
                                                litryn_compose_prepared_use use, bool *eligible)
{
    if (p->facts.reconstruction)
    {
        if (!prepared_break(p, line))
        {
            *eligible = false;
            return LITRYN_OK;
        }
        litryn_line_reconstruct_request q = reconstruction_request(e, line, use);
        return litryn_line_reconstruct_can_reuse(p->owner->patch.reconstruction, &q, eligible);
    }
    if (!use.incoming_prefix && use.has_left_splice_floor &&
        use.left_splice_floor == line->logical_start)
    {
        /* A break's own start and floor: its admission was the prepared line's, and the left
         * side's floor, that start or a run's at most as far, is before what the break sets anew.
         */
        *eligible = prepared_line(p, line, use);
        return LITRYN_OK;
    }
    litryn_discretionary_context context;
    return prepared_context(e, p, line, use, &context, eligible);
}

static bool reconstruction_equal(const litryn_line_reconstruct_view *a,
                                 const litryn_line_reconstruct_view *z)
{
    if (a->typesetting != z->typesetting || a->paragraph != z->paragraph ||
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
        if (!prepared_break(p, line))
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
litryn_result litryn_compose_prefix_measure(litryn_compose_evaluator *e,
                                            litryn_compose_prefix *owner)
{
    if (owner->measured || owner->patch.reconstruction)
    {
        return LITRYN_OK; /* A reconstruction's are made with its clusters. */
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

litryn_result litryn_compose_prepared_measure(litryn_compose_evaluator *e,
                                              litryn_compose_prepared_boundary *p)
{
    return p->owner ? litryn_compose_prefix_measure(e, p->owner) : LITRYN_OK;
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
/* The text of one of a reconstruction's clusters: in place, or in memory of the owner's own, which
 * has room for all of them at once and so stays where it is. */
static litryn_result cluster_text(litryn_compose_prefix *owner, const litryn_text_sequence *text,
                                  litryn_text_cursor *at, const litryn_typesetting_cluster *c,
                                  const unsigned char **out)
{
    *out = litryn_text_sequence_text(text, at, c->logical_start, c->logical_length);
    if (*out)
    {
        return LITRYN_OK;
    }
    const litryn_line_reconstruct_patch *patches = owner->patch.r.patches;
    const size_t from = owner->crossing.length;
    TRY(litryn_vector_reserve(&owner->crossing,
                              patches[0].logical_length + patches[1].logical_length));
    TRY(litryn_text_sequence_append(text, at, c->logical_start, c->logical_length,
                                    &owner->crossing));
    *out = (const unsigned char *)owner->crossing.data + from;
    return LITRYN_OK;
}

static litryn_result reconstruction_index(litryn_compose_prepared_boundary *p, size_t slot)
{
    litryn_compose_prefix *owner = p->owner;
    const litryn_line_reconstruct_view *v = &owner->patch.r;
    litryn_typesetting_view text;
    litryn_text_itemization_view input;
    TRY(litryn_typesetting_get(v->typesetting, &text));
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
        const size_t patch_scalar = litryn_typesetting_scalar_lower(&text, patch->logical_start);
        size_t scalar = patch_scalar; /* One forward pass per side. */
        litryn_text_cursor own = {0};
        litryn_text_cursor *const held = litryn_text_view_cursor(&input, &own);
        size_t trailing = 0;
        int64_t trailing_design = 0;
        for (size_t i = 0; i < patch->cluster_count; ++i)
        {
            const litryn_typesetting_cluster *c = &v->clusters[patch->first_cluster + i];
            const unsigned char *shown;
            TRY(cluster_text(owner, input.chunks, held, c, &shown));
            litryn_shaped_cluster value = {
                .display_utf8 = shown,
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
            view.valid &= litryn_typesetting_cluster_whole(&text, scalar, c);
            if (s && s->logical_start == c->logical_start &&
                s->logical_length == c->logical_length && s->value == 0x20 &&
                s->kind == LITRYN_TEXT_ITEM_ORDINARY_SPACE)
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
        if (r->record->level & 1)
        {
            /* Its clusters in physical order, as a discretionary patch's are. */
            litryn_shaped_cluster *all = owner->clusters.data;
            for (size_t lo = owner->clusters.length - view.count, hi = owner->clusters.length;
                 view.count && lo + 1 < hi; ++lo)
            {
                const litryn_shaped_cluster c = all[lo];
                all[lo] = all[--hi];
                all[hi] = c;
            }
        }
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
    TRY(litryn_vector_init(&owner->crossing, owner->allocator, 1, 1));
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
