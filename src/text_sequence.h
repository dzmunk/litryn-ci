#ifndef LITRYN_TEXT_SEQUENCE_H
#define LITRYN_TEXT_SEQUENCE_H

#include "edit_map.h"
#include "text_paragraph.h"

/* A text's chunks in order, each with the owners, Texts, contexts and source positions of its
 * records: persistent blocks of immutable parts (blocks.h), so that a text made from another by an
 * edit holds the parts the edit did not touch, and no number in them names where they stand. A
 * chunk's place, the bytes, items, mappings, occurrences and contexts before it and the source
 * position it counts from, is the sum of the chunks before it. */

/* Where a chunk's numbers count from: a position of the document, and how many occurrences and
 * contexts were made, and how many nodes holding calls (litryn_text_nodes.called) given, before the
 * last cut at or before it (litryn_text_build_cut). */
typedef struct litryn_text_base
{
    size_t source, occurrence, context, called;
} litryn_text_base;

/* One chunk (a hold of it) with its suppliers, their numbers from its base: an origin by its
 * offset, modular, where the supplier has a position (litryn_text_supplier_positioned); an
 * occurrence or context as a number of the part's (LITRYN_TEXT_NUMBER_SCOPE). */
typedef struct litryn_text_part
{
    litryn_allocator allocator;
    size_t references;
    const litryn_text_chunk *chunk;
    size_t supplier_count; /* The chunk's. */
    /* From the base's position, the least position of a non-empty origin (SIZE_MAX: none), the
     * greatest end of any or of the marker, and the marker of a paragraph the caret stands in with
     * nothing written there (SIZE_MAX: none). */
    size_t start, end, marker;
    unsigned flags; /* litryn_text_part_flags. */
    /* The paragraph that begins in the chunk (record NULL: none, the text's last chunk or one that
     * goes on with the paragraph before it), its context and its identity's occurrence numbers as
     * the suppliers', its marker, where it is placed, from the base's position, and its records
     * from the chunk's first, those in this chunk. The part owns the record and its strings, and
     * holds its block (paragraph_defaults). */
    litryn_text_paragraph paragraph;
    litryn_typography_records *blocks; /* What the block is held in; NULL for none. */
    /* Its inline objects, one per OBJECT item in order, with what they name: the part's own. */
    const litryn_text_object *objects;
    size_t object_count;
    size_t bytes; /* What it takes, all of these with it. */
    litryn_text_supplier suppliers[];
} litryn_text_part;

enum litryn_text_part_flags
{
    /* Its records' extents are not known (litryn_text_chunk.reaches): no edit moves it. */
    LITRYN_TEXT_PART_OPAQUE = 1u,
    /* A supplier names an occurrence or context made before the base's cut, neither the scope's
     * nor open round the part: it stands only where those did not move. */
    LITRYN_TEXT_PART_BOUND = 2u,
    LITRYN_TEXT_PART_POSITIONED = 4u, /* It has a position of its own, which is its base's. */
    LITRYN_TEXT_PART_WRITTEN = 8u,    /* A non-empty origin of the document. */
    /* Of its place in the sequence: the next chunk's position is before this one's (the notes'
     * bodies after the text), or this one's extent reaches past it (a note's body around another
     * note). */
    LITRYN_TEXT_PART_TURNS = 16u,
    LITRYN_TEXT_PART_REACHES = 32u,
    /* Its paragraph has a place of its own in the document: its marker's. */
    LITRYN_TEXT_PART_PLACED = 64u,
    LITRYN_TEXT_PART_OBJECT = 128u,    /* Its paragraph is an object's. */
    LITRYN_TEXT_PART_INLINE = 256u,    /* It has inline objects. */
    LITRYN_TEXT_PART_MALFORMED = 512u, /* Its chunk's malformed. */
    LITRYN_TEXT_PART_SOFT = 1024u,     /* Its chunk's soft_hyphen. */
    /* It is or holds an object that stands apart from its lines (text_object_place.h); one with a
     * text wrap; a margin note; and a margin note with a wrap. */
    LITRYN_TEXT_PART_APART = 2048u,
    LITRYN_TEXT_PART_WRAPS = 4096u,
    LITRYN_TEXT_PART_MARGINAL = 8192u,
    LITRYN_TEXT_PART_MARGIN_WRAP = 16384u,
    /* Some number of it names what is open round it (LITRYN_TEXT_NUMBER_LEVEL). */
    LITRYN_TEXT_PART_OUTER = 32768u,
    LITRYN_TEXT_PART_DIGITS = 65536u, /* Its chunk has digits (litryn_text_chunk.digits). */
    /* The paragraph beginning in it hyphenates across a spread (LANGUAGE §6). */
    LITRYN_TEXT_PART_SPREADS = 131072u,
    LITRYN_TEXT_PART_GOES_ON = 262144u, /* Its chunk's goes_on, */
    LITRYN_TEXT_PART_PARTED = 524288u,  /* and parted. */
    /* It is or holds an object whose width is a share of its text's measure. */
    LITRYN_TEXT_PART_SHARES = 1048576u
};

/* An occurrence of the text's content as its nodes hold it, its parent and its context numbers as
 * a part's. */
typedef struct litryn_text_node
{
    litryn_authored_handle authored; /* Null for a generated one. */
    litryn_u32 other;                /* Its maker's: which of the others it is. */
    litryn_u32 level;                /* In how many it stands: the text's own in none. */
    size_t parent, context;
} litryn_text_node;

/* What the calls a text shows have (content_calls.h), counted through it: the calls, their
 * placements, the declarations and the inputs, each named by its number; the problems found as they
 * were answered, the calls that stand for one, and the bytes all of them name. */
typedef enum litryn_text_called
{
    LITRYN_TEXT_CALLS,
    LITRYN_TEXT_COMPONENTS,
    LITRYN_TEXT_FORWARDS,
    LITRYN_TEXT_FIELDS,
    LITRYN_TEXT_NAMED, /* Those before it are. */
    LITRYN_TEXT_ISSUES = LITRYN_TEXT_NAMED,
    LITRYN_TEXT_PROBLEMS,
    LITRYN_TEXT_CALL_BYTES,
    LITRYN_TEXT_CALLED /* So many kinds. */
} litryn_text_called;

/* The occurrences made between two cuts (litryn_text_build_cut), in order, held by the last chunk
 * before the second, their numbers from that chunk's base. What else they are is their maker's
 * (content_occurrences.h), kept in the same allocation. Immutable once the text is made, and
 * counted. */
typedef struct litryn_text_nodes
{
    litryn_allocator allocator;
    size_t references, count;
    size_t bytes; /* What it takes, aligned as max_align_t. */
    const void *others;
    size_t called[LITRYN_TEXT_CALLED]; /* What of the calls met there the others hold, */
    size_t position;                   /* whose positions count from the base's and this. */
    litryn_u32 level;                  /* The least of the nodes'. */
    bool bound;                        /* As LITRYN_TEXT_PART_BOUND. */
    litryn_text_node nodes[];
} litryn_text_nodes;

/* An occurrence's or context's number as a part at some base holds it, so that it is right
 * wherever the part stands: made since the base's cut, its offset from the base; of the scope
 * enclosing every item, itself past LITRYN_TEXT_NUMBER_SCOPE; and between the two, the occurrence
 * open round the part at some level where the cut was made, or that one's context, the level past
 * LITRYN_TEXT_NUMBER_LEVEL. Any other is bound to its place and is itself, as the scope's.
 * SIZE_MAX: none. */
#define LITRYN_TEXT_NUMBER_SCOPE (SIZE_MAX / 2 + 1)
#define LITRYN_TEXT_NUMBER_LEVEL (LITRYN_TEXT_NUMBER_SCOPE + LITRYN_TEXT_NUMBER_SCOPE / 2)

static inline bool litryn_text_number_outer(size_t number)
{
    return number >= LITRYN_TEXT_NUMBER_LEVEL && number != SIZE_MAX;
}

/* The text's number for one that is not outer, of a part at base `from`. */
static inline size_t litryn_text_number(size_t number, size_t from)
{
    return number < LITRYN_TEXT_NUMBER_SCOPE ? from + number
           : number == SIZE_MAX              ? number
                                             : number - LITRYN_TEXT_NUMBER_SCOPE;
}

/* An occurrence with its context, both the text's numbers. */
typedef struct litryn_text_level
{
    size_t occurrence, context;
} litryn_text_level;

/* What a part's numbers are made from: its base, what the scope enclosing every item holds, and
 * those open inside it where the base's cut was made, the one at level k + 1 the k-th. `bound` and
 * `outer` are set where a number made was so. */
typedef struct litryn_text_numbering
{
    litryn_text_base from, scope;
    const litryn_text_level *open;
    size_t open_count;
    bool bound, outer;
} litryn_text_numbering;

size_t litryn_text_number_occurrence(litryn_text_numbering *, size_t occurrence);
size_t litryn_text_number_context(litryn_text_numbering *, size_t context);

/* A hold of nodes given up; NULL: nothing. */
void litryn_text_nodes_drop(const litryn_text_nodes *);
/* Whether they hold anything of a call; NULL: no. */
bool litryn_text_nodes_called(const litryn_text_nodes *);

typedef struct litryn_text_sequence litryn_text_sequence;
typedef struct litryn_text_build litryn_text_build;
struct litryn_text_notes; /* text_notes.h */

/* Chunk `index` where it stands: the first of each kind of record it holds, and its base. */
typedef struct litryn_text_place
{
    const litryn_text_sequence *of; /* Of a build, its chunks but those that wait. */
    const litryn_text_build *build; /* NULL of a sequence that is made. */
    const litryn_text_part *part;
    const litryn_text_chunk *chunk; /* part's. */
    size_t index, logical, item, mapping;
    /* The paragraph whose text it holds; of the text's last chunk, which holds none's, how many
     * there are. */
    size_t paragraph;
    litryn_text_base base;
} litryn_text_place;

/* What was open round the chunk at `p` where its base's cut was made, by its level, one or more:
 * its node, one of *nodes, whose numbers are read at *at; NULL for none. The index's depth. */
const litryn_text_node *litryn_text_place_opener(const litryn_text_place *p, size_t level,
                                                 const litryn_text_nodes **nodes,
                                                 litryn_text_place *at);
/* Test hook: every one the numbers of the part at `p` name, and those above it: levels 1 to the
 * deepest of them as litryn_text_level, *levels cleared first. */
litryn_result litryn_text_place_levels(const litryn_text_place *p, litryn_vector *levels);

/* What an outer number names round the chunk at `p`, both the text's numbers. The index's depth. */
litryn_text_level litryn_text_place_outer(const litryn_text_place *p, size_t number);

/* The text's number for one of the part's or its nodes' at `p`, an occurrence's or a context's: of
 * most, their offset from its base. */
static inline size_t litryn_text_place_occurrence_of(const litryn_text_place *p, size_t number)
{
    return litryn_text_number_outer(number) ? litryn_text_place_outer(p, number).occurrence
                                            : litryn_text_number(number, p->base.occurrence);
}

static inline size_t litryn_text_place_context_of(const litryn_text_place *p, size_t number)
{
    return litryn_text_number_outer(number) ? litryn_text_place_outer(p, number).context
                                            : litryn_text_number(number, p->base.context);
}

/* Supplier k of the chunk at `p` with every number the text's. */
static inline litryn_text_supplier litryn_text_place_supplier(const litryn_text_place *p, size_t k)
{
    litryn_text_supplier s = p->part->suppliers[k];
    s.owner.occurrence = litryn_text_place_occurrence_of(p, s.owner.occurrence);
    s.context = litryn_text_place_context_of(p, s.context);
    /* Modular: exact either way. */
    s.origin_base += litryn_text_supplier_positioned(&s) ? p->base.source : 0;
    return s;
}

/* A supplier's context alone. */
static inline size_t litryn_text_place_context(const litryn_text_place *p, size_t k)
{
    return litryn_text_place_context_of(p, p->part->suppliers[k].context);
}

/* The paragraph beginning in the chunk at `p`, what that holds of it, every number the text's. */
static inline litryn_text_paragraph litryn_text_place_begun(const litryn_text_place *p)
{
    litryn_text_paragraph q = p->part->paragraph;
    q.identity.occurrence = litryn_text_place_occurrence_of(p, q.identity.occurrence);
    q.context = litryn_text_place_context_of(p, q.context);
    q.logical_start += p->logical;
    q.first_item += p->item;
    q.first_mapping += p->mapping;
    /* Modular: exact either way. */
    q.marker_origin.start += p->part->flags & LITRYN_TEXT_PART_PLACED ? p->base.source : 0;
    return q;
}

/* The paragraph whose text the chunk at `p` holds, one in several. The index's depth. */
litryn_text_paragraph litryn_text_place_parted(const litryn_text_place *p);

/* The paragraph whose text the chunk at `p` holds (that of its text's last chunk has no record),
 * every number the text's. */
static inline litryn_text_paragraph litryn_text_place_paragraph(const litryn_text_place *p)
{
    return p->part->flags & (LITRYN_TEXT_PART_GOES_ON | LITRYN_TEXT_PART_PARTED)
               ? litryn_text_place_parted(p)
               : litryn_text_place_begun(p);
}

/* A chunk's part, its counts, and how far past its base the next chunk's is: the source position
 * modular, as positions turn back where the notes' bodies begin. What a cursor steps over; readers
 * have the place. */
typedef struct litryn_text_entry
{
    const litryn_text_part *part;
    size_t bytes, items, mappings;
    litryn_text_base advance;
    /* The occurrences between its base and the next one's; NULL for none. */
    const litryn_text_nodes *nodes;
} litryn_text_entry;

/* A reader's place in a sequence, zero before its first read: reading the same chunk or one a few
 * away costs a constant, any other the index's depth. It borrows the sequence. */
typedef struct litryn_text_cursor
{
    litryn_text_place at;
    const litryn_text_entry *run; /* The entries lying together with it, */
    size_t first, end;            /* chunks [first, end). */
    bool parted; /* Some paragraph has several chunks: without one the i-th has chunk i. */
    /* What outer number `round` named last (litryn_text_cursor_outer), 0 for none, at chunk
     * `round_at`. */
    size_t round, round_at;
    litryn_text_level outer;
} litryn_text_cursor;

/* The cursor brought to chunk `i`, less than the count, or to the chunk holding item or mapping
 * `i` (the last chunk, past them all). */
const litryn_text_place *litryn_text_cursor_seek(litryn_text_cursor *, const litryn_text_sequence *,
                                                 size_t i);
/* To the chunk paragraph `i` begins in, for their count the text's last. */
const litryn_text_place *litryn_text_cursor_seek_paragraph(litryn_text_cursor *,
                                                           const litryn_text_sequence *, size_t i);
const litryn_text_place *litryn_text_cursor_seek_item(litryn_text_cursor *,
                                                      const litryn_text_sequence *, size_t i);
const litryn_text_place *litryn_text_cursor_seek_mapping(litryn_text_cursor *,
                                                         const litryn_text_sequence *, size_t i);
/* To the first chunk ending past logical byte `at`, or with `reaching` at or past it; the last
 * chunk where none does. */
const litryn_text_place *litryn_text_cursor_seek_byte(litryn_text_cursor *,
                                                      const litryn_text_sequence *, size_t at,
                                                      bool reaching);

/* The entry of the chunk the cursor was brought to. */
static inline const litryn_text_entry *litryn_text_cursor_entry(const litryn_text_cursor *c)
{
    return &c->run[c->at.index - c->first];
}

/* What an outer number names round the cursor's chunk (litryn_text_place_outer), found once for all
 * that reads it there and in those after it. */
litryn_text_level litryn_text_cursor_outer(litryn_text_cursor *, size_t number);

/* The cursor from its chunk to the next one lying beside it (index + 1 below `end`). */
static inline void litryn_text_cursor_step(litryn_text_cursor *c)
{
    const litryn_text_entry *e = litryn_text_cursor_entry(c);
    c->at.logical += e->bytes;
    c->at.item += e->items;
    c->at.mapping += e->mappings;
    c->at.base.source += e->advance.source;
    c->at.base.occurrence += e->advance.occurrence;
    c->at.base.context += e->advance.context;
    c->at.base.called += e->advance.called;
    c->at.part = e[1].part;
    c->at.chunk = c->at.part->chunk;
    c->at.paragraph += !(c->at.part->flags & LITRYN_TEXT_PART_GOES_ON);
    ++c->at.index;
}

/* A zero cursor has no place. Read a record directly only where the
 * cursor holds that part on the requested sequence. */
static inline const litryn_text_place *litryn_text_place_at(litryn_text_cursor *c,
                                                            const litryn_text_sequence *s, size_t i)
{
    if (c->at.of == s && c->at.part)
    {
        if (c->at.index == i)
        {
            return &c->at;
        }
        if (c->at.index + 1 == i && i < c->end)
        {
            litryn_text_cursor_step(c);
            return &c->at;
        }
    }
    return litryn_text_cursor_seek(c, s, i);
}

static inline const litryn_text_place *
litryn_text_place_of_paragraph(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->at.of == s && c->at.part && !c->parted ? litryn_text_place_at(c, s, i)
                                                     : litryn_text_cursor_seek_paragraph(c, s, i);
}

static inline const litryn_text_place *
litryn_text_place_of_item(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->at.of == s && c->at.chunk && i - c->at.item < c->at.chunk->item_count
               ? &c->at
               : litryn_text_cursor_seek_item(c, s, i);
}

static inline const litryn_text_place *
litryn_text_place_of_mapping(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->at.of == s && c->at.chunk && i - c->at.mapping < c->at.chunk->mapping_count
               ? &c->at
               : litryn_text_cursor_seek_mapping(c, s, i);
}

/* The bytes [at, at + length) of the text, the cursor brought to the chunk holding them; NULL where
 * no one chunk does. */
static inline const unsigned char *litryn_text_sequence_text(const litryn_text_sequence *s,
                                                             litryn_text_cursor *c, size_t at,
                                                             size_t length)
{
    if (!s)
    {
        return NULL;
    }
    const litryn_text_place *p = &c->at;
    if (p->of != s || !p->chunk || at - p->logical > p->chunk->byte_count ||
        length > p->chunk->byte_count - (at - p->logical))
    {
        p = litryn_text_cursor_seek_byte(c, s, at, !length);
        if (at < p->logical || at - p->logical > p->chunk->byte_count ||
            length > p->chunk->byte_count - (at - p->logical))
        {
            return NULL;
        }
    }
    return p->chunk->bytes + (at - p->logical);
}

/* The bytes of the text from `at` on that lie together, `length` of them at most, *held how many:
 * none past its end. The cursor is brought to the chunk holding them. */
static inline const unsigned char *litryn_text_sequence_piece(const litryn_text_sequence *s,
                                                              litryn_text_cursor *c, size_t at,
                                                              size_t length, size_t *held)
{
    const litryn_text_place *p = &c->at;
    if (p->of != s || !p->chunk || at - p->logical >= p->chunk->byte_count)
    {
        p = litryn_text_cursor_seek_byte(c, s, at, false);
    }
    const size_t from = at - p->logical;
    const size_t left = from < p->chunk->byte_count ? p->chunk->byte_count - from : 0;
    *held = length < left ? length : left;
    return p->chunk->bytes + (left ? from : 0);
}

/* And those of [from, at) that lie together before `at`. Within a paragraph a chunk ends beside a
 * space (litryn_text_flow_part): what stands past it on either side joins nothing. */
const unsigned char *litryn_text_sequence_before(const litryn_text_sequence *, litryn_text_cursor *,
                                                 size_t from, size_t at, size_t *held);

/* The `length` bytes of the text from `at` on, which it has, put in `out` from the chunks they lie
 * in; and after what a vector of bytes holds, LITRYN_ERROR_INVALID_ARGUMENT where it has them not.
 */
void litryn_text_sequence_copy(const litryn_text_sequence *, litryn_text_cursor *, size_t at,
                               size_t length, unsigned char *out);
litryn_result litryn_text_sequence_append(const litryn_text_sequence *, litryn_text_cursor *,
                                          size_t at, size_t length, litryn_vector *out);
/* litryn_text_sequence_text's bytes: in place, or together in `held` where they lie in more than
 * one chunk; NULL past the text. */
litryn_result litryn_text_sequence_read(const litryn_text_sequence *, litryn_text_cursor *,
                                        size_t at, size_t length, litryn_vector *held,
                                        const unsigned char **out);
/* The same for [start, end), with what stands beside it in [*from, *to), as far as a shaper reads
 * it (TYPESETTING "A run's context"): the bytes given are then those of [*from, *to). */
litryn_result litryn_text_sequence_around(const litryn_text_sequence *, litryn_text_cursor *,
                                          size_t start, size_t end, size_t *from, size_t *to,
                                          litryn_vector *held, const unsigned char **out);
/* Whether `length` bytes of the text from `at` on are those of `bytes`. */
bool litryn_text_sequence_is(const litryn_text_sequence *, litryn_text_cursor *, size_t at,
                             const unsigned char *bytes, size_t length);

/* Whether `length` bytes of the one text from `at` on are those of the other from `to` on, however
 * their chunks cut them. A digit read where the text is shown (litryn_text_digits) is a 0. */
bool litryn_text_sequence_bytes_same(const litryn_text_sequence *a, litryn_text_cursor *ca,
                                     size_t at, const litryn_text_sequence *b,
                                     litryn_text_cursor *cb, size_t to, size_t length);

/* Whose labels a text's digits are read from (litryn_text_digits): something immutable that counts
 * its holders. */
typedef struct litryn_text_labels
{
    const void *of; /* NULL: no text of it has such digits. */
    void (*hold)(const void *of);
    void (*drop)(const void *of);
    /* Appended to `out` (a vector of bytes); nothing for none. */
    litryn_result (*label)(const void *of, litryn_u64 element, litryn_vector *out);
    /* Whether two give every element the same. */
    bool (*same)(const void *of, const void *other);
} litryn_text_labels;

/* The first digits of a chunk (litryn_text_chunk.digits) that end past its byte `at`; its count for
 * none. */
size_t litryn_text_chunk_digits(const litryn_text_chunk *, size_t at);

/* Whether two texts read their digits from the same labels. */
bool litryn_text_labels_same(const litryn_text_sequence *, const litryn_text_sequence *);
/* Whether `length` bytes of a text from `at` on show the digits those of `b` from `to` on do, at
 * the same places, wherever their chunks cut them. `labels`: whether the two read theirs from the
 * same labels. */
bool litryn_text_digits_same(const litryn_text_sequence *a, size_t at,
                             const litryn_text_sequence *b, size_t to, size_t length, bool labels);

/* litryn_text_sequence_read's bytes as they show: in `held` too where some of them are digits read
 * from a label. */
litryn_result litryn_text_sequence_shown(const litryn_text_sequence *, litryn_text_cursor *,
                                         size_t at, size_t length, litryn_vector *held,
                                         const unsigned char **out);

/* A reader's place among a sequence's inline objects: `object` NULL past the last of them. */
typedef struct litryn_text_object_cursor
{
    litryn_text_cursor chunk;
    size_t index; /* In its chunk. */
    const litryn_text_object *object;
    size_t logical_start; /* The text's. */
} litryn_text_object_cursor;

/* The first inline object at or past logical byte `at`, and the one after a cursor's: the index's
 * depth where it is in another chunk. */
litryn_text_object_cursor litryn_text_sequence_object(const litryn_text_sequence *, size_t at);
void litryn_text_object_next(litryn_text_object_cursor *);
/* The construct the cursor's object is written as, its position the document's. */
litryn_authored_origin litryn_text_object_origin(const litryn_text_object_cursor *);
/* The inline object whose item holds logical byte `at`, *start where it begins (optional); NULL
 * for none. */
const litryn_text_object *litryn_text_sequence_object_holding(const litryn_text_sequence *,
                                                              size_t at, size_t *start);
/* Whether two objects are the same but for where they are written. */
bool litryn_text_object_same(const litryn_text_object *, const litryn_text_object *);
bool litryn_text_sequence_has_objects(const litryn_text_sequence *);
/* Whether a soft hyphen (U+00AD) stands anywhere in the text. */
bool litryn_text_sequence_has_soft_hyphens(const litryn_text_sequence *);
/* Whether an object of the text, or of its paragraph `i`, is as wide as a share of its measure. */
bool litryn_text_sequence_has_shares(const litryn_text_sequence *);
bool litryn_text_sequence_shares(const litryn_text_sequence *, size_t i);

size_t litryn_text_sequence_count(const litryn_text_sequence *);
/* How many of its chunks do not go on with the paragraph of the one before: one for each paragraph
 * and the text's last. */
size_t litryn_text_sequence_begun(const litryn_text_sequence *);
/* Whether chunk `i` stands where the edit `source` states leaves it, so that a build may take it
 * (litryn_text_build_take). The entries of a \\contents stand at its call, all of them. */
bool litryn_text_sequence_stands(const litryn_text_sequence *, size_t i,
                                 const litryn_edit_index *source);
/* The first paragraph standing in context `context` or in one made after it, from paragraph `last`,
 * one such: contexts are numbered as the text is walked, so every one between stands so. Found in
 * time logarithmic in the chunks. */
size_t litryn_text_sequence_first_in(const litryn_text_sequence *, size_t context, size_t last);
/* Where its footnotes stand, borrowed. */
const struct litryn_text_notes *litryn_text_sequence_notes(const litryn_text_sequence *);

/* The base past the last chunk, its position aside: how many occurrences and contexts a text has,
 * those of the scope enclosing every item first, and how many nodes hold calls. */
litryn_text_base litryn_text_sequence_end(const litryn_text_sequence *);
/* The nodes holding occurrence `i`, *at the place their numbers are read at, the occurrence the
 * one so far past its base; NULL where nobody gave any (litryn_text_build_cut). The cursor is
 * brought to their chunk, whose place that is but for the scope's. */
const litryn_text_nodes *litryn_text_sequence_nodes(const litryn_text_sequence *,
                                                    litryn_text_cursor *, size_t i,
                                                    const litryn_text_place **at);

/* How many of a kind (litryn_text_called) a text's nodes hold. */
size_t litryn_text_sequence_called(const litryn_text_sequence *, litryn_text_called);
/* So many of each kind come before the nodes of the chunks at a base, `at` its count of those
 * holding calls. The index's depth. */
void litryn_text_sequence_called_before(const litryn_text_sequence *, size_t at,
                                        size_t before[LITRYN_TEXT_CALLED]);
/* The nodes holding the `i`th of a kind, less than so many, with those before theirs, the cursor
 * brought to their chunk. The index's depth. */
const litryn_text_nodes *litryn_text_sequence_caller(const litryn_text_sequence *,
                                                     litryn_text_cursor *, litryn_text_called,
                                                     size_t i, size_t before[LITRYN_TEXT_CALLED]);

/* What paragraph `i` is, without where it stands: a constant where it lies together with the
 * cursor's chunk, else the cursor is brought to it. */
static inline const litryn_text_paragraph_record *
litryn_text_cursor_paragraph(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->at.of == s && !c->parted && i - c->first < c->end - c->first
               ? c->run[i - c->first].part->paragraph.record
               : litryn_text_place_of_paragraph(c, s, i)->part->paragraph.record;
}

/* The first chunk at or after `from` with any of these litryn_text_part_flags, SIZE_MAX for none;
 * and the paragraph it holds the text of, the first from paragraph `from` on with such a chunk. */
size_t litryn_text_sequence_find(const litryn_text_sequence *, size_t from, unsigned flags);
size_t litryn_text_sequence_find_paragraph(const litryn_text_sequence *, size_t from,
                                           unsigned flags);
/* Every chunk's litryn_text_part_flags, together. */
unsigned litryn_text_sequence_flags(const litryn_text_sequence *);
/* What its chunks and parts hold and its index names: the same for the same chunks however the
 * sequence was made. */
size_t litryn_text_sequence_bytes(const litryn_text_sequence *);
/* Whether two sequences hold the same chunks with the same suppliers, every number the text's:
 * equal parts at equal bases are not read. And whether they show the same, as below. */
bool litryn_text_sequence_equal(const litryn_text_sequence *, const litryn_text_sequence *);
/* Whether two texts have as many chunks, each standing at the same byte of the document
 * (litryn_text_build_written). */
bool litryn_text_sequence_placed_same(const litryn_text_sequence *, const litryn_text_sequence *);
/* Whether two texts of as many bytes hold the same ones, however their chunks cut them, and show
 * the same digits, of the same labels (litryn_text_digits). */
bool litryn_text_sequence_reads_same(const litryn_text_sequence *, const litryn_text_sequence *);
/* Whether two paragraphs are the same where they stand, but for their blocks' properties, each a
 * record of its own typography's. */
bool litryn_text_paragraph_same(const litryn_text_paragraph *, const litryn_text_paragraph *);
/* Another holder, and its end: the last frees it and lets its parts go. The allocator it was made
 * with must outlive every holder. */
void litryn_text_sequence_hold(const litryn_text_sequence *);
void litryn_text_sequence_drop(const litryn_text_sequence *);
bool litryn_text_sequence_made_with(const litryn_text_sequence *, litryn_allocator);

/* Where byte `at` of the document itself lies in the text: in the written mapping starting last at
 * or before it (of two starting alike, the one giving the greater position), its position `at`
 * less its start past the mapping's, its end at most; false when none starts there, or no written
 * mapping ends at or after it. Text after a footnote's mark is therefore the text's, though every
 * note body before it lies later in logical order. The chunks' positions ascend but where they
 * turn back, for the bodies of the notes collected after the text or under an \\endnotes: each such
 * run is halved for the chunk standing last at or before `at`, and the mappings of the written one
 * there and of each chunk reaching past the next (LITRYN_TEXT_PART_REACHES) are read. *visited
 * (optional) adds the chunks halved over and the mappings read. */
bool litryn_text_source_position(const litryn_text_sequence *, size_t at, size_t *position,
                                 size_t *visited);
/* Oracle: the same from every written mapping of every chunk. */
bool litryn_text_source_position_read_all(const litryn_text_sequence *, size_t at,
                                          size_t *position);
/* Before: the written mapping starting last at or before byte `at` of the document, *position its
 * place for `at`, its end at most, and *held whether it holds `at` (at its start or end, or inside
 * it where it is written as it reads, its bytes as many as its text's: not inside an atom's name):
 * litryn_text_source_position without requiring one to end at or after `at`, so that a place no
 * written mapping holds (an empty paragraph's, a gap's) is near the text before it. False when
 * there is none. */
bool litryn_text_source_before(const litryn_text_sequence *, size_t at, size_t *position,
                               bool *held, size_t *visited);
/* Around: before's mapping (*before, *held, returning whether there is one) and, where none holds
 * `at`, from the same halving the one starting first at or after it (of two alike, the earlier in
 * the text), *after its place and *later whether there is one (false where one holds `at`): the
 * text on each side of a place no written mapping holds. One with no text, blanks that show
 * nothing, holds none past its start here: what it ends at may be an empty paragraph. */
bool litryn_text_source_around(const litryn_text_sequence *, size_t at, size_t *before, bool *held,
                               size_t *after, bool *later, size_t *visited);
/* The unique paragraph whose marker (litryn_text_part.marker) starts at this byte, or SIZE_MAX.
 * A page lookup hint only. The publication still has to prove an editable stop. */
size_t litryn_text_source_marker(const litryn_text_sequence *, size_t at, size_t *visited);

/* A chunk not in a build's sequence yet: its part, held, and its base. */
typedef struct litryn_text_waiting
{
    const litryn_text_part *part;
    litryn_text_base at;
    const litryn_text_nodes *nodes; /* Held. */
} litryn_text_waiting;

/* A sequence being made, chunk after chunk; zero before its first. The last chunk waits until the
 * next one's base is known, and the one before it until the last one's can no longer change
 * (litryn_text_build_caret). */
struct litryn_text_build
{
    litryn_text_sequence *made;
    const litryn_text_nodes *scope; /* Until there is a sequence: the scope's, held. */
    litryn_text_labels labels;      /* And the text's. */
    litryn_text_waiting before, last;
    /* What the last cut counted, or the chunks taken since, and where what is next is written
     * (litryn_text_build_written). */
    litryn_text_base next;
    /* What the last cut left open inside the scope (litryn_text_build_cut), borrowed. */
    const litryn_text_level *open;
    size_t open_count;
};

size_t litryn_text_build_count(const litryn_text_build *);
/* As litryn_text_sequence_begun, of those so far. */
size_t litryn_text_build_begun(const litryn_text_build *);
/* Whether the last chunk is parted: the one that is next goes on with its paragraph. */
bool litryn_text_build_goes_on(const litryn_text_build *);
/* The labels its text's digits show, given before its first chunk: the sequence holds them. */
void litryn_text_build_label(litryn_text_build *, const litryn_text_labels *);
/* So many occurrences and contexts come before the chunk that is next, and it and every one after
 * it name none of them but those of the scope enclosing every item, which the first cut counts, and
 * those `open`, the one at level k + 1 the k-th, which stay where they are until the next cut.
 * `nodes`, given up to the build, are the occurrences since the last chunk's base, or before the
 * first chunk the scope's, which show no call; NULL where no more were made, or for a text whose
 * occurrences nobody asks for. The last cut, after the last chunk, counts them all. */
void litryn_text_build_cut(litryn_text_build *, size_t occurrences, size_t contexts,
                           const litryn_text_nodes *nodes, const litryn_text_level *open,
                           size_t open_count);
/* What is next is written from byte `source` of the document on, until this is told again. A chunk
 * stands where its own text is written: at the first place anything in it has, and where nothing in
 * it has one, there, wherever the chunk before it ends. All that is held of it counts from there,
 * its calls and problems and the places in it that can be written at, so an edit between two chunks
 * moves each with its own text. */
void litryn_text_build_written(litryn_text_build *, size_t source);
/* What the last cut counted, or the chunks taken since. */
litryn_text_base litryn_text_build_next(const litryn_text_build *);
/* So many of each kind (litryn_text_called) the nodes given so far hold. */
void litryn_text_build_called(const litryn_text_build *, size_t called[LITRYN_TEXT_CALLED]);
/* Where the chunk that is next will stand, one not there yet: what is open round it is read there
 * (litryn_text_place_opener). */
litryn_text_place litryn_text_build_end(const litryn_text_build *);
/* What the numbers of a chunk since the last cut are made from, or of the last chunk's nodes, its
 * base `from`. */
litryn_text_numbering litryn_text_build_numbering(const litryn_text_build *, litryn_text_base from);
const litryn_text_nodes *litryn_text_build_scope(const litryn_text_build *);

/* A chunk to add with what it is of: its suppliers' numbers and its paragraph's (NULL: none) the
 * text's but for the paragraph's records', which are from the chunk's first, as its objects are;
 * their origins are the document's. The paragraph's block is one of `typography`'s. */
typedef struct litryn_text_made
{
    const litryn_text_chunk *chunk;
    const litryn_text_supplier *suppliers;
    const litryn_text_paragraph *paragraph;
    const litryn_text_object *objects;
    size_t object_count;
    const litryn_typography_result *typography;
} litryn_text_made;

/* It after those so far: the build takes its own holds and copies. A chunk that goes on follows one
 * that is parted, and no other does. */
litryn_result litryn_text_build_add(litryn_text_build *, litryn_allocator,
                                    const litryn_text_made *);
/* In the chunk that is next, one to add, a footnote's mark begins with byte `at`, or with its
 * paragraph the `body` of one. */
litryn_result litryn_text_build_note(litryn_text_build *, litryn_allocator, bool body, size_t at);
/* The paragraph beginning in the last chunk, one the build made, holds after its text the caret of
 * that owner's empty body, whose place `origin` is; false without one. */
bool litryn_text_build_caret(litryn_text_build *, litryn_flow_owner identity,
                             litryn_authored_handle body, litryn_authored_origin origin);

/* Back over the chunks so far, from the last: zero before its first step, false past the first
 * chunk. Nothing may be added between two steps. */
typedef struct litryn_text_back
{
    litryn_text_place at;
    bool begun;
} litryn_text_back;

bool litryn_text_build_back(const litryn_text_build *, litryn_text_back *);
/* The same to the chunk a paragraph begins in: over the paragraphs so far. */
bool litryn_text_build_back_begun(const litryn_text_build *, litryn_text_back *);
/* The paragraph's record of a chunk of a build (of its place), to be written until the sequence is
 * another's too: one this build made, NULL for one it took and where there is none. */
litryn_text_paragraph_record *litryn_text_part_record(const litryn_text_part *);

/* Chunks [first, end) of `from` after those so far, by reference, their occurrences, contexts and
 * calls following the last cut's (those of `from`'s scope, taken with the first), and each source
 * position past the edit `source` states moved by it: a chunk standing on both sides of a change is
 * not one of them.
 * *refused where a part would have to change: its extents unknown, a position inside what the edit
 * replaced, or a number bound to its place. *restated adds the entries written again, one for each
 * place where what lies between two chunks changed. `edges` (optional, of size_t) gains, ascending,
 * the chunk before each such place, and the one before the range: the positions of the chunks taken
 * after one edge, through the next, all moved by the same. */
litryn_result litryn_text_build_take(litryn_text_build *, litryn_allocator,
                                     const litryn_text_sequence *from, size_t first, size_t end,
                                     const litryn_edit_index *source, size_t *restated,
                                     litryn_vector *edges, bool *refused);
litryn_result litryn_text_build_finish(litryn_text_build *);
/* Chunk `i` of those so far where it stands, and the one paragraph `i` begins in. The cursor is
 * over this build alone. */
litryn_result litryn_text_build_place(litryn_text_build *, litryn_text_cursor *, size_t i,
                                      litryn_text_place *out);
litryn_result litryn_text_build_place_begun(litryn_text_build *, litryn_text_cursor *, size_t i,
                                            litryn_text_place *out);
void litryn_text_build_destroy(litryn_text_build *);

#endif
