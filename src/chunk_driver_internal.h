#ifndef LITRYN_CHUNK_DRIVER_INTERNAL_H
#define LITRYN_CHUNK_DRIVER_INTERNAL_H
#include "chunk_driver.h"
#include "chunk_key_index.h"
#include <stddef.h>
#include <stdint.h>

/* Order labels lie in (0, LABEL_END); a build made whole spaces its chunks' LABEL_SPACING apart. */
#define LABEL_END ((litryn_u64)1 << 62)
#define LABEL_SPACING ((litryn_u64)1 << 32)

/* Every record the driver lays out starts at an address aligned for any type. */
#define ALIGN _Alignof(max_align_t)

static inline size_t rounded(size_t size)
{
    return size > SIZE_MAX - (ALIGN - 1) ? SIZE_MAX : (size + ALIGN - 1) / ALIGN * ALIGN;
}

/* One allocation holding the further identities, reads and prefix values of chunks made
 * together: held by each chunk entry naming one of them, given back when the last goes. */
typedef struct batch
{
    litryn_allocator allocator;
    size_t references, bytes;
    const litryn_driver_records *records; /* How its chunks' records are held. */
} batch;

/* A chunk's further identities, reads, read values and the prefix value it hands on, laid out
 * after this header in that order, the prefix at `prefix_at` from its start; and its id and
 * record. */
typedef struct extra
{
    batch *owner;
    size_t bytes;
    size_t identity_count, read_count, value_length, prefix_at;
    litryn_u64 id;
    const void *record; /* Held by each entry naming this extra. */
} extra;

/* A chunk's entry in its sequence's persistent sequence: its counts, its own node's identity and
 * what else it holds (NULL for a chunk of one node, no reads and no prefix value). */
typedef struct entry
{
    size_t count[LITRYN_DRIVER_SPACES];
    litryn_u64 identity;
    litryn_u64 label; /* Its order label: labels increase with the chunks' positions. */
    litryn_u64 flags;
    const extra *extra;
} entry;

/* The same ordering and splice operations serve all three indexes. Only stages with a
 * record key allocate the third tree. */
enum
{
    NODES,
    READS,
    RECORDS,
    INDEX_COUNT
};

typedef struct sequence_index
{
    const litryn_key_node *tree[INDEX_COUNT];
} sequence_index;

struct litryn_driver_sequence
{
    litryn_allocator allocator;
    size_t references, allocation, prefix_size, extra_bytes;
    litryn_blocks chunks;
    sequence_index index;
    const unsigned char *prefix; /* Handed into the first chunk; NULL for zero prefix_size. */
    const litryn_driver_records *records;
    const litryn_u64 *gone; /* The last sequence's ids it holds no more (the report's `gone`). */
    size_t gone_count;
};

static inline const unsigned char *extra_base(const extra *x)
{
    return (const unsigned char *)(const void *)x;
}

static inline const litryn_u64 *extra_identities(const extra *x)
{
    return (const litryn_u64 *)(const void *)(extra_base(x) + rounded(sizeof(extra)));
}

static inline const litryn_driver_read *extra_reads(const extra *x)
{
    return (const litryn_driver_read *)(const void *)(extra_identities(x) + x->identity_count);
}

static inline bool record_key(const litryn_driver_records *records, const void *record, size_t i,
                              litryn_u64 *key)
{
    return record && records && records->key && records->key(records->user, record, i, key);
}

static inline litryn_u64 label_of(const litryn_blocks *chunks, size_t chunk)
{
    return ((const entry *)litryn_blocks_get(chunks, chunk))->label;
}

/* The chunk of the sequence labelled `label`, which its index names: found by the labels' fold in
 * time logarithmic in the chunks. */
static inline size_t labelled(const litryn_driver_sequence *s, litryn_u64 label)
{
    return litryn_blocks_find_previous_minimum(&s->chunks, s->chunks.count, label + 1);
}

/* Last chunks [at, end) replaced by the new sequence's [made_at, made_at + made), made from or
 * reading other keys than they did, or more or fewer. */
typedef struct splice
{
    size_t at, end, made_at, made;
} splice;

/* A made chunk waiting to be placed: its further identities, reads and prefix value in the
 * build's vectors; its record, held by the build, and the id of the chunk it stands for when
 * backdated. */
typedef struct pending
{
    size_t count[LITRYN_DRIVER_SPACES];
    litryn_u64 identity;
    size_t first_identity, identity_count, first_read, read_count;
    const void *record;
    litryn_u64 id, label, flags;
    size_t retained; /* One plus the old index explicitly claimed during the walk. */
    bool backdated;
} pending;

/* A candidate a made chunk may stand for: a replaced chunk's shape and index. */
typedef struct candidate
{
    union
    {
        litryn_u64 shape; /* Until matching finishes. */
        bool matched;     /* After matching, indexed by the old position. */
    };

    size_t chunk;
    /* Zero until claimed. Then the first index past a run of claimed
     * candidates, possibly itself claimed by a later match. */
    size_t next;
} candidate;

/* The walk's state: the build, the sums handed on so far and the prefix value, whether every chunk
 * made equals the one it replaced and is made from and reads what it did, the runs made from or
 * reading other keys (splice, ascending), and the bytes of the replaced chunks' extras. The last
 * chunks [region, region_end) are those the build's waiting chunks replace (`region` SIZE_MAX with
 * none waiting); `gone` the replaced ids no made chunk stands for. */
typedef struct litryn_driver_pass
{
    litryn_allocator scratch;
    const litryn_driver_sequence *last;
    const litryn_driver_stage *stage;
    litryn_driver_build build;
    size_t sums[LITRYN_DRIVER_SPACES];
    unsigned char *handed; /* prefix_size bytes; NULL for zero. */
    bool same, index_same;
    litryn_vector splices;
    size_t replaced_bytes;
    size_t region, region_end;
    litryn_vector gone, candidates;
    litryn_u64 label;      /* The label of the build's last chunk, placed or waiting; 0 for none. */
    litryn_vector crowded; /* The first chunks of made runs given no free label (relabel). */
    litryn_vector found;   /* Chunks named or with changed reads, ordered by position. */
    litryn_vector named;   /* The chunks the last make named (litryn_driver_build_name). */
    litryn_driver_report *report;
} walk;

/* Old occurrences left unmatched, ascending by index. An id of zero marks
 * an occurrence a later replacement has claimed. */
typedef struct displaced
{
    size_t index;
    litryn_u64 id;
} displaced;

void litryn_driver_chunk_of(const litryn_driver_sequence *s, const entry *e, size_t index,
                            litryn_driver_chunk *out);
bool litryn_driver_same_chunk(const litryn_driver_chunk *x, const litryn_driver_chunk *y,
                              size_t prefix_size);
void litryn_driver_made_chunk(const litryn_driver_build *b, size_t i, litryn_driver_chunk *out);
bool litryn_driver_same_keys(const litryn_driver_records *, const litryn_driver_chunk *,
                             const litryn_driver_chunk *);
litryn_result litryn_driver_label(walk *, splice, size_t waiting, bool keyed);
litryn_result litryn_driver_backdate(walk *w);
size_t litryn_driver_unclaimed(litryn_vector *gone);

/* How a walk's index is made: the last one's held again (`shared`); or the last one's with the
 * splices' keys and the relabelled chunks' moved; or, with no `last`, made from the chunks.
 * `crowded`: the first chunks of made runs given no free label (relabel), ascending. `gone`: the
 * last sequence's ids the new one holds no more. `relabelled`: the chunks labelled again. */
typedef struct index_from
{
    const litryn_driver_sequence *last;
    bool shared;
    const splice *splices;
    size_t count;
    const size_t *crowded;
    size_t crowded_count;
    litryn_allocator scratch;
    const displaced *gone;
    size_t gone_count;
    size_t relabelled;
    size_t index_ops;
} index_from;

litryn_result litryn_driver_index_make(litryn_driver_build *b, index_from *from,
                                       sequence_index *out);
void litryn_driver_index_drop(litryn_allocator a, sequence_index *index);

#endif
