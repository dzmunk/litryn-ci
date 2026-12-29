#include "hash_slot.h"
#include "paragraph_key.h"
#include "paragraph_reuse_internal.h"
#include "paragraph_score.h"
#include <string.h>

/* One previous successful search and one staged replacement, never an archive.
 * Keys are exact native values, not C struct bytes (padding is not identity).
 * This private store is opt-in: the caller additionally certifies immutable
 * callback semantics with an explicit environment identity. */
/* A store's default bounds per generation: none (DEVELOPMENT "No artificial limits"). A store that
 * saturated searched every later paragraph again on every keystroke; memory bounds what a document
 * can use. Callers may still create a bounded store. */
#define KEY_CAP SIZE_MAX
#define ENTRY_CAP SIZE_MAX
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Its numbers' digits, in order (litryn_paragraph_numbers). */
static const unsigned char *plan_digits(const reuse_plan *e)
{
    return e->tail + e->inputs_length;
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
            litryn_line_origin x = g->origin;
            x.index += x.making ? (litryn_u32)(i - g->line) : 0;
            x.kept_index += x.kept_making ? (litryn_u32)(i - g->line) : 0;
            return x;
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
static litryn_result generation_create(litryn_allocator a, size_t key_cap, size_t entry_cap,
                                       litryn_plan_generation **out)
{
    litryn_plan_generation *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_plan_generation), (void **)&r));
    *r = (litryn_plan_generation){
        .allocator = a, .references = 1, .key_cap = key_cap, .entry_cap = entry_cap};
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
        s = litryn_vector_init(&r->floors, a, sizeof(reuse_floor), _Alignof(reuse_floor));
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
        litryn_optimizer_resume_let_go(x->resume);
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
            litryn_deallocate(e->allocator, e->row, sizeof(*e->row),
                              _Alignof(litryn_optimizer_row));
        }
        origins_release(e->origins);
        body_release(e->body);
        litryn_deallocate(e->allocator, e, sizeof(*e) + e->inputs_length + e->digits_length,
                          _Alignof(reuse_plan));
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

static litryn_u64 append_hash(litryn_u64 hash, const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        hash ^= data[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

/* A plan is found by its key. */
static bool plan_hash(void *user, const void *record, size_t i, litryn_u64 *hash)
{
    (void)user;
    const reuse_plan *e = record;
    if (i || !e->ready || !e->body->length)
    {
        return false;
    }
    *hash = e->body->hash;
    return true;
}

static size_t record_charge(void *user, const void *record)
{
    (void)user;
    return plan_bytes(record);
}

static const litryn_driver_records plan_records = {.hold = plan_hold,
                                                   .drop = plan_drop,
                                                   .key = plan_hash,
                                                   .charge = record_charge};

/* Return the discarded fresh plans' quota: none is held from `from` on. */
static void plans_release(litryn_plan_generation *r, size_t from)
{
    r->skipped = from < r->skipped ? from : r->skipped;
    const size_t fresh =
        from > r->skipped + r->ranges.held ? from - r->skipped - r->ranges.held : 0;
    reuse_plan **es = r->entries.data;
    while (r->entries.length > fresh)
    {
        reuse_plan *e = es[--r->entries.length];
        if (e)
        {
            r->key_bytes -= plan_bytes(e);
            r->line_total -= e->ready ? plan_lines(e) : 0;
        }
        plan_release(e);
    }
    r->starts.length = r->entries.length;
}

void litryn_optimizer_reuse_clear(litryn_optimizer_builder *b)
{
    litryn_plan_generation *r = b->reuse_staging;
    litryn_plan_claims_rewind(&b->origin_claims, 0);
    litryn_plan_ranges_rewind(&r->ranges, 0);
    plans_release(r, 0);
    r->key_bytes = r->line_total = 0;
}

/* At seal the sequence owns the plans and their quota stays charged. */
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
    litryn_font_expansion_destroy(r->expansion);
    litryn_justification_destroy(r->spacing);
    litryn_line_compose_destroy(r->composition);
    litryn_optimizer_region_store_destroy(&r->regions);
    litryn_vector_destroy(&r->floors);
    litryn_vector_destroy(&r->objects);
    litryn_vector_destroy(&r->blocks);
    litryn_vector_destroy(&r->owners);
    litryn_note_measurements_drop(r->notes);
    entries_release(r);
    litryn_vector_destroy(&r->keys);
    litryn_vector_destroy(&r->entries);
    litryn_vector_destroy(&r->starts);
    litryn_driver_sequence_drop(r->plans);
    litryn_driver_sequence_drop(r->begins);
    litryn_driver_sequence_drop(r->areas);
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
    return litryn_paragraph_reuse_create_bounded(a, KEY_CAP, ENTRY_CAP, out);
}

litryn_result litryn_paragraph_reuse_create_bounded(litryn_allocator a, size_t key_bytes,
                                                    size_t entries, litryn_paragraph_reuse **out)
{
    if (!out || !litryn_allocator_is_valid(a) || !key_bytes || !entries)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_reuse *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_paragraph_reuse), (void **)&r));
    *r = (litryn_paragraph_reuse){
        .allocator = a, .references = 1, .key_cap = key_bytes, .entry_cap = entries};
    litryn_result s =
        litryn_allocate(a, sizeof(reuse_numbers), _Alignof(reuse_numbers), (void **)&r->numbers);
    if (s == LITRYN_OK)
    {
        *r->numbers = (reuse_numbers){.allocator = a, .references = 1};
        s = generation_create(a, key_bytes, entries, &r->last.plans);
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
                                  .key_cap = from->key_cap,
                                  .entry_cap = from->entry_cap,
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

bool litryn_paragraph_reuse_holds(const litryn_paragraph_reuse *r)
{
    return r && (last_count(r->last.plans) || r->partner);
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
    return b->reuse_staging && !b->reuse_staging->saturated;
}

bool litryn_optimizer_reuse_context(const litryn_optimizer_builder *b, const unsigned char **bytes,
                                    size_t *length, const unsigned char **policy,
                                    size_t *policy_length, litryn_paragraph_key_items *items)
{
    const litryn_plan_generation *r = b->reuse_staging;
    const reuse_plan *e =
        r && !r->saturated && staged_count(r) ? fresh_plan(r, staged_count(r) - 1, NULL) : NULL;
    if (!e || !e->body->length)
    {
        return false;
    }
    *bytes = plan_key(e);
    *length = e->body->search_at;
    const litryn_paragraph_key_layout layout = e->body->layout;
    *policy = *bytes + e->body->input_at;
    *policy_length = layout.policy;
    *items = litryn_paragraph_key_items_of(*policy, layout);
    return true;
}

static litryn_result bytes(litryn_vector *v, size_t cap, const void *data, size_t n)
{
    if (n > cap - v->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_vector_append(v, data, n);
}

#define N(value) \
    TRY(litryn_paragraph_key_number(v, key_room(b->reuse_staging), (litryn_u64)(value)))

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

static litryn_result key_candidates(litryn_optimizer_builder *b, size_t start);

/* The notes marked in paragraph pi: how many, from the `*first`th of all. */
static size_t marked_notes(const litryn_optimizer_builder *b, size_t pi, size_t *first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    *first = 0;
    if (!f || !f->note_count)
    {
        return 0;
    }
    const litryn_linebreak_paragraph lp = litryn_linebreak_paragraph_at(&b->breaks, pi);
    *first = litryn_optimizer_note_lower_bound(f, lp.logical_start);
    /* The difference is safe from the lower bound onward, including for an empty paragraph. */
    size_t past = *first;
    while (past < f->note_count && f->note_marks[past] - lp.logical_start < lp.logical_length)
    {
        ++past;
    }
    return past - *first;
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
    N(f->note_count && f->note_bodies[pi] != 0);
    N(notes); /* Only this paragraph's. */
    for (size_t k = first; k < first + notes; ++k)
    {
        const size_t *firsts = b->notes->first.data;
        if (b->notes->first.length <= k + 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Marks are the text's. */
        }
        N(f->note_marks[k] - litryn_linebreak_paragraph_at(&b->breaks, pi).logical_start);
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
    N(f->note_count && f->note_bodies[pi] ? f->note_measure : 0);
    return LITRYN_OK;
}

/* Paragraph pi's numbers (litryn_paragraph_numbers) in b->reuse_numbers and their digits in
 * b->reuse_digits: none where a fitting policy reads line edges that this build cannot ask about
 * one cluster (litryn_paragraph_interactive_options.fitting_intrinsic). */
static litryn_result numbers_of(litryn_optimizer_builder *b, size_t pi)
{
    if (!b->reuse_numbers.element_size)
    {
        TRY(litryn_vector_init(&b->reuse_numbers, b->reuse_staging->allocator,
                               sizeof(litryn_paragraph_number), _Alignof(litryn_paragraph_number)));
        TRY(litryn_vector_init(&b->reuse_digits, b->reuse_staging->allocator, 1, 1));
    }
    litryn_vector_clear(&b->reuse_numbers);
    litryn_vector_clear(&b->reuse_digits);
    if (b->request->fitting && !b->options.fitting_intrinsic)
    {
        return LITRYN_OK;
    }
    TRY(litryn_paragraph_numbers(b->request->linebreak, pi, &b->reuse_text, &b->reuse_numbers));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    const litryn_paragraph_number *ns = b->reuse_numbers.data;
    for (size_t i = 0; i < b->reuse_numbers.length; ++i)
    {
        TRY(litryn_vector_append(
            &b->reuse_digits,
            litryn_text_bytes_at(&items, &b->reuse_text, ns[i].logical_start, ns[i].logical_length),
            ns[i].logical_length));
    }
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

/* What each number's first cluster hangs by at a line's left edge and its last at the right, which
 * the key holds in place of their digits and glyphs (TEXT_COMPOSITION "Generated numbers"): a
 * number's digits read left to right in a line of either direction, so it meets a line's left
 * edge with its first and its right with its last. The fitting policy reads an edge cluster's
 * digit and glyph only for the share of the cluster's advance it hangs by; everything else it
 * reads the key holds. Asked at an advance of 2^40, its answer names each share exactly, and asked
 * of two clusters (other affinities) it caps neither by the other: the cap of a line's only
 * cluster is a function of both. */
static litryn_result number_edges(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    if (!b->request->fitting || !b->reuse_numbers.length)
    {
        return LITRYN_OK;
    }
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    const litryn_layout_unit natural = (litryn_layout_unit)1 << 40;
    const litryn_paragraph_number *ns = b->reuse_numbers.data;
    for (size_t i = 0; i < b->reuse_numbers.length; ++i)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, ns[i].run);
        const litryn_typesetting_run_view *r = &r_at;
        const litryn_fitting_intrinsic_request q = {
            .paragraph = pi,
            .linebreak = b->request->linebreak,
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

/* The paragraph's search settings: its own where the request gives them by paragraph
 * (settings_count), which the build makes its request while it searches it. */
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

/* What every paragraph's key reads of the build's request, its first bytes: the identity, the
 * measure where no region gives one, the measures' presence, and of a flow whether it opens a page.
 * Nothing that one paragraph alone gives the text is in it. */
static litryn_result key_request(litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    N(q->reuse_identity_length);
    TRY(bytes(v, key_room(b->reuse_staging), q->reuse_identity, q->reuse_identity_length));
    N(q->flow && q->flow->region_count ? 0 : q->max_inline_advance);
    N(q->line_measure_count != 0);
    N(q->flow != NULL);
    N(q->flow && q->flow->opens_page);
    return LITRYN_OK;
}

/* Made once a build (litryn_optimizer_reuse_begin): the request part of every key. */
static litryn_result key_head(litryn_optimizer_builder *b)
{
    litryn_vector *v = &b->reuse_request;
    if (!v->element_size)
    {
        TRY(litryn_vector_init(v, b->reuse_staging->allocator, 1, 1));
    }
    litryn_vector_clear(v);
    /* Room for every number of it, ten bytes each at most, at once. */
    const size_t head = (size_t)64 * 10;
    if (b->request->reuse_identity_length > SIZE_MAX - head)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve_exact(v, b->request->reuse_identity_length + head));
    return key_request(b, v);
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

/* A paragraph's own part of its key, after the head (key_head): the measure a position-free one is
 * set free at and the hyphens it bars (its breaks depend on them, never on the cursor or the
 * regions' heights); of another, which its place names, whether it is set free alone, so that it is
 * found at the first measure it is tried at with nothing barred yet, whatever it was set with; its
 * search's settings; and what of the flow is its own. */
static litryn_result key_paragraph(litryn_optimizer_builder *b, size_t pi, bool free,
                                   litryn_vector *v)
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
        return LITRYN_OK;
    }
    N(f->note_count && f->note_bodies[pi] != 0);
    N(litryn_paragraph_flow_break(f, pi));
    N(litryn_paragraph_flow_spacing(f, pi).before);
    N(litryn_paragraph_flow_spacing(f, pi).after);
    N(litryn_paragraph_flow_kept_before(f, pi));
    TRY(key_identity(b, pi, v));
    N(litryn_paragraph_flow_line_oriented(f, pi, b->request->line_oriented));
    return LITRYN_OK;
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
    TRY(litryn_optimizer_region_key(&b->reuse_staging->regions, f, first, v,
                                    key_room(b->reuse_staging)));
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
    N(litryn_paragraph_flow_start_region(f, pi));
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

/* The paragraph's key, into the store's `keys` (empty when called): the build's head (key_head),
 * its own part, whether it is position-free and, where not, its place, then its inputs. e takes
 * where its parts end. */
static litryn_result key(litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                         reuse_body *e)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
    const litryn_paragraph_optimizer_request *q = b->request;
    const bool free = litryn_optimizer_position_free(b, pi);
    TRY(bytes(v, key_room(b->reuse_staging), b->reuse_request.data, b->reuse_request.length));
    TRY(key_paragraph(b, pi, free, v));
    e->barred = b->across_count;
    e->search_at = v->length;
    N(free);
    if (!free)
    {
        N(b->fast != NULL); /* Without the index one set free has no other key. */
        if (q->flow)
        {
            TRY(key_place(b, pi, v));
        }
    }
    e->input_at = v->length;
    if (kept)
    {
        /* Kept by the shaping, which signs every plan input, with the same automatic candidates:
         * the same bytes, the inputs and the candidate lines made of them. */
        const reuse_body *k = kept->body;
        TRY(bytes(v, key_room(b->reuse_staging), k->keys + k->input_at, k->length - k->input_at));
        e->input_length = k->input_length;
        e->layout = k->layout;
        if (q->reuse_verify)
        {
            /* Keyed afresh past the end, compared, then dropped. */
            const size_t at = v->length;
            litryn_paragraph_key_layout verified;
            TRY(litryn_paragraph_input_key(
                v, key_room(b->reuse_staging), q->linebreak, pi, q->reuse_composition_defaults,
                q->reuse_protrusion_tables, &b->reuse_numbers, &verified));
            TRY(number_edges(b, pi));
            TRY(key_candidates(b, start));
            const unsigned char *d = v->data;
            const bool equal =
                verified.policy == k->layout.policy && verified.first == k->layout.first &&
                verified.dictionary == k->layout.dictionary && verified.end == k->layout.end &&
                v->length - at == k->length - k->input_at &&
                !memcmp(d + at, d + e->input_at, v->length - at);
            v->length = at;
            if (!equal)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        return LITRYN_OK;
    }
    TRY(litryn_paragraph_input_key(v, key_room(b->reuse_staging), q->linebreak, pi,
                                   q->reuse_composition_defaults, q->reuse_protrusion_tables,
                                   &b->reuse_numbers, &e->layout));
    TRY(number_edges(b, pi));
    e->input_length = v->length - e->input_at;
    return key_candidates(b, start);
}

/* The paragraph's candidate lines, from its start: the key's last part. */
static litryn_result key_candidates(litryn_optimizer_builder *b, size_t start)
{
    litryn_vector *v = &b->reuse_staging->keys;
    N(b->candidates.length);
    const litryn_optimizer_candidate *cs = b->candidates.data;
    for (size_t i = 0; i < b->candidates.length; ++i)
    {
        const litryn_line_plan_line *l = &cs[i].line;
        N(l->source);
        N(l->visible_end - start);
        N(l->consumed_boundary - start);
        N(l->end);
        N(l->word_length ? l->word_start - start : 0);
        N(l->word_length);
        N(cs[i].mandatory);
        N(cs[i].terminal);
        N(cs[i].authored);
        N(cs[i].penalty);
    }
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

static bool same_spec(const litryn_composition_spec *x, const litryn_composition_spec *y)
{
    return x->present == y->present && x->optimized == y->optimized && x->justify == y->justify &&
           x->hyphenation == y->hyphenation && x->protrusion == y->protrusion &&
           x->placement == y->placement && x->scoring[0] == y->scoring[0] &&
           x->scoring[1] == y->scoring[1] &&
           !memcmp(x->word_spacing, y->word_spacing, sizeof(x->word_spacing)) &&
           !memcmp(x->glyph_scaling, y->glyph_scaling, sizeof(x->glyph_scaling)) &&
           !memcmp(x->letter_spacing, y->letter_spacing, sizeof(x->letter_spacing)) &&
           x->protrusion_amounts == y->protrusion_amounts;
}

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
    if (b->breaks.paragraph_count > store->entry_cap)
    {
        return LITRYN_OK;
    }
    TRY(generation_create(store->allocator, store->key_cap, store->entry_cap, &b->reuse_staging));
    const litryn_plan_generation *was = store->last.plans;
    /* The shaping this generation follows; the paragraphs its patch kept from the shaping the
     * last generation followed are paragraphs with the same plan inputs, whose entries stand at
     * their places in it. */
    litryn_plan_generation *staging = b->reuse_staging;
    const size_t now = b->breaks.paragraph_count;
    staging->generation = litryn_typesetting_generation(b->breaks.typesetting);
    staging->paragraphs = now;
    staging->shaped = b->breaks.typesetting != NULL;
    staging->indexed = b->fast != NULL;
    const litryn_typesetting_report *shaped = b->request->shaped;
    /* A key reads the defaults for a paragraph without composition of its own, which the shaping
     * does not sign: a kept paragraph keeps its inputs only under the same defaults. */
    const litryn_composition_spec none = {0};
    const litryn_composition_spec *defaults = b->request->reuse_composition_defaults;
    staging->defaults = defaults ? *defaults : none;
    staging->had_defaults = defaults != NULL;
    b->reuse_keep = staging->shaped && was->shaped &&
                    litryn_typesetting_follows(shaped, b->breaks.typesetting, was->generation,
                                               was->paragraphs) &&
                    last_count(was) == was->paragraphs &&
                    was->had_defaults == staging->had_defaults &&
                    same_spec(&staging->defaults, &was->defaults);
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
        TRY(litryn_edit_index_build(shaped->changes, shaped->change_count, was->paragraphs, now,
                                    offsets, &b->reuse_changes, &staging->kept));
        b->reuse_keep = staging->kept != 0;
    }
    /* The regions, as the flow was given them, and which are other than the last generation's and
     * the partner's. */
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_regions_change every = {.end = SIZE_MAX};
    b->reuse_columns = b->reuse_rooms = b->reuse_partner_columns = every;
    TRY(litryn_optimizer_regions_stage(&staging->regions, f));
    if (f && was->shaped)
    {
        const litryn_optimizer_regions_change columns =
            litryn_optimizer_columns_changed(&was->regions, f);
        b->reuse_columns = columns;
        b->reuse_rooms = litryn_optimizer_rooms_changed(&was->regions, f, columns);
    }
    if (f && store->partner && store->partner->shaped)
    {
        b->reuse_partner_columns = litryn_optimizer_columns_changed(&store->partner->regions, f);
    }
    /* A whole build knows its final size. A local walk stages only its fresh entries. */
    if (!b->request->local_edit || !was->complete)
    {
        TRY(litryn_vector_reserve_exact(&staging->entries, b->breaks.paragraph_count));
    }
    return key_head(b);
}

static bool own_source(const litryn_optimizer_builder *, size_t, litryn_line_plan_break_source,
                       size_t, size_t *);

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
static bool may_hold(litryn_optimizer_builder *b, const litryn_plan_generation *in, size_t i,
                     size_t pi, reuse_origins *o);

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
    TRY(litryn_optimizer_output_lines(b, pi, e->body->lines, count, &from, NULL));
    b->report.counted.copied += count;
    TRY(litryn_optimizer_output_paragraph(out, &p));
    ++b->report.counted.copied;
    b->cursor = litryn_optimizer_cursor_after(&from, &e->step);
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

/* Whether the kept paragraph, which stood from `stood` in the last generation `was`, placed from
 * the current cursor lands where it did moved by the difference of the two starts. Every placement
 * decision compares a used extent with its region's: spacing cut at a region's end, a full region
 * skipped, a line that does not fit moved on; and a region's top drops the before-space, except the
 * first region's in a flow that opens a page. With the same measure and extent, no break or start
 * floor that moves it, both starts region tops or neither (and both that first top or neither),
 * every line in its start region and its whole extent (spacing included) ending strictly inside the
 * region from both starts, each decision comes out the same, so every line keeps its offset from
 * the start. Now no text has a footnote; where the last generation's had, their area ended the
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
        litryn_paragraph_flow_break(f, pi) ||
        litryn_paragraph_flow_start_region(f, pi) > at.region ||
        litryn_paragraph_flow_start_region(f, pi) > from.region)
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

litryn_result litryn_optimizer_reuse_forced(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector_clear(&b->forced);
    TRY(litryn_optimizer_candidates(b, pi)); /* The search reads them. */
    const litryn_optimizer_candidate *cs = b->candidates.data;
    const litryn_line_plan_line *ls = b->forced_plan.data;
    size_t ci = 0;
    for (size_t i = 0; i < b->forced_plan.length; ++i)
    {
        /* The forced path names candidates: lines and candidates both run forward. */
        while (ci < b->candidates.length && (cs[ci].line.source != ls[i].source ||
                                             cs[ci].line.source_index != ls[i].source_index))
        {
            ++ci;
        }
        if (ci == b->candidates.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(&b->forced, &ci, 1));
    }
    return LITRYN_OK;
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

/* What the staged plan `e` has in the store's `keys` from `tail_at`, against plan x: its keep
 * floor, its widow cut, its keep with the next and what may bar a hyphen of it, and what of its
 * placement's inputs is its own. */
static bool placed_alike(const litryn_plan_generation *r, const reuse_plan *e, size_t tail_at,
                         const reuse_plan *x)
{
    return x->floor == e->floor && litryn_optimizer_same_cut(&x->cut, &e->cut) &&
           x->next == e->next && litryn_optimizer_same_across(&x->across, &e->across) &&
           x->inputs_length == e->inputs_length &&
           (!e->inputs_length ||
            !memcmp(x->tail, (const unsigned char *)r->keys.data + tail_at, e->inputs_length));
}

/* The key staged in the store's `keys`, looked for among a generation's. */
typedef struct plan_lookup
{
    litryn_optimizer_builder *builder;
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
    return !memcmp(q->data, plan_key(x), q->key->length);
}

/* Whether paragraph i of `store` stood where this one is placed (`e` staged for it, its tail at
 * `tail_at` in the store's `keys`), its key compared by the caller. */
static bool stood_here(litryn_optimizer_builder *b, const litryn_plan_generation *store, size_t i,
                       size_t pi, const reuse_plan *e, size_t tail_at)
{
    const reuse_plan *x = i < last_count(store) ? read_plan(b, store, i) : NULL;
    if (!x || !x->ready || !x->body->length || !placed_alike(b->reuse_staging, e, tail_at, x))
    {
        return false;
    }
    const litryn_optimizer_cursor start = read_start(b, store, i);
    return stands(b, store, &start) && stays_free(b, pi, x);
}

/* Where paragraph pi may have stood in `store`, the likelier first, SIZE_MAX for nowhere: as far
 * from the text's start and from its end, or in the last generation where the walk and the
 * shaping's changes say. */
static void likely_places(const litryn_optimizer_builder *b, const litryn_plan_generation *store,
                          size_t pi, size_t places[2])
{
    const size_t was = last_count(store);
    const size_t back = b->breaks.paragraph_count - pi;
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

/* A paragraph of `store` with the staged key, SIZE_MAX for none: one of the likely places' that
 * stood where this one is placed (*stood), else, given `any`, one with that key: a likely place's
 * where it can be, so that equal paragraphs each keep their own plan. */
static size_t found_in(plan_lookup *q, const litryn_plan_generation *store, size_t pi,
                       const reuse_plan *e, bool any, bool *stood)
{
    litryn_optimizer_builder *b = q->builder;
    const size_t tail_at = q->key->length;
    const size_t was = last_count(store);
    size_t equal = SIZE_MAX;
    size_t places[2];
    likely_places(b, store, pi, places);
    *stood = true;
    for (size_t k = 0; k < 2; ++k)
    {
        const bool again = k && places[k] == places[0];
        const reuse_plan *x = places[k] < was && !again ? read_plan(b, store, places[k]) : NULL;
        if (!x || !x->ready || !candidate(q, places[k], x))
        {
            continue;
        }
        if (!e->free || stood_here(b, store, places[k], pi, e, tail_at))
        {
            return places[k];
        }
        equal = equal == SIZE_MAX ? places[k] : equal;
    }
    *stood = false;
    if (any && equal == SIZE_MAX)
    {
        equal = litryn_driver_sequence_lookup(store->plans, q->key->hash, 0, candidate, q);
        *stood = equal != SIZE_MAX && (!e->free || stood_here(b, store, equal, pi, e, tail_at));
    }
    return any ? equal : SIZE_MAX;
}

/* The last generation's entry for a paragraph the shaping kept from it, when it has a plan. */
static reuse_plan *kept_entry(litryn_optimizer_builder *b, size_t pi, size_t *from);

bool litryn_optimizer_reuse_kept(litryn_optimizer_builder *b, size_t pi)
{
    size_t from;
    return b->reuse_staging && !b->reuse_staging->saturated && kept_entry(b, pi, &from) != NULL;
}

/* A selected line's source as the paragraph's own (its opportunities, or its automatic
 * candidates, from the first), so a stored plan names it without the collected candidates. */
static bool own_source(const litryn_optimizer_builder *b, size_t pi,
                       litryn_line_plan_break_source s, size_t index, size_t *out)
{
    if (pi != b->break_range.input_paragraph)
    {
        return false;
    }
    const size_t base = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                            ? b->hyphen_base
                            : b->break_range.first_opportunity;
    const size_t count = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                             ? b->hyphen_count
                             : b->break_range.opportunity_count;
    *out = index - base;
    return index >= base && index - base < count;
}

static reuse_plan *kept_entry(litryn_optimizer_builder *b, size_t pi, size_t *from)
{
    const size_t now = b->breaks.paragraph_count;
    if (!b->reuse_keep || pi >= now)
    {
        return NULL;
    }
    *from = litryn_edit_index_last(&b->reuse_changes, pi, NULL);
    if (*from == SIZE_MAX)
    {
        return NULL;
    }
    reuse_plan *e = read_plan(b, last_generation(b->request), *from);
    return e && e->ready && e->body->length && e->body->input_length ? e : NULL;
}

/* Plan e as the generation's next, its paragraph starting from `start`; the store takes a
 * reference. Its lines are held within the bound. */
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
    r->key_bytes += plan_bytes(e);
    r->line_total += e->ready ? plan_lines(e) : 0;
    return LITRYN_OK;
}

/* A plan of its own for the generation's next paragraph: `e`, its tail staged at `tail_at` in the
 * store's `keys`, holding `shared`, or, where `k` is given, a body made of the key staged before it
 * as `k` describes it, whose lines its build saves. */
static litryn_result plan_make(litryn_plan_generation *r, const reuse_plan *e, const reuse_body *k,
                               size_t tail_at, reuse_body *shared,
                               const litryn_optimizer_cursor *start, reuse_plan **out)
{
    reuse_body *body = shared;
    if (!k)
    {
        ++body->references;
    }
    else
    {
        if (k->length > SIZE_MAX - sizeof(reuse_body))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(litryn_allocate(r->allocator, sizeof(reuse_body) + k->length, _Alignof(reuse_body),
                            (void **)&body));
        *body = *k;
        body->allocator = r->allocator;
        body->references = 1;
        body->line_count = 0;
        body->lines = NULL;
        body->ready = false;
        if (k->length)
        {
            memcpy(body->keys, r->keys.data, k->length);
        }
    }
    reuse_plan *made = NULL;
    const size_t tail = e->inputs_length + e->digits_length;
    litryn_result s = tail < e->inputs_length || tail > SIZE_MAX - sizeof(reuse_plan)
                          ? LITRYN_ERROR_OVERFLOW
                          : litryn_allocate(r->allocator, sizeof(reuse_plan) + tail,
                                            _Alignof(reuse_plan), (void **)&made);
    if (s != LITRYN_OK)
    {
        body_release(body);
        return s;
    }
    *made = *e;
    made->allocator = r->allocator;
    made->references = 1;
    made->body = body;
    /* A body made before: its lines, held within the bound. */
    made->ready = body->ready && body->line_count <= r->entry_cap - r->line_total;
    made->identity = shared ? e->identity : body->identity;
    if (tail)
    {
        memcpy(made->tail, (const unsigned char *)r->keys.data + tail_at, tail);
    }
    s = plan_append(r, made, start);
    plan_release(made); /* The generation's now. */
    *out = s == LITRYN_OK ? made : NULL;
    return s;
}

/* A plan like `e`, which others hold too, of one's own: without a cell's record, as every shared
 * one is. */
static litryn_result plan_own(const reuse_plan *e, reuse_plan **out)
{
    const size_t size = sizeof(*e) + e->inputs_length + e->digits_length;
    reuse_plan *made = NULL;
    TRY(litryn_allocate(e->allocator, size, _Alignof(reuse_plan), (void **)&made));
    memcpy(made, e, size);
    made->references = 1;
    made->row = NULL;
    ++made->body->references;
    if (made->origins)
    {
        ++made->origins->references;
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

/* Whether plan x's numbers have the digits that the plan `e` staged for this paragraph has, in its
 * tail at `tail_at` in the store's `keys`. */
static bool same_digits(const litryn_plan_generation *r, const reuse_plan *e, size_t tail_at,
                        const reuse_plan *x)
{
    const unsigned char *staged = (const unsigned char *)r->keys.data + tail_at + e->inputs_length;
    return x->digits_length == e->digits_length &&
           (!e->digits_length || !memcmp(plan_digits(x), staged, e->digits_length));
}

/* The identity a paragraph shows that takes plan x's body: x's where its numbers' digits are the
 * same, else one of its own, since a key holds a number's glyphs and not its digits. */
static litryn_u64 shown(const litryn_optimizer_builder *b, const reuse_plan *e, size_t tail_at,
                        const reuse_plan *x)
{
    if (same_digits(b->reuse_staging, e, tail_at, x))
    {
        return x->identity;
    }
    return next_identity(b);
}

/* Whether a kept position-free paragraph's key is the kept plan's, by its own part alone
 * (key_paragraph), written into the store's `keys`: the kept key's head is the build's (key_head)
 * and its inputs follow, being the kept paragraph's own. */
static litryn_result quick_same(litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                                bool *same)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const reuse_body *k = kept->body;
    const size_t head = b->reuse_request.length;
    *same = false;
    const litryn_result s = key_paragraph(b, pi, true, v);
    if (s == LITRYN_ERROR_LIMIT)
    {
        return LITRYN_OK; /* The whole key's to find. */
    }
    TRY(s);
    *same = kept->free && k->search_at == head + v->length &&
            !memcmp(k->keys, b->reuse_request.data, head) &&
            !memcmp(k->keys + head, v->data, v->length);
    return LITRYN_OK;
}

/* Paragraph pi set from the cursor as plan x, of paragraph i of `store`: its lines restored there
 * and x itself its plan, or, where its numbers' digits, its line origins or `e` (what is staged for
 * it, its tail at `tail_at` in the store's `keys`) are other than x's, or x is a cell's in its
 * row, a plan of its own holding x's body. */
static litryn_result plan_take(litryn_optimizer_builder *b, size_t pi, reuse_plan *x,
                               const litryn_plan_generation *store, size_t i, reuse_plan *e,
                               size_t tail_at)
{
    litryn_plan_generation *r = b->reuse_staging;
    const litryn_optimizer_cursor start = b->cursor;
    e->identity = shown(b, e, tail_at, x);
    e->step = x->step;
    e->reach = x->reach;
    litryn_optimizer_reached(b, start.region + x->reach);
    ++b->report.reuse_hits;
    TRY(restore(b, pi, x, e->identity));
    reuse_origins *origins;
    bool fresh;
    TRY(take_origins(b, e->identity, x, store, i, pi, &origins, &fresh));
    if (x->ready && !x->row && !fresh && origins == x->origins && same_digits(r, e, tail_at, x) &&
        placed_alike(r, e, tail_at, x) && plan_bytes(x) <= key_room(r) &&
        plan_lines(x) <= r->entry_cap - r->line_total)
    {
        return plan_append(r, x, &start);
    }
    reuse_plan *made = NULL;
    TRY(plan_make(r, e, NULL, tail_at, x->body, &start, &made));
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

/* The plan of paragraph pi as the builder now sets it (free_measure). `peek`: only one placed as it
 * stands is taken, and nothing is staged where the stores have none. */
static litryn_result load(litryn_optimizer_builder *b, size_t pi, bool peek, bool *hit,
                          const litryn_paragraph_optimizer_paragraph **replayed)
{
    litryn_plan_generation *r = b->reuse_staging;
    r->keys.length = 0;
    const litryn_paragraph_flow *f = b->request->flow;
    const bool free = litryn_optimizer_position_free(b, pi);
    reuse_plan e = {.free = free,
                    .floor = f ? litryn_paragraph_flow_start_region(f, pi) : 0,
                    .cut = litryn_optimizer_cut_of(b, pi),
                    .next = f && litryn_paragraph_flow_keep(f, pi).with_next != 0,
                    .across = litryn_optimizer_across_of(b, pi)};
    size_t first_note;
    e.notes = marked_notes(b, pi, &first_note);
    reuse_body k = {0};
    const litryn_plan_generation *was = last_generation(b->request);
    size_t from = SIZE_MAX;
    reuse_plan *kept = kept_entry(b, pi, &from);
    if (peek && ((kept && kept->free) || r->saturated))
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_cursor stood =
        kept ? read_start(b, store_generation(b->request), from) : (litryn_optimizer_cursor){0};
    litryn_result s = r->saturated ? LITRYN_ERROR_LIMIT : numbers_of(b, pi);
    /* With footnotes a placement is the notes' too: kept in place only where it is equal. */
    const bool notes = b->request->flow && b->request->flow->note_count;
    /* A kept position-free paragraph is known by its own part of the key alone: the head is the
     * build's, compared with the kept key's, and the inputs are the kept ones, which the shaping
     * signed. One kept in place or moved needs no more; one made or found again its whole key. */
    const bool quickable = s == LITRYN_OK && kept && free && !notes;
    bool quick = false;
    if (quickable && b->request->reuse_verify)
    {
        /* Its whole key, keyed afresh, decides as its own part does. */
        const litryn_result whole = key(b, pi, kept, &k);
        const bool same = whole == LITRYN_OK && kept->body->length == r->keys.length &&
                          !memcmp(r->keys.data, plan_key(kept), r->keys.length);
        r->keys.length = 0;
        k = (reuse_body){0};
        TRY(quick_same(b, pi, kept, &quick));
        if (whole != LITRYN_OK && whole != LITRYN_ERROR_LIMIT)
        {
            return whole;
        }
        if (whole == LITRYN_OK && quick != same)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        quick = quick && whole == LITRYN_OK;
    }
    else if (quickable)
    {
        TRY(quick_same(b, pi, kept, &quick));
    }
    if (quick)
    {
        /* Its own part of the key and, from its end, what its placement reads and its digits. */
        const size_t tail_at = r->keys.length;
        litryn_result t = placing_inputs(b, pi);
        e.inputs_length = r->keys.length - tail_at;
        t = t == LITRYN_OK
                ? bytes(&r->keys, key_room(r), b->reuse_digits.data, b->reuse_digits.length)
                : t;
        e.digits_length = b->reuse_digits.length;
        if (t == LITRYN_OK && placed_alike(r, &e, tail_at, kept) &&
            (stands(b, was, &stood) || shifts(b, pi, kept, was, &stood)) && stays_free(b, pi, kept))
        {
            b->report.reuse_key_bytes += kept->body->length;
            ++b->report.reuse_kept;
            *hit = true;
            return plan_take(b, pi, kept, was, from, &e, tail_at);
        }
        if (t != LITRYN_OK && t != LITRYN_ERROR_LIMIT)
        {
            return t;
        }
        /* A bound reached, or neither kept in place nor moved: the whole key's to find. */
        e.inputs_length = e.digits_length = 0;
    }
    r->keys.length = 0;
    s = s == LITRYN_OK ? key(b, pi, kept, &k) : s;
    k.length = r->keys.length;
    /* The kept paragraph's own key: the plan is its entry's. */
    const bool same = s == LITRYN_OK && kept && kept->body->length == k.length &&
                      !memcmp(r->keys.data, plan_key(kept), k.length);
    s = s == LITRYN_OK && free ? placing_inputs(b, pi) : s;
    e.inputs_length = r->keys.length - k.length;
    if (s == LITRYN_OK)
    {
        /* Its numbers' digits, last: which identity a plan found shows. */
        s = bytes(&r->keys, key_room(r), b->reuse_digits.data, b->reuse_digits.length);
        e.digits_length = b->reuse_digits.length;
    }
    b->report.reuse_key_bytes += k.length;
    if (peek && s == LITRYN_ERROR_LIMIT)
    {
        return LITRYN_OK;
    }
    if (s == LITRYN_ERROR_LIMIT)
    {
        r->saturated = true;
        r->keys.length = 0;
        k.length = e.inputs_length = e.digits_length = 0;
    }
    else if (s != LITRYN_OK)
    {
        return s;
    }
    /* Kept where it stood (a key that is not position-free holds the cursor), or placed elsewhere
     * inside one region from both starts: moved, not placed again (an edit that adds a line moves
     * every later paragraph by one line). */
    if (same && k.length && placed_alike(r, &e, k.length, kept) &&
        (!free || ((stands(b, was, &stood) || (!notes && shifts(b, pi, kept, was, &stood))) &&
                   stays_free(b, pi, kept))))
    {
        ++b->report.reuse_kept;
        *hit = true;
        return plan_take(b, pi, kept, was, from, &e, k.length);
    }
    const unsigned char *data = r->keys.data;
    k.hash = same && k.length ? kept->body->hash
                              : append_hash(UINT64_C(14695981039346656037), data, k.length);
    /* The store's last generation, then its partner's: keys are exact inputs, so an equal key in
     * either is the same plan. */
    const litryn_plan_generation *stores[2] = {was, b->request->reuse->partner};
    const litryn_plan_generation *equal_in = NULL;
    size_t equal = SIZE_MAX;
    plan_lookup lookup = {.builder = b, .key = &k, .data = data};
    for (size_t at = 0; k.length && at < 2 && stores[at]; ++at)
    {
        bool stood_there;
        const size_t found =
            found_in(&lookup, stores[at], pi, &e, !free || !equal_in, &stood_there);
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
        return litryn_optimizer_force_plan(b, pi, plan->body->lines, plan_lines(plan));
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
    if (!x || !x->ready)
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
    TRY(litryn_vector_append(keys, x->tail, x->inputs_length + x->digits_length));
    ++b->report.reuse_kept;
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
    if (measure && !b->uniform_flow)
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

litryn_result litryn_optimizer_reuse_restack(litryn_optimizer_builder *b, size_t pi,
                                             litryn_optimizer_state *summary, bool *done)
{
    *done = false;
    const litryn_plan_generation *old = b->reuse_replayed_from;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!old || !b->reuse_replayed || b->reuse_replayed > last_count(old) || !f || b->split_lanes ||
        litryn_paragraph_flow_cell(f, pi))
    {
        return LITRYN_OK;
    }
    const reuse_plan *e = read_plan(b, old, b->reuse_replayed - 1);
    if (!e || !e->ready || !plan_lines(e))
    {
        return LITRYN_OK;
    }
    const size_t count = plan_lines(e);
    const litryn_optimizer_plan_line *ls = plan_line(e, 0);
    TRY(litryn_optimizer_output_lines(b, pi, ls, count, &summary->cursor, done));
    if (!*done)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_paragraph *was = &e->body->paragraph;
    summary->score = was->demerits;
    summary->parts = was->demerit_parts;
    summary->overflow = was->overflow;
    summary->automatic = was->automatic_hyphens;
    summary->discretionaries = was->discretionaries;
    summary->lines = count;
    ++b->report.reuse_restacked;
    return LITRYN_OK;
}

/* Two stored lines of equal-keyed paragraphs, positions relative to their paragraphs: the same
 * breaks at the same measures compose the same lines. Where they are placed is not the plan's. */
static bool same_plan_line(const litryn_line_plan_line *x, const litryn_line_plan_line *y)
{
    return x->paragraph == y->paragraph && x->logical_start == y->logical_start &&
           x->visible_end == y->visible_end && x->consumed_boundary == y->consumed_boundary &&
           x->end == y->end && x->source == y->source && x->source_index == y->source_index &&
           x->word_start == y->word_start && x->word_length == y->word_length &&
           x->continuation == y->continuation && x->measure == y->measure;
}

static bool same_line(const litryn_optimizer_builder *b, const litryn_paragraph_optimizer_line *now,
                      const litryn_paragraph_expansion_line *x,
                      const litryn_paragraph_tracking_line *t,
                      const litryn_optimizer_plan_line *was);
static litryn_result make_origins(litryn_optimizer_builder *b,
                                  litryn_paragraph_optimizer_line *lines, size_t count);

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
    if (!e || e->body->ready || !e->body->length || count > r->entry_cap - r->line_total ||
        count > SIZE_MAX / sizeof(litryn_optimizer_plan_line))
    {
        return LITRYN_OK;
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
        if (!own_source(b, pi, l.value.selected.source, l.value.selected.source_index,
                        &l.value.selected.source_index))
        {
            litryn_deallocate(r->allocator, ls, count * sizeof(litryn_optimizer_plan_line),
                              _Alignof(litryn_optimizer_plan_line));
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        l.value.selected.paragraph = 0;
        l.value.selected.logical_start -= start;
        l.value.selected.visible_end -= start;
        l.value.selected.consumed_boundary -= start;
        if (l.value.selected.word_length)
        {
            l.value.selected.word_start -= start;
        }
        l.value.flow = line_from(l.value.flow, &stands_at);
        l.value.origin = (litryn_line_origin){0}; /* The plan's (reuse_origins). */
        l.expansion.line = l.tracking.line = 0;
        ls[i] = l;
    }
    reuse_body *x = e->body;
    x->lines = ls;
    x->line_count = count;
    litryn_optimizer_resume_let_go(x->resume);
    x->resume = b->paragraph_resume;
    b->paragraph_resume = NULL;
    x->paragraph = *p;
    x->paragraph.input_paragraph = x->paragraph.first_line = 0;
    x->ready = true;
    e->ready = true;
    e->step = litryn_optimizer_cursor_step(&stands_at, &b->cursor);
    const size_t reach = b->reached > stands_at.region ? b->reached - stands_at.region : 0;
    e->reach = reach < UINT32_MAX ? (litryn_u32)reach : UINT32_MAX;
    r->line_total += x->line_count;
    /* A replay that selected exactly the lines it replayed is that plan: it keeps the identity. */
    const litryn_plan_generation *old = b->reuse_replayed_from;
    const reuse_plan *from =
        old && b->reuse_replayed ? read_plan(b, old, b->reuse_replayed - 1) : NULL;
    if (!x->resume && from && from->body->resume)
    {
        /* A replay searches nothing: the paragraph's kept record goes on with the plan it
         * replayed, for the paragraph's next search. */
        x->resume = from->body->resume;
        litryn_optimizer_resume_hold(x->resume);
    }
    litryn_paragraph_optimizer_line *set =
        (litryn_paragraph_optimizer_line *)b->result->lines.data +
        litryn_optimizer_active_index(b->result, p->first_line);
    if (from)
    {
        bool same = from->ready && plan_lines(from) == x->line_count;
        for (size_t i = 0; same && i < x->line_count; ++i)
        {
            same = same_plan_line(&plan_line(from, i)->value.selected, &ls[i].value.selected);
        }
        litryn_paragraph_optimizer_paragraph *made =
            (litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
            b->result->paragraphs.length - 1;
        if (same && b->result->paragraphs.length && made->input_paragraph == pi &&
            e->digits_length == from->digits_length &&
            !memcmp(plan_digits(e), plan_digits(from), e->digits_length))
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

/* Takes earlier paragraphs [q, q + count) as [pi, pi + count), after the runs in `takes`: in the
 * last run when it ends there in both compositions. */
static litryn_result take(litryn_vector *takes, size_t pi, size_t q, size_t count, bool held)
{
    litryn_line_compose_take *last =
        takes->length ? (litryn_line_compose_take *)takes->data + takes->length - 1 : NULL;
    if (last && last->paragraph + last->count == pi && last->earlier + last->count == q &&
        last->held == held)
    {
        last->count += count;
        return LITRYN_OK;
    }
    const litryn_line_compose_take x = {
        .paragraph = pi, .earlier = q, .count = count, .held = held};
    return litryn_vector_append(takes, &x, 1);
}

/* Whether the earlier plan e is paragraph pi's, which the result holds at pi: equal identities and
 * first lines' origins. */
static bool composed_as(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *e)
{
    if (!e || !e->identity || pi >= litryn_optimizer_paragraph_count(b->result))
    {
        return false;
    }
    const litryn_paragraph_optimizer_paragraph p =
        litryn_paragraph_optimizer_paragraph_at(b->result, pi);
    return p.input_paragraph == pi && p.identity == e->identity &&
           litryn_line_origin_equal(litryn_optimizer_plan_origin(e, 0), first_origin(b, &p));
}

/* After a walk: every paragraph it held is the earlier one it stands for; of those it placed, each
 * that kept its earlier plan. */
static litryn_result walked_takes(const litryn_optimizer_builder *b, litryn_vector *takes)
{
    const litryn_plan_ranges *held = &b->result->held_paragraphs;
    const litryn_plan_range *runs = held->runs.data;
    const size_t now = b->breaks.paragraph_count;
    size_t pi = 0;
    for (size_t r = 0; r <= held->runs.length; ++r)
    {
        for (const size_t end = r < held->runs.length ? runs[r].first : now; pi < end; ++pi)
        {
            const size_t q = walk_was(b, pi);
            if (q != SIZE_MAX && composed_as(b, pi, last_plan(b, q)))
            {
                TRY(take(takes, pi, q, 1, false));
            }
        }
        if (r < held->runs.length)
        {
            TRY(take(takes, pi, walk_was(b, pi), runs[r].count, true));
            pi += runs[r].count;
        }
    }
    return LITRYN_OK;
}

/* Every paragraph found by its plan's identity among the earlier ones, the one at the same place
 * from the front or the back first. */
static litryn_result found_takes(const litryn_optimizer_builder *b,
                                 const litryn_plan_generation *held, litryn_vector *takes,
                                 size_t was)
{
    litryn_allocator a = b->result->allocator;
    const size_t count = b->breaks.paragraph_count;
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
            plans[i] = e && e->ready && e->identity ? e : NULL;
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
        s = q != SIZE_MAX ? take(takes, at, q, 1, false) : s;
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
    if (!held || !held->composition || !held->plans || !b->breaks.paragraph_count ||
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
    TRY(b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN
            ? walked_takes(b, takes)
            : found_takes(b, held, takes, v.paragraph_count));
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

litryn_allocator litryn_optimizer_reuse_allocator(const litryn_optimizer_builder *b)
{
    return b->request->reuse ? b->request->reuse->allocator : b->result->allocator;
}

litryn_u64 litryn_optimizer_reuse_identity(const litryn_optimizer_builder *b, size_t paragraph)
{
    const reuse_plan *e = b->reuse_staging ? fresh_plan(b->reuse_staging, paragraph, NULL) : NULL;
    return e ? e->identity : 0;
}

/* Paragraphs held from `from` on are held no more: their quota comes back. */
static void ranges_release(litryn_optimizer_builder *b, size_t from)
{
    litryn_plan_generation *r = b->reuse_staging;
    const litryn_plan_range *runs = r->ranges.runs.data;
    for (size_t k = r->ranges.runs.length; k-- > 0 && runs[k].first + runs[k].count > from;)
    {
        const size_t first = runs[k].first > from ? runs[k].first : from;
        const size_t was = walk_was(b, first);
        const size_t count = runs[k].first + runs[k].count - first;
        const litryn_driver_sequence *plans = store_generation(b->request)->plans;
        size_t lines[LITRYN_DRIVER_SPACES];
        size_t past[LITRYN_DRIVER_SPACES];
        const size_t bytes = litryn_driver_sequence_bases(plans, was, lines);
        r->key_bytes -= litryn_driver_sequence_bases(plans, was + count, past) - bytes;
        r->line_total -= past[LITRYN_PLAN_LINES] - lines[LITRYN_PLAN_LINES];
    }
    litryn_plan_ranges_rewind(&r->ranges, from);
}

void litryn_optimizer_reuse_rewind(litryn_optimizer_builder *b, size_t paragraph)
{
    if (b->reuse_staging)
    {
        litryn_plan_claims_rewind(&b->origin_claims, paragraph);
        ranges_release(b, paragraph);
        plans_release(b->reuse_staging, paragraph); /* Saturation and probe work never rewind. */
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
        }
    }
    /* Only complete generations can lend runs. Check each fresh plan. */
    reuse_plan *const *es = r->entries.data;
    r->complete = !b->request->line_measure_count;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        r->complete = r->complete && es[i] && es[i]->ready && es[i]->body->length &&
                      es[i]->body->input_length;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_reuse_bodies(litryn_optimizer_builder *b, size_t first)
{
    litryn_plan_generation *own = b->reuse_staging;
    if (!own || own->saturated)
    {
        return LITRYN_OK;
    }
    if (!b->reuse_bodies)
    {
        TRY(generation_create(own->allocator, own->key_cap, own->entry_cap, &b->reuse_bodies));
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
    b->reuse_staging = bodies;
    b->reuse_bodies = own;
    b->bodies_alone = true;
    return LITRYN_OK;
}

void litryn_optimizer_reuse_bodies_end(litryn_optimizer_builder *b)
{
    if (b->bodies_alone)
    {
        litryn_plan_generation *bodies = b->reuse_staging;
        b->reuse_staging = b->reuse_bodies;
        b->reuse_bodies = bodies;
        b->bodies_alone = false;
    }
}

void litryn_optimizer_reuse_finish(litryn_optimizer_builder *b, bool success)
{
    /* Return old origins before either committing or discarding the trial. */
    litryn_plan_claims_rewind(&b->origin_claims, 0);
    litryn_vector_destroy(&b->reuse_offsets);
    litryn_vector_destroy(&b->reuse_numbers);
    litryn_vector_destroy(&b->reuse_digits);
    litryn_vector_destroy(&b->reuse_request);
    b->reuse_keep = false;
    litryn_optimizer_reuse_bodies_end(b);
    generation_drop(b->reuse_bodies);
    b->reuse_bodies = NULL;
    litryn_plan_generation *made = b->reuse_staging;
    if (made && success)
    {
        made->notes = b->notes;
        b->notes = NULL;
        if (b->result->areas)
        {
            litryn_driver_sequence_hold(b->result->areas);
            made->areas = b->result->areas;
        }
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

const litryn_driver_sequence *litryn_optimizer_reuse_areas(const litryn_optimizer_builder *b,
                                                           size_t *regions)
{
    const litryn_plan_generation *was = last_generation(b->request);
    *regions = 0;
    if (!was)
    {
        return NULL;
    }
    const litryn_optimizer_bands *made = was->bands;
    *regions = made->frames.length ? made->regions.length : was->regions.count;
    return was->areas;
}

size_t litryn_optimizer_reuse_due(litryn_optimizer_builder *b, size_t was)
{
    return read_start(b, store_generation(b->request), was).due;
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
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    const litryn_paragraph_optimizer_paragraph *p = e && e->ready ? &e->body->paragraph : NULL;
    count[LITRYN_PLAN_NOTES] = e ? e->notes : 0;
    if (p)
    {
        count[LITRYN_PLAN_LINES] = plan_lines(e);
        count[LITRYN_PLAN_HYPHENS] = p->automatic_hyphens;
        count[LITRYN_PLAN_BEYOND] = p->beyond_tolerance != 0;
    }
    TRY(litryn_driver_build_chunk(build, 0, count, NULL));
    const litryn_u64 flags = (p && p->overflow ? LITRYN_PLAN_HAS_OVERFLOW : 0) |
                             (p && p->beyond_tolerance ? LITRYN_PLAN_HAS_BEYOND : 0) |
                             (e && e->row && e->row->opens ? LITRYN_PLAN_OPENS_TABLE : 0) |
                             (e && e->row && e->row->ends ? LITRYN_PLAN_ENDS_TABLE : 0) |
                             (p && p->gave ? LITRYN_PLAN_GAVE : 0);
    TRY(flags ? litryn_driver_build_flags(build, flags) : LITRYN_OK);
    return e ? litryn_driver_build_record(build, e) : LITRYN_OK;
}

/* The staged plans as a generation, unless the walk made it: a chunk for every paragraph, and
 * where each starts. A band's first paragraph and a table's below its space above start elsewhere
 * than where the one before them ended. */
static litryn_result plans_sequence(litryn_optimizer_builder *b, litryn_plan_generation *r)
{
    const size_t now = b->breaks.paragraph_count;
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
        s = litryn_paragraph_start_note(&begins, i, &start, &end, litryn_optimizer_move(b, i));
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
    const size_t at = x->free ? 0 : x->body->input_at;
    const size_t length = x->body->length - at;
    const size_t other = y->free ? 0 : y->body->input_at;
    return x->free == y->free && y->body->length - other == length &&
           !memcmp(plan_key(x) + at, plan_key(y) + other, length);
}

static bool same_row(const litryn_optimizer_row *x, const litryn_optimizer_row *y)
{
    return x && y ? x->down == y->down && x->closes == y->closes && x->foot == y->foot &&
                        x->reserved == y->reserved &&
                        litryn_optimizer_same_cursor(&x->next, &y->next) && x->opens == y->opens &&
                        x->ends == y->ends && x->header == y->header && x->reserve == y->reserve
                  : x == y;
}

bool litryn_optimizer_plans_equal(const litryn_optimizer_builder *b, const reuse_plan *x,
                                  const reuse_plan *y)
{
    if (!x || !y || x->ready != y->ready || x->floor != y->floor ||
        !litryn_optimizer_same_cut(&x->cut, &y->cut) || x->next != y->next ||
        !litryn_optimizer_same_across(&x->across, &y->across) || !same_row(x->row, y->row) ||
        x->body->barred != y->body->barred || x->digits_length != y->digits_length ||
        memcmp(plan_digits(x), plan_digits(y), x->digits_length) ||
        !litryn_optimizer_same_cursor(&x->step, &y->step) || !same_key(x, y))
    {
        return false;
    }
    if (!x->ready)
    {
        return true;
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
    const reuse_plan *e = r && plan < last_count(r) ? last_at(r, plan) : NULL;
    return e && e->ready ? e : NULL;
}

size_t litryn_optimizer_reuse_plan_lines(const litryn_optimizer_builder *b, size_t plan)
{
    const reuse_plan *e = last_plan(b, plan);
    return e ? plan_lines(e) : 0;
}

bool litryn_optimizer_reuse_plan_line(const litryn_optimizer_builder *b, size_t plan, size_t j,
                                      litryn_paragraph_optimizer_line *line,
                                      litryn_paragraph_expansion_line *expansion,
                                      litryn_paragraph_tracking_line *tracking)
{
    const reuse_plan *e = last_plan(b, plan);
    if (!e || j >= plan_lines(e))
    {
        return false;
    }
    const litryn_optimizer_plan_line *l = plan_line(e, j);
    *line = l->value;
    if (expansion)
    {
        *expansion = l->expansion;
    }
    if (tracking)
    {
        *tracking = l->tracking;
    }
    return true;
}

/* The kept search of plan `plan` of the store's last generation, or NULL. */
static const litryn_optimizer_resume *plan_resume(const litryn_optimizer_builder *b, size_t plan)
{
    const reuse_plan *e = last_plan(b, plan);
    return e && e->body->ready ? e->body->resume : NULL;
}

void litryn_optimizer_reuse_resumes(const litryn_optimizer_builder *b, size_t pi,
                                    const litryn_optimizer_resume **head, size_t *head_plan,
                                    const litryn_optimizer_resume **tail, size_t *tail_plan)
{
    *head = *tail = NULL;
    *head_plan = *tail_plan = SIZE_MAX;
    const litryn_plan_generation *r = last_generation(b->request);
    if (!r)
    {
        return;
    }
    /* Without the shaping's runs, as one edit makes them: a paragraph is the last generation's at
     * its place from the start or, past the edit, from the end. Its search is taken only where
     * its text and context say so (litryn_optimizer_resume_find). */
    const size_t paragraphs = b->breaks.paragraph_count;
    const size_t had = last_count(r);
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
    if (first != SIZE_MAX)
    {
        *head = plan_resume(b, first);
        *head_plan = *head ? first : SIZE_MAX;
    }
    if (last != SIZE_MAX)
    {
        *tail = plan_resume(b, last);
        *tail_plan = *tail ? last : SIZE_MAX;
    }
}

/* Whether line `now` of paragraph pi (its expansion and tracking `x` and `t`) is the held line
 * `was`, moved: the same breaks, measure and every value composition set it with (its demerits,
 * which read the line before it, set nothing). */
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
        now->optically_fitted != v->optically_fitted || now->optical_justify != v->optical_justify)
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
    /* For each run of lines the plan and the lines of it they keep
     * (litryn_optimizer_resume_found); its kept lines keep their origins only where it may hold
     * that plan's, else are known as them. */
    const litryn_optimizer_found *found = b->found.data;
    size_t total = 0;
    for (size_t r = 0; r < b->found.length; ++r)
    {
        total += found[r].count;
    }
    if (total != count)
    {
        found = NULL;
    }
    size_t checked = SIZE_MAX;
    bool held = false;
    for (size_t r = 0, i = 0; found && r < b->found.length; i += found[r++].count)
    {
        const reuse_plan *from = last_plan(b, found[r].plan);
        const size_t j = found[r].line;
        const size_t run = found[r].count;
        if (!from || j >= plan_lines(from) || run > plan_lines(from) - j)
        {
            continue;
        }
        if (found[r].plan != checked)
        {
            checked = found[r].plan;
            held = may_hold(b, last_generation(b->request), checked, pi, from->origins);
        }
        for (size_t k = 0; k < run; ++k)
        {
            ++b->report.counted.compared;
            if (same_line(b, &lines[i + k], xs ? &xs[i + k] : NULL, ts ? &ts[i + k] : NULL,
                          plan_line(from, j + k)))
            {
                const litryn_line_origin o = litryn_optimizer_plan_origin(from, j + k);
                lines[i + k].origin = held ? litryn_line_origin_kept(o)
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

/* Whether paragraph pi holds origins `o` of plan i of `in`: its own as it was composed alone, or
 * its store's last generation's, owned by no other paragraph of this build and held by none of its
 * paragraphs yet. A plan the partner made is no plan of this store's (its runs are the
 * partner's). */
static bool may_hold(litryn_optimizer_builder *b, const litryn_plan_generation *in, size_t i,
                     size_t pi, reuse_origins *o)
{
    if (!o || in == b->reuse_bodies)
    {
        return o != NULL;
    }
    return in == last_generation(b->request) && !owned_apart(b, i, pi) &&
           litryn_plan_claim_take(&b->origin_claims, &o->claim, pi);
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
    /* The plan supplying a placement can belong to the sizing pass.
     * An equal composition at this occurrence keeps its
     * own origins across the pass boundary, subject to the same single claim. */
    const litryn_plan_generation *store = last_generation(b->request);
    if (in != store && b->reuse_keep && identity)
    {
        const size_t last = litryn_edit_index_last(&b->reuse_changes, pi, NULL);
        if (last != SIZE_MAX)
        {
            const reuse_plan *prior = read_plan(b, store, last);
            if (prior && prior->ready && prior->origins && prior->identity == identity &&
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
    const bool held = own && identity == x->identity && may_hold(b, in, i, pi, x->origins);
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
