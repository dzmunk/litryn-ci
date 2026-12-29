#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"
#include <limits.h>
#include <string.h>

/* A paragraph's kept search (PARAGRAPH_OPTIMIZATION "Resumed search"). A search's states at a
 * candidate follow from the edges ending there, and an edge reads only its line's text and
 * shaping, the patches at its two ends and the admission of its break. A kept search holds what its
 * search read (the shaping's and line breaks' chunks by reference) and the search in chunks: at a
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

/* Lines between two checkpoints a search keeps (litryn_optimizer_resume_due): at least
 * KEPT_LINES, and enough that the frontier kept at the first costs at most KEPT_LINE_BYTES a line
 * of them. A resumed search searches at most these again before the edit, and a chunk's frontier
 * is shared by its lines. Typing latency comes first: a window of lines' frontier (some 400
 * states) still keeps a checkpoint every 16 lines, and only wider ones spread. */
#define KEPT_LINES ((size_t)16)
#define KEPT_LINE_BYTES ((size_t)1024)

/* Scalars a patch's shaping may read past its own text, as the context a shaper is given. */
#define RESUME_CONTEXT_SCALARS ((size_t)8)

/* A run as an edge reads it, its places from its paragraph's start: its style is the resume key's
 * (its spans). */
typedef struct kept_run
{
    size_t logical_start, end, context_start, first_glyph, first_cluster;
    litryn_typesetting_face face;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
    litryn_u32 units_per_em, capabilities;
    bool joins_next;
} kept_run;

/* A paragraph's text as its search reads it, every number from the paragraph's first: the
 * shaping's pieces holding its records (`view`, whose pieces are `pieces`), its runs, and its line
 * breaks' and hyphenation's chunks. */
typedef struct held_text
{
    litryn_typesetting_view view;
    litryn_typesetting_piece *pieces;
    size_t piece_count;
    kept_run *runs;
    size_t run_count;
    litryn_linebreak_paragraph breaks;
    litryn_hyphenation_paragraph hyphens;
    size_t length;
} held_text;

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

/* A state's cost to go as its chunk holds it (litryn_optimizer_ahead): with `reaches` zero, none.
 * A chunk whose costs do not fit keeps none. */
typedef struct packed_ahead
{
    litryn_u64 score, overflow;
    litryn_u32 parts;
    litryn_u16 automatic, discretionaries, lines;
    unsigned char reaches;
} packed_ahead;

_Static_assert(sizeof(packed_ahead) == 32, "a kept cost to go is 32 bytes");

/* A state's least completion as its chunk holds it (PARAGRAPH_OPTIMIZATION "Least completions"):
 * from each frontier state a link (`links`), and the completion's states at the chunk's candidates
 * as nodes, each its candidate and the link from it. A link is a node's index; or with LINK_NEXT
 * the place of the state it crosses the next checkpoint from in that frontier; LINK_END where the
 * state ends the paragraph; LINK_NONE where no completion is kept (its least goes back to an
 * earlier state, or none reaches the end). LINK_TIED: another next state completes alike, so the
 * search's tie-breaks, not the totals, would choose. */
typedef struct packed_node
{
    litryn_u32 candidate, next;
} packed_node;

#define LINK_NONE UINT32_MAX
#define LINK_END (UINT32_MAX - 1u)
#define LINK_NEXT 0x80000000u
#define LINK_TIED 0x40000000u
#define LINK_INDEX 0x3fffffffu

/* A state's next state on its least completion while a search is kept (`best`): its index, or
 * BEST_NONE none, or for a state of the frontier converged at, its completion the tail's: past the
 * checkpoint (BEST_AFTER) or through an earlier state, which this search's edges find
 * (BEST_BEFORE); with BEST_TIED where another completes alike. */
#define BEST_NONE 0x7fffffffu
#define BEST_AFTER 0x7ffffffeu
#define BEST_BEFORE 0x7ffffffdu
#define BEST_TIED 0x80000000u

typedef struct litryn_optimizer_kept_chunk
{
    litryn_allocator allocator;
    size_t references, size;
    size_t candidate, end, reached, retired_start, back, reach, crossing;
    litryn_u64 most_score, most_overflow;
    litryn_u64 base_score, base_overflow;
    size_t base_automatic, base_discretionaries, base_lines;
    litryn_u32 base_parts;
    size_t group_count, state_count, step_count;
    packed_group *groups;
    packed_state *states;
    packed_step *steps;
    packed_ahead *ahead; /* For each state; NULL: none kept. */
    litryn_u32 *links;   /* For each state, with `ahead`. */
    packed_node *nodes;
    size_t node_count;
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
 * do is give live predecessors: a search resuming from it (litryn_optimizer_resume_back) would
 * take another search's totals as this text's, so only EXACT entries are loaded, and verification
 * compares the totals of the others' states only where both records are EXACT.
 *
 * AHEAD: its chunk's costs to go and completions are this text's: lost where a head's entry is
 * copied, since the text ahead of it changed.
 *
 * `selection`: past a convergence by another state's completion, the selection's steps from the
 * checkpoint, the frontier state it crosses from and that state's totals, moved by
 * `selection_shift`; the chunk's frontier is the converged-on search's, whose own selection it
 * holds is not this one. Such an entry is not EXACT, and no search converges on it by one offset:
 * its frontier moved alike selects the converged-on search's selection, not this one. NULL: the
 * chunk's own. */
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

/* An item or styled range of a kept paragraph (litryn_paragraph_key_span): where it ends in the
 * paragraph, above its block's base (`bases`, one for each SPAN_BLOCK spans), and which of the
 * paragraph's distinct key values its bytes are, with where it starts: where the span before it
 * ends, or with SAME_START where that one starts (a styled range at the start of its item), or
 * with OWN_START at its own `starts` entry. A paragraph whose spans do not fit keeps nothing. */
typedef struct kept_span
{
    litryn_u16 end, value;
} kept_span;

#define SPAN_BLOCK 64
#define SAME_START 0x8000u
#define OWN_START 0x4000u
#define VALUE_BITS 0x3fffu

typedef struct kept_value
{
    size_t at, length; /* In the pool. */
} kept_value;

/* A paragraph's text as its kept searches read it, and its items and styled ranges, each distinct
 * value of their key bytes once: shared by the searches of one making. */
typedef struct kept_text
{
    litryn_allocator allocator;
    size_t references;
    held_text held;
    kept_span *spans;
    size_t span_count;
    litryn_u32 *bases; /* For each SPAN_BLOCK spans, the least end. */
    size_t base_count;
    litryn_u32 *starts; /* For each span with OWN_START, in order. */
    size_t start_count;
    kept_value *values;
    size_t value_count;
    unsigned char *pool;
    size_t pool_length;
} kept_text;

static size_t span_blocks(size_t spans)
{
    return (spans + SPAN_BLOCK - 1) / SPAN_BLOCK;
}

static size_t span_end(const kept_text *t, size_t i)
{
    return (size_t)t->bases[i / SPAN_BLOCK] + t->spans[i].end;
}

/* One search of a paragraph kept: what it read beside the text (`context`, `spans`) and its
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
    /* Its context's bytes before the text's first span (`split` of them) and after its last. */
    unsigned char *context;
    size_t context_length, split;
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

static void paragraph_clusters(const litryn_typesetting_view *t,
                               const litryn_typesetting_paragraph *p, size_t *first, size_t *count)
{
    *first = *count = 0;
    if (p->run_count)
    {
        const litryn_typesetting_run_view a_at = litryn_typesetting_run_at(t, p->first_run);
        const litryn_typesetting_run_view *a = &a_at;
        const litryn_typesetting_run_view z_at =
            litryn_typesetting_run_at(t, p->first_run + p->run_count - 1);
        const litryn_typesetting_run_view *z = &z_at;
        *first = a->first_cluster;
        *count = z->first_cluster + z->record->cluster_count - a->first_cluster;
    }
}

static void paragraph_glyphs(const litryn_typesetting_view *t,
                             const litryn_typesetting_paragraph *p, size_t *first, size_t *count)
{
    *first = *count = 0;
    if (p->run_count)
    {
        const litryn_typesetting_run_view a_at = litryn_typesetting_run_at(t, p->first_run);
        const litryn_typesetting_run_view *a = &a_at;
        const litryn_typesetting_run_view z_at =
            litryn_typesetting_run_at(t, p->first_run + p->run_count - 1);
        const litryn_typesetting_run_view *z = &z_at;
        *first = a->first_glyph;
        *count = z->first_glyph + z->record->glyph_count - a->first_glyph;
    }
}

/* Paragraph pi's text as builder b reads it, its pieces and runs in `pieces` and `runs`, which
 * own them until they change. */
static litryn_result text_of(const builder *b, size_t pi, litryn_vector *pieces,
                             litryn_vector *runs, held_text *out)
{
    const litryn_typesetting_view *t = &b->text;
    const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(t, pi);
    const litryn_typesetting_paragraph *p = &p_shaped;
    size_t base[LITRYN_TYPESETTING_KINDS] = {p->first_scalar, p->first_grapheme, 0, 0};
    size_t count[LITRYN_TYPESETTING_KINDS] = {p->scalar_count, p->grapheme_count, 0, 0};
    paragraph_glyphs(t, p, &base[LITRYN_TYPESETTING_GLYPHS], &count[LITRYN_TYPESETTING_GLYPHS]);
    paragraph_clusters(t, p, &base[LITRYN_TYPESETTING_CLUSTERS],
                       &count[LITRYN_TYPESETTING_CLUSTERS]);
    const size_t item = p->scalar_count ? litryn_typesetting_scalar_at(t, p->first_scalar).item : 0;
    size_t lo = SIZE_MAX;
    size_t hi = 0;
    for (unsigned k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
    {
        if (count[k])
        {
            lo = minimum(lo, (size_t)(litryn_typesetting_seek(t, k, base[k]) - t->pieces));
            hi = maximum(
                hi, (size_t)(litryn_typesetting_seek(t, k, base[k] + count[k] - 1) - t->pieces));
        }
    }
    litryn_vector_clear(pieces);
    for (size_t i = lo; lo != SIZE_MAX && i <= hi; ++i)
    {
        litryn_typesetting_piece q = t->pieces[i];
        for (unsigned k = 0; k < LITRYN_TYPESETTING_KINDS; ++k)
        {
            q.first[k] = q.first[k] > base[k] ? q.first[k] - base[k] : 0;
            q.delta[k] -= base[k];
        }
        q.logical -= p->logical_start;
        q.items -= item;
        q.runs -= p->first_run;
        q.paragraph = q.paragraph_end = 0;
        TRY(litryn_vector_append(pieces, &q, 1));
    }
    litryn_vector_clear(runs);
    for (size_t i = 0; i < p->run_count; ++i)
    {
        const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(t, p->first_run + i);
        const litryn_typesetting_run_view *r = &r_at;
        const kept_run k = {.logical_start = r->logical_start - p->logical_start,
                            .end = r->logical_start + r->record->logical_length - p->logical_start,
                            .context_start = r->context_start - p->logical_start,
                            .first_glyph = r->first_glyph - base[LITRYN_TYPESETTING_GLYPHS],
                            .first_cluster = r->first_cluster - base[LITRYN_TYPESETTING_CLUSTERS],
                            .face = r->record->face,
                            .level = r->record->level,
                            .direction = r->record->direction,
                            .script = r->record->script,
                            .units_per_em = r->record->units_per_em,
                            .capabilities = r->record->capabilities,
                            .joins_next = r->record->joins_next};
        TRY(litryn_vector_append(runs, &k, 1));
    }
    *out = (held_text){.pieces = pieces->data,
                       .piece_count = pieces->length,
                       .runs = runs->data,
                       .run_count = runs->length,
                       .breaks = litryn_linebreak_paragraph_at(&b->breaks, pi),
                       .length = p->logical_length};
    out->view = (litryn_typesetting_view){.pieces = out->pieces,
                                          .piece_count = out->piece_count,
                                          .scalar_count = count[LITRYN_TYPESETTING_SCALARS],
                                          .grapheme_count = count[LITRYN_TYPESETTING_GRAPHEMES],
                                          .glyph_count = count[LITRYN_TYPESETTING_GLYPHS],
                                          .cluster_count = count[LITRYN_TYPESETTING_CLUSTERS]};
    out->breaks.input_paragraph = out->breaks.logical_start = out->breaks.first_opportunity = 0;
    if (pi < b->hyphens.paragraph_count)
    {
        out->hyphens = litryn_hyphenation_paragraph_at(&b->hyphens, pi);
        out->hyphens.paragraph = out->hyphens.logical_start = out->hyphens.first_scalar = 0;
        out->hyphens.first_grapheme = out->hyphens.first_span = out->hyphens.first_candidate = 0;
    }
    return LITRYN_OK;
}

static void text_let_go(litryn_allocator a, held_text *h)
{
    for (size_t i = 0; i < h->piece_count; ++i)
    {
        litryn_typesetting_chunk_let_go(h->pieces[i].chunk);
    }
    if (h->pieces)
    {
        litryn_deallocate(a, h->pieces, h->piece_count * sizeof(*h->pieces),
                          _Alignof(litryn_typesetting_piece));
    }
    if (h->runs)
    {
        litryn_deallocate(a, h->runs, h->run_count * sizeof(*h->runs), _Alignof(kept_run));
    }
    litryn_linebreak_chunk_let_go(h->breaks.chunk);
    litryn_hyphenation_chunk_let_go(h->hyphens.chunk);
    *h = (held_text){0};
}

/* The text `now` held by a kept search: its arrays copied, its chunks held. */
static litryn_result text_hold(litryn_allocator a, const held_text *now, held_text *out)
{
    *out = (held_text){0};
    if (now->piece_count)
    {
        TRY(litryn_allocate(a, now->piece_count * sizeof(*now->pieces),
                            _Alignof(litryn_typesetting_piece), (void **)&out->pieces));
        memcpy(out->pieces, now->pieces, now->piece_count * sizeof(*now->pieces));
        out->piece_count = now->piece_count;
        for (size_t i = 0; i < now->piece_count; ++i)
        {
            litryn_typesetting_chunk_hold(now->pieces[i].chunk);
        }
    }
    if (now->run_count)
    {
        const litryn_result status = litryn_allocate(a, now->run_count * sizeof(*now->runs),
                                                     _Alignof(kept_run), (void **)&out->runs);
        if (status != LITRYN_OK)
        {
            text_let_go(a, out);
            return status;
        }
        memcpy(out->runs, now->runs, now->run_count * sizeof(*now->runs));
        out->run_count = now->run_count;
    }
    out->breaks = now->breaks;
    out->hyphens = now->hyphens;
    litryn_linebreak_chunk_hold(out->breaks.chunk);
    litryn_hyphenation_chunk_hold(out->hyphens.chunk);
    out->length = now->length;
    out->view = now->view;
    out->view.pieces = out->pieces;
    return LITRYN_OK;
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
        text_let_go(a, &t->held);
        if (t->spans)
        {
            litryn_deallocate(a, t->spans, t->span_count * sizeof(kept_span), _Alignof(kept_span));
        }
        if (t->bases)
        {
            litryn_deallocate(a, t->bases, t->base_count * sizeof(*t->bases), _Alignof(litryn_u32));
        }
        if (t->starts)
        {
            litryn_deallocate(a, t->starts, t->start_count * sizeof(*t->starts),
                              _Alignof(litryn_u32));
        }
        if (t->values)
        {
            litryn_deallocate(a, t->values, t->value_count * sizeof(kept_value),
                              _Alignof(kept_value));
        }
        if (t->pool)
        {
            litryn_deallocate(a, t->pool, t->pool_length, 1);
        }
        litryn_deallocate(a, t, sizeof(*t), _Alignof(kept_text));
    }
}

static size_t span_from(const litryn_paragraph_key_span *spans, size_t i)
{
    return i ? spans[i - 1].bytes_end : spans[0].bytes;
}

static litryn_u64 bytes_hash(const unsigned char *p, size_t n)
{
    litryn_u64 h = 0xcbf29ce484222325u;
    for (size_t i = 0; i < n; ++i)
    {
        h = (h ^ p[i]) * 0x100000001b3u;
    }
    return h;
}

/* The search's spans (x->spans, their bytes in x->context) kept in t: each distinct value of
 * their bytes once, found by an exact comparison. *fits false where they do not fit (kept_span). */
static litryn_result keep_spans(kept_text *t, const litryn_optimizer_resumption *x, bool *fits)
{
    const litryn_paragraph_key_span *spans = x->spans.data;
    const unsigned char *bytes = x->context.data;
    const size_t n = x->spans.length;
    const litryn_allocator a = t->allocator;
    if (!n)
    {
        return LITRYN_OK;
    }
    /* Each block's least end, every end within 16 bits of it. */
    TRY(litryn_allocate(a, span_blocks(n) * sizeof(*t->bases), _Alignof(litryn_u32),
                        (void **)&t->bases));
    t->base_count = span_blocks(n);
    for (size_t b = 0; b < t->base_count; ++b)
    {
        size_t least = SIZE_MAX;
        size_t most = 0;
        for (size_t i = b * SPAN_BLOCK; i < n && i < (b + 1) * SPAN_BLOCK; ++i)
        {
            least = minimum(least, spans[i].end);
            most = maximum(most, spans[i].end);
        }
        if (least >= UINT32_MAX || most - least > UINT16_MAX)
        {
            *fits = false;
            break;
        }
        t->bases[b] = (litryn_u32)least;
    }
    /* The spans starting where neither the one before ends nor it starts. */
    size_t own = 0;
    for (size_t i = 0; i < n; ++i)
    {
        own += spans[i].start != (i ? spans[i - 1].end : 0) &&
               (!i || spans[i].start != spans[i - 1].start);
    }
    if (own)
    {
        TRY(litryn_allocate(a, own * sizeof(*t->starts), _Alignof(litryn_u32),
                            (void **)&t->starts));
        t->start_count = own;
    }
    size_t capacity = 16;
    while (capacity < 2 * n)
    {
        capacity *= 2;
    }
    litryn_u32 *table = NULL;
    TRY(litryn_allocate(a, capacity * sizeof(*table), _Alignof(litryn_u32), (void **)&table));
    for (size_t i = 0; i < capacity; ++i)
    {
        table[i] = UINT32_MAX;
    }
    litryn_result status =
        litryn_allocate(a, n * sizeof(kept_span), _Alignof(kept_span), (void **)&t->spans);
    if (status == LITRYN_OK)
    {
        t->span_count = n;
    }
    if (!*fits)
    {
        litryn_deallocate(a, table, capacity * sizeof(*table), _Alignof(litryn_u32));
        return status;
    }
    /* First the value each span is: the first span with its bytes, numbered in order. */
    size_t distinct = 0;
    size_t pool = 0;
    for (size_t i = 0; status == LITRYN_OK && i < n; ++i)
    {
        const size_t from = span_from(spans, i);
        const size_t length = spans[i].bytes_end - from;
        size_t slot = (size_t)bytes_hash(bytes + from, length) & (capacity - 1);
        for (;; slot = (slot + 1) & (capacity - 1))
        {
            const litryn_u32 first = table[slot];
            if (first == UINT32_MAX)
            {
                table[slot] = (litryn_u32)i;
                t->spans[i].value = (litryn_u16)distinct++;
                pool += length;
                break;
            }
            const size_t first_from = span_from(spans, first);
            if (spans[first].bytes_end - first_from == length &&
                !memcmp(bytes + first_from, bytes + from, length))
            {
                t->spans[i].value = t->spans[first].value;
                break;
            }
        }
        t->spans[i].end = (litryn_u16)(spans[i].end - t->bases[i / SPAN_BLOCK]);
        if (distinct > VALUE_BITS)
        {
            *fits = false;
            break;
        }
    }
    litryn_deallocate(a, table, capacity * sizeof(*table), _Alignof(litryn_u32));
    if (!*fits)
    {
        return status;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, distinct * sizeof(kept_value), _Alignof(kept_value),
                                 (void **)&t->values);
    }
    if (status == LITRYN_OK)
    {
        t->value_count = distinct;
        status = litryn_allocate(a, pool ? pool : 1, 1, (void **)&t->pool);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    t->pool_length = pool ? pool : 1;
    /* Then each value's bytes, from its first span, and each span's start. */
    size_t at = 0;
    size_t next = 0;
    for (size_t i = 0, k = 0; i < n; ++i)
    {
        const litryn_u16 value = t->spans[i].value;
        /* A span starting where the one before it ends needs no mark. */
        const bool follows = spans[i].start == (i ? spans[i - 1].end : 0);
        if (!follows && i && spans[i].start == spans[i - 1].start)
        {
            t->spans[i].value = (litryn_u16)(t->spans[i].value | SAME_START);
        }
        else if (!follows)
        {
            t->starts[k++] = (litryn_u32)spans[i].start;
            t->spans[i].value = (litryn_u16)(t->spans[i].value | OWN_START);
        }
        if (value == next)
        {
            const size_t from = span_from(spans, i);
            const size_t length = spans[i].bytes_end - from;
            memcpy(t->pool + at, bytes + from, length);
            t->values[next++] = (kept_value){at, length};
            at += length;
        }
    }
    return LITRYN_OK;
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
        litryn_deallocate(a, r->context, r->context_length, 1);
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

/* The search of r's list a search of these inputs resumes: the one of the same context. */
static const litryn_optimizer_resume *search_of(const litryn_optimizer_resume *r,
                                                const litryn_optimizer_resumption *x);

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
    TRY(litryn_vector_init(&x->spans, a, sizeof(litryn_paragraph_key_span),
                           _Alignof(litryn_paragraph_key_span)));
    TRY(litryn_vector_init(&x->marks, a, sizeof(litryn_optimizer_kept_mark),
                           _Alignof(litryn_optimizer_kept_mark)));
    TRY(litryn_vector_init(&x->groups, a, sizeof(kept_group), _Alignof(kept_group)));
    TRY(litryn_vector_init(&x->states, a, sizeof(kept_state), _Alignof(kept_state)));
    TRY(litryn_vector_init(&x->live, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->path, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->frontier, a, sizeof(kept_state), _Alignof(kept_state)));
    TRY(litryn_vector_init(&x->pieces, a, sizeof(litryn_typesetting_piece),
                           _Alignof(litryn_typesetting_piece)));
    TRY(litryn_vector_init(&x->edges, a, sizeof(litryn_optimizer_logged_edge),
                           _Alignof(litryn_optimizer_logged_edge)));
    TRY(litryn_vector_init(&x->overflows, a, sizeof(litryn_optimizer_logged_overflow),
                           _Alignof(litryn_optimizer_logged_overflow)));
    TRY(litryn_vector_init(&x->alias, a, sizeof(litryn_u32), _Alignof(litryn_u32)));
    TRY(litryn_vector_init(&x->slots, a, sizeof(slot_key), _Alignof(slot_key)));
    TRY(litryn_vector_init(&x->ahead, a, sizeof(litryn_optimizer_ahead),
                           _Alignof(litryn_optimizer_ahead)));
    litryn_vector *words[] = {&x->best, &x->where, &x->memo, &x->touched, &x->stack, &x->links};
    for (size_t i = 0; i < sizeof(words) / sizeof(*words); ++i)
    {
        TRY(litryn_vector_init(words[i], a, sizeof(litryn_u32), _Alignof(litryn_u32)));
    }
    TRY(litryn_vector_init(&x->nodes, a, sizeof(packed_node), _Alignof(packed_node)));
    TRY(litryn_vector_init(&x->chain, a, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&x->crossings, a, sizeof(size_t), _Alignof(size_t)));
    x->completion = SIZE_MAX;
    return litryn_vector_init(&x->runs, a, sizeof(kept_run), _Alignof(kept_run));
}

void litryn_optimizer_resumption_destroy(litryn_optimizer_resumption *x)
{
    litryn_optimizer_resume_let_go(x->kept);
    x->kept = NULL;
    litryn_vector *v[] = {&x->context, &x->spans,     &x->marks, &x->groups,   &x->states,
                          &x->live,    &x->pieces,    &x->runs,  &x->path,     &x->frontier,
                          &x->edges,   &x->overflows, &x->alias, &x->slots,    &x->ahead,
                          &x->best,    &x->where,     &x->memo,  &x->nodes,    &x->touched,
                          &x->stack,   &x->links,     &x->chain, &x->crossings};
    for (size_t i = 0; i < sizeof(v) / sizeof(*v); ++i)
    {
        litryn_vector_destroy(v[i]);
    }
}

static litryn_result number(litryn_vector *v, litryn_u64 n)
{
    return litryn_paragraph_key_number(v, SIZE_MAX, n);
}

/* What every edge of this search reads beside its paragraph's text: the paragraph's key before its
 * place and its inputs (the environment and the scoring), the search's own settings and measures,
 * then the resume key (the paragraph's fields, its items and styled ranges without places, which
 * `spans` receives, from the paragraph's start). None of it is a place in the story, so a
 * paragraph moved by an edit before it resumes as one edited in place. False: this search keeps
 * nothing and resumes nothing, as one that bars a hyphen from a column's end (across_barred),
 * which follows from where its lines stand. */
static litryn_result inputs(builder *b, size_t pi, const state *summary,
                            litryn_optimizer_bound kind, litryn_optimizer_resumption *x,
                            bool *eligible)
{
    *eligible = false;
    const unsigned char *key = NULL;
    size_t key_length = 0;
    if (!litryn_optimizer_reuse_context(b, &key, &key_length) || b->options.retirement_oracle ||
        b->options.complete_traversal || b->first_end != SIZE_MAX || b->cap_lines ||
        b->split_lanes || b->unbroken || b->across_count ||
        (pi < b->hyphens.paragraph_count &&
         b->hyphen_base != litryn_hyphenation_first_candidate(&b->hyphens, pi)))
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_request *q = b->request;
    litryn_vector *v = &x->context;
    /* In one build the text, composition defaults and protrusion tables stay
     * fixed across passes. Put their bytes first so the spans keep their
     * offsets when a pass or a restart changes the search settings. */
    if (x->input_paragraph != pi)
    {
        /* An inline object's box, maths' notation and face and a tab's stops are the resume key's
         * (litryn_paragraph_resume_key), what each of their runs holds following from them and the
         * fonts; a drop cap's lines are the exact search's. */
        const litryn_typesetting_paragraph p_shaped = litryn_typesetting_paragraph_at(&b->text, pi);
        const litryn_typesetting_paragraph *p = &p_shaped;
        for (size_t i = 0; i < p->run_count; ++i)
        {
            if (litryn_typesetting_run_at(&b->text, p->first_run + i).record->drop_cap)
            {
                return LITRYN_OK;
            }
        }
        litryn_vector_clear(v);
        litryn_vector_clear(&x->spans);
        TRY(litryn_paragraph_resume_key(v, &x->spans, q->linebreak, pi,
                                        q->reuse_composition_defaults, q->reuse_protrusion_tables));
        ++b->report.interactive.resume_inputs;
        b->report.interactive.resume_spans += x->spans.length;
        litryn_paragraph_key_span *spans = x->spans.data;
        for (size_t i = 0; i < x->spans.length; ++i)
        {
            spans[i].start -= p->logical_start;
            spans[i].end -= p->logical_start;
        }
        x->input_paragraph = pi;
        x->inputs_end = v->length;
    }
    v->length = x->inputs_end;
    TRY(number(v, key_length));
    TRY(litryn_vector_append(v, key, key_length));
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
        (litryn_u64)b->first_measure,
        (litryn_u64)b->body_measure,
        (litryn_u64)b->first_indent,
        (litryn_u64)b->paragraph_indent,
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
    for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i)
    {
        TRY(number(v, fields[i]));
    }
    *eligible = true;
    return LITRYN_OK;
}

/* ---- Where two texts differ: from their starts, and from their ends. ---- */

/* Whether two pieces hold the same records of a kind with the same numbers: then every record of
 * that kind both hold is equal and need not be compared. With `d`, the second's numbers are the
 * first's moved by it (scalars, graphemes, glyphs, clusters; runs, bytes, items). */
static bool same_piece(const litryn_typesetting_piece *a, const litryn_typesetting_piece *z,
                       unsigned kind, const size_t d[7])
{
    if (a->chunk != z->chunk || z->delta[kind] != a->delta[kind] + d[kind])
    {
        return false;
    }
    switch (kind)
    {
        case LITRYN_TYPESETTING_SCALARS:
            return z->logical == a->logical + d[5] && z->items == a->items + d[6] &&
                   z->delta[LITRYN_TYPESETTING_GRAPHEMES] ==
                       a->delta[LITRYN_TYPESETTING_GRAPHEMES] + d[LITRYN_TYPESETTING_GRAPHEMES];
        case LITRYN_TYPESETTING_GRAPHEMES:
            return z->logical == a->logical + d[5] &&
                   z->delta[LITRYN_TYPESETTING_SCALARS] ==
                       a->delta[LITRYN_TYPESETTING_SCALARS] + d[LITRYN_TYPESETTING_SCALARS];
        case LITRYN_TYPESETTING_GLYPHS:
            return z->delta[LITRYN_TYPESETTING_CLUSTERS] ==
                   a->delta[LITRYN_TYPESETTING_CLUSTERS] + d[LITRYN_TYPESETTING_CLUSTERS];
        default:
            return z->runs == a->runs + d[4] && z->logical == a->logical + d[5] &&
                   z->delta[LITRYN_TYPESETTING_GLYPHS] ==
                       a->delta[LITRYN_TYPESETTING_GLYPHS] + d[LITRYN_TYPESETTING_GLYPHS];
    }
}

/* The records of a kind both texts hold from record i (`was`'s, `now`'s at i + d[kind]) that two
 * pieces of one chunk hold alike: none, or how many may be passed. */
static size_t alike(const held_text *was, const held_text *now, unsigned kind, size_t i,
                    const size_t d[7])
{
    const size_t counts[LITRYN_TYPESETTING_KINDS] = {
        was->view.scalar_count, was->view.grapheme_count, was->view.glyph_count,
        was->view.cluster_count};
    if (!was->piece_count || !now->piece_count || i >= counts[kind])
    {
        return 0;
    }
    const litryn_typesetting_piece *a = litryn_typesetting_seek(&was->view, kind, i);
    const litryn_typesetting_piece *z = litryn_typesetting_seek(&now->view, kind, i + d[kind]);
    if (!same_piece(a, z, kind, d))
    {
        return 0;
    }
    const size_t a_end = litryn_typesetting_piece_end(&was->view, a, kind);
    const size_t z_end = litryn_typesetting_piece_end(&now->view, z, kind);
    return minimum(a_end - i, z_end - (i + d[kind]));
}

static bool same_run(const kept_run *x, const kept_run *y)
{
    return x->logical_start == y->logical_start && x->context_start == y->context_start &&
           x->first_glyph == y->first_glyph && x->first_cluster == y->first_cluster &&
           x->face.value == y->face.value && x->level == y->level && x->direction == y->direction &&
           !memcmp(x->script.tag, y->script.tag, 4) && x->units_per_em == y->units_per_em &&
           x->capabilities == y->capabilities && x->joins_next == y->joins_next;
}

static bool same_opportunity(litryn_linebreak_opportunity x, litryn_linebreak_opportunity y)
{
    return x.logical_boundary == y.logical_boundary && x.kind == y.kind && x.safety == y.safety &&
           x.visible_end == y.visible_end && x.hard_break == y.hard_break &&
           x.terminal == y.terminal && x.mandatory_through == y.mandatory_through &&
           x.separator_from == y.separator_from;
}

/* An opportunity as its admission reads it: the boundaries of the opportunities it names (its
 * forced separator's, SIZE_MAX none; one past the last mandatory one's, zero none), not their
 * numbers. */
static litryn_linebreak_opportunity opportunity(const held_text *h, size_t i)
{
    litryn_linebreak_opportunity o = litryn_linebreak_paragraph_opportunity(&h->breaks, i);
    o.separator_from =
        o.separator_from < h->breaks.opportunity_count
            ? litryn_linebreak_paragraph_opportunity(&h->breaks, o.separator_from).logical_boundary
            : SIZE_MAX;
    o.mandatory_through =
        o.mandatory_through && o.mandatory_through <= h->breaks.opportunity_count
            ? litryn_linebreak_paragraph_opportunity(&h->breaks, o.mandatory_through - 1)
                      .logical_boundary +
                  1
            : 0;
    return o;
}

static size_t hyphen_count(const held_text *h)
{
    return h->hyphens.chunk ? h->hyphens.candidate_count : 0;
}

/* A hyphenation point as its edges read it: where it breaks, not how far its word runs (an edge
 * reads its word's start only within its own line, litryn_optimizer_zone_barred, and a state's
 * line takes its word from this search's candidate). */
static litryn_hyphenation_candidate hyphen(const held_text *h, size_t i)
{
    litryn_hyphenation_candidate c = litryn_hyphenation_paragraph_candidate(&h->hyphens, i);
    c.word_start = c.word_length = 0;
    return c;
}

/* A shaping record of a kind as an edge reads it: its fields, `was`'s moved by `d` (scalars,
 * graphemes, glyphs, clusters; runs, bytes, items) where given, and in its own text's numbers the
 * bytes it covers and its run (SIZE_MAX for a kind in logical order). */
typedef struct record
{
    size_t start, end, run;
    litryn_u32 f[8];
} record;

static record record_at(const held_text *h, unsigned kind, size_t i, const size_t *d)
{
    static const size_t none[7] = {0};
    d = d ? d : none;
    const litryn_typesetting_view *v = &h->view;
    record r = {.run = SIZE_MAX};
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
                r.run = c.run;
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
            r.run = u.run;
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

static size_t kind_count(const held_text *h, unsigned kind)
{
    const size_t counts[LITRYN_TYPESETTING_KINDS] = {h->view.scalar_count, h->view.grapheme_count,
                                                     h->view.glyph_count, h->view.cluster_count};
    return counts[kind];
}

/* Scalars, graphemes and clusters are in logical order. Glyphs follow
 * visual order within each run. A reversed run can still move a bound
 * to either end of that run, never past it. */
static size_t limit_of(const held_text *text, unsigned kind, const record *r, bool end)
{
    if (kind == LITRYN_TYPESETTING_GLYPHS && r->run != SIZE_MAX)
    {
        const kept_run *run = &text->runs[r->run];
        if (run->direction == LITRYN_TYPESETTING_RTL)
        {
            return end ? run->end : run->logical_start;
        }
    }
    return end ? r->end : r->start;
}

/* Once both texts are past the earliest known difference, no record
 * further on can reduce the common prefix. */
static void head_difference(const held_text *was, const held_text *now, size_t *at,
                            litryn_paragraph_interactive_work *work)
{
    size_t *compared = &work->resume_compared;
    static const size_t none[7] = {0};
    for (unsigned kind = 0; kind < LITRYN_TYPESETTING_KINDS; ++kind)
    {
        const size_t na = kind_count(was, kind);
        const size_t nz = kind_count(now, kind);
        const size_t n = minimum(na, nz);
        size_t i = 0;
        while (i < n)
        {
            const size_t pass = alike(was, now, kind, i, none);
            if (pass)
            {
                i += pass;
                continue;
            }
            ++*compared;
            ++work->resume_shaping;
            const record u = record_at(was, kind, i, NULL);
            const record w = record_at(now, kind, i, NULL);
            if (!same_record(&u, &w))
            {
                *at = minimum(*at, minimum(u.start, w.start));
            }
            if (limit_of(was, kind, &u, false) >= *at && limit_of(now, kind, &w, false) >= *at)
            {
                break;
            }
            ++i;
        }
        if (i == n && na != nz)
        {
            const record e =
                na > nz ? record_at(was, kind, n, NULL) : record_at(now, kind, n, NULL);
            *at = minimum(*at, e.start);
        }
    }
    const size_t runs = minimum(was->run_count, now->run_count);
    size_t i = 0;
    for (; i < runs; ++i)
    {
        ++*compared;
        const kept_run *x = &was->runs[i];
        const kept_run *y = &now->runs[i];
        if (!same_run(x, y))
        {
            *at = minimum(*at, minimum(x->logical_start, y->logical_start));
            break;
        }
        if (x->end != y->end)
        {
            *at = minimum(*at, minimum(x->end, y->end));
            break;
        }
    }
    if (i == runs && was->run_count != now->run_count)
    {
        *at = minimum(*at, was->run_count > runs ? was->runs[runs].logical_start
                                                 : now->runs[runs].logical_start);
    }
    if (was->breaks.chunk != now->breaks.chunk)
    {
        const size_t na = was->breaks.opportunity_count;
        const size_t nz = now->breaks.opportunity_count;
        const size_t n = minimum(na, nz);
        size_t k = 0;
        for (; k < n; ++k)
        {
            ++*compared;
            const litryn_linebreak_opportunity x = opportunity(was, k);
            const litryn_linebreak_opportunity y = opportunity(now, k);
            if (!same_opportunity(x, y))
            {
                *at = minimum(*at, minimum(x.logical_boundary, y.logical_boundary));
                break;
            }
        }
        if (k == n && na != nz)
        {
            *at = minimum(*at,
                          (na > nz ? opportunity(was, n) : opportunity(now, n)).logical_boundary);
        }
    }
    if (was->hyphens.chunk != now->hyphens.chunk)
    {
        const size_t na = hyphen_count(was);
        const size_t nz = hyphen_count(now);
        const size_t n = minimum(na, nz);
        size_t k = 0;
        for (; k < n; ++k)
        {
            ++*compared;
            const litryn_hyphenation_candidate x = hyphen(was, k);
            const litryn_hyphenation_candidate y = hyphen(now, k);
            if (x.span != y.span || x.logical_boundary != y.logical_boundary)
            {
                *at = minimum(*at, minimum(x.logical_boundary, y.logical_boundary));
                break;
            }
        }
        if (k == n && na != nz)
        {
            *at = minimum(*at, (na > nz ? hyphen(was, n) : hyphen(now, n)).logical_boundary);
        }
    }
}

/* A span's bytes in its context, from the end of the span before it: any field written between
 * two spans is the later one's. */
/* Where kept span i starts, `below` of the spans before it with OWN_START. */
static size_t kept_start(const kept_text *t, size_t i, size_t below)
{
    if (t->spans[i].value & OWN_START)
    {
        return t->starts[below];
    }
    while (i && t->spans[i].value & SAME_START)
    {
        --i;
    }
    if (t->spans[i].value & OWN_START)
    {
        return t->starts[below - 1];
    }
    return i ? span_end(t, i - 1) : 0;
}

/* Whether kept span i holds the bytes of the search's span k. */
static bool same_span(const kept_text *t, size_t i, const litryn_optimizer_resumption *x, size_t k)
{
    const litryn_paragraph_key_span *now = x->spans.data;
    const kept_value v = t->values[t->spans[i].value & VALUE_BITS];
    const size_t from = span_from(now, k);
    return v.length == now[k].bytes_end - from &&
           !memcmp(t->pool + v.at, (const unsigned char *)x->context.data + from, v.length);
}

/* Items and styled ranges, with their bytes in the two contexts. */
static void spans_head(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x,
                       size_t *at)
{
    const kept_text *t = r->text;
    const kept_span *was = t->spans;
    const litryn_paragraph_key_span *now = x->spans.data;
    const size_t n = minimum(t->span_count, x->spans.length);
    for (size_t i = 0, below = 0; i < n; below += (was[i++].value & OWN_START) != 0)
    {
        const size_t start = kept_start(t, i, below);
        if (start != now[i].start || !same_span(t, i, x, i))
        {
            *at = minimum(*at, minimum(start, now[i].start));
            return;
        }
        if (span_end(t, i) != now[i].end)
        {
            *at = minimum(*at, minimum(span_end(t, i), now[i].end));
            return;
        }
    }
    if (t->span_count != x->spans.length)
    {
        *at = minimum(*at, n ? minimum(span_end(t, n - 1), now[n - 1].end) : 0);
    }
}

/* The differences of the two texts' counts and starts, each kind's from the end: scalars,
 * graphemes, glyphs, clusters; runs, bytes, items (the moves same_piece reads). */
typedef struct tail_moves
{
    size_t d[7];
    size_t opportunities, hyphens;
} tail_moves;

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
static void tail_difference(const held_text *was, const held_text *now, const tail_moves *m,
                            size_t *last, litryn_paragraph_interactive_work *work)
{
    size_t *compared = &work->resume_compared;
    const size_t *d = m->d;
    const size_t bytes = d[5];
    const size_t count = now->view.scalar_count;
    if (count <= RESUME_CONTEXT_SCALARS)
    {
        return;
    }
    const size_t final =
        litryn_typesetting_scalar_at(&now->view, count - RESUME_CONTEXT_SCALARS - 1).logical_start;
    for (unsigned kind = 0; kind < LITRYN_TYPESETTING_KINDS; ++kind)
    {
        const size_t na = kind_count(was, kind);
        const size_t nz = kind_count(now, kind);
        const size_t n = minimum(na, nz);
        size_t k = 1;
        while (k <= n)
        {
            const size_t i = na - k;
            const litryn_typesetting_piece *pa = litryn_typesetting_seek(&was->view, kind, i);
            const litryn_typesetting_piece *pz = litryn_typesetting_seek(&now->view, kind, nz - k);
            if (same_piece(pa, pz, kind, d))
            {
                k += minimum(i - pa->first[kind], nz - k - pz->first[kind]) + 1;
                continue;
            }
            ++*compared;
            ++work->resume_shaping;
            const record u = record_at(was, kind, i, d);
            const record w = record_at(now, kind, nz - k, NULL);
            if (!same_record(&u, &w))
            {
                later(last, w.end, u.end, bytes);
                if (*last > final)
                {
                    return;
                }
            }
            if (moved_byte(limit_of(was, kind, &u, true), bytes) <= *last &&
                limit_of(now, kind, &w, true) <= *last)
            {
                break;
            }
            ++k;
        }
        if (k > n && na != nz)
        {
            const record e = na > nz ? record_at(was, kind, na - n - 1, NULL)
                                     : record_at(now, kind, nz - n - 1, NULL);
            later(last, na > nz ? 0 : e.end, na > nz ? e.end : 0, bytes);
        }
    }
    const size_t runs = minimum(was->run_count, now->run_count);
    size_t k = 1;
    for (; k <= runs; ++k)
    {
        ++*compared;
        kept_run x = was->runs[was->run_count - k];
        const kept_run *y = &now->runs[now->run_count - k];
        if (y->end != x.end + bytes)
        {
            later(last, y->end, x.end, bytes);
            break;
        }
        const size_t start = x.logical_start;
        x.logical_start += bytes;
        x.context_start += bytes;
        x.first_glyph += d[LITRYN_TYPESETTING_GLYPHS];
        x.first_cluster += d[LITRYN_TYPESETTING_CLUSTERS];
        if (!same_run(&x, y))
        {
            later(last, y->logical_start, start, bytes);
            break;
        }
    }
    if (k > runs && was->run_count != now->run_count)
    {
        const bool longer = was->run_count > runs;
        const size_t end = longer ? was->runs[was->run_count - runs - 1].end
                                  : now->runs[now->run_count - runs - 1].end;
        later(last, longer ? 0 : end, longer ? end : 0, bytes);
    }
    if (was->breaks.chunk != now->breaks.chunk)
    {
        const size_t na = was->breaks.opportunity_count;
        const size_t nz = now->breaks.opportunity_count;
        const size_t n = minimum(na, nz);
        size_t j = 1;
        for (; j <= n; ++j)
        {
            ++*compared;
            litryn_linebreak_opportunity x = opportunity(was, na - j);
            const litryn_linebreak_opportunity y = opportunity(now, nz - j);
            const size_t end = x.logical_boundary;
            x.logical_boundary += bytes;
            x.visible_end += bytes;
            x.separator_from = x.separator_from == SIZE_MAX ? SIZE_MAX : x.separator_from + bytes;
            x.mandatory_through = x.mandatory_through ? x.mandatory_through + bytes : 0;
            if (!same_opportunity(x, y))
            {
                later(last, y.logical_boundary, end, bytes);
                break;
            }
        }
        if (j > n && na != nz)
        {
            const size_t end = na > nz ? opportunity(was, na - n - 1).logical_boundary
                                       : opportunity(now, nz - n - 1).logical_boundary;
            later(last, na > nz ? 0 : end, na > nz ? end : 0, bytes);
        }
    }
    if (was->hyphens.chunk != now->hyphens.chunk)
    {
        const size_t na = hyphen_count(was);
        const size_t nz = hyphen_count(now);
        const size_t n = minimum(na, nz);
        /* Spans after the edit are numbered on by the spans it added. */
        const size_t span = n ? hyphen(now, nz - 1).span - hyphen(was, na - 1).span : 0;
        size_t j = 1;
        for (; j <= n; ++j)
        {
            ++*compared;
            const litryn_hyphenation_candidate x = hyphen(was, na - j);
            const litryn_hyphenation_candidate y = hyphen(now, nz - j);
            if (y.span != x.span + span || y.logical_boundary != x.logical_boundary + bytes)
            {
                later(last, y.logical_boundary, x.logical_boundary, bytes);
                break;
            }
        }
        if (j > n && na != nz)
        {
            const size_t end = na > nz ? hyphen(was, na - n - 1).logical_boundary
                                       : hyphen(now, nz - n - 1).logical_boundary;
            later(last, na > nz ? 0 : end, na > nz ? end : 0, bytes);
        }
    }
}

static void spans_tail(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x,
                       size_t bytes, size_t *last)
{
    const kept_text *t = r->text;
    const kept_span *was = t->spans;
    const litryn_paragraph_key_span *now = x->spans.data;
    const size_t a = t->span_count;
    const size_t z = x->spans.length;
    const size_t n = minimum(a, z);
    size_t below = t->start_count; /* The spans with OWN_START before span a - i. */
    for (size_t i = 1; i <= n; ++i)
    {
        const kept_span *u = &was[a - i];
        const litryn_paragraph_key_span *w = &now[z - i];
        below -= (u->value & OWN_START) != 0;
        const size_t start = kept_start(t, a - i, below);
        const size_t end = span_end(t, a - i);
        if (w->end != end + bytes || !same_span(t, a - i, x, z - i))
        {
            later(last, w->end, end, bytes);
            return;
        }
        if (w->start != start + bytes)
        {
            later(last, w->start, start, bytes);
            return;
        }
    }
    if (a != z)
    {
        const size_t end = a < z ? now[z - n - 1].end : span_end(t, a - n - 1);
        later(last, a < z ? end : 0, a < z ? 0 : end, bytes);
    }
}

/* Whether a kept search was made with this search's context: its bytes before its first span and
 * after its last. */
static bool same_context(const litryn_optimizer_resume *r, const litryn_optimizer_resumption *x)
{
    if (!r || !r->text->span_count || !x->spans.length)
    {
        return false;
    }
    const litryn_paragraph_key_span *spans = x->spans.data;
    const size_t context = spans[0].bytes;
    const size_t end = spans[x->spans.length - 1].bytes_end;
    const unsigned char *bytes = x->context.data;
    /* An empty context is held as no bytes. */
    return r->split == context && r->context_length - r->split == x->context.length - end &&
           (!r->context_length ||
            (!memcmp(r->context, bytes, context) &&
             !memcmp(r->context + r->split, bytes + end, x->context.length - end)));
}

static const litryn_optimizer_resume *search_of(const litryn_optimizer_resume *r,
                                                const litryn_optimizer_resumption *x)
{
    while (r && !same_context(r, x))
    {
        r = r->next;
    }
    return r;
}

/* The byte `s` scalars on from the first one ending past `at` (backwards: back from it), or the
 * text's end. */
static size_t scalar_byte(const held_text *t, size_t at, bool backwards)
{
    const litryn_typesetting_view *v = &t->view;
    size_t lo = 0;
    size_t hi = v->scalar_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_typesetting_scalar c = litryn_typesetting_scalar_at(v, mid);
        if (backwards ? (size_t)c.logical_start + c.logical_length <= at
                      : (size_t)c.logical_start < at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (backwards)
    {
        const size_t s = lo > RESUME_CONTEXT_SCALARS ? lo - RESUME_CONTEXT_SCALARS : 0;
        return s < v->scalar_count ? minimum(at, litryn_typesetting_scalar_at(v, s).logical_start)
                                   : at;
    }
    const size_t s = lo + RESUME_CONTEXT_SCALARS;
    return s < v->scalar_count ? litryn_typesetting_scalar_at(v, s).logical_start : SIZE_MAX;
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
    const candidate *cs = b->candidates.data;
    const size_t pi = cs[0].line.paragraph;
    if (last + 1 != b->candidates.length || !litryn_optimizer_reuse_resuming(b))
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
    head = search_of(head, x);
    tail = search_of(tail, x);
    if (!head && !tail)
    {
        return LITRYN_OK;
    }
    held_text now;
    TRY(text_of(b, pi, &x->pieces, &x->runs, &now));
    /* The searches of one making share its text: compared once for this paragraph. */
    if (x->compared_paragraph != pi || x->compared_candidates != b->candidates.length)
    {
        x->compared_paragraph = pi;
        x->compared_candidates = b->candidates.length;
        x->head_text = x->tail_text = NULL;
    }
    if (head)
    {
        if (x->head_text != head->text)
        {
            x->head_text = head->text;
            x->head_differs = now.length;
            head_difference(&head->text->held, &now, &x->head_differs, &b->report.interactive);
        }
        size_t at = x->head_differs;
        spans_head(head, x, &at);
        /* Back from the first difference by the context a patch's shaping is given. */
        at = scalar_byte(&now, at, true);
        /* The last checkpoint every edge before which read only what is before `at`, whose
         * frontier's states take their prefixes again from edges composed alone. */
        x->change = at;
        x->head = head;
        x->head_plan = head_plan;
        x->head_entry = head->entry_count;
        litryn_optimizer_resume_back(x);
    }
    if (tail)
    {
        const held_text *was = &tail->text->held;
        tail_moves m = {.d = {now.view.scalar_count - was->view.scalar_count,
                              now.view.grapheme_count - was->view.grapheme_count,
                              now.view.glyph_count - was->view.glyph_count,
                              now.view.cluster_count - was->view.cluster_count,
                              now.run_count - was->run_count, now.length - was->length, 0}};
        /* Items: the last scalars' items differ by the items the edit added. */
        if (now.view.scalar_count && was->view.scalar_count)
        {
            m.d[6] = litryn_typesetting_scalar_at(&now.view, now.view.scalar_count - 1).item -
                     litryn_typesetting_scalar_at(&was->view, was->view.scalar_count - 1).item;
        }
        if (x->tail_text != tail->text)
        {
            x->tail_text = tail->text;
            x->tail_differs = 0;
            tail_difference(was, &now, &m, &x->tail_differs, &b->report.interactive);
        }
        size_t at = x->tail_differs;
        spans_tail(tail, x, m.d[5], &at);
        /* On from the last difference by the context a patch's shaping is given. */
        const size_t from = scalar_byte(&now, at, false);
        if (from != SIZE_MAX)
        {
            x->settled = from;
            x->tail_plan = tail_plan;
            x->tail = tail;
            x->shift = (shift){.bytes = m.d[5], .candidates = last + 1 - tail->candidates};
            /* The first checkpoint from which every edge reads only settled bytes. */
            x->next_tail = tail->entry_count;
            for (size_t i = tail->entry_count; i > 0; --i)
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

bool litryn_optimizer_resume_back(litryn_optimizer_resumption *x)
{
    const litryn_optimizer_resume *head = x->head;
    const size_t below = x->head_entry == SIZE_MAX ? 0 : x->head_entry;
    x->head_entry = SIZE_MAX;
    x->candidate = 0;
    /* The last checkpoint below `below` every edge before which read only what is before the
     * change, whose frontier's states take their prefixes again from edges composed alone. */
    size_t reach = 0;
    for (size_t i = 0; head && i < below; ++i)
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
    return x->head_entry != SIZE_MAX;
}

/* ---- Keeping a search as it runs. ---- */

void litryn_optimizer_resume_begin(litryn_optimizer_resumption *x)
{
    x->logging = x->keep && x->key_local;
    x->ahead_converged = false;
    x->completion = SIZE_MAX;
    litryn_vector_clear(&x->edges);
    litryn_vector_clear(&x->overflows);
    litryn_vector_clear(&x->alias);
    litryn_vector_clear(&x->ahead);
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

void litryn_optimizer_resume_first_mark(litryn_optimizer_resumption *x)
{
    litryn_optimizer_kept_mark *m = x->marks.data;
    const size_t n = x->marks.length;
    if (n > 1)
    {
        const litryn_optimizer_kept_mark last = m[n - 1];
        memmove(m + 1, m, (n - 1) * sizeof(*m));
        m[0] = last;
    }
}

bool litryn_optimizer_resume_due(litryn_optimizer_resumption *x, size_t ci, size_t reached,
                                 size_t *tail)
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
    if (t && x->settled != SIZE_MAX)
    {
        while (x->next_tail < t->entry_count && t->entries[x->next_tail].chunk->candidate +
                                                        t->entries[x->next_tail].shift.candidates +
                                                        x->shift.candidates <
                                                    ci)
        {
            ++x->next_tail;
        }
        if (x->next_tail < t->entry_count && t->entries[x->next_tail].chunk->candidate +
                                                     t->entries[x->next_tail].shift.candidates +
                                                     x->shift.candidates ==
                                                 ci)
        {
            *tail = x->next_tail++;
            return true;
        }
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
    return reached >= last->reached + maximum(KEPT_LINES, frontier / KEPT_LINE_BYTES);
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

typedef litryn_optimizer_ahead ahead;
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
    litryn_vector *v[] = {&x->edges, &x->overflows, &x->alias,   &x->slots, &x->ahead, &x->best,
                          &x->where, &x->memo,      &x->touched, &x->stack, &x->nodes, &x->links};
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
    return (ahead){.score = p.score,
                   .overflow = p.overflow,
                   .automatic = p.automatic,
                   .discretionaries = p.discretionaries,
                   .lines = p.lines,
                   .parts = p.parts,
                   .reaches = p.reaches != 0};
}

/* State i's cost to go, or that of the state whose future it shares. */
static ahead ahead_of(const litryn_optimizer_resumption *x, size_t i)
{
    const ahead *values = x->ahead.data;
    ahead a = values[i];
    const litryn_u32 to = i < x->alias.length ? ((const litryn_u32 *)x->alias.data)[i] : UINT32_MAX;
    if (to != UINT32_MAX && values[to].reaches && (!a.reaches || ahead_below(&values[to], &a)))
    {
        a = values[to];
    }
    return a;
}

/* Every state's cost to go, from the paragraph's end, or from the checkpoint where the search
 * converged, whose states' costs are the tail's there (a cost reads only the text past its state,
 * which is the tail's): back through the edges logged, each edge's after every edge from the state
 * it reached, which was admitted at a later candidate. With it each state's next state on its
 * least completion and whether another completes alike (`best`). False: none (the log stopped, the
 * search selected nothing, or the tail kept no cost to go there). */
static litryn_result ahead_find(builder *b, size_t last, litryn_optimizer_resumption *x,
                                bool *found)
{
    *found = false;
    const size_t n = b->states.length;
    if (!x->logging || !b->reverse.length || n >= BEST_BEFORE)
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
    litryn_vector_clear(&x->ahead);
    litryn_vector_clear(&x->best);
    TRY(litryn_vector_reserve(&x->ahead, n));
    TRY(litryn_vector_reserve(&x->best, n));
    const ahead none = {0};
    const litryn_u32 no_best = BEST_NONE;
    for (size_t i = 0; i < n; ++i)
    {
        (void)litryn_vector_append(&x->ahead, &none, 1);   /* Reserved. */
        (void)litryn_vector_append(&x->best, &no_best, 1); /* Reserved. */
    }
    ahead *values = x->ahead.data;
    litryn_u32 *best = x->best.data;
    if (tail)
    {
        const litryn_optimizer_kept_mark *m =
            &((const litryn_optimizer_kept_mark *)x->marks.data)[x->marks.length - 1];
        const size_t *live = (const size_t *)x->live.data + m->state_at;
        if (m->state_count != tail->chunk->state_count)
        {
            return LITRYN_OK;
        }
        for (size_t k = 0; k < m->state_count; ++k)
        {
            values[live[k]] = ahead_in(tail->chunk, k);
            /* Its completion the tail's: on past the checkpoint, or through an earlier state, to
             * be found among this search's edges from it, the ones the tail searched. */
            const litryn_u32 l = tail->chunk->links[k];
            best[live[k]] = l == LINK_NONE
                                ? BEST_BEFORE
                                : BEST_AFTER | (l != LINK_END && (l & LINK_TIED) ? BEST_TIED : 0);
        }
    }
    else
    {
        const candidate *c = &((const candidate *)b->candidates.data)[last];
        for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
        {
            values[i].reaches = true;
        }
    }
    const logged_edge *edges = x->edges.data;
    const logged_overflow *overflows = x->overflows.data;
    size_t o = x->overflows.length;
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
        if (l->to >= n || l->from >= n)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const ahead to = ahead_of(x, l->to);
        ahead via;
        if (!to.reaches)
        {
            continue;
        }
        if (!ahead_add(to, l->score, l->parts, overflow, l->automatic, l->discretionaries, l->lines,
                       &via))
        {
            return LITRYN_OK;
        }
        litryn_u32 *next = &best[l->from];
        if (!values[l->from].reaches || ahead_below(&via, &values[l->from]))
        {
            values[l->from] = via;
            *next = l->to;
        }
        else if (!ahead_below(&values[l->from], &via))
        {
            /* Alike: another completion, but for the tail's through an earlier state, which is
             * this one where no other is alike. */
            const litryn_u32 was = *next & ~BEST_TIED;
            *next = was == BEST_BEFORE ? l->to | (*next & BEST_TIED)
                    : was != l->to     ? *next | BEST_TIED
                                       : *next;
        }
    }
    /* A folded group's member goes on as the state its group expanded, but for the edge every
     * member has to the paragraph's end: where that state's cost is the member's, so is its next.
     */
    for (size_t i = 0; i < x->alias.length && i < n; ++i)
    {
        const litryn_u32 to = ((const litryn_u32 *)x->alias.data)[i];
        if (to == UINT32_MAX || !values[to].reaches)
        {
            continue;
        }
        const litryn_u32 own = best[i] & ~BEST_TIED;
        const litryn_u32 next = best[to] & ~BEST_TIED;
        if (!values[i].reaches || ahead_below(&values[to], &values[i]))
        {
            values[i] = values[to];
            best[i] = next < BEST_BEFORE ? best[to] : BEST_BEFORE;
        }
        else if (!ahead_below(&values[i], &values[to]) && own < BEST_BEFORE && next < BEST_BEFORE)
        {
            best[i] |= own != next ? BEST_TIED : best[to] & BEST_TIED; /* Alike. */
        }
    }
    *found = true;
    return LITRYN_OK;
}

/* ---- Convergence. ---- */

/* The state of a frontier, live totals `states`, strictly least of them by its total plus its
 * kept cost to go (`c`'s), every other state reaching no end or more, with the totals it ends with
 * (*end); SIZE_MAX where none is (a tie, *tied set, no state reaching, or a sum that would
 * overflow). */
static size_t ahead_least(const kept_state *states, const chunk *c, size_t count, ahead *end,
                          bool *tied_out)
{
    size_t least = SIZE_MAX;
    ahead best = {0};
    bool tied = false;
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
        if (least == SIZE_MAX || ahead_below(&total, &best))
        {
            least = i;
            best = total;
            tied = false;
        }
        else if (!ahead_below(&best, &total))
        {
            tied = true;
        }
    }
    *tied_out = tied && least != SIZE_MAX;
    *end = best;
    return tied ? SIZE_MAX : least;
}

/* The kept completion of state k of tail checkpoint `entry` (PARAGRAPH_OPTIMIZATION
 * "Least completions"), through the tail's later checkpoints to the paragraph's end: each candidate
 * on it, moved by `candidates`, appended to `chain`, and the state it crosses each checkpoint from
 * (k the first) to `crossings` (both may be NULL). *whole false where it is not whole: a link not
 * kept, a tie (*tied set), or a checkpoint without completions. */
static litryn_result completion_of(const litryn_optimizer_resume *t, size_t entry, size_t k,
                                   size_t candidates, litryn_vector *chain,
                                   litryn_vector *crossings, bool *whole, bool *tied)
{
    *whole = false;
    *tied = false;
    size_t at = 0; /* The last candidate, in the tail's numbers. */
    bool any = false;
    size_t e = entry;
    const chunk *first = e < t->entry_count ? t->entries[e].chunk : NULL;
    if (!first || !(t->entries[e].flags & ENTRY_AHEAD) || !first->links || k >= first->state_count)
    {
        return LITRYN_OK;
    }
    if (crossings)
    {
        TRY(litryn_vector_append(crossings, &k, 1));
    }
    litryn_u32 link = first->links[k];
    for (;;)
    {
        if (link == LINK_END)
        {
            *whole = any && at + 1 == t->candidates;
            return LITRYN_OK;
        }
        if (link == LINK_NONE || (link & LINK_TIED))
        {
            *tied = link != LINK_NONE;
            return LITRYN_OK;
        }
        if (link & LINK_NEXT)
        {
            const size_t place = link & LINK_INDEX;
            if (++e >= t->entry_count)
            {
                return LITRYN_OK;
            }
            const chunk *c = t->entries[e].chunk;
            if (!(t->entries[e].flags & ENTRY_AHEAD) || !c->links || place >= c->state_count)
            {
                return LITRYN_OK;
            }
            if (crossings)
            {
                TRY(litryn_vector_append(crossings, &place, 1));
            }
            link = c->links[place];
            continue;
        }
        const chunk *c = t->entries[e].chunk;
        if (link >= c->node_count)
        {
            return LITRYN_OK;
        }
        const packed_node node = c->nodes[link];
        const size_t to = wide(node.candidate) + t->entries[e].shift.candidates;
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
}

litryn_result litryn_optimizer_resume_completion(litryn_optimizer_resumption *x, bool *whole)
{
    litryn_vector_clear(&x->chain);
    litryn_vector_clear(&x->crossings);
    bool tied = false;
    return completion_of(x->tail, x->converged, x->completion, x->shift.candidates, &x->chain,
                         &x->crossings, whole, &tied);
}

/* Whether every byte that the edges starting or ending at a candidate read lies past the edit's
 * inputs (x->settled, counted from the paragraph's start). */
static bool settled(const builder *b, const litryn_optimizer_resumption *x, const candidate *c)
{
    return x->settled != SIZE_MAX && litryn_optimizer_fast_back(b, c) >= x->start + x->settled;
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
    const candidate *cs = b->candidates.data;
    x->tied = false;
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
            k.midpoint != g->midpoint || g->candidate == SIZE_MAX ||
            !settled(b, x, &cs[g->candidate]))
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
    shift d = {.bytes = db, .candidates = dc, .lines = m->reached - f.reached};
    bool one = true;
    bool apart = false; /* Line counts moved by more than one offset. */
    for (size_t i = 0; i < f.state_count; ++i)
    {
        const kept_state k = litryn_optimizer_kept_state_at(&f, i);
        const kept_state *s = &states[i];
        /* A state's line count is a total like its score, but for the measure of the line from
         * it, which is the first line's from count zero alone (litryn_optimizer_evaluate). */
        if (k.fitness != s->fitness || k.flags != s->flags || k.hyphens != s->hyphens ||
            k.prior != s->prior || moved(k.from, dc) != s->from ||
            (k.lines == 0) != (s->lines == 0) ||
            (s->from != SIZE_MAX && !settled(b, x, &cs[s->from])))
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
    one = one && !apart && !at->selection;
    /* Soundness, by cost to go (PARAGRAPH_OPTIMIZATION "Cost to go"): on a key-local route the
     * search past here explores, from every state, the paths the kept search explored, each
     * adding what it added there; so the best path through a state adds the state's kept cost to
     * go, and the search's best path is through the state least by its total plus that cost. Where
     * that is strictly the one the tail's selection crosses from, its selection from there is this
     * search's, moved by that state's offset. Line counts may move apart by state too: on this
     * route no line's width or cost reads its count but through the first line's measure, from
     * count zero (refused above), so a count is a total like a score. Unequal measures keep no
     * search (litryn_optimizer_fast_create); drop caps, cap lines, lanes and spanning measures
     * none (inputs); placement in a flow, with its widows, orphans and keeps, takes the exact
     * traversal (segment); the window of lines is not key-local. Where the least is another
     * state, the search's selection past here is that state's least completion, which the tail
     * kept where it is untied ("Least completions"). */
    bool tied = false;
    ahead end = {
        .score = t->end_score, .overflow = t->end_overflow + d.overflow, .parts = t->end_parts};
    add_score(&end.score, &end.parts, d.score, d.parts);
    const size_t least =
        one ? SIZE_MAX
        : x->key_local && t->selected && (at->flags & ENTRY_AHEAD) && at->chunk->ahead
            ? ahead_least(states, at->chunk, f.state_count, &end, &tied)
            : SIZE_MAX;
    bool whole = least == r;
    if (!one && least != SIZE_MAX && least != r &&
        completion_of(t, tail, least, 0, NULL, NULL, &whole, &tied) != LITRYN_OK)
    {
        return false; /* Not reached: it appends nothing. */
    }
    x->tied = tied;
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
    return true;
}

/* ---- Keeping a search. ---- */

static size_t align_up(size_t n)
{
    const size_t a =
        _Alignof(litryn_u64) > _Alignof(size_t) ? _Alignof(litryn_u64) : _Alignof(size_t);
    return (n + a - 1) / a * a;
}

/* A chunk of these counts; with `costs`, each state's cost to go and completion's link, and
 * `nodes` completion nodes. */
static litryn_result chunk_make(litryn_allocator a, size_t groups, size_t states, size_t steps,
                                bool costs, size_t nodes, chunk **out)
{
    const size_t at_groups = align_up(sizeof(chunk));
    if (groups > SIZE_MAX / 8 / sizeof(packed_group) ||
        states > SIZE_MAX / 8 / sizeof(packed_ahead) ||
        steps > SIZE_MAX / 8 / sizeof(packed_step) || nodes > SIZE_MAX / 8 / sizeof(packed_node))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t at_states = align_up(at_groups + groups * sizeof(packed_group));
    const size_t at_steps = align_up(at_states + states * sizeof(packed_state));
    const size_t at_ahead = align_up(at_steps + steps * sizeof(packed_step));
    const size_t at_links = align_up(at_ahead + (costs ? states * sizeof(packed_ahead) : 0));
    const size_t at_nodes = align_up(at_links + (costs ? states * sizeof(litryn_u32) : 0));
    const size_t size = at_nodes + (costs ? nodes * sizeof(packed_node) : 0);
    unsigned char *bytes = NULL;
    TRY(litryn_allocate(a, size, _Alignof(chunk), (void **)&bytes));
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
                 .nodes = costs ? (packed_node *)(void *)(bytes + at_nodes) : NULL,
                 .node_count = costs ? nodes : 0};
    *out = c;
    return LITRYN_OK;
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
        .record_count = (unsigned char)(s->record_count < 2 ? s->record_count : 2)};
    return s->hyphens <= UCHAR_MAX && s->candidate != SIZE_MAX &&
           narrow(s->candidate, &out->candidate) && narrow(s->automatic, &out->automatic) &&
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

/* The link from state v of a chunk for candidates [first, end) (PARAGRAPH_OPTIMIZATION
 * "Least completions"), its completion's states there made nodes (x->nodes, each state's in
 * x->memo, and listed in x->touched) as it is followed: to the next checkpoint's frontier
 * (x->where, the place of each of its states) where it crosses it, to the paragraph's end at
 * `last`, or none. *fits false where a node's place does not fit a link. */
static litryn_result link_of(const builder *b, litryn_optimizer_resumption *x, size_t first,
                             size_t end, size_t last, size_t v, litryn_u32 *out, bool *fits)
{
    const state *states = b->states.data;
    const litryn_u32 *best = x->best.data;
    const litryn_u32 *where = x->where.data;
    litryn_vector_clear(&x->stack);
    litryn_u32 link = LINK_NONE;
    for (;;)
    {
        const litryn_u32 next = best[v] & ~BEST_TIED;
        const bool state_next = next < BEST_BEFORE;
        if (where[v] != LINK_NONE && (next == BEST_NONE || next == BEST_AFTER ||
                                      (state_next && states[next].candidate >= end)))
        {
            /* Its tie, if any, is the next chunk's link's. */
            link = LINK_NEXT | where[v];
            break;
        }
        if (!state_next)
        {
            link = next == BEST_NONE && states[v].candidate == last ? LINK_END : LINK_NONE;
            break;
        }
        const size_t w = next;
        if (states[w].candidate < first || states[w].candidate >= end)
        {
            link = LINK_NONE;
            break;
        }
        const litryn_u32 known = ((const litryn_u32 *)x->memo.data)[w];
        if (known != LINK_NONE)
        {
            link = known | (best[v] & BEST_TIED ? LINK_TIED : 0);
            break;
        }
        const litryn_u32 from = (litryn_u32)v;
        TRY(litryn_vector_append(&x->stack, &from, 1));
        v = w;
    }
    /* Back along it: each state followed a node, linked from the one before it. */
    while (x->stack.length)
    {
        litryn_u32 *memo = x->memo.data;
        const size_t index = x->nodes.length;
        packed_node node = {.next = link};
        if (index >= LINK_INDEX || !narrow(states[v].candidate, &node.candidate))
        {
            *fits = false;
            return LITRYN_OK;
        }
        const litryn_u32 touched = (litryn_u32)v;
        TRY(litryn_vector_append(&x->nodes, &node, 1));
        TRY(litryn_vector_append(&x->touched, &touched, 1));
        memo[v] = (litryn_u32)index;
        v = ((const litryn_u32 *)x->stack.data)[--x->stack.length];
        link = (litryn_u32)index | (best[v] & BEST_TIED ? LINK_TIED : 0);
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
    const size_t *live = x->live.data;
    litryn_u32 *where = x->where.data;
    litryn_vector_clear(&x->nodes);
    litryn_vector_clear(&x->touched);
    litryn_vector_clear(&x->links);
    for (size_t k = 0; next && k < next->state_count; ++k)
    {
        where[live[next->state_at + k]] = (litryn_u32)k;
    }
    litryn_result status = litryn_vector_reserve(&x->links, m->state_count);
    for (size_t k = 0; status == LITRYN_OK && *fits && k < m->state_count; ++k)
    {
        litryn_u32 link = LINK_NONE;
        status = link_of(b, x, m->candidate, end, last, live[m->state_at + k], &link, fits);
        (void)litryn_vector_append(&x->links, &link, 1); /* Reserved. */
    }
    for (size_t k = 0; next && k < next->state_count; ++k)
    {
        where[live[next->state_at + k]] = LINK_NONE;
    }
    litryn_u32 *memo = x->memo.data;
    const litryn_u32 *touched = x->touched.data;
    for (size_t k = 0; k < x->touched.length; ++k)
    {
        memo[touched[k]] = LINK_NONE;
    }
    return status;
}

/* The chunk of the frontier kept at mark `m`, for candidates [m->candidate, end), with the
 * selection's states there, from the path's `*at` on; `next` and `last` as chunk_links reads
 * them. */
static litryn_result live_chunk(const builder *b, litryn_optimizer_resumption *x,
                                const litryn_optimizer_kept_mark *m,
                                const litryn_optimizer_kept_mark *next, size_t end, size_t last,
                                size_t *at, bool ahead_found, litryn_allocator a, chunk **out)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    const candidate *cs = b->candidates.data;
    /* The selection's states before the checkpoint are the earlier chunks'. */
    while (*at < b->reverse.length &&
           states[path[b->reverse.length - 1 - *at]].candidate < m->candidate)
    {
        ++*at;
    }
    const size_t steps = steps_below(b, *at, end);
    const size_t *live = (const size_t *)x->live.data + m->state_at;
    /* Each state's cost to go, where it fits and this search found it: not a state taken from
     * the head (its selection's before its checkpoint, or its frontier there), from which an edge
     * to another such state, made before the head's checkpoint, is not searched again (every other
     * state's paths reach only states this search made). */
    bool costs = ahead_found;
    for (size_t k = 0; costs && k < m->state_count; ++k)
    {
        const ahead v = ahead_of(x, live[k]);
        costs = (live[k] < x->loaded || live[k] >= x->loaded + x->loaded_count) &&
                (live[k] < 1 || live[k] >= 1 + x->prefix) &&
                (!v.reaches || (v.automatic <= UINT16_MAX && v.discretionaries <= UINT16_MAX &&
                                v.lines <= UINT16_MAX));
    }
    bool fits = true;
    if (costs)
    {
        TRY(chunk_links(b, x, m, next, end, last, &fits));
        costs = fits;
    }
    chunk *c = NULL;
    TRY(chunk_make(a, m->group_count, m->state_count, steps, costs, costs ? x->nodes.length : 0,
                   &c));
    if (costs && m->state_count)
    {
        memcpy(c->links, x->links.data, m->state_count * sizeof(litryn_u32));
        if (x->nodes.length)
        {
            memcpy(c->nodes, x->nodes.data, x->nodes.length * sizeof(packed_node));
        }
    }
    for (size_t k = 0; costs && k < m->state_count; ++k)
    {
        const ahead v = ahead_of(x, live[k]);
        c->ahead[k] = v.reaches ? (packed_ahead){.score = v.score,
                                                 .overflow = v.overflow,
                                                 .parts = v.parts,
                                                 .automatic = (litryn_u16)v.automatic,
                                                 .discretionaries = (litryn_u16)v.discretionaries,
                                                 .lines = (litryn_u16)v.lines,
                                                 .reaches = 1}
                                : (packed_ahead){0};
    }
    c->candidate = m->candidate;
    c->end = end;
    c->reached = m->reached;
    c->retired_start = m->retired_start;
    c->most_score = m->most_score;
    c->most_overflow = m->most_overflow;
    /* A frontier whose values do not fit keeps nothing (packed_state). */
    *out = NULL;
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
        if (litryn_optimizer_itself(states, live[k]) == crossing)
        {
            c->crossing = k;
            break;
        }
    }
    *at += steps;
    c->back = SIZE_MAX;
    c->reach = 0;
    for (size_t i = m->candidate; i < minimum(end, x->searched); ++i)
    {
        const size_t back = litryn_optimizer_fast_back(b, &cs[i]);
        const size_t reach = litryn_optimizer_fast_reach(b, &cs[i]);
        c->back = minimum(c->back, back < x->start ? 0 : back - x->start);
        c->reach = maximum(c->reach, reach < x->start ? 0 : reach - x->start);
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

/* Past a convergence by another state's completion, the selection of the tail's checkpoint
 * `entry` (PARAGRAPH_OPTIMIZATION "Least completions"): the path's states at its candidates, in
 * this search's numbers (`z` moves the tail's checkpoint to them), from the path's `*at` on; the
 * state the search crosses it from (`crossing` in its frontier) and that state's totals. */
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
    chunk *c = NULL;
    TRY(chunk_make(a, 0, 1, steps, false, 0, &c));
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
                          litryn_optimizer_resume *r, litryn_vector *entries, bool ahead_found,
                          bool *fits)
{
    /* The text this making of the paragraph read, which its other searches kept hold already. */
    const litryn_optimizer_resume *made = b->paragraph_resume;
    if (!x->spans.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_key_span *spans = x->spans.data;
    if (made && made->text && made->text->span_count == x->spans.length &&
        span_end(made->text, x->spans.length - 1) == spans[x->spans.length - 1].end)
    {
        r->text = made->text;
        ++r->text->references;
    }
    else
    {
        held_text now;
        TRY(text_of(
            b, b->candidates.length ? ((const candidate *)b->candidates.data)[0].line.paragraph : 0,
            &x->pieces, &x->runs, &now));
        TRY(litryn_allocate(r->allocator, sizeof(*r->text), _Alignof(kept_text),
                            (void **)&r->text));
        *r->text = (kept_text){.allocator = r->allocator, .references = 1};
        TRY(text_hold(r->allocator, &now, &r->text->held));
        TRY(keep_spans(r->text, x, fits));
        if (!*fits)
        {
            return LITRYN_OK;
        }
    }
    /* Its own context: the bytes before the first span and after the last. */
    const size_t split = spans[0].bytes;
    const size_t after = spans[x->spans.length - 1].bytes_end;
    const unsigned char *context = x->context.data;
    r->context_length = split + (x->context.length - after);
    if (r->context_length)
    {
        TRY(litryn_allocate(r->allocator, r->context_length, 1, (void **)&r->context));
        memcpy(r->context, context, split);
        memcpy(r->context + split, context + after, x->context.length - after);
    }
    r->split = split;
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
     * read the text the edit changed. */
    const litryn_optimizer_resume *head = x->head;
    for (size_t i = 0; x->head_entry != SIZE_MAX && i < x->head_entry; ++i)
    {
        const kept_entry *e = &head->entries[i];
        ++e->chunk->references;
        if (e->selection)
        {
            ++e->selection->references;
        }
        TRY(entry_append(entries, e->chunk, e->shift, e->flags & (unsigned char)~ENTRY_AHEAD,
                         e->selection, e->selection_shift));
    }
    const litryn_optimizer_kept_mark *marks = x->marks.data;
    /* The mark where it converged is the tail's checkpoint, which it shares. */
    const size_t live = x->converged != SIZE_MAX ? x->marks.length - 1 : x->marks.length;
    if (ahead_found)
    {
        /* Every state's place in the next frontier and node, none yet. */
        const litryn_u32 none = LINK_NONE;
        litryn_vector_clear(&x->where);
        litryn_vector_clear(&x->memo);
        TRY(litryn_vector_reserve(&x->where, b->states.length));
        TRY(litryn_vector_reserve(&x->memo, b->states.length));
        for (size_t i = 0; i < b->states.length; ++i)
        {
            (void)litryn_vector_append(&x->where, &none, 1); /* Reserved. */
            (void)litryn_vector_append(&x->memo, &none, 1);  /* Reserved. */
        }
    }
    size_t at = 0;
    for (size_t i = 0; i < live; ++i)
    {
        const bool next = i + 1 < x->marks.length;
        const size_t end = next ? marks[i + 1].candidate : last + 1;
        chunk *c = NULL;
        TRY(live_chunk(b, x, &marks[i], next ? &marks[i + 1] : NULL, end, last, &at, ahead_found,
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
     * by cost to go, only the selection's states are, the others' totals another search's; by
     * another state's completion, the selection is this search's own. */
    const litryn_optimizer_resume *tail = x->tail;
    const size_t *crossings = x->crossings.data;
    for (size_t i = x->converged; x->converged != SIZE_MAX && i < tail->entry_count; ++i)
    {
        const kept_entry *e = &tail->entries[i];
        const shift z = compose(e->shift, x->offset);
        chunk *selection = e->selection;
        shift selection_shift = compose(e->selection_shift, x->offset);
        if (x->completion != SIZE_MAX)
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
    bool ahead_found = false;
    if (status == LITRYN_OK)
    {
        status = ahead_find(b, last, x, &ahead_found);
    }
    if (status == LITRYN_OK)
    {
        status = keep(b, last, x, r, &entries, ahead_found, &fits);
    }
    /* What the log, costs and completions being found held. */
    const litryn_vector *held[] = {&x->edges,   &x->overflows, &x->alias, &x->ahead,
                                   &x->best,    &x->where,     &x->memo,  &x->nodes,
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

/* Whether state k's completion is alike in two entries' chunks as far as both hold it: the same
 * candidates, then the same end or the same place in the next frontier. Which member of a folded
 * group a search expands follows its totals ("Cost to go"), so one search may keep no completion
 * (LINK_NONE) or a tie through a member where another keeps the expanded state's: those agree as
 * far as they go. */
static bool same_completion(const kept_entry *a, const kept_entry *z, size_t k)
{
    litryn_u32 x = a->chunk->links[k];
    litryn_u32 y = z->chunk->links[k];
    for (size_t n = 0; n <= a->chunk->node_count; ++n)
    {
        if (x == LINK_NONE || y == LINK_NONE || (x != LINK_END && (x & LINK_TIED)) ||
            (y != LINK_END && (y & LINK_TIED)))
        {
            return true;
        }
        if (x == LINK_END || y == LINK_END || (x & LINK_NEXT) || (y & LINK_NEXT))
        {
            return x == y;
        }
        if (x >= a->chunk->node_count || y >= z->chunk->node_count)
        {
            return false;
        }
        const packed_node u = a->chunk->nodes[x];
        const packed_node v = z->chunk->nodes[y];
        if (wide(u.candidate) + a->shift.candidates != wide(v.candidate) + z->shift.candidates)
        {
            return false;
        }
        x = u.next;
        y = v.next;
    }
    return false;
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

/* The lines state n of the selection sets, its predecessor's `previous`: a taken state's all
 * those of the tail's selection it stands for. */
static size_t lines_set(const builder *b, size_t n, size_t previous)
{
    const state *states = b->states.data;
    const state *s = &states[n];
    return s->taken ? s->lines - states[previous].lines : minimum(s->record_count, 2);
}

/* Whether the run of `count` lines from the selection's line `line` of `lines`, whose last is set
 * as `now`, stands where plan line f.line on stood, moved by `by` bytes: the paragraph's first and
 * last lines exactly where the held ones are, at the same lines with per-line measures, and the
 * last's breaks the held one's. */
static bool stands(const builder *b, const litryn_optimizer_resumption *x, litryn_optimizer_found f,
                   size_t line, size_t lines, size_t count, size_t by,
                   const litryn_line_plan_line *now)
{
    const size_t plan_lines = f.line == SIZE_MAX ? 0 : litryn_optimizer_reuse_plan_lines(b, f.plan);
    litryn_paragraph_optimizer_line held;
    return f.line != SIZE_MAX && f.line < plan_lines && count <= plan_lines - f.line &&
           (line == 0) == (f.line == 0) &&
           (line + count == lines) == (f.line + count == plan_lines) &&
           (!b->request->line_measure_count || line == f.line) &&
           litryn_optimizer_reuse_plan_line(b, f.plan, f.line + count - 1, &held, NULL, NULL) &&
           held.selected.logical_start + by + x->start == now->logical_start &&
           held.selected.visible_end + by + x->start == now->visible_end &&
           held.selected.consumed_boundary + by + x->start == now->consumed_boundary &&
           held.selected.end == now->end && held.selected.source == now->source &&
           held.selected.continuation == now->continuation;
}

litryn_result litryn_optimizer_resume_found(builder *b, const litryn_optimizer_resumption *x)
{
    const size_t *path = b->reverse.data;
    const state *states = b->states.data;
    const candidate *cs = b->candidates.data;
    size_t lines = 0;
    for (size_t i = 0; i < b->reverse.length; ++i)
    {
        lines += lines_set(b, path[i], i + 1 < b->reverse.length ? path[i + 1] : 0);
    }
    const bool resumed = x && (x->head || x->tail);
    /* Live lines are the head's before the first candidate whose edges read the change, and the
     * tail's from the first whose edges read only settled bytes. */
    size_t head_end = 0;
    while (resumed && x->head && head_end < b->candidates.length &&
           litryn_optimizer_fast_reach(b, &cs[head_end]) <= x->start + x->change)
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
            litryn_optimizer_found f = {SIZE_MAX, SIZE_MAX, count};
            /* The line displacement can be negative, represented modulo SIZE_MAX + 1. */
            if (resumed && s->record_count && s->lines >= x->offset.lines + x->base + count)
            {
                f.plan = x->tail_plan;
                f.line = s->lines - x->offset.lines - x->base - count;
                if (!stands(b, x, f, line, lines, count, x->shift.bytes,
                            &s->records[minimum(s->record_count, 2) - 1].selected))
                {
                    f.plan = f.line = SIZE_MAX;
                }
            }
            TRY(litryn_vector_append(&b->found, &f, 1));
            line += count;
            continue;
        }
        const size_t count = minimum(s->record_count, 2);
        for (size_t k = 0; k < count; ++k, ++line)
        {
            litryn_optimizer_found f = {.plan = SIZE_MAX, .line = SIZE_MAX, .count = 1};
            size_t by = 0; /* The bytes its plan's lines move by. */
            const size_t from = p ? states[p].candidate : SIZE_MAX;
            if (!resumed)
            {
                /* Searched from the start and converging nowhere: no line is known kept. */
            }
            else if ((n >= x->prefix_at && n < x->prefix_at + x->prefix) ||
                     (n >= x->loaded && n < x->loaded + x->loaded_count))
            {
                /* A state the head's selection holds, with its lines. */
                f.plan = x->head_plan;
                f.line = s->lines - x->base - count + k;
            }
            else if (count == 1 && x->head && s->candidate < head_end &&
                     (from == SIZE_MAX || from < head_end))
            {
                f.plan = x->head_plan;
                f.line = line_between(x->head, from, s->candidate);
            }
            else if (count == 1 && x->tail && from != SIZE_MAX && settled(b, x, &cs[from]))
            {
                f.plan = x->tail_plan;
                f.line = line_between(x->tail, from - x->shift.candidates,
                                      s->candidate - x->shift.candidates);
                by = x->shift.bytes;
            }
            /* The same line, moved, in the same place among the first and last lines and the
             * measures. */
            if (!stands(b, x, f, line, lines, 1, by, &s->records[k].selected))
            {
                f = (litryn_optimizer_found){SIZE_MAX, SIZE_MAX, 1};
            }
            TRY(litryn_vector_append(&b->found, &f, 1));
        }
    }
    return LITRYN_OK;
}
