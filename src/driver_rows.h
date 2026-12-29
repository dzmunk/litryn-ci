#ifndef LITRYN_DRIVER_ROWS_H
#define LITRYN_DRIVER_ROWS_H
#include "chunk_driver.h"
#include "edit_map.h"

/* A driver stage with one chunk per row. Space zero counts the rows, every
 * other space what the stage says of each. A reader finds in them what is
 * before a row, and the row something is in, as in every sequence
 * (litryn_driver_sequence_bases, litryn_driver_sequence_find). A change replaces
 * nonempty ranges of the last sequence. Chunks outside them can move but
 * retain their names. Only the driver decides when a prefix has settled. */
typedef struct litryn_rows
{
    litryn_driver_sequence *sequence;
    litryn_u64 names;
} litryn_rows;

typedef struct litryn_row_writer litryn_row_writer;

typedef struct litryn_row_stage
{
    litryn_allocator scratch, store;
    size_t count, prefix_size;
    const void *initial;
    const litryn_driver_records *records;
    /* user, ids, shape, equal and verify. Rows have no named reads. */
    litryn_driver_stage stage;
    /* Emit exactly length rows starting at first, in current numbering.
     * The prefix is bytes and need not be aligned. */
    litryn_result (*make)(void *user, litryn_row_writer *writer, size_t first, size_t length,
                          const void *prefix);
} litryn_row_stage;

/* Count inputs visited while making rows. Visits in the independent
 * verification builds do not enter the stage's work. */
void litryn_row_visited(litryn_row_writer *writer, size_t count);

/* One row, which counts one in space zero. */
litryn_result litryn_row_emit(litryn_row_writer *writer, const void *record,
                              const size_t count[LITRYN_DRIVER_SPACES], litryn_u64 flags,
                              const void *prefix);
/* With last, remade (optional) receives the edit ranges including any rows
 * reached by prefix changes. Without last the stage builds every row. */
litryn_result litryn_rows_build(const litryn_row_stage *stage, const litryn_rows *last,
                                const litryn_edit_range *changes, size_t count,
                                litryn_vector *remade, litryn_stage_count *work, litryn_rows *out);

/* A reader with one result per row can store them in the blocks of their
 * driver sequence. Each block is a list of slices in order. A kept slice
 * names [first, first + count) in an earlier block. A new one has block
 * SIZE_MAX and first zero. Only the driver's remade rows are new. */
typedef struct litryn_row_slice
{
    size_t block, first, count;
} litryn_row_slice;

typedef litryn_result (*litryn_row_block_fn)(void *user, size_t first, size_t end,
                                             const litryn_row_slice *slices, size_t count);

/* Project the driver's remade ranges on the current block boundaries. Ends
 * are the past-the-last row numbers supplied to the last walk's callback.
 * Without a last walk (ends NULL and no edits) every row is new. */
litryn_result litryn_rows_project(const litryn_rows *rows, const size_t *ends, size_t blocks,
                                  const litryn_edit_range *remade, size_t count,
                                  litryn_row_block_fn visit, void *user);

/* A dependent stage can take whole rows proved unchanged by its input. At the start
 * they are the first rows of one sequence, at the end the last of another (possibly
 * the same one). Empty edges have no source. */
typedef struct litryn_row_edge
{
    const litryn_rows *source;
    size_t count;
} litryn_row_edge;

/* Only for independent rows of one stage, with no prefix, named inputs or published ids.
 * The input supplies both proofs, including all settings read by the stage. Make just the
 * gap between them. Under verify, compare with a fresh build of every row. */
litryn_result litryn_rows_derive(const litryn_row_stage *stage, litryn_row_edge head,
                                 litryn_row_edge tail, litryn_stage_count *work, litryn_rows *out);

/* What tells which rows of a last sequence stand, as they are, for rows now. */
typedef struct litryn_row_matcher
{
    void *user;
    /* Whether the last row `was` stands for row `now`. */
    litryn_result (*stands)(void *user, size_t was, size_t now, bool *stands);
    /* Optional. The first possible previous row in [from, end), SIZE_MAX
     * for none. On entry *was is a failed position there, else end.
     * The driver checks a candidate with stands and continues past it
     * on failure, so an index can return a hash hit alone. */
    litryn_result (*candidate)(void *user, size_t now, size_t from, size_t end, size_t *was);
    /* Preserve pure insertions for a reader of the edit index. A driver build instead
     * needs a nonempty row of the previous sequence to replace. */
    bool insertions;
} litryn_row_matcher;

/* The changes that make `was` last rows, one at least, the `now` rows, appended to `changes` (of
 * litryn_edit_range, empty) as litryn_rows_build takes them. The rows that stand at both ends
 * are kept, and of those between them each that stands in order. A row put in between two that
 * stand replaces one of them too unless the reader takes pure insertions. */
litryn_result litryn_rows_match(const litryn_row_matcher *matcher, size_t was, size_t now,
                                litryn_vector *changes);
/* Previous rows of the rows [first, end), in their own numbering, or SIZE_MAX
 * for rows made anew. The caller supplies one possible origin or SIZE_MAX for
 * each, in previous[0, end - first). Check these first. For the rest, ask about
 * the row the input came from, or apply the same ordered match as above within
 * each replacement, with missing rows unable to stand. Only stands is needed,
 * not candidate. Each true answer is an accepted pair. No allocation. */
litryn_result litryn_rows_match_range(const litryn_row_matcher *matcher,
                                      const litryn_edit_index *change, size_t first, size_t end,
                                      size_t *previous);
/* Trim the edges of a replacement to rows that are other than the one at
 * the corresponding position, as the stage's equal says of two rows. Keep
 * the input interval, which now begins at first after accounting for all
 * preceding replacements. */
typedef litryn_result (*litryn_row_equal_fn)(void *user, const litryn_driver_chunk *,
                                             const litryn_driver_chunk *, bool *equal);
litryn_result litryn_rows_tighten(const litryn_rows *last, const litryn_rows *rows,
                                  litryn_row_equal_fn equal, void *user, litryn_edit_range input,
                                  size_t first, litryn_edit_range *remade);
#endif
