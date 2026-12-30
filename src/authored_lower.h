#ifndef LITRYN_AUTHORED_LOWER_H
#define LITRYN_AUTHORED_LOWER_H

#include "authored_measure.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"

/* Canonical lowering and bounded region lowering share source authority. */
litryn_result
litryn_authored_lower_full_measured(litryn_allocator allocator, const litryn_source *source,
                                    const litryn_syntax_tree *syntax, litryn_source_id source_id,
                                    litryn_authored_lower_measurement *out_measurement,
                                    litryn_authored_result **out_result);

/* Children of one body in a region, records [first, end), that a lowering leaves out: they are held
 * lowered elsewhere. Each end of them is an edge, as a region's are. */
typedef struct litryn_authored_left_out
{
    size_t first, end;
} litryn_authored_left_out;

/* Where the children `run` of a region's `left_out` stand: before child `at` of those that
 * `content`, the Content node made for their body, was given. */
typedef struct litryn_authored_left_place
{
    size_t run;
    litryn_authored_handle content;
    size_t at;
} litryn_authored_left_place;

/* Complete current-CST children of one owner, the Source or a Content: records [first, end). Record
 * coordinates remain revision-local and are consumed only during private update staging. The
 * result's root Content holds what full lowering gives the owner's Content over those children,
 * at any depth, when each end of the region is an edge (litryn_authored_region_edge), but for the
 * children `left_out` of bodies inside, in order and apart: `places` (litryn_authored_left_place)
 * says where those stand, those of one body together, in order, and by their Content node's
 * number. No flag of a node round them tells of an issue in them. */
typedef struct litryn_authored_syntax_region
{
    size_t first, end, owner;
    const litryn_authored_left_out *left_out;
    size_t left_out_count;
    litryn_vector *places;
} litryn_authored_syntax_region;

/* Whether a region may start or end beside a child of this kind: one on lines of its own, so that
 * no text run and no line, which says what stands alone on it (LANGUAGE §12 "Paragraphs"), goes on
 * past the edge. */
bool litryn_authored_region_edge(litryn_syntax_kind kind);

litryn_result litryn_authored_lower_region(litryn_allocator allocator, const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_source_id source_id,
                                           const litryn_authored_syntax_region *region,
                                           litryn_authored_lower_measurement *measurement,
                                           litryn_authored_result **out_result);

#endif
