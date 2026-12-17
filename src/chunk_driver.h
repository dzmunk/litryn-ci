#ifndef LITRYN_CHUNK_DRIVER_H
#define LITRYN_CHUNK_DRIVER_H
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
 * what the last sequence handed on there, and takes the rest once they are equal. A committed
 * sequence is immutable and reference counted: every publication holding it shares it. */

#define LITRYN_DRIVER_SPACES 6u

/* One chunk's descriptor: the identities of the nodes it is made from, [first_identity,
 * first_identity + identity_count) of its sequence's identities, its own first; its counts; and
 * its reads, [first_read, first_read + read_count) of its sequence's reads. */
typedef struct litryn_driver_chunk
{
    size_t first_identity, identity_count;
    size_t count[LITRYN_DRIVER_SPACES];
    size_t first_read, read_count;
} litryn_driver_chunk;

/* A value a chunk read by name (a node's generated number, a label's page): the stage's key, and
 * the bytes it read, [value, value + length) of its sequence's values. */
typedef struct litryn_driver_read
{
    litryn_u64 name;
    size_t value, length;
} litryn_driver_read;

typedef struct litryn_driver_sequence litryn_driver_sequence;

/* A sequence as it is read. `prefixes` holds chunk_count + 1 values of prefix_size bytes, the one
 * handed into chunk i at i and the one handed on past the last chunk at chunk_count; `bases` holds
 * chunk_count + 1 rows of LITRYN_DRIVER_SPACES sums, chunk i's bases at row i and the totals at
 * row chunk_count. */
typedef struct litryn_driver_view
{
    const litryn_driver_chunk *chunks;
    size_t chunk_count;
    const litryn_u64 *identities;
    size_t identity_count;
    const litryn_driver_read *reads;
    size_t read_count;
    const unsigned char *values;
    const unsigned char *prefixes;
    size_t prefix_size;
    const size_t *bases;
} litryn_driver_view;

/* A sequence being staged beside the last one: committed whole, or destroyed leaving nothing. */
typedef struct litryn_driver_build
{
    litryn_allocator allocator;
    size_t prefix_size;
    litryn_vector chunks, identities, reads, values, prefixes;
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
/* The staged sequence, its bases derived; the build is left empty either way. */
litryn_result litryn_driver_build_commit(litryn_driver_build *b, litryn_driver_sequence **out);
void litryn_driver_build_destroy(litryn_driver_build *b);

void litryn_driver_sequence_hold(const litryn_driver_sequence *s);
void litryn_driver_sequence_drop(const litryn_driver_sequence *s);
litryn_driver_view litryn_driver_sequence_get(const litryn_driver_sequence *s);
/* What holding a sequence takes: its bytes. */
size_t litryn_driver_sequence_bytes(const litryn_driver_sequence *s);
/* The oracle: two sequences of the same chunks, identities, counts, reads and prefix values. */
bool litryn_driver_sequence_equal(const litryn_driver_sequence *a, const litryn_driver_sequence *b);

/* The reads of the chunk added last: chunk `chunk` of `last`'s, as they were, and its further
 * identities. */
litryn_result litryn_driver_build_reads(litryn_driver_build *b, const litryn_driver_sequence *last,
                                        size_t chunk);

/* What the authored update states it replaced: the nodes whose identities it lists, in any order.
 * Every chunk made from one of them is made again; every other node keeps its identity and its
 * bytes. */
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
    /* The value `name` reads now; *known false when it reads none. */
    litryn_result (*read)(void *user, litryn_u64 name, const unsigned char **value, size_t *length,
                          bool *known);
    /* Chunk `at` made again, `why` (LITRYN_DRIVER_NAMED, _READ, _HANDED) it is made, from the
     * prefix value handed into it (NULL for none) and the bases before it (LITRYN_DRIVER_SPACES
     * sums), appended to the build as one chunk (litryn_driver_build_chunk, then its reads); chunk
     * `at` of the last sequence is the one it replaces. *made false when the stage cannot make it
     * alone: then it computes whole. */
    litryn_result (*make)(void *user, litryn_driver_build *build, size_t at, unsigned why,
                          const void *prefix, const size_t *bases, bool *made);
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
    /* Chunks made and taken; of the made ones, those the change named and those a changed read
     * made dirty; and the reads checked. */
    size_t made, taken, replaced, read_dirty, reads;
} litryn_driver_report;

/* The walk: the chunks the change names and those a changed read makes dirty are made again, each
 * later one too while what the build hands on (the prefix value and the absolute spaces' sums)
 * differs from what the last sequence handed on there; every other chunk is taken. *out is the new
 * sequence, the last one held again when every made chunk equals the one it replaced; NULL with
 * LITRYN_DRIVER_WHOLE. A failure leaves nothing. */
litryn_result litryn_driver_walk(litryn_allocator allocator, const litryn_driver_sequence *last,
                                 const litryn_driver_change *change,
                                 const litryn_driver_stage *stage, litryn_driver_report *report,
                                 litryn_driver_sequence **out);
#endif
