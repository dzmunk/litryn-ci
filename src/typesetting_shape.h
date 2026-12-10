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

/* Append an already-validated complete range (or a proved whole-cluster prefix).
 * Wire cluster starts are relative to run.logical_start. Caller staging owns
 * rollback on failure. run receives vector ranges; clusters refer to run_index. */
litryn_result litryn_shape_publish(const litryn_typesetting_shaper_glyph *wire, size_t count,
                                   size_t run_index, litryn_typesetting_run *run,
                                   litryn_vector *glyphs, litryn_vector *clusters);
#endif
