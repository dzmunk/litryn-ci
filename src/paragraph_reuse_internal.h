#ifndef LITRYN_PARAGRAPH_REUSE_INTERNAL_H
#define LITRYN_PARAGRAPH_REUSE_INTERNAL_H
#include "paragraph_optimizer_internal.h"

/* The plan store's own records, for the store (paragraph_reuse.c), the walk that takes a local
 * edit's generation from the last one (paragraph_walk.c) and that of its objects
 * (paragraph_objects_walk.c). */

/* What a paragraph's plans share wherever they stand: its key, its selected lines with positions
 * relative to the paragraph, and each line's place relative to the cursor it started from (its
 * region counted from the start's, and in that region, unless it is a note's, its block start
 * from the start's `used`). Made once, by the build that searched the paragraph, and immutable
 * from its generation's commit; every plan that restores it, at its own start or moved, holds it
 * rather than copying it. */
typedef struct reuse_body
{
    litryn_allocator allocator;
    size_t references;
    size_t length, line_count;
    litryn_u64 hash;
    litryn_u64 identity; /* See litryn_paragraph_optimizer_paragraph.identity. */
    litryn_paragraph_optimizer_paragraph paragraph;
    /* The key's first search_at bytes are all of it that a search for the paragraph's breaks reads
     * beside its measures but its inputs (litryn_paragraph_input_key), which are from keys +
     * input_at. */
    size_t search_at, input_at, input_length;
    litryn_paragraph_key_layout layout;
    /* How many hyphens its search barred (litryn_optimizer_builder.across_barred), its key naming
     * them where it is position-free: lines set so for where its paragraph stood. */
    size_t barred;
    bool ready;
    litryn_optimizer_plan_line *lines; /* line_count of them, once ready. */
    /* The search that selected its lines, kept for the next search of its paragraph
     * (PARAGRAPH_OPTIMIZATION "Resumed search"), one reference; NULL for none. */
    litryn_optimizer_resume *resume;
    unsigned char keys[]; /* The key's `length` bytes. */
} reuse_body;

/* A stretch of a plan's lines whose origins (litryn_line_origin) follow from its first line's: the
 * line `k` on is that line's index plus k in its making, and its kept index plus k where it has a
 * kept making. One run of a making's lines at most. */
typedef struct reuse_segment
{
    litryn_line_origin origin;
    size_t line, count; /* Its first line in the paragraph, and its line count. */
} reuse_segment;

/* A plan's line origins as segments in line order, immutable once made and held by reference by
 * every plan of the paragraph that keeps them, through its generations: restoring, replaying or
 * keeping a paragraph never copies them. A build holds each one for one paragraph at most, so
 * that no two of its lines have one origin. Only the claim changes while
 * staging a new generation. It ends with its paragraph or its build. */
typedef struct reuse_origins
{
    litryn_allocator allocator;
    size_t references;
    litryn_plan_claim claim;
    size_t count;
    reuse_segment segments[];
} reuse_origins;

/* One paragraph's stored plan in a generation: how it is set, wherever it stands. Where it starts
 * is its generation's (the cursor handed to its chunk), so a later generation holds the same plan
 * where the paragraph stood and where it moved alike. A generation holds one per paragraph (NULL
 * for none), a reference on each. */
typedef struct litryn_optimizer_plan
{
    litryn_allocator allocator;
    size_t references;
    reuse_body *body;
    /* Whether the generation holds the body's lines (within its bound, entry_cap). */
    bool ready;
    bool free;        /* Its key is position-free. */
    litryn_u32 reach; /* How many regions past its start one of its lines was tried in. */
    litryn_optimizer_cursor step; /* What it adds to the cursor it starts from. */
    size_t notes;                 /* The footnotes marked in its paragraph. */
    /* Its keep floor and its cut as it was placed, and whether it was kept with the next: a
     * placement restores only from equal ones, and the next paragraph may stand split for the last
     * one's sake alone. */
    size_t floor;
    litryn_optimizer_cut cut;
    bool next;
    /* What may bar a hyphen where its paragraph stands, which its placement read. */
    litryn_optimizer_across across;
    /* What it has as a table cell's in its row there, or NULL: a plan that has one is one
     * generation's paragraph's alone, and those that take it where they stand. */
    litryn_optimizer_row *row;
    /* What its paragraph's lines show under its body's lines (litryn_paragraph_optimizer_paragraph
     * .identity): its body's, or another where the digits of its numbers differ from those its
     * body was made with (a key holds a number's glyphs, not its digits). */
    litryn_u64 identity;
    /* Its lines' origins (NULL for none: every line without one), one reference. */
    reuse_origins *origins;
    /* What its placement reads that is its own (placing_inputs), then its numbers' digits. */
    size_t inputs_length, digits_length;
    unsigned char tail[];
} reuse_plan;

/* Whose a block of the flow is, as those of one region are ordered: first the ones given, then the
 * text's own objects' as written. */
typedef enum litryn_block_owner_kind
{
    LITRYN_BLOCK_GIVEN,
    LITRYN_BLOCK_EDGE, /* An object's at its column's top or foot. */
    LITRYN_BLOCK_LINE  /* One's placed by its line. */
} litryn_block_owner_kind;

typedef struct litryn_block_owner
{
    litryn_block_owner_kind kind;
    size_t paragraph, at; /* The object's name. */
} litryn_block_owner;

/* A region the flow gave a paragraph to start in at the least (litryn_paragraph_flow
 * .start_regions). */
typedef struct reuse_floor
{
    size_t paragraph, region;
} reuse_floor;

/* The plan's selected lines and their count: the body's. */
static inline size_t plan_lines(const reuse_plan *e)
{
    return e->body->line_count;
}

static inline const litryn_optimizer_plan_line *plan_line(const reuse_plan *e, size_t i)
{
    return &e->body->lines[i];
}

/* From where its paragraph starts to where the next one does. */
static inline const litryn_optimizer_cursor *plan_step(const reuse_plan *e)
{
    return e->row && e->row->closes ? &e->row->next : &e->step;
}

/* What a plan takes of its generation's key bound. */
static inline size_t plan_bytes(const reuse_plan *e)
{
    return e->body->length + e->inputs_length + e->digits_length;
}

/* What a build that succeeded leaves the next one of its text: one value, staged while the build
 * goes on and never changed once it has ended, held by reference by every store that has it. */
struct litryn_plan_generation
{
    litryn_allocator allocator;
    size_t references;
    /* While it is staged, empty after: fresh plans, each owning a reference, with the cursor each
     * starts from, and which paragraphs keep the last generation's plan where it is (ranges).
     * A build of note bodies alone starts after an unstaged prefix. */
    litryn_vector keys, entries, starts;
    litryn_plan_ranges ranges;
    size_t skipped;
    bool saturated; /* Its bounds hold no more. */
    /* Its paragraphs' plans, a chunk each (holding a reference; none for a paragraph without
     * one), and where each starts (paragraph_starts.h). NULL before a store's first build. A
     * local edit takes both from the last one but for what it changes (litryn_optimizer_walk).
     * With footnotes, its regions' areas too (note_areas.h). */
    litryn_driver_sequence *plans, *begins, *areas;
    /* Its runs of one span class, whose columns' balancing the plans know nothing of. */
    litryn_optimizer_bands *bands;
    /* Its bounds, and what its plans take of them: key bytes and selected lines. */
    size_t key_cap, entry_cap;
    size_t key_bytes, line_total;
    /* A bound of how many regions past the one it ends in a keep group's placement read. */
    size_t reads_on;
    /* Sealed: whether every paragraph has a ready plan with a key and inputs, and no line a
     * measure of its own (line_measures), which no generation holds. */
    bool complete;
    /* Whether its paragraphs were searched with the index (litryn_optimizer_fast_create): without
     * it none has a position-free key. */
    bool indexed;
    /* The composition of this generation's search, held by reference, whose paragraphs are the
     * plans sequence's (their identities and first lines' origins are the plans'). Read through
     * its arrays only, after its render (litryn_line_compose_reuse). */
    litryn_line_compose_result *composition;
    /* Immutable results held beside their inputs. Only the segment records are read
     * across renders. The expansion uses the justification's paragraph order. */
    litryn_justification_result *spacing;
    litryn_font_expansion_result *expansion;
    /* The shaping this generation's line breaks followed (litryn_typesetting_generation) and its
     * paragraph count, when known (`shaped`), of which `kept` were of the last generation's
     * shaping. A later search whose shaping was patched from it
     * (litryn_typesetting_report) takes the plans of the paragraphs that patch kept by place,
     * without keying them again: the shaping signed and compared them, and its signature holds
     * every plan input but the composition defaults (held below) and the automatic candidates,
     * which the caller compares (litryn_hyphenation_report.changes). */
    litryn_u64 generation;
    size_t paragraphs, kept;
    bool shaped;
    litryn_optimizer_region_store regions;
    /* The regions the flow gave paragraphs to start in, ascending (reuse_floor). */
    litryn_vector floors;
    /* With the flow's own objects: each where it stands, as written (litryn_paragraph_object), and
     * their blocks alone, ascending by region, beside whose each is (litryn_block_owner). */
    litryn_vector objects, blocks, owners;
    litryn_note_measurements *notes;
    /* The composition defaults its keys read for paragraphs without their own, if given. */
    litryn_composition_spec defaults;
    bool had_defaults;
};

/* What a store and every one branched from it number together (litryn_paragraph_reuse_branch):
 * the last identity given to a paragraph's plan or a composition, and the last generation given to
 * a shaping. A number is given once, whether its build succeeds or not. */
typedef struct reuse_numbers
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 identities, generations;
} reuse_numbers;

/* What a layout left: its generation, and the records it keeps beside it, none for NULL. */
typedef struct reuse_state
{
    litryn_plan_generation *plans;
    litryn_paragraph_reuse_record *shaping, *lines;
} reuse_state;

struct litryn_paragraph_reuse
{
    litryn_allocator allocator;
    size_t references;
    size_t key_cap, entry_cap; /* The bounds of the generations its builds make. */
    reuse_numbers *numbers;
    reuse_state last; /* Its generation is never NULL: one without paragraphs at first. */
    /* Consulted on a miss: see litryn_paragraph_reuse_partner. NULL for none. */
    litryn_plan_generation *partner;
};

/* The generation the request's store holds; NULL without a store. */
static inline const litryn_plan_generation *
last_generation(const litryn_paragraph_optimizer_request *q)
{
    return q->reuse ? q->reuse->last.plans : NULL;
}

/* The same of a request that has a store, as every one does whose paragraphs are held. */
static inline const litryn_plan_generation *
store_generation(const litryn_paragraph_optimizer_request *q)
{
    return q->reuse->last.plans;
}

/* The number of paragraphs in the generation. */
static inline size_t last_count(const litryn_plan_generation *r)
{
    return litryn_driver_sequence_count(r->plans);
}

/* What the generation's bound leaves for the keys being made. */
static inline size_t key_room(const litryn_plan_generation *r)
{
    return r->key_cap - r->key_bytes;
}

static inline size_t staged_count(const litryn_plan_generation *r)
{
    return r->skipped + r->entries.length + r->ranges.held;
}

/* The plan staged for paragraph i, where it is fresh (NULL for one held, for one unstaged and for
 * one without). */
static inline reuse_plan *fresh_plan(const litryn_plan_generation *r, size_t i,
                                     litryn_optimizer_cursor *start)
{
    size_t slot;
    if (i < r->skipped || i >= staged_count(r) || litryn_plan_ranges_held(&r->ranges, i, &slot))
    {
        return NULL;
    }
    if (start)
    {
        *start = ((const litryn_optimizer_cursor *)r->starts.data)[slot - r->skipped];
    }
    return ((reuse_plan *const *)r->entries.data)[slot - r->skipped];
}

/* Where the paragraph after plan e's starts (at its own start without one). */
static inline litryn_optimizer_cursor plan_end(const reuse_plan *e,
                                               const litryn_optimizer_cursor *start)
{
    return e ? litryn_optimizer_cursor_after(start, plan_step(e)) : *start;
}

/* The last generation's paragraph that paragraph pi of a local edit's build stands for, SIZE_MAX
 * for none: an edited run's first paragraphs stand for its first ones. */
static inline size_t walk_was(const litryn_optimizer_builder *b, size_t pi)
{
    size_t edit = 0;
    const size_t was = litryn_edit_index_last(&b->edits, pi, &edit);
    if (was != SIZE_MAX)
    {
        return was;
    }
    const litryn_edit_range *run = &b->edits.range[edit];
    const size_t k = pi - (run->start + b->edits.moved[edit]); /* Modular: exact. */
    return k < run->end - run->start ? run->start + k : SIZE_MAX;
}

/* Drops everything staged, and what it takes of the bounds. */
void litryn_optimizer_reuse_clear(litryn_optimizer_builder *);
/* A paragraph's chunk, holding plan e (none without). */
litryn_result litryn_optimizer_plan_chunk(litryn_driver_build *, const reuse_plan *e);
/* Whether two plans set the same lines from the same key and numbers, and take the same room. */
bool litryn_optimizer_plans_equal(const litryn_optimizer_builder *, const reuse_plan *,
                                  const reuse_plan *);
#endif
