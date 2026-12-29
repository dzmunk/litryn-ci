#ifndef LITRYN_TYPESETTING_SHAPE_H
#define LITRYN_TYPESETTING_SHAPE_H
#include "litryn/vector.h"
#include "typesetting.h"

/* Operation-local copied shaper output. Initial shaping and boundary services
 * may use these shared validation/publication mechanics; no result layout leaks. */
typedef struct litryn_shape_output
{
    litryn_vector wire;
    litryn_u32 units_per_em, capabilities;
} litryn_shape_output;

/* Whether the output has a cluster starting at `relative` whose flags are valid and free of
 * `hazards`. */
bool litryn_shape_certified(const litryn_shape_output *, size_t relative, litryn_u32 hazards);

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

/* The text a margin note joins (litryn_typesetting_run.joined) as its shaper reads it: the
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

/* A validated wire glyph as a record, its cluster to be numbered. */
litryn_typesetting_glyph litryn_shape_glyph(const litryn_typesetting_shaper_glyph *wire);

/* Append an already-validated complete range (or a proved whole-cluster prefix).
 * The records go cluster by cluster in logical order, whatever the run's direction, and a
 * cluster's glyphs in the wire's order: a run cut between two clusters is cut between their
 * glyphs too. Wire cluster starts are relative to run.logical_start, whose text is
 * `logical_length` bytes. Caller staging owns rollback on failure. run receives its first glyph
 * and cluster; clusters refer to run_index. */
litryn_result litryn_shape_publish(const litryn_typesetting_shaper_glyph *wire, size_t count,
                                   size_t run_index, size_t logical_length,
                                   litryn_typesetting_run *run, litryn_vector *glyphs,
                                   litryn_vector *clusters);
#endif
