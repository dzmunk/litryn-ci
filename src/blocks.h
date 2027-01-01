#ifndef LITRYN_BLOCKS_H
#define LITRYN_BLOCKS_H
#include "litryn/vector.h"
#include <stdint.h>

/* Private immutable AoS payload blocks of a fixed greatest capacity. Persistent index leaves
 * own dense ranges of these descriptors; internal nodes own only child nodes. */
#define LITRYN_BLOCK_CAPACITY 128u
/* Where two parts of a sequence meet, neighbouring views of so many entries together or fewer are
 * copied into one block of their size, and so is a view of less than half of its block. However
 * often a finished sequence of n entries was put together from parts of others, it has at most
 * 2 * n / (LITRYN_BLOCK_JOINED + 1) + 2 views, whose blocks have room for 2 * n entries and one
 * block's more: only the view where a part was cut last, at the sequence's end, may be smaller
 * until something follows it. An entry is copied as it is, so it says nothing of its place. */
#define LITRYN_BLOCK_JOINED (LITRYN_BLOCK_CAPACITY / 2u)
/* An entry's measured amounts: the sums, which never wrap (an entry that would make one is
 * refused), and after them one displacement, which adds modulo its width. */
#define LITRYN_BLOCK_SUMS 8u
#define LITRYN_BLOCK_DISPLACEMENT LITRYN_BLOCK_SUMS
#define LITRYN_BLOCK_METRICS (LITRYN_BLOCK_SUMS + 1u)
/* An index leaf holds so many views at most, and has room for those it holds alone. */
#define LITRYN_BLOCK_VIEW_LEAF_CAPACITY 16u
/* A sequence not finished yet keeps so many blocks at most outside its index, so that reading it
 * costs the index's depth too, however long it is. */
#define LITRYN_BLOCK_PENDING_VIEWS (2u * LITRYN_BLOCK_VIEW_LEAF_CAPACITY)
#define LITRYN_BLOCK_CURSOR_DEPTH 128u
/* A prefix inside a block measures fewer than this many entries on each side of its view's start
 * when the block's marks (blocks.c) cost at most a seventh of its payload at this stride, that is
 * for entries of at least 7 * LITRYN_BLOCK_METRICS * sizeof(size_t) / LITRYN_BLOCK_MARK_STRIDE
 * bytes, or its entries hold records of their own; smaller entries take a longer stride. */
#define LITRYN_BLOCK_MARK_STRIDE 8u

/* An entry's measure, summed over a range: up to eight counts the sequence chooses (the syntax
 * records': byte widths, syntax nodes or tokens, diagnostics), a displacement (how far the next
 * entry stands past this one where the order may turn back: the sum before an entry is where it
 * stands, and no entry is found by it), the least of one more number and the greatest of another,
 * and flags folded by OR, so a range's summary tells whether some entry in it has one. */
typedef struct litryn_block_metric
{
    size_t sum[LITRYN_BLOCK_METRICS];
    uint64_t minimum, maximum;
    uint64_t flags;
} litryn_block_metric;

typedef litryn_block_metric (*litryn_block_measure)(const void *entry);
/* An entry that holds references: `hold` takes one more of each when a block takes a copy of the
 * entry, `let_go` gives them back when the block holding it is reclaimed. Neither may fail. */
typedef void (*litryn_block_entry_hook)(void *entry);
typedef struct litryn_block litryn_block;
typedef struct litryn_block_index litryn_block_index;

typedef struct litryn_block_view
{
    litryn_block *block;
    size_t first, count;
    litryn_block_metric total;
} litryn_block_view;

typedef struct litryn_blocks_work
{
    size_t payload_records_appended, payload_records_copied;
    size_t payload_records_joined; /* Copied with their neighbours into one block. */
    size_t descriptors_visited, descriptors_created;
    size_t boundary_records_measured;
    size_t index_nodes_visited, index_nodes_created, shared_subtrees;
    size_t index_retains, index_releases, index_nodes_reclaimed;
    size_t payload_retains, payload_releases, payload_blocks_reclaimed;
    size_t query_index_nodes, query_descriptors, query_records_measured;
    size_t validation_index_nodes, validation_descriptors, validation_records;
} litryn_blocks_work;

typedef struct litryn_blocks_index_info
{
    size_t records, views, leaves, nodes, height;
    size_t room; /* The entries the views' blocks have room for, a block counted by each view. */
} litryn_blocks_index_info;

typedef struct litryn_blocks
{
    litryn_block_index *root;
    litryn_vector pending;
    litryn_allocator allocator;
    size_t entry_size;
    litryn_block_measure measure;
    litryn_block_entry_hook hold, let_go;
    size_t count;
    size_t total[LITRYN_BLOCK_METRICS];
    uint64_t flags; /* Every entry's, folded. */
    litryn_blocks_work work;
    size_t fail_retain_countdown; /* Private deterministic failure injection. */
} litryn_blocks;

typedef struct litryn_blocks_cursor
{
    const litryn_blocks *blocks;
    const litryn_block_index *path[LITRYN_BLOCK_CURSOR_DEPTH];
    size_t depth, index, view, offset;
    const litryn_block_index *leaf;
    litryn_blocks_work *work;
} litryn_blocks_cursor;

litryn_result litryn_blocks_init(litryn_blocks *blocks, litryn_allocator allocator,
                                 size_t entry_size, litryn_block_measure measure);
/* As litryn_blocks_init, for entries holding references (litryn_block_entry_hook): both hooks or
 * neither. */
litryn_result litryn_blocks_init_held(litryn_blocks *blocks, litryn_allocator allocator,
                                      size_t entry_size, litryn_block_measure measure,
                                      litryn_block_entry_hook hold, litryn_block_entry_hook let_go);
/* A sequence of its own holding every entry of `of`, a finished one, and sharing all its blocks. */
litryn_result litryn_blocks_init_shared(litryn_blocks *blocks, const litryn_blocks *of);
void litryn_blocks_destroy(litryn_blocks *blocks);
litryn_result litryn_blocks_finish(litryn_blocks *blocks);
litryn_result litryn_blocks_append(litryn_blocks *blocks, const void *entry);
litryn_result litryn_blocks_copy(litryn_blocks *blocks, const litryn_blocks *old, size_t first,
                                 size_t count);
/* Appended and shared counts have the same limits. If any sum but the displacement would
 * overflow, sharing returns LITRYN_ERROR_OVERFLOW and leaves both
 * sequences' logical contents intact. */
litryn_result litryn_blocks_share(litryn_blocks *blocks, const litryn_blocks *old, size_t first,
                                  size_t count);
/* Whether `blocks` may share `old`'s records (litryn_blocks_share): one allocator and one record
 * form. */
bool litryn_blocks_can_share(const litryn_blocks *blocks, const litryn_blocks *old);
size_t litryn_blocks_range_views(const litryn_blocks *blocks, size_t first, size_t count);
size_t litryn_blocks_view_count(const litryn_blocks *blocks);
const void *litryn_blocks_get(const litryn_blocks *blocks, size_t index);
/* The same of a sequence not finished yet, the last entries in time the nearer. */
const void *litryn_blocks_made(const litryn_blocks *blocks, size_t index);
const void *litryn_blocks_get_counted(const litryn_blocks *blocks, size_t index,
                                      litryn_blocks_work *work);
void litryn_blocks_prefix(const litryn_blocks *blocks, size_t index,
                          size_t prefix[LITRYN_BLOCK_METRICS]);
void litryn_blocks_prefix_counted(const litryn_blocks *blocks, size_t index,
                                  size_t prefix[LITRYN_BLOCK_METRICS], litryn_blocks_work *work);

/* An entry with the entries lying together with it, `run` holding [first, first + count), and the
 * totals preceding the entry itself: by its index, or by a unit of a sum it contains (below that
 * sum's total), in a sequence not finished yet too, the last entries the nearer. One descent finds
 * them all. */
typedef struct litryn_blocks_place
{
    const void *run;
    size_t first, count, index;
    size_t prefix[LITRYN_BLOCK_METRICS];
} litryn_blocks_place;

void litryn_blocks_place_at(const litryn_blocks *blocks, size_t index, litryn_blocks_place *out);
void litryn_blocks_place_of(const litryn_blocks *blocks, size_t metric, size_t unit,
                            litryn_blocks_place *out);
/* Moves a place, one of `blocks` or none (run NULL), to the entry containing a unit of a sum: by a
 * few entries lying together with it, else by a descent. */
void litryn_blocks_place_near(const litryn_blocks *blocks, size_t metric, size_t unit,
                              litryn_blocks_place *place);
/* Entry containing a unit of a sum, or count if unit == total. */
size_t litryn_blocks_find(const litryn_blocks *blocks, size_t metric, size_t unit);
size_t litryn_blocks_find_counted(const litryn_blocks *blocks, size_t metric, size_t unit,
                                  litryn_blocks_work *work);
/* The last entry before `before` whose measured minimum is less than `ceiling`, or whose measured
 * flags meet `mask`; SIZE_MAX for none. In a sequence not finished yet too. */
size_t litryn_blocks_find_previous_minimum(const litryn_blocks *blocks, size_t before,
                                           uint64_t ceiling);
size_t litryn_blocks_find_previous_minimum_counted(const litryn_blocks *blocks, size_t before,
                                                   uint64_t ceiling, litryn_blocks_work *work);
size_t litryn_blocks_find_previous_flagged(const litryn_blocks *blocks, size_t before,
                                           uint64_t mask);
/* The last entry whose measured minimum is less than `ceiling`, where each entry's is more than the
 * one's before it, and *entry, that entry until the blocks change; SIZE_MAX and NULL for none. */
size_t litryn_blocks_find_rising(const litryn_blocks *blocks, uint64_t ceiling, const void **entry);
/* First entry at or after `from` whose measured flags meet `mask`; SIZE_MAX for none. */
size_t litryn_blocks_find_flagged(const litryn_blocks *blocks, size_t from, uint64_t mask);
/* What entries [first, first + count) measure together, of a sequence not finished yet too: their
 * least, their greatest and their flags, the sums left zero. Of none, UINT64_MAX and zeros. */
litryn_block_metric litryn_blocks_bounds(const litryn_blocks *blocks, size_t first, size_t count);
/* How many entries of `a` from i on lie where those of `b` from j on do, shared
 * (litryn_blocks_share): up to the end of what holds them in both, 0 where they lie apart. */
size_t litryn_blocks_together(const litryn_blocks *a, size_t i, const litryn_blocks *b, size_t j);
litryn_result litryn_blocks_cursor_begin(const litryn_blocks *blocks, size_t index,
                                         litryn_blocks_cursor *cursor);
const void *litryn_blocks_cursor_get(const litryn_blocks_cursor *cursor);
bool litryn_blocks_cursor_next(litryn_blocks_cursor *cursor);
/* The cursor's entry and those after it that lie together in its block, entry_size bytes apart:
 * the first, and in *count their number (NULL and zero at the end). */
const void *litryn_blocks_cursor_span(const litryn_blocks_cursor *cursor, size_t *count);
litryn_result litryn_blocks_index_info_get(const litryn_blocks *blocks,
                                           litryn_blocks_index_info *out);
/* Oracle: every node's counts, sums and height recomputed from its children and compared. */
litryn_result litryn_blocks_check(const litryn_blocks *blocks);
litryn_result litryn_blocks_check_counted(const litryn_blocks *blocks, litryn_blocks_work *work);
/* The work done between two counts: after less before. */
litryn_blocks_work litryn_blocks_work_delta(litryn_blocks_work after, litryn_blocks_work before);
void litryn_blocks_test_fail_retain(litryn_blocks *blocks, size_t retain_ordinal);
/* Test hook: shifts the root's stored sum of one metric by delta, so the check finds the summary
 * its children disagree with. */
litryn_result litryn_blocks_test_adjust_root_sum(litryn_blocks *blocks, size_t metric,
                                                 ptrdiff_t delta);
#endif
