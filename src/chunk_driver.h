#ifndef LITRYN_CHUNK_DRIVER_H
#define LITRYN_CHUNK_DRIVER_H
#include "blocks.h"
#include "litryn/types.h"
#include "litryn/vector.h"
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
 * their unchanged chunks. */

#define LITRYN_DRIVER_SPACES 6u

/* A value a chunk read by name (a node's generated number, a label's page): the stage's key, and
 * the bytes it read, [value, value + length) of its chunk's values. */
typedef struct litryn_driver_read
{
    litryn_u64 name;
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
} litryn_driver_chunk;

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
} litryn_driver_build;

/* `prefix` (prefix_size bytes, NULL for zero) is the value handed into the first chunk. The
 * allocator makes the committed sequence too, and must outlive every holder of it. */
litryn_result litryn_driver_build_init(litryn_driver_build *b, litryn_allocator allocator,
                                       size_t prefix_size, const void *prefix);
/* One more chunk, made from node `identity`, handing on `prefix` (the build's prefix_size
 * bytes). */
litryn_result litryn_driver_build_chunk(litryn_driver_build *b, litryn_u64 identity,
                                        const size_t count[LITRYN_DRIVER_SPACES],
                                        const void *prefix);
/* Another node the chunk added last is made from (a separator item before its paragraph): a
 * change naming it makes the chunk again too. */
litryn_result litryn_driver_build_identity(litryn_driver_build *b, litryn_u64 identity);
/* A read of the chunk added last. */
litryn_result litryn_driver_build_read(litryn_driver_build *b, litryn_u64 name, const void *value,
                                       size_t length);
/* The reads of the chunk added last: chunk `chunk` of `last`'s, as they were, and its further
 * identities. */
litryn_result litryn_driver_build_reads(litryn_driver_build *b, const litryn_driver_sequence *last,
                                        size_t chunk);
/* The staged sequence, its bases derived and its index made; the build is left empty either
 * way. */
litryn_result litryn_driver_build_commit(litryn_driver_build *b, litryn_driver_sequence **out);
void litryn_driver_build_destroy(litryn_driver_build *b);

void litryn_driver_sequence_hold(const litryn_driver_sequence *s);
void litryn_driver_sequence_drop(const litryn_driver_sequence *s);
size_t litryn_driver_sequence_count(const litryn_driver_sequence *s);
/* Its counts summed over every chunk: the bases past the last. */
void litryn_driver_sequence_totals(const litryn_driver_sequence *s,
                                   size_t totals[LITRYN_DRIVER_SPACES]);
/* The value handed into its first chunk; NULL without prefix values. */
const void *litryn_driver_sequence_prefix(const litryn_driver_sequence *s);
/* Chunk `index`, its bases summed in time logarithmic in the chunks. */
litryn_result litryn_driver_sequence_chunk(const litryn_driver_sequence *s, size_t index,
                                           litryn_driver_chunk *out);
/* The chunk holding unit `unit` of space `space`, the first whose bases there and counts pass it:
 * found in time logarithmic in the chunks, so a stage reads just the chunks that count something
 * in a space. The count of chunks when `unit` is the space's total. */
size_t litryn_driver_sequence_find(const litryn_driver_sequence *s, size_t space, size_t unit);
/* What holding a sequence takes: its chunks' records and its index, those it shares with the
 * sequence it was walked from included. */
size_t litryn_driver_sequence_bytes(const litryn_driver_sequence *s);
/* The oracle: two sequences of the same chunks, identities, counts, reads and prefix values. */
bool litryn_driver_sequence_equal(const litryn_driver_sequence *a, const litryn_driver_sequence *b);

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

/* What the authored update states it replaced: the nodes whose identities it lists, in any order.
 * Every chunk made from one of them is made again, each run of consecutive ones together, so that
 * nodes the update made in their place (more, fewer or none) become the chunks the stage makes for
 * the run; every other node keeps its identity and its bytes. */
typedef struct litryn_driver_change
{
    const litryn_u64 *identities;
    size_t count;
} litryn_driver_change;

/* What a stage declares to the walk. */
typedef struct litryn_driver_stage
{
    void *user;
    /* Spaces whose records the stage numbers absolutely: the walk converges only where the sums
     * before the next chunk are the last sequence's there too. Other spaces' bases may move. */
    unsigned absolute;
    /* The value `name` reads now; *known false when it reads none. Asked once a walk for each
     * name some chunk read. */
    litryn_result (*read)(void *user, litryn_u64 name, const unsigned char **value, size_t *length,
                          bool *known);
    /* Chunks [at, end) of the last sequence made again, `why` (LITRYN_DRIVER_NAMED, _READ,
     * _HANDED) they are made, from the prefix value handed into chunk `at` (NULL for none) and the
     * bases before it (LITRYN_DRIVER_SPACES sums), appended to the build as the chunks that stand
     * in their place now (each litryn_driver_build_chunk, then its reads): as many as they were,
     * more (a paragraph split), fewer or none (paragraphs joined or removed). A run of more than
     * one is of consecutive chunks the change names; a read or what is handed in makes one chunk
     * again at a time. The stage may make later chunks with them, raising *end past the last it
     * made in their place (a walk that stops only where a chunk begins). *made false when the
     * stage cannot make them alone: then it computes whole. */
    litryn_result (*make)(void *user, litryn_driver_build *build, size_t at, size_t *end,
                          unsigned why, const void *prefix, const size_t *bases, bool *made);
} litryn_driver_stage;

/* Why the walk makes a chunk again: the change names its node, a value it read changed, or what is
 * handed into it is not what was. */
#define LITRYN_DRIVER_NAMED 1u
#define LITRYN_DRIVER_READ 2u
#define LITRYN_DRIVER_HANDED 4u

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
    /* Whether the new sequence shares the last one's index (every chunk made from and reading
     * what the one it replaced was), or its index is the last one's with the made chunks' keys in
     * place of the replaced ones' and every later chunk's number moved: work in the keys, not in
     * the chunks walked. */
    bool index_shared;
} litryn_driver_report;

/* The walk: the chunks the change names and those a changed read makes dirty are made again, each
 * later one too while what the build hands on (the prefix value and the absolute spaces' sums)
 * differs from what the last sequence handed on there; every other chunk is taken. A run of named
 * chunks may be made as more chunks or fewer: the walk then converges as ever, at the next last
 * chunk whose bases in the absolute spaces and prefix value are what the build hands on. *out is
 * the new sequence, the last one held again when every made chunk equals the one it replaced;
 * NULL with LITRYN_DRIVER_WHOLE. The new sequence is made with the last one's allocator,
 * `allocator` holding only what the walk needs while it runs. A failure leaves nothing. */
litryn_result litryn_driver_walk(litryn_allocator allocator, const litryn_driver_sequence *last,
                                 const litryn_driver_change *change,
                                 const litryn_driver_stage *stage, litryn_driver_report *report,
                                 litryn_driver_sequence **out);
#endif
