#ifndef LITRYN_CHUNK_DRIVER_H
#define LITRYN_CHUNK_DRIVER_H
#include "blocks.h"
#include "litryn/types.h"
#include "litryn/vector.h"
#include "record_ids.h"
#include "stage_work.h"
#include <stdbool.h>

/* The one incremental driver. A stage's output is a sequence of
 * chunks, each known by the identity of the authored node it is made from, with the counts it adds
 * in each numbered space, the prefix value handed into it (a fold over the chunks before it) and
 * the named values it read. Its bases in a space, the numbers of its first records, are the sums of
 * the counts before it, derived and never stored in a record. A chunk is made again only when an
 * input it declares changed: its node (replaced, as the authored update states), a value it read,
 * or the prefix value handed into it. Past a made chunk the driver compares what it hands on with
 * what the last sequence handed on there, and takes the rest once they are equal.
 *
 * A sequence's chunks are the entries of a persistent sequence (src/blocks.h) whose sums are the
 * counts: a base is a prefix sum, found in time logarithmic in the chunks. A walk takes each run
 * of unchanged chunks by reference, the last sequence's subtrees shared, and an index from node
 * and name to the chunks made from or reading it finds what a change names, so its work follows
 * the chunks it makes, not the sequence's length. A committed sequence is immutable and reference
 * counted: every publication holding it shares it, and sequences walked from one another share
 * their unchanged chunks.
 *
 * A stage may hand the driver a record with each chunk (what the stage made for it, a run of
 * glyphs) and lend it the session's record ids. A chunk made anew then takes a new id, a taken
 * chunk keeps its record and id by reference, and a made chunk whose record is exactly one the
 * chunks it replaced held stands for that one: it keeps that record and id, and a later stage
 * whose chunks are made from these sees no change there. */

#define LITRYN_DRIVER_SPACES 6u

/* A value a chunk read by name (a node's generated number, a label's page): the stage's key, the
 * identity of the node in the chunk that read it (zero for the chunk's own), and the bytes it
 * read, [value, value + length) of its chunk's values. Every chunk of a sequence that reads a name
 * reads the same bytes. */
typedef struct litryn_driver_read
{
    litryn_u64 name, reader;
    size_t value, length;
} litryn_driver_read;

/* One chunk as it is read, valid while its sequence is held: the identity of its own node and
 * the further ones it is made from; its counts and its bases, the sums of the counts before it;
 * its reads, their values in `values`; and the prefix value it hands on (the sequence's
 * prefix_size bytes, NULL for zero), each at an address aligned for any type. */
typedef struct litryn_driver_chunk
{
    size_t index;
    litryn_u64 identity;
    const litryn_u64 *identities; /* identity_count - 1 further ones. */
    size_t identity_count;
    size_t count[LITRYN_DRIVER_SPACES];
    size_t base[LITRYN_DRIVER_SPACES];
    const litryn_driver_read *reads;
    size_t read_count;
    const unsigned char *values;
    const void *prefix;
    litryn_u64 id;      /* The chunk's record id, from the session's counter; zero for none. */
    const void *record; /* What the stage made with it; NULL for none. */
    litryn_u64 flags;   /* What the stage marks it with (litryn_driver_build_flags). */
} litryn_driver_chunk;

/* How a stage's records are held: every holder of a chunk holds its record once, and the last to
 * let it go drops it. A record outlives the publication that made it, held by each sequence
 * keeping its chunk, so it is made with an allocator that outlives every such sequence (the
 * session's store, never one publication's), and `user`, `hold` and `drop` outlive them too;
 * neither may fail. */
typedef struct litryn_driver_records
{
    void *user;
    void (*hold)(void *user, const void *record);
    void (*drop)(void *user, const void *record);
    /* Optional immutable candidate keys. Enumerate from zero to the first false.
     * Equal keys alone cannot prove equality. */
    bool (*key)(void *user, const void *record, size_t i, litryn_u64 *key);
    /* Optional immutable storage charge. Reserves the last block sum, so
     * the stage leaves the last count zero. Two equal outputs can have
     * different storage costs. A missing record costs zero. */
    size_t (*charge)(void *user, const void *record);
} litryn_driver_records;

typedef struct litryn_driver_sequence litryn_driver_sequence;

/* A sequence being staged: committed whole, or destroyed leaving nothing. Chunks are placed in
 * `placed` in order; the latest made ones wait in the vectors until a run is taken after them or
 * the build is committed. Fields are the driver's. */
typedef struct litryn_driver_build
{
    litryn_allocator allocator;
    size_t prefix_size;
    litryn_vector chunks, identities, reads, values, prefixes, first;
    litryn_blocks placed;
    size_t extra_bytes; /* What the placed chunks' further identities, reads and prefixes hold. */
    const litryn_driver_records *records; /* NULL: its chunks hold none. */
    litryn_record_ids *ids;               /* NULL: its chunks take none. */
    struct litryn_driver_pass *pass; /* Borrowed during a walk, absent in a verification make. */
} litryn_driver_build;

/* `prefix` (prefix_size bytes, NULL for zero) is the value handed into the first chunk. The
 * allocator makes the committed sequence too, and must outlive every holder of it. */
litryn_result litryn_driver_build_init(litryn_driver_build *b, litryn_allocator allocator,
                                       size_t prefix_size, const void *prefix);
/* As litryn_driver_build_init, its chunks holding records as `records` states and each taking an
 * id from `ids` as it is placed (either NULL for none). */
litryn_result litryn_driver_build_init_records(litryn_driver_build *b, litryn_allocator allocator,
                                               size_t prefix_size, const void *prefix,
                                               const litryn_driver_records *records,
                                               litryn_record_ids *ids);
/* One more chunk, made from node `identity`, handing on `prefix` (the build's prefix_size
 * bytes). */
litryn_result litryn_driver_build_chunk(litryn_driver_build *b, litryn_u64 identity,
                                        const size_t count[LITRYN_DRIVER_SPACES],
                                        const void *prefix);
/* Another node the chunk added last is made from (a separator item before its paragraph): a
 * change naming it makes the chunk again too. */
litryn_result litryn_driver_build_identity(litryn_driver_build *b, litryn_u64 identity);
/* A read of the chunk added last, by node `reader` in it (zero: the chunk's own). */
litryn_result litryn_driver_build_read(litryn_driver_build *b, litryn_u64 name, litryn_u64 reader,
                                       const void *value, size_t length);
/* The record of the chunk added last, held by the build (the caller keeps its own hold); a build
 * initialized with records only. */
litryn_result litryn_driver_build_record(litryn_driver_build *b, const void *record);
/* Was this occurrence left unmatched by an earlier replacement in this walk?
 * An occurrence already shared or matched is unavailable. */
bool litryn_driver_build_displaced(const litryn_driver_build *b, const litryn_driver_chunk *prior);
/* Take the unchanged record of a named chunk within this replacement or
 * displaced by an earlier one. Identity, counts and dependencies must stand. That chunk
 * is reserved before matching other records, even when some are equal.
 * A sequence without automatic ids may retain a named occurrence without
 * a record or id. The driver still checks every structural field.
 * The stage checks the record against a fresh make under verify. */
litryn_result litryn_driver_build_retain(litryn_driver_build *b, const litryn_driver_chunk *prior);
/* The flags of the chunk added last: bits the stage chooses, which a sequence folds by OR, so
 * whether some chunk has one, and the first or last that has, are found in time logarithmic in its
 * chunks (litryn_driver_sequence_flags, litryn_driver_sequence_find_flagged). */
litryn_result litryn_driver_build_flags(litryn_driver_build *b, litryn_u64 flags);
/* The id of the chunk added last (not zero), in place of one drawn from the build's ids: a stage
 * naming its records by its own numbering (a glyph run by its lines' origin). A chunk standing
 * for one it replaced (litryn_driver_stage.equal) takes that one's id still. */
litryn_result litryn_driver_build_id(litryn_driver_build *b, litryn_u64 id);
/* Inside a walk's make (litryn_driver_stage.make, but under verify): chunk `chunk` of the last
 * sequence is made again too, for what this make found (a note's mark gone, its body after the
 * text). Only a chunk later than the one being made; one the make goes on past is made with it. */
litryn_result litryn_driver_build_name(litryn_driver_build *b, size_t chunk);
/* Inside a walk's make, whether the change names this position in the
 * last sequence. Includes positions named by earlier makes once the walk
 * has added them. A read or prefix change alone does not name a chunk.
 * False outside the walk and in its independent verification builds. */
bool litryn_driver_build_named(const litryn_driver_build *b, size_t chunk);
/* The staged sequence, its bases derived and its index made; the build is left empty either
 * way. */
litryn_result litryn_driver_build_commit(litryn_driver_build *b, litryn_driver_sequence **out);
void litryn_driver_build_destroy(litryn_driver_build *b);

void litryn_driver_sequence_hold(const litryn_driver_sequence *s);
void litryn_driver_sequence_drop(const litryn_driver_sequence *s);
size_t litryn_driver_sequence_count(const litryn_driver_sequence *s);
/* How many chunks of `a` from i on are those of `b` from j on because one sequence took them over
 * from the other, or both from a third: up to where one of the two parts from it, 0 for none known
 * so without comparing any. */
size_t litryn_driver_sequence_together(const litryn_driver_sequence *a, size_t i,
                                       const litryn_driver_sequence *b, size_t j);
/* At a boundary in [0,count], fill the stage's bases and return the storage
 * charged before it (zero without a charge function). */
size_t litryn_driver_sequence_bases(const litryn_driver_sequence *s, size_t index,
                                    size_t bases[LITRYN_DRIVER_SPACES]);
/* Its counts summed over every chunk: the bases past the last. */
void litryn_driver_sequence_totals(const litryn_driver_sequence *s,
                                   size_t totals[LITRYN_DRIVER_SPACES]);
/* Its chunks' flags folded by OR. */
litryn_u64 litryn_driver_sequence_flags(const litryn_driver_sequence *s);
/* The first chunk at or after `from` with a flag in `mask`; the chunk count for none. */
size_t litryn_driver_sequence_find_flagged(const litryn_driver_sequence *s, size_t from,
                                           litryn_u64 mask);
/* The last chunk before `before` with a flag in `mask`; SIZE_MAX for none. */
size_t litryn_driver_sequence_find_previous_flagged(const litryn_driver_sequence *s, size_t before,
                                                    litryn_u64 mask);
/* Chunk `index`, its bases summed in time logarithmic in the chunks. */
litryn_result litryn_driver_sequence_chunk(const litryn_driver_sequence *s, size_t index,
                                           litryn_driver_chunk *out);
/* The chunk holding unit `unit` of space `space`, the first whose bases there and counts pass it:
 * found in time logarithmic in the chunks, so a stage reads just the chunks that count something
 * in a space. The count of chunks when `unit` is the space's total. */
size_t litryn_driver_sequence_find(const litryn_driver_sequence *s, size_t space, size_t unit);
/* The first chunk made from node `identity` (its own or a further one), found in the sequence's
 * index in time logarithmic in its chunks; SIZE_MAX for none. */
size_t litryn_driver_sequence_named(const litryn_driver_sequence *s, litryn_u64 identity);
/* Visit the records indexed under key until accept returns true, each once: from chunk `from` on in
 * sequence order, then those before it (every one from the first where there is no such chunk). The
 * caller checks the full inputs, including any placement it needs. No allocation or scan of
 * unrelated chunks. Returns the accepted index or SIZE_MAX. */
size_t litryn_driver_sequence_lookup(const litryn_driver_sequence *s, litryn_u64 key, size_t from,
                                     bool (*accept)(void *user, size_t i, const void *record),
                                     void *user);
/* The chunks reading a name in [low, high), ascending, each once, appended to `chunks` (a vector
 * of size_t): found in the sequence's index, in time logarithmic in its reads and its chunks for
 * each found, no chunk walked. */
litryn_result litryn_driver_sequence_readers(const litryn_driver_sequence *s, litryn_u64 low,
                                             litryn_u64 high, litryn_vector *chunks);
/* The least name at or past `from` that a chunk reads; false for none. */
bool litryn_driver_sequence_name_from(const litryn_driver_sequence *s, litryn_u64 from,
                                      litryn_u64 *name);
/* What holding a sequence takes: its chunks' records and its index, those it shares with the
 * sequence it was walked from included. */
size_t litryn_driver_sequence_bytes(const litryn_driver_sequence *s);
/* The oracle: two sequences of the same chunks, identities, counts, reads and prefix values. */
bool litryn_driver_sequence_equal(const litryn_driver_sequence *a, const litryn_driver_sequence *b);
/* The oracle of a sequence's index: its chunks' order labels increase, and its index holds just
 * the keys the flat index made from its chunks holds, each with its chunk. Every walk under
 * litryn_driver_stage.verify is checked so. */
litryn_result litryn_driver_sequence_check(const litryn_driver_sequence *s);

/* A reader for records and primary identities, in either direction.
 * Start it at zero. It borrows one span of its sequence until reset.
 * No prefix sums or record numbers are needed to read a record. */
typedef struct litryn_driver_reader
{
    const litryn_driver_sequence *sequence;
    const unsigned char *entries;
    size_t first, end;
} litryn_driver_reader;

const void *litryn_driver_record_at(const litryn_driver_sequence *s, litryn_driver_reader *reader,
                                    size_t i);
/* The prefix value handed into chunk i, or past the last chunk at the count. NULL without prefix
 * values. It is the sequence's own, valid while the sequence is held. */
const void *litryn_driver_handed_at(const litryn_driver_sequence *s, litryn_driver_reader *reader,
                                    size_t i);

/* A reader's place among the chunks with what is counted before it, in either direction, zero
 * before its first read. The chunk it is at costs nothing to read again and one a few away its
 * neighbours' counts; any other is found in time logarithmic in the chunks. It borrows the
 * sequence. Where the records have a charge, the chunk's `count` holds it in the last space, of
 * which `base` says nothing. */
typedef struct litryn_driver_place
{
    const litryn_driver_sequence *sequence;
    const unsigned char *entries; /* The chunks lying together with it, [first, end). */
    size_t first, end, index;
    size_t base[LITRYN_DRIVER_SPACES];
    const size_t *count;
    const void *record;
    litryn_u64 flags;
} litryn_driver_place;

/* At chunk `index`, or at the one holding unit `unit` of a space (litryn_driver_sequence_find).
 * False, and the place as before its first read, where there is none. */
bool litryn_driver_place_at(const litryn_driver_sequence *s, litryn_driver_place *p, size_t index);
bool litryn_driver_place_of(const litryn_driver_sequence *s, litryn_driver_place *p, size_t space,
                            size_t unit);

/* Reads a sequence's chunks in order from one, carrying their bases. */
typedef struct litryn_driver_cursor
{
    const litryn_driver_sequence *sequence;
    litryn_blocks_cursor at;
    size_t index;
    size_t base[LITRYN_DRIVER_SPACES];
} litryn_driver_cursor;

litryn_result litryn_driver_cursor_begin(const litryn_driver_sequence *s, size_t index,
                                         litryn_driver_cursor *c);
/* The chunk at the cursor; false past the last. */
bool litryn_driver_cursor_chunk(const litryn_driver_cursor *c, litryn_driver_chunk *out);
void litryn_driver_cursor_next(litryn_driver_cursor *c);
/* For stages with a unique primary identity per named chunk. Read and
 * advance in order, seeking through the index only on a discontinuity.
 * Start with a zeroed cursor. Zero and absent names return false. */
bool litryn_driver_cursor_read_unique(const litryn_driver_sequence *s, litryn_driver_cursor *c,
                                      litryn_u64 identity, litryn_driver_chunk *out);
/* For a reader of records alone: the record of the chunk at the cursor (NULL past the last, or for
 * a chunk without one), without the chunk's other fields. */
const void *litryn_driver_cursor_record(const litryn_driver_cursor *c);

/* What the authored update states it replaced: the nodes whose identities it lists, in any order.
 * Every chunk made from one of them is made again, each run of consecutive ones together, so that
 * nodes the update made in their place (more, fewer or none) become the chunks the stage makes for
 * the run; every other node keeps its identity and its bytes. */
typedef struct litryn_driver_change
{
    const litryn_u64 *identities;
    size_t count;
    /* A stage with exact positions in the walked sequence can also state
     * those occurrences directly, in strictly increasing order. */
    const size_t *positions;
    size_t position_count;
} litryn_driver_change;

/* What a stage declares to the walk. */
typedef struct litryn_driver_stage
{
    void *user;
    /* The value `name` reads now; *known false when it reads none. Asked once a walk for each
     * name some chunk read, or with `changed` stated, for each such name in one of its ranges. */
    litryn_result (*read)(void *user, litryn_u64 name, const unsigned char **value, size_t *length,
                          bool *known);
    /* When `changed` is not NULL: every name whose value may differ from what the last sequence's
     * chunks read lies in one of its `changed_count` ranges [low, high) (pairs, ascending and
     * apart), and no other name is asked; the chunks reading one are found in the sequence's
     * index, in time logarithmic in its reads for each range and linear in those found. */
    const litryn_u64 *changed;
    size_t changed_count;
    /* Optional: the names in [apart[0], apart[1]) are read in several ways, so that two reads of
     * one may hold different values: `stands` says of each of them, by the `length` bytes it holds,
     * whether it reads that still, and `read` is not asked. */
    litryn_u64 apart[2];
    litryn_result (*stands)(void *user, litryn_u64 name, const unsigned char *held, size_t length,
                            bool *stands);
    /* Optional, for a stage that makes some chunks only together with those before them: chunk
     * `chunk`, a read of which changed, is made again from chunk *first on, itself or one before
     * it. Asked once for each before the walk; a chunk the change names is made from itself. */
    litryn_result (*first)(void *user, size_t chunk, size_t *first);
    /* Chunks [at, end) of the last sequence made again, `why` (LITRYN_DRIVER_NAMED, _READ,
     * _HANDED) they are made, from the prefix value handed into chunk `at` (NULL for none) and the
     * bases before it (LITRYN_DRIVER_SPACES sums), appended to the build as the chunks that stand
     * in their place now (each litryn_driver_build_chunk, then its reads): as many as they were,
     * more (a paragraph split), fewer or none (paragraphs joined or removed). A run of more than
     * one is of consecutive chunks the change names; a read or what is handed in makes one chunk
     * again at a time. The stage may make later chunks with them, raising *end past the last it
     * made in their place (a walk that stops only where a chunk begins), and name others later
     * still (litryn_driver_build_name). *made false when the stage cannot make them alone: then it
     * computes whole. */
    litryn_result (*make)(void *user, litryn_driver_build *build, size_t at, size_t *end,
                          unsigned why, const void *prefix, const size_t *bases, bool *made);
    /* Optional, both or neither: a made chunk that equals one of the last sequence's chunks it
     * replaced (those the change named and those made again past them, never another) stands for
     * it, backdated: it keeps that chunk's record and id, its own record dropped. `shape` is a
     * cheap number of a chunk that equal chunks share, by which candidates are found; `equal`
     * tells exactly whether made chunk `made`'s record is `candidate`'s. */
    void (*shape)(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape);
    litryn_result (*equal)(void *user, const litryn_driver_chunk *made,
                           const litryn_driver_chunk *candidate, bool *equal);
    /* Where the chunks made anew take their ids; NULL for none. A walk that fails may have
     * advanced it, its ids never given to a chunk anyone holds. */
    litryn_record_ids *ids;
    /* The oracle: every taken chunk is made again too, one at a time (`why` LITRYN_DRIVER_VERIFY,
     * *end not raised), and compared with the one taken, its record by `equal`; a difference
     * refuses the walk (LITRYN_ERROR_INVALID_ARGUMENT). Verify never changes what the walk makes or
     * takes: one the stage cannot make alone is checked by `cold`. */
    bool verify;
    /* For verify, needed by a stage that may not make a taken chunk alone (else such a walk is
     * refused): the sequence it makes now from nothing, in `allocator`, which the walk's new one
     * is compared with, chunk for chunk and each record by `equal`, after the walk. */
    litryn_result (*cold)(void *user, litryn_allocator allocator, litryn_driver_sequence **cold);
} litryn_driver_stage;

/* Why the walk makes a chunk again: the change names its node, a value it read changed, or what is
 * handed into it is not what was. */
#define LITRYN_DRIVER_NAMED 1u
#define LITRYN_DRIVER_READ 2u
#define LITRYN_DRIVER_HANDED 4u
/* Made only to check a taken chunk (litryn_driver_stage.verify). */
#define LITRYN_DRIVER_VERIFY 8u

typedef enum litryn_driver_outcome
{
    LITRYN_DRIVER_TAKEN, /* Every chunk but the made ones taken from the last sequence. */
    LITRYN_DRIVER_WHOLE  /* A chunk the walk needed could not be made alone. */
} litryn_driver_outcome;

typedef struct litryn_driver_report
{
    litryn_driver_outcome outcome;
    /* Chunks made (of the new sequence) and taken; the last sequence's chunks made again, those
     * the change named and those a changed read made dirty; the reads checked; and the runs of
     * taken chunks, each taken by reference. */
    size_t made, taken, replaced, read_dirty, reads, runs;
    /* Made chunks that stand for a chunk they replaced (retained or equal), counted in
     * `made`; the equal calls that found them or not; the taken chunks verify made again; the
     * chunks it compared with the sequence the stage made cold (litryn_driver_stage.cold). */
    size_t backdated, equal_calls, verified, verified_cold;
    /* Candidates visited after locating a shape, including jumps over
     * claimed candidates, whether or not an equality check follows. */
    size_t candidate_visits;
    /* Whether the last sequence is the new one, held again: every made chunk equals the one it
     * replaced and holds its record. */
    bool held;
    /* The ids of the last sequence's chunks the new one holds no more, each once: the change a
     * later stage whose chunks are made from these walks with (its chunks known by these ids).
     * In the new sequence, valid while it is held; none when the last one is held again. */
    litryn_driver_change gone;
    /* Whether the new sequence shares the last one's index (every chunk made from and reading
     * what the one it replaced was), or its index is the last one's with the made and relabelled
     * chunks' keys in place of the replaced ones': each key's work logarithmic in the index, none
     * for the chunks taken, whose labels hold wherever they move. */
    bool index_shared;
    /* The chunks given new order labels, so that made chunks fit between their neighbours': their
     * keys moved in the index (amortized a few per chunk made; none on most walks). */
    size_t relabelled;
    /* Distinct key and label pairs submitted for removal or insertion. */
    size_t index_ops;
} litryn_driver_report;

/* The walk: the chunks the change and the stage name and those a changed read makes dirty are made
 * again, each later one too while the prefix value the build hands on differs from what the last
 * sequence handed on there, whatever the bases, which may have moved; every other chunk is taken. A
 * run of named chunks may be made as more chunks or fewer: the walk then converges as ever, at the
 * next last chunk whose prefix value is what the build hands on.
 * *out is the new sequence, the last one held again when every made chunk equals the one it
 * replaced; NULL with LITRYN_DRIVER_WHOLE. The new sequence is made with the last one's allocator,
 * `allocator` holding only what the walk needs while it runs. A failure leaves nothing. */
litryn_result litryn_driver_walk(litryn_allocator allocator, const litryn_driver_sequence *last,
                                 const litryn_driver_change *change,
                                 const litryn_driver_stage *stage, litryn_driver_report *report,
                                 litryn_driver_sequence **out);

/* A walk's work in its stage's count: chunks made anew; the reads checked and records compared;
 * each run of taken chunks walked once, whatever its length, since it is taken by reference. A
 * backdated chunk is compared, its record held, not made. */
void litryn_driver_report_count(const litryn_driver_report *report, litryn_stage_count *count);
#endif
