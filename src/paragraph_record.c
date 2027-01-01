#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"
#include "typesetting_rows.h"
#include <string.h>

/* A paragraph's kept record (PARAGRAPH_OPTIMIZATION "Resumed search"): what its searches read (its
 * text, by its rows of the shaping, and beside it the settings and measures), and the kept searches
 * of its parts, a part ending at each mandatory break where one search does not take the paragraph
 * whole. An edit's text is compared with it from both ends. The parts between are searched, each
 * from the kept searches of the part it was; the others have their lines in the plan the record is
 * kept with. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_candidates candidates;
typedef litryn_optimizer_held_text held_text;
typedef litryn_optimizer_kept_part kept_part;
typedef litryn_optimizer_plan_line plan_line;
typedef litryn_optimizer_recall recall;

/* Scalars a patch's shaping may read past its own text, as the context a shaper is given. */
#define RESUME_CONTEXT_SCALARS ((size_t)8)

/* A held text being read. */
typedef struct reading
{
    const held_text *text;
    const litryn_typesetting_origin *origin;
    litryn_typesetting_view view;
    litryn_typesetting_paragraph paragraph;
} reading;

/* One allocation: the parts, and behind them what the searches read beside the text
 * (litryn_optimizer_recall.context). */
struct litryn_optimizer_record
{
    litryn_allocator allocator;
    size_t references, size;
    held_text text;
    litryn_optimizer_first_lines first_lines;
    size_t context_end[LITRYN_OPTIMIZER_CONTEXT_PARTS];
    size_t part_count;
    kept_part parts[];
};

static unsigned char *context_of(const litryn_optimizer_record *k)
{
    return (unsigned char *)(k->parts + k->part_count);
}

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

static size_t maximum(size_t a, size_t b)
{
    return a > b ? a : b;
}

/* ---- Held text. ---- */

static void text_let_go(held_text *h)
{
    litryn_blocks_destroy(&h->rows);
    *h = (held_text){0};
}

/* Paragraph pi's text as builder b reads it, held until it is let go. */
static litryn_result text_hold(const builder *b, size_t pi, held_text *out)
{
    const litryn_blocks *rows = b->text.rows;
    *out = (held_text){.length = litryn_typesetting_paragraph_at(&b->text, pi).logical_length};
    litryn_result status = litryn_shape_rows_init(&out->rows, rows->allocator);
    status = status == LITRYN_OK
                 ? litryn_shape_rows_share(&out->rows, rows, litryn_shape_rows_paragraph(rows, pi),
                                           litryn_shape_rows_paragraph(rows, pi + 1), 0, NULL, 0)
                 : status;
    status = status == LITRYN_OK ? litryn_blocks_finish(&out->rows) : status;
    if (status != LITRYN_OK)
    {
        litryn_blocks_destroy(&out->rows);
        *out = (held_text){0};
        return status;
    }
    const litryn_typesetting_origin *origin =
        litryn_typesetting_origin_at(b->request->typesetting, pi);
    out->id = origin && b->request->ids ? origin->id : 0;
    return LITRYN_OK;
}

/* A held text from its start, its reads standing in `near`. */
static void text_read(const held_text *h, litryn_typesetting_near *near, reading *r)
{
    *near = (litryn_typesetting_near){0};
    const litryn_typesetting_view view = {
        .rows = &h->rows,
        .near = near,
        .paragraph_count = h->rows.total[LITRYN_SHAPE_PARAGRAPHS],
        .run_count = h->rows.total[LITRYN_SHAPE_RUNS],
        .scalar_count = h->rows.total[LITRYN_TYPESETTING_SCALARS],
        .grapheme_count = h->rows.total[LITRYN_TYPESETTING_GRAPHEMES],
        .glyph_count = h->rows.total[LITRYN_TYPESETTING_GLYPHS],
        .cluster_count = h->rows.total[LITRYN_TYPESETTING_CLUSTERS]};
    *r = (reading){.text = h, .view = view, .paragraph = litryn_typesetting_paragraph_at(&view, 0)};
}

/* ---- What the searches read beside the text. ---- */

static litryn_result numbers(litryn_vector *v, const litryn_u64 *n, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(litryn_paragraph_key_number(v, n[i]));
    }
    return LITRYN_OK;
}

static litryn_result stretch(litryn_vector *v, const unsigned char *data, size_t length)
{
    TRY(litryn_paragraph_key_number(v, length));
    return litryn_vector_append(v, data, length);
}

/* What the paragraph's searches read beside its text. The staged plan supplies how it is set, and
 * its key its policy, to every pass. None of these names a position in the story, so a paragraph
 * moved by an edit before it resumes as one edited in place. Not found, its searches keep nothing
 * and take nothing: one that bars a hyphen from a column's end (across_barred), which follows from
 * where its lines stand. */
static litryn_result context_find(builder *b, recall *r)
{
    const litryn_typesetting_paragraph *p = &b->candidates->text;
    const litryn_paragraph_key *key = litryn_paragraph_key_of(p);
    litryn_optimizer_key_part setup;
    /* A cap with no width sets letters otherwise and no line, so none tells where they end. */
    if (!litryn_optimizer_reuse_context(b, &setup) || !p->logical_length ||
        b->options.retirement_oracle || b->options.complete_traversal || b->across_count ||
        (p->has_cap && !b->cap_lines))
    {
        return LITRYN_OK;
    }
    ++b->report.interactive.resume_inputs;
    r->first_lines = (litryn_optimizer_first_lines){
        .lines = maximum(b->cap_lines, 1),
        .end = maximum(b->cap_lines ? b->cap_end - p->logical_start : 0,
                       b->first_end != SIZE_MAX ? b->first_end - p->logical_start : 0)};
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_vector *v = &r->context;
    litryn_vector_clear(v);
    const unsigned char *policy = litryn_paragraph_key_bytes(key);
    TRY(stretch(v, policy, key->own));
    TRY(stretch(v, setup.data, setup.own));
    /* The policy and its certificates apply to the shaping in every pass, at any measure. */
    const litryn_u64 shared[] = {
        p->base_level,
        r->originals,
        r->bounded,
        q->fitting != NULL,
        q->expansion_policy != NULL,
        q->tracking_policy != NULL,
        b->options.spacing_intrinsic != NULL,
        b->options.discretionary_intrinsic != NULL,
        b->options.expansion_intrinsic != NULL,
        b->options.tracking_intrinsic != NULL,
        b->options.fitting_intrinsic != NULL,
        b->options.reconstructed_spacing_intrinsic != NULL,
        b->intrinsic != NULL,
    };
    TRY(numbers(v, shared, sizeof(shared) / sizeof(*shared)));
    r->context_end[LITRYN_OPTIMIZER_CONTEXT_LINES] = v->length;
    r->keep = true;
    litryn_optimizer_bound bound;
    TRY(litryn_optimizer_first_bound(b, &bound));
    const litryn_u64 body[] = {(litryn_u64)b->body_measure, (litryn_u64)b->paragraph_indent, bound};
    TRY(numbers(v, body, sizeof(body) / sizeof(*body)));
    r->context_end[LITRYN_OPTIMIZER_CONTEXT_BODY] = v->length;
    const litryn_u64 measures[] = {(litryn_u64)b->first_measure, (litryn_u64)b->cap_measure};
    TRY(stretch(v, policy + key->own, key->length - key->own));
    TRY(stretch(v, setup.data + setup.own, setup.length - setup.own));
    TRY(numbers(v, measures, sizeof(measures) / sizeof(*measures)));
    r->context_end[LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES] = v->length;
    return LITRYN_OK;
}

/* Whether a record's searches read what this paragraph's do beside the text, up to a part of it. */
static bool same_context(const litryn_optimizer_record *k, const recall *r,
                         litryn_optimizer_context_part last)
{
    return k && k->context_end[last] == r->context_end[last] &&
           !memcmp(context_of(k), r->context.data, r->context_end[last]);
}

/* ---- Where two texts differ: from their starts, and from their ends. ---- */

/* Start the ordinary comparison after the records the shaping kept from this very input: how many
 * of a kind, or how many WHOLE_ROWS of them.
 * The search never has to discover which rows match, including at a split or join. */
#define WHOLE_ROWS SIZE_MAX

static size_t shared_records(const held_text *was, const reading *current, bool tail, size_t kind)
{
    const litryn_typesetting_origin *origin = current->origin;
    if (!was->id || !origin)
    {
        return 0;
    }
    if (origin->id == was->id)
    {
        return kind == WHOLE_ROWS ? was->rows.count : was->rows.total[kind];
    }
    const litryn_typesetting_extent *kept = tail ? &origin->tail : &origin->head;
    return kept->id != was->id ? 0 : kind == WHOLE_ROWS ? kept->rows : kept->count[kind];
}

/* Whether an edge reads two runs alike but for their places. Their style is the plan key's, their
 * clusters tell where they end, and the hard breaks before them what context they are shaped in;
 * whether they are joined with the run before them is a matter of their start. */
static bool same_run(const litryn_typesetting_run *a, const litryn_typesetting_run *z)
{
    return a->face.value == z->face.value && a->level == z->level && a->direction == z->direction &&
           !memcmp(a->script.tag, z->script.tag, 4) && a->units_per_em == z->units_per_em &&
           a->capabilities == z->capabilities;
}

/* How many rows from the start, or back from the end, hold what a stage made of them in both texts:
 * those the shaping kept, unless the stage has looked at them again since, for settings that are
 * others or a table that came. */
static size_t shared_results(const reading *was, const reading *now, bool tail,
                             litryn_paragraph_slot slot)
{
    const litryn_shape_row *a = litryn_blocks_get(&was->text->rows, 0);
    const litryn_shape_row *z = litryn_blocks_get(&now->text->rows, 0);
    return litryn_paragraph_lacks(&was->view, slot, 0) || !a->results[slot] || !z->results[slot] ||
                   a->results[slot]->key != z->results[slot]->key
               ? 0
               : shared_records(was->text, now, tail, WHOLE_ROWS);
}

/* How many of the bytes that two texts have in common from their start, or to their end, are in the
 * same styles too. */
static size_t same_styles(const reading *was, const reading *now, bool tail, size_t common,
                          litryn_paragraph_interactive_work *work)
{
    return litryn_paragraph_key_common(&was->text->rows, &now->text->rows,
                                       shared_results(was, now, tail, LITRYN_PARAGRAPH_TEXT), tail,
                                       common, &work->resume_item_bytes);
}

static const litryn_paragraph_slot break_slots[] = {LITRYN_PARAGRAPH_BREAKS,
                                                    LITRYN_PARAGRAPH_HYPHENS};

/* A break as an edge reads it: an opportunity, or a hyphenation point, of which it reads where it
 * breaks, not how far its word runs (an edge reads its word's start only within its own line,
 * litryn_optimizer_zone_barred). */
typedef struct break_read
{
    size_t at;
    litryn_u32 how;
} break_read;

/* Reads the next break of a text, or backwards the one before. */
static bool break_next(litryn_row_records *r, bool backwards, break_read *out)
{
    size_t start;
    const void *next =
        backwards ? litryn_row_records_previous(r, &start) : litryn_row_records_next(r, &start);
    if (!next)
    {
        return false;
    }
    if (r->slot == LITRYN_PARAGRAPH_HYPHENS)
    {
        *out = (break_read){.at = start + ((const litryn_hyphenation_record *)next)->boundary};
        return true;
    }
    const litryn_linebreak_record *o = next;
    *out = (break_read){.at = start + o->boundary,
                        .how = o->kind | (litryn_u32)o->safety << 8 |
                               (litryn_u32)o->hard_break << 16 | (litryn_u32)o->terminal << 24};
    return true;
}

/* A text's breaks past its first `rows` rows, or backwards those before its last. */
static litryn_row_records breaks_past(const reading *t, litryn_paragraph_slot slot, size_t rows,
                                      bool backwards)
{
    const litryn_blocks *all = &t->text->rows;
    const bool none = rows == all->count;
    const size_t row = none ? rows - 1 : rows;
    return litryn_row_records_in(all, slot, backwards ? all->count - 1 - row : row,
                                 backwards != none);
}

/* By what a text's numbers are moved: scalars, graphemes, glyphs, clusters; runs, bytes, items. */
static const size_t unmoved[7] = {0};

/* A shaping record of a kind as an edge reads it: its fields, moved by `d`, and in its own text's
 * numbers the bytes it covers. */
typedef struct record
{
    size_t start, end;
    litryn_u32 f[8];
} record;

static record record_at(const reading *t, unsigned kind, size_t i, const size_t d[7])
{
    const litryn_typesetting_view *v = &t->view;
    record r = {0};
    switch (kind)
    {
        case LITRYN_TYPESETTING_SCALARS:
        {
            const litryn_typesetting_scalar u = litryn_typesetting_scalar_at(v, i);
            r.start = u.logical_start;
            r.end = r.start + u.logical_length;
            r.f[0] = u.value;
            r.f[1] = (litryn_u32)(u.logical_start + d[5]);
            r.f[2] = u.logical_length;
            r.f[3] = (litryn_u32)(u.item + d[6]);
            r.f[4] = (litryn_u32)(u.grapheme + d[LITRYN_TYPESETTING_GRAPHEMES]);
            r.f[5] = (litryn_u32)u.kind | (litryn_u32)u.level << 8;
            memcpy(&r.f[6], u.script.tag, 4);
            break;
        }
        case LITRYN_TYPESETTING_GRAPHEMES:
        {
            const litryn_typesetting_grapheme u = litryn_typesetting_grapheme_at(v, i);
            r.start = u.logical_start;
            r.end = r.start + u.logical_length;
            r.f[0] = (litryn_u32)(u.logical_start + d[5]);
            r.f[1] = u.logical_length;
            r.f[2] = (litryn_u32)(u.first_scalar + d[LITRYN_TYPESETTING_SCALARS]);
            r.f[3] = u.scalar_count;
            r.f[4] = u.hard_break;
            r.f[5] = (litryn_u32)u.face.value;
            r.f[6] = (litryn_u32)(u.face.value >> 32);
            break;
        }
        case LITRYN_TYPESETTING_GLYPHS:
        {
            const litryn_typesetting_glyph u = litryn_typesetting_glyph_at(v, i);
            if (u.cluster < v->cluster_count)
            {
                const litryn_typesetting_cluster c = litryn_typesetting_cluster_at(v, u.cluster);
                r.start = c.logical_start;
                r.end = r.start + c.logical_length;
            }
            r.f[0] = u.glyph;
            r.f[1] = (litryn_u32)u.x_advance;
            r.f[2] = (litryn_u32)u.y_advance;
            r.f[3] = (litryn_u32)u.x_offset;
            r.f[4] = (litryn_u32)u.y_offset;
            r.f[5] = u.flags;
            r.f[6] = (litryn_u32)(u.cluster + d[LITRYN_TYPESETTING_CLUSTERS]);
            break;
        }
        default:
        {
            const litryn_typesetting_cluster u = litryn_typesetting_cluster_at(v, i);
            r.start = u.logical_start;
            r.end = r.start + u.logical_length;
            r.f[0] = (litryn_u32)(u.run + d[4]);
            r.f[1] = (litryn_u32)(u.logical_start + d[5]);
            r.f[2] = u.logical_length;
            r.f[3] = u.flags;
            r.f[4] = (litryn_u32)(u.first_glyph + d[LITRYN_TYPESETTING_GLYPHS]);
            r.f[5] = u.glyph_count;
            break;
        }
    }
    return r;
}

static bool same_record(const record *a, const record *z)
{
    return !memcmp(a->f, z->f, sizeof(a->f));
}

static size_t kind_count(const reading *t, unsigned kind)
{
    return t->text->rows.total[kind];
}

/* Once both texts are past the earliest known difference, no record
 * further on can reduce the common prefix. */
static void head_difference(const reading *was_read, const reading *now_read, size_t *at,
                            litryn_paragraph_interactive_work *work)
{
    size_t *compared = &work->resume_compared;
    for (unsigned kind = 0; kind < LITRYN_TYPESETTING_KINDS; ++kind)
    {
        const size_t na = kind_count(was_read, kind);
        const size_t nz = kind_count(now_read, kind);
        const size_t n = minimum(na, nz);
        size_t i = shared_records(was_read->text, now_read, false, kind);
        while (i < n)
        {
            ++*compared;
            ++work->resume_shaping;
            const record u = record_at(was_read, kind, i, unmoved);
            const record w = record_at(now_read, kind, i, unmoved);
            if (!same_record(&u, &w))
            {
                *at = minimum(*at, minimum(u.start, w.start));
            }
            if (u.start >= *at && w.start >= *at)
            {
                break;
            }
            ++i;
        }
        if (i == n && na != nz)
        {
            *at = minimum(*at, record_at(na > nz ? was_read : now_read, kind, n, unmoved).start);
        }
    }
    const size_t was_runs = was_read->view.run_count;
    const size_t now_runs = now_read->view.run_count;
    const size_t runs = minimum(was_runs, now_runs);
    size_t i = shared_records(was_read->text, now_read, false, LITRYN_SHAPE_RUNS);
    for (; i < runs; ++i)
    {
        ++*compared;
        const litryn_typesetting_run_view x = litryn_typesetting_run_at(&was_read->view, i);
        const litryn_typesetting_run_view y = litryn_typesetting_run_at(&now_read->view, i);
        const size_t start = minimum(x.logical_start, y.logical_start);
        if (start >= *at)
        {
            break;
        }
        if (x.logical_start != y.logical_start || x.record->joined != y.record->joined ||
            !same_run(x.record, y.record))
        {
            *at = start;
            break;
        }
    }
    if (i == runs && was_runs != now_runs)
    {
        const litryn_typesetting_view *longer = was_runs > runs ? &was_read->view : &now_read->view;
        *at = minimum(*at, litryn_typesetting_run_at(longer, runs).logical_start);
    }
    for (size_t s = 0; s < sizeof(break_slots) / sizeof(*break_slots); ++s)
    {
        const size_t kept = shared_results(was_read, now_read, false, break_slots[s]);
        litryn_row_records u = breaks_past(was_read, break_slots[s], kept, false);
        litryn_row_records w = breaks_past(now_read, break_slots[s], kept, false);
        for (bool same = true; same;)
        {
            break_read x = {.at = SIZE_MAX};
            break_read y = {.at = SIZE_MAX};
            const bool a = break_next(&u, false, &x);
            const bool z = break_next(&w, false, &y);
            *compared += a && z;
            same = a && z && x.at == y.at && x.how == y.how;
            if (!same)
            {
                *at = minimum(*at, minimum(x.at, y.at));
            }
            same = same && y.at < *at;
        }
    }
}

static void later(size_t *last, size_t now_end, size_t was_end, size_t d)
{
    const size_t was = litryn_optimizer_moved_byte(was_end, d);
    *last = maximum(*last, maximum(now_end, was));
}

/* Compare from the end with all coordinates moved. No earlier pair
 * whose ends are within the changed range can extend it. Once a change
 * leaves fewer than the required context scalars, no tail can be taken. */
static void tail_difference(const reading *was_read, const reading *now_read, const size_t d[7],
                            size_t *last, litryn_paragraph_interactive_work *work)
{
    size_t *compared = &work->resume_compared;
    const size_t bytes = d[5];
    const size_t count = now_read->view.scalar_count;
    if (count <= RESUME_CONTEXT_SCALARS)
    {
        return;
    }
    const size_t final =
        litryn_typesetting_scalar_at(&now_read->view, count - RESUME_CONTEXT_SCALARS - 1)
            .logical_start;
    for (unsigned kind = 0; kind < LITRYN_TYPESETTING_KINDS; ++kind)
    {
        const size_t na = kind_count(was_read, kind);
        const size_t nz = kind_count(now_read, kind);
        const size_t n = minimum(na, nz);
        size_t k = shared_records(was_read->text, now_read, true, kind) + 1;
        while (k <= n)
        {
            ++*compared;
            ++work->resume_shaping;
            const record u = record_at(was_read, kind, na - k, d);
            const record w = record_at(now_read, kind, nz - k, unmoved);
            if (!same_record(&u, &w))
            {
                later(last, w.end, u.end, bytes);
                if (*last > final)
                {
                    return;
                }
            }
            if (litryn_optimizer_moved_byte(u.end, bytes) <= *last && w.end <= *last)
            {
                break;
            }
            ++k;
        }
        if (k > n && na != nz)
        {
            const size_t end = na > nz ? record_at(was_read, kind, na - n - 1, unmoved).end
                                       : record_at(now_read, kind, nz - n - 1, unmoved).end;
            later(last, na > nz ? 0 : end, na > nz ? end : 0, bytes);
        }
    }
    const size_t was_runs = was_read->view.run_count;
    const size_t now_runs = now_read->view.run_count;
    const size_t runs = minimum(was_runs, now_runs);
    size_t k = shared_records(was_read->text, now_read, true, LITRYN_SHAPE_RUNS) + 1;
    for (; k <= runs; ++k)
    {
        ++*compared;
        const litryn_typesetting_run_view x =
            litryn_typesetting_run_at(&was_read->view, was_runs - k);
        const litryn_typesetting_run_view y =
            litryn_typesetting_run_at(&now_read->view, now_runs - k);
        const size_t end = y.logical_start + y.logical_length;
        if (end <= *last)
        {
            break;
        }
        if (!same_run(x.record, y.record))
        {
            later(last, end, x.logical_start + x.logical_length, bytes);
            break;
        }
        if (y.logical_start != x.logical_start + bytes || y.record->joined != x.record->joined)
        {
            later(last, y.logical_start, x.logical_start, bytes);
            break;
        }
    }
    if (k > runs && was_runs != now_runs)
    {
        const litryn_typesetting_view *longer = was_runs > runs ? &was_read->view : &now_read->view;
        const litryn_typesetting_run_view r =
            litryn_typesetting_run_at(longer, longer->run_count - runs - 1);
        const size_t end = r.logical_start + r.logical_length;
        later(last, was_runs > runs ? 0 : end, was_runs > runs ? end : 0, bytes);
    }
    for (size_t s = 0; s < sizeof(break_slots) / sizeof(*break_slots); ++s)
    {
        const size_t kept = shared_results(was_read, now_read, true, break_slots[s]);
        litryn_row_records u = breaks_past(was_read, break_slots[s], kept, true);
        litryn_row_records w = breaks_past(now_read, break_slots[s], kept, true);
        for (bool same = true; same;)
        {
            break_read x = {0};
            break_read y = {0};
            const bool a = break_next(&u, true, &x);
            const bool z = break_next(&w, true, &y);
            *compared += a && z;
            same = a && z && y.at == x.at + bytes && x.how == y.how;
            if (!same && (a || z))
            {
                later(last, y.at, x.at, bytes);
            }
            same = same && y.at > *last;
        }
    }
}

/* The byte `s` scalars on from the first one ending past `at` (backwards: back from it), or the
 * text's end. */
static size_t scalar_byte(const reading *t, size_t at, bool backwards)
{
    const litryn_typesetting_view *v = &t->view;
    size_t i = litryn_typesetting_scalar_lower(v, backwards ? at + 1 : at);
    if (backwards)
    {
        if (i)
        {
            const litryn_typesetting_scalar c = litryn_typesetting_scalar_at(v, i - 1);
            i -= (size_t)c.logical_start + c.logical_length > at;
        }
        const size_t s = i > RESUME_CONTEXT_SCALARS ? i - RESUME_CONTEXT_SCALARS : 0;
        return s < v->scalar_count ? minimum(at, litryn_typesetting_scalar_at(v, s).logical_start)
                                   : at;
    }
    const size_t s = i + RESUME_CONTEXT_SCALARS;
    return s < v->scalar_count ? litryn_typesetting_scalar_at(v, s).logical_start : SIZE_MAX;
}

/* Where the paragraph's text is that of the plans it had: every input before r->change the head's,
 * and every one from r->settled on the tail's, moved. An edge reads as far past its own text as the
 * context a patch's shaping is given, so each stands that much further from what differs. */
static void differences(builder *b, recall *r)
{
    litryn_paragraph_interactive_work *work = &b->report.interactive;
    litryn_typesetting_near was_near;
    litryn_typesetting_near now_near;
    reading was;
    reading now;
    text_read(&r->text, &now_near, &now);
    now.origin =
        r->text.id ? litryn_typesetting_origin_at(b->request->typesetting, b->candidates->paragraph)
                   : NULL;
    const size_t length = r->text.length;
    if (r->head)
    {
        size_t at = length;
        text_read(&r->head->text, &was_near, &was);
        head_difference(&was, &now, &at, work);
        r->change = scalar_byte(&now, same_styles(&was, &now, false, at, work), true);
    }
    if (r->tail)
    {
        text_read(&r->tail->text, &was_near, &was);
        const size_t was_scalars = was.view.scalar_count;
        const size_t now_scalars = now.view.scalar_count;
        size_t d[7] = {now_scalars - was_scalars,
                       now.view.grapheme_count - was.view.grapheme_count,
                       now.view.glyph_count - was.view.glyph_count,
                       now.view.cluster_count - was.view.cluster_count,
                       now.view.run_count - was.view.run_count,
                       length - was.text->length};
        /* Items: the last scalars' items differ by the items the edit added. */
        if (now_scalars && was_scalars)
        {
            d[6] = litryn_typesetting_scalar_at(&now.view, now_scalars - 1).item -
                   litryn_typesetting_scalar_at(&was.view, was_scalars - 1).item;
        }
        size_t last = 0;
        tail_difference(&was, &now, d, &last, work);
        last = length - same_styles(&was, &now, true, length - last, work);
        /* And on from the text either paragraph sets for its first lines. */
        const size_t own = litryn_optimizer_moved_byte(r->tail->first_lines.end, d[5]);
        r->settled = scalar_byte(&now, maximum(last, maximum(r->first_lines.end, own)), false);
        r->moved = d[5];
    }
}

/* ---- The record. ---- */

void litryn_optimizer_record_hold(const litryn_optimizer_record *k)
{
    if (k)
    {
        ++((litryn_optimizer_record *)k)->references;
    }
}

static void parts_let_go(const kept_part *parts, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        litryn_optimizer_resume_let_go(parts[i].searches);
    }
}

void litryn_optimizer_record_let_go(const litryn_optimizer_record *held)
{
    litryn_optimizer_record *k = (litryn_optimizer_record *)held;
    if (k && !--k->references)
    {
        const litryn_allocator a = k->allocator;
        parts_let_go(k->parts, k->part_count);
        text_let_go(&k->text);
        litryn_deallocate(a, k, k->size, _Alignof(litryn_optimizer_record));
    }
}

/* Nothing is taken from a paragraph's plans, and none of its searches is kept. */
static void recall_clear(recall *r)
{
    static const litryn_optimizer_plan_lines none = {.plan = SIZE_MAX};
    parts_let_go(r->parts.data, r->parts.length);
    litryn_vector_clear(&r->parts);
    litryn_optimizer_resume_let_go(r->searches);
    r->searches = NULL;
    text_let_go(&r->text);
    r->keep = r->apart = false;
    r->head = r->tail = NULL;
    r->head_lines = r->tail_lines = none;
    r->change = r->moved = 0;
    r->settled = SIZE_MAX;
}

litryn_result litryn_optimizer_recall_init(recall *r, litryn_allocator allocator)
{
    *r = (recall){0};
    TRY(litryn_vector_init(&r->context, allocator, 1, 1));
    TRY(litryn_vector_init(&r->parts, allocator, sizeof(kept_part), _Alignof(kept_part)));
    recall_clear(r);
    return LITRYN_OK;
}

void litryn_optimizer_recall_destroy(recall *r)
{
    recall_clear(r);
    litryn_vector_destroy(&r->parts);
    litryn_vector_destroy(&r->context);
}

const kept_part *litryn_optimizer_record_part(const litryn_optimizer_record *k, size_t at, bool end)
{
    size_t low = 0;
    size_t high = k ? k->part_count : 0;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const size_t stands = end ? k->parts[middle].end : k->parts[middle].start;
        if (stands == at)
        {
            return &k->parts[middle];
        }
        if (stands < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return NULL;
}

litryn_result litryn_optimizer_record_find(builder *b, bool whole, size_t *first, size_t *end)
{
    recall *r = b->recall;
    const candidates *c = b->candidates;
    const size_t start = c->text.logical_start;
    *first = 0;
    *end = c->all;
    recall_clear(r);
    TRY(litryn_optimizer_reuse_resuming(b) ? context_find(b, r) : LITRYN_OK);
    if (!r->keep)
    {
        return LITRYN_OK;
    }
    litryn_optimizer_reuse_records(b, c->paragraph, &r->head, &r->head_lines.plan, &r->tail,
                                   &r->tail_lines.plan);
    r->head = same_context(r->head, r, LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES) ? r->head : NULL;
    r->tail = same_context(r->tail, r, LITRYN_OPTIMIZER_CONTEXT_BODY) ? r->tail : NULL;
    if (!r->head && !r->tail)
    {
        return LITRYN_OK;
    }
    TRY(text_hold(b, c->paragraph, &r->text));
    differences(b, r);
    r->tail = r->settled != SIZE_MAX ? r->tail : NULL;
    if (r->head)
    {
        r->head_lines.start = start;
        r->head_lines.own = r->first_lines.lines;
        r->head_lines.same_own = true;
    }
    if (r->tail)
    {
        r->tail_lines.start = start + r->moved;
        r->tail_lines.own = r->tail->first_lines.lines;
        r->tail_lines.same_own = same_context(r->tail, r, LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES);
    }
    if (r->head && !whole)
    {
        *first = litryn_optimizer_candidates_in(b, start + r->change);
    }
    /* A text with first lines of its own was searched whole: what follows a mandatory break in it
     * is not what a search of that part alone selects. */
    if (r->tail && !whole && !r->tail->first_lines.end)
    {
        /* Where equal parts make the two ends overlap, each part is taken once. */
        const size_t settled = start + r->settled;
        litryn_optimizer_candidates_part(b, litryn_optimizer_candidates_in(b, settled), false);
        *end = maximum(*first, c->first + (c->start == settled ? 0 : c->count));
    }
    return LITRYN_OK;
}

/* How many of a plan's lines end at byte `at` of its paragraph or before it. */
static size_t lines_to(const plan_line *lines, size_t count, size_t at)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (lines[middle].value.selected.consumed_boundary <= at)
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

litryn_result litryn_optimizer_record_take(builder *b, bool tail, size_t at)
{
    recall *r = b->recall;
    const candidates *c = b->candidates;
    if (at == (tail ? c->all : 0))
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_record *k = tail ? r->tail : r->head;
    const litryn_optimizer_plan_lines *of = tail ? &r->tail_lines : &r->head_lines;
    const size_t moved = tail ? r->moved : 0;
    litryn_optimizer_candidates_part(b, at, false);
    const size_t cut = c->start - c->text.logical_start - moved;
    size_t count;
    const plan_line *lines = litryn_optimizer_reuse_plan_lines(b, of->plan, &count);
    const size_t before = lines_to(lines, count, cut);
    if (!before || lines[before - 1].value.selected.consumed_boundary != cut)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t line = tail ? litryn_optimizer_found_lines(b) - before : 0;
    TRY(litryn_optimizer_found_run(b, of, tail ? before : 0, tail ? count - before : before));
    for (size_t i = 0; i < k->part_count; ++i)
    {
        const kept_part *p = &k->parts[i];
        if (tail ? p->start < cut : p->end > cut)
        {
            continue;
        }
        const kept_part now = {.start = p->start + moved,
                               .end = p->end + moved,
                               .line = p->line + line,
                               .searches = p->searches};
        TRY(litryn_vector_append(&r->parts, &now, 1));
        litryn_optimizer_resume_hold(p->searches);
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_record_add(builder *b, size_t line)
{
    recall *r = b->recall;
    if (!r->searches)
    {
        return LITRYN_OK;
    }
    const size_t start = b->candidates->text.logical_start;
    const litryn_optimizer_candidate *last =
        litryn_optimizer_candidate_at(b, litryn_optimizer_candidates_last(b));
    const kept_part now = {.start = b->candidates->start - start,
                           .end = last->line.consumed_boundary - start,
                           .line = line,
                           .searches = r->searches};
    TRY(litryn_vector_append(&r->parts, &now, 1));
    r->searches = NULL;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_record_keep(builder *b, bool several)
{
    recall *r = b->recall;
    const size_t parts = r->parts.length;
    litryn_optimizer_record_let_go(b->record);
    b->record = NULL;
    if (!r->keep ||
        (!parts && !(several && litryn_optimizer_found_lines(b) > LITRYN_OPTIMIZER_KEPT_LINES)))
    {
        return LITRYN_OK;
    }
    TRY(r->text.length ? LITRYN_OK : text_hold(b, b->candidates->paragraph, &r->text));
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    const size_t size =
        sizeof(litryn_optimizer_record) + parts * sizeof(kept_part) + r->context.length;
    litryn_optimizer_record *k;
    TRY(litryn_allocate(a, size, _Alignof(litryn_optimizer_record), (void **)&k));
    *k = (litryn_optimizer_record){.allocator = a,
                                   .references = 1,
                                   .size = size,
                                   .text = r->text,
                                   .first_lines = r->first_lines,
                                   .part_count = parts};
    memcpy(k->context_end, r->context_end, sizeof(k->context_end));
    if (parts)
    {
        memcpy(k->parts, r->parts.data, parts * sizeof(kept_part));
    }
    memcpy(context_of(k), r->context.data, r->context.length);
    /* The record has them now. */
    r->text = (held_text){0};
    litryn_vector_clear(&r->parts);
    b->record = k;
    return LITRYN_OK;
}
