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
 * contexts were made, and how many of the text's own items passed, before the last cut at or
 * before it (litryn_text_build_cut). */
typedef struct litryn_text_base
{
    size_t source, occurrence, context, child;
} litryn_text_base;

/* One chunk (a hold of it) with its suppliers, their numbers from its base: an origin by its
 * offset, modular, where the supplier has a position (litryn_text_supplier_positioned); an
 * occurrence or context made since the base's cut by its offset, any other, the scope enclosing
 * every item, by itself (litryn_text_number). */
typedef struct litryn_text_part
{
    litryn_allocator allocator;
    size_t references;
    const litryn_text_chunk *chunk;
    size_t supplier_count; /* The chunk's. */
    /* From the base's position, the least position of a non-empty origin and of an empty one
     * (SIZE_MAX: none), the greatest end of either or of the marker, and the marker of a paragraph
     * the caret stands in with nothing written there (SIZE_MAX: none). */
    size_t start, empty_start, end, marker;
    /* The least occurrence, construction and context its records name, numbers as the suppliers'
     * (SIZE_MAX: none). */
    size_t occurrence, construction, context;
    unsigned flags; /* litryn_text_part_flags. */
    /* The paragraph the chunk ends with (record NULL: none, the text's last chunk), its context and
     * its identity's occurrence numbers as the suppliers', its marker, where it is placed, from
     * the base's position, and its records from the chunk's first. The part owns the record and
     * its strings, and holds its block (paragraph_defaults). */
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
    /* A supplier names an occurrence or context made before the base's cut and inside the text:
     * the part stands only where those did not move. */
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
    LITRYN_TEXT_PART_MALFORMED = 512u, /* Its paragraph holds malformed bytes. */
    LITRYN_TEXT_PART_SOFT = 1024u      /* Its chunk's soft_hyphen. */
};

/* The occurrences made between two cuts (litryn_text_build_cut), held by the last chunk before the
 * second, their numbers from that chunk's base as a part's: what they are is their maker's, whose
 * records follow in the same allocation (content_occurrences.h). Immutable and counted. */
typedef struct litryn_text_nodes
{
    litryn_allocator allocator;
    size_t references, count;
    size_t bytes; /* What it takes, aligned as max_align_t. */
    bool bound;   /* As LITRYN_TEXT_PART_BOUND. */
} litryn_text_nodes;

/* A number of a part at base `from`, `scope` marking one that is no offset. */
#define LITRYN_TEXT_NUMBER_SCOPE (SIZE_MAX / 2 + 1)

static inline size_t litryn_text_number(size_t number, size_t from)
{
    return number < LITRYN_TEXT_NUMBER_SCOPE ? from + number
           : number == SIZE_MAX              ? number
                                             : number - LITRYN_TEXT_NUMBER_SCOPE;
}

/* The number of a part at base `from` for the text's `number`, the scope enclosing every item
 * holding the first `scope`: *bound where it is neither made since the base nor the scope's. */
static inline size_t litryn_text_number_from(size_t number, size_t from, size_t scope, bool *bound)
{
    if (number == SIZE_MAX)
    {
        return number;
    }
    if (number >= from)
    {
        return number - from;
    }
    *bound = *bound || number >= scope;
    return number + LITRYN_TEXT_NUMBER_SCOPE;
}

typedef struct litryn_text_sequence litryn_text_sequence;

/* Chunk `index` where it stands: the first of each kind of record it holds, and its base. */
typedef struct litryn_text_place
{
    const litryn_text_part *part;
    const litryn_text_chunk *chunk; /* part's. */
    size_t index, logical, item, mapping;
    litryn_text_base base;
} litryn_text_place;

/* Supplier k of the chunk at `p` with every number the text's. */
static inline litryn_text_supplier litryn_text_place_supplier(const litryn_text_place *p, size_t k)
{
    litryn_text_supplier s = p->part->suppliers[k];
    s.owner.occurrence = litryn_text_number(s.owner.occurrence, p->base.occurrence);
    s.context = litryn_text_number(s.context, p->base.context);
    /* Modular: exact either way. */
    s.origin_base += litryn_text_supplier_positioned(&s) ? p->base.source : 0;
    return s;
}

/* A supplier's context alone. */
static inline size_t litryn_text_place_context(const litryn_text_place *p, size_t k)
{
    return litryn_text_number(p->part->suppliers[k].context, p->base.context);
}

/* The paragraph the chunk at `p` ends with (one of its text's last chunk has no record), every
 * number the text's. */
static inline litryn_text_paragraph litryn_text_place_paragraph(const litryn_text_place *p)
{
    litryn_text_paragraph q = p->part->paragraph;
    q.identity.occurrence = litryn_text_number(q.identity.occurrence, p->base.occurrence);
    q.context = litryn_text_number(q.context, p->base.context);
    q.logical_start += p->logical;
    q.first_item += p->item;
    q.first_mapping += p->mapping;
    /* Modular: exact either way. */
    q.marker_origin.start += p->part->flags & LITRYN_TEXT_PART_PLACED ? p->base.source : 0;
    return q;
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
    const litryn_text_sequence *of;
    litryn_text_place at;
    const litryn_text_entry *run; /* The entries lying together with it, */
    size_t first, end;            /* chunks [first, end). */
} litryn_text_cursor;

/* The cursor brought to chunk `i`, less than the count, or to the chunk holding item or mapping
 * `i` (the last chunk, past them all). */
const litryn_text_place *litryn_text_cursor_seek(litryn_text_cursor *, const litryn_text_sequence *,
                                                 size_t i);
const litryn_text_place *litryn_text_cursor_seek_item(litryn_text_cursor *,
                                                      const litryn_text_sequence *, size_t i);
const litryn_text_place *litryn_text_cursor_seek_mapping(litryn_text_cursor *,
                                                         const litryn_text_sequence *, size_t i);
/* To the first chunk ending past logical byte `at`, or with `reaching` at or past it; the last
 * chunk where none does. */
const litryn_text_place *litryn_text_cursor_seek_byte(litryn_text_cursor *,
                                                      const litryn_text_sequence *, size_t at,
                                                      bool reaching);

/* The cursor from its chunk to the next one lying beside it (index + 1 below `end`). */
static inline void litryn_text_cursor_step(litryn_text_cursor *c)
{
    const litryn_text_entry *e = &c->run[c->at.index - c->first];
    c->at.logical += e->bytes;
    c->at.item += e->items;
    c->at.mapping += e->mappings;
    c->at.base.source += e->advance.source;
    c->at.base.occurrence += e->advance.occurrence;
    c->at.base.context += e->advance.context;
    c->at.base.child += e->advance.child;
    c->at.part = e[1].part;
    c->at.chunk = c->at.part->chunk;
    ++c->at.index;
}

static inline const litryn_text_place *litryn_text_place_at(litryn_text_cursor *c,
                                                            const litryn_text_sequence *s, size_t i)
{
    if (c->of == s && c->at.index == i)
    {
        return &c->at;
    }
    if (c->of == s && c->at.index + 1 == i && i < c->end)
    {
        litryn_text_cursor_step(c);
        return &c->at;
    }
    return litryn_text_cursor_seek(c, s, i);
}

static inline const litryn_text_place *
litryn_text_place_of_item(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->of == s && i - c->at.item < c->at.chunk->item_count
               ? &c->at
               : litryn_text_cursor_seek_item(c, s, i);
}

static inline const litryn_text_place *
litryn_text_place_of_mapping(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->of == s && i - c->at.mapping < c->at.chunk->mapping_count
               ? &c->at
               : litryn_text_cursor_seek_mapping(c, s, i);
}

/* The bytes [at, at + length) of the text, the cursor brought to the chunk holding them; NULL where
 * no one chunk does. */
static inline const unsigned char *litryn_text_sequence_text(const litryn_text_sequence *s,
                                                             litryn_text_cursor *c, size_t at,
                                                             size_t length)
{
    const litryn_text_place *p = &c->at;
    if (c->of != s || at - p->logical > p->chunk->byte_count ||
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

size_t litryn_text_sequence_count(const litryn_text_sequence *);

/* The base past the last chunk, its position aside: how many occurrences and contexts a text has,
 * those of the scope enclosing every item first, and how many items. */
litryn_text_base litryn_text_sequence_end(const litryn_text_sequence *);
/* The nodes holding occurrence `i`, *from the base their numbers count from; NULL where nobody
 * gave any (litryn_text_build_cut). The cursor is brought to their chunk, but for the scope's. */
const litryn_text_nodes *litryn_text_sequence_nodes(const litryn_text_sequence *,
                                                    litryn_text_cursor *, size_t i,
                                                    litryn_text_base *from);

/* Whether the cursors' chunks, of any sequences, hold the very same occurrences from their bases
 * on, as many as *count. */
static inline bool litryn_text_cursor_same_nodes(const litryn_text_cursor *a,
                                                 const litryn_text_cursor *b, size_t *count)
{
    const litryn_text_entry *e = &a->run[a->at.index - a->first];
    *count = e->advance.occurrence;
    return e->nodes && e->nodes == b->run[b->at.index - b->first].nodes;
}

/* What paragraph `i` is, without where it stands: a constant where it lies together with the
 * cursor's chunk, else the cursor is brought to it. */
static inline const litryn_text_paragraph_record *
litryn_text_cursor_paragraph(litryn_text_cursor *c, const litryn_text_sequence *s, size_t i)
{
    return c->of == s && i - c->first < c->end - c->first
               ? c->run[i - c->first].part->paragraph.record
               : litryn_text_cursor_seek(c, s, i)->part->paragraph.record;
}

/* The first chunk at or after `from` with any of these litryn_text_part_flags, SIZE_MAX for none.
 */
size_t litryn_text_sequence_find(const litryn_text_sequence *, size_t from, unsigned flags);
/* What its chunks and parts hold and its index names: the same for the same chunks however the
 * sequence was made. */
size_t litryn_text_sequence_bytes(const litryn_text_sequence *);
/* Whether two sequences hold the same chunks with the same suppliers, every number the text's:
 * equal parts at equal bases are not read. */
bool litryn_text_sequence_equal(const litryn_text_sequence *, const litryn_text_sequence *);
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
 * text on each side of a place no written mapping holds. */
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
typedef struct litryn_text_build
{
    litryn_text_sequence *made;
    const litryn_text_nodes *scope; /* Until there is a sequence: the scope's, held. */
    litryn_text_waiting before, last;
    litryn_text_base next; /* What the last cut counted, or the chunks taken since. */
} litryn_text_build;

size_t litryn_text_build_count(const litryn_text_build *);
/* So many occurrences, contexts and items (`made`, its position aside) come before the chunk that
 * is next, and it and every one after it name none of them but those of the scope enclosing every
 * item, which the first cut counts. `nodes`, given up to the build, are the occurrences since the
 * last chunk's base, or before the first chunk the scope's; NULL where no more were made, or for a
 * text whose occurrences nobody asks for. The last cut, after the last chunk, counts them all. */
void litryn_text_build_cut(litryn_text_build *, litryn_text_base made,
                           const litryn_text_nodes *nodes);
/* The chunk added last stands for the one the cursor is at: it holds that one's occurrences, and
 * the next chunk's base is as far past it. */
void litryn_text_build_stand_for(litryn_text_build *, const litryn_text_cursor *);
/* What the last cut counted, or the chunks taken since. */
litryn_text_base litryn_text_build_next(const litryn_text_build *);
/* The first chunk's base, before it as the last cut leaves it: what the scope holds. */
litryn_text_base litryn_text_build_first(const litryn_text_build *);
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

/* It after those so far: the build takes its own holds and copies. */
litryn_result litryn_text_build_add(litryn_text_build *, litryn_allocator,
                                    const litryn_text_made *);
/* The last chunk's paragraph, one the build made, holds after its text the caret of that owner's
 * empty body, whose place `origin` is; false without one. */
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
/* The paragraph's record of a chunk of a build (of its place), to be written until the sequence is
 * another's too: one this build made, NULL for one it took and where there is none. */
litryn_text_paragraph_record *litryn_text_part_record(const litryn_text_part *);
/* The first chunk at or after `from` whose paragraph is an object's, SIZE_MAX for none. */
litryn_result litryn_text_build_object(litryn_text_build *, size_t from, size_t *out);

/* Chunks [first, end) of `from` after those so far, by reference, their occurrences, contexts and
 * items following the last cut's (those of `from`'s scope, taken with the first), and each source
 * position past the edit `source` states moved by it: a chunk standing on both sides of a change is
 * not one of them.
 * *refused where a part would have to change: its extents unknown, a position inside what the edit
 * replaced, or a number bound to its place. *restated adds the entries written again, one for each
 * place where what lies between two chunks changed. */
litryn_result litryn_text_build_take(litryn_text_build *, litryn_allocator,
                                     const litryn_text_sequence *from, size_t first, size_t end,
                                     const litryn_edit_index *source, size_t *restated,
                                     bool *refused);
litryn_result litryn_text_build_finish(litryn_text_build *);
/* Chunk `i` of those so far where it stands. The cursor is over this build alone. */
litryn_result litryn_text_build_place(litryn_text_build *, litryn_text_cursor *, size_t i,
                                      litryn_text_place *out);
void litryn_text_build_destroy(litryn_text_build *);

#endif
