#ifndef LITRYN_TYPESETTING_SHAPE_H
#define LITRYN_TYPESETTING_SHAPE_H
#include "litryn/vector.h"
#include "typesetting.h"

/* Each published piece holds a reference. A changed string pool needs
 * a block with fresh keys, independent of the held glyph records. */
struct litryn_shape_run_block
{
    litryn_vector records;
    size_t references;
};

litryn_result litryn_shape_take_runs(litryn_vector *, litryn_shape_run_block **);
void litryn_shape_drop_runs(litryn_shape_run_block *);
void litryn_shape_drop_pieces(litryn_vector *);

/* Matching pairs name runs of paragraphs with one shift of bytes and
 * items, including the paragraphs made fresh (their shifts are zero).
 * from indexes the old or the freshly shaped paragraphs, at the result. */
typedef struct litryn_shape_segment
{
    size_t from, at, count, byte, item;
    bool made, has_caps;
} litryn_shape_segment;

typedef struct litryn_shape_counts
{
    size_t scalar, grapheme, run, glyph, cluster;
} litryn_shape_counts;

/* A paragraph whose leading records stay in the earlier shaping. The
 * paragraph and its runs themselves always belong to the new shaping. */
typedef struct litryn_shape_head
{
    size_t paragraph, prior;
    litryn_shape_counts first, count;
} litryn_shape_head;

/* The fresh paragraph and run records are numbered in the compact
 * storage after omitting the heads. Return to result numbers in the pieces. */
litryn_result litryn_shape_fresh_pieces(litryn_vector *, litryn_typesetting_piece,
                                        litryn_typesetting_paragraph *,
                                        const litryn_typesetting_view *, const litryn_shape_head *,
                                        size_t);
litryn_result litryn_shape_add_pieces(litryn_vector *pieces, const litryn_typesetting_view *,
                                      litryn_shape_segment *, size_t *next_styled,
                                      litryn_shape_counts first, litryn_shape_counts delta,
                                      litryn_shape_run_block *rekeyed, size_t key_start,
                                      litryn_stage_count *);

/* Operation-local copied shaper output. Initial shaping and boundary services
 * may use these shared validation/publication mechanics; no result layout leaks. */
typedef struct litryn_shape_output
{
    litryn_vector wire;
    litryn_u32 units_per_em, capabilities;
} litryn_shape_output;

/* Unchanged ends with equal joining context outside the changed text. Only
 * consulted while a later one is made from it. */
typedef struct litryn_shape_context
{
    const litryn_typesetting_view *view;
    litryn_typesetting_paragraph was;
    size_t next, start, length, changed, end;
    size_t alike; /* End of identical scalar records relative to their paragraphs. */
} litryn_shape_context;

litryn_shape_context litryn_shape_context_of(const litryn_typesetting_view *, size_t previous,
                                             const litryn_typesetting_paragraph *,
                                             const litryn_typesetting_scalar *);
litryn_typesetting_run_view litryn_shape_context_run(litryn_shape_context *,
                                                     const litryn_typesetting_shape_request *,
                                                     bool *partial);
bool litryn_shape_certified(const litryn_shape_output *, size_t relative, litryn_u32 hazards);

/* After matching the run and its style, try to shape just the changed
 * interval with both cut points certified. A false result needs a full run. */
litryn_result litryn_shape_splice(const litryn_shape_context *, const litryn_typesetting_run_view *,
                                  const litryn_typesetting_shape_request *,
                                  const litryn_typesetting_scalar *, size_t,
                                  const litryn_typesetting_request *, litryn_shape_output *,
                                  litryn_typesetting_work *, litryn_typesetting_outcome *outcome,
                                  litryn_shape_counts *head, bool *taken);
litryn_result litryn_shape_replay(const litryn_typesetting_view *,
                                  const litryn_typesetting_run_view *, litryn_shape_output *);

/* scalars: records of `stride` bytes whose byte start is at `byte_offset`, `byte_width` bytes wide
 * (a litryn_u32 or a size_t). */
litryn_result litryn_shape_collect(litryn_shape_output *output,
                                   const litryn_typesetting_shape_request *request,
                                   const void *scalars, size_t scalar_count, size_t stride,
                                   size_t byte_offset, size_t byte_width,
                                   litryn_typesetting_shape_fn shape, void *user,
                                   litryn_typesetting_outcome *outcome);

/* Walk already-validated wire clusters in increasing input byte order. The
 * neutral byte domain may be logical itemization or transformed display text. */
typedef struct litryn_shape_cluster
{
    size_t byte_start, byte_length, first_glyph, glyph_count;
    litryn_u32 flags;
} litryn_shape_cluster;

void litryn_shape_cluster_next(const litryn_typesetting_shaper_glyph *wire, size_t count, bool rtl,
                               size_t byte_length, size_t *cursor, litryn_shape_cluster *out);

/* The text a margin note joins (litryn_typesetting_run.joins_next) as its shaper reads it: the
 * note's U+FFFC given as U+2060 WORD JOINER (three bytes alike), a default-ignorable that pair
 * positioning and ligature matching skip, so the text either side shapes as without the note. */
typedef struct litryn_shape_joined
{
    litryn_vector bytes;  /* unsigned char: the text [lo, hi), each note as U+2060. */
    litryn_vector starts; /* litryn_u32: each shaped scalar's start in `bytes`. */
    litryn_typesetting_text_slice pre, post; /* The context outside [lo, hi), as it stands. */
} litryn_shape_joined;

litryn_result litryn_shape_joined_init(litryn_shape_joined *joined, litryn_allocator allocator);
void litryn_shape_joined_destroy(litryn_shape_joined *joined);

/* Rewrites q, whose utf8 is the logical text and whose logical range lies in [lo, hi), within its
 * context, to read [lo, hi) from joined's copy, every OBJECT scalar of `scalars` (those covering
 * [lo, hi) exactly, absolute starts, each three bytes) given as U+2060, and its context outside
 * [lo, hi) from the logical text as slices. joined->starts then holds what litryn_shape_collect
 * reads as the shaped scalars' starts (stride and width sizeof(litryn_u32), offset zero). */
litryn_result litryn_shape_joined_request(litryn_shape_joined *joined,
                                          const litryn_typesetting_scalar *scalars,
                                          size_t scalar_count, size_t lo, size_t hi,
                                          litryn_typesetting_shape_request *q);

/* Append an already-validated complete range (or a proved whole-cluster prefix).
 * Wire cluster starts are relative to run.logical_start. Caller staging owns
 * rollback on failure. run receives vector ranges; clusters refer to run_index. */
litryn_result litryn_shape_publish(const litryn_typesetting_shaper_glyph *wire, size_t count,
                                   size_t run_index, litryn_typesetting_run *run,
                                   litryn_vector *glyphs, litryn_vector *clusters);
#endif
