#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"
#include "paragraph_score.h"
#include "typesetting_rows.h"
#include <limits.h>
#include <string.h>

/* A paragraph's kept search (PARAGRAPH_OPTIMIZATION "Resumed search"). A search's states at a
 * candidate follow from the edges ending there, and an edge reads only its line's text and
 * shaping, the patches at its two ends and the admission of its break. A kept search holds what its
 * search read (its paragraph's rows of the shaping, by reference) and the search in chunks: at a
 * checkpoint every few lines the frontier (the open starts and their states), and the selection's
 * states past it. A search of the paragraph after an edit resumes at the last checkpoint before the
 * edit, and where its frontier at a later checkpoint is the kept one's but for one offset of every
 * total, takes the kept selection from there and shares the kept chunks past it. */
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_kept_group kept_group;
typedef litryn_optimizer_kept_state kept_state;
typedef litryn_optimizer_kept_step kept_step;
typedef litryn_optimizer_resume_shift shift;
typedef litryn_optimizer_ahead ahead;
typedef litryn_optimizer_onward onward;

/* The usual interval between checkpoints (litryn_optimizer_resume_due). A frontier
 * of up to about 400 states costs at most KEPT_LINE_BYTES per line at that interval.
 * Wider ones spread. A gap without new lines uses at most one byte of frontier per
 * candidate. A mark due near one already scheduled may wait one more interval. */
#define KEPT_LINES ((size_t)16)
#define KEPT_LINE_BYTES ((size_t)1024)

/* Scalars a patch's shaping may read past its own text, as the context a shaper is given. */
#define RESUME_CONTEXT_SCALARS ((size_t)8)

/* A paragraph's text as its search reads it, every number from the paragraph's first: the
 * shaping's rows, shared with its result, which hold its line breaks and its hyphenation. */
typedef struct held_text
{
    litryn_blocks rows;
    litryn_u64 id;
    size_t length;
} held_text;

/* A held text being read. */
typedef struct reading
{
    const held_text *text;
    const litryn_typesetting_origin *origin;
    litryn_typesetting_view view;
    litryn_typesetting_paragraph paragraph;
} reading;

/* A run of a kept search's candidates [candidate, end): the frontier before the first, the steps
 * of the selection ending in it, the least and furthest bytes their edges read and the greatest
 * totals they scored. Immutable once made, one allocation, shared by every kept search holding it
 * (each with its own shift). */
/* A chunk's group, state and step as it holds them: every candidate, byte and count in 32 bits
 * (UINT32_MAX for SIZE_MAX, none), a state's totals above its chunk's least (`base_*`), its
 * hyphens, discretionaries and lines in 16 bits, its prior in 16 (UINT16_MAX none), its fitness
 * above its facts. A search with a value that does not fit keeps nothing (chunk_pack). */
typedef struct packed_group
{
    litryn_u32 candidate;
    litryn_u32 count; /* With MIDPOINT. */
} packed_group;

#define MIDPOINT 0x80000000u
/* A state's flags are LITRYN_KEPT_PREPARED at most; its fitness is above them. */
#define FITNESS_SHIFT 6

typedef struct packed_state
{
    litryn_u64 score, overflow;
    litryn_u32 from;
    litryn_u16 prior, automatic, discretionaries, lines, parts;
    unsigned char hyphens, facts;
} packed_state;

_Static_assert(sizeof(packed_state) == 32, "a kept state is 32 bytes");
_Static_assert(LITRYN_KEPT_PREPARED < 1 << FITNESS_SHIFT &&
                   LITRYN_PARAGRAPH_VERY_LOOSE << FITNESS_SHIFT <= UCHAR_MAX,
               "a kept state's flags and fitness fit its facts");

typedef struct packed_step
{
    litryn_u32 candidate, automatic, discretionaries, lines, range_start, range_end, splice_floor;
    unsigned char hyphens, fitness, tolerance, flags, use, record_count;
} packed_step;

/* A state's cost to go as its chunk holds it (litryn_optimizer_ahead), above the least of its
 * chunk's (`base_ahead`), and the place of its completion (litryn_optimizer_onward.rank): with
 * `reaches` zero, none. A chunk whose costs do not fit keeps none. */
typedef struct packed_ahead
{
    litryn_u64 score, overflow;
    litryn_u32 parts, rank;
    litryn_u16 automatic, discretionaries, lines;
    unsigned char reaches;
} packed_ahead;

_Static_assert(sizeof(packed_ahead) == 32, "a kept cost to go is 32 bytes");

/* A state's least completion as its chunk holds it (PARAGRAPH_OPTIMIZATION "Least completions"):
 * from each frontier state a link (`links`), and the completion's states at the chunk's candidates
 * as nodes, each its candidate and the link from it. A link is a node's index; or with LINK_PLACE
 * the place of the state it crosses the next checkpoint from in that frontier; LINK_END where the
 * state ends the paragraph; LINK_NONE where no line that crosses the checkpoint from it reaches the
 * end.
 *
 * The way of a state of the next checkpoint's frontier (PARAGRAPH_OPTIMIZATION "Ways"), held alike,
 * leads back: from that state a link (`ways`) to its own node or, where its line starts no later
 * than the chunk, to its place in the chunk's frontier, and from each node to its predecessor's. */
typedef struct packed_node
{
    litryn_u32 candidate, next;
} packed_node;

#define LINK_NONE UINT32_MAX
#define LINK_END (UINT32_MAX - 1u)
#define LINK_PLACE 0x80000000u
#define LINK_INDEX 0x7fffffffu

/* The next state on a state's completion while a search is kept (litryn_optimizer_onward.next): its
 * index; NEXT_TAIL past the checkpoint converged at, where the completion is the tail's. */
#define NEXT_TAIL (UINT32_MAX - 1u)
#define NEXT_NONE UINT32_MAX

typedef struct litryn_optimizer_kept_chunk
{
    litryn_allocator allocator;
    size_t references, size;
    size_t candidate, end, reached, retired_start, back, reach, crossing;
    litryn_u64 most_score, most_overflow;
    litryn_u64 base_score, base_overflow;
    size_t base_automatic, base_discretionaries, base_lines;
    litryn_u32 base_parts;
    litryn_optimizer_ahead base_ahead;
    litryn_layout_unit patch_hang;
    size_t group_count, state_count, step_count;
    packed_group *groups;
    packed_state *states;
    packed_step *steps;
    packed_ahead *ahead; /* For each state; NULL: none kept. */
    litryn_u32 *links;   /* For each state, with `ahead`. */
    litryn_u32 *ways;    /* For each state of the next chunk's frontier. */
    packed_node *nodes;  /* Of the completions, then of the ways. */
    size_t way_count, node_count;
} chunk;

static bool narrow(size_t v, litryn_u32 *out)
{
    *out = v == SIZE_MAX ? UINT32_MAX : (litryn_u32)v;
    return v == SIZE_MAX || v < UINT32_MAX;
}

static size_t wide(litryn_u32 v)
{
    return v == UINT32_MAX ? SIZE_MAX : v;
}

static kept_group group_in(const chunk *c, size_t i)
{
    const packed_group g = c->groups[i];
    return (kept_group){.candidate = wide(g.candidate),
                        .count = g.count & ~MIDPOINT,
                        .midpoint = (g.count & MIDPOINT) != 0};
}

static kept_step step_in(const chunk *c, size_t i)
{
    const packed_step k = c->steps[i];
    return (kept_step){.candidate = wide(k.candidate),
                       .automatic = wide(k.automatic),
                       .discretionaries = wide(k.discretionaries),
                       .lines = wide(k.lines),
                       .expansion_range = {wide(k.range_start), wide(k.range_end)},
                       .left_splice_floor = wide(k.splice_floor),
                       .hyphens = k.hyphens,
                       .fitness = k.fitness,
                       .tolerance = k.tolerance,
                       .flags = k.flags,
                       .use = k.use,
                       .record_count = k.record_count};
}

/* A kept search's checkpoint: its chunk, moved by `shift`, and what holds of it in this search
 * (PARAGRAPH_OPTIMIZATION "Cost to go").
 *
 * EXACT: its frontier's totals are this search's, as a search of this text from its start would
 * find them. Past a convergence by cost to go only the selection's states are: the others are the
 * converged-on search's totals, all moved by the offset of the state the selection crosses from.
 * Such a record still describes a real search, the earlier one moved by one offset over the same
 * text ahead, so a later convergence compares against it soundly: by one offset, every later
 * decision compares two totals that moved alike, which that search made alike; by cost to go,
 * only the selection state's total and the costs to go are read, and those hold. What it may not
 * do is give live predecessors: a search resuming from it (resume_at) would take another search's
 * totals as this text's, so only EXACT entries are loaded, and verification compares the totals of
 * the others' states only where both records are EXACT.
 *
 * AHEAD: its chunk's costs to go and completions are this text's: lost where a head's entry is
 * copied, since the text ahead of it changed.
 *
 * `selection`: the selection's steps from the checkpoint, the frontier state it crosses from and
 * that state's totals, moved by `selection_shift`, where they are not the chunk's own (NULL: they
 * are). Past a convergence by another state's completion the chunk's frontier is the converged-on
 * search's: such an entry is not EXACT, and no search converges on it by one offset, as its
 * frontier moved alike selects that search's selection, not this one. Before the checkpoint a
 * search resumed at, where its selection came another way ("Ways"), the entry stays EXACT, and its
 * frontier moved alike selects this one. */
typedef struct kept_entry
{
    chunk *chunk, *selection;
    shift shift, selection_shift;
    unsigned char flags;
} kept_entry;

/* The chunk holding entry e's selection, and the shift it is read with. */
static const chunk *selection_of(const kept_entry *e)
{
    return e->selection ? e->selection : e->chunk;
}

static shift selection_shift_of(const kept_entry *e)
{
    return e->selection ? e->selection_shift : e->shift;
}

enum
{
    ENTRY_EXACT = 1,
    ENTRY_AHEAD = 2
};

/* A slot of the candidate a logging search is at, as admission tells slots apart there, and where
 * it stands once they are put in order. */
typedef struct slot_key
{
    const litryn_compose_prefix *prefix;
    size_t lines, at;
    litryn_u32 hyphens;
    litryn_paragraph_fitness fitness;
    bool discretionary;
} slot_key;

/* The searches made for one paragraph share its shaping, its results with it, its spacing and
 * first lines. They can outlive its plan. */
typedef struct kept_text
{
    litryn_allocator allocator;
    size_t references;
    held_text held;
    litryn_rows spacing;
    litryn_optimizer_first_lines first_lines;
} kept_text;

/* One search of a paragraph kept: what it read beside the text and its
 * checkpoints. The searches of one making of a paragraph, one for each it ran, form one list from
 * the last (`next`), which its plan holds: the paragraph's kept record. */
struct litryn_optimizer_resume
{
    litryn_allocator allocator;
    size_t references;
    size_t candidates, base;
    /* Whether it selected: a search that reached no end (a tolerance pass that fails), or that
     * restarted where retirement's exchange did not hold (with `restarted`, else COMPLETE), keeps
     * its checkpoints alone. */
    bool selected;
    litryn_optimizer_bound restarted;
    litryn_u64 end_score, end_overflow; /* What its selection ends with. */
    litryn_u32 end_parts;
    kept_text *text;
    const litryn_optimizer_resume *next;
    unsigned char *context; /* As litryn_optimizer_resumption.context. */
    size_t context_end[LITRYN_OPTIMIZER_CONTEXT_PARTS];
    kept_entry *entries;
    size_t entry_count;
};

/* Retirement's start before the paragraph (litryn_optimizer_kept_frontier.retired_start). */
#define BEFORE LITRYN_KEPT_BEFORE

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

static size_t maximum(size_t a, size_t b)
{
    return a > b ? a : b;
}

static litryn_u64 maximum_u64(litryn_u64 a, litryn_u64 b)
{
    return a > b ? a : b;
}

/* ---- Shifts: a kept value as another search has it. ---- */

static void add_score(litryn_u64 *score, litryn_u32 *parts, litryn_u64 s, litryn_u32 p)
{
    litryn_u32 sum = *parts + p;
    litryn_u64 carry = 0;
    if (sum >= LITRYN_PARAGRAPH_DEMERIT_PARTS)
    {
        sum -= LITRYN_PARAGRAPH_DEMERIT_PARTS;
        carry = 1;
    }
    *score += s + carry;
    *parts = sum;
}

static kept_state state_in(const chunk *c, size_t i)
{
    const packed_state k = c->states[i];
    kept_state out = {.score = c->base_score,
                      .parts = c->base_parts,
                      .overflow = c->base_overflow + k.overflow,
                      .automatic = c->base_automatic + k.automatic,
                      .discretionaries = c->base_discretionaries + k.discretionaries,
                      .lines = c->base_lines + k.lines,
                      .from = wide(k.from),
                      .prior = k.prior == UINT16_MAX ? UINT32_MAX : k.prior,
                      .hyphens = k.hyphens,
                      .fitness = (unsigned char)(k.facts >> FITNESS_SHIFT),
                      .flags = (unsigned char)(k.facts & ((1u << FITNESS_SHIFT) - 1))};
    add_score(&out.score, &out.parts, k.score, k.parts);
    return out;
}

static shift compose(shift a, shift z)
{
    shift s = {.bytes = a.bytes + z.bytes,
               .candidates = a.candidates + z.candidates,
               .lines = a.lines + z.lines,
               .automatic = a.automatic + z.automatic,
               .discretionaries = a.discretionaries + z.discretionaries,
               .score = a.score,
               .overflow = a.overflow + z.overflow,
               .parts = a.parts};
    add_score(&s.score, &s.parts, z.score, z.parts);
    return s;
}

static size_t moved(size_t at, size_t by)
{
    return at == SIZE_MAX ? SIZE_MAX : at + by;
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

/* ---- The kept search. ---- */

static void chunk_let_go(chunk *c)
{
    if (c && !--c->references)
    {
        litryn_deallocate(c->allocator, c, c->size, _Alignof(chunk));
    }
}

void litryn_optimizer_resume_hold(const litryn_optimizer_resume *r)
{
    if (r)
    {
        ++((litryn_optimizer_resume *)r)->references;
    }
}

static void kept_text_let_go(kept_text *t)
{
    if (t && !--t->references)
    {
        const litryn_allocator a = t->allocator;
        litryn_driver_sequence_drop(t->spacing.sequence);
        text_let_go(&t->held);
        litryn_deallocate(a, t, sizeof(*t), _Alignof(kept_text));
    }
}

static void resume_release(litryn_optimizer_resume *r)
{
    const litryn_allocator a = r->allocator;
    kept_text_let_go(r->text);
    for (size_t i = 0; i < r->entry_count; ++i)
    {
        chunk_let_go(r->entries[i].chunk);
        chunk_let_go(r->entries[i].selection);
    }
    if (r->entries)
    {
        litryn_deallocate(a, r->entries, r->entry_count * sizeof(kept_entry), _Alignof(kept_entry));
    }
    if (r->context)
    {
        litryn_deallocate(a, r->context, r->context_end[LITRYN_OPTIMIZER_CONTEXT_SEARCH], 1);
    }
    litryn_deallocate(a, r, sizeof(*r), _Alignof(litryn_optimizer_resume));
}

void litryn_optimizer_resume_let_go(const litryn_optimizer_resume *held)
{
    /* Along the list, each search the last reference to the next. */
    for (litryn_optimizer_resume *r = (litryn_optimizer_resume *)held; r && !--r->references;)
    {
        litryn_optimizer_resume *next = (litryn_optimizer_resume *)r->next;
        resume_release(r);
        r = next;
    }
}

void litryn_optimizer_resume_add(litryn_optimizer_resume **list, litryn_optimizer_resumption *x)
{
    if (x->kept)
    {
        x->kept->next = *list;
        *list = x->kept;
        x->kept = NULL;
    }
}

litryn_result litryn_optimizer_resumption_init(litryn_optimizer_resumption *x, litryn_allocator a)
{
    *x = (litryn_optimizer_resumption){.head_plan = SIZE_MAX,
                                       .tail_plan = SIZE_MAX,
                                       .head_entry = SIZE_MAX,
                                       .settled = SIZE_MAX,
                                       .converged = SIZE_MAX,
                                       .input_paragraph = SIZE_MAX,
                                       .compared_paragraph = SIZE_MAX};
    TRY(litryn_vector_init(&x->context, a, 1, 1));
    TRY(litryn_vector_init(&x->marks, a, sizeof(litryn_optimizer_kept_mark),
                           _Alignof(litryn_optimizer_kept_mark)));
    TRY(litryn_vector_init(&x->groups, a, sizeof(kept_group), _Alignof(kept_group)));
    TRY(litryn_vector_init(&x->states, a, sizeof(kept_state), _Alignof(kept_state)));
    TRY(litryn_vector_init(&x->live, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->path, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->frontier, a, sizeof(kept_state), _Alignof(kept_state)));
    TRY(litryn_vector_init(&x->edges, a, sizeof(litryn_optimizer_logged_edge),
                           _Alignof(litryn_optimizer_logged_edge)));
    TRY(litryn_vector_init(&x->overflows, a, sizeof(litryn_optimizer_logged_overflow),
                           _Alignof(litryn_optimizer_logged_overflow)));
    TRY(litryn_vector_init(&x->alias, a, sizeof(litryn_u32), _Alignof(litryn_u32)));
    TRY(litryn_vector_init(&x->slots, a, sizeof(slot_key), _Alignof(slot_key)));
    TRY(litryn_vector_init(&x->onward, a, sizeof(onward), _Alignof(onward)));
    TRY(litryn_vector_init(&x->marked, a, sizeof(onward), _Alignof(onward)));
    litryn_vector *words[] = {&x->where, &x->memo, &x->touched, &x->stack, &x->links};
    for (size_t i = 0; i < sizeof(words) / sizeof(*words); ++i)
    {
        TRY(litryn_vector_init(words[i], a, sizeof(litryn_u32), _Alignof(litryn_u32)));
    }
    TRY(litryn_vector_init(&x->nodes, a, sizeof(packed_node), _Alignof(packed_node)));
    TRY(litryn_vector_init(&x->chain, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->crossings, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->passed, a, sizeof(size_t), _Alignof(size_t)));
    x->completion = x->joined = x->left = SIZE_MAX;
    return LITRYN_OK;
}

void litryn_optimizer_resumption_destroy(litryn_optimizer_resumption *x)
{
    litryn_driver_sequence_drop(x->spacing.sequence);
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = NULL;
    litryn_vector *v[] = {&x->context,   &x->marks,    &x->groups, &x->states,    &x->live,
                          &x->path,      &x->frontier, &x->edges,  &x->overflows, &x->alias,
                          &x->slots,     &x->onward,   &x->marked, &x->where,     &x->memo,
                          &x->nodes,     &x->touched,  &x->stack,  &x->links,     &x->chain,
                          &x->crossings, &x->passed};
    for (size_t i = 0; i < sizeof(v) / sizeof(*v); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
}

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

/* The staged plan supplies how the paragraph is set, and its key its policy, to every
 * pass. Only the search settings and measures vary. None
 * of these names a position in the story, so a
 * paragraph moved by an edit before it resumes as one edited in place. False: this search keeps
 * nothing and resumes nothing, as one that bars a hyphen from a column's end (across_barred),
 * which follows from where its lines stand. */
static litryn_result inputs(builder *b, size_t pi, const state *summary,
                            litryn_optimizer_bound kind, litryn_optimizer_resumption *x,
                            bool *eligible)
{
    *eligible = false;
    const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(&b->text, pi);
    const litryn_paragraph_key *key = litryn_paragraph_key_of(&p);
    litryn_optimizer_key_part setup;
    /* A cap with no width sets letters otherwise and no line, so none tells where they end. */
    if (!litryn_optimizer_reuse_context(b, &setup) || !p.logical_length ||
        b->options.retirement_oracle || b->options.complete_traversal || b->unbroken ||
        b->across_count || (p.has_cap && !b->cap_lines))
    {
        return LITRYN_OK;
    }
    x->first_lines = (litryn_optimizer_first_lines){
        .lines = maximum(b->cap_lines, 1),
        .end = maximum(b->cap_lines ? b->cap_end - p.logical_start : 0,
                       b->first_end != SIZE_MAX ? b->first_end - p.logical_start : 0)};
    if (x->input_paragraph != pi)
    {
        x->input_paragraph = pi;
        ++b->report.interactive.resume_inputs;
    }
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_vector *v = &x->context;
    litryn_vector_clear(v);
    const unsigned char *policy = litryn_paragraph_key_bytes(key);
    TRY(stretch(v, policy, key->own));
    TRY(stretch(v, setup.data, setup.own));
    /* The policy and its certificates apply to the shaping in every pass. Only the
     * search below them depends on the active measure, pass or incoming score. */
    const litryn_u64 shared[] = {
        p.base_level,
        x->originals,
        x->bounded,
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
    x->context_end[LITRYN_OPTIMIZER_CONTEXT_LINES] = v->length;
    const litryn_u64 measures[] = {(litryn_u64)b->first_measure, (litryn_u64)b->cap_measure};
    TRY(stretch(v, policy + key->own, key->length - key->own));
    TRY(stretch(v, setup.data + setup.own, setup.length - setup.own));
    TRY(numbers(v, measures, sizeof(measures) / sizeof(*measures)));
    x->context_end[LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES] = v->length;
    const litryn_u64 fields[] = {
        b->pass,
        b->hyphen_free,
        kind,
        summary->score,
        summary->parts,
        summary->overflow,
        summary->automatic,
        summary->discretionaries,
        summary->lines,
        (litryn_u64)b->body_measure,
        (litryn_u64)b->paragraph_indent,
    };
    TRY(numbers(v, fields, sizeof(fields) / sizeof(*fields)));
    x->context_end[LITRYN_OPTIMIZER_CONTEXT_SEARCH] = v->length;
    *eligible = true;
    return LITRYN_OK;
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
 * litryn_optimizer_zone_barred, and a state's line takes its word from this search's candidate). */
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

/* A kept byte where this text has it, never before its start (zero where the edit removed what
 * held it). */
static size_t moved_byte(size_t x, size_t d)
{
    return d > SIZE_MAX / 2 && x < (size_t)0 - d ? 0 : x + d;
}

static void later(size_t *last, size_t now_end, size_t was_end, size_t d)
{
    const size_t was = moved_byte(was_end, d);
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
            if (moved_byte(u.end, bytes) <= *last && w.end <= *last)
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

/* Whether a kept search and this one read the same of a part of their contexts. */
static bool same_context(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x,
                         litryn_optimizer_context_part part)
{
    const size_t was = part ? r->context_end[part - 1] : 0;
    const size_t now = part ? x->context_end[part - 1] : 0;
    const size_t length = x->context_end[part] - now;
    return r->context_end[part] - was == length &&
           !memcmp(r->context + was, (const unsigned char *)x->context.data + now, length);
}

/* A pass can use the same text and spacing even if it cannot start at the other
 * search's checkpoints. Prefer a complete match, then the common inputs. What only
 * the first lines read is not asked of a search taken past them (`tail`). */
static const litryn_optimizer_resume *search_of(const litryn_optimizer_resume *r,
                                                const litryn_optimizer_resumption *x, bool tail,
                                                bool *exact)
{
    *exact = false;
    const litryn_optimizer_resume *common = NULL;
    for (; r; r = r->next)
    {
        if (!same_context(r, x, LITRYN_OPTIMIZER_CONTEXT_LINES) ||
            !(tail || same_context(r, x, LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES)))
        {
            continue;
        }
        if (same_context(r, x, LITRYN_OPTIMIZER_CONTEXT_SEARCH))
        {
            *exact = true;
            return r;
        }
        if (!x->spacing.sequence && r->text->spacing.sequence)
        {
            common = r;
        }
    }
    return common;
}

/* Whole rows only, within the same input proof as the search. An unchanged paragraph
 * can supply both ends, but the stage must take each row just once. */
static litryn_row_edge shared_rows(const kept_text *old, const reading *now, size_t at, bool tail)
{
    const litryn_blocks *rows = now->view.rows;
    const size_t count =
        old->spacing.sequence ? shared_records(&old->held, now, tail, WHOLE_ROWS) : 0;
    if (!count)
    {
        return (litryn_row_edge){0};
    }
    const size_t within =
        tail ? rows->count - (at ? litryn_blocks_find(rows, LITRYN_SHAPE_BYTES, at - 1) + 1 : 0)
        : at >= rows->total[LITRYN_SHAPE_BYTES] ? rows->count
                                                : litryn_blocks_find(rows, LITRYN_SHAPE_BYTES, at);
    return (litryn_row_edge){&old->spacing, minimum(count, within)};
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

/* The head's checkpoint the search resumes at (x->head_entry): the last every edge before which
 * read only what is before the change, whose frontier's states take their prefixes again from edges
 * composed alone. */
static void resume_at(litryn_optimizer_resumption *x)
{
    const litryn_optimizer_resume *head = x->head;
    size_t reach = 0;
    for (size_t i = 0; i < head->entry_count; ++i)
    {
        const chunk *c = head->entries[i].chunk;
        if (i && reach <= x->change)
        {
            /* A search resumes only from totals this text's search would find. */
            bool loadable = (head->entries[i].flags & ENTRY_EXACT) != 0;
            for (size_t k = 0; k < c->state_count && loadable; ++k)
            {
                const kept_state ks = state_in(c, k);
                loadable = !(ks.flags & LITRYN_KEPT_FROM_PREFIX) || ks.prior != UINT32_MAX;
            }
            if (loadable)
            {
                x->head_entry = i;
                x->candidate = c->candidate + head->entries[i].shift.candidates;
            }
        }
        reach = maximum(reach, c->reach + head->entries[i].shift.bytes);
        if (reach > x->change)
        {
            break;
        }
    }
}

litryn_result litryn_optimizer_resume_find(builder *b, size_t last, size_t start,
                                           const state *summary, litryn_optimizer_bound kind,
                                           litryn_optimizer_resumption *x)
{
    x->start = start;
    x->base = summary->lines;
    x->head = x->tail = NULL;
    x->head_plan = x->tail_plan = x->head_entry = SIZE_MAX;
    x->candidate = 0;
    x->change = 0;
    x->settled = SIZE_MAX;
    x->shift = (shift){0};
    x->keep = false;
    const size_t pi = b->candidates->paragraph;
    if (last + 1 != b->candidates->count || !litryn_optimizer_reuse_resuming(b))
    {
        return LITRYN_OK;
    }
    TRY(inputs(b, pi, summary, kind, x, &x->keep));
    if (!x->keep)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_resume *head = NULL;
    const litryn_optimizer_resume *tail = NULL;
    size_t head_plan = SIZE_MAX;
    size_t tail_plan = SIZE_MAX;
    litryn_optimizer_reuse_resumes(b, pi, &head, &head_plan, &tail, &tail_plan);
    bool restart, converge;
    head = search_of(head, x, false, &restart);
    tail = search_of(tail, x, true, &converge);
    if (!head && !tail)
    {
        return LITRYN_OK;
    }
    held_text text;
    TRY(text_hold(b, pi, &text));
    litryn_typesetting_near was_near;
    litryn_typesetting_near now_near;
    reading was;
    reading now;
    text_read(&text, &now_near, &now);
    now.origin = text.id ? litryn_typesetting_origin_at(b->request->typesetting, pi) : NULL;
    /* The searches of one making share its text: compared once for this paragraph. */
    if (x->compared_paragraph != pi || x->compared_candidates != b->candidates->count)
    {
        x->compared_paragraph = pi;
        x->compared_candidates = b->candidates->count;
        x->head_text = x->tail_text = NULL;
    }
    if (head)
    {
        if (x->head_text != head->text)
        {
            x->head_text = head->text;
            x->head_differs = text.length;
            text_read(&head->text->held, &was_near, &was);
            head_difference(&was, &now, &x->head_differs, &b->report.interactive);
            x->head_differs =
                same_styles(&was, &now, false, x->head_differs, &b->report.interactive);
        }
        size_t at = x->head_differs;
        /* Back from the first difference by the context a patch's shaping is given. */
        at = scalar_byte(&now, at, true);
        /* The last checkpoint every edge before which read only what is before `at`, whose
         * frontier's states take their prefixes again from edges composed alone. */
        x->before = shared_rows(head->text, &now, at, false);
        if (restart)
        {
            x->change = at;
            x->head = head;
            x->head_plan = head_plan;
            resume_at(x);
        }
    }
    if (tail)
    {
        text_read(&tail->text->held, &was_near, &was);
        const size_t was_scalars = was.view.scalar_count;
        const size_t now_scalars = now.view.scalar_count;
        size_t d[7] = {now_scalars - was_scalars,
                       now.view.grapheme_count - was.view.grapheme_count,
                       now.view.glyph_count - was.view.glyph_count,
                       now.view.cluster_count - was.view.cluster_count,
                       now.view.run_count - was.view.run_count,
                       text.length - was.text->length};
        /* Items: the last scalars' items differ by the items the edit added. */
        if (now_scalars && was_scalars)
        {
            d[6] = litryn_typesetting_scalar_at(&now.view, now_scalars - 1).item -
                   litryn_typesetting_scalar_at(&was.view, was_scalars - 1).item;
        }
        if (x->tail_text != tail->text)
        {
            x->tail_text = tail->text;
            x->tail_differs = 0;
            tail_difference(&was, &now, d, &x->tail_differs, &b->report.interactive);
            x->tail_differs =
                text.length - same_styles(&was, &now, true, text.length - x->tail_differs,
                                          &b->report.interactive);
        }
        /* On from the last difference, and from the text either paragraph sets for its first lines,
         * by the context a patch's shaping is given. */
        const size_t own =
            maximum(x->first_lines.end, moved_byte(tail->text->first_lines.end, d[5]));
        const size_t from = scalar_byte(&now, maximum(x->tail_differs, own), false);
        if (from <= text.length)
        {
            x->after = shared_rows(tail->text, &now, from, true);
            x->after.count = minimum(x->after.count, text.rows.count - x->before.count);
        }
        if (converge && from != SIZE_MAX)
        {
            x->settled = from;
            x->tail_plan = tail_plan;
            x->tail = tail;
            x->shift = (shift){.bytes = d[5], .candidates = last + 1 - tail->candidates};
            /* The first checkpoint from which every edge reads only settled bytes. */
            x->next_tail = tail->entry_count;
            /* Equal runs can make the unchanged head and tail overlap. Keep each boundary
             * once. A mark already in the head must not also move forward with the tail
             * on every insertion. */
            const size_t first = tail == x->head && x->head_entry != SIZE_MAX && x->shift.candidates
                                     ? x->head_entry + 1
                                     : 0;
            for (size_t i = tail->entry_count; i > first; --i)
            {
                const chunk *c = tail->entries[i - 1].chunk;
                if (c->back != SIZE_MAX &&
                    moved_byte(c->back + tail->entries[i - 1].shift.bytes, x->shift.bytes) < from)
                {
                    break;
                }
                x->next_tail = i - 1;
            }
        }
    }
    text_let_go(&text);
    return LITRYN_OK;
}

/* ---- Checkpoints and steps. ---- */

/* How many steps of its selection a kept search holds past checkpoint i. One that selected nothing
 * has none, though the chunks it shares with others (the head's before the edit, the tail's past a
 * convergence) hold the steps those selected. */
static size_t steps_past(const litryn_optimizer_resume *r, size_t i)
{
    return r->selected ? selection_of(&r->entries[i])->step_count : 0;
}

bool litryn_optimizer_resume_selected(const litryn_optimizer_resume *r)
{
    return r->selected;
}

litryn_optimizer_bound litryn_optimizer_resume_restarted(const litryn_optimizer_resume *r)
{
    return r->restarted;
}

size_t litryn_optimizer_resume_checkpoints(const litryn_optimizer_resume *r)
{
    return r ? r->entry_count : 0;
}

void litryn_optimizer_resume_checkpoint(const litryn_optimizer_resume *r, size_t i,
                                        litryn_optimizer_kept_frontier *f)
{
    const chunk *c = r->entries[i].chunk;
    const shift z = r->entries[i].shift;
    *f = (litryn_optimizer_kept_frontier){
        .candidate = c->candidate + z.candidates,
        .end = c->end + z.candidates,
        .reached = c->reached + z.lines,
        .retired_start = c->retired_start == BEFORE ? BEFORE : c->retired_start + z.bytes,
        .chunk = c,
        .group_count = c->group_count,
        .state_count = c->state_count,
        .back = c->back == SIZE_MAX ? SIZE_MAX : c->back + z.bytes,
        .reach = c->reach + z.bytes,
        .patch_hang = c->patch_hang,
        .most_score = c->most_score + z.score,
        .most_overflow = c->most_overflow + z.overflow,
        .crossing = r->selected ? selection_of(&r->entries[i])->crossing : SIZE_MAX,
        .selection = r->entries[i].selection,
        .shift = z,
        .selection_shift = selection_shift_of(&r->entries[i])};
}

litryn_optimizer_kept_group litryn_optimizer_kept_group_at(const litryn_optimizer_kept_frontier *f,
                                                           size_t i)
{
    litryn_optimizer_kept_group g = group_in(f->chunk, i);
    g.candidate = moved(g.candidate, f->shift.candidates);
    return g;
}

litryn_optimizer_kept_state litryn_optimizer_kept_state_at(const litryn_optimizer_kept_frontier *f,
                                                           size_t i)
{
    shift z = f->shift;
    kept_state k = state_in(f->chunk, i);
    if (f->selection && i == f->crossing)
    {
        /* The selection's state: its totals the selection's own. */
        const kept_state own = state_in(f->selection, 0);
        k.score = own.score;
        k.parts = own.parts;
        k.overflow = own.overflow;
        k.automatic = own.automatic;
        k.discretionaries = own.discretionaries;
        k.lines = own.lines;
        const shift y = f->selection_shift;
        z.score = y.score;
        z.parts = y.parts;
        z.overflow = y.overflow;
        z.automatic = y.automatic;
        z.discretionaries = y.discretionaries;
        z.lines = y.lines;
    }
    add_score(&k.score, &k.parts, z.score, z.parts);
    k.overflow += z.overflow;
    k.automatic += z.automatic;
    k.discretionaries += z.discretionaries;
    k.lines += z.lines;
    k.from = moved(k.from, f->shift.candidates);
    return k;
}

static kept_step step_moved(kept_step k, shift z)
{
    k.candidate += z.candidates;
    k.automatic += z.automatic;
    k.discretionaries += z.discretionaries;
    k.lines += z.lines;
    k.expansion_range.start += k.flags & LITRYN_KEPT_FAST ? z.bytes : 0;
    k.expansion_range.end += k.flags & LITRYN_KEPT_FAST ? z.bytes : 0;
    k.left_splice_floor += k.use & LITRYN_KEPT_SPLICE_FLOOR ? z.bytes : 0;
    return k;
}

bool litryn_optimizer_resume_next_step(const litryn_optimizer_resume *r, size_t *entry,
                                       size_t *index, kept_step *out)
{
    while (*entry < r->entry_count && *index >= steps_past(r, *entry))
    {
        ++*entry;
        *index = 0;
    }
    if (*entry >= r->entry_count)
    {
        return false;
    }
    const kept_entry *e = &r->entries[*entry];
    *out = step_moved(step_in(selection_of(e), (*index)++), selection_shift_of(e));
    return true;
}

bool litryn_optimizer_resume_last_step(const litryn_optimizer_resume *r, size_t from,
                                       kept_step *out)
{
    for (size_t e = r->entry_count; e > from; --e)
    {
        const kept_entry *past = &r->entries[e - 1];
        const size_t steps = steps_past(r, e - 1);
        if (steps)
        {
            *out = step_moved(step_in(selection_of(past), steps - 1), selection_shift_of(past));
            return true;
        }
    }
    return false;
}

/* The kept selection's step at candidate `at` and the candidate of the one before it (SIZE_MAX: the
 * paragraph's start); false where it has none there. */
static bool resume_step_at(const litryn_optimizer_resume *r, size_t at, kept_step *out,
                           size_t *previous)
{
    /* The checkpoint whose candidates hold it, then the step there and the one before it. */
    size_t low = 0;
    size_t high = r->entry_count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        const kept_entry *e = &r->entries[mid];
        if (e->chunk->end + e->shift.candidates <= at)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (low == r->entry_count)
    {
        return false;
    }
    const kept_entry *e = &r->entries[low];
    const chunk *c = selection_of(e);
    const size_t in = at - selection_shift_of(e).candidates;
    const size_t steps = steps_past(r, low);
    size_t lo = 0;
    size_t hi = steps;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (wide(c->steps[mid].candidate) < in)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == steps || wide(c->steps[lo].candidate) != in)
    {
        return false;
    }
    *out = step_moved(step_in(c, lo), selection_shift_of(e));
    *previous = SIZE_MAX;
    if (lo)
    {
        *previous = wide(c->steps[lo - 1].candidate) + selection_shift_of(e).candidates;
        return true;
    }
    for (size_t i = low; i > 0; --i)
    {
        const kept_entry *before = &r->entries[i - 1];
        const size_t held = steps_past(r, i - 1);
        if (held)
        {
            *previous = wide(selection_of(before)->steps[held - 1].candidate) +
                        selection_shift_of(before).candidates;
            break;
        }
    }
    return true;
}

/* ---- Keeping a search as it runs. ---- */

void litryn_optimizer_resume_begin(litryn_optimizer_resumption *x)
{
    x->logging = x->keep && x->key_local;
    x->ahead_converged = false;
    x->completion = x->joined = x->left = SIZE_MAX;
    litryn_vector_clear(&x->edges);
    litryn_vector_clear(&x->overflows);
    litryn_vector_clear(&x->alias);
    litryn_vector_clear(&x->marks);
    litryn_vector_clear(&x->groups);
    litryn_vector_clear(&x->states);
    litryn_vector_clear(&x->live);
    x->layout_at = 0;
    x->converged = SIZE_MAX;
    x->prefix = x->prefix_at = x->loaded = x->loaded_count = 0;
    x->crossed = SIZE_MAX;
    x->offset = (shift){0};
}

bool litryn_optimizer_resume_due(litryn_optimizer_resumption *x, size_t ci, size_t reached,
                                 bool parked, size_t *tail)
{
    *tail = SIZE_MAX;
    if (x->layout)
    {
        if (x->layout_at < x->layout_count && x->layout[x->layout_at] == ci)
        {
            ++x->layout_at;
            return true;
        }
        return false;
    }
    const litryn_optimizer_resume *t = x->tail;
    size_t next = SIZE_MAX;
    while (t && x->settled != SIZE_MAX && x->next_tail < t->entry_count)
    {
        const kept_entry *entry = &t->entries[x->next_tail];
        const size_t was = entry->chunk->candidate + entry->shift.candidates;
        const size_t at = was + x->shift.candidates;
        if (at == ci)
        {
            *tail = x->next_tail++;
            return true;
        }
        if (at > ci)
        {
            /* A mark moving back leaves no growing gap. Keep the ordinary spacing
             * up to it, so a later search can still resume before the edit. */
            if (at >= was)
            {
                next = at;
            }
            break;
        }
        ++x->next_tail;
    }
    if (!x->marks.length)
    {
        return true;
    }
    const litryn_optimizer_kept_mark *last =
        &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
    const size_t frontier =
        last->state_count *
            (sizeof(packed_state) + (x->logging ? sizeof(packed_ahead) + sizeof(litryn_u32) : 0)) +
        last->group_count * sizeof(packed_group);
    /* A parked pass may examine many ends without reaching another line. Use candidate
     * distance between its marks. On either scale leave room for the settled mark ahead,
     * or repeated insertions will add a new mark just before it on every edit. Never
     * defer a mark by more than one interval of lines. */
    const size_t lines = maximum(KEPT_LINES, frontier / KEPT_LINE_BYTES);
    const size_t advanced = reached > last->reached ? reached - last->reached : 0;
    const size_t stride = maximum(KEPT_LINE_BYTES, frontier);
    const size_t span = ci - last->candidate;
    const size_t gap = next - ci;
    return (advanced >= lines && (gap >= span || advanced / 2 >= lines)) ||
           (parked && x->key_local && span >= stride && gap >= stride);
}

litryn_result litryn_optimizer_resume_mark(litryn_optimizer_resumption *x, size_t ci,
                                           size_t reached, size_t retired_start, size_t group_count,
                                           size_t state_count)
{
    const litryn_optimizer_kept_mark mark = {.candidate = ci,
                                             .reached = reached,
                                             .retired_start = retired_start,
                                             .group_at = x->groups.length - group_count,
                                             .group_count = group_count,
                                             .state_at = x->states.length - state_count,
                                             .state_count = state_count};
    return litryn_vector_append(&x->marks, &mark, 1);
}

void litryn_optimizer_resume_looked(litryn_optimizer_resumption *x,
                                    const litryn_optimizer_looked *looked)
{
    litryn_optimizer_resume_most(x, looked->most_score, looked->most_overflow);
    if (x->marks.length)
    {
        litryn_optimizer_kept_mark *m =
            &((litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
        m->looked = maximum(m->looked, looked->last + 1);
    }
}

void litryn_optimizer_resume_most(litryn_optimizer_resumption *x, litryn_u64 score,
                                  litryn_u64 overflow)
{
    if (x->marks.length)
    {
        litryn_optimizer_kept_mark *m =
            &((litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
        m->most_score = maximum_u64(m->most_score, score);
        m->most_overflow = maximum_u64(m->most_overflow, overflow);
    }
}

/* Whether score a with its parts is below z with its. */
static bool score_below(litryn_u64 a, litryn_u32 a_parts, litryn_u64 z, litryn_u32 z_parts)
{
    return a < z || (a == z && a_parts < z_parts);
}

/* The difference a - z of two scores with their parts, as one fixed-point number. */
static void score_difference(litryn_u64 a, litryn_u32 a_parts, litryn_u64 z, litryn_u32 z_parts,
                             litryn_u64 *score, litryn_u32 *parts)
{
    *score = a - z;
    if (a_parts >= z_parts)
    {
        *parts = a_parts - z_parts;
    }
    else
    {
        *parts = a_parts + LITRYN_PARAGRAPH_DEMERIT_PARTS - z_parts;
        --*score;
    }
}

/* ---- Cost to go. ---- */

typedef litryn_optimizer_logged_edge logged_edge;
typedef litryn_optimizer_logged_overflow logged_overflow;

/* The log ends: this search keeps no cost to go. */
static void stop_logging(litryn_optimizer_resumption *x)
{
    x->logging = false;
    litryn_vector_clear(&x->edges);
    litryn_vector_clear(&x->overflows);
    litryn_vector_clear(&x->alias);
}

/* Releases the log's storage: it lives only while its search runs. */
static void release_log(litryn_optimizer_resumption *x)
{
    litryn_vector *v[] = {&x->edges, &x->overflows, &x->alias,   &x->slots, &x->onward, &x->marked,
                          &x->where, &x->memo,      &x->touched, &x->stack, &x->nodes,  &x->links};
    for (size_t i = 0; i < sizeof(v) / sizeof(*v); ++i)
    {
        const litryn_allocator a = v[i]->allocator;
        const size_t size = v[i]->element_size;
        const size_t align = v[i]->alignment;
        litryn_vector_destroy(v[i]);
        (void)litryn_vector_init(v[i], a, size, align); /* Allocates nothing. */
    }
}

litryn_result litryn_optimizer_resume_log(litryn_optimizer_resumption *x, size_t from,
                                          const state *previous, const state *next)
{
    if (!x->logging)
    {
        return LITRYN_OK;
    }
    litryn_u64 score = 0;
    litryn_u32 parts = 0;
    score_difference(next->score, next->parts, previous->score, previous->parts, &score, &parts);
    const size_t automatic = next->automatic - previous->automatic;
    const size_t discretionaries = next->discretionaries - previous->discretionaries;
    const size_t lines = next->lines - previous->lines;
    if (from >= UINT32_MAX || automatic > UCHAR_MAX || discretionaries > UCHAR_MAX ||
        lines > UCHAR_MAX || x->edges.length >= UINT32_MAX)
    {
        stop_logging(x);
        return LITRYN_OK;
    }
    const logged_edge e = {.score = score,
                           .from = (litryn_u32)from,
                           .to = UINT32_MAX,
                           .parts = parts,
                           .automatic = (unsigned char)automatic,
                           .discretionaries = (unsigned char)discretionaries,
                           .lines = (unsigned char)lines,
                           .overflows = next->overflow != previous->overflow};
    if (e.overflows)
    {
        const logged_overflow o = {.edge = x->edges.length,
                                   .overflow = next->overflow - previous->overflow};
        TRY(litryn_vector_append(&x->overflows, &o, 1));
    }
    return litryn_vector_append(&x->edges, &e, 1);
}

void litryn_optimizer_resume_logged(litryn_optimizer_resumption *x, size_t admitted)
{
    if (!x->logging)
    {
        return;
    }
    if (admitted >= UINT32_MAX || !x->edges.length)
    {
        stop_logging(x);
        return;
    }
    ((logged_edge *)x->edges.data)[x->edges.length - 1].to = (litryn_u32)admitted;
}

litryn_result litryn_optimizer_resume_alias(litryn_optimizer_resumption *x, size_t member,
                                            size_t expanded)
{
    if (!x->logging || member == expanded)
    {
        return LITRYN_OK;
    }
    if (member >= UINT32_MAX || expanded >= UINT32_MAX)
    {
        stop_logging(x);
        return LITRYN_OK;
    }
    const litryn_u32 none = UINT32_MAX;
    while (x->alias.length <= member)
    {
        TRY(litryn_vector_append(&x->alias, &none, 1));
    }
    ((litryn_u32 *)x->alias.data)[member] = (litryn_u32)expanded;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_resume_slots(litryn_optimizer_resumption *x, const state *first,
                                            size_t count)
{
    litryn_vector_clear(&x->slots);
    for (size_t i = 0; x->logging && i < count; ++i)
    {
        const slot_key k = {.prefix = first[i].prefix,
                            .lines = first[i].lines,
                            .hyphens = first[i].hyphens,
                            .fitness = first[i].fitness,
                            .discretionary = first[i].discretionary};
        TRY(litryn_vector_append(&x->slots, &k, 1));
    }
    return LITRYN_OK;
}

void litryn_optimizer_resume_ordered(litryn_optimizer_resumption *x, size_t from,
                                     const state *first, size_t first_index, size_t count)
{
    if (!x->logging)
    {
        return;
    }
    /* Admission keeps at most one slot of a candidate for each of these. */
    slot_key *slots = x->slots.data;
    for (size_t i = 0; i < x->slots.length; ++i)
    {
        slots[i].at = SIZE_MAX;
        for (size_t k = 0; k < count && slots[i].at == SIZE_MAX; ++k)
        {
            if (first[k].prefix == slots[i].prefix && first[k].lines == slots[i].lines &&
                first[k].hyphens == slots[i].hyphens && first[k].fitness == slots[i].fitness &&
                first[k].discretionary == slots[i].discretionary)
            {
                slots[i].at = k;
            }
        }
        if (slots[i].at == SIZE_MAX)
        {
            stop_logging(x);
            return;
        }
    }
    logged_edge *edges = x->edges.data;
    for (size_t e = from; e < x->edges.length; ++e)
    {
        const size_t slot = edges[e].to - first_index;
        if (edges[e].to < first_index || slot >= x->slots.length)
        {
            stop_logging(x);
            return;
        }
        edges[e].to = (litryn_u32)(first_index + slots[slot].at);
    }
}

/* Whether a is below z as better() orders totals (both reaching). */
static bool ahead_below(const ahead *a, const ahead *z)
{
    return a->overflow != z->overflow                 ? a->overflow < z->overflow
           : a->score != z->score                     ? a->score < z->score
           : a->parts != z->parts                     ? a->parts < z->parts
           : a->automatic != z->automatic             ? a->automatic < z->automatic
           : a->discretionaries != z->discretionaries ? a->discretionaries < z->discretionaries
                                                      : a->lines < z->lines;
}

/* a plus what `e` adds (and its overflow `overflow`), or false where a total would overflow. */
static bool ahead_add(ahead a, litryn_u64 score, litryn_u32 parts, litryn_u64 overflow,
                      size_t automatic, size_t discretionaries, size_t lines, ahead *out)
{
    if (a.score >= UINT64_MAX - score || a.overflow > UINT64_MAX - overflow ||
        a.automatic > SIZE_MAX - automatic || a.discretionaries > SIZE_MAX - discretionaries ||
        a.lines > SIZE_MAX - lines)
    {
        return false;
    }
    add_score(&a.score, &a.parts, score, parts);
    a.overflow += overflow;
    a.automatic += automatic;
    a.discretionaries += discretionaries;
    a.lines += lines;
    *out = a;
    return true;
}

static ahead ahead_in(const chunk *c, size_t i)
{
    const packed_ahead p = c->ahead[i];
    ahead a = c->base_ahead;
    a.reaches = p.reaches != 0;
    if (!a.reaches)
    {
        return (ahead){0};
    }
    add_score(&a.score, &a.parts, p.score, p.parts);
    a.overflow += p.overflow;
    a.automatic += p.automatic;
    a.discretionaries += p.discretionaries;
    a.lines += p.lines;
    return a;
}

/* Part of a completion: the line from state `from` on, which ends in state `to`
 * (litryn_optimizer_onward.next). */
typedef struct onward_line
{
    size_t from;
    litryn_u32 to;
} onward_line;

/* How far the completions being found are followed: to the next checkpoint's candidate, whose
 * frontier's states have their places (`ranked`), or to the paragraph's last. */
typedef struct onward_bound
{
    size_t end;
    bool ranked;
} onward_bound;

/* Whether the search prefers the first of two paths alike in every total that go on by lines a and
 * z, two different ones: at the first state they share, as at the paragraph's end, it keeps the
 * one whose line there starts at the state litryn_optimizer_precedes names. Where they share none
 * before the bound's checkpoint, that is the order of its frontier's states' completions. */
static bool onward_before(const builder *b, const litryn_optimizer_resumption *x,
                          onward_bound bound, onward_line a, onward_line z)
{
    const state *states = b->states.data;
    const onward *on = x->onward.data;
    for (;;)
    {
        const bool a_crosses = a.to == NEXT_TAIL || states[a.to].candidate >= bound.end;
        const bool z_crosses = z.to == NEXT_TAIL || states[z.to].candidate >= bound.end;
        if (a_crosses && z_crosses && bound.ranked)
        {
            return on[a.from].rank < on[z.from].rank;
        }
        if (a.to == z.to || (a_crosses && z_crosses))
        {
            return litryn_optimizer_precedes(b, a.from, z.from);
        }
        onward_line *behind = z_crosses || (!a_crosses && a.to < z.to) ? &a : &z;
        behind->from = behind->to;
        behind->to = on[behind->from].next;
    }
}

/* The state whose lines on are state i's: a folded group's member goes on as the state its group
 * expanded, each line of which costs it the same (frontier_folds). */
static size_t goes_on_as(const litryn_optimizer_resumption *x, size_t i)
{
    const litryn_u32 to = i < x->alias.length ? ((const litryn_u32 *)x->alias.data)[i] : UINT32_MAX;
    return to == UINT32_MAX ? i : to;
}

/* How the states of mark m's frontier go on past it, every edge that crosses it read and none
 * before it: into x->marked, their places in the order of their completions too. */
static litryn_result mark_onward(const builder *b, litryn_optimizer_resumption *x,
                                 const litryn_optimizer_kept_mark *m, onward_bound bound)
{
    const size_t *live = (const size_t *)x->live.data + m->state_at;
    onward *on = x->onward.data;
    onward *marked = (onward *)x->marked.data + m->state_at;
    litryn_vector_clear(&x->stack);
    TRY(litryn_vector_reserve(&x->stack, m->state_count));
    litryn_u32 *order = x->stack.data;
    size_t count = 0;
    for (size_t k = 0; k < m->state_count; ++k)
    {
        marked[k] = on[goes_on_as(x, live[k])];
        if (!marked[k].cost.reaches)
        {
            continue;
        }
        const onward_line own = {.from = live[k], .to = marked[k].next};
        size_t low = 0;
        for (size_t high = count; low < high;)
        {
            const size_t middle = low + (high - low) / 2;
            const size_t other = order[middle];
            const onward_line line = {.from = live[other], .to = marked[other].next};
            if (onward_before(b, x, bound, line, own))
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        memmove(&order[low + 1], &order[low], (count - low) * sizeof(*order));
        order[low] = (litryn_u32)k;
        ++count;
    }
    for (size_t i = 0; i < count; ++i)
    {
        marked[order[i]].rank = on[live[order[i]]].rank = (litryn_u32)i;
    }
    return LITRYN_OK;
}

/* How every state goes on (PARAGRAPH_OPTIMIZATION "Least completions"): its cost to go and the
 * next state of its least completion, of several alike the one the search prefers; from the
 * paragraph's end, or from the checkpoint where the search converged, whose states go on as the
 * tail's do there (a cost reads only the text past its state, which is the tail's): back through
 * the edges logged, each edge's after every edge from the state it reached, which was admitted at a
 * later candidate. At each mark, as its candidate is passed, its frontier's states' by the lines
 * that cross it (x->marked). False: none (the log stopped, the search selected nothing, or the
 * tail kept no cost to go there). */
static litryn_result onward_find(builder *b, size_t last, litryn_optimizer_resumption *x,
                                 bool *found)
{
    *found = false;
    const size_t n = b->states.length;
    if (!x->logging || !b->reverse.length || n >= NEXT_TAIL)
    {
        return LITRYN_OK;
    }
    const kept_entry *tail = NULL;
    if (x->converged != SIZE_MAX)
    {
        tail = &x->tail->entries[x->converged];
        if (!(tail->flags & ENTRY_AHEAD) || !tail->chunk->ahead || !tail->chunk->links ||
            !x->marks.length)
        {
            return LITRYN_OK;
        }
    }
    const onward none = {.next = NEXT_NONE};
    litryn_vector *made[] = {&x->onward, &x->marked};
    const size_t lengths[] = {n, x->live.length};
    for (size_t v = 0; v < sizeof(made) / sizeof(*made); ++v)
    {
        litryn_vector_clear(made[v]);
        TRY(litryn_vector_reserve(made[v], lengths[v]));
        for (size_t i = 0; i < lengths[v]; ++i)
        {
            (void)litryn_vector_append(made[v], &none, 1); /* Reserved. */
        }
    }
    onward *on = x->onward.data;
    const state *states = b->states.data;
    const litryn_optimizer_kept_mark *marks = x->marks.data;
    size_t ahead_marks = x->marks.length; /* The first whose candidate's edges are all read. */
    onward_bound bound = {.end = last};
    if (tail)
    {
        const litryn_optimizer_kept_mark *m = &marks[--ahead_marks];
        const size_t *live = (const size_t *)x->live.data + m->state_at;
        if (m->state_count != tail->chunk->state_count)
        {
            return LITRYN_OK;
        }
        for (size_t k = 0; k < m->state_count; ++k)
        {
            on[live[k]] = (onward){.cost = ahead_in(tail->chunk, k),
                                   .next = NEXT_TAIL,
                                   .rank = tail->chunk->ahead[k].rank};
        }
        bound = (onward_bound){.end = m->candidate, .ranked = true};
    }
    else
    {
        const candidate *c = litryn_optimizer_candidate_at(b, last);
        for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
        {
            on[i].cost.reaches = true;
        }
    }
    const logged_edge *edges = x->edges.data;
    const logged_overflow *overflows = x->overflows.data;
    size_t o = x->overflows.length;
    size_t whole = n; /* The first state every edge from which is read. */
    for (size_t e = x->edges.length; e > 0; --e)
    {
        const logged_edge *l = &edges[e - 1];
        litryn_u64 overflow = 0;
        if (l->overflows)
        {
            if (!o || overflows[o - 1].edge != e - 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            overflow = overflows[--o].overflow;
        }
        if (l->to >= n || l->from >= l->to)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (; ahead_marks && states[l->to].candidate < marks[ahead_marks - 1].candidate;
             --ahead_marks)
        {
            const litryn_optimizer_kept_mark *m = &marks[ahead_marks - 1];
            TRY(mark_onward(b, x, m, bound));
            bound = (onward_bound){.end = m->candidate, .ranked = true};
        }
        for (; whole > l->to; --whole)
        {
            const onward *as = &on[goes_on_as(x, whole - 1)];
            on[whole - 1].cost = as->cost;
            on[whole - 1].next = as->next;
        }
        ahead via;
        if (!on[l->to].cost.reaches || goes_on_as(x, l->from) != l->from)
        {
            continue;
        }
        if (!ahead_add(on[l->to].cost, l->score, l->parts, overflow, l->automatic,
                       l->discretionaries, l->lines, &via))
        {
            return LITRYN_OK;
        }
        onward *from = &on[l->from];
        const onward_line line = {.from = l->from, .to = l->to};
        const onward_line kept = {.from = l->from, .to = from->next};
        if (!from->cost.reaches || ahead_below(&via, &from->cost) ||
            (!ahead_below(&from->cost, &via) && line.to != kept.to &&
             onward_before(b, x, bound, line, kept)))
        {
            from->cost = via;
            from->next = l->to;
        }
    }
    for (; ahead_marks; --ahead_marks)
    {
        const litryn_optimizer_kept_mark *m = &marks[ahead_marks - 1];
        TRY(mark_onward(b, x, m, bound));
        bound = (onward_bound){.end = m->candidate, .ranked = true};
    }
    *found = true;
    return LITRYN_OK;
}

/* ---- Convergence. ---- */

/* The state of a frontier, live totals `states`, that the search's best path crosses it from: the
 * least by its total plus its kept cost to go (`c`'s), of several alike the one whose completion
 * the search prefers, with the totals it ends with (*end). SIZE_MAX where no state reaches the end,
 * or a sum would overflow. */
static size_t ahead_least(const kept_state *states, const chunk *c, size_t count, ahead *end)
{
    size_t least = SIZE_MAX;
    ahead best = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const ahead a = ahead_in(c, i);
        ahead total;
        if (!a.reaches)
        {
            continue;
        }
        if (!ahead_add(a, states[i].score, states[i].parts, states[i].overflow, states[i].automatic,
                       states[i].discretionaries, states[i].lines, &total))
        {
            return SIZE_MAX;
        }
        if (least == SIZE_MAX || ahead_below(&total, &best) ||
            (!ahead_below(&best, &total) && c->ahead[i].rank < c->ahead[least].rank))
        {
            least = i;
            best = total;
        }
    }
    *end = best;
    return least;
}

/* The state that search t's selection crosses its checkpoint `entry` from. */
static size_t crossed_from(const litryn_optimizer_resume *t, size_t entry)
{
    return selection_of(&t->entries[entry])->crossing;
}

/* The kept completion of state k of tail checkpoint `entry` (PARAGRAPH_OPTIMIZATION
 * "Least completions"), through the tail's later checkpoints to the paragraph's end or to the first
 * that the tail's selection crosses from the same state, as the two are one from there on
 * (*joined, SIZE_MAX none): each candidate on it, moved by `candidates`, appended to `chain`, and
 * the state it crosses each checkpoint from (k the first) to `crossings` (both may be NULL).
 * *whole false where a checkpoint on it keeps no completions. */
static litryn_result completion_of(const litryn_optimizer_resume *t, size_t entry, size_t k,
                                   size_t candidates, litryn_vector *chain,
                                   litryn_vector *crossings, size_t *joined, bool *whole)
{
    *whole = false;
    *joined = SIZE_MAX;
    size_t at = 0; /* The last candidate, in the tail's numbers. */
    bool any = false;
    for (size_t e = entry; e < t->entry_count; ++e)
    {
        if (e > entry && k == crossed_from(t, e))
        {
            *joined = e;
            *whole = any;
            return LITRYN_OK;
        }
        const kept_entry *of = &t->entries[e];
        const chunk *c = of->chunk;
        if (!(of->flags & ENTRY_AHEAD) || !c->links || k >= c->state_count)
        {
            return LITRYN_OK;
        }
        if (crossings)
        {
            TRY(litryn_vector_append(crossings, &k, 1));
        }
        litryn_u32 link = c->links[k];
        while (link < c->node_count)
        {
            const packed_node node = c->nodes[link];
            const size_t to = wide(node.candidate) + of->shift.candidates;
            if ((any && to <= at) || to >= t->candidates)
            {
                return LITRYN_OK;
            }
            at = to;
            any = true;
            if (chain)
            {
                const size_t moved_to = to + candidates;
                TRY(litryn_vector_append(chain, &moved_to, 1));
            }
            link = node.next;
        }
        if (link == LINK_END)
        {
            *whole = any && at + 1 == t->candidates;
            return LITRYN_OK;
        }
        if (link == LINK_NONE || !(link & LINK_PLACE))
        {
            return LITRYN_OK;
        }
        k = link & LINK_INDEX;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_resume_completion(litryn_optimizer_resumption *x)
{
    bool whole = false;
    litryn_vector_clear(&x->chain);
    litryn_vector_clear(&x->crossings);
    TRY(completion_of(x->tail, x->converged, x->completion, x->shift.candidates, &x->chain,
                      &x->crossings, &x->joined, &whole));
    return whole ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* What a state's totals differ by from a kept one's, added to `d`. */
static void offset_between(const kept_state *kept, const state *now, shift *d)
{
    d->lines = now->lines - kept->lines;
    score_difference(now->score, now->parts, kept->score, kept->parts, &d->score, &d->parts);
    d->overflow = now->overflow - kept->overflow;
    d->automatic = now->automatic - kept->automatic;
    d->discretionaries = now->discretionaries - kept->discretionaries;
}

litryn_result litryn_optimizer_resume_join(litryn_optimizer_resumption *x, const state *s)
{
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(x->tail, x->joined, &f);
    const kept_state k = litryn_optimizer_kept_state_at(&f, f.crossing);
    if (k.fitness != (unsigned char)s->fitness || k.hyphens != s->hyphens ||
        ((k.flags & LITRYN_KEPT_DISCRETIONARY) != 0) != s->discretionary)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    x->joined_offset = (shift){.bytes = x->shift.bytes, .candidates = x->shift.candidates};
    offset_between(&k, s, &x->joined_offset);
    return LITRYN_OK;
}

/* The breaks and places a walk back listed last first, in order. */
static void in_order(litryn_vector *v)
{
    size_t *at = v->data;
    for (size_t i = 0, j = v->length; i + 1 < j; ++i)
    {
        const size_t held = at[i];
        at[i] = at[--j];
        at[j] = held;
    }
}

litryn_result litryn_optimizer_resume_way(litryn_optimizer_resumption *x, size_t place)
{
    const litryn_optimizer_resume *r = x->head;
    litryn_vector_clear(&x->chain);
    litryn_vector_clear(&x->passed);
    size_t entry = x->head_entry;
    for (;;)
    {
        const kept_entry *at = &r->entries[entry];
        if (place >= at->chunk->state_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The head's selection's too, and what it holds of a broken word is composed from its own
         * line alone; before the first checkpoint there is the paragraph's start alone. */
        if (!entry || (r->selected && place == selection_of(at)->crossing &&
                       !(state_in(at->chunk, place).flags & LITRYN_KEPT_FROM_PREFIX)))
        {
            break;
        }
        const kept_entry *before = &r->entries[--entry];
        const chunk *c = before->chunk;
        if (place >= c->way_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_u32 link = c->ways[place];
        while (!(link & LINK_PLACE))
        {
            if (link >= c->node_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const packed_node node = c->nodes[link];
            const size_t to = wide(node.candidate) + before->shift.candidates;
            TRY(litryn_vector_append(&x->chain, &to, 1));
            link = node.next;
        }
        place = link & LINK_INDEX;
        TRY(litryn_vector_append(&x->passed, &place, 1));
    }
    in_order(&x->chain);
    in_order(&x->passed);
    x->left = entry;
    return LITRYN_OK;
}

/* Whether every byte that the edges starting or ending at candidate ci read lies past the edit's
 * inputs (x->settled, counted from the paragraph's start). */
static bool settled(const builder *b, const litryn_optimizer_resumption *x, size_t ci)
{
    return x->settled != SIZE_MAX &&
           litryn_optimizer_fast_reads(b, litryn_optimizer_candidate_at(b, ci)).start >=
               x->start + x->settled;
}

bool litryn_optimizer_resume_converges(const builder *b, litryn_optimizer_resumption *x, size_t ci,
                                       size_t tail)
{
    const litryn_optimizer_resume *t = x->tail;
    const litryn_optimizer_kept_mark *m =
        &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
    litryn_optimizer_kept_frontier f;
    litryn_optimizer_resume_checkpoint(t, tail, &f);
    const size_t dc = x->shift.candidates;
    const size_t db = x->shift.bytes;
    const kept_group *groups = (const kept_group *)x->groups.data + m->group_at;
    const kept_state *states = (const kept_state *)x->states.data + m->state_at;
    if (m->candidate != ci || f.candidate + dc != ci || m->group_count != f.group_count ||
        m->state_count != f.state_count || (t->selected && f.crossing == SIZE_MAX) ||
        (m->retired_start == BEFORE) != (f.retired_start == BEFORE) ||
        (m->retired_start != BEFORE && m->retired_start != f.retired_start + db))
    {
        return false;
    }
    for (size_t i = 0; i < f.group_count; ++i)
    {
        const kept_group k = litryn_optimizer_kept_group_at(&f, i);
        const kept_group *g = &groups[i];
        /* Every edge from an open start reads the text from it on: settled. */
        if (moved(k.candidate, dc) != g->candidate || k.count != g->count ||
            k.midpoint != g->midpoint || g->candidate == SIZE_MAX || !settled(b, x, g->candidate))
        {
            return false;
        }
    }
    /* Soundness, by one offset: every state's totals differ from the kept one's by the same
     * offset. Every decision past here (better() at each slot, the window's ranking, the end
     * bound, the selection, each tie-break) compares two totals that moved alike, so each keeps
     * the kept search's outcome. Offsets that differ by state flip later decisions between
     * families of paths as far as the paragraph's end (PARAGRAPH_OPTIMIZATION "Resumed search");
     * there the cost-to-go rule below decides. */
    const size_t r = f.crossing;
    const size_t own = x->first_lines.lines;
    const size_t was = t->text->first_lines.lines;
    shift d = {.bytes = db, .candidates = dc, .lines = m->reached - f.reached};
    bool one = true;
    bool apart = false; /* Line counts moved by more than one offset. */
    for (size_t i = 0; i < f.state_count; ++i)
    {
        const kept_state k = litryn_optimizer_kept_state_at(&f, i);
        const kept_state *s = &states[i];
        /* A state's line count is a total like its score past each paragraph's first lines, whose
         * measures alone read it (litryn_optimizer_line_measure). */
        if (k.fitness != s->fitness || k.flags != s->flags || k.hyphens != s->hyphens ||
            k.prior != s->prior || moved(k.from, dc) != s->from || k.lines < was ||
            s->lines < own || (s->from != SIZE_MAX && !settled(b, x, s->from)))
        {
            return false;
        }
        apart = apart || s->lines - k.lines != d.lines;
        litryn_u64 score = 0;
        litryn_u32 parts = 0;
        score_difference(s->score, s->parts, k.score, k.parts, &score, &parts);
        if (i == 0)
        {
            d.score = score;
            d.parts = parts;
            d.overflow = s->overflow - k.overflow;
            d.automatic = s->automatic - k.automatic;
            d.discretionaries = s->discretionaries - k.discretionaries;
        }
        else if (score != d.score || parts != d.parts || s->overflow - k.overflow != d.overflow ||
                 s->automatic - k.automatic != d.automatic ||
                 s->discretionaries - k.discretionaries != d.discretionaries)
        {
            one = false;
        }
    }
    const kept_entry *at = &t->entries[tail];
    one = one && !apart && (!at->selection || (at->flags & ENTRY_EXACT));
    /* Soundness, by cost to go (PARAGRAPH_OPTIMIZATION "Cost to go"): on a key-local route the
     * search past here explores, from every state, the paths the kept search explored, each
     * adding what it added there; so the best path through a state adds the state's kept cost to
     * go, and the search's best path is through the state least by its total plus that cost, of
     * several alike the one the kept order of their completions names, which reads no total ("Least
     * completions"). Where that is the one the tail's selection crosses from, its selection from
     * there is this search's, moved by that state's offset. Line counts may move apart by state
     * too: on this route no line's width or cost reads its count but through the first lines'
     * measures (refused above), so a count is a total like a score. Unequal measures keep no search
     * (litryn_optimizer_fast_create); placement in a flow, with its widows, orphans and keeps,
     * takes the exact traversal (segment); the window of lines is not key-local. Where the least
     * is another state, the search's selection past here is that state's least completion, which
     * the tail kept. */
    ahead end = {
        .score = t->end_score, .overflow = t->end_overflow + d.overflow, .parts = t->end_parts};
    add_score(&end.score, &end.parts, d.score, d.parts);
    const size_t least =
        one ? SIZE_MAX
        : x->key_local && t->selected && (at->flags & ENTRY_AHEAD) && at->chunk->ahead
            ? ahead_least(states, at->chunk, f.state_count, &end)
            : SIZE_MAX;
    bool whole = least == r;
    size_t joined = tail;
    if (!one && least != SIZE_MAX && least != r &&
        completion_of(t, tail, least, 0, NULL, NULL, &joined, &whole) != LITRYN_OK)
    {
        return false; /* Not reached: it appends nothing. */
    }
    if (!one && (least == SIZE_MAX || !whole))
    {
        return false;
    }
    if (!one)
    {
        const kept_state k = litryn_optimizer_kept_state_at(&f, least);
        const kept_state *s = &states[least];
        d.lines = s->lines - k.lines;
        score_difference(s->score, s->parts, k.score, k.parts, &d.score, &d.parts);
        d.overflow = s->overflow - k.overflow;
        d.automatic = s->automatic - k.automatic;
        d.discretionaries = s->discretionaries - k.discretionaries;
    }
    /* The search without automatic hyphens stops where no path it has open may set the segment
     * (litryn_optimizer_stands), which reads totals and not their differences. What the kept one
     * selected it selects only where that still stands, and it stops where the kept one stopped
     * only where every total is the same. */
    if (b->hyphen_free &&
        (t->selected ? !litryn_optimizer_stands(b, b->states.data, end.score, end.overflow)
                     : d.score || d.parts || d.overflow))
    {
        return false;
    }
    /* Line measures differ by line: the lines past it are the kept ones' only at the same count.
     * (A search with them keeps none: litryn_optimizer_fast_create.) */
    if (b->request->line_measure_count && (d.lines || apart))
    {
        return false;
    }
    /* Headroom: no total the kept search scored from here on overflows by the offset, so every
     * decision past it, each a comparison of two of its totals, is the kept one's. */
    if (f.state_count)
    {
        const size_t moved_by = one ? 0 : least;
        const kept_state k = litryn_optimizer_kept_state_at(&f, moved_by);
        const kept_state *s = &states[moved_by];
        const bool raised = s->score > k.score || (s->score == k.score && s->parts >= k.parts);
        const bool overflow_raised = s->overflow >= k.overflow;
        litryn_u64 most_score = 0;
        litryn_u64 most_overflow = 0;
        for (size_t i = tail; i < t->entry_count; ++i)
        {
            const chunk *c = t->entries[i].chunk;
            const shift z = t->entries[i].shift;
            most_score = maximum_u64(most_score, c->most_score + z.score);
            most_overflow = maximum_u64(most_overflow, c->most_overflow + z.overflow);
        }
        /* A score's parts may carry one more. */
        if ((raised && most_score >= UINT64_MAX - d.score) ||
            (overflow_raised && most_overflow > UINT64_MAX - d.overflow))
        {
            return false;
        }
    }
    x->converged = tail;
    x->offset = d;
    x->ahead_converged = !one && least == r;
    x->completion = !one && least != r ? least : SIZE_MAX;
    x->joined = joined;
    x->joined_offset = d;
    return true;
}

/* ---- Keeping a search. ---- */

static size_t align_up(size_t n)
{
    const size_t a =
        _Alignof(litryn_u64) > _Alignof(size_t) ? _Alignof(litryn_u64) : _Alignof(size_t);
    return (n + a - 1) / a * a;
}

/* A chunk of these counts, with `costs` each state's cost to go and completion's link too; NULL
 * where it was not made, for the reason *status says. */
static chunk *chunk_make(litryn_allocator a, size_t groups, size_t states, size_t steps, bool costs,
                         size_t ways, size_t nodes, litryn_result *status)
{
    const size_t at_groups = align_up(sizeof(chunk));
    if (groups > SIZE_MAX / 8 / sizeof(packed_group) ||
        states > SIZE_MAX / 8 / sizeof(packed_ahead) ||
        steps > SIZE_MAX / 8 / sizeof(packed_step) || ways > SIZE_MAX / 8 / sizeof(litryn_u32) ||
        nodes > SIZE_MAX / 8 / sizeof(packed_node))
    {
        *status = LITRYN_ERROR_LIMIT;
        return NULL;
    }
    const size_t at_states = align_up(at_groups + groups * sizeof(packed_group));
    const size_t at_steps = align_up(at_states + states * sizeof(packed_state));
    const size_t at_ahead = align_up(at_steps + steps * sizeof(packed_step));
    const size_t at_links = align_up(at_ahead + (costs ? states * sizeof(packed_ahead) : 0));
    const size_t at_ways = at_links + (costs ? states * sizeof(litryn_u32) : 0);
    const size_t at_nodes = align_up(at_ways + ways * sizeof(litryn_u32));
    const size_t size = at_nodes + nodes * sizeof(packed_node);
    unsigned char *bytes = NULL;
    *status = litryn_allocate(a, size, _Alignof(chunk), (void **)&bytes);
    if (*status != LITRYN_OK)
    {
        return NULL;
    }
    chunk *c = (chunk *)(void *)bytes;
    *c = (chunk){.allocator = a,
                 .references = 1,
                 .size = size,
                 .group_count = groups,
                 .state_count = states,
                 .step_count = steps,
                 .groups = (packed_group *)(void *)(bytes + at_groups),
                 .states = (packed_state *)(void *)(bytes + at_states),
                 .steps = (packed_step *)(void *)(bytes + at_steps),
                 .ahead = costs ? (packed_ahead *)(void *)(bytes + at_ahead) : NULL,
                 .links = costs ? (litryn_u32 *)(void *)(bytes + at_links) : NULL,
                 .ways = (litryn_u32 *)(void *)(bytes + at_ways),
                 .nodes = (packed_node *)(void *)(bytes + at_nodes),
                 .way_count = ways,
                 .node_count = nodes};
    return c;
}

/* A state of the selection as its chunk holds it: false where a value does not fit. */
static bool step_pack(const state *s, size_t start, packed_step *out)
{
    const bool floor = s->prepared_use.has_left_splice_floor;
    const litryn_optimizer_range range =
        s->fast_records ? s->expansion_range : (litryn_optimizer_range){start, start};
    *out = (packed_step){
        .hyphens = (unsigned char)s->hyphens,
        .fitness = (unsigned char)s->fitness,
        .tolerance = (unsigned char)s->tolerance,
        .flags = (unsigned char)((s->discretionary ? LITRYN_KEPT_DISCRETIONARY : 0) |
                                 (s->retired ? LITRYN_KEPT_RETIRED : 0) |
                                 (s->fast_records ? LITRYN_KEPT_FAST : 0) |
                                 (s->prepared || s->prepare_selected ? LITRYN_KEPT_PREPARED : 0)),
        .use = (unsigned char)((s->prepared_use.incoming_prefix ? LITRYN_KEPT_INCOMING_PREFIX : 0) |
                               (floor ? LITRYN_KEPT_SPLICE_FLOOR : 0)),
        .record_count = (unsigned char)s->record_count};
    return s->record_count <= LITRYN_OPTIMIZER_EDGE_LINES && s->hyphens <= UCHAR_MAX &&
           s->candidate != SIZE_MAX && narrow(s->candidate, &out->candidate) &&
           narrow(s->automatic, &out->automatic) &&
           narrow(s->discretionaries, &out->discretionaries) && narrow(s->lines, &out->lines) &&
           narrow(range.start - start, &out->range_start) &&
           narrow(range.end - start, &out->range_end) &&
           narrow(floor ? s->prepared_use.left_splice_floor - start : 0, &out->splice_floor);
}

/* A frontier's groups and states as chunk `c` holds them: false where a value does not fit. */
static bool chunk_pack(chunk *c, const kept_group *groups, const kept_state *states, size_t count)
{
    if ((c->group_count && !groups) || count != c->state_count || (count && !states))
    {
        return false;
    }
    for (size_t i = 0; i < c->group_count; ++i)
    {
        if (!narrow(groups[i].candidate, &c->groups[i].candidate) || groups[i].count >= MIDPOINT)
        {
            return false;
        }
        c->groups[i].count = (litryn_u32)groups[i].count | (groups[i].midpoint ? MIDPOINT : 0);
    }
    c->base_score = UINT64_MAX;
    c->base_parts = 0;
    c->base_overflow = UINT64_MAX;
    c->base_automatic = c->base_discretionaries = c->base_lines = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const kept_state *k = &states[i];
        if (score_below(k->score, k->parts, c->base_score, c->base_parts))
        {
            c->base_score = k->score;
            c->base_parts = k->parts;
        }
        c->base_overflow = k->overflow < c->base_overflow ? k->overflow : c->base_overflow;
        c->base_automatic = minimum(c->base_automatic, k->automatic);
        c->base_discretionaries = minimum(c->base_discretionaries, k->discretionaries);
        c->base_lines = minimum(c->base_lines, k->lines);
    }
    for (size_t i = 0; i < count; ++i)
    {
        const kept_state *k = &states[i];
        packed_state *p = &c->states[i];
        litryn_u64 score = 0;
        litryn_u32 parts = 0;
        score_difference(k->score, k->parts, c->base_score, c->base_parts, &score, &parts);
        const litryn_u64 overflow = k->overflow - c->base_overflow;
        const size_t automatic = k->automatic - c->base_automatic;
        const size_t discretionaries = k->discretionaries - c->base_discretionaries;
        const size_t lines = k->lines - c->base_lines;
        if ((k->prior >= UINT16_MAX && k->prior != UINT32_MAX) || automatic > UINT16_MAX ||
            discretionaries > UINT16_MAX || lines > UINT16_MAX || k->hyphens > UCHAR_MAX ||
            !narrow(k->from, &p->from))
        {
            return false;
        }
        p->score = score;
        p->parts = (litryn_u16)parts;
        p->overflow = overflow;
        p->automatic = (litryn_u16)automatic;
        p->discretionaries = (litryn_u16)discretionaries;
        p->lines = (litryn_u16)lines;
        p->prior = k->prior == UINT32_MAX ? UINT16_MAX : (litryn_u16)k->prior;
        p->hyphens = (unsigned char)k->hyphens;
        p->facts = (unsigned char)(k->flags | k->fitness << FITNESS_SHIFT);
    }
    return true;
}

/* The selection's states in order (b->reverse backwards), from `*at`, whose candidates are below
 * `end`: their count. */
static size_t steps_below(const builder *b, size_t at, size_t end)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    size_t n = 0;
    while (at + n < b->reverse.length &&
           states[path[b->reverse.length - 1 - at - n]].candidate < end)
    {
        ++n;
    }
    return n;
}

/* The places of mark m's states in its frontier known (x->where), or forgotten. */
static void places_known(litryn_optimizer_resumption *x, const litryn_optimizer_kept_mark *m,
                         bool known)
{
    const size_t *live = x->live.data;
    litryn_u32 *where = x->where.data;
    for (size_t k = 0; k < m->state_count; ++k)
    {
        where[live[m->state_at + k]] = known ? (litryn_u32)k : LINK_NONE;
    }
}

/* The states' nodes found since the last call forgotten (x->memo). */
static void nodes_forgotten(litryn_optimizer_resumption *x)
{
    litryn_u32 *memo = x->memo.data;
    const litryn_u32 *touched = x->touched.data;
    for (size_t k = 0; k < x->touched.length; ++k)
    {
        memo[touched[k]] = LINK_NONE;
    }
    litryn_vector_clear(&x->touched);
}

/* State v's node, linked to `link`: its index in *link. *fits false where a node's place does not
 * fit a link. */
static litryn_result node_add(const builder *b, litryn_optimizer_resumption *x, size_t v,
                              litryn_u32 *link, bool *fits)
{
    const size_t index = x->nodes.length;
    packed_node node = {.next = *link};
    if (index >= LINK_INDEX ||
        !narrow(((const state *)b->states.data)[v].candidate, &node.candidate))
    {
        *fits = false;
        return LITRYN_OK;
    }
    const litryn_u32 touched = (litryn_u32)v;
    TRY(litryn_vector_append(&x->nodes, &node, 1));
    TRY(litryn_vector_append(&x->touched, &touched, 1));
    ((litryn_u32 *)x->memo.data)[v] = (litryn_u32)index;
    *link = (litryn_u32)index;
    return LITRYN_OK;
}

/* The link of the completion that goes on from frontier state v to state `next` first
 * (PARAGRAPH_OPTIMIZATION "Least completions"), in a chunk whose candidates end at `end`: its
 * states there made nodes (x->nodes, each state's in x->memo, and listed in x->touched), to the
 * next checkpoint's frontier (x->where, the place of each of its states), or to the paragraph's end
 * at `last`. *fits false where a node's place does not fit a link. */
static litryn_result link_of(const builder *b, litryn_optimizer_resumption *x, size_t end,
                             size_t last, size_t v, litryn_u32 next, litryn_u32 *out, bool *fits)
{
    const state *states = b->states.data;
    const onward *on = x->onward.data;
    const litryn_u32 *memo = x->memo.data;
    litryn_vector_clear(&x->stack);
    litryn_u32 link = LINK_NONE;
    for (;; next = on[v].next)
    {
        if (next == NEXT_TAIL || states[next].candidate >= end)
        {
            const litryn_u32 place = ((const litryn_u32 *)x->where.data)[v];
            if (place == LINK_NONE)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            link = LINK_PLACE | place;
            break;
        }
        if (memo[next] != LINK_NONE)
        {
            link = memo[next];
            break;
        }
        const litryn_u32 from = (litryn_u32)v;
        TRY(litryn_vector_append(&x->stack, &from, 1));
        v = next;
        if (states[v].candidate == last)
        {
            link = LINK_END;
            break;
        }
    }
    /* Back along it: each state followed a node, linked from the one before it. */
    while (x->stack.length && *fits)
    {
        TRY(node_add(b, x, v, &link, fits));
        v = ((const litryn_u32 *)x->stack.data)[--x->stack.length];
    }
    *out = link;
    return LITRYN_OK;
}

/* The link of the way to state v (PARAGRAPH_OPTIMIZATION "Ways") from the frontier whose places are
 * known (x->where), its states past that frontier made nodes: every line there starts at one of the
 * frontier's states or past them. */
static litryn_result way_of(const builder *b, litryn_optimizer_resumption *x, size_t v,
                            litryn_u32 *out, bool *fits)
{
    const state *states = b->states.data;
    const litryn_u32 *where = x->where.data;
    const litryn_u32 *memo = x->memo.data;
    litryn_vector_clear(&x->stack);
    for (; v < b->states.length && where[v] == LINK_NONE && memo[v] == LINK_NONE;
         v = states[v].predecessor)
    {
        const litryn_u32 passed = (litryn_u32)v;
        TRY(litryn_vector_append(&x->stack, &passed, 1));
    }
    if (v >= b->states.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u32 link = where[v] != LINK_NONE ? LINK_PLACE | where[v] : memo[v];
    while (x->stack.length && *fits)
    {
        const size_t passed = ((const litryn_u32 *)x->stack.data)[--x->stack.length];
        TRY(node_add(b, x, passed, &link, fits));
    }
    *out = link;
    return LITRYN_OK;
}

/* The links of mark m's states, for candidates [m->candidate, end), into x->links and x->nodes;
 * `next` the next checkpoint's mark (NULL: none, the paragraph's end at `last`). */
static litryn_result chunk_links(const builder *b, litryn_optimizer_resumption *x,
                                 const litryn_optimizer_kept_mark *m,
                                 const litryn_optimizer_kept_mark *next, size_t end, size_t last,
                                 bool *fits)
{
    const size_t *live = (const size_t *)x->live.data + m->state_at;
    const onward *marked = (const onward *)x->marked.data + m->state_at;
    if (next)
    {
        places_known(x, next, true);
    }
    for (size_t k = 0; *fits && k < m->state_count; ++k)
    {
        litryn_u32 link = LINK_NONE;
        if (marked[k].cost.reaches)
        {
            TRY(link_of(b, x, end, last, live[k], marked[k].next, &link, fits));
        }
        TRY(litryn_vector_append(&x->links, &link, 1));
    }
    if (next)
    {
        places_known(x, next, false);
    }
    nodes_forgotten(x);
    return LITRYN_OK;
}

/* The ways of mark `next`'s states from mark m's frontier, after what x->links and x->nodes hold.
 */
static litryn_result chunk_ways(const builder *b, litryn_optimizer_resumption *x,
                                const litryn_optimizer_kept_mark *m,
                                const litryn_optimizer_kept_mark *next, bool *fits)
{
    const size_t *live = (const size_t *)x->live.data + next->state_at;
    places_known(x, m, true);
    for (size_t k = 0; *fits && k < next->state_count; ++k)
    {
        litryn_u32 link = LINK_NONE;
        TRY(way_of(b, x, live[k], &link, fits));
        TRY(litryn_vector_append(&x->links, &link, 1));
    }
    places_known(x, m, false);
    nodes_forgotten(x);
    return LITRYN_OK;
}

/* The least of each total the frontier's states add to go on, into *base; false where a state's
 * above it does not fit its chunk. */
static bool ahead_base(const onward *marked, size_t count, ahead *base)
{
    *base = (ahead){.score = UINT64_MAX,
                    .overflow = UINT64_MAX,
                    .automatic = SIZE_MAX,
                    .discretionaries = SIZE_MAX,
                    .lines = SIZE_MAX};
    for (size_t k = 0; k < count; ++k)
    {
        const ahead *a = &marked[k].cost;
        if (!a->reaches)
        {
            continue;
        }
        if (score_below(a->score, a->parts, base->score, base->parts))
        {
            base->score = a->score;
            base->parts = a->parts;
        }
        base->overflow = a->overflow < base->overflow ? a->overflow : base->overflow;
        base->automatic = minimum(a->automatic, base->automatic);
        base->discretionaries = minimum(a->discretionaries, base->discretionaries);
        base->lines = minimum(a->lines, base->lines);
        base->reaches = true;
    }
    bool fits = true;
    for (size_t k = 0; fits && k < count; ++k)
    {
        const ahead *a = &marked[k].cost;
        fits = !a->reaches || (a->automatic - base->automatic <= UINT16_MAX &&
                               a->discretionaries - base->discretionaries <= UINT16_MAX &&
                               a->lines - base->lines <= UINT16_MAX);
    }
    return fits;
}

/* The chunk of the frontier kept at mark `m`, for candidates [m->candidate, end), with the
 * selection's states there, from the path's `*at` on; `next` and `last` as chunk_links reads them;
 * with `costs`, each state's cost to go and completion. */
static litryn_result live_chunk(builder *b, litryn_optimizer_resumption *x,
                                const litryn_optimizer_kept_mark *m,
                                const litryn_optimizer_kept_mark *next, size_t end, size_t last,
                                size_t *at, bool costs, litryn_allocator a, chunk **out)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    /* The selection's states before the checkpoint are the earlier chunks'. */
    *at += steps_below(b, *at, m->candidate);
    const size_t steps = steps_below(b, *at, end);
    const size_t *live = (const size_t *)x->live.data + m->state_at;
    const onward *marked = costs ? (const onward *)x->marked.data + m->state_at : NULL;
    ahead base = {0};
    costs = costs && ahead_base(marked, m->state_count, &base);
    bool fits = true;
    litryn_vector_clear(&x->nodes);
    litryn_vector_clear(&x->links);
    if (costs)
    {
        TRY(chunk_links(b, x, m, next, end, last, &fits));
    }
    if (next && fits)
    {
        TRY(chunk_ways(b, x, m, next, &fits));
    }
    /* A chunk whose values do not fit keeps nothing (chunk_pack). */
    *out = NULL;
    if (!fits)
    {
        return LITRYN_OK;
    }
    const size_t links = costs ? m->state_count : 0;
    litryn_result status;
    chunk *c = chunk_make(a, m->group_count, m->state_count, steps, costs, x->links.length - links,
                          x->nodes.length, &status);
    if (!c)
    {
        return status;
    }
    if (links)
    {
        memcpy(c->links, x->links.data, links * sizeof(litryn_u32));
    }
    if (c->way_count)
    {
        memcpy(c->ways, (const litryn_u32 *)x->links.data + links,
               c->way_count * sizeof(litryn_u32));
    }
    if (c->node_count)
    {
        memcpy(c->nodes, x->nodes.data, c->node_count * sizeof(packed_node));
    }
    c->base_ahead = base;
    for (size_t k = 0; costs && k < m->state_count; ++k)
    {
        const ahead v = marked[k].cost;
        packed_ahead *p = &c->ahead[k];
        *p = (packed_ahead){.reaches = v.reaches};
        if (v.reaches)
        {
            score_difference(v.score, v.parts, base.score, base.parts, &p->score, &p->parts);
            p->overflow = v.overflow - base.overflow;
            p->automatic = (litryn_u16)(v.automatic - base.automatic);
            p->discretionaries = (litryn_u16)(v.discretionaries - base.discretionaries);
            p->lines = (litryn_u16)(v.lines - base.lines);
            p->rank = marked[k].rank;
        }
    }
    c->candidate = m->candidate;
    c->end = end;
    c->reached = m->reached;
    c->retired_start = m->retired_start;
    c->most_score = m->most_score;
    c->most_overflow = m->most_overflow;
    const kept_group *groups =
        m->group_count ? (const kept_group *)x->groups.data + m->group_at : NULL;
    const kept_state *frontier =
        m->state_count ? (const kept_state *)x->states.data + m->state_at : NULL;
    if (!chunk_pack(c, groups, frontier, m->state_count))
    {
        chunk_let_go(c);
        return LITRYN_OK;
    }
    for (size_t k = 0; k < steps; ++k)
    {
        if (!step_pack(&states[path[b->reverse.length - 1 - *at - k]], x->start, &c->steps[k]))
        {
            chunk_let_go(c);
            return LITRYN_OK;
        }
    }
    /* The selection crosses the checkpoint from its last state before it, or the root. */
    const size_t crossing = *at ? path[b->reverse.length - *at] : 0;
    c->crossing = SIZE_MAX;
    for (size_t k = 0; k < m->state_count; ++k)
    {
        if (live[k] == crossing)
        {
            c->crossing = k;
            break;
        }
    }
    *at += steps;
    if (m->covered)
    {
        litryn_optimizer_kept_frontier f;
        litryn_optimizer_resume_checkpoint(x->tail, m->covered - 1, &f);
        c->back = f.back + x->shift.bytes;
        c->reach = f.reach + x->shift.bytes;
        c->patch_hang = f.patch_hang;
        /* An interval skipped on width alone gives no score headroom to a later offset. */
        c->most_score = c->most_overflow = UINT64_MAX;
        *out = c;
        return LITRYN_OK;
    }
    c->back = SIZE_MAX;
    c->reach = 0;
    c->patch_hang = x->key_local && !b->hyphen_free && (x->dead || x->searched >= end) ? 0 : -1;
    /* Of the base ends that a dead pass leaves, the last reads farthest. */
    const size_t looked = maximum(minimum(end, x->searched), m->looked);
    for (size_t i = m->candidate; i < looked + (x->dead && looked < end); ++i)
    {
        candidate *to = litryn_optimizer_candidate_at(b, i < looked ? i : end - 1);
        const litryn_optimizer_range bytes = litryn_optimizer_fast_reads(b, to);
        const size_t back = bytes.start;
        const size_t reach = bytes.end;
        c->back = minimum(c->back, back < x->start ? 0 : back - x->start);
        c->reach = maximum(c->reach, reach < x->start ? 0 : reach - x->start);
        litryn_layout_unit hang = -1;
        if (c->patch_hang >= 0 && !to->state_count)
        {
            status = litryn_optimizer_patch_hang(b, to, &hang);
            if (status != LITRYN_OK)
            {
                chunk_let_go(c);
                return status;
            }
        }
        c->patch_hang = hang < 0 || hang > c->patch_hang ? hang : c->patch_hang;
    }
    *out = c;
    return LITRYN_OK;
}

/* Appends an entry holding chunk c and selection `s` (NULL: c's), each held once for it. */
static litryn_result entry_append(litryn_vector *v, chunk *c, shift z, unsigned char flags,
                                  chunk *s, shift sz)
{
    const kept_entry e = {
        .chunk = c, .selection = s, .shift = z, .selection_shift = sz, .flags = flags};
    const litryn_result status = litryn_vector_append(v, &e, 1);
    if (status != LITRYN_OK)
    {
        chunk_let_go(c);
        chunk_let_go(s);
    }
    return status;
}

/* The selection of a kept checkpoint `entry` that its own search crossed from another state, past a
 * convergence by another state's completion or before the checkpoint resumed at
 * (PARAGRAPH_OPTIMIZATION "Least completions", "Ways"): the path's states at its candidates, in
 * this search's numbers (`z` moves the checkpoint to them), from the path's `*at` on; the state the
 * search crosses it from (`crossing` in its frontier) and that state's totals. */
static litryn_result chosen_selection(const builder *b, const litryn_optimizer_resumption *x,
                                      const kept_entry *entry, shift z, size_t crossing, size_t *at,
                                      litryn_allocator a, chunk **out)
{
    *out = NULL;
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    const size_t end = entry->chunk->end + z.candidates;
    if (crossing >= entry->chunk->state_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The path's last state before the checkpoint, or the root. */
    const state *s = &states[*at ? path[b->reverse.length - *at] : 0];
    const kept_state was = state_in(entry->chunk, crossing);
    if ((s->candidate != SIZE_MAX && s->candidate >= entry->chunk->candidate + z.candidates) ||
        was.hyphens != s->hyphens || was.fitness != (unsigned char)s->fitness ||
        ((was.flags & LITRYN_KEPT_DISCRETIONARY) != 0) != s->discretionary)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const kept_state totals = {.score = s->score,
                               .overflow = s->overflow,
                               .automatic = s->automatic,
                               .discretionaries = s->discretionaries,
                               .lines = s->lines,
                               .from = SIZE_MAX,
                               .parts = s->parts,
                               .hyphens = was.hyphens,
                               .prior = UINT32_MAX,
                               .fitness = was.fitness,
                               .flags = was.flags};
    const size_t steps = steps_below(b, *at, end);
    litryn_result status;
    chunk *c = chunk_make(a, 0, 1, steps, false, 0, 0, &status);
    if (!c)
    {
        return status;
    }
    c->crossing = crossing;
    bool fits = chunk_pack(c, NULL, &totals, 1);
    for (size_t k = 0; fits && k < steps; ++k)
    {
        fits = step_pack(&states[path[b->reverse.length - 1 - *at - k]], x->start, &c->steps[k]);
    }
    if (!fits)
    {
        chunk_let_go(c);
        return LITRYN_OK;
    }
    *at += steps;
    *out = c;
    return LITRYN_OK;
}

static litryn_result keep(builder *b, size_t last, litryn_optimizer_resumption *x,
                          litryn_optimizer_resume *r, litryn_vector *entries, bool costs,
                          bool *fits)
{
    /* The text this making of the paragraph read, which its other searches kept hold already. */
    const litryn_optimizer_resume *made = b->paragraph_resume;
    if (made && made->text)
    {
        r->text = made->text;
        ++r->text->references;
    }
    else
    {
        TRY(litryn_allocate(r->allocator, sizeof(*r->text), _Alignof(kept_text),
                            (void **)&r->text));
        *r->text =
            (kept_text){.allocator = r->allocator, .references = 1, .first_lines = x->first_lines};
        TRY(text_hold(b, b->candidates->paragraph, &r->text->held));
        r->text->spacing = x->spacing;
        litryn_driver_sequence_hold(x->spacing.sequence);
    }
    TRY(litryn_allocate(r->allocator, x->context.length, 1, (void **)&r->context));
    memcpy(r->context, x->context.data, x->context.length);
    memcpy(r->context_end, x->context_end, sizeof(r->context_end));
    r->candidates = last + 1;
    r->selected = b->reverse.length != 0;
    r->restarted = x->restarted;
    if (r->selected)
    {
        const state *end = &((const state *)b->states.data)[((const size_t *)b->reverse.data)[0]];
        r->end_score = end->score;
        r->end_parts = end->parts;
        r->end_overflow = end->overflow;
    }
    r->base = x->base;
    /* The head's checkpoints before the edit: their totals are this text's, their costs to go
     * read the text the edit changed. From x->left on the selection came another way. */
    const litryn_optimizer_resume *head = x->head;
    size_t at = 0;
    for (size_t i = 0; x->head_entry != SIZE_MAX && i < x->head_entry; ++i)
    {
        const kept_entry *e = &head->entries[i];
        chunk *selection = e->selection;
        shift selection_shift = e->selection_shift;
        if (i >= x->left)
        {
            at += steps_below(b, at, e->chunk->candidate + e->shift.candidates);
            TRY(chosen_selection(b, x, e, e->shift, ((const size_t *)x->passed.data)[i - x->left],
                                 &at, r->allocator, &selection));
            if (!selection)
            {
                *fits = false;
                return LITRYN_OK;
            }
            selection_shift = (shift){0};
        }
        else if (selection)
        {
            ++selection->references;
        }
        ++e->chunk->references;
        TRY(entry_append(entries, e->chunk, e->shift, e->flags & (unsigned char)~ENTRY_AHEAD,
                         selection, selection_shift));
    }
    const litryn_optimizer_kept_mark *marks = x->marks.data;
    /* The mark where it converged is the tail's checkpoint, which it shares. */
    const size_t live = x->converged != SIZE_MAX ? x->marks.length - 1 : x->marks.length;
    /* Every state's place in a frontier and node, none yet. */
    const litryn_u32 none = LINK_NONE;
    litryn_vector_clear(&x->where);
    litryn_vector_clear(&x->memo);
    litryn_vector_clear(&x->touched);
    TRY(litryn_vector_reserve(&x->where, b->states.length));
    TRY(litryn_vector_reserve(&x->memo, b->states.length));
    for (size_t i = 0; i < b->states.length; ++i)
    {
        (void)litryn_vector_append(&x->where, &none, 1); /* Reserved. */
        (void)litryn_vector_append(&x->memo, &none, 1);  /* Reserved. */
    }
    for (size_t i = 0; i < live; ++i)
    {
        const bool next = i + 1 < x->marks.length;
        const size_t end = next ? marks[i + 1].candidate : last + 1;
        chunk *c = NULL;
        TRY(live_chunk(b, x, &marks[i], next ? &marks[i + 1] : NULL, end, last, &at, costs,
                       r->allocator, &c));
        if (!c)
        {
            *fits = false;
            return LITRYN_OK;
        }
        TRY(entry_append(entries, c, (shift){0},
                         (unsigned char)(ENTRY_EXACT | (c->ahead ? ENTRY_AHEAD : 0)), NULL,
                         (shift){0}));
    }
    /* The tail's from where it converged: by one offset, its frontiers moved are this search's;
     * by cost to go, only the selection's states are, the others' totals another search's; on
     * another state's completion, the selection is this search's own. */
    const litryn_optimizer_resume *tail = x->tail;
    const size_t *crossings = x->crossings.data;
    for (size_t i = x->converged; x->converged != SIZE_MAX && i < tail->entry_count; ++i)
    {
        const kept_entry *e = &tail->entries[i];
        const bool joined = i >= x->joined;
        const shift moved_by = joined ? x->joined_offset : x->offset;
        const shift z = compose(e->shift, moved_by);
        chunk *selection = e->selection;
        shift selection_shift = compose(e->selection_shift, moved_by);
        if (!joined)
        {
            if (i - x->converged >= x->crossings.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(chosen_selection(b, x, e, z, crossings[i - x->converged], &at, r->allocator,
                                 &selection));
            if (!selection)
            {
                *fits = false;
                return LITRYN_OK;
            }
            selection_shift = (shift){0};
        }
        else if (selection)
        {
            ++selection->references;
        }
        ++e->chunk->references;
        TRY(entry_append(entries, e->chunk, z,
                         x->ahead_converged || x->completion != SIZE_MAX
                             ? e->flags & (unsigned char)~ENTRY_EXACT
                             : e->flags,
                         selection, selection_shift));
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_resume_keep(builder *b, size_t last, litryn_optimizer_resumption *x)
{
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = NULL;
    /* One checkpoint, the paragraph's start, resumes nothing: a paragraph of fewer lines than
     * apart its checkpoints stand keeps no search. */
    const size_t marks = x->marks.length - (x->converged != SIZE_MAX);
    const size_t count = (x->head_entry != SIZE_MAX ? x->head_entry : 0) + marks +
                         (x->converged != SIZE_MAX ? x->tail->entry_count - x->converged : 0);
    if (!x->keep || count < 2)
    {
        release_log(x);
        return LITRYN_OK;
    }
    const litryn_allocator a = litryn_optimizer_reuse_allocator(b);
    litryn_optimizer_resume *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_optimizer_resume), (void **)&r));
    *r = (litryn_optimizer_resume){.allocator = a, .references = 1};
    litryn_vector entries;
    litryn_result status =
        litryn_vector_init(&entries, a, sizeof(kept_entry), _Alignof(kept_entry));
    bool fits = true;
    bool costs = false;
    if (status == LITRYN_OK)
    {
        status = onward_find(b, last, x, &costs);
    }
    if (status == LITRYN_OK)
    {
        status = keep(b, last, x, r, &entries, costs, &fits);
    }
    /* What the log, costs and completions being found held. */
    const litryn_vector *held[] = {&x->edges,   &x->overflows, &x->alias, &x->onward,
                                   &x->marked,  &x->where,     &x->memo,  &x->nodes,
                                   &x->touched, &x->stack,     &x->links};
    size_t log = 0;
    for (size_t i = 0; i < sizeof(held) / sizeof(*held); ++i)
    {
        log += held[i]->capacity * held[i]->element_size;
    }
    b->report.interactive.resume_log_bytes = maximum(log, b->report.interactive.resume_log_bytes);
    release_log(x);
    if (status == LITRYN_OK && fits && entries.length)
    {
        status = litryn_allocate(a, entries.length * sizeof(kept_entry), _Alignof(kept_entry),
                                 (void **)&r->entries);
        if (status == LITRYN_OK)
        {
            memcpy(r->entries, entries.data, entries.length * sizeof(kept_entry));
            r->entry_count = entries.length;
            entries.length = 0;
        }
    }
    const kept_entry *left = entries.data;
    for (size_t i = 0; i < entries.length; ++i)
    {
        chunk_let_go(left[i].chunk);
        chunk_let_go(left[i].selection);
    }
    litryn_vector_destroy(&entries);
    if (status != LITRYN_OK || !fits)
    {
        litryn_optimizer_resume_let_go(r);
        return status;
    }
    x->kept = r;
    return LITRYN_OK;
}

/* ---- The verify control's comparison. ---- */

static bool same_step(const kept_step *a, const kept_step *z)
{
    return a->candidate == z->candidate && a->automatic == z->automatic &&
           a->discretionaries == z->discretionaries && a->lines == z->lines &&
           a->expansion_range.start == z->expansion_range.start &&
           a->expansion_range.end == z->expansion_range.end &&
           a->left_splice_floor == z->left_splice_floor && a->hyphens == z->hyphens &&
           a->fitness == z->fitness && a->tolerance == z->tolerance && a->flags == z->flags &&
           a->use == z->use && a->record_count == z->record_count;
}

static bool same_kept_state(const kept_state *a, const kept_state *z)
{
    return a->score == z->score && a->overflow == z->overflow && a->automatic == z->automatic &&
           a->discretionaries == z->discretionaries && a->lines == z->lines && a->from == z->from &&
           a->parts == z->parts && a->hyphens == z->hyphens && a->prior == z->prior &&
           a->fitness == z->fitness && a->flags == z->flags;
}

/* Whether state k's completion is alike in two entries' chunks: the same candidates, then the same
 * end or the same place in the next frontier; and in one place among its frontier's. */
static bool same_completion(const kept_entry *a, const kept_entry *z, size_t k)
{
    litryn_u32 x = a->chunk->links[k];
    litryn_u32 y = z->chunk->links[k];
    while (x < a->chunk->node_count && y < z->chunk->node_count)
    {
        const packed_node u = a->chunk->nodes[x];
        const packed_node v = z->chunk->nodes[y];
        if (wide(u.candidate) + a->shift.candidates != wide(v.candidate) + z->shift.candidates)
        {
            return false;
        }
        x = u.next;
        y = v.next;
    }
    return x == y && x >= a->chunk->node_count && y >= z->chunk->node_count &&
           a->chunk->ahead[k].rank == z->chunk->ahead[k].rank;
}

/* Whether the ways to state k of the next frontier are alike in two entries' chunks: from the same
 * place through the same candidates. */
static bool same_way(const kept_entry *a, const kept_entry *z, size_t k)
{
    litryn_u32 x = a->chunk->ways[k];
    litryn_u32 y = z->chunk->ways[k];
    while (!(x & LINK_PLACE) && !(y & LINK_PLACE))
    {
        const packed_node u = a->chunk->nodes[x];
        const packed_node v = z->chunk->nodes[y];
        if (wide(u.candidate) + a->shift.candidates != wide(v.candidate) + z->shift.candidates)
        {
            return false;
        }
        x = u.next;
        y = v.next;
    }
    return x == y;
}

/* Whether the greatest score a resumed search keeps bounds a fresh one's. It holds no parts, so
 * that moved by an offset whose parts carry it stands one low, as the headroom of a convergence
 * allows for. */
static bool bounds_score(litryn_u64 resumed, litryn_u64 fresh)
{
    return fresh <= resumed || fresh - resumed == 1;
}

bool litryn_optimizer_resume_equal(const litryn_optimizer_resume *resumed,
                                   const litryn_optimizer_resume *fresh)
{
    if (!resumed || !fresh || resumed->entry_count != fresh->entry_count ||
        resumed->candidates != fresh->candidates || resumed->selected != fresh->selected ||
        resumed->restarted != fresh->restarted)
    {
        return false;
    }
    for (size_t i = 0; i < resumed->entry_count; ++i)
    {
        litryn_optimizer_kept_frontier f;
        litryn_optimizer_kept_frontier g;
        litryn_optimizer_resume_checkpoint(resumed, i, &f);
        litryn_optimizer_resume_checkpoint(fresh, i, &g);
        if (f.candidate != g.candidate || f.end != g.end || f.retired_start != g.retired_start ||
            f.back != g.back || f.reach != g.reach ||
            (f.patch_hang >= 0 && f.patch_hang != g.patch_hang) ||
            ((resumed->entries[i].flags & fresh->entries[i].flags & ENTRY_EXACT) &&
             (f.reached != g.reached || !bounds_score(f.most_score, g.most_score) ||
              f.most_overflow < g.most_overflow)) ||
            f.crossing != g.crossing || f.group_count != g.group_count ||
            f.state_count != g.state_count || steps_past(resumed, i) != steps_past(fresh, i))
        {
            return false;
        }
        for (size_t k = 0; k < f.group_count; ++k)
        {
            const kept_group x = litryn_optimizer_kept_group_at(&f, k);
            const kept_group y = litryn_optimizer_kept_group_at(&g, k);
            if (x.candidate != y.candidate || x.count != y.count || x.midpoint != y.midpoint)
            {
                return false;
            }
        }
        /* Where one search's frontier is another's moved (ENTRY_EXACT), only the selection's
         * state there is compared by its totals (its line count among them, and the frontier's
         * best one), and the others by their keys. Which of the lines ending alike in a state it
         * keeps follows the totals too, and only an exact frontier, loaded, reads where that line
         * started. */
        const bool exact = (resumed->entries[i].flags & fresh->entries[i].flags & ENTRY_EXACT) != 0;
        const bool costs = (resumed->entries[i].flags & fresh->entries[i].flags & ENTRY_AHEAD) &&
                           f.chunk->ahead && g.chunk->ahead;
        for (size_t k = 0; k < f.state_count; ++k)
        {
            kept_state x = litryn_optimizer_kept_state_at(&f, k);
            kept_state y = litryn_optimizer_kept_state_at(&g, k);
            if (!exact && k != f.crossing)
            {
                x.score = y.score;
                x.parts = y.parts;
                x.overflow = y.overflow;
                x.automatic = y.automatic;
                x.discretionaries = y.discretionaries;
                x.lines = y.lines;
            }
            if (!exact)
            {
                x.from = y.from;
                x.prior = y.prior;
                x.flags = (unsigned char)((x.flags & ~LITRYN_KEPT_FROM_PREFIX) |
                                          (y.flags & LITRYN_KEPT_FROM_PREFIX));
            }
            if (!same_kept_state(&x, &y))
            {
                return false;
            }
            if (costs)
            {
                const ahead u = ahead_in(f.chunk, k);
                const ahead v = ahead_in(g.chunk, k);
                if (u.reaches != v.reaches ||
                    (u.reaches && (ahead_below(&u, &v) || ahead_below(&v, &u))) ||
                    !same_completion(&resumed->entries[i], &fresh->entries[i], k))
                {
                    return false;
                }
            }
        }
        for (size_t k = 0; exact && k < f.chunk->way_count; ++k)
        {
            if (f.chunk->way_count != g.chunk->way_count ||
                !same_way(&resumed->entries[i], &fresh->entries[i], k))
            {
                return false;
            }
        }
        const chunk *sa = selection_of(&resumed->entries[i]);
        const chunk *sz = selection_of(&fresh->entries[i]);
        for (size_t k = 0; k < steps_past(resumed, i); ++k)
        {
            const kept_step x =
                step_moved(step_in(sa, k), selection_shift_of(&resumed->entries[i]));
            const kept_step y = step_moved(step_in(sz, k), selection_shift_of(&fresh->entries[i]));
            if (!same_step(&x, &y))
            {
                return false;
            }
        }
    }
    return true;
}

/* ---- Kept lines. ---- */

/* The kept search's selected line j (from the paragraph's first) ending at candidate `to` after
 * one from candidate `from`, its only line there: its selection holds a state at `to` whose one
 * line follows the state at `from` (SIZE_MAX: the paragraph's start). SIZE_MAX: none. */
static size_t line_between(const litryn_optimizer_resume *r, size_t from, size_t to)
{
    kept_step k;
    size_t previous = SIZE_MAX;
    if (!r || !resume_step_at(r, to, &k, &previous) || previous != from || k.record_count != 1 ||
        k.lines <= r->base)
    {
        return SIZE_MAX;
    }
    return k.lines - r->base - 1;
}

void litryn_optimizer_found_rewind(litryn_vector *runs, size_t keep)
{
    const litryn_optimizer_found *f = runs->data;
    while (runs->length > keep)
    {
        litryn_compose_prefix_destroy(f[--runs->length].rest);
    }
}

litryn_result litryn_optimizer_found_append(litryn_vector *runs, const litryn_optimizer_found *more,
                                            size_t count)
{
    TRY(litryn_vector_reserve(runs, runs->length + count));
    for (size_t i = 0; i < count; ++i)
    {
        TRY(litryn_compose_prefix_retain(more[i].rest));
        TRY(litryn_vector_append(runs, &more[i], 1));
    }
    return LITRYN_OK;
}

bool litryn_optimizer_found_whole(const litryn_vector *runs, size_t lines)
{
    const litryn_optimizer_found *f = runs->data;
    size_t told = 0;
    for (size_t i = 0; i < runs->length; ++i)
    {
        told += f[i].count;
    }
    return runs->length && told == lines;
}

/* The lines state n of the selection sets, its predecessor's `previous`: a taken state's all
 * those of the tail's selection it stands for. */
static size_t lines_set(const builder *b, size_t n, size_t previous)
{
    const state *states = b->states.data;
    const state *s = &states[n];
    return s->taken ? s->lines - states[previous].lines
                    : minimum(s->record_count, LITRYN_OPTIMIZER_EDGE_LINES);
}

/* Whether `count` lines from the paragraph's line `line` and from line `at` of kept search r's
 * paragraph stand alike there: past both paragraphs' first lines, or one line in one place of the
 * same first lines. */
static bool placed_alike(const litryn_optimizer_resumption *x, const litryn_optimizer_resume *r,
                         size_t line, size_t at, size_t count)
{
    const litryn_optimizer_line_place place =
        litryn_optimizer_place_after(x->first_lines.lines, line);
    return place == litryn_optimizer_place_after(r->text->first_lines.lines, at) &&
           (place == LITRYN_OPTIMIZER_LINE_BODY ||
            (count == 1 && same_context(r, x, LITRYN_OPTIMIZER_CONTEXT_FIRST_LINES)));
}

/* Whether run f, from the selection's line `line` of `lines` on, its last set as `now`, stands
 * where line f->line on of the plan of kept search r stood, moved by `by` bytes: the paragraph's
 * first and last lines exactly where the held ones are, at the same lines with per-line measures,
 * and the last's breaks the held one's. */
static bool stands(const builder *b, const litryn_optimizer_resumption *x,
                   const litryn_optimizer_resume *r, litryn_optimizer_found *f, size_t line,
                   size_t lines, size_t by, const litryn_line_plan_line *now)
{
    size_t plan_lines = 0;
    const litryn_optimizer_plan_line *ls =
        f->line == SIZE_MAX ? NULL : litryn_optimizer_reuse_plan_lines(b, f->plan, &plan_lines);
    const size_t count = f->count;
    if (f->line >= plan_lines || count > plan_lines - f->line)
    {
        return false;
    }
    const litryn_line_plan_line *held = &ls[f->line + count - 1].value.selected;
    f->start = by + x->start;
    f->kept = &ls[f->line];
    return placed_alike(x, r, line, f->line, count) &&
           (line + count == lines) == (f->line + count == plan_lines) &&
           (!b->request->line_measure_count || line == f->line) &&
           (!b->free_measure ||
            held->measure == litryn_optimizer_line_measure(b, line + count - 1)) &&
           held->logical_start + f->start == now->logical_start &&
           held->visible_end + f->start == now->visible_end &&
           held->consumed_boundary + f->start == now->consumed_boundary && held->end == now->end &&
           held->source == now->source && held->continuation == now->continuation;
}

/* Run f of the selection's next lines in b->found: with the run before it where its lines go on as
 * they do in one plan. */
static litryn_result found_add(builder *b, litryn_optimizer_found f)
{
    litryn_optimizer_found *last =
        b->found.length ? (litryn_optimizer_found *)b->found.data + b->found.length - 1 : NULL;
    if (!last || !last->kept || !f.kept || last->kept + last->count != f.kept ||
        last->plan != f.plan || last->start != f.start)
    {
        return litryn_optimizer_found_append(&b->found, &f, 1);
    }
    TRY(litryn_compose_prefix_retain(f.rest));
    litryn_compose_prefix_destroy(last->rest);
    last->count += f.count;
    last->rest = f.rest;
    last->rested = f.rested;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_resume_found(builder *b, const litryn_optimizer_resumption *x)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    size_t lines = 0;
    for (size_t i = 0; i < b->reverse.length; ++i)
    {
        lines += lines_set(b, path[i], i + 1 < b->reverse.length ? path[i + 1] : 0);
    }
    const bool resumed = x->head || x->tail;
    /* Live lines are the head's before the first candidate whose edges read the change, none before
     * the checkpoint it resumed at, and the tail's from the first whose edges read only settled
     * bytes. */
    size_t head_end = x->candidate;
    while (resumed && x->head && head_end < b->candidates->count &&
           litryn_optimizer_fast_reads(b, litryn_optimizer_candidate_at(b, head_end)).end <=
               x->start + x->change)
    {
        ++head_end;
    }
    size_t line = 0;
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const size_t n = path[i - 1];
        const state *s = &states[n];
        const size_t p = i < b->reverse.length ? path[i] : 0;
        if (s->taken)
        {
            /* The tail's selection's lines from the convergence on, moved, as one run: the
             * convergence proved them its lines. */
            const size_t count = lines_set(b, n, p);
            litryn_optimizer_found f = {.plan = SIZE_MAX, .line = SIZE_MAX, .count = count};
            /* The kept search's line after the run. The paragraph can have fewer lines before the
             * run than the kept one, as the second half of a split has: counted modulo
             * SIZE_MAX + 1. */
            const size_t end = s->lines - x->base - x->joined_offset.lines;
            if (resumed && s->record_count && end >= count)
            {
                f.plan = x->tail_plan;
                f.line = end - count;
                if (!stands(b, x, x->tail, &f, line, lines, x->shift.bytes,
                            &s->records[minimum(s->record_count, LITRYN_OPTIMIZER_EDGE_LINES) - 1]
                                 .selected))
                {
                    f = (litryn_optimizer_found){
                        .plan = SIZE_MAX, .line = SIZE_MAX, .count = count};
                }
            }
            TRY(found_add(b, f));
            line += count;
            continue;
        }
        const size_t count = minimum(s->record_count, LITRYN_OPTIMIZER_EDGE_LINES);
        /* The selection's states before the checkpoint came without what their breaks leave. */
        const bool rested = s->prefix || n < x->prefix_at || n >= x->prefix_at + x->prefix;
        for (size_t k = 0; k < count; ++k, ++line)
        {
            litryn_optimizer_found f = {.plan = SIZE_MAX, .line = SIZE_MAX, .count = 1};
            const litryn_optimizer_resume *kept = NULL; /* The search that plan keeps. */
            size_t by = 0;                              /* The bytes its lines move by. */
            const size_t from = p ? states[p].candidate : SIZE_MAX;
            if (!resumed)
            {
                /* Searched from the start and converging nowhere: no line is known kept. */
            }
            else if ((n >= x->prefix_at && n < x->prefix_at + x->prefix) ||
                     (n >= x->loaded && n < x->loaded + x->loaded_count))
            {
                /* A state the head's selection holds, with its lines. */
                kept = x->head;
                f.plan = x->head_plan;
                f.line = s->lines - x->base - count + k;
            }
            else if (count == 1 && x->head && s->candidate < head_end &&
                     (from == SIZE_MAX || from < head_end))
            {
                kept = x->head;
                f.plan = x->head_plan;
                f.line = line_between(x->head, from, s->candidate);
            }
            else if (count == 1 && x->tail && from != SIZE_MAX && settled(b, x, from))
            {
                kept = x->tail;
                f.plan = x->tail_plan;
                f.line = line_between(x->tail, from - x->shift.candidates,
                                      s->candidate - x->shift.candidates);
                by = x->shift.bytes;
            }
            /* The same line, moved, in the same place among the first and last lines and the
             * measures. */
            if (!kept || !stands(b, x, kept, &f, line, lines, by, &s->records[k].selected))
            {
                f = (litryn_optimizer_found){.plan = SIZE_MAX, .line = SIZE_MAX, .count = 1};
            }
            f.rested = k + 1 == count && rested;
            f.rest = f.rested ? s->prefix : NULL;
            TRY(found_add(b, f));
        }
    }
    return LITRYN_OK;
}
