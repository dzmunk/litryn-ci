#include "hash_slot.h"
#include "paragraph_key.h"
#include "paragraph_reuse_internal.h"
#include "paragraph_score.h"
#include <string.h>

/* One previous successful search and one staged replacement, never an archive.
 * Keys are exact native values, not C struct bytes (padding is not identity).
 * This private store is opt-in: the caller additionally certifies immutable
 * callback semantics with an explicit environment identity. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Whether the numbers of two plans whose texts say the same have the same digits. */
static bool same_digits(const reuse_plan *x, const reuse_plan *y)
{
    return litryn_paragraph_key_same_digits(x->text, y->text);
}

/* Whether two plans' texts say the same but for their numbers' digits. */
static bool same_text(const reuse_plan *x, const reuse_plan *y)
{
    return litryn_paragraph_key_equal(x->text, y->text);
}

/* The plan's key bytes: the body's. */
static const unsigned char *plan_key(const reuse_plan *e)
{
    return e->body->keys;
}

const litryn_optimizer_cursor *litryn_optimizer_plan_step(const reuse_plan *e)
{
    return plan_step(e);
}

const litryn_optimizer_cut *litryn_optimizer_plan_cut(const reuse_plan *e)
{
    return &e->cut;
}

const litryn_optimizer_plan_line *
litryn_optimizer_plan_record(const struct litryn_optimizer_plan *e, size_t i)
{
    return plan_line(e, i);
}

const litryn_optimizer_row *litryn_optimizer_plan_row(const reuse_plan *e)
{
    return e ? e->row : NULL;
}

size_t litryn_optimizer_plan_exit(const reuse_plan *e, size_t on)
{
    const litryn_optimizer_row *row = e->row;
    if (row && on - row->went < row->exit_count)
    {
        return row->exits[on - row->went];
    }
    const size_t left = e->step.region - on;
    return left && left <= e->exit_count ? e->exits[e->exit_count - left] : 0;
}

litryn_paragraph_flow_line litryn_optimizer_plan_position(const reuse_plan *e, size_t i,
                                                          const litryn_optimizer_cursor *start)
{
    litryn_paragraph_flow_line l =
        litryn_optimizer_line_position(plan_line(e, i)->value.flow, start);
    l.block_start += e->row ? e->row->down : 0;
    return l;
}

/* The origin of the plan's line i (zero for none). */
litryn_line_origin litryn_optimizer_plan_origin(const reuse_plan *e, size_t i)
{
    const reuse_origins *o = e->origins;
    size_t low = 0;
    size_t high = o ? o->count : 0;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const reuse_segment *g = &o->segments[mid];
        if (i < g->line)
        {
            high = mid;
        }
        else if (i - g->line >= g->count)
        {
            low = mid + 1;
        }
        else
        {
            return litryn_line_origin_on(g->origin, i - g->line);
        }
    }
    return (litryn_line_origin){0};
}

/* The generation's plan of paragraph i, if it has one. */
static reuse_plan *last_at(const litryn_plan_generation *r, size_t i)
{
    litryn_driver_reader reader = {0};
    return (reuse_plan *)(void *)litryn_driver_record_at(r->plans, &reader, i);
}

static reuse_plan *read_plan(litryn_optimizer_builder *b, const litryn_plan_generation *r, size_t i)
{
    if (!r || i >= last_count(r))
    {
        return NULL;
    }
    const size_t w = r == last_generation(b->request) ? 0 : 1;
    return (reuse_plan *)(void *)litryn_driver_record_at(r->plans, &b->reuse_reader[w], i);
}

/* Where paragraph i of the store's generation starts. */
static litryn_optimizer_cursor read_start(litryn_optimizer_builder *b,
                                          const litryn_plan_generation *r, size_t i)
{
    return *litryn_paragraph_start_read(&b->reuse_starts[r == last_generation(b->request) ? 0 : 1],
                                        r->begins, r->plans, i);
}

static void generation_drop(litryn_plan_generation *r);

/* One staged with nothing in it, its one reference the caller's. */
static litryn_result generation_create(litryn_allocator a, litryn_plan_generation **out)
{
    litryn_plan_generation *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_plan_generation), (void **)&r));
    *r = (litryn_plan_generation){.allocator = a, .references = 1};
    litryn_result s = litryn_vector_init(&r->keys, a, 1, 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->entries, a, sizeof(reuse_plan *), _Alignof(reuse_plan *));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->starts, a, sizeof(litryn_optimizer_cursor),
                               _Alignof(litryn_optimizer_cursor));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_plan_ranges_init(&r->ranges, a);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_optimizer_region_store_init(&r->regions, a);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->floors, a, sizeof(litryn_paragraph_start_region),
                               _Alignof(litryn_paragraph_start_region));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->objects, a, sizeof(litryn_paragraph_object),
                               _Alignof(litryn_paragraph_object));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->blocks, a, sizeof(litryn_paragraph_wrap),
                               _Alignof(litryn_paragraph_wrap));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->owners, a, sizeof(litryn_block_owner),
                               _Alignof(litryn_block_owner));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->request, a, 1, 1);
    }
    if (s != LITRYN_OK)
    {
        generation_drop(r);
        return s;
    }
    *out = r;
    return LITRYN_OK;
}

static void body_release(reuse_body *x)
{
    if (x && !--x->references)
    {
        if (x->lines)
        {
            litryn_deallocate(x->allocator, x->lines,
                              x->line_count * sizeof(litryn_optimizer_plan_line),
                              _Alignof(litryn_optimizer_plan_line));
        }
        litryn_optimizer_record_let_go(x->record);
        litryn_deallocate(x->allocator, x, sizeof(*x) + x->length, _Alignof(reuse_body));
    }
}

static void origins_release(reuse_origins *o)
{
    if (o && !--o->references)
    {
        litryn_deallocate(o->allocator, o, sizeof(*o) + o->count * sizeof(reuse_segment),
                          _Alignof(reuse_origins));
    }
}

static void plan_release(reuse_plan *e)
{
    if (e && !--e->references)
    {
        if (e->row)
        {
            litryn_deallocate(e->allocator, e->row->exits, e->row->exit_count * sizeof(size_t),
                              _Alignof(size_t));
            litryn_deallocate(e->allocator, e->row, sizeof(*e->row),
                              _Alignof(litryn_optimizer_row));
        }
        litryn_deallocate(e->allocator, e->exits, e->exit_count * sizeof(*e->exits),
                          _Alignof(size_t));
        origins_release(e->origins);
        body_release(e->body);
        litryn_paragraph_result_drop(e->text);
        litryn_deallocate(e->allocator, e, sizeof(*e) + e->inputs_length, _Alignof(reuse_plan));
    }
}

static void plan_hold(void *user, const void *record)
{
    (void)user;
    ++((reuse_plan *)(void *)record)->references;
}

static void plan_drop(void *user, const void *record)
{
    (void)user;
    plan_release((reuse_plan *)(void *)record);
}

/* A plan is found by its key. */
static bool plan_hash(void *user, const void *record, size_t i, litryn_u64 *hash)
{
    (void)user;
    *hash = ((const reuse_plan *)record)->body->hash;
    return !i;
}

static const litryn_driver_records plan_records = {.hold = plan_hold,
                                                   .drop = plan_drop,
                                                   .key = plan_hash};

/* The fresh plans from paragraph `from` on, from which none is held, go. */
static void plans_release(litryn_plan_generation *r, size_t from)
{
    r->skipped = from < r->skipped ? from : r->skipped;
    const size_t fresh =
        from > r->skipped + r->ranges.held ? from - r->skipped - r->ranges.held : 0;
    reuse_plan **es = r->entries.data;
    while (r->entries.length > fresh)
    {
        plan_release(es[--r->entries.length]);
    }
    r->starts.length = r->entries.length;
}

void litryn_optimizer_reuse_clear(litryn_optimizer_builder *b)
{
    litryn_plan_generation *r = b->reuse_staging;
    litryn_plan_claims_rewind(&b->origin_claims, 0);
    litryn_plan_ranges_rewind(&r->ranges, 0);
    plans_release(r, 0);
}

/* The sequence has the plans. */
static void entries_release(litryn_plan_generation *r)
{
    reuse_plan **es = r->entries.data;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        plan_release(es[i]);
    }
    r->entries.length = r->starts.length = 0;
    r->skipped = 0;
    litryn_plan_ranges_destroy(&r->ranges);
}

const void *litryn_paragraph_reuse_plan(const litryn_paragraph_reuse *r, size_t i,
                                        size_t *references)
{
    const reuse_plan *e = r ? last_at(r->last.plans, i) : NULL;
    *references = e ? e->references : 0;
    return e;
}

const void *litryn_paragraph_reuse_body(const litryn_paragraph_reuse *r, size_t i,
                                        size_t *references)
{
    const reuse_plan *e = r ? last_at(r->last.plans, i) : NULL;
    *references = e ? e->body->references : 0;
    return e ? e->body : NULL;
}

static void generation_drop(litryn_plan_generation *r)
{
    if (!r || --r->references)
    {
        return;
    }
    litryn_tracking_destroy(r->tracking);
    litryn_font_expansion_destroy(r->expansion);
    litryn_justification_destroy(r->spacing);
    litryn_line_compose_destroy(r->composition);
    litryn_optimizer_region_store_destroy(&r->regions);
    litryn_vector_destroy(&r->floors);
    litryn_vector_destroy(&r->objects);
    litryn_vector_destroy(&r->blocks);
    litryn_vector_destroy(&r->owners);
    litryn_vector_destroy(&r->request);
    litryn_note_measurements_drop(r->notes);
    entries_release(r);
    litryn_vector_destroy(&r->keys);
    litryn_vector_destroy(&r->entries);
    litryn_vector_destroy(&r->starts);
    litryn_driver_sequence_drop(r->plans);
    litryn_driver_sequence_drop(r->begins);
    litryn_optimizer_bands_drop(r->bands);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_plan_generation));
}

void litryn_paragraph_reuse_record_hold(litryn_paragraph_reuse_record *x)
{
    if (x)
    {
        ++x->references;
    }
}

void litryn_paragraph_reuse_record_drop(litryn_paragraph_reuse_record *x)
{
    if (x && !--x->references)
    {
        x->destroy(x);
    }
}

static reuse_state state_hold(const reuse_state *x)
{
    if (x->plans)
    {
        ++x->plans->references;
    }
    litryn_paragraph_reuse_record_hold(x->shaping);
    litryn_paragraph_reuse_record_hold(x->lines);
    return *x;
}

static void state_drop(reuse_state *x)
{
    litryn_paragraph_reuse_record_drop(x->lines);
    litryn_paragraph_reuse_record_drop(x->shaping);
    generation_drop(x->plans);
    *x = (reuse_state){0};
}

litryn_result litryn_paragraph_reuse_create(litryn_allocator a, litryn_paragraph_reuse **out)
{
    if (!out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_reuse *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_paragraph_reuse), (void **)&r));
    *r = (litryn_paragraph_reuse){.allocator = a, .references = 1};
    litryn_result s =
        litryn_allocate(a, sizeof(reuse_numbers), _Alignof(reuse_numbers), (void **)&r->numbers);
    if (s == LITRYN_OK)
    {
        *r->numbers = (reuse_numbers){.allocator = a, .references = 1};
        s = generation_create(a, &r->last.plans);
    }
    if (s != LITRYN_OK)
    {
        litryn_paragraph_reuse_destroy(r);
        return s;
    }
    *out = r;
    return LITRYN_OK;
}

litryn_result litryn_paragraph_reuse_branch(const litryn_paragraph_reuse *from,
                                            litryn_paragraph_reuse **out)
{
    litryn_paragraph_reuse *r = NULL;
    TRY(litryn_allocate(from->allocator, sizeof(*r), _Alignof(litryn_paragraph_reuse),
                        (void **)&r));
    *r = (litryn_paragraph_reuse){.allocator = from->allocator,
                                  .references = 1,
                                  .numbers = from->numbers,
                                  .last = state_hold(&from->last)};
    ++r->numbers->references;
    *out = r;
    return LITRYN_OK;
}

litryn_paragraph_reuse *litryn_paragraph_reuse_hold(litryn_paragraph_reuse *r)
{
    if (r)
    {
        ++r->references;
    }
    return r;
}

void litryn_paragraph_reuse_partner(litryn_paragraph_reuse *r, const litryn_paragraph_reuse *lender)
{
    if (!r)
    {
        return;
    }
    litryn_plan_generation *lent = lender && lender->numbers == r->numbers &&
                                           lender->last.plans != r->last.plans &&
                                           last_count(lender->last.plans)
                                       ? lender->last.plans
                                       : NULL;
    if (lent)
    {
        ++lent->references;
    }
    generation_drop(r->partner);
    r->partner = lent;
}

void litryn_paragraph_reuse_destroy(litryn_paragraph_reuse *r)
{
    if (!r || --r->references)
    {
        return;
    }
    state_drop(&r->last);
    generation_drop(r->partner);
    reuse_numbers *numbers = r->numbers;
    if (numbers && !--numbers->references)
    {
        litryn_deallocate(numbers->allocator, numbers, sizeof(*numbers), _Alignof(reuse_numbers));
    }
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_paragraph_reuse));
}

litryn_u64 litryn_paragraph_reuse_next_generation(litryn_paragraph_reuse *r, litryn_u64 least)
{
    reuse_numbers *n = r->numbers;
    const litryn_u64 next = n->generations == UINT64_MAX ? UINT64_MAX : n->generations + 1;
    n->generations = next > least ? next : least;
    return n->generations;
}

litryn_u64 litryn_paragraph_reuse_generation(const litryn_paragraph_reuse *r)
{
    const litryn_plan_generation *last = r ? r->last.plans : NULL;
    return last && last_count(last) && last->generation != UINT64_MAX ? last->generation + 1 : 0;
}

bool litryn_paragraph_reuse_renewed(const litryn_paragraph_reuse *r)
{
    const litryn_plan_generation *last = r->last.plans;
    return !last_count(last) || last->kept < last->paragraphs - last->kept;
}

litryn_allocator litryn_paragraph_reuse_allocator(const litryn_paragraph_reuse *r)
{
    return r->allocator;
}

const litryn_paragraph_reuse_record *litryn_paragraph_reuse_shaping(const litryn_paragraph_reuse *r)
{
    return r ? r->last.shaping : NULL;
}

const litryn_paragraph_reuse_record *litryn_paragraph_reuse_lines(const litryn_paragraph_reuse *r)
{
    return r ? r->last.lines : NULL;
}

void litryn_paragraph_reuse_keep_shaping(litryn_paragraph_reuse *r,
                                         litryn_paragraph_reuse_record *x)
{
    litryn_paragraph_reuse_record_drop(r->last.shaping);
    r->last.shaping = x;
}

void litryn_paragraph_reuse_keep_lines(litryn_paragraph_reuse *r, litryn_paragraph_reuse_record *x)
{
    litryn_paragraph_reuse_record_drop(r->last.lines);
    r->last.lines = x;
}

/* The next number of the store's for a paragraph's plan or a composition; zero past the last. */
static litryn_u64 next_identity(const litryn_optimizer_builder *b)
{
    reuse_numbers *n = b->request->reuse->numbers;
    return n->identities < UINT64_MAX ? ++n->identities : 0;
}

bool litryn_optimizer_reuse_resuming(const litryn_optimizer_builder *b)
{
    return b->reuse_staging != NULL;
}

bool litryn_optimizer_reuse_context(const litryn_optimizer_builder *b,
                                    litryn_optimizer_key_part *out)
{
    const litryn_plan_generation *r = b->reuse_staging;
    const reuse_plan *e = r && staged_count(r) ? fresh_plan(r, staged_count(r) - 1, NULL) : NULL;
    if (!e)
    {
        return false;
    }
    *out = (litryn_optimizer_key_part){plan_key(e), e->body->own_at, e->body->search_at};
    return true;
}

#define N(value) TRY(litryn_paragraph_key_number(v, (litryn_u64)(value)))

/* Both composers choose a paragraph's breaks at one measure while it is set free
 * (builder.free_measure). The key includes the selected composer. Placement alone can change with
 * the cursor. */
static bool litryn_optimizer_position_free(const litryn_optimizer_builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    /* A quarter-turned cell's lines have its measure (litryn_paragraph_flow.cell_measures) and are
     * searched exactly, placed as they go. A split paragraph's lines are measured in its lanes, one
     * measure wherever it stands (split_measures, in its identity), and placed in them afresh
     * (litryn_optimizer_place_lanes). */
    /* With footnotes the breaks are still the measure's; where the lines and their notes go is
     * the placement's (placing_inputs), which a plan placed elsewhere applies afresh. */
    return f && b->free_measure && b->fast && !litryn_paragraph_flow_cell_measure(f, pi);
}

/* The notes marked in paragraph pi: how many, from the `*first`th of all. */
static size_t marked_notes(litryn_optimizer_builder *b, size_t pi, size_t *first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    *first = 0;
    if (!f || !f->note_count)
    {
        return 0;
    }
    const litryn_typesetting_paragraph text = litryn_typesetting_paragraph_at(&b->text, pi);
    *first = litryn_optimizer_note_lower_bound(b, text.logical_start);
    return litryn_optimizer_note_lower_bound(b, text.logical_start + text.logical_length) - *first;
}

/* Footnotes: the paragraph's own notes' marks (from its start) and heights, or that it is a
 * body, and what tells below which of its lines a column may end (litryn_optimizer_note_place).
 * Written the same for a text without a note, which another paragraph may bring it. */
static litryn_result own_notes(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const litryn_paragraph_flow *f = b->request->flow;
    size_t first;
    const size_t notes = marked_notes(b, pi, &first);
    /* A body, not which: notes before it may come and go. */
    N(f->note_count && pi >= b->notes_from);
    N(notes); /* Only this paragraph's. */
    for (size_t k = first; k < first + notes; ++k)
    {
        const size_t *firsts = b->notes->first.data;
        if (b->notes->first.length <= k + 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Marks are the text's. */
        }
        N(litryn_text_notes_mark(f->notes, k).byte -
          litryn_typesetting_paragraph_at(&b->text, pi).logical_start);
        N(firsts[k + 1] - firsts[k]);
        for (size_t line = firsts[k]; line < firsts[k + 1]; ++line)
        {
            N(litryn_note_height(b->notes, line));
            N(litryn_note_joined(b->notes, line));
        }
    }
    N(notes ? f->note_gap : 0);
    const litryn_paragraph_keep keep = litryn_paragraph_flow_keep(f, pi);
    N(keep.together);
    N(keep.minimum_before);
    N(keep.minimum_after);
    N(litryn_optimizer_kept_on(b, pi));
    N(pi && litryn_optimizer_kept_on(b, pi - 1) ? litryn_paragraph_flow_keep(f, pi - 1).with_next
                                                : 0);
    return LITRYN_OK;
}

/* The area and carry a paragraph starts with, the heights of the carried lines and how the line
 * before them goes with them, then its own; a body's measure. */
static litryn_result note_placement(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor *at = &b->cursor;
    N(at->area);
    N(at->due - at->pending);
    N(at->held);
    N(at->foot);
    N(at->pending < at->due ? f->note_gap : 0);
    N(at->held && at->pending ? litryn_note_joined(b->notes, at->pending - 1) : 0);
    for (size_t line = at->pending; line < at->due; ++line)
    {
        N(litryn_note_height(b->notes, line));
        N(litryn_note_joined(b->notes, line));
    }
    TRY(own_notes(b, pi));
    N(f->note_count && pi >= b->notes_from ? f->note_measure : 0);
    return LITRYN_OK;
}

/* A number's cluster as the fitting policy reads a line's edge cluster, its advance `natural`, on
 * the affinity's side of its place. */
static litryn_tracking_intrinsic_cluster number_edge(litryn_optimizer_builder *b,
                                                     const litryn_text_itemization_view *items,
                                                     const litryn_typesetting_run_view *r, size_t c,
                                                     litryn_layout_unit natural,
                                                     litryn_line_compose_affinity affinity)
{
    const litryn_typesetting_cluster k = litryn_typesetting_cluster_at(&b->text, c);
    int64_t design = 0;
    for (size_t g = k.first_glyph; g < k.first_glyph + k.glyph_count; ++g)
    {
        design += litryn_typesetting_glyph_at(&b->text, g).x_advance;
    }
    const bool glyphs = b->options.fitting_glyphs && k.glyph_count;
    return (litryn_tracking_intrinsic_cluster){
        .display_utf8 =
            litryn_text_bytes_at(items, &b->reuse_text, k.logical_start, k.logical_length),
        .display_length = k.logical_length,
        .logical_start = k.logical_start,
        .logical_length = k.logical_length,
        .affinity = affinity,
        .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL,
        .key = r->record->key,
        .face = r->record->face,
        .script = r->record->script,
        .shaping_direction = r->record->direction,
        .final_direction = r->record->direction,
        .final_level = r->record->level,
        .units_per_em = r->record->units_per_em,
        .design_advance = design,
        .natural_advance = natural,
        .left_glyph =
            glyphs ? litryn_typesetting_glyph_at(&b->text, k.first_glyph).glyph : UINT32_MAX,
        .right_glyph =
            glyphs ? litryn_typesetting_glyph_at(&b->text, k.first_glyph + k.glyph_count - 1).glyph
                   : UINT32_MAX};
}

/* What the first cluster of each of a row's numbers hangs by at a line's left edge and its last at
 * the right, which the key holds in place of their digits and glyphs (TEXT_COMPOSITION "Generated
 * numbers"): a number's digits read left to right in a line of either direction, so it meets a
 * line's left edge with its first and its right with its last. The fitting policy reads an edge
 * cluster's digit and glyph only for the share of the cluster's advance it hangs by; everything
 * else it reads the key holds. Asked at an advance of 2^40, its answer names each share exactly,
 * and asked of two clusters (other affinities) it caps neither by the other: the cap of a line's
 * only cluster is a function of both. Where this build cannot ask about one cluster
 * (litryn_paragraph_interactive_options.fitting_intrinsic), the digits. */
static litryn_result text_edges(litryn_optimizer_builder *b, size_t pi, size_t first_run,
                                const litryn_key_text *text)
{
    litryn_vector *v = &b->reuse_staging->keys;
    if (!b->options.fitting_intrinsic)
    {
        return litryn_vector_append(v, litryn_key_text_digits(text), text->digits);
    }
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    const litryn_layout_unit natural = (litryn_layout_unit)1 << 40;
    const litryn_paragraph_number *ns = litryn_key_text_numbers(text);
    for (size_t i = 0; i < text->number_count; ++i)
    {
        const litryn_typesetting_run_view r_at =
            litryn_typesetting_run_at(&b->text, first_run + ns[i].run);
        const litryn_typesetting_run_view *r = &r_at;
        const litryn_fitting_intrinsic_request q = {
            .paragraph = pi,
            .typesetting = b->request->typesetting,
            .left =
                number_edge(b, &items, r, r->first_cluster, natural, LITRYN_LINE_COMPOSE_BEFORE),
            .right = number_edge(b, &items, r, r->first_cluster + r->cluster_count - 1, natural,
                                 LITRYN_LINE_COMPOSE_AFTER)};
        litryn_fitting_intrinsic_certificate cert = {0};
        TRY(b->options.fitting_intrinsic(b->options.fitting_intrinsic_user, &q, &cert));
        N(cert.certified);
        N(cert.allowance.left);
        N(cert.allowance.right);
    }
    return LITRYN_OK;
}

/* Those of all the paragraph's numbers. */
static litryn_result number_edges(litryn_optimizer_builder *b, size_t pi,
                                  const litryn_paragraph_result *key)
{
    if (!b->request->fitting || !litryn_paragraph_key_in(key)->number_count)
    {
        return LITRYN_OK;
    }
    size_t run = litryn_typesetting_paragraph_at(&b->text, pi).first_run;
    for (size_t i = 0; i < key->held; ++i)
    {
        const litryn_key_text *text = litryn_paragraph_key_text(key, i);
        TRY(text->number_count ? text_edges(b, pi, run, text) : LITRYN_OK);
        run += text->runs;
    }
    return LITRYN_OK;
}

/* The paragraph's search settings: its own where it has any (own_scoring), which the build makes
 * its request while it searches it. */
static litryn_result key_settings(litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    N(q->start_aligned);
    N(q->justify_last);
    N(q->scoring.line_penalty);
    N(q->scoring.authored_discretionary_penalty);
    N(q->scoring.automatic_hyphenation_penalty);
    N(q->scoring.adjacent_fitness_demerits);
    N(q->scoring.double_discretionary_demerits);
    N(q->scoring.final_discretionary_demerits);
    N(q->scoring.font_expansion_badness_demerits);
    N(q->scoring.tracking_badness_demerits);
    N(q->scoring.hyphenate_limit);
    N(q->scoring.hyphenate_zone);
    N(q->scoring.balance);
    return LITRYN_OK;
}

/* What the build's request says to every paragraph alike: the identity, the measure where no region
 * gives one, the measures' presence, of a flow whether it opens a page, and whether the paragraphs
 * are searched with the index, without which none is position-free. Nothing that one paragraph
 * alone gives the text is in it. */
static litryn_result request_say(const litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    N(q->reuse_identity_length);
    TRY(litryn_vector_append(v, q->reuse_identity, q->reuse_identity_length));
    N(q->flow && q->flow->region_count ? 0 : q->max_inline_advance);
    N(q->line_measure_count != 0);
    N(q->flow != NULL);
    N(q->flow && q->flow->opens_page);
    N(b->fast != NULL);
    return LITRYN_OK;
}

/* Whether the generation's plans may stand for this build's: their request said what it does. */
static bool lends(const litryn_optimizer_builder *b, const litryn_plan_generation *r)
{
    const litryn_vector *said = &b->reuse_staging->request;
    return r && r->request.length == said->length &&
           !memcmp(r->request.data, said->data, said->length);
}

/* The measures the paragraph's lines start from, when the request gives them by line. */
static litryn_result key_measures(litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const size_t remaining = b->paragraph_first_line < q->line_measure_count
                                 ? q->line_measure_count - b->paragraph_first_line
                                 : 0;
    N(remaining);
    for (size_t i = 0; i < remaining; ++i)
    {
        N(q->line_measures[b->paragraph_first_line + i]);
    }
    return LITRYN_OK;
}

/* What the flow says of the paragraph's own: its identity words up to the last it has a use for,
 * whatever others have, and where its text's sizes give its lines their leading, that leading. */
static litryn_result key_identity(litryn_optimizer_builder *b, size_t pi, litryn_vector *v)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_u64 *words = litryn_paragraph_flow_identity(f, pi);
    size_t count = words ? f->identity_words : 0;
    while (count && !words[count - 1])
    {
        --count;
    }
    N(count);
    for (size_t i = 0; i < count; ++i)
    {
        N(words[i]);
    }
    const litryn_quantity_length *leading = litryn_paragraph_flow_leading(f, pi);
    N(leading != NULL);
    if (leading)
    {
        N(leading->em.numerator);
        N(leading->em.denominator);
        N(leading->absolute.numerator);
        N(leading->absolute.denominator);
    }
    return LITRYN_OK;
}

/* What only the paragraph's first lines read of the flow: the first one's indent and, where it is
 * given, its end, and the drop cap they stand beside. */
static litryn_result key_first_lines(litryn_optimizer_builder *b, size_t pi, litryn_vector *v)
{
    const litryn_paragraph_flow *f = b->request->flow;
    N(litryn_paragraph_flow_line_indent(f, pi, 0));
    N(litryn_paragraph_flow_first_line_end(f, pi) + 1); /* Zero: not given. */
    const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(f, pi);
    N(cap.lines);
    if (cap.lines)
    {
        N(cap.width);
        N(cap.pitch);
        N(cap.end);
    }
    return LITRYN_OK;
}

/* A paragraph's own part of its key: the measure a position-free one is
 * set free at and the hyphens it bars (its breaks depend on them, never on the cursor or the
 * regions' heights); of another, which its place names, whether it is set free alone, so that it is
 * found at the first measure it is tried at with nothing barred yet, whatever it was set with; its
 * search's settings; and what of the flow is its own, last what its first lines alone read, from
 * *own_at on. */
static litryn_result key_paragraph(litryn_optimizer_builder *b, size_t pi, bool free,
                                   litryn_vector *v, size_t *own_at)
{
    const litryn_paragraph_flow *f = b->request->flow;
    N(free ? b->free_measure : b->free_measure != 0);
    const size_t barred = free ? b->across_count : 0;
    N(barred);
    for (size_t i = 0; i < barred; ++i)
    {
        N(b->across_barred[i] - litryn_typesetting_paragraph_at(&b->text, pi).logical_start);
    }
    TRY(key_settings(b, v));
    TRY(key_measures(b, v));
    if (!f)
    {
        N(b->request->line_oriented);
        *own_at = v->length;
        return LITRYN_OK;
    }
    N(f->note_count && pi >= b->notes_from);
    N(litryn_paragraph_flow_break(f, pi));
    N(litryn_paragraph_flow_spacing(f, pi).before);
    N(litryn_paragraph_flow_spacing(f, pi).after);
    N(litryn_paragraph_flow_kept_before(f, pi));
    TRY(key_identity(b, pi, v));
    N(litryn_paragraph_flow_line_oriented(f, pi, b->request->line_oriented));
    *own_at = v->length;
    return key_first_lines(b, pi, v);
}

/* Where a paragraph that is not position-free stands: the cursor, and what of the flow its lines
 * can meet from there on. */
static litryn_result key_place(litryn_optimizer_builder *b, size_t pi, litryn_vector *v)
{
    const litryn_paragraph_flow *f = b->request->flow;
    N(f->region_count);
    /* Which lines are tried follows from the widest region (flow_widest), set free from the
     * paragraph's own measure alone, which is the narrowest region's in a table. */
    N(b->free_measure ? 0 : b->reuse_staging->regions.widest);
    N(b->in_cell ? b->narrowest : 0);
    N(b->past_measure);
    N(b->cursor.region);
    N(b->cursor.used);
    /* Earlier consumed regions cannot affect this paragraph once the exact cursor matches. */
    const size_t first = b->cursor.region < f->region_count ? b->cursor.region : f->region_count;
    TRY(litryn_optimizer_region_key(&b->reuse_staging->regions, f, first, v));
    for (size_t k = 0; f->first_kinds && k < 2; ++k)
    {
        N(litryn_paragraph_flow_first_metric(f, pi, k + 1));
    }
    N(litryn_paragraph_flow_first_floor(f, pi)); /* Its first floor. */
    /* Text wrap: the blocks of the regions from the cursor, which measure its lines. */
    for (size_t i = 0; i < f->wrap_count; ++i)
    {
        const litryn_paragraph_wrap *w = &f->wraps[i];
        if (w->region >= first)
        {
            N(w->region);
            N(w->top);
            N(w->bottom);
            N(w->left);
            N(w->right);
            N(w->column);
        }
    }
    /* Shaped frames: each region's outline identity from the cursor's. */
    for (size_t i = first; f->shaped && i < f->region_count; ++i)
    {
        N(f->shaped[i]);
    }
    TRY(note_placement(b, pi));
    N(litryn_optimizer_floor(b, pi));
    const litryn_optimizer_across across = litryn_optimizer_across_of(b, pi);
    N(across.bars);
    N(across.before);
    N(across.after);
    /* Its widow cut, and what gives way: where its lines stand, and beside a wrap, their breaks. */
    const litryn_optimizer_cut cut = litryn_optimizer_cut_of(b, pi);
    N(cut.line);
    N(cut.region);
    N(cut.notes);
    N(cut.over);
    N((unsigned)cut.parts | (unsigned)cut.split << 1 | (unsigned)cut.bare << 2);
    return LITRYN_OK;
}

/* The paragraph's key, into the store's `keys` (empty when called): its own part, whether it is
 * position-free and, where not, its place, then its numbers' edges. What its text gives is in
 * `text`, and what the request says to all is the generation's (request_say). e takes its hash, its
 * length and where its parts end. */
static litryn_result key(litryn_optimizer_builder *b, size_t pi, bool free,
                         const litryn_paragraph_result *text, reuse_body *e)
{
    litryn_vector *v = &b->reuse_staging->keys;
    TRY(key_paragraph(b, pi, free, v, &e->own_at));
    e->barred = b->across_count;
    e->search_at = v->length;
    N(free);
    if (!free && b->request->flow)
    {
        TRY(key_place(b, pi, v));
    }
    TRY(number_edges(b, pi, text));
    e->length = v->length;
    e->hash = litryn_paragraph_key_hash(litryn_paragraph_key_in(text)->hash, v->data, v->length);
    b->report.reuse_key_bytes += v->length;
    return LITRYN_OK;
}

/* What the placement of a position-free paragraph reads that is its own, wherever it stands: the
 * heights its first line may take at a region's top, and its notes. */
static litryn_result placing_inputs(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A position-free plan is in a flow. */
    }
    for (size_t k = 0; f->first_kinds && k < 2; ++k)
    {
        N(litryn_paragraph_flow_first_metric(f, pi, k + 1));
    }
    N(litryn_paragraph_flow_first_floor(f, pi));
    return own_notes(b, pi);
}

#undef N

litryn_result litryn_optimizer_reuse_begin(litryn_optimizer_builder *b)
{
    if (!b->request->reuse)
    {
        return LITRYN_OK;
    }
    if (!b->interactive || !b->request->reuse_identity || !b->request->reuse_identity_length ||
        b->request->reuse_identity_length > 4096)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_reuse *store = b->request->reuse;
    TRY(generation_create(store->allocator, &b->reuse_staging));
    TRY(litryn_vector_init(&b->origin_claims, store->allocator, sizeof(litryn_plan_claim),
                           _Alignof(litryn_plan_claim)));
    TRY(litryn_vector_init(&b->body_claims, store->allocator, sizeof(litryn_plan_claim),
                           _Alignof(litryn_plan_claim)));
    const litryn_plan_generation *was = store->last.plans;
    /* The shaping this generation follows; the paragraphs its patch kept from the shaping the
     * last generation followed are paragraphs with the same plan inputs, whose entries stand at
     * their places in it. */
    litryn_plan_generation *staging = b->reuse_staging;
    const size_t now = b->text.paragraph_count;
    staging->generation = litryn_typesetting_generation(b->request->typesetting);
    staging->paragraphs = now;
    TRY(request_say(b, &staging->request));
    b->reuse_lends[0] = lends(b, was);
    b->reuse_lends[1] = lends(b, store->partner);
    const litryn_typesetting_report *shaped = b->request->shaped;
    b->reuse_keep = b->reuse_lends[0] &&
                    litryn_typesetting_follows(shaped, b->request->typesetting, was->generation,
                                               was->paragraphs) &&
                    last_count(was) == was->paragraphs;
    b->reuse_changes = (litryn_edit_index){0};
    b->reuse_was = b->reuse_keep ? was->paragraphs : 0;
    if (b->reuse_keep)
    {
        size_t *offsets = &b->reuse_offset;
        if (shaped->change_count > 1)
        {
            TRY(litryn_vector_init(&b->reuse_offsets, staging->allocator, sizeof(size_t),
                                   _Alignof(size_t)));
            TRY(litryn_vector_reserve_exact(&b->reuse_offsets, shaped->change_count));
            offsets = b->reuse_offsets.data;
        }
        size_t same;
        TRY(litryn_edit_index_build(shaped->changes, shaped->change_count, was->paragraphs, now,
                                    offsets, &b->reuse_changes, &same));
        staging->kept = shaped->work.kept_paragraphs;
        b->reuse_keep = same != 0;
    }
    /* The regions, as the flow was given them, and which are other than the last generation's and
     * the partner's. */
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_regions_change every = {.end = SIZE_MAX};
    b->reuse_columns = b->reuse_rooms = b->reuse_partner_columns = every;
    TRY(litryn_optimizer_regions_stage(&staging->regions, f));
    if (f && was->plans)
    {
        const litryn_optimizer_regions_change columns =
            litryn_optimizer_columns_changed(&was->regions, f);
        b->reuse_columns = columns;
        b->reuse_rooms = litryn_optimizer_rooms_changed(&was->regions, f, columns);
    }
    if (f && store->partner)
    {
        b->reuse_partner_columns = litryn_optimizer_columns_changed(&store->partner->regions, f);
    }
    /* A whole build knows its final size. A local walk stages only its fresh entries. */
    return b->request->local_edit && b->reuse_keep
               ? LITRYN_OK
               : litryn_vector_reserve_exact(&staging->entries, b->text.paragraph_count);
}

/* A body line's place counted from the cursor its paragraph started from. */
static litryn_paragraph_flow_line line_from(litryn_paragraph_flow_line l,
                                            const litryn_optimizer_cursor *start)
{
    l.region -= start->region;
    if (!l.region && !l.area)
    {
        l.block_start -= start->used;
    }
    return l;
}

static litryn_result take_origins(litryn_optimizer_builder *b, litryn_u64 identity,
                                  const reuse_plan *x, const litryn_plan_generation *in, size_t i,
                                  size_t pi, reuse_origins **taken, bool *fresh);
static litryn_result origins_save(litryn_optimizer_builder *b, reuse_plan *e,
                                  const litryn_paragraph_optimizer_line *lines, size_t count);
static litryn_result may_hold(litryn_optimizer_builder *b, const litryn_plan_generation *in,
                              size_t i, size_t pi, reuse_origins *o, size_t first, size_t end,
                              bool *held);

const litryn_paragraph_optimizer_paragraph *litryn_optimizer_plan_summary(const reuse_plan *e,
                                                                          litryn_u64 *identity)
{
    if (identity)
    {
        *identity = e->identity;
    }
    return &e->body->paragraph;
}

/* A plan's lines and paragraph in the current mutable group, from the cursor. */
static litryn_result restore(litryn_optimizer_builder *b, size_t pi, const reuse_plan *e,
                             litryn_u64 identity)
{
    litryn_optimizer_cursor from = b->cursor;
    litryn_paragraph_optimizer_result *out = b->result;
    const size_t first = out->line_count;
    const size_t count = plan_lines(e);
    litryn_paragraph_optimizer_paragraph p = litryn_optimizer_plan_paragraph(e, pi, first);
    p.identity = identity;
    p.plan = NULL;
    TRY(litryn_optimizer_output_lines(b, pi, e->body->lines, count, &from));
    b->report.counted.copied += count;
    TRY(litryn_optimizer_output_paragraph(out, &p));
    ++b->report.counted.copied;
    b->cursor = litryn_optimizer_cursor_after(&from, &e->step);
    litryn_optimizer_exits_as(b, &from, e->exits, e->exit_count, &b->cursor);
    ++b->report.work.paragraphs;
    return LITRYN_OK;
}

/* Whether the last generation's or its partner's regions are numbered as the flow's are: no band is
 * made of either's as composition proceeds (paragraph_bands.c). Among bands plans are kept in place
 * by a walk alone. */
static bool numbered_alike(const litryn_optimizer_builder *b, const litryn_plan_generation *store)
{
    return !b->band_flow && !store->bands->frames.length;
}

/* Whether the paragraph whose plan `kept` was, from `stood` on in the generation `was`, placed from
 * the current cursor lands where it did moved by the difference of the two starts. Every placement
 * decision compares a used extent with its region's: spacing cut at a region's end, a full region
 * skipped, a line that does not fit moved on; and a region's top drops the before-space, except the
 * first region's in a flow that opens a page. With the same measure and extent, no break or start
 * floor that moves it, both starts region tops or neither (and both that first top or neither),
 * every line in its start region and its whole extent (spacing included) ending strictly inside the
 * region from both starts, each decision comes out the same, so every line keeps its offset from
 * the start. Now no text has a footnote; where that generation's had, their area ended the
 * region, and none of their lines may be owed. The exact placement this skips reproduces the same
 * breaks (the plan's, position-free) and their vertical metrics, which do not depend on the cursor.
 * A plan that bars a hyphen is looked for once that hyphen has ended a region here too
 * (key_paragraph). */
static bool shifts(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                   const litryn_plan_generation *was, const litryn_optimizer_cursor *stood)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor at = b->cursor;
    const litryn_optimizer_cursor from = *stood;
    if (!numbered_alike(b, was) || !litryn_optimizer_uncut(&kept->cut) || from.pending != from.due)
    {
        return false;
    }
    const litryn_optimizer_cursor to = litryn_optimizer_cursor_after(&from, &kept->step);
    if (!f || at.region >= f->region_count || from.region >= was->regions.count ||
        to.region != from.region || to.used < from.used || (at.used == 0) != (from.used == 0) ||
        (f->opens_page && at.used == 0 && (at.region == 0) != (from.region == 0)) ||
        litryn_paragraph_flow_break(f, pi) || litryn_optimizer_floor(b, pi) > at.region ||
        litryn_optimizer_floor(b, pi) > from.region)
    {
        return false;
    }
    /* On the baseline grid a paragraph moves by whole increments only, both starts past the
     * grid's start by the tolerance, where litryn_layout_grid_place repeats with the grid. */
    if (f->grid_increment && litryn_paragraph_flow_grid(f, pi) &&
        ((at.used - from.used) % f->grid_increment ||
         at.used <= f->grid_start + f->grid_tolerance ||
         from.used <= f->grid_start + f->grid_tolerance))
    {
        return false;
    }
    const litryn_optimizer_region_sample *region =
        litryn_optimizer_region_at(&was->regions, from.region);
    const size_t slot = litryn_paragraph_region_slot(f->region_map, at.region);
    const litryn_layout_unit extent = region->extent;
    const litryn_layout_unit used = to.used - from.used;
    /* A region's first line stands by its first baseline (first_kinds): from a top, the same. */
    if (at.used == 0 && (region->first != (f->first_kinds ? f->first_kinds[slot] : 0) ||
                         region->first_length != (f->first_kinds ? f->first_lengths[slot] : 0)))
    {
        return false;
    }
    if (region->measure != f->regions[slot].measure || extent != f->regions[slot].extent ||
        from.used < 0 || at.used < 0 || from.used >= extent - from.area ||
        used >= extent - from.area - from.used || at.used >= extent || used >= extent - at.used)
    {
        return false;
    }
    for (size_t i = 0; i < plan_lines(kept); ++i)
    {
        if (plan_line(kept, i)->value.flow.region) /* Counted from the start's. */
        {
            return false;
        }
    }
    return true;
}

/* The walk names the previous chunk of each paragraph. A plan found by content in a
 * different chunk can supply the breaks, but its lines still belong to that chunk.
 * Do not give the new lines even a kept reference to the other occurrence. */
static bool own_lines(const litryn_optimizer_builder *b, const litryn_plan_generation *in, size_t i,
                      size_t pi)
{
    return !b->walker || i == (in == last_generation(b->request) ? walk_was(b, pi) : pi);
}

/* Whether plan x's paragraph would be placed from the cursor just as it stood from `start` in
 * `store`, the last generation or its partner: the same place, columns equal from there on, and
 * the same note lines carried. Its keep floor and widow cut, what is its own (placing_inputs) and
 * the wraps it meets (stays_free), the caller compares. */
static bool stands(const litryn_optimizer_builder *b, const litryn_plan_generation *store,
                   const litryn_optimizer_cursor *start)
{
    return numbered_alike(b, store) && litryn_optimizer_same_place(start, &b->cursor) &&
           litryn_note_owed_alike(b->notes, &b->cursor, store->notes, start) &&
           litryn_optimizer_regions_stand(
               &store->regions, b->request->flow,
               store == last_generation(b->request) ? &b->reuse_columns : &b->reuse_partner_columns,
               b->cursor.region);
}

/* Whether paragraph pi's lines, set free as plan x sets them, stand so from the cursor
 * (litryn_optimizer_line_free); a note's body does in any area. */
static bool stays_free(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *x)
{
    bool held = true;
    for (size_t i = 0; !b->uniform_flow && pi < b->notes_from && held && i < plan_lines(x); ++i)
    {
        const litryn_paragraph_flow_line *l = &plan_line(x, i)->value.flow;
        held = litryn_optimizer_line_free(
            b, b->cursor.region + l->region,
            l->region ? l->block_start : b->cursor.used + l->block_start, l->above + l->below);
    }
    return held;
}

/* What the staged plan `e` has, its placement's inputs in the store's `keys` from `inputs_at`,
 * against plan x: its keep floor, its widow cut, its keep with the next and what may bar a hyphen
 * of it, and what of its placement's inputs is its own. */
static bool placed_alike(const litryn_plan_generation *r, const reuse_plan *e, size_t inputs_at,
                         const reuse_plan *x)
{
    return x->floor == e->floor && litryn_optimizer_same_cut(&x->cut, &e->cut) &&
           x->next == e->next && litryn_optimizer_same_across(&x->across, &e->across) &&
           x->inputs_length == e->inputs_length &&
           (!e->inputs_length ||
            !memcmp(x->inputs, (const unsigned char *)r->keys.data + inputs_at, e->inputs_length));
}

/* The plan staged for a paragraph, its key in the store's `keys`, looked for among a
 * generation's. */
typedef struct plan_lookup
{
    litryn_optimizer_builder *builder;
    const reuse_plan *plan;
    const reuse_body *key;
    const unsigned char *data;
} plan_lookup;

/* The hash nominates candidates; equal keys are equal inputs. */
static bool candidate(void *user, size_t i, const void *record)
{
    (void)i;
    const plan_lookup *q = user;
    const reuse_plan *x = record;
    ++q->builder->report.reuse_probes;
    if (x->body->hash != q->key->hash || x->body->length != q->key->length)
    {
        return false;
    }
    q->builder->report.reuse_compare_bytes += q->key->length;
    return !memcmp(q->data, plan_key(x), q->key->length) && same_text(x, q->plan);
}

/* Whether paragraph i of `store` stood where this one is placed (`e` staged for it, its inputs at
 * `inputs_at` in the store's `keys`), or stands there moved, its key compared by the caller. With
 * footnotes a placement is the notes' too: it stands only where it is equal. */
static bool stood_here(litryn_optimizer_builder *b, const litryn_plan_generation *store, size_t i,
                       size_t pi, const reuse_plan *e, size_t inputs_at)
{
    const reuse_plan *x = i < last_count(store) ? read_plan(b, store, i) : NULL;
    if (!x || !placed_alike(b->reuse_staging, e, inputs_at, x))
    {
        return false;
    }
    const litryn_optimizer_cursor start = read_start(b, store, i);
    return (stands(b, store, &start) ||
            (!b->request->flow->note_count && shifts(b, pi, x, store, &start))) &&
           stays_free(b, pi, x);
}

/* Where paragraph pi may have stood in `store`, the likelier first, SIZE_MAX for nowhere: as far
 * from the text's start and from its end, or in the last generation where the walk and the
 * shaping's changes say. */
static void likely_places(const litryn_optimizer_builder *b, const litryn_plan_generation *store,
                          size_t pi, size_t places[2])
{
    const size_t was = last_count(store);
    const size_t back = b->text.paragraph_count - pi;
    places[0] = pi;
    places[1] = back <= was ? was - back : SIZE_MAX;
    if (store == last_generation(b->request))
    {
        if (b->reuse_keep)
        {
            litryn_edit_index_places(&b->reuse_changes, pi, places);
        }
        places[0] = b->walker ? walk_was(b, pi) : places[0];
    }
}

/* Whether a plan where paragraph pi may have stood sets it beside what its lines meet. */
static bool stood_beside(litryn_optimizer_builder *b, const litryn_plan_generation *store,
                         size_t pi)
{
    size_t places[2];
    likely_places(b, store, pi, places);
    bool beside = false;
    for (size_t k = 0; k < 2 && !beside; ++k)
    {
        const reuse_plan *x = read_plan(b, store, places[k]);
        beside = x && !x->free;
    }
    return beside;
}

/* A paragraph of `store` with the staged key, SIZE_MAX for none: one of the likely places' that
 * stood where this one is placed (*stood), else, given `any`, one with that key: a likely place's
 * where it can be, so that equal paragraphs each keep their own plan. */
static size_t found_in(plan_lookup *q, const litryn_plan_generation *store, size_t pi, bool any,
                       bool *stood)
{
    litryn_optimizer_builder *b = q->builder;
    const reuse_plan *e = q->plan;
    const size_t inputs_at = q->key->length;
    const size_t was = last_count(store);
    size_t equal = SIZE_MAX;
    size_t places[2];
    likely_places(b, store, pi, places);
    *stood = true;
    for (size_t k = 0; k < 2; ++k)
    {
        const bool again = k && places[k] == places[0];
        const reuse_plan *x = places[k] < was && !again ? read_plan(b, store, places[k]) : NULL;
        if (!x || !candidate(q, places[k], x))
        {
            continue;
        }
        if (!e->free || stood_here(b, store, places[k], pi, e, inputs_at))
        {
            return places[k];
        }
        equal = equal == SIZE_MAX ? places[k] : equal;
    }
    *stood = false;
    if (any && equal == SIZE_MAX)
    {
        equal = litryn_driver_sequence_lookup(store->plans, q->key->hash, 0, candidate, q);
        *stood = equal != SIZE_MAX && (!e->free || stood_here(b, store, equal, pi, e, inputs_at));
    }
    return any ? equal : SIZE_MAX;
}

/* Plan e as the generation's next, its paragraph starting from `start`; the store takes a
 * reference. */
static litryn_result plan_append(litryn_plan_generation *r, reuse_plan *e,
                                 const litryn_optimizer_cursor *start)
{
    TRY(litryn_vector_append(&r->starts, start, 1));
    const litryn_result s = litryn_vector_append(&r->entries, &e, 1);
    if (s != LITRYN_OK)
    {
        --r->starts.length;
        return s;
    }
    ++e->references;
    return LITRYN_OK;
}

/* The plan `e` says of its regions what `count` of `placed` do. */
static litryn_result exits_copy(reuse_plan *e, const size_t *placed, size_t count)
{
    e->exits = NULL;
    e->exit_count = 0;
    if (!count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(e->allocator, count * sizeof(*placed), _Alignof(size_t),
                        (void **)&e->exits));
    memcpy(e->exits, placed, count * sizeof(*placed));
    e->exit_count = count;
    return LITRYN_OK;
}

/* A plan has its text and its body, each held. */
static void plan_holds(reuse_plan *e)
{
    ++e->body->references;
    litryn_paragraph_result_hold(e->text);
}

/* A plan of its own for the generation's next paragraph: `e`, its inputs staged at `inputs_at` in
 * the store's `keys`, holding `shared`, or, where `k` is given, a body made of the key staged
 * before them as `k` describes it, whose lines its build saves. */
static litryn_result plan_make(litryn_plan_generation *r, const reuse_plan *e, const reuse_body *k,
                               size_t inputs_at, reuse_body *shared,
                               const litryn_optimizer_cursor *start, reuse_plan **out)
{
    if (e->inputs_length > SIZE_MAX - sizeof(reuse_plan) ||
        (k && k->length > SIZE_MAX - sizeof(reuse_body)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    reuse_plan *made = NULL;
    TRY(litryn_allocate(r->allocator, sizeof(reuse_plan) + e->inputs_length, _Alignof(reuse_plan),
                        (void **)&made));
    reuse_body *body = shared;
    litryn_result s = k ? litryn_allocate(r->allocator, sizeof(reuse_body) + k->length,
                                          _Alignof(reuse_body), (void **)&body)
                        : LITRYN_OK;
    if (s != LITRYN_OK)
    {
        litryn_deallocate(r->allocator, made, sizeof(reuse_plan) + e->inputs_length,
                          _Alignof(reuse_plan));
        return s;
    }
    if (k)
    {
        *body = *k;
        body->allocator = r->allocator;
        body->references = 0;
        memcpy(body->keys, r->keys.data, k->length);
    }
    *made = *e;
    made->allocator = r->allocator;
    made->references = 1;
    made->body = body;
    made->identity = k ? body->identity : e->identity;
    if (e->inputs_length)
    {
        memcpy(made->inputs, (const unsigned char *)r->keys.data + inputs_at, e->inputs_length);
    }
    plan_holds(made);
    s = plan_append(r, made, start);
    plan_release(made); /* The generation's now. */
    *out = s == LITRYN_OK ? made : NULL;
    return s;
}

/* A plan like `e`, which others hold too, of one's own: without a cell's record, as every shared
 * one is. */
static litryn_result plan_own(const reuse_plan *e, reuse_plan **out)
{
    const size_t size = sizeof(*e) + e->inputs_length;
    reuse_plan *made = NULL;
    TRY(litryn_allocate(e->allocator, size, _Alignof(reuse_plan), (void **)&made));
    memcpy(made, e, size);
    made->references = 1;
    made->row = NULL;
    plan_holds(made);
    if (made->origins)
    {
        ++made->origins->references;
    }
    const litryn_result s = exits_copy(made, e->exits, e->exit_count);
    if (s != LITRYN_OK)
    {
        plan_release(made);
        return s;
    }
    *out = made;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_reuse_row(litryn_optimizer_builder *b, size_t pi,
                                         litryn_optimizer_cursor *start, litryn_optimizer_row **row)
{
    litryn_plan_generation *r = b->reuse_staging;
    size_t slot;
    *row = NULL;
    if (!r || !fresh_plan(r, pi, start))
    {
        return LITRYN_OK;
    }
    (void)litryn_plan_ranges_held(&r->ranges, pi, &slot);
    reuse_plan **e = (reuse_plan **)r->entries.data + (slot - r->skipped);
    if ((*e)->references > 1)
    {
        reuse_plan *made;
        TRY(plan_own(*e, &made));
        plan_release(*e);
        *e = made;
    }
    if (!(*e)->row)
    {
        TRY(litryn_allocate((*e)->allocator, sizeof(**row), _Alignof(litryn_optimizer_row),
                            (void **)&(*e)->row));
        *(*e)->row = (litryn_optimizer_row){0};
    }
    *row = (*e)->row;
    return LITRYN_OK;
}

void litryn_optimizer_reuse_turned(litryn_optimizer_builder *b, size_t first, size_t past,
                                   const litryn_optimizer_cursor *top)
{
    litryn_plan_generation *r = b->reuse_staging;
    litryn_optimizer_cursor at = *top;
    for (size_t pi = first; pi < past; ++pi)
    {
        const reuse_plan *e = r ? fresh_plan(r, pi, NULL) : NULL;
        size_t slot;
        if (e && !litryn_plan_ranges_held(&r->ranges, pi, &slot))
        {
            ((litryn_optimizer_cursor *)r->starts.data)[slot - r->skipped] = at;
            at = litryn_optimizer_cursor_after(&at, &e->step);
        }
    }
}

/* Paragraph pi set from the cursor as plan x, of paragraph i of `store`: its lines restored there
 * and x itself its plan, or, where its text's key, its line origins or `e` (what is staged for
 * it, its inputs at `inputs_at` in the store's `keys`) are other than x's, or x is a cell's in its
 * row, a plan of its own holding x's body. It shows x's identity where its numbers' digits are the
 * same, else one of its own, since a key holds a number's glyphs and not its digits. */
static litryn_result plan_take(litryn_optimizer_builder *b, size_t pi, reuse_plan *x,
                               const litryn_plan_generation *store, size_t i, reuse_plan *e,
                               size_t inputs_at)
{
    litryn_plan_generation *r = b->reuse_staging;
    const litryn_optimizer_cursor start = b->cursor;
    const bool one = e->text == x->text;
    e->identity = one || same_digits(e, x) ? x->identity : next_identity(b);
    e->step = x->step;
    e->reach = x->reach;
    litryn_optimizer_reached(b, start.region + x->reach);
    ++b->report.reuse_hits;
    b->report.reuse_kept += one;
    TRY(restore(b, pi, x, e->identity));
    reuse_origins *origins;
    bool fresh;
    TRY(take_origins(b, e->identity, x, store, i, pi, &origins, &fresh));
    if (one && !x->row && !fresh && origins == x->origins && placed_alike(r, e, inputs_at, x))
    {
        return plan_append(r, x, &start);
    }
    reuse_plan *made = NULL;
    TRY(plan_make(r, e, NULL, inputs_at, x->body, &start, &made));
    TRY(exits_copy(made, x->exits, x->exit_count));
    if (origins)
    {
        made->origins = origins;
        ++origins->references;
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
        b->result->paragraphs.length - 1;
    return fresh ? origins_save(b, made,
                                (const litryn_paragraph_optimizer_line *)b->result->lines.data +
                                    litryn_optimizer_active_index(b->result, p->first_line),
                                p->line_count)
                 : LITRYN_OK;
}

/* The plan of paragraph pi as the builder now sets it (free_measure). `peek`: only one that sets it
 * so where it may have stood is taken, and nothing is staged where the stores have none. */
static litryn_result load(litryn_optimizer_builder *b, size_t pi, bool peek, bool *hit,
                          const litryn_paragraph_optimizer_paragraph **replayed)
{
    litryn_plan_generation *r = b->reuse_staging;
    r->keys.length = 0;
    const litryn_paragraph_flow *f = b->request->flow;
    const bool free = litryn_optimizer_position_free(b, pi);
    const litryn_typesetting_paragraph text = litryn_typesetting_paragraph_at(&b->text, pi);
    reuse_plan e = {.text = text.results[LITRYN_PARAGRAPH_KEY],
                    .free = free,
                    .floor = litryn_optimizer_floor(b, pi),
                    .cut = litryn_optimizer_cut_of(b, pi),
                    .next = f && litryn_paragraph_flow_keep(f, pi).with_next != 0,
                    .across = litryn_optimizer_across_of(b, pi)};
    size_t first_note;
    e.notes = marked_notes(b, pi, &first_note);
    /* Its key and, from its end, what its placement reads. */
    reuse_body k = {0};
    TRY(key(b, pi, free, e.text, &k));
    TRY(free ? placing_inputs(b, pi) : LITRYN_OK);
    e.inputs_length = r->keys.length - k.length;
    /* The store's last generation, then its partner's: keys are exact inputs, so an equal key in
     * either is the same plan. One that stood here, or moves here whole, is taken; another is
     * placed again. */
    const litryn_plan_generation *was = last_generation(b->request);
    const litryn_plan_generation *stores[2] = {
        b->reuse_lends[0] ? was : NULL, b->reuse_lends[1] ? b->request->reuse->partner : NULL};
    const litryn_plan_generation *equal_in = NULL;
    size_t equal = SIZE_MAX;
    plan_lookup lookup = {.builder = b, .plan = &e, .key = &k, .data = r->keys.data};
    for (size_t at = 0; at < 2; ++at)
    {
        if (!stores[at])
        {
            continue;
        }
        bool stood_there;
        const size_t found =
            found_in(&lookup, stores[at], pi, !peek && (!free || !equal_in), &stood_there);
        if (found == SIZE_MAX)
        {
            continue;
        }
        if (stood_there)
        {
            b->report.reuse_partner_hits += stores[at] != was;
            *hit = true;
            return plan_take(b, pi, read_plan(b, stores[at], found), stores[at], found, &e,
                             k.length);
        }
        equal = found;
        equal_in = stores[at];
    }
    if (peek)
    {
        return LITRYN_OK;
    }
    k.identity = next_identity(b);
    reuse_plan *made = NULL;
    TRY(plan_make(r, &e, &k, k.length, NULL, &b->cursor, &made));
    if (equal_in)
    {
        ++b->report.reuse_hits;
        b->report.reuse_partner_hits += equal_in != was;
        b->reuse_replayed = equal + 1;
        b->reuse_replayed_from = equal_in;
        const reuse_plan *plan = read_plan(b, equal_in, equal);
        *replayed = &plan->body->paragraph;
        const litryn_optimizer_found all = {.plan = SIZE_MAX,
                                            .line = SIZE_MAX,
                                            .count = plan_lines(plan),
                                            .start = text.logical_start,
                                            .fresh = SIZE_MAX,
                                            .kept = plan->body->lines};
        return litryn_vector_append(&b->found, &all, 1);
    }
    ++b->report.reuse_misses;
    return LITRYN_OK;
}

/* A footnote's paragraph pi that this build composed alone stands in its place as it did then, by
 * the same plan: the virtual suffix is one wherever it begins. */
static litryn_result body_take(litryn_optimizer_builder *b, size_t pi, bool *hit)
{
    litryn_optimizer_cursor alone;
    reuse_plan *x =
        b->reuse_bodies && !b->bodies_alone ? fresh_plan(b->reuse_bodies, pi, &alone) : NULL;
    if (!x)
    {
        return LITRYN_OK;
    }
    alone.region = b->cursor.region;
    *hit = litryn_optimizer_same_place(&alone, &b->cursor);
    if (!*hit)
    {
        return LITRYN_OK;
    }
    litryn_vector *keys = &b->reuse_staging->keys;
    keys->length = 0;
    reuse_plan e = *x;
    e.origins = NULL;
    TRY(litryn_vector_append(keys, x->inputs, x->inputs_length));
    return plan_take(b, pi, x, b->reuse_bodies, pi, &e, 0);
}

litryn_result litryn_optimizer_reuse_load(litryn_optimizer_builder *b, size_t pi, bool *hit,
                                          const litryn_paragraph_optimizer_paragraph **replayed)
{
    *hit = false;
    *replayed = NULL;
    b->reuse_replayed = 0;
    b->reuse_replayed_from = NULL;
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    TRY(body_take(b, pi, hit));
    if (*hit)
    {
        return LITRYN_OK;
    }
    ++b->report.counted.compared;
    const litryn_layout_unit measure = b->free_measure;
    if (measure && !b->uniform_flow &&
        ((b->reuse_lends[0] && stood_beside(b, store_generation(b->request), pi)) ||
         (b->reuse_lends[1] && stood_beside(b, b->request->reuse->partner, pi))))
    {
        /* A plan that set it beside what its lines met, where it meets all of it again (its key
         * holds what the regions from the cursor on hold): set free it would meet it too. */
        b->free_measure = 0;
        const litryn_result s = load(b, pi, true, hit, replayed);
        b->free_measure = measure;
        b->beside |= *hit;
        if (s != LITRYN_OK || *hit)
        {
            return s;
        }
    }
    return load(b, pi, false, hit, replayed);
}

/* Two stored lines of equal-keyed paragraphs, positions relative to their paragraphs: the same
 * breaks at the same measures compose the same lines. Where they are placed is not the plan's. */
static bool same_plan_line(const litryn_line_plan_line *x, const litryn_line_plan_line *y)
{
    return x->paragraph == y->paragraph && x->logical_start == y->logical_start &&
           x->visible_end == y->visible_end && x->consumed_boundary == y->consumed_boundary &&
           x->end == y->end && x->source == y->source && x->continuation == y->continuation &&
           x->measure == y->measure;
}

static bool same_line(const litryn_optimizer_builder *b, const litryn_paragraph_optimizer_line *now,
                      const litryn_paragraph_expansion_line *x,
                      const litryn_paragraph_tracking_line *t,
                      const litryn_optimizer_plan_line *was);
static litryn_result make_origins(litryn_optimizer_builder *b,
                                  litryn_paragraph_optimizer_line *lines, size_t count);

/* *exits say how `to` left the last `count` regions before its own: how many more note lines than
 * `base` stood then. */
static litryn_result exits_left(litryn_optimizer_builder *b, litryn_allocator a,
                                const litryn_optimizer_cursor *to, size_t count, size_t base,
                                size_t **exits, size_t *exit_count)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_allocate(a, count * sizeof(**exits), _Alignof(size_t), (void **)exits));
    *exit_count = count;
    TRY(litryn_optimizer_exits(b, to, to->region - count, to->region, *exits));
    for (size_t i = 0; i < count; ++i)
    {
        (*exits)[i] -= base;
    }
    return LITRYN_OK;
}

/* The paragraph just searched, plan `e` from `start` on, left its regions as the cursor did. */
static litryn_result exits_save(litryn_optimizer_builder *b, reuse_plan *e,
                                const litryn_optimizer_cursor *start)
{
    size_t count;
    TRY(litryn_optimizer_exits_count(b, &b->cursor, start->region, start->pending, &count));
    return exits_left(b, e->allocator, &b->cursor, count, start->pending, &e->exits,
                      &e->exit_count);
}

litryn_result litryn_optimizer_reuse_row_exits(litryn_optimizer_builder *b, size_t pi, size_t first,
                                               const litryn_optimizer_cursor *to)
{
    litryn_optimizer_cursor start;
    reuse_plan *e = fresh_plan(b->reuse_staging, pi, &start);
    litryn_optimizer_row *row = e->row;
    litryn_deallocate(e->allocator, row->exits, row->exit_count * sizeof(*row->exits),
                      _Alignof(size_t));
    row->exits = NULL;
    row->exit_count = 0;
    size_t count;
    TRY(litryn_optimizer_exits_count(b, to, first, start.pending, &count));
    /* Of the regions that the plan speaks of itself, its row's say what holds. */
    const size_t own = start.region + e->step.region - e->exit_count;
    count =
        e->exit_count && to->region > first && to->region - count > own ? to->region - own : count;
    row->went = count ? to->region - count - start.region : 0;
    return exits_left(b, e->allocator, to, count, start.pending, &row->exits, &row->exit_count);
}

litryn_result litryn_optimizer_reuse_save(litryn_optimizer_builder *b, size_t pi,
                                          const litryn_paragraph_optimizer_paragraph *p)
{
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    litryn_plan_generation *r = b->reuse_staging;
    litryn_optimizer_cursor stands_at;
    reuse_plan *e = fresh_plan(r, pi, &stands_at);
    const size_t count = p->line_count;
    /* A restored plan holds the body it was restored from. */
    if (!e || e->body->ready)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / sizeof(litryn_optimizer_plan_line))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_optimizer_plan_line *ls = NULL;
    if (count)
    {
        TRY(litryn_allocate(r->allocator, count * sizeof(litryn_optimizer_plan_line),
                            _Alignof(litryn_optimizer_plan_line), (void **)&ls));
    }
    /* This paragraph was just searched. Only the fresh lines have score
     * slots, with every earlier held range omitted. */
    const size_t slot = litryn_optimizer_active_index(b->result, p->first_line);
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    const size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t at = p->first_line + i;
        litryn_optimizer_plan_line l = {.value =
                                            lines[litryn_optimizer_active_index(b->result, at)]};
        if (b->request->expansion_policy)
        {
            l.expansion = ((const litryn_paragraph_expansion_line *)
                               b->result->expansion_lines.data)[slot + i];
        }
        if (b->request->tracking_policy)
        {
            l.tracking =
                ((const litryn_paragraph_tracking_line *)b->result->tracking_lines.data)[slot + i];
        }
        /* The same without a policy as with one that gives the line nothing: another paragraph may
         * bring the text one, which this plan's key does not name. */
        litryn_optimizer_line_left(&l.value, &l.expansion, &l.tracking);
        l.value.selected.paragraph = 0;
        l.value.selected.logical_start -= start;
        l.value.selected.visible_end -= start;
        l.value.selected.consumed_boundary -= start;
        l.value.flow = line_from(l.value.flow, &stands_at);
        l.value.origin = (litryn_line_origin){0}; /* The plan's (reuse_origins). */
        l.expansion.line = l.tracking.line = 0;
        ls[i] = l;
    }
    reuse_body *x = e->body;
    x->lines = ls;
    x->line_count = count;
    litryn_optimizer_record_let_go(x->record);
    x->record = b->record;
    b->record = NULL;
    x->paragraph = *p;
    x->paragraph.input_paragraph = x->paragraph.first_line = 0;
    x->ready = true;
    e->step = litryn_optimizer_cursor_step(&stands_at, &b->cursor);
    TRY(exits_save(b, e, &stands_at));
    const size_t reach = b->reached > stands_at.region ? b->reached - stands_at.region : 0;
    e->reach = reach < UINT32_MAX ? (litryn_u32)reach : UINT32_MAX;
    /* A replay that selected exactly the lines it replayed is that plan: it keeps the identity. */
    const litryn_plan_generation *old = b->reuse_replayed_from;
    const reuse_plan *from =
        old && b->reuse_replayed ? read_plan(b, old, b->reuse_replayed - 1) : NULL;
    if (!x->record && from)
    {
        /* A replay searches nothing: the paragraph's kept record goes on with the plan it
         * replayed, for the paragraph's next search. */
        x->record = from->body->record;
        litryn_optimizer_record_hold(x->record);
    }
    litryn_paragraph_optimizer_line *set =
        (litryn_paragraph_optimizer_line *)b->result->lines.data +
        litryn_optimizer_active_index(b->result, p->first_line);
    if (from)
    {
        bool same = plan_lines(from) == x->line_count;
        for (size_t i = 0; same && i < x->line_count; ++i)
        {
            same = same_plan_line(&plan_line(from, i)->value.selected, &ls[i].value.selected);
        }
        litryn_paragraph_optimizer_paragraph *made =
            (litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
            b->result->paragraphs.length - 1;
        if (same && b->result->paragraphs.length && made->input_paragraph == pi &&
            same_digits(e, from))
        {
            e->identity = from->identity;
            made->identity = from->identity;
            /* Its lines are the plan's: equal inputs, breaks and measures (PARAGRAPH_OPTIMIZATION
             * "Kept lines"), compared under verify. */
            for (size_t i = 0; i < x->line_count; ++i)
            {
                if (b->request->reuse_verify &&
                    !same_line(
                        b, &set[i],
                        b->request->expansion_policy ? (const litryn_paragraph_expansion_line *)
                                                               b->result->expansion_lines.data +
                                                           slot + i
                                                     : NULL,
                        b->request->tracking_policy ? (const litryn_paragraph_tracking_line *)
                                                              b->result->tracking_lines.data +
                                                          slot + i
                                                    : NULL,
                        plan_line(from, i)))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (from->origins)
            {
                reuse_origins *taken;
                bool fresh;
                TRY(take_origins(b, e->identity, from, old, b->reuse_replayed - 1, pi, &taken,
                                 &fresh));
                if (taken)
                {
                    e->origins = taken;
                    ++taken->references;
                    return LITRYN_OK;
                }
                return origins_save(b, e, set, x->line_count);
            }
        }
        TRY(make_origins(b, set, x->line_count));
    }
    return origins_save(b, e, set, x->line_count);
}

litryn_u64 litryn_optimizer_reuse_stamp(litryn_optimizer_builder *b)
{
    /* Of the numbers the store's family gives, each once: no other result of its stores has it. */
    return b->reuse_staging ? next_identity(b) : 0;
}

/* The origin of paragraph p's first line in the build's result (zero for none). */
static litryn_line_origin first_origin(const litryn_optimizer_builder *b,
                                       const litryn_paragraph_optimizer_paragraph *p)
{
    return p->line_count && p->first_line < b->result->line_count
               ? litryn_paragraph_optimizer_line_at(b->result, p->first_line).origin
               : (litryn_line_origin){0};
}

static const reuse_plan *last_plan(const litryn_optimizer_builder *b, size_t plan);
/* The last generation's two paragraphs whose lines paragraph pi may have kept, those before a
 * change and those past it: the one it was, or of those its run replaced one from either end.
 * SIZE_MAX for none. */
static void earlier_places(const litryn_optimizer_builder *b, size_t pi, size_t places[2]);

/* Paragraph pi as the result holds it. */
static bool set_as(const litryn_optimizer_builder *b, size_t pi,
                   litryn_paragraph_optimizer_paragraph *p)
{
    if (pi >= litryn_optimizer_paragraph_count(b->result))
    {
        return false;
    }
    *p = litryn_paragraph_optimizer_paragraph_at(b->result, pi);
    return p->input_paragraph == pi;
}

/* Whether the earlier plan e is paragraph pi's: equal identities and first lines' origins. */
static bool composed_as(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *e)
{
    litryn_paragraph_optimizer_paragraph p;
    return e && e->identity && set_as(b, pi, &p) && p.identity == e->identity &&
           litryn_line_origin_equal(litryn_optimizer_plan_origin(e, 0), first_origin(b, &p));
}

/* One take more: in the last one where it goes on there in both compositions. */
static litryn_result take_add(litryn_vector *takes, litryn_line_compose_take x)
{
    litryn_line_compose_take *last =
        takes->length ? (litryn_line_compose_take *)takes->data + takes->length - 1 : NULL;
    if (last && !last->count == !x.count && last->held == x.held &&
        last->paragraph + last->count == x.paragraph && last->earlier + last->count == x.earlier &&
        last->line + last->lines == x.line && last->earlier_line + last->lines == x.earlier_line)
    {
        last->count += x.count;
        last->lines += x.lines;
        return LITRYN_OK;
    }
    return litryn_vector_append(takes, &x, 1);
}

/* Paragraphs [pi, pi + count) are [q, q + count) of the last composition `was`. */
static litryn_result take(const litryn_optimizer_builder *b, const litryn_line_compose_view *was,
                          litryn_vector *takes, size_t pi, size_t q, size_t count, bool held)
{
    const litryn_lineflow_paragraph first = litryn_line_compose_paragraph_at(was, q);
    const litryn_lineflow_paragraph last = litryn_line_compose_paragraph_at(was, q + count - 1);
    return take_add(takes,
                    (litryn_line_compose_take){
                        .paragraph = pi,
                        .earlier = q,
                        .count = count,
                        .line = litryn_paragraph_optimizer_paragraph_at(b->result, pi).first_line,
                        .earlier_line = first.first_line,
                        .lines = last.first_line + last.line_count - first.first_line,
                        .held = held});
}

/* Some lines of the last generation's plans that may have a paragraph's. */
typedef struct known_lines
{
    const reuse_plan *plan[2]; /* NULL for none. */
    size_t at;                 /* The segment last read, of both plans' in their order. */
} known_lines;

/* Where line `index` of a making is among them: in plan *in, *line there, and how many of its
 * making's follow with it; zero for nowhere. */
static size_t line_known(known_lines *known, litryn_u64 making, litryn_u32 index, size_t *in,
                         size_t *line)
{
    size_t count[2] = {0};
    for (size_t k = 0; k < 2; ++k)
    {
        const reuse_plan *e = known->plan[k];
        count[k] = making && e && e->origins ? e->origins->count : 0;
    }
    const size_t all = count[0] + count[1];
    for (size_t n = 0; n < all; ++n)
    {
        const size_t g = (known->at + n) % all;
        *in = g >= count[0];
        const reuse_segment *s = &known->plan[*in]->origins->segments[*in ? g - count[0] : g];
        if (s->origin.making == making && index >= s->origin.index &&
            index - s->origin.index < s->count)
        {
            known->at = g;
            *line = s->line + (index - s->origin.index);
            return s->count - (index - s->origin.index);
        }
    }
    return 0;
}

/* The lines of paragraph pi that are lines of the last composition `was`, as their origins tell:
 * the same, or known as those (litryn_line_origin). */
static litryn_result take_lines(const litryn_optimizer_builder *b,
                                const litryn_line_compose_view *was, litryn_vector *takes,
                                size_t pi)
{
    const reuse_plan *e = fresh_plan(b->reuse_staging, pi, NULL);
    litryn_paragraph_optimizer_paragraph p;
    if (!e || !e->origins || !set_as(b, pi, &p))
    {
        return LITRYN_OK;
    }
    size_t places[2];
    earlier_places(b, pi, places);
    places[1] = places[1] == places[0] ? SIZE_MAX : places[1];
    known_lines known = {.plan = {last_plan(b, places[0]), last_plan(b, places[1])}};
    const size_t taken = takes->length;
    for (size_t g = 0; g < e->origins->count; ++g)
    {
        const reuse_segment *s = &e->origins->segments[g];
        for (size_t k = 0, n = 0; k < s->count; k += n)
        {
            const litryn_line_origin o = litryn_line_origin_on(s->origin, k);
            size_t in = 0;
            size_t line = 0;
            n = line_known(&known, o.making, o.index, &in, &line);
            n = n ? n : line_known(&known, o.kept_making, o.kept_index, &in, &line);
            if (!n)
            {
                break; /* Nor is a later one of the segment. */
            }
            n = n < s->count - k ? n : s->count - k;
            TRY(take_add(
                takes, (litryn_line_compose_take){
                           .paragraph = pi,
                           .earlier = places[in],
                           .line = p.first_line + s->line + k,
                           .earlier_line =
                               litryn_line_compose_paragraph_at(was, places[in]).first_line + line,
                           .lines = n}));
        }
    }
    /* A last line that goes on from the one before is composed with it. */
    const size_t last = p.first_line + plan_lines(e) - 1;
    while (plan_line(e, plan_lines(e) - 1)->value.selected.continuation && takes->length > taken)
    {
        litryn_line_compose_take *x = (litryn_line_compose_take *)takes->data + takes->length - 1;
        if (x->line != last && x->line + x->lines != last)
        {
            break;
        }
        --x->lines;
        takes->length -= !x->lines;
    }
    return LITRYN_OK;
}

/* After a walk: every paragraph it held is the earlier one it stands for; of those it placed, each
 * that kept its earlier plan, and of another the lines it kept. */
static litryn_result walked_takes(const litryn_optimizer_builder *b,
                                  const litryn_line_compose_view *was, litryn_vector *takes)
{
    const litryn_plan_ranges *held = &b->result->held_paragraphs;
    const litryn_plan_range *runs = held->runs.data;
    const size_t now = b->text.paragraph_count;
    size_t pi = 0;
    for (size_t r = 0; r <= held->runs.length; ++r)
    {
        for (const size_t end = r < held->runs.length ? runs[r].first : now; pi < end; ++pi)
        {
            const size_t q = walk_was(b, pi);
            TRY(q != SIZE_MAX && composed_as(b, pi, last_plan(b, q))
                    ? take(b, was, takes, pi, q, 1, false)
                    : take_lines(b, was, takes, pi));
        }
        if (r < held->runs.length)
        {
            TRY(take(b, was, takes, pi, walk_was(b, pi), runs[r].count, true));
            pi += runs[r].count;
        }
    }
    return LITRYN_OK;
}

/* Every paragraph found by its plan's identity among the earlier ones, the one at the same place
 * from the front or the back first; of another the lines it kept. */
static litryn_result found_takes(const litryn_optimizer_builder *b,
                                 const litryn_plan_generation *held,
                                 const litryn_line_compose_view *composed, litryn_vector *takes)
{
    litryn_allocator a = b->result->allocator;
    const size_t was = composed->paragraph_count;
    const size_t count = b->text.paragraph_count;
    size_t slots = 2;
    while (slots < 2 * was)
    {
        if (slots > SIZE_MAX / 4)
        {
            return LITRYN_OK; /* No table: every paragraph composes. */
        }
        slots *= 2;
    }
    if (was > SIZE_MAX / sizeof(reuse_plan *) || slots > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const reuse_plan **plans = NULL;
    size_t *table = NULL;
    TRY(litryn_allocate(a, was * sizeof(reuse_plan *), _Alignof(reuse_plan *), (void **)&plans));
    litryn_result s = litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table);
    litryn_driver_cursor c;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(held->plans, 0, &c) : s;
    if (s == LITRYN_OK)
    {
        memset(table, 0, slots * sizeof(size_t));
        for (size_t i = 0; i < was; ++i)
        {
            const reuse_plan *e = litryn_driver_cursor_record(&c);
            litryn_driver_cursor_next(&c);
            plans[i] = e && e->identity ? e : NULL;
            if (!plans[i])
            {
                continue;
            }
            size_t k = litryn_hash_slot(e->identity, slots - 1);
            while (table[k] && plans[table[k] - 1]->identity != e->identity)
            {
                k = (k + 1) & (slots - 1);
            }
            if (!table[k])
            {
                table[k] = i + 1;
            }
        }
    }
    /* Equal identities are equal compositions but for their lines' origins, which a plan holds
     * alone or with the plan it was (reuse_origins): any earlier paragraph with this one's identity
     * and first origin will do; the one at the same place from the front or the back keeps a
     * patch's runs whole when a story repeats a paragraph. */
    for (size_t at = 0; s == LITRYN_OK && at < count; ++at)
    {
        const size_t from_back = at + was >= count ? at + was - count : SIZE_MAX;
        size_t q = at < was && composed_as(b, at, plans[at])                 ? at
                   : from_back < was && composed_as(b, at, plans[from_back]) ? from_back
                                                                             : SIZE_MAX;
        const litryn_u64 id = at < litryn_optimizer_paragraph_count(b->result)
                                  ? litryn_paragraph_optimizer_paragraph_at(b->result, at).identity
                                  : 0;
        for (size_t k = litryn_hash_slot(id, slots - 1); q == SIZE_MAX && id && table[k];
             k = (k + 1) & (slots - 1))
        {
            if (plans[table[k] - 1]->identity == id)
            {
                q = composed_as(b, at, plans[table[k] - 1]) ? table[k] - 1 : SIZE_MAX;
                break;
            }
        }
        s = q != SIZE_MAX ? take(b, composed, takes, at, q, 1, false)
                          : take_lines(b, composed, takes, at);
    }
    litryn_deallocate(a, table, table ? slots * sizeof(size_t) : 0, _Alignof(size_t));
    litryn_deallocate(a, plans, was * sizeof(reuse_plan *), _Alignof(reuse_plan *));
    return s;
}

litryn_result litryn_optimizer_reuse_composition(litryn_optimizer_builder *b,
                                                 litryn_line_compose_reuse *out)
{
    *out = (litryn_line_compose_reuse){0};
    litryn_vector *takes = &b->kept_takes;
    takes->length = 0;
    const litryn_plan_generation *held = last_generation(b->request);
    litryn_line_compose_view v;
    if (!held || !held->composition || !held->plans || !b->text.paragraph_count ||
        litryn_line_compose_get(held->composition, &v) != LITRYN_OK || !v.paragraph_count ||
        v.paragraph_count != last_count(held))
    {
        return LITRYN_OK;
    }
    if (!takes->element_size)
    {
        TRY(litryn_vector_init(takes, b->result->allocator, sizeof(litryn_line_compose_take),
                               _Alignof(litryn_line_compose_take)));
    }
    TRY(b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN ? walked_takes(b, &v, takes)
                                                   : found_takes(b, held, &v, takes));
    if (!takes->length)
    {
        return LITRYN_OK;
    }
    /* Made with the store's allocator, as this build's is. */
    *out = (litryn_line_compose_reuse){.previous = held->composition,
                                       .takes = takes->data,
                                       .take_count = takes->length,
                                       .verify = b->request->reuse_verify};
    return LITRYN_OK;
}

void litryn_optimizer_reuse_justification(const litryn_optimizer_builder *b,
                                          litryn_justification_reuse *out)
{
    *out = (litryn_justification_reuse){0};
    const litryn_plan_generation *held = last_generation(b->request);
    if (!b->kept_takes.length || !held || !held->composition || !held->spacing)
    {
        return;
    }
    *out = (litryn_justification_reuse){
        .previous = held->spacing, .takes = b->kept_takes.data, .take_count = b->kept_takes.length};
}

void litryn_optimizer_reuse_expansion(const litryn_optimizer_builder *b,
                                      litryn_font_expansion_reuse *out)
{
    *out = (litryn_font_expansion_reuse){0};
    const litryn_plan_generation *held = last_generation(b->request);
    if (!b->kept_takes.length || !held || !held->composition || !held->spacing || !held->expansion)
    {
        return;
    }
    *out = (litryn_font_expansion_reuse){.previous = held->expansion,
                                         .takes = b->kept_takes.data,
                                         .take_count = b->kept_takes.length};
}

void litryn_optimizer_reuse_tracking(const litryn_optimizer_builder *b, litryn_tracking_reuse *out)
{
    *out = (litryn_tracking_reuse){0};
    const litryn_plan_generation *held = last_generation(b->request);
    if (!b->kept_takes.length || !held || !held->composition || !held->tracking)
    {
        return;
    }
    *out = (litryn_tracking_reuse){.previous = held->tracking,
                                   .takes = b->kept_takes.data,
                                   .take_count = b->kept_takes.length};
}

litryn_allocator litryn_optimizer_reuse_allocator(const litryn_optimizer_builder *b)
{
    return b->request->reuse ? b->request->reuse->allocator : b->result->allocator;
}

litryn_u64 litryn_optimizer_reuse_identity(const litryn_optimizer_builder *b, size_t paragraph)
{
    const reuse_plan *e = b->reuse_staging ? fresh_plan(b->reuse_staging, paragraph, NULL) : NULL;
    return e ? e->identity : 0;
}

void litryn_optimizer_reuse_rewind(litryn_optimizer_builder *b, size_t paragraph)
{
    if (b->reuse_staging)
    {
        litryn_plan_claims_rewind(&b->origin_claims, paragraph);
        litryn_plan_ranges_rewind(&b->reuse_staging->ranges, paragraph);
        plans_release(b->reuse_staging, paragraph); /* Probe work never rewinds. */
    }
}

static litryn_result plans_sequence(litryn_optimizer_builder *b, litryn_plan_generation *r);

litryn_result litryn_optimizer_reuse_seal(litryn_optimizer_builder *b)
{
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    litryn_plan_generation *r = b->reuse_staging;
    TRY(plans_sequence(b, r));
    TRY(litryn_optimizer_objects_keep(b, r));
    /* The composition joins the generation: its paragraphs are the sequence's. */
    if (b->result->composition)
    {
        litryn_line_compose_retain(b->result->composition);
        r->composition = b->result->composition;
    }
    /* No second directory of segments. The result and its chunks use the store's
     * allocator, and each input is held at least as long as its consumer. */
    litryn_justification_result *spacing = b->result->justification;
    if (r->composition && litryn_justification_keepable(spacing) &&
        litryn_justification_allocated_by(spacing, r->allocator))
    {
        litryn_justification_retain(spacing);
        r->spacing = spacing;
        litryn_font_expansion_result *expansion = b->result->expansion;
        if (litryn_font_expansion_keepable(expansion) &&
            litryn_font_expansion_allocated_by(expansion, r->allocator))
        {
            litryn_font_expansion_retain(expansion);
            r->expansion = expansion;
            litryn_tracking_result *tracking = b->result->tracking;
            if (litryn_tracking_keepable(tracking) &&
                litryn_tracking_allocated_by(tracking, r->allocator))
            {
                litryn_tracking_retain(tracking);
                r->tracking = tracking;
            }
        }
    }
    return LITRYN_OK;
}

/* The build saves to the other of its two generations, the text's and the bodies', each with what
 * its plans claimed. */
static void change_generation(litryn_optimizer_builder *b)
{
    litryn_plan_generation *plans = b->reuse_staging;
    b->reuse_staging = b->reuse_bodies;
    b->reuse_bodies = plans;
    const litryn_vector claims = b->origin_claims;
    b->origin_claims = b->body_claims;
    b->body_claims = claims;
    b->bodies_alone = !b->bodies_alone;
}

litryn_result litryn_optimizer_reuse_bodies(litryn_optimizer_builder *b, size_t first)
{
    litryn_plan_generation *own = b->reuse_staging;
    if (!own)
    {
        return LITRYN_OK;
    }
    if (!b->reuse_bodies)
    {
        TRY(generation_create(own->allocator, &b->reuse_bodies));
        b->reuse_bodies->skipped = b->notes_from;
    }
    /* Those between, which are not composed, have the last generation's plans. */
    litryn_plan_generation *bodies = b->reuse_bodies;
    const size_t at = staged_count(bodies);
    if (first < at)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(first > at ? litryn_plan_ranges_take(&bodies->ranges, at, first - at) : LITRYN_OK);
    change_generation(b);
    return LITRYN_OK;
}

void litryn_optimizer_reuse_bodies_end(litryn_optimizer_builder *b)
{
    if (b->bodies_alone)
    {
        change_generation(b);
    }
}

void litryn_optimizer_reuse_finish(litryn_optimizer_builder *b, bool success)
{
    /* Return old origins before either committing or discarding the trial. */
    litryn_plan_claims_rewind(&b->origin_claims, 0);
    litryn_plan_claims_rewind(&b->body_claims, 0);
    litryn_vector_destroy(&b->origin_claims);
    litryn_vector_destroy(&b->body_claims);
    litryn_vector_destroy(&b->reuse_offsets);
    b->reuse_keep = false;
    litryn_optimizer_reuse_bodies_end(b);
    generation_drop(b->reuse_bodies);
    b->reuse_bodies = NULL;
    litryn_plan_generation *made = b->reuse_staging;
    if (made && success)
    {
        made->notes = b->notes;
        b->notes = NULL;
        made->bands = litryn_optimizer_bands_held(b->result->bands);
        (void)plans_sequence(b, made); /* Without one, the next edit is placed whole. */
        if (made->begins && !b->result->starts)
        {
            litryn_driver_sequence_hold(made->begins);
            b->result->starts = made->begins;
        }
        /* What only its staging needed. */
        entries_release(made);
        litryn_vector_destroy(&made->keys);
        litryn_vector_destroy(&made->entries);
        litryn_vector_destroy(&made->starts);
        litryn_plan_generation *last = b->request->reuse->last.plans;
        b->request->reuse->last.plans = made;
        made = last;
    }
    generation_drop(made);
    b->reuse_staging = NULL;
}

size_t litryn_optimizer_reuse_texts(const litryn_optimizer_builder *b)
{
    const litryn_plan_generation *was = last_generation(b->request);
    return b->reuse_was - (was && was->notes ? was->notes->paragraphs : 0);
}

void litryn_optimizer_reuse_read(litryn_optimizer_builder *b)
{
    litryn_plan_generation *r = b->reuse_staging;
    if (r && b->reached > b->cursor.region && b->reached - b->cursor.region > r->reads_on)
    {
        r->reads_on = b->reached - b->cursor.region;
    }
    b->reached = b->cursor.region;
}

litryn_result litryn_optimizer_plan_chunk(litryn_driver_build *build, const reuse_plan *e)
{
    const litryn_paragraph_optimizer_paragraph *p = &e->body->paragraph;
    const size_t count[LITRYN_DRIVER_SPACES] = {[LITRYN_PLAN_LINES] = plan_lines(e),
                                                [LITRYN_PLAN_NOTES] = e->notes,
                                                [LITRYN_PLAN_HYPHENS] = p->automatic_hyphens,
                                                [LITRYN_PLAN_BEYOND] = p->beyond_tolerance != 0};
    TRY(litryn_driver_build_chunk(build, 0, count, NULL));
    const litryn_u64 flags = (p->overflow ? LITRYN_PLAN_HAS_OVERFLOW : 0) |
                             (p->beyond_tolerance ? LITRYN_PLAN_HAS_BEYOND : 0) |
                             (e->row && e->row->opens ? LITRYN_PLAN_OPENS_TABLE : 0) |
                             (e->row && e->row->ends ? LITRYN_PLAN_ENDS_TABLE : 0) |
                             (p->gave ? LITRYN_PLAN_GAVE : 0);
    TRY(flags ? litryn_driver_build_flags(build, flags) : LITRYN_OK);
    return litryn_driver_build_record(build, e);
}

/* The staged plans as a generation, unless the walk made it: a chunk for every paragraph, and
 * where each starts. A band's first paragraph and a table's below its space above start elsewhere
 * than where the one before them ended. */
static litryn_result plans_sequence(litryn_optimizer_builder *b, litryn_plan_generation *r)
{
    const size_t now = b->text.paragraph_count;
    if (r->plans || staged_count(r) != now || r->ranges.held)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_start_runs begins;
    TRY(litryn_paragraph_start_runs_init(&begins, r->allocator));
    litryn_driver_build build;
    TRY(litryn_driver_build_init_records(&build, r->allocator, 0, NULL, &plan_records, NULL));
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < now; ++i)
    {
        litryn_optimizer_cursor start = {0};
        const reuse_plan *e = fresh_plan(r, i, &start);
        const litryn_optimizer_cursor end = plan_end(e, &start);
        s = e ? litryn_paragraph_start_note(&begins, i, &start, &end, litryn_optimizer_move(b, i))
              : LITRYN_ERROR_INVALID_ARGUMENT; /* Every paragraph has a plan by now. */
        s = s == LITRYN_OK ? litryn_optimizer_plan_chunk(&build, e) : s;
    }
    litryn_driver_sequence *plans = NULL;
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, &plans) : s;
    s = s == LITRYN_OK ? litryn_paragraph_starts_build(r->allocator, &begins, now, &r->begins) : s;
    if (s == LITRYN_OK)
    {
        r->plans = plans;
        plans = NULL;
    }
    litryn_driver_sequence_drop(plans);
    litryn_driver_build_destroy(&build);
    litryn_vector_destroy(&begins.runs);
    return s;
}

/* Whether two plans have one key. That of a paragraph set beside what its lines met names every
 * region from its start on, and one held keeps the key it was made with, whatever has changed
 * since past the regions it read: of it only the paragraph's own part is compared. */
static bool same_key(const reuse_plan *x, const reuse_plan *y)
{
    const size_t length = x->free ? x->body->length : x->body->search_at;
    return x->free == y->free && (y->free ? y->body->length : y->body->search_at) == length &&
           !memcmp(plan_key(x), plan_key(y), length) && same_text(x, y);
}

static bool same_exits(const size_t *x, size_t xs, const size_t *y, size_t ys)
{
    return xs == ys && (!xs || !memcmp(x, y, xs * sizeof(*x)));
}

static bool same_row(const litryn_optimizer_row *x, const litryn_optimizer_row *y)
{
    return x && y ? x->down == y->down && x->closes == y->closes && x->foot == y->foot &&
                        x->reserved == y->reserved &&
                        litryn_optimizer_same_cursor(&x->next, &y->next) && x->opens == y->opens &&
                        x->ends == y->ends && x->header == y->header && x->reserve == y->reserve &&
                        x->went == y->went &&
                        same_exits(x->exits, x->exit_count, y->exits, y->exit_count)
                  : x == y;
}

bool litryn_optimizer_plans_equal(const litryn_optimizer_builder *b, const reuse_plan *x,
                                  const reuse_plan *y)
{
    if (!x || !y || x->floor != y->floor || !litryn_optimizer_same_cut(&x->cut, &y->cut) ||
        x->next != y->next || !litryn_optimizer_same_across(&x->across, &y->across) ||
        !same_row(x->row, y->row) || x->body->barred != y->body->barred || !same_key(x, y) ||
        !same_digits(x, y) || !litryn_optimizer_same_cursor(&x->step, &y->step) ||
        !same_exits(x->exits, x->exit_count, y->exits, y->exit_count))
    {
        return false;
    }
    if (plan_lines(x) != plan_lines(y))
    {
        return false;
    }
    for (size_t i = 0; i < plan_lines(x); ++i)
    {
        const litryn_optimizer_plan_line *l = plan_line(x, i);
        if (!same_line(b, &l->value, &l->expansion, &l->tracking, plan_line(y, i)))
        {
            return false;
        }
    }
    return true;
}

static const reuse_plan *last_plan(const litryn_optimizer_builder *b, size_t plan)
{
    const litryn_plan_generation *r = last_generation(b->request);
    return r && plan < last_count(r) ? last_at(r, plan) : NULL;
}

const litryn_optimizer_plan_line *
litryn_optimizer_reuse_plan_lines(const litryn_optimizer_builder *b, size_t plan, size_t *count)
{
    const reuse_plan *e = last_plan(b, plan);
    *count = e ? plan_lines(e) : 0;
    return *count ? plan_line(e, 0) : NULL;
}

/* The kept record of plan `plan` of the store's last generation, or NULL. */
static const litryn_optimizer_record *plan_record(const litryn_optimizer_builder *b, size_t plan)
{
    const reuse_plan *e = last_plan(b, plan);
    return e ? e->body->record : NULL;
}

static void earlier_places(const litryn_optimizer_builder *b, size_t pi, size_t places[2])
{
    /* Without the shaping's runs, as one edit makes them: a paragraph is the last generation's at
     * its place from the start or, past the edit, from the end. */
    const size_t paragraphs = b->text.paragraph_count;
    const size_t had = last_count(store_generation(b->request));
    size_t first = pi;
    size_t last =
        pi + had >= paragraphs && pi + had - paragraphs < had ? pi + had - paragraphs : SIZE_MAX;
    if (b->reuse_keep && pi < paragraphs)
    {
        size_t run = 0;
        const size_t from = litryn_edit_index_last(&b->reuse_changes, pi, &run);
        if (from != SIZE_MAX)
        {
            first = last = from;
        }
        else
        {
            /* Match a changed paragraph to the replaced run from each end. */
            const litryn_edit_range *c = &b->reuse_changes.range[run];
            const size_t length = c->end - c->start;
            const size_t offset = pi - (c->start + b->reuse_changes.moved[run]);
            const size_t back = c->length - 1 - offset;
            first = length ? c->start + (offset < length ? offset : length - 1) : SIZE_MAX;
            last = length ? (back < length ? c->end - 1 - back : c->start) : SIZE_MAX;
        }
    }
    places[0] = first;
    places[1] = last;
}

void litryn_optimizer_reuse_records(const litryn_optimizer_builder *b, size_t pi,
                                    const litryn_optimizer_record **head, size_t *head_plan,
                                    const litryn_optimizer_record **tail, size_t *tail_plan)
{
    size_t places[2] = {SIZE_MAX, SIZE_MAX};
    if (b->reuse_lends[0])
    {
        /* A record is taken only where its text and context say so (litryn_optimizer_record_find).
         */
        earlier_places(b, pi, places);
    }
    *head = plan_record(b, places[0]);
    *head_plan = *head ? places[0] : SIZE_MAX;
    *tail = plan_record(b, places[1]);
    *tail_plan = *tail ? places[1] : SIZE_MAX;
}

/* The numbers of a paragraph's text (litryn_paragraph_number), read in order from its start on: the
 * row of its key being read and that row's first byte, the number read next in it, and where its
 * digits begin. */
typedef struct key_numbers
{
    const litryn_paragraph_result *key;
    size_t row, first, next, digits;
} key_numbers;

/* The first number still to read that ends past byte `from`: its first byte (SIZE_MAX for none),
 * its length and its digits. */
static size_t number_past(key_numbers *r, size_t from, size_t *length, const unsigned char **digits)
{
    for (; r->row < r->key->held; ++r->row)
    {
        const litryn_key_text *t = litryn_paragraph_key_text(r->key, r->row);
        const litryn_paragraph_number *n = litryn_key_text_numbers(t);
        for (; r->next < t->number_count; r->digits += n[r->next++].length)
        {
            const size_t start = r->first + n[r->next].start;
            if (start + n[r->next].length > from)
            {
                *length = n[r->next].length;
                *digits = litryn_key_text_digits(t) + r->digits;
                return start;
            }
        }
        r->first += t->text;
        r->next = 0;
        r->digits = 0;
    }
    return SIZE_MAX;
}

/* Whether a line, `now` of the paragraph that starts at byte `start`, holds the digits `was` of its
 * earlier plan did: one that holds others is not that line. The two may break alike and differ: an
 * equal key holds no digits, and a plan taken with others keeps the search of its first text, where
 * a line is found again. The lines are asked for in their order. */
static bool same_numbers(key_numbers *numbers, key_numbers *earlier, size_t start,
                         const litryn_line_plan_line *now, const litryn_line_plan_line *was)
{
    const size_t first = now->logical_start - start;
    const size_t end = now->consumed_boundary - start;
    bool same = true;
    for (size_t at = first; numbers->key != earlier->key && same && at < end;)
    {
        size_t length = 0;
        size_t others = 0;
        const unsigned char *a = NULL;
        const unsigned char *z = NULL;
        const size_t n = number_past(numbers, at, &length, &a);
        if (n >= end)
        {
            break;
        }
        same = number_past(earlier, was->logical_start + (at - first), &others, &z) ==
                   n - first + was->logical_start &&
               a && z && others == length && !memcmp(a, z, length);
        at = n + length;
    }
    return same;
}

/* Whether line `now` of paragraph pi (its expansion and tracking `x` and `t`) is the held line
 * `was`, moved: the same breaks, measure, height and every value composition set it with (its
 * demerits, which read the line before it, set nothing). */
static bool same_line(const litryn_optimizer_builder *b, const litryn_paragraph_optimizer_line *now,
                      const litryn_paragraph_expansion_line *x,
                      const litryn_paragraph_tracking_line *t,
                      const litryn_optimizer_plan_line *was)
{
    const litryn_line_plan_line *n = &now->selected;
    const litryn_line_plan_line *w = &was->value.selected;
    const litryn_paragraph_optimizer_line *v = &was->value;
    if (n->visible_end - n->logical_start != w->visible_end - w->logical_start ||
        n->consumed_boundary - n->logical_start != w->consumed_boundary - w->logical_start ||
        n->end != w->end || n->source != w->source || n->continuation != w->continuation ||
        n->measure != w->measure || now->fitness != v->fitness || now->tolerance != v->tolerance ||
        now->badness != v->badness || now->break_penalty != v->break_penalty ||
        now->overflow != v->overflow || now->final_advance != v->final_advance ||
        now->natural_advance != v->natural_advance ||
        now->effective_natural_advance != v->effective_natural_advance ||
        now->stretch != v->stretch || now->shrink != v->shrink ||
        now->suppression != v->suppression || now->residual != v->residual ||
        now->discretionary != v->discretionary || now->fitting_target != v->fitting_target ||
        now->optical_left != v->optical_left || now->optical_right != v->optical_right ||
        now->optically_fitted != v->optically_fitted ||
        now->optical_justify != v->optical_justify || now->flow.above != v->flow.above ||
        now->flow.below != v->flow.below || now->flow.ascent != v->flow.ascent ||
        now->flow.leading != v->flow.leading)
    {
        return false;
    }
    if (b->request->expansion_policy &&
        (!x || x->stretch != was->expansion.stretch || x->shrink != was->expansion.shrink ||
         x->applied != was->expansion.applied || x->post_residual != was->expansion.post_residual ||
         x->badness != was->expansion.badness || x->demerits != was->expansion.demerits))
    {
        return false;
    }
    return !b->request->tracking_policy ||
           (t && t->stretch == was->tracking.stretch && t->shrink == was->tracking.shrink &&
            t->applied == was->tracking.applied &&
            t->post_residual == was->tracking.post_residual &&
            t->badness == was->tracking.badness && t->demerits == was->tracking.demerits);
}

litryn_result litryn_optimizer_reuse_origins(litryn_optimizer_builder *b, size_t pi,
                                             const litryn_paragraph_optimizer_paragraph *p,
                                             bool replayed)
{
    if (!p->line_count)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_line *lines =
        (litryn_paragraph_optimizer_line *)b->result->lines.data +
        litryn_optimizer_active_index(b->result, p->first_line);
    const size_t count = p->line_count;
    const size_t slot = litryn_optimizer_active_index(b->result, p->first_line);
    const litryn_paragraph_expansion_line *xs =
        b->request->expansion_policy
            ? (const litryn_paragraph_expansion_line *)b->result->expansion_lines.data + slot
            : NULL;
    const litryn_paragraph_tracking_line *ts =
        b->request->tracking_policy
            ? (const litryn_paragraph_tracking_line *)b->result->tracking_lines.data + slot
            : NULL;
    for (size_t i = 0; i < count; ++i)
    {
        lines[i].origin = (litryn_line_origin){0};
    }
    if (replayed)
    {
        /* Its plan keeps the replayed one's identity and origins where it selects its lines
         * (litryn_optimizer_reuse_save). */
        return LITRYN_OK;
    }
    /* For each run of its path the lines of a plan it keeps (litryn_optimizer_resume_found): they
     * keep their origins only where it may hold them, else are known as them. */
    const litryn_optimizer_found *found = b->found.data;
    const litryn_typesetting_paragraph text = litryn_typesetting_paragraph_at(&b->text, pi);
    key_numbers numbers = {0};
    key_numbers earlier = {0}; /* Of plan `read`. */
    size_t read = SIZE_MAX;
    for (size_t r = 0; r < b->found.length; ++r)
    {
        const reuse_plan *from = last_plan(b, found[r].plan);
        const size_t i = found[r].before;
        const size_t j = found[r].line;
        const size_t run = found[r].count;
        if (!from)
        {
            continue;
        }
        if (j >= plan_lines(from) || run > plan_lines(from) - j || i > count || run > count - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (read != found[r].plan)
        {
            read = found[r].plan;
            numbers.key = text.results[LITRYN_PARAGRAPH_KEY];
            earlier = (key_numbers){.key = from->text};
        }
        bool held;
        TRY(may_hold(b, last_generation(b->request), found[r].plan, pi, from->origins, j, j + run,
                     &held));
        for (size_t k = 0; k < run; ++k)
        {
            /* Those set as the plan has them are not compared. */
            const bool taken = found[r].kept && !b->request->reuse_verify;
            b->report.counted.compared += !taken;
            if (taken || same_line(b, &lines[i + k], xs ? &xs[i + k] : NULL, ts ? &ts[i + k] : NULL,
                                   plan_line(from, j + k)))
            {
                const litryn_line_origin o =
                    same_numbers(&numbers, &earlier, text.logical_start, &lines[i + k].selected,
                                 &plan_line(from, j + k)->value.selected)
                        ? litryn_optimizer_plan_origin(from, j + k)
                        : (litryn_line_origin){0};
                lines[i + k].origin = held ? o
                                           : (litryn_line_origin){.kept_making = o.making,
                                                                  .kept_index = o.index,
                                                                  .kept_lines = o.lines};
            }
            else if (b->request->reuse_verify)
            {
                /* The search found it kept: its proof failed. */
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return make_origins(b, lines, count);
}

/* Lines' origins as found (zero making where none): a stretch of one making's consecutive lines
 * kept only in whole runs of its making, the rest taking one new making from the request's ids. */
static litryn_result make_origins(litryn_optimizer_builder *b,
                                  litryn_paragraph_optimizer_line *lines, size_t count)
{
    /* A making's lines are kept in whole runs: the lines of a run only partly kept, at either
     * end of a stretch of one making's consecutive lines, are made again. */
    for (size_t i = 0; i < count;)
    {
        const litryn_line_origin o = lines[i].origin;
        size_t end = i + 1;
        while (end < count && o.making && lines[end].origin.making == o.making &&
               lines[end].origin.index == o.index + (end - i))
        {
            ++end;
        }
        if (o.making)
        {
            /* Kept: the whole runs of its making within [o.index, o.index + end - i). */
            const litryn_u32 top = o.index + (litryn_u32)(end - i);
            litryn_u32 first = 0;
            litryn_u32 run_end = 0;
            litryn_u32 keep_from = top;
            litryn_u32 keep_to = top;
            if (o.lines && top <= o.lines)
            {
                litryn_line_origin_run(o.lines, o.index, &first, &run_end);
                keep_from = first == o.index ? o.index : run_end;
                litryn_line_origin_run(o.lines, top - 1, &first, &run_end);
                keep_to = run_end == top ? top : first;
            }
            for (size_t k = i; k < end; ++k)
            {
                const litryn_u32 at = o.index + (litryn_u32)(k - i);
                if (at < keep_from || at >= keep_to)
                {
                    /* Equal to the line it was: made again, known as that line. */
                    lines[k].origin = (litryn_line_origin){
                        .kept_making = o.making, .kept_index = at, .kept_lines = o.lines};
                }
            }
        }
        i = end;
    }
    size_t made = 0;
    for (size_t i = 0; i < count; ++i)
    {
        made += !lines[i].origin.making;
    }
    litryn_u64 making = 0;
    if (made && made <= UINT32_MAX)
    {
        /* A number for each of its runs (litryn_line_origin). */
        TRY(litryn_record_ids_take(b->request->ids,
                                   (made + LITRYN_RUN_LINES - 1) / LITRYN_RUN_LINES, &making));
    }
    for (size_t i = 0, k = 0; i < count && making; ++i)
    {
        if (!lines[i].origin.making)
        {
            lines[i].origin.making = making;
            lines[i].origin.index = (litryn_u32)k++;
            lines[i].origin.lines = (litryn_u32)made;
        }
    }
    return LITRYN_OK;
}

/* Whether the last generation's plan at i, which a paragraph of this build owns (the paragraph the
 * shaping kept from it), is another's than paragraph pi's. */
static bool owned_apart(const litryn_optimizer_builder *b, size_t i, size_t pi)
{
    if (!b->reuse_keep || i >= b->reuse_was)
    {
        return false;
    }
    size_t now = 0;
    return litryn_edit_index_side(&b->reuse_changes, i, &now) != LITRYN_EDIT_INSIDE && now != pi;
}

/* Whether paragraph pi holds origins `o`, those of plan i of `in`, for lines [first, end) of it:
 * its own as it was composed alone, or its store's last generation's, owned by no other paragraph
 * of this build and those lines claimed by none of its paragraphs yet. A plan the partner made is
 * no plan of this store's (its runs are the partner's). */
static litryn_result may_hold(litryn_optimizer_builder *b, const litryn_plan_generation *in,
                              size_t i, size_t pi, reuse_origins *o, size_t first, size_t end,
                              bool *held)
{
    *held = o && in == b->reuse_bodies;
    if (!o || *held || in != last_generation(b->request) || owned_apart(b, i, pi))
    {
        return LITRYN_OK;
    }
    return litryn_plan_claim_take(&b->origin_claims, &o->held, pi, first, end, held);
}

/* The line origins of paragraph pi, just restored from plan x (at i in `in`) and showing
 * `identity`: x's, given in *taken for its plan to hold, where it shows x's identity and may hold
 * them; else a making of its own (*fresh), its plan's to save; neither where x's lines have none.
 * Only the same occurrence can keep a reference to the old line (kept_making) in a walk. */
static litryn_result take_origins(litryn_optimizer_builder *b, litryn_u64 identity,
                                  const reuse_plan *x, const litryn_plan_generation *in, size_t i,
                                  size_t pi, reuse_origins **taken, bool *fresh)
{
    *taken = NULL;
    *fresh = false;
    /* The plan that supplies a placement can be the partner's: an equal composition at this
     * occurrence keeps its own origins, subject to the same single claim. A note's body has the
     * ones its plan was given when it was composed alone, which claimed them. */
    const litryn_plan_generation *store = last_generation(b->request);
    if (in != store && in != b->reuse_bodies && b->reuse_keep && identity)
    {
        const size_t last = litryn_edit_index_last(&b->reuse_changes, pi, NULL);
        if (last != SIZE_MAX)
        {
            const reuse_plan *prior = read_plan(b, store, last);
            if (prior && prior->origins && prior->identity == identity &&
                plan_lines(prior) == plan_lines(x))
            {
                x = prior;
                in = store;
                i = last;
            }
        }
    }
    if (!x->origins)
    {
        return LITRYN_OK;
    }
    const bool own = own_lines(b, in, i, pi);
    bool held = false;
    if (own && identity == x->identity)
    {
        TRY(may_hold(b, in, i, pi, x->origins, 0, plan_lines(x), &held));
    }
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
        b->result->paragraphs.length - 1;
    const size_t count = p->line_count;
    litryn_paragraph_optimizer_line *lines =
        (litryn_paragraph_optimizer_line *)b->result->lines.data +
        litryn_optimizer_active_index(b->result, p->first_line);
    /* Its origins, segment by segment. */
    for (size_t g = 0; x->origins && g < x->origins->count; ++g)
    {
        const reuse_segment *segment = &x->origins->segments[g];
        for (size_t k = 0; k < segment->count && segment->line + k < count; ++k)
        {
            litryn_line_origin o = own ? segment->origin : (litryn_line_origin){0};
            o.index += o.making ? (litryn_u32)k : 0;
            o.kept_index += o.kept_making ? (litryn_u32)k : 0;
            lines[segment->line + k].origin = held ? o
                                                   : (litryn_line_origin){.kept_making = o.making,
                                                                          .kept_index = o.index,
                                                                          .kept_lines = o.lines};
        }
    }
    if (held)
    {
        *taken = x->origins;
        return LITRYN_OK;
    }
    const litryn_typesetting_paragraph text = litryn_typesetting_paragraph_at(&b->text, pi);
    key_numbers numbers = {.key = text.results[LITRYN_PARAGRAPH_KEY]};
    key_numbers earlier = {.key = x->text};
    for (size_t k = 0; k < count && k < plan_lines(x); ++k)
    {
        if (!same_numbers(&numbers, &earlier, text.logical_start, &lines[k].selected,
                          &plan_line(x, k)->value.selected))
        {
            lines[k].origin = (litryn_line_origin){0};
        }
    }
    *fresh = true;
    return make_origins(b, lines, p->line_count);
}

/* Whether line origin y follows x in one segment (reuse_segment). */
static bool follows(litryn_line_origin x, litryn_line_origin y)
{
    if (y.making != x.making || y.lines != x.lines || y.kept_making != x.kept_making ||
        y.kept_lines != x.kept_lines || (x.kept_making && y.kept_index != x.kept_index + 1))
    {
        return false;
    }
    if (!x.making)
    {
        return true;
    }
    return y.index == x.index + 1 && litryn_line_origin_run_id(y) == litryn_line_origin_run_id(x);
}

/* Plan e's origins: its lines', as segments. */
static litryn_result origins_save(litryn_optimizer_builder *b, reuse_plan *e,
                                  const litryn_paragraph_optimizer_line *lines, size_t count)
{
    litryn_plan_generation *r = b->reuse_staging;
    size_t segments = 0;
    for (size_t i = 0; i < count; ++i)
    {
        segments += !i || !follows(lines[i - 1].origin, lines[i].origin);
    }
    if (segments > (SIZE_MAX - sizeof(reuse_origins)) / sizeof(reuse_segment))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    reuse_origins *o = NULL;
    TRY(litryn_allocate(r->allocator, sizeof(*o) + segments * sizeof(reuse_segment),
                        _Alignof(reuse_origins), (void **)&o));
    *o = (reuse_origins){.allocator = r->allocator, .references = 1, .count = segments};
    for (size_t i = 0, g = 0; i < count; ++i)
    {
        if (!i || !follows(lines[i - 1].origin, lines[i].origin))
        {
            o->segments[g++] = (reuse_segment){.origin = lines[i].origin, .line = i};
        }
        ++o->segments[g - 1].count;
    }
    origins_release(e->origins);
    e->origins = o;
    return LITRYN_OK;
}
