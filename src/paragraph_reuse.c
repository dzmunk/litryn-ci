#include "chunk_driver.h"
#include "hash_slot.h"
#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"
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

typedef struct reuse_line
{
    litryn_paragraph_optimizer_line value;
    litryn_paragraph_expansion_line expansion;
    litryn_paragraph_tracking_line tracking;
} reuse_line;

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
    /* The paragraph's inputs in the key (litryn_paragraph_input_key), from keys + input_at. */
    size_t input_at, input_length;
    bool ready;
    reuse_line *lines; /* line_count of them, once ready. */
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
 * that no two of its lines have one origin: `held` is the last build of its store
 * (litryn_paragraph_reuse.builds) that gave it to one. */
typedef struct reuse_origins
{
    litryn_allocator allocator;
    size_t references;
    litryn_u64 held;
    size_t count;
    reuse_segment segments[];
} reuse_origins;

/* One paragraph's stored plan in a generation: its body and where it was placed. A generation
 * holds one per paragraph (NULL for none) with a reference on each, which a later generation
 * that keeps the paragraph where it stood holds too. */
typedef struct reuse_plan
{
    litryn_allocator allocator;
    size_t references;
    reuse_body *body;
    /* Whether the generation holds the body's lines (within its bound, entry_cap). */
    bool ready;
    /* A position-free plan: its placement's inputs (start cursor, then the regions from there
     * on), exactly. Only equal ones restore the placement; otherwise the breaks replay through
     * the exact placement. */
    size_t placement_length;
    litryn_optimizer_cursor start, cursor; /* Before and after the paragraph. */
    /* Its keep floor and widow cut as it was placed: a placement restores only from equal ones. */
    size_t floor;
    litryn_optimizer_cut cut;
    /* What its paragraph's lines show under its body's lines (litryn_paragraph_optimizer_paragraph
     * .identity): its body's, or another where the digits of its numbers differ from those its
     * body was made with (a key holds a number's glyphs, not its digits). */
    litryn_u64 identity;
    /* Its lines' origins (NULL for none: every line without one), one reference. */
    reuse_origins *origins;
    size_t digits_length;
    /* The placement's `placement_length` bytes, then its numbers' `digits_length` digits. */
    unsigned char placement[];
} reuse_plan;

/* Its numbers' digits, in order (litryn_paragraph_numbers). */
static const unsigned char *plan_digits(const reuse_plan *e)
{
    return e->placement + e->placement_length;
}

/* The plan's key bytes, its selected lines and their count: the body's. */
static const unsigned char *plan_key(const reuse_plan *e)
{
    return e->body->keys;
}

static size_t plan_lines(const reuse_plan *e)
{
    return e->body->line_count;
}

static const reuse_line *plan_line(const reuse_plan *e, size_t i)
{
    return &e->body->lines[i];
}

/* The origin of the plan's line i (zero for none). */
static litryn_line_origin plan_origin(const reuse_plan *e, size_t i)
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

struct litryn_paragraph_reuse
{
    litryn_allocator allocator;
    /* entries: each paragraph's plan (reuse_plan *, NULL for none), holding a reference; keys: the
     * key a build is making for one paragraph, copied into its plan when made. */
    litryn_vector keys, entries;
    /* The generation as the driver's sequence: one chunk per paragraph, its record the paragraph's
     * plan (holding a reference), handing on the cursor the next paragraph is placed from
     * (walk_cursor); NULL before the first generation. A local edit walks it
     * (litryn_optimizer_walk). Its chunks are named by `names`, which only grows through every
     * generation of the store. */
    litryn_driver_sequence *plans;
    litryn_u64 names;
    /* The bounds per generation, and what its plans take of them: key bytes and selected lines. */
    size_t key_cap, entry_cap;
    size_t key_bytes, line_total;
    /* Sealed: whether every paragraph has a ready plan with a key and inputs. */
    bool complete;
    litryn_paragraph_reuse_splice last_splice; /* See litryn_paragraph_reuse_last_splice. */
    /* The last identity given out, below identity_end. It only grows, through every generation of
     * this store. */
    litryn_u64 identities, identity_end;
    /* Consulted on a miss, never written: see litryn_paragraph_reuse_partner. */
    litryn_paragraph_reuse *partner;
    /* The composition of this generation's search, held by reference, whose paragraphs are the
     * plans sequence's (their identities and first lines' origins are the plans'); one per story:
     * the partner's is released when this one is set. Read through its arrays only, after its
     * render (litryn_line_compose_reuse). */
    litryn_line_compose_result *composition;
    /* That search's justification by paragraph (litryn_justification_segment, one reference on
     * each chunk), and per input paragraph its segment (SIZE_MAX none) and request flags
     * (litryn_justification_flags): a later justification keeps the segments of the paragraphs
     * whose composition it copies. */
    litryn_vector spacing_segments, spacing_of, spacing_flags;
    /* That search's font expansion by paragraph (litryn_font_expansion_segment, one reference on
     * each chunk) and per input paragraph its segment (SIZE_MAX none), held only beside its
     * justification: a later expansion keeps the segments of the paragraphs whose justification
     * segment it keeps. */
    litryn_vector expansion_segments, expansion_of;
    litryn_paragraph_reuse_shaping shaping;  /* See litryn_paragraph_reuse_take_shaping. */
    litryn_paragraph_reuse_lines lines_kept; /* See litryn_paragraph_reuse_take_lines. */
    /* The shaping this generation's line breaks followed (litryn_typesetting_generation) and its
     * paragraph count, when known (`shaped`). A later search whose shaping was patched from it
     * (litryn_typesetting_report) takes the plans of the paragraphs that patch kept by place,
     * without keying them again: the shaping signed and compared them, and its signature holds
     * every plan input but the composition defaults (held below) and the automatic candidates,
     * which the caller compares (litryn_hyphenation_report.changes). */
    litryn_u64 generation;
    size_t paragraphs;
    bool shaped;
    litryn_vector regions;
    /* With footnotes, their bodies' lines as the generation set them (litryn_optimizer_builder's
     * note_heights, note_first and note_joins), with the gap and measure: a later paragraph's
     * placement read them, and a splice takes it only where they are the same. */
    litryn_vector note_heights, note_first, note_joins;
    litryn_layout_unit note_gap, note_measure;
    /* The composition defaults its keys read for paragraphs without their own, if given. */
    litryn_composition_spec defaults;
    bool had_defaults;
    bool saturated;
    /* Raised each time its or its partner's shaping or kept lines are taken or kept, and when it
     * gains or loses its partner. */
    litryn_u64 stamp;
    /* Its builds, counted (reuse_origins.held). */
    litryn_u64 builds;
    /* In a transaction (litryn_paragraph_reuse_begin): the generation before its first build,
     * and whether the partner's composition is to be released when it settles. */
    bool open, partner_pending;
    litryn_paragraph_reuse *undo;
    litryn_paragraph_reuse_watch *watch; /* See litryn_paragraph_reuse_watch_start. */
};

/* The number of paragraphs in the store's generation. */
static size_t last_count(const litryn_paragraph_reuse *r)
{
    return litryn_driver_sequence_count(r->plans);
}

/* The generation's plan of paragraph i, if it has one. */
static reuse_plan *last_at(const litryn_paragraph_reuse *r, size_t i)
{
    litryn_driver_chunk chunk;
    if (i >= last_count(r) || litryn_driver_sequence_chunk(r->plans, i, &chunk) != LITRYN_OK)
    {
        return NULL;
    }
    return (reuse_plan *)(void *)chunk.record;
}

/* The generation's plan of paragraph i read for build b, which steps on from where it read r's
 * generation last when i is at or a few past it (reads in paragraph order), else seeks. */
static reuse_plan *read_plan(litryn_optimizer_builder *b, const litryn_paragraph_reuse *r, size_t i)
{
    if (!r || i >= last_count(r))
    {
        return NULL;
    }
    const size_t w = b->reuse_read[0] == r->plans ? 0 : 1;
    litryn_driver_cursor *c = &b->reuse_reader[w];
    if (b->reuse_read[w] != r->plans || i < c->index || i - c->index > 8)
    {
        if (litryn_driver_cursor_begin(r->plans, i, c) != LITRYN_OK)
        {
            b->reuse_read[w] = NULL;
            return NULL;
        }
        b->reuse_read[w] = r->plans;
    }
    while (c->index < i)
    {
        litryn_driver_cursor_next(c);
    }
    return (reuse_plan *)(void *)litryn_driver_cursor_record(c);
}

typedef struct reuse_region
{
    litryn_layout_unit measure, extent;
    litryn_u64 start;
    /* Its first line's baseline (litryn_paragraph_flow.first_kinds): the kind and the length. */
    litryn_u64 first;
    litryn_layout_unit first_length;
    /* The end of the run of regions equal to this one from it (regions_from). */
    size_t run_end;
} reuse_region;

litryn_result litryn_paragraph_reuse_create(litryn_allocator a, litryn_paragraph_reuse **out)
{
    return litryn_paragraph_reuse_create_bounded(a, KEY_CAP, ENTRY_CAP, out);
}

/* What the store or its partner holds has changed. */
static void touch(litryn_paragraph_reuse *r)
{
    ++r->stamp;
    if (r->partner)
    {
        ++r->partner->stamp;
    }
}

void litryn_paragraph_reuse_partner(litryn_paragraph_reuse *x, litryn_paragraph_reuse *y)
{
    if (x && y && x != y && !x->partner && !y->partner)
    {
        x->partner = y;
        y->partner = x;
        touch(x);
    }
}

litryn_u64 litryn_paragraph_reuse_first_generation(const litryn_paragraph_reuse *r)
{
    litryn_u64 most = 0;
    const litryn_paragraph_reuse *both[2] = {r, r ? r->partner : NULL};
    for (size_t i = 0; i < 2; ++i)
    {
        if (!both[i])
        {
            continue;
        }
        const litryn_u64 seen[2] = {both[i]->generation,
                                    litryn_typesetting_generation(both[i]->shaping.shaping)};
        for (size_t k = 0; k < 2; ++k)
        {
            most = seen[k] > most ? seen[k] : most;
        }
    }
    return most == UINT64_MAX ? most : most + 1;
}

litryn_u64 litryn_paragraph_reuse_generation(const litryn_paragraph_reuse *r)
{
    return r && last_count(r) && r->generation != UINT64_MAX ? r->generation + 1 : 0;
}

litryn_paragraph_reuse_splice litryn_paragraph_reuse_last_splice(const litryn_paragraph_reuse *r)
{
    return r ? r->last_splice : (litryn_paragraph_reuse_splice){0};
}

bool litryn_paragraph_reuse_holds(const litryn_paragraph_reuse *r)
{
    return r && (last_count(r) || (r->partner && last_count(r->partner)));
}

litryn_u64 litryn_paragraph_reuse_stamp(const litryn_paragraph_reuse *r)
{
    return r ? r->stamp : 0;
}

void litryn_paragraph_reuse_watch_end(litryn_paragraph_reuse_watch *w)
{
    if (w && w->store)
    {
        w->store->watch = NULL;
        w->store = NULL;
    }
}

void litryn_paragraph_reuse_watch_start(litryn_paragraph_reuse *r, litryn_paragraph_reuse_watch *w)
{
    if (!r || !w)
    {
        return;
    }
    litryn_paragraph_reuse_watch_end(w);
    if (r->watch)
    {
        r->watch->store = NULL;
    }
    r->watch = w;
    w->store = r;
}

litryn_allocator litryn_paragraph_reuse_allocator(const litryn_paragraph_reuse *r)
{
    return r->allocator;
}

litryn_paragraph_reuse_shaping litryn_paragraph_reuse_take_shaping(litryn_paragraph_reuse *r)
{
    const litryn_paragraph_reuse_shaping none = {0};
    litryn_paragraph_reuse *holder = r;
    if (holder && !holder->shaping.shaping && !holder->shaping.breaks && !holder->shaping.hyphens)
    {
        holder = holder->partner;
    }
    if (!holder)
    {
        return none;
    }
    const litryn_paragraph_reuse_shaping x = holder->shaping;
    holder->shaping = none;
    touch(holder);
    return x;
}

litryn_paragraph_reuse_lines litryn_paragraph_reuse_take_lines(litryn_paragraph_reuse *r)
{
    const litryn_paragraph_reuse_lines none = {0};
    if (!r)
    {
        return none;
    }
    const litryn_paragraph_reuse_lines x = r->lines_kept;
    r->lines_kept = none;
    touch(r);
    return x;
}

void litryn_paragraph_reuse_keep_lines(litryn_paragraph_reuse *r, litryn_paragraph_reuse_lines x)
{
    if (!r)
    {
        if (x.destroy)
        {
            x.destroy(x.state);
        }
        return;
    }
    if (r->lines_kept.destroy)
    {
        r->lines_kept.destroy(r->lines_kept.state);
    }
    r->lines_kept = x;
    touch(r);
}

static void litryn_paragraph_reuse_shaping_destroy(litryn_paragraph_reuse_shaping x)
{
    if (x.drop_setup)
    {
        x.drop_setup(x.setup);
    }
    litryn_hyphenation_destroy(x.hyphens);
    litryn_linebreak_destroy(x.breaks);
    litryn_typesetting_destroy(x.shaping);
}

void litryn_paragraph_reuse_keep_shaping(litryn_paragraph_reuse *r,
                                         litryn_paragraph_reuse_shaping x)
{
    litryn_paragraph_reuse_shaping_destroy(litryn_paragraph_reuse_take_shaping(r));
    litryn_paragraph_reuse_shaping_destroy(litryn_paragraph_reuse_take_shaping(r));
    if (r)
    {
        r->shaping = x;
        touch(r);
    }
    else
    {
        litryn_paragraph_reuse_shaping_destroy(x);
    }
}

void litryn_paragraph_reuse_identities(litryn_paragraph_reuse *r, litryn_u64 base, litryn_u64 end)
{
    if (r && base <= end)
    {
        r->identities = base;
        r->identity_end = end;
    }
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
        .allocator = a, .key_cap = key_bytes, .entry_cap = entries, .identity_end = UINT64_MAX};
    litryn_result s = litryn_vector_init(&r->keys, a, 1, 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->entries, a, sizeof(reuse_plan *), _Alignof(reuse_plan *));
    }
    if (s == LITRYN_OK)
    {
        s = LITRYN_OK;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->regions, a, sizeof(reuse_region), _Alignof(reuse_region));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->note_heights, a, sizeof(litryn_layout_unit),
                               _Alignof(litryn_layout_unit));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->note_first, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->note_joins, a, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->spacing_segments, a, sizeof(litryn_justification_segment),
                               _Alignof(litryn_justification_segment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->spacing_of, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->spacing_flags, a, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->expansion_segments, a, sizeof(litryn_font_expansion_segment),
                               _Alignof(litryn_font_expansion_segment));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->expansion_of, a, sizeof(size_t), _Alignof(size_t));
    }
    if (s != LITRYN_OK)
    {
        litryn_paragraph_reuse_destroy(r);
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
            litryn_deallocate(x->allocator, x->lines, x->line_count * sizeof(reuse_line),
                              _Alignof(reuse_line));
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
        origins_release(e->origins);
        body_release(e->body);
        litryn_deallocate(e->allocator, e, sizeof(*e) + e->placement_length + e->digits_length,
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

static const litryn_driver_records plan_records = {.hold = plan_hold, .drop = plan_drop};

/* Releases the generation's plans from paragraph `from` on, and what they took of its bounds. */
static void plans_release(litryn_paragraph_reuse *r, size_t from)
{
    reuse_plan **es = r->entries.data;
    for (size_t i = from; i < r->entries.length; ++i)
    {
        if (es[i])
        {
            r->key_bytes -= es[i]->body->length + es[i]->placement_length + es[i]->digits_length;
            r->line_total -= es[i]->ready ? plan_lines(es[i]) : 0;
            plan_release(es[i]);
        }
    }
    r->entries.length = from < r->entries.length ? from : r->entries.length;
}

/* A sealed staging's plans, which its sequence holds: its bounds stay those of its plans. */
static void entries_release(litryn_paragraph_reuse *r)
{
    reuse_plan **es = r->entries.data;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        plan_release(es[i]);
    }
    r->entries.length = 0;
}

/* This build's staged plan of paragraph i, if it has one. */
static reuse_plan *plan_at(const litryn_paragraph_reuse *r, size_t i)
{
    return i < r->entries.length ? ((reuse_plan *const *)r->entries.data)[i] : NULL;
}

const void *litryn_paragraph_reuse_plan(const litryn_paragraph_reuse *r, size_t i,
                                        size_t *references)
{
    const reuse_plan *e = r ? last_at(r, i) : NULL;
    *references = e ? e->references : 0;
    return e;
}

const void *litryn_paragraph_reuse_body(const litryn_paragraph_reuse *r, size_t i,
                                        size_t *references)
{
    const reuse_plan *e = r ? last_at(r, i) : NULL;
    *references = e ? e->body->references : 0;
    return e ? e->body : NULL;
}

/* Drops the justification and expansion segments a store holds. */
static void spacing_release(litryn_paragraph_reuse *r)
{
    const litryn_justification_segment *g = r->spacing_segments.data;
    for (size_t i = 0; i < r->spacing_segments.length; ++i)
    {
        litryn_justification_chunk_release(g[i].chunk);
    }
    r->spacing_segments.length = 0;
    r->spacing_of.length = 0;
    r->spacing_flags.length = 0;
    const litryn_font_expansion_segment *e = r->expansion_segments.data;
    for (size_t i = 0; i < r->expansion_segments.length; ++i)
    {
        litryn_font_expansion_chunk_release(e[i].chunk);
    }
    r->expansion_segments.length = 0;
    r->expansion_of.length = 0;
}

void litryn_paragraph_reuse_destroy(litryn_paragraph_reuse *r)
{
    if (!r)
    {
        return;
    }
    if (r->watch)
    {
        r->watch->store = NULL;
    }
    spacing_release(r);
    litryn_vector_destroy(&r->spacing_segments);
    litryn_vector_destroy(&r->spacing_of);
    litryn_vector_destroy(&r->spacing_flags);
    litryn_vector_destroy(&r->expansion_segments);
    litryn_vector_destroy(&r->expansion_of);
    if (r->partner)
    {
        ++r->partner->stamp;
        r->partner->partner = NULL;
    }
    if (r->lines_kept.destroy)
    {
        r->lines_kept.destroy(r->lines_kept.state);
    }
    litryn_line_compose_destroy(r->composition);
    litryn_vector_destroy(&r->regions);
    litryn_vector_destroy(&r->note_heights);
    litryn_vector_destroy(&r->note_first);
    litryn_vector_destroy(&r->note_joins);
    litryn_paragraph_reuse_shaping_destroy(r->shaping);
    plans_release(r, 0);
    litryn_vector_destroy(&r->keys);
    litryn_vector_destroy(&r->entries);
    litryn_driver_sequence_drop(r->plans);
    litryn_paragraph_reuse_destroy(r->undo);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_paragraph_reuse));
}

bool litryn_optimizer_reuse_resuming(const litryn_optimizer_builder *b)
{
    return b->reuse_staging && !b->reuse_staging->saturated;
}

bool litryn_optimizer_reuse_context(const litryn_optimizer_builder *b, const unsigned char **bytes,
                                    size_t *length)
{
    const litryn_paragraph_reuse *r = b->reuse_staging;
    const reuse_plan *e =
        r && !r->saturated && r->entries.length ? plan_at(r, r->entries.length - 1) : NULL;
    if (!e || !e->body->length)
    {
        return false;
    }
    *bytes = plan_key(e);
    *length = e->body->input_at;
    return true;
}

/* What the generation's bound leaves for the key being made. */
static size_t key_room(const litryn_paragraph_reuse *r)
{
    return r->key_cap - r->key_bytes;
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

/* Region i of the flow as a plan reads it (reuse_region). */
static reuse_region flow_region(const litryn_paragraph_flow *f, size_t i)
{
    return (reuse_region){.measure = f->regions[i].measure,
                          .extent = f->regions[i].extent,
                          .start = f->region_starts ? f->region_starts[i] : 0,
                          .first = f->first_kinds ? f->first_kinds[i] : 0,
                          .first_length = f->first_kinds ? f->first_lengths[i] : 0};
}

static bool same_region(const reuse_region *x, const reuse_region *y)
{
    return x->measure == y->measure && x->extent == y->extent && x->start == y->start &&
           x->first == y->first && x->first_length == y->first_length;
}

/* The flow's regions [first, region_count) as a plan reads them: each run of equal regions its
 * length and one region's numbers, so a flow of equal pages is one run however many it has. The
 * runs end where the regions do, so the numbers name the regions exactly. The runs are the
 * staged generation's (reuse_region.run_end), else found here. */
static litryn_result regions_from(litryn_optimizer_builder *b, litryn_vector *v, size_t first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t count = f->region_count;
    const reuse_region *rs =
        b->reuse_staging->regions.length == count ? b->reuse_staging->regions.data : NULL;
    for (size_t i = first; i < count;)
    {
        const reuse_region at = rs ? rs[i] : flow_region(f, i);
        size_t end = i + 1;
        if (rs)
        {
            end = rs[i].run_end;
        }
        else
        {
            while (end < count)
            {
                const reuse_region next = flow_region(f, end);
                if (!same_region(&at, &next))
                {
                    break;
                }
                ++end;
            }
        }
        N(end - i);
        N(at.measure);
        N(at.extent);
        N(at.start);
        if (f->first_kinds)
        {
            N(at.first); /* Its first line's baseline. */
            N(at.first_length);
        }
        i = end;
    }
    return LITRYN_OK;
}

/* Paragraph pi's widow cut (litryn_optimizer_cut), none without keeps. */
static litryn_optimizer_cut reuse_cut(const litryn_optimizer_builder *b, size_t pi)
{
    return pi < b->cuts.length ? ((const litryn_optimizer_cut *)b->cuts.data)[pi]
                               : (litryn_optimizer_cut){.line = SIZE_MAX};
}

/* Under uniform flow the paragraph's breaks do not depend on its cursor (see uniform_flow). */
static bool litryn_optimizer_position_free(const litryn_optimizer_builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const bool line_oriented =
        f ? litryn_paragraph_flow_line_oriented(f, pi, b->request->line_oriented)
          : b->request->line_oriented;
    /* A drop cap's lines have their own measures (litryn_paragraph_flow.cap_lines), as a
     * quarter-turned cell's have its (cell_measures); a first line's break is forced
     * (first_line_ends): each is searched exactly, placed as it goes. A split paragraph's lines
     * are measured in its lanes, one measure wherever it stands (split_measures, in its identity),
     * and placed in them afresh (litryn_optimizer_place_lanes). */
    /* With footnotes the breaks are still the measure's; where the lines and their notes go is
     * the placement's (note_placement), which a plan placed elsewhere applies afresh. Under span
     * bands a band closes at the notes placed in its columns, which the cursor does not hold. A
     * hyphen kept from a column's end (scoring.across) depends on where its lines fall. */
    return f && b->uniform_flow && b->fast && !line_oriented && !(f->note_count && b->band_flow) &&
           !b->request->scoring.across && !litryn_paragraph_flow_cap_at(f, pi).lines &&
           !litryn_paragraph_flow_cell_measure(f, pi) && !(litryn_paragraph_flow_span(f, pi) > 1) &&
           litryn_paragraph_flow_first_line_end(f, pi) == SIZE_MAX;
}

/* Whether paragraph `p`'s lines in the plan made are as many and as high as the last generation's,
 * and position-free. */
static bool plan_lines_held(const litryn_paragraph_reuse *was, const litryn_paragraph_reuse *made,
                            size_t p)
{
    const reuse_plan *x = last_at(was, p);
    const reuse_plan *y = plan_at(made, p);
    /* Only a position-free plan keys its placement apart. */
    if (!x || !y || !x->ready || !y->ready || !x->placement_length || !y->placement_length ||
        plan_lines(x) != plan_lines(y))
    {
        return false;
    }
    for (size_t i = 0; i < plan_lines(x); ++i)
    {
        const litryn_paragraph_flow_line *m = &plan_line(x, i)->value.flow;
        const litryn_paragraph_flow_line *n = &plan_line(y, i)->value.flow;
        if (m->above != n->above || m->below != n->below || m->ascent != n->ascent ||
            m->lane != n->lane)
        {
            return false;
        }
    }
    return true;
}

bool litryn_optimizer_lines_held(const litryn_optimizer_builder *b)
{
    const litryn_paragraph_reuse *was = b->request->reuse;
    const litryn_paragraph_reuse *made = b->reuse_staging;
    const size_t *held = b->request->hold_paragraphs;
    const size_t count = b->request->hold_count;
    const size_t now = b->breaks.paragraph_count;
    if (!was || !made || !held || !count || !b->reuse_keep || b->reuse_was != now ||
        last_count(was) != now || made->entries.length != now || !b->uniform_flow ||
        b->request->flow->regions[0].measure != b->request->hold_measure)
    {
        return false;
    }
    /* Every paragraph but these kept its signature: each run changed is in place and holds only
     * paragraphs held (a held one may have kept its signature too, its bytes changed and its plan
     * inputs not). */
    size_t h = 0;
    for (size_t r = 0; r < b->reuse_change_count; ++r)
    {
        const litryn_edit_range *run = &b->reuse_changes[r];
        if (run->end < run->start || run->end - run->start != run->length)
        {
            return false;
        }
        for (size_t p = run->start; p < run->end; ++p)
        {
            while (h < count && held[h] < p)
            {
                ++h;
            }
            if (h == count || held[h] != p)
            {
                return false;
            }
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (held[i] >= now || !plan_lines_held(was, made, held[i]))
        {
            return false;
        }
    }
    return true;
}

static litryn_result key_candidates(litryn_optimizer_builder *b, size_t start);

/* Footnotes: the area and carry a paragraph starts with, the heights of the carried lines, and
 * its own notes' marks (from its start) and heights, or that it is a body. */
static litryn_result note_placement(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const litryn_paragraph_flow *f = b->request->flow;
    N(b->cursor.area);
    N(b->cursor.pending);
    N(b->cursor.due);
    for (size_t line = b->cursor.pending; line < b->cursor.due; ++line)
    {
        N(((const litryn_layout_unit *)b->note_heights.data)[line]);
        N(((const unsigned char *)b->note_joins.data)[line]);
    }
    const litryn_linebreak_paragraph *lp = &b->breaks.paragraphs[pi];
    N(f->note_bodies[pi] != 0); /* A body, not which: notes before it may come and go. */
    /* Only the marks in this paragraph enter its key. The difference is safe
     * from the lower bound onward, including for an empty paragraph. */
    for (size_t k = litryn_optimizer_note_lower_bound(f, lp->logical_start);
         k < f->note_count && f->note_marks[k] - lp->logical_start < lp->logical_length; ++k)
    {
        const size_t *firsts = b->note_first.data;
        if (b->note_first.length <= k + 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Marks are the text's. */
        }
        N(f->note_marks[k] - lp->logical_start);
        N(firsts[k + 1] - firsts[k]);
        for (size_t line = firsts[k]; line < firsts[k + 1]; ++line)
        {
            N(((const litryn_layout_unit *)b->note_heights.data)[line]);
            N(((const unsigned char *)b->note_joins.data)[line]);
        }
    }
    N(f->note_gap);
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
    TRY(litryn_paragraph_numbers(b->request->linebreak, pi, &b->reuse_numbers));
    litryn_text_itemization_view items;
    TRY(litryn_text_itemization_get(b->text.itemization, &items));
    const litryn_paragraph_number *ns = b->reuse_numbers.data;
    for (size_t i = 0; i < b->reuse_numbers.length; ++i)
    {
        TRY(litryn_vector_append(&b->reuse_digits, items.utf8 + ns[i].logical_start,
                                 ns[i].logical_length));
    }
    return LITRYN_OK;
}

/* A number's cluster as the fitting policy reads a line's edge cluster, its advance `natural`, on
 * the affinity's side of its place. */
static litryn_tracking_intrinsic_cluster number_edge(const litryn_optimizer_builder *b,
                                                     const unsigned char *utf8,
                                                     const litryn_typesetting_run *r, size_t c,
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
        .display_utf8 = utf8 + k.logical_start,
        .display_length = k.logical_length,
        .logical_start = k.logical_start,
        .logical_length = k.logical_length,
        .affinity = affinity,
        .origin_mask = LITRYN_FONT_EXPANSION_ORIGINAL,
        .key = r->key,
        .face = r->face,
        .script = r->script,
        .shaping_direction = r->direction,
        .final_direction = r->direction,
        .final_level = r->level,
        .units_per_em = r->units_per_em,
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
        const litryn_typesetting_run *r = &b->text.runs[ns[i].run];
        const litryn_fitting_intrinsic_request q = {
            .paragraph = pi,
            .linebreak = b->request->linebreak,
            .left = number_edge(b, items.utf8, r, r->first_cluster, natural,
                                LITRYN_LINE_COMPOSE_BEFORE),
            .right = number_edge(b, items.utf8, r, r->first_cluster + r->cluster_count - 1, natural,
                                 LITRYN_LINE_COMPOSE_AFTER)};
        litryn_fitting_intrinsic_certificate cert = {0};
        TRY(b->options.fitting_intrinsic(b->options.fitting_intrinsic_user, &q, &cert));
        N(cert.certified);
        N(cert.allowance.left);
        N(cert.allowance.right);
    }
    return LITRYN_OK;
}

/* The paragraph's search settings: the build's, or its own where the request gives them by
 * paragraph (settings_count), which the build makes its request while it searches it. */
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
    N(q->scoring.across);
    return LITRYN_OK;
}

/* What every paragraph's key reads of the build's request, its first bytes: the identity, the
 * measures' presence, and the settings when they are the build's. */
static litryn_result key_request(litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    N(q->reuse_identity_length);
    TRY(bytes(v, key_room(b->reuse_staging), q->reuse_identity, q->reuse_identity_length));
    N(q->max_inline_advance);
    N(q->line_measure_count != 0);
    N(q->flow != NULL);
    N(q->settings_count != 0);
    return q->settings_count ? LITRYN_OK : key_settings(b, v);
}

/* Then whether the paragraph's breaks are position-free, and for one that is, what its key reads
 * of the flow wherever the paragraph stands: one measure everywhere (the breaks depend on it,
 * never on the cursor or the regions' heights, which the exact placement applies afresh). */
static litryn_result key_free_request(litryn_optimizer_builder *b, litryn_vector *v)
{
    const litryn_paragraph_flow *f = b->request->flow;
    N(true);
    N(f->region_count ? f->regions[0].measure : 0); /* A position-free flow has one. */
    N(f->note_count ? f->note_measure : 0);
    N(f->opens_page);
    N(f->identity_words);
    return LITRYN_OK;
}

/* Made once a build (litryn_optimizer_reuse_begin): the request part of every key
 * (b->reuse_request), and after it what a position-free key reads of the flow, when there is
 * one. */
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
    TRY(key_request(b, v));
    b->reuse_request_common = v->length;
    return b->request->flow ? key_free_request(b, v) : LITRYN_OK;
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

/* A position-free paragraph's own part of its key, after the head (key_head): what of the flow
 * is its own. */
static litryn_result key_free_paragraph(litryn_optimizer_builder *b, size_t pi, litryn_vector *v)
{
    const litryn_paragraph_flow *f = b->request->flow;
    TRY(b->request->settings_count ? key_settings(b, v) : LITRYN_OK);
    TRY(key_measures(b, v));
    N(f->note_count && f->note_bodies[pi] != 0); /* A body is set at the notes' measure. */
    N(litryn_paragraph_flow_break(f, pi));
    N(litryn_paragraph_flow_spacing(f, pi).before);
    N(litryn_paragraph_flow_spacing(f, pi).after);
    N(litryn_paragraph_flow_kept_before(f, pi));
    for (size_t i = 0; i < f->identity_words; ++i)
    {
        N(litryn_paragraph_flow_identity(f, pi)[i]);
    }
    N(litryn_paragraph_flow_line_oriented(f, pi, b->request->line_oriented));
    return LITRYN_OK;
}

/* The paragraph's key, into the store's `keys` (empty when called): e takes where its inputs are.
 * Its head is the build's (key_head), then its own part, then its inputs. */
static litryn_result key(litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                         reuse_body *e)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const size_t start = b->text.paragraphs[pi].logical_start;
    const litryn_paragraph_optimizer_request *q = b->request;
    const unsigned char *head = b->reuse_request.data;
    const bool free = litryn_optimizer_position_free(b, pi);
    if (free)
    {
        TRY(bytes(v, key_room(b->reuse_staging), head, b->reuse_request.length));
        TRY(key_free_paragraph(b, pi, v));
    }
    else
    {
        TRY(bytes(v, key_room(b->reuse_staging), head, b->reuse_request_common));
        N(false);
        TRY(q->settings_count ? key_settings(b, v) : LITRYN_OK);
        TRY(key_measures(b, v));
        N(q->flow ? litryn_paragraph_flow_line_oriented(q->flow, pi, q->line_oriented)
                  : q->line_oriented);
    }
    if (q->flow && !free)
    {
        const litryn_paragraph_flow *f = q->flow;
        N(f->region_count);
        N(b->cursor.region);
        N(b->cursor.used);
        /* The last region remains the virtual overset width. Earlier consumed
         * regions cannot affect this paragraph once the exact cursor matches. */
        const size_t first = b->cursor.region < f->region_count ? b->cursor.region
                             : f->region_count                  ? f->region_count - 1
                                                                : 0;
        TRY(regions_from(b, v, first));
        for (size_t k = 0; f->first_kinds && k < 3; ++k)
        {
            N(litryn_paragraph_flow_first_metric(f, pi, k + 1));
        }
        if (f->floor_count)
        {
            N(litryn_paragraph_flow_first_floor(f, pi)); /* Its first floor. */
        }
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
        if (f->note_count)
        {
            TRY(note_placement(b, pi));
            N(f->note_measure);
        }
        N(litryn_paragraph_flow_break(f, pi));
        N(litryn_paragraph_flow_start_region(f, pi));
        {
            /* Its widow cut: where its lines stand, and beside a wrap, their breaks. */
            const litryn_optimizer_cut cut = reuse_cut(b, pi);
            N(cut.line);
            N(cut.line == SIZE_MAX ? 0 : cut.region);
        }
        N(litryn_paragraph_flow_spacing(f, pi).before);
        N(litryn_paragraph_flow_spacing(f, pi).after);
        N(litryn_paragraph_flow_kept_before(f, pi));
        N(f->opens_page);
        N(f->identity_words);
        for (size_t i = 0; i < f->identity_words; ++i)
        {
            N(litryn_paragraph_flow_identity(f, pi)[i]);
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
        if (q->reuse_verify)
        {
            /* Keyed afresh past the end, compared, then dropped. */
            const size_t at = v->length;
            TRY(litryn_paragraph_input_key(v, key_room(b->reuse_staging), q->linebreak, pi,
                                           q->reuse_composition_defaults,
                                           q->reuse_protrusion_tables, &b->reuse_numbers));
            TRY(number_edges(b, pi));
            TRY(key_candidates(b, start));
            const unsigned char *d = v->data;
            const bool equal = v->length - at == k->length - k->input_at &&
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
                                   &b->reuse_numbers));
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

/* What the stored placement of a position-free plan depends on. */
static litryn_result placement(litryn_optimizer_builder *b, size_t pi)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A position-free plan is in a flow. */
    }
    N(b->cursor.region);
    N(b->cursor.used);
    N(f->region_count);
    TRY(regions_from(b, v, b->cursor.region < f->region_count ? b->cursor.region : 0));
    for (size_t k = 0; f->first_kinds && k < 3; ++k)
    {
        N(litryn_paragraph_flow_first_metric(f, pi, k + 1));
    }
    if (f->floor_count)
    {
        N(litryn_paragraph_flow_first_floor(f, pi)); /* Its first floor. */
    }
    /* Its keep floor and widow cut: where a broken keep moved it, or its lines. */
    N(litryn_paragraph_flow_start_region(f, pi));
    const litryn_optimizer_cut cut = reuse_cut(b, pi);
    N(cut.line);
    N(cut.line == SIZE_MAX ? 0 : cut.region);
    return f->note_count ? note_placement(b, pi) : LITRYN_OK;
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
    if (b->breaks.paragraph_count > b->request->reuse->entry_cap)
    {
        return LITRYN_OK;
    }
    TRY(litryn_paragraph_reuse_create_bounded(b->request->reuse->allocator,
                                              b->request->reuse->key_cap,
                                              b->request->reuse->entry_cap, &b->reuse_staging));
    ++b->request->reuse->builds;
    b->reuse_staging->identities = b->request->reuse->identities;
    b->reuse_staging->names = b->request->reuse->names;
    b->reuse_staging->identity_end = b->request->reuse->identity_end;
    const litryn_paragraph_reuse *was = b->request->reuse;
    /* The shaping this generation follows; the paragraphs its patch kept from the shaping the
     * last generation followed are paragraphs with the same plan inputs, whose entries stand at
     * their places in it. */
    litryn_paragraph_reuse *staging = b->reuse_staging;
    const size_t now = b->breaks.paragraph_count;
    staging->generation = litryn_typesetting_generation(b->breaks.typesetting);
    staging->paragraphs = now;
    staging->shaped = b->breaks.typesetting != NULL;
    const litryn_typesetting_report *shaped = b->request->shaped;
    /* A key reads the defaults for a paragraph without composition of its own, which the shaping
     * does not sign: a kept paragraph keeps its inputs only under the same defaults. */
    const litryn_composition_spec none = {0};
    const litryn_composition_spec *defaults = b->request->reuse_composition_defaults;
    staging->defaults = defaults ? *defaults : none;
    staging->had_defaults = defaults != NULL;
    b->reuse_keep = staging->shaped && was->shaped && !was->saturated && shaped &&
                    shaped->result == b->breaks.typesetting && shaped->work.kept_paragraphs &&
                    shaped->previous_generation == was->generation &&
                    shaped->was == was->paragraphs && last_count(was) == was->paragraphs &&
                    was->had_defaults == staging->had_defaults &&
                    same_spec(&staging->defaults, &was->defaults);
    b->reuse_changes = b->reuse_keep ? shaped->changes : NULL;
    b->reuse_change_count = b->reuse_keep ? shaped->change_count : 0;
    b->reuse_was = b->reuse_keep ? was->paragraphs : 0;
    if (b->reuse_keep)
    {
        /* Each paragraph's last one, which its runs must account for exactly. */
        if (!b->reuse_from.element_size)
        {
            TRY(litryn_vector_init(&b->reuse_from, staging->allocator, sizeof(size_t),
                                   _Alignof(size_t)));
        }
        TRY(litryn_vector_reserve_exact(&b->reuse_from, now ? now : 1));
        size_t *from = b->reuse_from.data;
        litryn_edit_walk walk = litryn_edit_walk_of(shaped->changes, shaped->change_count);
        size_t kept = 0;
        for (size_t i = 0; i < now; ++i)
        {
            from[i] = litryn_edit_walk_from(&walk, i);
            if (from[i] != SIZE_MAX && from[i] >= was->paragraphs)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            kept += from[i] != SIZE_MAX;
        }
        b->reuse_from.length = now;
        b->reuse_keep = kept != 0;
    }
    /* The regions, and from which one on they equal the last generation's. */
    b->reuse_regions_from = SIZE_MAX;
    b->reuse_regions_same = 0;
    if (b->request->flow)
    {
        const litryn_paragraph_flow *f = b->request->flow;
        litryn_vector *regions = &b->reuse_staging->regions;
        TRY(litryn_vector_reserve_exact(regions, f->region_count ? f->region_count : 1));
        reuse_region *rs = regions->data;
        for (size_t i = 0; i < f->region_count; ++i)
        {
            rs[i] = flow_region(f, i);
        }
        regions->length = f->region_count;
        for (size_t i = f->region_count; i-- > 0;)
        {
            rs[i].run_end = i + 1 < f->region_count && same_region(&rs[i], &rs[i + 1])
                                ? rs[i + 1].run_end
                                : i + 1;
        }
        if (was->shaped)
        {
            const reuse_region *old = was->regions.data;
            const size_t both =
                was->regions.length < f->region_count ? was->regions.length : f->region_count;
            while (b->reuse_regions_same < both &&
                   same_region(&old[b->reuse_regions_same], &rs[b->reuse_regions_same]))
            {
                ++b->reuse_regions_same;
            }
        }
        if (was->shaped && was->regions.length == f->region_count)
        {
            const reuse_region *old = was->regions.data;
            size_t from = f->region_count;
            while (from && same_region(&old[from - 1], &rs[from - 1]))
            {
                --from;
            }
            b->reuse_regions_from = from;
        }
    }
    if (b->band_flow)
    {
        /* Bands are made as composition proceeds: a plan is placed again, never kept in place. */
        b->reuse_regions_from = SIZE_MAX;
    }
    /* A plan per paragraph, at once: the generation never grows by copying. */
    TRY(litryn_vector_reserve_exact(&b->reuse_staging->entries, b->breaks.paragraph_count));
    return key_head(b);
}

/* at: where the paragraph starts now, when its placement moves by the difference of the two
 * starts (shifts), else NULL for the placement it had. */
static bool own_source(const litryn_optimizer_builder *, size_t, litryn_line_plan_break_source,
                       size_t, size_t *);
static bool story_source(const litryn_optimizer_builder *, size_t, litryn_line_plan_break_source,
                         size_t, size_t *);

/* Room in the result for `lines` more lines and `paragraphs` more paragraphs. */
static litryn_result result_reserve(litryn_optimizer_builder *b, size_t lines, size_t paragraphs)
{
    litryn_paragraph_optimizer_result *out = b->result;
    const bool expands = b->request->expansion_policy != NULL;
    const bool tracks = b->request->tracking_policy != NULL;
    litryn_vector *const per_line[] = {&out->lines,
                                       &out->plan,
                                       &out->fast_lines,
                                       expands ? &out->expansion_lines : NULL,
                                       expands ? &out->expansion_ranges : NULL,
                                       tracks ? &out->tracking_lines : NULL};
    for (size_t i = 0; i < sizeof per_line / sizeof *per_line; ++i)
    {
        if (per_line[i] && lines > SIZE_MAX - per_line[i]->length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        TRY(per_line[i] ? litryn_vector_reserve(per_line[i], per_line[i]->length + lines)
                        : LITRYN_OK);
    }
    return paragraphs > SIZE_MAX - out->paragraphs.length
               ? LITRYN_ERROR_OVERFLOW
               : litryn_vector_reserve(&out->paragraphs, out->paragraphs.length + paragraphs);
}

/* A body line's place counted from the cursor its paragraph started from, and back. */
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

static litryn_paragraph_flow_line line_at(litryn_paragraph_flow_line l,
                                          const litryn_optimizer_cursor *start)
{
    if (!l.region && !l.area)
    {
        l.block_start += start->used;
    }
    l.region += start->region;
    return l;
}

/* Paragraph pi's records from plan e, its lines placed from the cursor `at`, or where the plan
 * started (NULL), showing `identity`. */
static litryn_result take_origins(litryn_optimizer_builder *b, reuse_plan *made,
                                  const reuse_plan *x, const litryn_paragraph_reuse *in, size_t i,
                                  size_t pi);
static litryn_result origins_save(litryn_optimizer_builder *b, reuse_plan *e,
                                  const litryn_paragraph_optimizer_line *lines, size_t count);
static bool may_hold(litryn_optimizer_builder *b, const litryn_paragraph_reuse *in, size_t i,
                     size_t pi, reuse_origins *o);

/* Paragraph pi as plan e, its lines with e's origins (litryn_optimizer_reuse_load). */
static litryn_result restore(litryn_optimizer_builder *b, size_t pi, const reuse_plan *e,
                             const litryn_optimizer_cursor *at, litryn_u64 identity)
{
    /* Ordinary selected replay is always executed below. */
    const reuse_line *ls = e->body->lines;
    const litryn_optimizer_cursor *from = at ? at : &e->start;
    const size_t start = b->text.paragraphs[pi].logical_start;
    litryn_paragraph_optimizer_paragraph p = e->body->paragraph;
    p.mode = LITRYN_PARAGRAPH_REUSED_PLAN;
    p.identity = identity;
    p.states = p.edges = p.refusals = p.peak_active_states = 0;
    p.input_paragraph = pi;
    litryn_paragraph_optimizer_result *out = b->result;
    const size_t first = out->lines.length;
    const size_t count = plan_lines(e);
    p.first_line = first;
    TRY(result_reserve(b, count, 1));
    /* Each line written in place: its plan line, every position moved to the story's. */
    litryn_paragraph_optimizer_line *values = (litryn_paragraph_optimizer_line *)out->lines.data;
    litryn_line_plan_line *plan = (litryn_line_plan_line *)out->plan.data + out->plan.length;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_paragraph_optimizer_line *l = &values[first + i];
        *l = ls[i].value;
        litryn_line_plan_line *s = &l->selected;
        if (!story_source(b, pi, s->source, s->source_index, &s->source_index))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        s->paragraph = pi;
        s->logical_start += start;
        s->visible_end += start;
        s->consumed_boundary += start;
        if (s->word_length)
        {
            s->word_start += start;
        }
        l->flow = line_at(l->flow, from);
        plan[i] = *s;
    }
    /* Its origins, segment by segment. */
    for (size_t g = 0; e->origins && g < e->origins->count; ++g)
    {
        const reuse_segment *x = &e->origins->segments[g];
        for (size_t k = 0; k < x->count && x->line + k < count; ++k)
        {
            litryn_line_origin o = x->origin;
            o.index += o.making ? (litryn_u32)k : 0;
            o.kept_index += o.kept_making ? (litryn_u32)k : 0;
            values[first + x->line + k].origin = o;
        }
    }
    memset((bool *)out->fast_lines.data + out->fast_lines.length, 0, count * sizeof(bool));
    if (b->request->expansion_policy)
    {
        litryn_paragraph_expansion_line *x =
            (litryn_paragraph_expansion_line *)out->expansion_lines.data +
            out->expansion_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            x[i] = ls[i].expansion;
            x[i].line = first + i;
        }
        memset((litryn_optimizer_range *)out->expansion_ranges.data + out->expansion_ranges.length,
               0, count * sizeof(litryn_optimizer_range));
        out->expansion_lines.length += count;
        out->expansion_ranges.length += count;
    }
    if (b->request->tracking_policy)
    {
        litryn_paragraph_tracking_line *t =
            (litryn_paragraph_tracking_line *)out->tracking_lines.data + out->tracking_lines.length;
        for (size_t i = 0; i < count; ++i)
        {
            t[i] = ls[i].tracking;
            t[i].line = first + i;
        }
        out->tracking_lines.length += count;
    }
    out->lines.length += count;
    out->plan.length += count;
    out->fast_lines.length += count;
    (void)litryn_vector_append(&out->paragraphs, &p, 1); /* Reserved above. */
    b->report.counted.copied += 1 + count;
    b->cursor = at ? (litryn_optimizer_cursor){.region = at->region,
                                               .used = e->cursor.used - e->start.used + at->used}
                   : e->cursor;
    ++b->report.work.paragraphs;
    return LITRYN_OK;
}

/* Whether the kept paragraph, placed from the current cursor, lands where it did moved by the
 * difference of the two starts. Every placement decision compares a used extent with its
 * region's: spacing cut at a region's end, a full region skipped, a line that does not fit moved
 * on; and a region's top drops the before-space, except the first region's in a flow that
 * opens a page. With the same measure and extent, no break or start floor that moves it, both
 * starts region tops or neither (and both that first top or neither), every line in its start
 * region and its whole extent (spacing included) ending strictly inside the region from both
 * starts, each decision comes out the same, so every line keeps its offset from the start. The
 * exact placement this skips reproduces the same breaks (the plan's, position-free) and their
 * vertical metrics, which do not depend on the cursor. */
static bool shifts(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                   const litryn_paragraph_reuse *was)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cursor at = b->cursor;
    const litryn_optimizer_cursor from = kept->start;
    if (b->band_flow)
    {
        return false; /* Bands are made as composition proceeds (span_columns). */
    }
    const litryn_optimizer_cursor to = kept->cursor;
    if (!f || at.region >= f->region_count || from.region >= was->regions.length ||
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
    const reuse_region *region = (const reuse_region *)was->regions.data + from.region;
    const litryn_layout_unit extent = region->extent;
    const litryn_layout_unit used = to.used - from.used;
    /* A region's first line stands by its first baseline (first_kinds): from a top, the same. */
    if (at.used == 0 &&
        (region->first != (f->first_kinds ? f->first_kinds[at.region] : 0) ||
         region->first_length != (f->first_kinds ? f->first_lengths[at.region] : 0)))
    {
        return false;
    }
    if (region->measure != f->regions[at.region].measure ||
        extent != f->regions[at.region].extent || from.used < 0 || at.used < 0 ||
        from.used >= extent || used >= extent - from.used || at.used >= extent ||
        used >= extent - at.used)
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

/* A position-free plan at another cursor: its selected lines become the forced plan the exact
 * placement reproduces, exactly as the uniform search would leave them; the candidate path that
 * names them is made only if that placement searches (litryn_optimizer_reuse_forced). */
static litryn_result replay(litryn_optimizer_builder *b, size_t pi, const reuse_plan *e)
{
    litryn_vector_clear(&b->forced);
    litryn_vector_clear(&b->forced_plan);
    const size_t start = b->text.paragraphs[pi].logical_start;
    TRY(litryn_vector_reserve(&b->forced_plan, plan_lines(e)));
    for (size_t i = 0; i < plan_lines(e); ++i)
    {
        litryn_line_plan_line l = plan_line(e, i)->value.selected;
        if (!story_source(b, pi, l.source, l.source_index, &l.source_index))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        l.paragraph = pi;
        l.logical_start += start;
        l.visible_end += start;
        l.consumed_boundary += start;
        if (l.word_length)
        {
            l.word_start += start;
        }
        TRY(litryn_vector_append(&b->forced_plan, &l, 1));
    }
    return LITRYN_OK;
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

static litryn_result index_build(litryn_optimizer_builder *b, size_t which,
                                 const litryn_paragraph_reuse *r);
static size_t walk_was(const litryn_optimizer_builder *b, size_t pi);

/* One store's sealed index, by the key just staged (`data`, its placement after it): gives a plan
 * placed where this paragraph is (hit), else the first equal key placed elsewhere (equal), else
 * neither. Equal keys are equal inputs and so equal plans: the probe order cannot change what is
 * reused. Of several equal keys (a repeated paragraph), one placed where this one is restores;
 * otherwise the first replays at this cursor. */
/* Whether plan x, paragraph i of its generation, holds the key just staged: placed where this
 * paragraph is (*hit, true), else the first equal key placed elsewhere (*equal). */
static bool probe_plan(litryn_optimizer_builder *b, const reuse_plan *x, size_t i,
                       const reuse_body *e, const unsigned char *data, size_t placement_length,
                       bool free, size_t *hit, size_t *equal)
{
    ++b->report.reuse_probes;
    if (!x || !x->ready || x->body->hash != e->hash || x->body->length != e->length)
    {
        return false;
    }
    /* Placement first: equal keys placed elsewhere are compared only if none restores. */
    if (free && (x->placement_length != placement_length ||
                 memcmp(data + e->length, x->placement, placement_length)))
    {
        if (*equal == SIZE_MAX)
        {
            b->report.reuse_compare_bytes += e->length;
            if (!memcmp(data, plan_key(x), e->length))
            {
                *equal = i;
            }
        }
        return false;
    }
    b->report.reuse_compare_bytes += e->length;
    if (!memcmp(data, plan_key(x), e->length))
    {
        *hit = i;
        return true;
    }
    return false;
}

static void probe(litryn_optimizer_builder *b, const litryn_vector *index,
                  const litryn_paragraph_reuse *old, const reuse_body *e, const unsigned char *data,
                  size_t placement_length, bool free, size_t *hit, size_t *equal)
{
    const size_t *slots = index->data;
    const size_t mask = index->length ? index->length - 1 : 0;
    for (size_t k = 0; e->length && index->length && k < index->length; ++k)
    {
        const size_t slot = slots[(size_t)(e->hash + k) & mask];
        if (!slot)
        {
            break;
        }
        if (probe_plan(b, read_plan(b, old, slot - 1), slot - 1, e, data, placement_length, free,
                       hit, equal))
        {
            return;
        }
    }
}

/* The last generation's entry for a paragraph the shaping kept from it, when it has a plan. */
static const reuse_plan *kept_entry(litryn_optimizer_builder *b, size_t pi);

bool litryn_optimizer_reuse_kept(litryn_optimizer_builder *b, size_t pi)
{
    return b->reuse_staging && !b->reuse_staging->saturated && kept_entry(b, pi) != NULL;
}

/* A selected line's source as the paragraph's own (its opportunities, or its automatic
 * candidates, from the first), so a stored plan names it without the collected candidates. */
static bool own_source(const litryn_optimizer_builder *b, size_t pi,
                       litryn_line_plan_break_source s, size_t index, size_t *out)
{
    const size_t base = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                            ? b->hyphen_base
                            : b->breaks.paragraphs[pi].first_opportunity;
    const size_t count = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                             ? b->hyphen_count
                             : b->breaks.paragraphs[pi].opportunity_count;
    *out = index - base;
    return index >= base && index - base < count;
}

static bool story_source(const litryn_optimizer_builder *b, size_t pi,
                         litryn_line_plan_break_source s, size_t own, size_t *out)
{
    const size_t base = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                            ? b->hyphen_base
                            : b->breaks.paragraphs[pi].first_opportunity;
    const size_t count = s == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
                             ? b->hyphen_count
                             : b->breaks.paragraphs[pi].opportunity_count;
    *out = base + own;
    return own < count;
}

static const reuse_plan *kept_entry(litryn_optimizer_builder *b, size_t pi)
{
    const size_t now = b->breaks.paragraph_count;
    if (!b->reuse_keep || pi >= now)
    {
        return NULL;
    }
    const size_t from = ((const size_t *)b->reuse_from.data)[pi];
    if (from == SIZE_MAX)
    {
        return NULL;
    }
    const reuse_plan *e = read_plan(b, b->request->reuse, from);
    return e && e->ready && e->body->length && e->body->input_length ? e : NULL;
}

/* Paragraph pi's plan, its generation's next: `e`, placed by the placement staged at `tail` in
 * the store's `keys`, holding `shared`, or else a body made of the key staged before it as `k`
 * describes it, whose lines its build saves. */
static litryn_result plan_make(litryn_paragraph_reuse *r, const reuse_plan *e, const reuse_body *k,
                               size_t tail_at, reuse_body *shared, reuse_plan **out)
{
    reuse_body *body = shared;
    if (body)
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
    const size_t tail = e->placement_length + e->digits_length;
    litryn_result s = tail < e->placement_length || tail > SIZE_MAX - sizeof(reuse_plan)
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
    made->ready = false;
    made->identity = shared ? e->identity : body->identity;
    if (tail)
    {
        memcpy(made->placement, (const unsigned char *)r->keys.data + tail_at, tail);
    }
    s = litryn_vector_append(&r->entries, &made, 1);
    if (s != LITRYN_OK)
    {
        plan_release(made);
        return s;
    }
    r->key_bytes += body->length + tail;
    /* A body made before: its lines, held within the bound. */
    if (body->ready && body->line_count <= r->entry_cap - r->line_total)
    {
        made->ready = true;
        r->line_total += body->line_count;
    }
    *out = made;
    return LITRYN_OK;
}

/* Whether plan x's numbers have the digits that the plan `e` staged for this paragraph has, after
 * its placement at `tail_at` in the store's `keys`. */
static bool same_digits(const litryn_paragraph_reuse *r, const reuse_plan *e, size_t tail_at,
                        const reuse_plan *x)
{
    const unsigned char *staged =
        (const unsigned char *)r->keys.data + tail_at + e->placement_length;
    return x->digits_length == e->digits_length &&
           (!e->digits_length || !memcmp(plan_digits(x), staged, e->digits_length));
}

/* The identity a paragraph shows that takes plan x's body: x's where its numbers' digits are the
 * same, else one of its own, since a key holds a number's glyphs and not its digits. */
static litryn_u64 shown(litryn_paragraph_reuse *r, const reuse_plan *e, size_t tail_at,
                        const reuse_plan *x)
{
    if (same_digits(r, e, tail_at, x))
    {
        return x->identity;
    }
    return r->identities + 1 < r->identity_end ? ++r->identities : 0;
}

/* Whether a kept position-free paragraph's key is the kept plan's, by its own part alone
 * (key_free_paragraph), written into the store's `keys`: the kept key's head is the build's
 * (key_head) and its inputs follow its own part, being the kept paragraph's own. */
static litryn_result quick_same(litryn_optimizer_builder *b, size_t pi, const reuse_plan *kept,
                                bool *same)
{
    litryn_vector *v = &b->reuse_staging->keys;
    const reuse_body *k = kept->body;
    const size_t head = b->reuse_request.length;
    *same = false;
    const litryn_result s = key_free_paragraph(b, pi, v);
    if (s == LITRYN_ERROR_LIMIT)
    {
        return LITRYN_OK; /* The whole key's to find. */
    }
    TRY(s);
    *same = k->input_at == head + v->length && !memcmp(k->keys, b->reuse_request.data, head) &&
            !memcmp(k->keys + head, v->data, v->length);
    return LITRYN_OK;
}

litryn_result litryn_optimizer_reuse_load(litryn_optimizer_builder *b, size_t pi, bool *hit,
                                          bool *replayed)
{
    *hit = *replayed = false;
    b->reuse_replayed = 0;
    b->reuse_replayed_from = NULL;
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_reuse *r = b->reuse_staging;
    r->keys.length = 0;
    ++b->report.counted.compared;
    reuse_plan e = {
        .start = b->cursor,
        .floor = b->request->flow ? litryn_paragraph_flow_start_region(b->request->flow, pi) : 0,
        .cut = reuse_cut(b, pi)};
    reuse_body k = {0};
    const bool free = litryn_optimizer_position_free(b, pi);
    const reuse_plan *kept = kept_entry(b, pi);
    litryn_result s = r->saturated ? LITRYN_ERROR_LIMIT : numbers_of(b, pi);
    const litryn_paragraph_reuse *was = b->request->reuse;
    const size_t region_count = b->request->flow ? b->request->flow->region_count : 0;
    const size_t first_region = b->cursor.region < region_count ? b->cursor.region : 0;
    /* With footnotes a placement is the notes' too: kept in place only where it is equal. */
    const bool notes = b->request->flow && b->request->flow->note_count;
    /* A position-free key holds no floor or cut (they move its lines, never break them). */
    const bool kept_where =
        !free || (kept && kept->floor == e.floor && kept->cut.line == e.cut.line &&
                  kept->cut.region == e.cut.region);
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
    const litryn_optimizer_cursor here = b->cursor;
    if (quick)
    {
        const bool at_place = kept_where && kept->start.region == b->cursor.region &&
                              kept->start.used == b->cursor.used &&
                              b->reuse_regions_from != SIZE_MAX &&
                              first_region >= b->reuse_regions_from;
        const bool shifted =
            !at_place && kept_where && e.cut.line == SIZE_MAX && shifts(b, pi, kept, was);
        const size_t tail_at = r->keys.length;
        litryn_result t = LITRYN_ERROR_LIMIT;
        if (at_place || shifted)
        {
            t = at_place ? bytes(&r->keys, key_room(r), kept->placement, kept->placement_length)
                         : placement(b, pi);
            e.placement_length = r->keys.length - tail_at;
            t = t == LITRYN_OK
                    ? bytes(&r->keys, key_room(r), b->reuse_digits.data, b->reuse_digits.length)
                    : t;
            e.digits_length = b->reuse_digits.length;
        }
        if (t == LITRYN_OK)
        {
            reuse_plan *made = NULL;
            b->report.reuse_key_bytes += kept->body->length;
            e.identity = shown(r, &e, tail_at, kept);
            TRY(plan_make(r, &e, &k, tail_at, kept->body, &made));
            ++b->report.reuse_hits;
            ++b->report.reuse_kept;
            TRY(restore(b, pi, kept, at_place ? NULL : &here, made->identity));
            TRY(take_origins(b, made, kept, was, ((const size_t *)b->reuse_from.data)[pi], pi));
            made->cursor = b->cursor;
            *hit = true;
            return LITRYN_OK;
        }
        if (t != LITRYN_ERROR_LIMIT)
        {
            return t;
        }
        /* A bound reached, or neither kept in place nor moved: the whole key's to find. */
        e.placement_length = e.digits_length = 0;
    }
    r->keys.length = 0;
    s = s == LITRYN_OK ? key(b, pi, kept, &k) : s;
    k.length = r->keys.length;
    const unsigned char *data = r->keys.data;
    /* The kept paragraph's own key: the plan is its entry's, placed as it was when the placement
     * is too (the same start, and the regions from there on equal the last generation's). */
    const bool same = s == LITRYN_OK && kept && kept->body->length == k.length &&
                      !memcmp(data, plan_key(kept), k.length);
    bool placed =
        same && !notes && kept_where &&
        (!free || (kept->start.region == b->cursor.region && kept->start.used == b->cursor.used &&
                   b->reuse_regions_from != SIZE_MAX && first_region >= b->reuse_regions_from));
    /* Placed elsewhere, inside one region from both starts: restored and moved, not placed again
     * (an edit that adds a line moves every later paragraph by one line). */
    const bool moved = same && free && !placed && !notes && kept_where && e.cut.line == SIZE_MAX &&
                       shifts(b, pi, kept, was);
    if (s == LITRYN_OK && free)
    {
        s = placed ? bytes(&r->keys, key_room(r), kept->placement, kept->placement_length)
                   : placement(b, pi);
    }
    data = r->keys.data;
    e.placement_length = r->keys.length - k.length;
    if (s == LITRYN_OK)
    {
        /* Its numbers' digits, after the placement: which identity a plan found shows. */
        s = bytes(&r->keys, key_room(r), b->reuse_digits.data, b->reuse_digits.length);
        e.digits_length = b->reuse_digits.length;
        data = r->keys.data;
    }
    if (s == LITRYN_OK && same && notes)
    {
        placed = !free || (kept->placement_length == e.placement_length &&
                           !memcmp(data + k.length, kept->placement, e.placement_length));
    }
    b->report.reuse_key_bytes += k.length;
    if (s == LITRYN_ERROR_LIMIT)
    {
        r->saturated = true;
        r->keys.length = 0;
        k.length = e.placement_length = e.digits_length = 0;
    }
    else if (s != LITRYN_OK)
    {
        return s;
    }
    reuse_plan *made = NULL;
    if ((placed || moved) && k.length)
    {
        /* What the probe would find first: of equal keys, one placed where this one is. A moved
         * one is that plan at this cursor, as the exact placement would place it, and holds the
         * same body. */
        e.identity = shown(r, &e, k.length, kept);
        TRY(plan_make(r, &e, &k, k.length, kept->body, &made));
        ++b->report.reuse_hits;
        ++b->report.reuse_kept;
        TRY(restore(b, pi, kept, placed ? NULL : &here, made->identity));
        TRY(take_origins(b, made, kept, was, ((const size_t *)b->reuse_from.data)[pi], pi));
        made->cursor = b->cursor;
        *hit = true;
        return LITRYN_OK;
    }
    k.hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; !same && i < k.length; ++i)
    {
        k.hash ^= data[i];
        k.hash *= UINT64_C(1099511628211);
    }
    k.hash = same && k.length ? kept->body->hash : k.hash;
    /* The store's last generation, then its partner's: keys are exact inputs, so an equal key in
     * either is the same plan. */
    const litryn_paragraph_reuse *stores[2] = {b->request->reuse, b->request->reuse->partner};
    const litryn_paragraph_reuse *equal_in = NULL;
    size_t equal = SIZE_MAX;
    for (size_t at = 0; at < 2 && stores[at]; ++at)
    {
        size_t found = equal_in ? equal : SIZE_MAX; /* One equal key is enough. */
        size_t taken = SIZE_MAX;
        if (b->walking)
        {
            /* A local edit's walk looks the key up only in the plan of the paragraph this one
             * stands for (in the partner, of its own place): a key only another paragraph's
             * plan holds (a paragraph moved or repeated) is searched again. */
            const size_t i = at ? pi : walk_was(b, pi);
            if (k.length && i < last_count(stores[at]))
            {
                (void)probe_plan(b, read_plan(b, stores[at], i), i, &k, data, e.placement_length,
                                 free, &taken, &found);
            }
        }
        else
        {
            TRY(index_build(b, at, stores[at]));
            probe(b, &b->reuse_index[at], stores[at], &k, data, e.placement_length, free, &taken,
                  &found);
        }
        if (taken != SIZE_MAX)
        {
            const reuse_plan *x = read_plan(b, stores[at], taken);
            e.identity = shown(r, &e, k.length, x);
            TRY(plan_make(r, &e, &k, k.length, x->body, &made));
            ++b->report.reuse_hits;
            b->report.reuse_partner_hits += stores[at] != b->request->reuse;
            TRY(restore(b, pi, x, NULL, made->identity));
            TRY(take_origins(b, made, x, stores[at], taken, pi));
            made->cursor = b->cursor;
            *hit = true;
            return LITRYN_OK;
        }
        if (!equal_in && found != SIZE_MAX)
        {
            equal_in = stores[at];
            equal = found;
        }
    }
    k.identity = r->identities + 1 < r->identity_end ? ++r->identities : 0;
    TRY(plan_make(r, &e, &k, k.length, NULL, &made));
    if (equal_in)
    {
        ++b->report.reuse_hits;
        b->report.reuse_partner_hits += equal_in != b->request->reuse;
        *replayed = true;
        b->reuse_replayed = equal + 1;
        b->reuse_replayed_from = equal_in;
        return replay(b, pi, read_plan(b, equal_in, equal));
    }
    ++b->report.reuse_misses;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_reuse_restack(litryn_optimizer_builder *b, size_t pi,
                                             litryn_optimizer_state *summary, bool *done)
{
    *done = false;
    const litryn_paragraph_reuse *old = b->reuse_replayed_from;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!old || !b->reuse_replayed || b->reuse_replayed > last_count(old) || !f || b->band_flow ||
        b->cap_lines || b->split_lanes || b->span_measure || b->first_end != SIZE_MAX ||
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
    const reuse_line *ls = plan_line(e, 0);
    /* Placed first, appended only once every line is. */
    litryn_paragraph_flow_line *placed = NULL;
    TRY(litryn_allocate(b->result->allocator, count * sizeof(*placed),
                        _Alignof(litryn_paragraph_flow_line), (void **)&placed));
    litryn_optimizer_cursor cursor = summary->cursor;
    bool all = true;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && all && i < count; ++i)
    {
        const litryn_paragraph_flow_line *was = &ls[i].value.flow;
        const litryn_paragraph_vertical v = {
            .above = was->above, .below = was->below, .ascent = was->ascent};
        s = litryn_optimizer_place_kept_line(b, pi, i, v, ls[i].value.selected.measure, &cursor,
                                             &placed[i], &all);
    }
    const size_t start = b->text.paragraphs[pi].logical_start;
    for (size_t i = 0; s == LITRYN_OK && all && i < count; ++i)
    {
        reuse_line l = ls[i];
        if (!story_source(b, pi, l.value.selected.source, l.value.selected.source_index,
                          &l.value.selected.source_index))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        l.value.selected.paragraph = pi;
        l.value.selected.logical_start += start;
        l.value.selected.visible_end += start;
        l.value.selected.consumed_boundary += start;
        if (l.value.selected.word_length)
        {
            l.value.selected.word_start += start;
        }
        l.value.flow = placed[i];
        l.expansion.line = l.tracking.line = b->result->lines.length;
        const bool fast = false;
        const litryn_optimizer_range range = {0};
        s = litryn_vector_append(&b->result->lines, &l.value, 1);
        s = s == LITRYN_OK ? litryn_vector_append(&b->result->plan, &l.value.selected, 1) : s;
        s = s == LITRYN_OK ? litryn_vector_append(&b->result->fast_lines, &fast, 1) : s;
        if (s == LITRYN_OK && b->request->expansion_policy)
        {
            s = litryn_vector_append(&b->result->expansion_lines, &l.expansion, 1);
            s = s == LITRYN_OK ? litryn_vector_append(&b->result->expansion_ranges, &range, 1) : s;
        }
        if (s == LITRYN_OK && b->request->tracking_policy)
        {
            s = litryn_vector_append(&b->result->tracking_lines, &l.tracking, 1);
        }
    }
    litryn_deallocate(b->result->allocator, placed, count * sizeof(*placed),
                      _Alignof(litryn_paragraph_flow_line));
    if (s != LITRYN_OK || !all)
    {
        return s;
    }
    const litryn_paragraph_optimizer_paragraph *was = &e->body->paragraph;
    summary->cursor = cursor;
    summary->score = was->demerits;
    summary->parts = was->demerit_parts;
    summary->overflow = was->overflow;
    summary->automatic = was->automatic_hyphens;
    summary->discretionaries = was->discretionaries;
    summary->lines = count;
    ++b->report.reuse_restacked;
    *done = true;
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
                      const litryn_paragraph_tracking_line *t, const reuse_line *was);
static litryn_result make_origins(litryn_optimizer_builder *b,
                                  litryn_paragraph_optimizer_line *lines, size_t count);

litryn_result litryn_optimizer_reuse_save(litryn_optimizer_builder *b, size_t pi,
                                          const litryn_paragraph_optimizer_paragraph *p)
{
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_reuse *r = b->reuse_staging;
    reuse_plan *e = plan_at(r, pi);
    /* A restored plan holds the body it was restored from. */
    if (!e || e->body->ready || !e->body->length || p->line_count > r->entry_cap - r->line_total ||
        p->line_count > SIZE_MAX / sizeof(reuse_line))
    {
        return LITRYN_OK;
    }
    reuse_line *ls = NULL;
    if (p->line_count)
    {
        TRY(litryn_allocate(r->allocator, p->line_count * sizeof(reuse_line), _Alignof(reuse_line),
                            (void **)&ls));
    }
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    const size_t start = b->text.paragraphs[pi].logical_start;
    for (size_t i = 0; i < p->line_count; ++i)
    {
        const size_t at = p->first_line + i;
        reuse_line l = {.value = lines[at]};
        if (b->request->expansion_policy)
        {
            l.expansion =
                ((const litryn_paragraph_expansion_line *)b->result->expansion_lines.data)[at];
        }
        if (b->request->tracking_policy)
        {
            l.tracking =
                ((const litryn_paragraph_tracking_line *)b->result->tracking_lines.data)[at];
        }
        if (!own_source(b, pi, l.value.selected.source, l.value.selected.source_index,
                        &l.value.selected.source_index))
        {
            litryn_deallocate(r->allocator, ls, p->line_count * sizeof(reuse_line),
                              _Alignof(reuse_line));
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
        l.value.flow = line_from(l.value.flow, &e->start);
        l.value.origin = (litryn_line_origin){0}; /* The plan's (reuse_origins). */
        l.expansion.line = l.tracking.line = 0;
        ls[i] = l;
    }
    reuse_body *x = e->body;
    x->lines = ls;
    x->line_count = p->line_count;
    litryn_optimizer_resume_let_go(x->resume);
    x->resume = b->paragraph_resume;
    b->paragraph_resume = NULL;
    x->paragraph = *p;
    x->paragraph.input_paragraph = x->paragraph.first_line = 0;
    x->ready = true;
    e->ready = true;
    e->cursor = b->cursor;
    r->line_total += x->line_count;
    /* A replay that selected exactly the lines it replayed is that plan: it keeps the identity. */
    const litryn_paragraph_reuse *old = b->reuse_replayed_from;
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
        (litryn_paragraph_optimizer_line *)b->result->lines.data + p->first_line;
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
                                                           p->first_line + i
                                                     : NULL,
                        b->request->tracking_policy ? (const litryn_paragraph_tracking_line *)
                                                              b->result->tracking_lines.data +
                                                          p->first_line + i
                                                    : NULL,
                        plan_line(from, i)))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            /* Its origins too, where it may hold them; else its lines are known as the plan's. */
            const bool held = may_hold(b, old, b->reuse_replayed - 1, pi, from->origins);
            for (size_t i = 0; i < x->line_count; ++i)
            {
                const litryn_line_origin o = plan_origin(from, i);
                set[i].origin = held ? o
                                     : (litryn_line_origin){.kept_making = o.making,
                                                            .kept_index = o.index,
                                                            .kept_lines = o.lines};
            }
            if (held)
            {
                e->origins = from->origins;
                ++e->origins->references;
                return LITRYN_OK;
            }
        }
        TRY(make_origins(b, set, x->line_count));
    }
    return origins_save(b, e, set, x->line_count);
}

litryn_u64 litryn_optimizer_reuse_stamp(litryn_optimizer_builder *b)
{
    /* From the store's identity range, which only grows and is disjoint from every other store's:
     * no other result of the session has it. */
    litryn_paragraph_reuse *r = b->reuse_staging;
    return r && r->identities + 1 < r->identity_end ? ++r->identities : 0;
}

/* The origin of paragraph p's first line in the build's result (zero for none). */
static litryn_line_origin first_origin(const litryn_optimizer_builder *b,
                                       const litryn_paragraph_optimizer_paragraph *p)
{
    return p->line_count && p->first_line < b->result->lines.length
               ? ((const litryn_paragraph_optimizer_line *)b->result->lines.data)[p->first_line]
                     .origin
               : (litryn_line_origin){0};
}

static size_t walk_was(const litryn_optimizer_builder *b, size_t pi);
static const reuse_plan *last_plan(const litryn_optimizer_builder *b, size_t plan);

/* Takes earlier paragraphs [q, q + count) as [pi, pi + count), after the runs in `takes`: in the
 * last run when it ends there and `join`. */
static litryn_result take(litryn_vector *takes, size_t pi, size_t q, size_t count, bool join)
{
    litryn_line_compose_take *last =
        takes->length ? (litryn_line_compose_take *)takes->data + takes->length - 1 : NULL;
    if (join && last && last->paragraph + last->count == pi && last->earlier + last->count == q)
    {
        last->count += count;
        return LITRYN_OK;
    }
    const litryn_line_compose_take x = {.paragraph = pi, .earlier = q, .count = count};
    return litryn_vector_append(takes, &x, 1);
}

/* Whether the earlier plan e is paragraph pi's, which the result holds at pi: equal identities and
 * first lines' origins. */
static bool composed_as(const litryn_optimizer_builder *b, size_t pi, const reuse_plan *e)
{
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    return e && e->identity && pi < b->result->paragraphs.length && ps[pi].input_paragraph == pi &&
           ps[pi].identity == e->identity &&
           litryn_line_origin_equal(plan_origin(e, 0), first_origin(b, &ps[pi]));
}

/* After a walk: the paragraphs before the edited range and after those it placed are the earlier
 * ones it took; of those it placed, each that kept its earlier plan. Runs end where the placed
 * paragraphs start and end, whose plan lines alone the composition reads. */
static litryn_result walked_takes(const litryn_optimizer_builder *b, litryn_vector *takes,
                                  size_t was)
{
    const size_t now = b->breaks.paragraph_count;
    const size_t p = b->request->local_paragraph;
    const size_t next = p + b->splice_paragraphs[0];
    const size_t last_next = p + b->splice_paragraphs[1];
    if (next > now || last_next > was || now - next != was - last_next)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (p)
    {
        TRY(take(takes, 0, 0, p, true));
    }
    for (size_t pi = p; pi < next; ++pi)
    {
        const size_t q = walk_was(b, pi);
        if (q != SIZE_MAX && composed_as(b, pi, last_plan(b, q)))
        {
            TRY(take(takes, pi, q, 1, pi > p));
        }
    }
    return next < now ? take(takes, next, last_next, now - next, false) : LITRYN_OK;
}

/* Every paragraph found by its plan's identity among the earlier ones, the one at the same place
 * from the front or the back first. */
static litryn_result found_takes(const litryn_optimizer_builder *b,
                                 const litryn_paragraph_reuse *held, litryn_vector *takes,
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
        const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
        const litryn_u64 id = at < b->result->paragraphs.length ? ps[at].identity : 0;
        for (size_t k = litryn_hash_slot(id, slots - 1); q == SIZE_MAX && id && table[k];
             k = (k + 1) & (slots - 1))
        {
            if (plans[table[k] - 1]->identity == id)
            {
                q = composed_as(b, at, plans[table[k] - 1]) ? table[k] - 1 : SIZE_MAX;
                break;
            }
        }
        s = q != SIZE_MAX ? take(takes, at, q, 1, true) : s;
    }
    litryn_deallocate(a, table, table ? slots * sizeof(size_t) : 0, _Alignof(size_t));
    litryn_deallocate(a, plans, was * sizeof(reuse_plan *), _Alignof(reuse_plan *));
    return s;
}

litryn_result litryn_optimizer_reuse_composition(litryn_optimizer_builder *b, litryn_vector *takes,
                                                 litryn_line_compose_reuse *out, size_t **map)
{
    *out = (litryn_line_compose_reuse){0};
    *map = NULL;
    const litryn_paragraph_reuse *own = b->request->reuse;
    const litryn_paragraph_reuse *held = !own                                        ? NULL
                                         : own->composition                          ? own
                                         : own->partner && own->partner->composition ? own->partner
                                                                                     : NULL;
    const size_t count = b->breaks.paragraph_count;
    litryn_line_compose_view v;
    if (!held || !count || !held->plans ||
        litryn_line_compose_get(held->composition, &v) != LITRYN_OK ||
        v.paragraph_count != litryn_driver_sequence_count(held->plans))
    {
        return LITRYN_OK;
    }
    const size_t was = v.paragraph_count;
    if (!was)
    {
        return LITRYN_OK;
    }
    /* The store's own, made with the build's allocator: the build takes its paragraphs by
     * reference. A partner's would keep the partner's whole composition alive beside this one. */
    const bool share = held == own && litryn_line_compose_same_allocator(
                                          held->composition, litryn_optimizer_reuse_allocator(b));
    const bool walked = share && b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
    TRY(walked ? walked_takes(b, takes, was) : found_takes(b, held, takes, was));
    if (!takes->length)
    {
        return LITRYN_OK;
    }
    /* Each input paragraph's earlier one, for the justification and expansion. */
    if (count > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t *found = NULL;
    TRY(litryn_allocate(b->result->allocator, count * sizeof(size_t), _Alignof(size_t),
                        (void **)&found));
    for (size_t i = 0; i < count; ++i)
    {
        found[i] = SIZE_MAX;
    }
    const litryn_line_compose_take *ts = takes->data;
    for (size_t t = 0; t < takes->length; ++t)
    {
        for (size_t k = 0; k < ts[t].count; ++k)
        {
            found[ts[t].paragraph + k] = ts[t].earlier + k;
        }
    }
    *out = (litryn_line_compose_reuse){.previous = held->composition,
                                       .takes = ts,
                                       .take_count = takes->length,
                                       .share = share,
                                       .verify = b->request->reuse_verify};
    if (walked)
    {
        /* The plan holds the lines of the paragraphs the walk placed. */
        out->plan_from = b->request->local_paragraph;
        out->plan_to = out->plan_from + b->splice_paragraphs[0];
    }
    *map = found;
    return LITRYN_OK;
}

void litryn_optimizer_reuse_justification(const litryn_optimizer_builder *b, const size_t *map,
                                          litryn_justification_reuse *out)
{
    *out = (litryn_justification_reuse){0};
    /* Only this store's own: a segment from the partner's would keep the partner's whole chunk
     * alive beside this build's (the map is then of the partner's composition too). */
    const litryn_paragraph_reuse *held = b->request->reuse;
    if (!map || !held || !held->composition || !held->spacing_of.length)
    {
        return;
    }
    *out = (litryn_justification_reuse){.segments = held->spacing_segments.data,
                                        .segment_of = held->spacing_of.data,
                                        .flags = held->spacing_flags.data,
                                        .earlier_paragraphs = held->spacing_of.length,
                                        .map = map,
                                        .paragraph_count = b->breaks.paragraph_count};
}

void litryn_optimizer_reuse_expansion(const litryn_optimizer_builder *b, const size_t *map,
                                      litryn_font_expansion_reuse *out)
{
    *out = (litryn_font_expansion_reuse){0};
    const litryn_paragraph_reuse *held = b->request->reuse; /* As for the justification. */
    if (!map || !held || !held->composition || !held->expansion_of.length ||
        held->expansion_of.length != held->spacing_of.length)
    {
        return;
    }
    *out = (litryn_font_expansion_reuse){.segments = held->expansion_segments.data,
                                         .segment_of = held->expansion_of.data,
                                         .spacing = held->spacing_segments.data,
                                         .spacing_of = held->spacing_of.data,
                                         .earlier_paragraphs = held->expansion_of.length,
                                         .map = map,
                                         .paragraph_count = b->breaks.paragraph_count};
}

litryn_allocator litryn_optimizer_reuse_allocator(const litryn_optimizer_builder *b)
{
    return b->request->reuse ? b->request->reuse->allocator : b->result->allocator;
}

litryn_u64 litryn_optimizer_reuse_identity(const litryn_optimizer_builder *b, size_t paragraph)
{
    const reuse_plan *e = b->reuse_staging ? plan_at(b->reuse_staging, paragraph) : NULL;
    return e ? e->identity : 0;
}

void litryn_optimizer_reuse_rewind(litryn_optimizer_builder *b, size_t paragraph)
{
    if (b->reuse_staging)
    {
        plans_release(b->reuse_staging, paragraph); /* Saturation and probe work never rewind. */
    }
}

static litryn_result plans_sequence(litryn_optimizer_builder *b, litryn_paragraph_reuse *r);

litryn_result litryn_optimizer_reuse_seal(litryn_optimizer_builder *b)
{
    if (!b->reuse_staging)
    {
        return LITRYN_OK;
    }
    litryn_paragraph_reuse *r = b->reuse_staging;
    TRY(plans_sequence(b, r));
    /* The composition joins the generation: its paragraphs are the sequence's. */
    if (b->result->composition)
    {
        litryn_line_compose_retain(b->result->composition);
        r->composition = b->result->composition;
    }
    /* So does the justification, by paragraph, when its chunks outlive the render. */
    if (b->result->composition && b->result->justification &&
        litryn_justification_keepable(b->result->justification) &&
        litryn_justification_allocated_by(b->result->justification, r->allocator))
    {
        const size_t count = b->breaks.paragraph_count;
        litryn_justification_view v;
        litryn_line_compose_view c;
        TRY(litryn_justification_get(b->result->justification, &v));
        TRY(litryn_line_compose_get(b->result->composition, &c));
        TRY(litryn_vector_reserve_exact(&r->spacing_segments,
                                        v.segment_count ? v.segment_count : 1));
        TRY(litryn_vector_reserve_exact(&r->spacing_of, count ? count : 1));
        TRY(litryn_vector_reserve_exact(&r->spacing_flags, count ? count : 1));
        size_t *of = r->spacing_of.data;
        unsigned char *flags = r->spacing_flags.data;
        const litryn_justification_request q = litryn_optimizer_spacing_request(b, NULL);
        for (size_t i = 0; i < count; ++i)
        {
            of[i] = SIZE_MAX;
            flags[i] = litryn_justification_flags(&q, i);
        }
        litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(&c);
        for (size_t i = 0; i < v.segment_count; ++i)
        {
            const litryn_justification_segment *g = &v.segments[i];
            const size_t paragraph = g->line_count
                                         ? litryn_line_compose_read_paragraph(&lines, g->first_line)
                                         : SIZE_MAX;
            if (paragraph < count)
            {
                of[paragraph] = i;
            }
            litryn_justification_chunk_retain(g->chunk);
        }
        if (v.segment_count)
        {
            /* With none, `v.segments` may be NULL, which memcpy may not be given. */
            memcpy(r->spacing_segments.data, v.segments, v.segment_count * sizeof(*v.segments));
        }
        r->spacing_segments.length = v.segment_count;
        r->spacing_of.length = count;
        r->spacing_flags.length = count;
        /* And the expansion beside it, by paragraph, when its chunks outlive the render. */
        if (b->result->expansion && litryn_font_expansion_keepable(b->result->expansion) &&
            litryn_font_expansion_allocated_by(b->result->expansion, r->allocator))
        {
            litryn_font_expansion_view e;
            TRY(litryn_font_expansion_get(b->result->expansion, &e));
            TRY(litryn_vector_reserve_exact(&r->expansion_segments,
                                            e.segment_count ? e.segment_count : 1));
            TRY(litryn_vector_reserve_exact(&r->expansion_of, count ? count : 1));
            size_t *at = r->expansion_of.data;
            for (size_t i = 0; i < count; ++i)
            {
                at[i] = SIZE_MAX;
            }
            for (size_t i = 0; i < e.segment_count; ++i)
            {
                const litryn_font_expansion_segment *g = &e.segments[i];
                const size_t paragraph =
                    g->line_count ? litryn_line_compose_read_paragraph(&lines, g->first_line)
                                  : SIZE_MAX;
                if (paragraph < count)
                {
                    at[paragraph] = i;
                }
                litryn_font_expansion_chunk_retain(g->chunk);
            }
            if (e.segment_count)
            {
                /* With none, `e.segments` may be NULL, as the spacing's above. */
                memcpy(r->expansion_segments.data, e.segments,
                       e.segment_count * sizeof(*e.segments));
            }
            r->expansion_segments.length = e.segment_count;
            r->expansion_of.length = count;
        }
    }
    /* Complete: every paragraph has a ready plan with a key and inputs. */
    reuse_plan *const *es = r->entries.data;
    r->complete = true;
    for (size_t i = 0; i < r->entries.length; ++i)
    {
        r->complete = r->complete && es[i] && es[i]->ready && es[i]->body->length &&
                      es[i]->body->input_length;
    }
    return LITRYN_OK;
}

/* The build's index of store `at`'s generation (its own, its partner's), if not made yet: a power
 * of two at least twice its ready plans with a key, linear probing by key hash, each slot a
 * paragraph + 1 (zero empty). Made only by a build that looks a key up in it, so a local edit's
 * walk, which looks its paragraphs up by place, makes none. */
static litryn_result index_build(litryn_optimizer_builder *b, size_t which,
                                 const litryn_paragraph_reuse *r)
{
    litryn_vector *v = &b->reuse_index[which];
    if (b->reuse_indexed[which])
    {
        return LITRYN_OK;
    }
    if (!v->element_size)
    {
        TRY(litryn_vector_init(v, r->allocator, sizeof(size_t), _Alignof(size_t)));
    }
    v->length = 0;
    if (!r->plans)
    {
        b->reuse_indexed[which] = true;
        return LITRYN_OK;
    }
    const size_t count = last_count(r);
    litryn_driver_cursor c;
    litryn_driver_chunk chunk;
    size_t ready = 0;
    TRY(litryn_driver_cursor_begin(r->plans, 0, &c));
    for (; litryn_driver_cursor_chunk(&c, &chunk); litryn_driver_cursor_next(&c))
    {
        const reuse_plan *e = chunk.record;
        ready += e && e->ready && e->body->length;
    }
    if (ready)
    {
        size_t slots = 2;
        while (slots < 2 * ready)
        {
            if (slots > SIZE_MAX / 4)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            slots *= 2;
        }
        TRY(litryn_vector_reserve_exact(v, slots));
        memset(v->data, 0, slots * sizeof(size_t));
        v->length = slots;
        size_t *index = v->data;
        TRY(litryn_driver_cursor_begin(r->plans, 0, &c));
        for (size_t i = 0; i < count && litryn_driver_cursor_chunk(&c, &chunk);
             ++i, litryn_driver_cursor_next(&c))
        {
            const reuse_plan *e = chunk.record;
            if (!e || !e->ready || !e->body->length)
            {
                continue;
            }
            size_t at = (size_t)e->body->hash & (slots - 1);
            while (index[at])
            {
                at = (at + 1) & (slots - 1);
            }
            index[at] = i + 1;
        }
    }
    b->reuse_indexed[which] = true;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_reuse_notes(litryn_optimizer_builder *b)
{
    litryn_paragraph_reuse *r = b->reuse_staging;
    const litryn_paragraph_flow *f = b->request->flow;
    if (!r || !f)
    {
        return LITRYN_OK;
    }
    r->note_gap = f->note_gap;
    r->note_measure = f->note_measure;
    const litryn_vector *from[] = {&b->note_heights, &b->note_first, &b->note_joins};
    litryn_vector *to[] = {&r->note_heights, &r->note_first, &r->note_joins};
    for (size_t i = 0; i < sizeof(to) / sizeof(*to); ++i)
    {
        litryn_vector_clear(to[i]);
        TRY(litryn_vector_append(to[i], from[i]->data, from[i]->length));
    }
    return LITRYN_OK;
}

/* The bodies' lines as the last generation set them: their heights, each note's first and their
 * joins, with the same gap and measure. */
static bool same_notes(const litryn_optimizer_builder *b, const litryn_paragraph_reuse *was)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_vector *now[] = {&b->note_heights, &b->note_first, &b->note_joins};
    const litryn_vector *then[] = {&was->note_heights, &was->note_first, &was->note_joins};
    const size_t sizes[] = {sizeof(litryn_layout_unit), sizeof(size_t), 1};
    bool same = f && f->note_gap == was->note_gap && f->note_measure == was->note_measure;
    for (size_t i = 0; same && i < sizeof(now) / sizeof(*now); ++i)
    {
        same = now[i]->length == then[i]->length &&
               (!now[i]->length ||
                memcmp(now[i]->data, then[i]->data, now[i]->length * sizes[i]) == 0);
    }
    return same;
}

litryn_result litryn_optimizer_reuse_bodies(litryn_optimizer_builder *b, bool begin)
{
    if (!begin)
    {
        if (b->reuse_bodies)
        {
            b->reuse_bodies->identities = b->reuse_staging->identities;
            b->reuse_bodies->names = b->reuse_staging->names;
            litryn_paragraph_reuse_destroy(b->reuse_staging);
            b->reuse_staging = b->reuse_bodies;
            b->reuse_bodies = NULL;
        }
        return LITRYN_OK;
    }
    if (!b->reuse_staging || b->reuse_staging->saturated)
    {
        return LITRYN_OK;
    }
    /* A store of its own, its entries before the bodies' empty, so that keys are made and plans
     * found from the bodies' first paragraph on: discarded with the phase. */
    litryn_paragraph_reuse *scratch = NULL;
    TRY(litryn_paragraph_reuse_create_bounded(b->reuse_staging->allocator,
                                              b->reuse_staging->key_cap,
                                              b->reuse_staging->entry_cap, &scratch));
    scratch->identities = b->reuse_staging->identities;
    scratch->names = b->reuse_staging->names;
    scratch->identity_end = b->reuse_staging->identity_end;
    const reuse_plan *none = NULL;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < b->notes_from; ++i)
    {
        s = litryn_vector_append(&scratch->entries, &none, 1);
    }
    if (s != LITRYN_OK)
    {
        litryn_paragraph_reuse_destroy(scratch);
        return s;
    }
    b->reuse_bodies = b->reuse_staging;
    b->reuse_staging = scratch;
    return LITRYN_OK;
}

#define SWAP(T, x, y) \
    do \
    { \
        T swapped = (x); \
        (x) = (y); \
        (y) = swapped; \
    } while (0)

/* Exchanges two stores' generations: their plans, keys and index, regions, notes, the shaping
 * they followed, defaults, composition and its spacing, and last splice. */
static void swap_generation(litryn_paragraph_reuse *x, litryn_paragraph_reuse *y)
{
    SWAP(litryn_vector, x->keys, y->keys);
    SWAP(litryn_driver_sequence *, x->plans, y->plans);
    SWAP(size_t, x->key_bytes, y->key_bytes);
    SWAP(size_t, x->line_total, y->line_total);
    SWAP(bool, x->complete, y->complete);
    SWAP(litryn_paragraph_reuse_splice, x->last_splice, y->last_splice);
    SWAP(litryn_vector, x->regions, y->regions);
    SWAP(litryn_vector, x->note_heights, y->note_heights);
    SWAP(litryn_vector, x->note_first, y->note_first);
    SWAP(litryn_vector, x->note_joins, y->note_joins);
    SWAP(litryn_layout_unit, x->note_gap, y->note_gap);
    SWAP(litryn_layout_unit, x->note_measure, y->note_measure);
    SWAP(bool, x->shaped, y->shaped);
    SWAP(litryn_u64, x->generation, y->generation);
    SWAP(size_t, x->paragraphs, y->paragraphs);
    SWAP(litryn_composition_spec, x->defaults, y->defaults);
    SWAP(bool, x->had_defaults, y->had_defaults);
    SWAP(litryn_line_compose_result *, x->composition, y->composition);
    SWAP(litryn_vector, x->spacing_segments, y->spacing_segments);
    SWAP(litryn_vector, x->spacing_of, y->spacing_of);
    SWAP(litryn_vector, x->spacing_flags, y->spacing_flags);
    SWAP(litryn_vector, x->expansion_segments, y->expansion_segments);
    SWAP(litryn_vector, x->expansion_of, y->expansion_of);
}

/* One composition per story: the partner's is older. */
static void partner_release(litryn_paragraph_reuse *r)
{
    litryn_paragraph_reuse *partner = r->partner;
    if (partner && r->composition)
    {
        litryn_line_compose_destroy(partner->composition);
        partner->composition = NULL;
        spacing_release(partner);
    }
}

void litryn_optimizer_reuse_finish(litryn_optimizer_builder *b, bool success)
{
    litryn_vector_destroy(&b->reuse_from);
    litryn_vector_destroy(&b->reuse_index[0]);
    litryn_vector_destroy(&b->reuse_index[1]);
    b->reuse_indexed[0] = b->reuse_indexed[1] = false;
    litryn_vector_destroy(&b->reuse_numbers);
    litryn_vector_destroy(&b->reuse_digits);
    litryn_vector_destroy(&b->reuse_request);
    b->reuse_keep = false;
    (void)litryn_optimizer_reuse_bodies(b, false); /* Restoring the store cannot fail. */
    if (!b->reuse_staging)
    {
        return;
    }
    litryn_paragraph_reuse *r = b->request->reuse;
    litryn_paragraph_reuse *staging = b->reuse_staging;
    if (success)
    {
        const litryn_paragraph_optimizer_request *q = b->request;
        staging->last_splice =
            b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN
                ? (litryn_paragraph_reuse_splice){litryn_paragraph_reuse_generation(r),
                                                  q->local_paragraph,
                                                  q->local_count,
                                                  q->local_was,
                                                  b->splice_paragraphs[0],
                                                  b->splice_paragraphs[1],
                                                  b->splice_lines[1] - b->splice_lines[0],
                                                  b->splice_lines[2]}
                : (litryn_paragraph_reuse_splice){0};
        r->identities = staging->identities;
        r->names = staging->names;
        (void)plans_sequence(b, staging); /* Without one, the next edit is placed whole. */
        entries_release(staging);
        swap_generation(r, staging);
        /* In a transaction its first generation is kept until it settles. */
        if (r->open)
        {
            r->partner_pending |= r->composition != NULL;
        }
        else
        {
            partner_release(r);
        }
        if (r->open && !r->undo)
        {
            r->undo = staging;
            b->reuse_staging = NULL;
            return;
        }
    }
    litryn_paragraph_reuse_destroy(staging);
    b->reuse_staging = NULL;
}

void litryn_paragraph_reuse_begin(litryn_paragraph_reuse *r)
{
    if (r && !r->open)
    {
        r->open = true;
    }
}

void litryn_paragraph_reuse_settle(litryn_paragraph_reuse *r)
{
    if (!r || !r->open)
    {
        return;
    }
    litryn_paragraph_reuse_destroy(r->undo);
    r->undo = NULL;
    if (r->partner_pending)
    {
        partner_release(r);
    }
    r->partner_pending = false;
    r->open = false;
}

void litryn_paragraph_reuse_restore(litryn_paragraph_reuse *r)
{
    if (!r || !r->open)
    {
        return;
    }
    litryn_paragraph_reuse *undo = r->undo;
    if (undo)
    {
        swap_generation(r, undo);
        litryn_paragraph_reuse_destroy(undo);
        r->undo = NULL;
    }
    r->partner_pending = false;
    r->open = false;
}

#undef SWAP

/* The paragraph-local fast path's composition (PUBLISHING "The paragraph-local edit"):
 * the caller proved one range of paragraphs changed since the store's last generation
 * (request.local_edit) and the shaping kept every other one from that generation. Every other
 * paragraph's records are then that generation's, each paragraph before the range where it
 * stood; after it, placing goes on from the cursor until it carries into a paragraph the cursor
 * the last generation's placing carried into the paragraph it was, and from there every
 * paragraph stands where it stood, at its index moved by the range's growth: placement is a
 * function of the cursor and the paragraphs' own inputs alone. */
static litryn_paragraph_splice splice_refusal(const litryn_optimizer_builder *b, size_t *paragraph)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_paragraph_reuse *was = q->reuse;
    const size_t now = b->breaks.paragraph_count;
    const size_t p = q->local_paragraph;
    const size_t n = q->local_count;
    const size_t m = q->local_was;
    if (p >= now || !n || n > now - p || !m || b->reuse_was < m || p > b->reuse_was - m ||
        b->reuse_was - m != now - n || last_count(was) != b->reuse_was)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    /* Every paragraph but the range's kept its signature: every run made again lies within it,
     * or there is none when their bytes changed and their plan inputs did not (a space beside a
     * space). */
    bool kept = m == n || b->reuse_change_count != 0;
    size_t moved = 0;
    for (size_t k = 0; kept && k < b->reuse_change_count; ++k)
    {
        const litryn_edit_range *run = &b->reuse_changes[k];
        const size_t first = run->start + moved;
        kept = first >= p && first + run->length <= p + n;
        moved += run->length - (run->end - run->start);
    }
    if (!b->reuse_staging || b->reuse_staging->saturated || !b->reuse_keep || !kept)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    const litryn_paragraph_flow *f = q->flow;
    bool keeps = false;
    for (size_t i = p ? p - 1 : 0; f && i < f->keep_count && i < p + n; ++i)
    {
        keeps |= litryn_paragraph_flow_keep(f, i).with_next;
    }
    /* A flow with regions added or taken away past those both have equal (a page more or fewer):
     * the paragraphs before the range stand as they stood where they and the region after the
     * one the range starts in are equal, and every later paragraph is placed. */
    const size_t both = f && was->regions.length < f->region_count ? was->regions.length
                        : f                                        ? f->region_count
                                                                   : 0;
    const bool regions = f && (was->regions.length == f->region_count
                                   ? b->reuse_regions_from == 0
                                   : b->reuse_regions_same == both && last_at(was, p) &&
                                         last_at(was, p)->start.region + 1 < both);
    /* Without a flow no paragraph places another. With footnotes, a range of the text whose
     * bodies set the lines they did: the cursor holds the notes owed, the placement of a later
     * paragraph reads its own notes' lines, and their places are made again after the text
     * (litryn_optimizer_notes_finish). */
    if (q->line_measure_count || b->band_flow ||
        (b->notes_from != now && (p + n > b->notes_from || !same_notes(b, was))) ||
        (f &&
         (f->cell_count || f->wrap_count || f->split_count || f->span_count || f->anchor_count ||
          f->balance || f->first_line_count || f->cap_count || f->shaped || !regions || keeps)))
    {
        return LITRYN_PARAGRAPH_SPLICE_FLOW;
    }
    if (!was->complete)
    {
        return LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    *paragraph = p;
    return LITRYN_PARAGRAPH_SPLICE_TAKEN;
}

/* Paragraphs [first, end) restored from the last generation's [from, from + end - first) where
 * its plans place them, each plan staged by holding it, as a build that keyed and found each
 * would. Their lines are the generation's from *line on, which it moves past them. */
static litryn_result splice_range(litryn_optimizer_builder *b, size_t first, size_t end,
                                  size_t from, size_t *line)
{
    const litryn_paragraph_reuse *was = b->request->reuse;
    litryn_paragraph_reuse *r = b->reuse_staging;
    if (first == end)
    {
        return LITRYN_OK;
    }
    if (from > last_count(was) || end - first > last_count(was) - from ||
        r->entries.length != first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each plan staged by holding it, within the generation's bounds. */
    const size_t key_left = key_room(r);
    const size_t line_left = r->entry_cap - r->line_total;
    size_t keys = 0;
    size_t lines = 0;
    litryn_driver_cursor c;
    TRY(litryn_driver_cursor_begin(was->plans, from, &c));
    litryn_result s = litryn_vector_reserve(&r->entries, first + (end - first));
    const void *batch[64];
    for (size_t i = 0; s == LITRYN_OK && i < end - first;)
    {
        const size_t want = end - first - i < 64 ? end - first - i : 64;
        const size_t got = litryn_driver_cursor_records(&c, batch, want);
        for (size_t k = 0; s == LITRYN_OK && k < want; ++k)
        {
            reuse_plan *e = k < got ? (reuse_plan *)(void *)batch[k] : NULL;
            if (!e)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            ((reuse_plan **)r->entries.data)[r->entries.length++] = e; /* Reserved above. */
            ++e->references;
            keys += e->body->length + e->placement_length + e->digits_length;
            lines += plan_lines(e);
            r->key_bytes += e->body->length + e->placement_length + e->digits_length;
            r->line_total += e->ready ? plan_lines(e) : 0;
        }
        i += want;
    }
    if (s == LITRYN_OK && (keys > key_left || lines > line_left))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s != LITRYN_OK)
    {
        plans_release(r, first);
        return s;
    }
    reuse_plan *const *es = (reuse_plan *const *)r->entries.data + first;
    /* The result's records, as restore makes them, in one pass per paragraph. */
    litryn_paragraph_optimizer_result *out = b->result;
    TRY(result_reserve(b, lines, end - first));
    size_t automatic = litryn_hyphenation_first_candidate(&b->hyphens, first);
    for (size_t pi = first; pi < end; ++pi)
    {
        b->hyphen_base = automatic;
        b->hyphen_count = litryn_hyphenation_candidates_from(&b->hyphens, pi, automatic);
        automatic += b->hyphen_count;
        TRY(restore(b, pi, es[pi - first], NULL, es[pi - first]->identity));
        litryn_paragraph_optimizer_paragraph *loaded =
            (litryn_paragraph_optimizer_paragraph *)out->paragraphs.data + out->paragraphs.length -
            1;
        loaded->floor_reason = b->floor_reasons ? b->floor_reasons[pi] : LITRYN_PARAGRAPH_KEEP_NONE;
        loaded->floor_cause = b->floor_causes ? b->floor_causes[pi] : 0;
    }
    *line += lines;
    b->report.reuse_hits += end - first;
    b->report.reuse_kept += end - first;
    return LITRYN_OK;
}

/* The spaces of the generation's chunks: one paragraph, and its lines. */
enum
{
    WALK_PARAGRAPHS,
    WALK_LINES
};

/* The value paragraph pi hands on: the cursor the next paragraph is placed from, which is the one
 * it left, or the virtual suffix's top before a footnote body (build), with every field that
 * litryn_optimizer_same_cursor compares and the others zero, so that equal cursors are equal
 * bytes. */
static litryn_optimizer_cursor walk_cursor(const litryn_optimizer_builder *b, size_t pi,
                                           const litryn_optimizer_cursor *left)
{
    litryn_optimizer_cursor c;
    memset(&c, 0, sizeof(c));
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t next = pi + 1;
    if (next >= b->notes_from && next < b->breaks.paragraph_count &&
        (next == b->notes_from || f->note_bodies[next] != f->note_bodies[pi]))
    {
        c.region = f->region_count;
        return c;
    }
    c.region = left->region;
    c.used = left->used;
    c.area = left->area;
    c.pending = left->pending;
    c.due = left->due;
    c.row_next = left->row_next;
    if (c.row_next)
    {
        c.row_top = left->row_top;
        c.row_above = left->row_above;
        c.row_below = left->row_below;
    }
    return c;
}

/* Paragraph pi's chunk, named `name`, holding its staged plan e (none without). */
static litryn_result walk_chunk(const litryn_optimizer_builder *b, litryn_driver_build *build,
                                size_t pi, const reuse_plan *e, litryn_u64 name)
{
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    count[WALK_PARAGRAPHS] = 1;
    count[WALK_LINES] = e && e->ready ? plan_lines(e) : 0;
    const litryn_optimizer_cursor none = {0};
    const litryn_optimizer_cursor handed = walk_cursor(b, pi, e ? &e->cursor : &none);
    TRY(litryn_driver_build_chunk(build, name, count, &handed));
    return e ? litryn_driver_build_record(build, e) : LITRYN_OK;
}

static litryn_result walk_init(litryn_driver_build *build, litryn_allocator a)
{
    litryn_optimizer_cursor top;
    memset(&top, 0, sizeof(top));
    return litryn_driver_build_init_records(build, a, sizeof(top), &top, &plan_records, NULL);
}

/* The staged plans as the generation's sequence, unless the walk made it: one chunk for every
 * paragraph, holding its plan if it has one. */
static litryn_result plans_sequence(litryn_optimizer_builder *b, litryn_paragraph_reuse *r)
{
    reuse_plan *const *es = r->entries.data;
    const size_t now = b->breaks.paragraph_count;
    if (r->plans || r->entries.length != now)
    {
        return LITRYN_OK;
    }
    litryn_driver_build build;
    TRY(walk_init(&build, r->allocator));
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < now; ++i)
    {
        s = walk_chunk(b, &build, i, es[i], ++r->names);
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, &r->plans) : s;
    litryn_driver_build_destroy(&build);
    return s;
}

typedef struct walker
{
    litryn_optimizer_builder *b;
    litryn_optimizer_place_fn place;
    void *user;
    /* The paragraph the build reached, and the last generation's chunk it stands for. */
    size_t next, last_next;
    size_t automatic;
    /* Where placing reached and the automatic candidates taken there, made or not. */
    size_t placed, placed_automatic;
    /* The store's name counter before the edited range was made (walk_name). */
    litryn_u64 names_from;
    /* Under verify: the whole build `cold` makes, and whether its sequence is being compared. */
    litryn_optimizer_cold_fn cold;
    bool comparing;
} walker;

static litryn_result walk_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false;
    return LITRYN_OK;
}

/* The last generation's chunk paragraph pi of this build stands for, SIZE_MAX for none: the
 * edited range's first paragraphs stand for its first ones. */
static size_t walk_was(const litryn_optimizer_builder *b, size_t pi)
{
    const litryn_paragraph_optimizer_request *q = b->request;
    if (pi < q->local_paragraph)
    {
        return pi;
    }
    if (pi - q->local_paragraph < q->local_count)
    {
        return pi - q->local_paragraph < q->local_was ? pi : SIZE_MAX;
    }
    return pi - q->local_count + q->local_was;
}

/* The name of paragraph pi's chunk in the walk's sequence: the last generation's chunk's it stands
 * for, else the one the walk gave it (the edited range's paragraphs past those it had, named in
 * order). */
static litryn_result walk_name(const walker *w, size_t pi, litryn_u64 *name)
{
    const litryn_paragraph_optimizer_request *q = w->b->request;
    const size_t j = walk_was(w->b, pi);
    if (j == SIZE_MAX)
    {
        *name = w->names_from + 1 + (pi - q->local_paragraph - q->local_was);
        return LITRYN_OK;
    }
    litryn_driver_chunk chunk;
    TRY(litryn_driver_sequence_chunk(q->reuse->plans, j, &chunk));
    *name = chunk.identity;
    return LITRYN_OK;
}

/* Its plan's key hash, which equal plans share (walk_equal). */
static void walk_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    const reuse_plan *e = chunk->record;
    *shape = e ? e->body->hash : 0;
}

/* Whether two plans set the same lines from the same key and numbers in the same places (what
 * their placements were made from, the regions then, may differ). */
static bool plans_equal(const litryn_optimizer_builder *b, const reuse_plan *x, const reuse_plan *y)
{
    if (!x || !y || x->ready != y->ready || x->floor != y->floor || x->cut.line != y->cut.line ||
        x->cut.region != y->cut.region || x->digits_length != y->digits_length ||
        memcmp(plan_digits(x), plan_digits(y), x->digits_length) ||
        !litryn_optimizer_same_cursor(&x->start, &y->start) ||
        !litryn_optimizer_same_cursor(&x->cursor, &y->cursor) ||
        x->body->length != y->body->length || memcmp(plan_key(x), plan_key(y), x->body->length))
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
        const reuse_line *l = plan_line(x, i);
        if (!same_line(b, &l->value, &l->expansion, &l->tracking, plan_line(y, i)))
        {
            return false;
        }
    }
    return true;
}

/* While the walk runs, a made plan stands for the last one only when it is that plan, held again:
 * the lines this build's result shows carry its lines' origins. Compared with the cold sequence,
 * whose plans are other makings, one that sets the same lines in the same places. */
static litryn_result walk_equal(void *user, const litryn_driver_chunk *made,
                                const litryn_driver_chunk *candidate, bool *equal)
{
    const walker *w = user;
    *equal =
        made->record == candidate->record || (w->comparing && made->record && candidate->record &&
                                              plans_equal(w->b, made->record, candidate->record));
    return LITRYN_OK;
}

/* The oracle of a walk under verify: the request built whole in a store of its own, its plans as a
 * sequence named as the walk named its chunks. */
static litryn_result walk_cold(void *user, litryn_allocator a, litryn_driver_sequence **cold)
{
    walker *w = user;
    const litryn_paragraph_reuse *was = w->b->request->reuse;
    const size_t now = w->b->breaks.paragraph_count;
    *cold = NULL;
    w->comparing = true;
    litryn_paragraph_reuse *store = NULL;
    TRY(litryn_paragraph_reuse_create_bounded(a, was->key_cap, was->entry_cap, &store));
    litryn_result s = w->cold(w->user, store);
    if (s == LITRYN_OK && (!store->plans || litryn_driver_sequence_count(store->plans) != now))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_driver_build build;
    const bool built = s == LITRYN_OK && (s = walk_init(&build, a)) == LITRYN_OK;
    litryn_driver_cursor c;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(store->plans, 0, &c) : s;
    for (size_t pi = 0; s == LITRYN_OK && pi < now; ++pi, litryn_driver_cursor_next(&c))
    {
        litryn_driver_chunk chunk;
        litryn_u64 name = 0;
        litryn_driver_cursor_chunk(&c, &chunk);
        s = walk_name(w, pi, &name);
        s = s == LITRYN_OK ? litryn_driver_build_chunk(&build, name, chunk.count, chunk.prefix) : s;
        s = s == LITRYN_OK && chunk.record ? litryn_driver_build_record(&build, chunk.record) : s;
    }
    s = s == LITRYN_OK ? litryn_driver_build_commit(&build, cold) : s;
    if (built)
    {
        litryn_driver_build_destroy(&build);
    }
    litryn_paragraph_reuse_destroy(store);
    return s;
}

/* The driver's make: the last generation's paragraphs from w->last_next to `at` taken where they
 * stood (splice_range), then paragraphs placed from the cursor handed into `at`
 * until a keep group starts past the edited range (a chunk the change named) or past `at`. */
static litryn_result walk_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    walker *w = user;
    litryn_optimizer_builder *b = w->b;
    const litryn_paragraph_optimizer_request *q = b->request;
    const size_t now = b->breaks.paragraph_count;
    const size_t p0 = bases[WALK_PARAGRAPHS];
    *made = false;
    if ((why & LITRYN_DRIVER_VERIFY) || at < w->last_next || p0 != w->next + (at - w->last_next) ||
        p0 >= now || ((why & LITRYN_DRIVER_NAMED) && at != q->local_paragraph))
    {
        return LITRYN_OK;
    }
    size_t line = b->result->lines.length;
    TRY(splice_range(b, w->next, p0, w->last_next, &line));
    w->placed = p0;
    w->placed_automatic = litryn_hyphenation_first_candidate(&b->hyphens, p0);
    memcpy(&b->cursor, prefix, sizeof(b->cursor));
    if (why & LITRYN_DRIVER_NAMED)
    {
        w->names_from = b->reuse_staging->names;
    }
    size_t stop = (why & LITRYN_DRIVER_NAMED) ? p0 + q->local_count : p0 + 1;
    stop = b->splice_to_end || stop > now ? now : stop;
    size_t reached = 0;
    TRY(w->place(w->user, p0, litryn_hyphenation_first_candidate(&b->hyphens, p0), stop, &reached,
                 &w->automatic));
    w->placed = reached;
    w->placed_automatic = w->automatic;
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || reached < stop ||
        reached < q->local_paragraph + q->local_count)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_reuse *was = q->reuse;
    for (size_t pi = p0; pi < reached; ++pi)
    {
        const reuse_plan *e = plan_at(b->reuse_staging, pi);
        if (!e || !e->ready)
        {
            return LITRYN_OK;
        }
        const size_t j = walk_was(b, pi);
        litryn_driver_chunk chunk = {0};
        if (j != SIZE_MAX)
        {
            TRY(litryn_driver_sequence_chunk(was->plans, j, &chunk));
        }
        TRY(walk_chunk(b, build, pi, e,
                       j != SIZE_MAX ? chunk.identity : ++b->reuse_staging->names));
    }
    *end = reached - q->local_count + q->local_was;
    w->next = reached;
    w->last_next = *end;
    *made = true;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_walk(litryn_optimizer_builder *b, litryn_optimizer_place_fn place,
                                    litryn_optimizer_cold_fn cold, void *user, size_t *from,
                                    size_t *automatic, bool *walked)
{
    *walked = false;
    *from = 0;
    *automatic = 0;
    b->splice = LITRYN_PARAGRAPH_SPLICE_NONE;
    const litryn_paragraph_optimizer_request *q = b->request;
    const litryn_paragraph_reuse *was = q->reuse;
    if (!q->local_edit || !was)
    {
        return LITRYN_OK;
    }
    size_t p = SIZE_MAX;
    b->splice = splice_refusal(b, &p);
    if (b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && !was->plans)
    {
        b->splice = LITRYN_PARAGRAPH_SPLICE_STORE;
    }
    if (b->splice != LITRYN_PARAGRAPH_SPLICE_TAKEN)
    {
        return LITRYN_OK;
    }
    const size_t now = b->breaks.paragraph_count;
    const size_t count = litryn_driver_sequence_count(was->plans);
    if (count != b->reuse_was || p + q->local_was > count)
    {
        b->splice = LITRYN_PARAGRAPH_SPLICE_STORE;
        return LITRYN_OK;
    }
    /* Room for as many lines and paragraphs as the last generation's (the result's vectors grow
     * by doubling past them), so the paragraphs taken after the range move none before it. */
    TRY(result_reserve(b, was->line_total, count));
    b->splice_to_end = q->flow && was->regions.length != q->flow->region_count;
    litryn_vector names;
    TRY(litryn_vector_init(&names, b->result->allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    litryn_result s = litryn_vector_reserve_exact(&names, q->local_was);
    for (size_t k = 0; s == LITRYN_OK && k < q->local_was; ++k)
    {
        litryn_driver_chunk chunk;
        s = litryn_driver_sequence_chunk(was->plans, p + k, &chunk);
        s = s == LITRYN_OK ? litryn_vector_append(&names, &chunk.identity, 1) : s;
    }
    walker w = {.b = b, .place = place, .user = user, .cold = cold};
    b->walking = true;
    const litryn_driver_change change = {.identities = names.data, .count = names.length};
    const litryn_driver_stage stage = {.user = &w,
                                       .read = walk_read,
                                       .make = walk_make,
                                       .shape = walk_shape,
                                       .equal = walk_equal,
                                       .verify = q->reuse_verify,
                                       .cold = walk_cold};
    litryn_driver_report report = {0};
    litryn_driver_sequence *out = NULL;
    s = s == LITRYN_OK ? litryn_driver_walk(b->reuse_staging->allocator, was->plans, &change,
                                            &stage, &report, &out)
                       : s;
    litryn_vector_destroy(&names);
    b->walking = false;
    if (s != LITRYN_OK || report.outcome != LITRYN_DRIVER_TAKEN ||
        b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        /* Placing goes on from where it reached, every later paragraph placed. */
        litryn_driver_sequence_drop(out);
        b->splice = LITRYN_PARAGRAPH_SPLICE_PLACEMENT;
        *from = w.placed;
        *automatic = w.placed_automatic;
        return s;
    }
    /* The paragraphs after the last one placed stand where they stood. */
    size_t line = b->result->lines.length;
    s = splice_range(b, w.next, now, w.last_next, &line);
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(out);
        return s;
    }
    /* The lines before the edited range, through the paragraphs placed from it, and those the last
     * generation's paragraphs it replaced had. */
    litryn_driver_chunk at[3];
    s = litryn_driver_sequence_chunk(out, p, &at[0]);
    s = s == LITRYN_OK ? litryn_driver_sequence_chunk(out, w.next - 1, &at[1]) : s;
    s = s == LITRYN_OK ? litryn_driver_sequence_chunk(was->plans, p, &at[2]) : s;
    size_t before = 0;
    if (s == LITRYN_OK && w.last_next < count)
    {
        litryn_driver_chunk past;
        s = litryn_driver_sequence_chunk(was->plans, w.last_next, &past);
        before = past.base[WALK_LINES];
    }
    else if (s == LITRYN_OK)
    {
        size_t totals[LITRYN_DRIVER_SPACES];
        litryn_driver_sequence_totals(was->plans, totals);
        before = totals[WALK_LINES];
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_sequence_drop(out);
        return s;
    }
    b->splice_lines[0] = at[0].base[WALK_LINES];
    b->splice_lines[1] = at[1].base[WALK_LINES] + at[1].count[WALK_LINES];
    b->splice_lines[2] = before - at[2].base[WALK_LINES];
    b->splice_paragraphs[0] = w.next - p;
    b->splice_paragraphs[1] = w.last_next - p;
    if (w.next < now)
    {
        b->cursor = plan_at(b->reuse_staging, now - 1)->cursor;
    }
    if (b->notes_from < now)
    {
        /* The cursor the text's last line left, which the bodies' carries go on from. */
        b->text_end = plan_at(b->reuse_staging, b->notes_from - 1)->cursor;
    }
    b->reuse_staging->plans = out;
    b->splice = LITRYN_PARAGRAPH_SPLICE_TAKEN;
    *automatic = w.next < now ? b->hyphens.candidate_count : w.automatic;
    *walked = true;
    return LITRYN_OK;
}

static const reuse_plan *last_plan(const litryn_optimizer_builder *b, size_t plan)
{
    const litryn_paragraph_reuse *r = b->request->reuse;
    const reuse_plan *e = r && !r->saturated && plan < last_count(r) ? last_at(r, plan) : NULL;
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
    const reuse_line *l = plan_line(e, j);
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
    const litryn_paragraph_reuse *r = b->request->reuse;
    if (!r || r->saturated)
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
    if (b->reuse_keep && pi < b->reuse_from.length)
    {
        const size_t from = ((const size_t *)b->reuse_from.data)[pi];
        if (from != SIZE_MAX)
        {
            first = last = from;
        }
        else
        {
            /* Made again by the edit: its place in the run the edit replaced, the paragraphs the
             * run's first and last were matched to from its ends. */
            const litryn_edit_range *changes = b->reuse_changes;
            size_t now = 0; /* This generation's paragraph at the last one's change start. */
            size_t was = 0;
            first = last = SIZE_MAX;
            for (size_t i = 0; i < b->reuse_change_count; ++i)
            {
                const litryn_edit_range *c = &changes[i];
                now += c->start - was;
                if (pi < now)
                {
                    break;
                }
                if (pi < now + c->length && c->end > c->start)
                {
                    const size_t o = pi - now;
                    first = c->start + (o < c->end - c->start ? o : c->end - c->start - 1);
                    const size_t back = c->length - 1 - o;
                    last = back < c->end - c->start ? c->end - 1 - back : c->start;
                    break;
                }
                now += c->length;
                was = c->end;
            }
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
                      const litryn_paragraph_tracking_line *t, const reuse_line *was)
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
    litryn_paragraph_optimizer_line *lines =
        (litryn_paragraph_optimizer_line *)b->result->lines.data + p->first_line;
    const size_t count = p->line_count;
    const litryn_paragraph_expansion_line *xs =
        b->request->expansion_policy
            ? (const litryn_paragraph_expansion_line *)b->result->expansion_lines.data +
                  p->first_line
            : NULL;
    const litryn_paragraph_tracking_line *ts =
        b->request->tracking_policy
            ? (const litryn_paragraph_tracking_line *)b->result->tracking_lines.data + p->first_line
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
            held = may_hold(b, b->request->reuse, checked, pi, from->origins);
        }
        for (size_t k = 0; k < run; ++k)
        {
            ++b->report.counted.compared;
            if (same_line(b, &lines[i + k], xs ? &xs[i + k] : NULL, ts ? &ts[i + k] : NULL,
                          plan_line(from, j + k)))
            {
                const litryn_line_origin o = plan_origin(from, j + k);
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
    for (size_t k = 0; k < b->reuse_change_count; ++k)
    {
        const litryn_edit_range *c = &b->reuse_changes[k];
        if (i < c->start)
        {
            break;
        }
        if (i < c->end)
        {
            return false; /* A run made it again: no paragraph owns it. */
        }
    }
    return pi >= b->reuse_from.length || ((const size_t *)b->reuse_from.data)[pi] != i;
}

/* Whether paragraph pi holds origins `o` of plan i of `in`: its store's last generation's, owned
 * by no other paragraph of this build and held by none of its paragraphs yet. A plan the partner
 * made is no plan of this store's (its runs are the partner's). */
static bool may_hold(litryn_optimizer_builder *b, const litryn_paragraph_reuse *in, size_t i,
                     size_t pi, reuse_origins *o)
{
    const litryn_paragraph_reuse *r = b->request->reuse;
    if (!o || in != r || owned_apart(b, i, pi) || o->held == r->builds)
    {
        return false;
    }
    o->held = r->builds;
    return true;
}

/* Plan `made` of paragraph pi, just restored from plan x (at i in `in`): x's origins where it
 * shows x's identity and may hold them, else a making of its own whose lines are known as x's
 * (kept_making). */
static litryn_result take_origins(litryn_optimizer_builder *b, reuse_plan *made,
                                  const reuse_plan *x, const litryn_paragraph_reuse *in, size_t i,
                                  size_t pi)
{
    if (!x->origins)
    {
        return LITRYN_OK;
    }
    /* An origin names its line's records: a plan shown under another identity, its numbers'
     * digits not x's, sets other glyphs on the same lines. */
    if (made->identity == x->identity && may_hold(b, in, i, pi, x->origins))
    {
        made->origins = x->origins;
        ++made->origins->references;
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
        b->result->paragraphs.length - 1;
    litryn_paragraph_optimizer_line *lines =
        (litryn_paragraph_optimizer_line *)b->result->lines.data + p->first_line;
    for (size_t k = 0; k < p->line_count; ++k)
    {
        const litryn_line_origin o = lines[k].origin;
        lines[k].origin = (litryn_line_origin){
            .kept_making = o.making, .kept_index = o.index, .kept_lines = o.lines};
    }
    TRY(make_origins(b, lines, p->line_count));
    return origins_save(b, made, lines, p->line_count);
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
    litryn_paragraph_reuse *r = b->reuse_staging;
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
    /* Held by this build's paragraph. */
    o->held = b->request->reuse->builds;
    origins_release(e->origins);
    e->origins = o;
    return LITRYN_OK;
}
