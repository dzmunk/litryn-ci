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

/* Children of one body or paragraph in a region, records [first, end), that a lowering leaves out:
 * they are held lowered elsewhere. Each end of them is an edge (litryn_authored_run_edge). */
typedef struct litryn_authored_left_out
{
    size_t first, end;
} litryn_authored_left_out;

/* Where the children `run` of a region's `left_out` stand: before child `at` of those that `holds`,
 * the Content or Paragraph node made for what they are in, was given. */
typedef struct litryn_authored_left_place
{
    size_t run;
    litryn_authored_handle holds;
    size_t at;
} litryn_authored_left_place;

/* Complete current-CST children of one owner, the Source or a Content: records [first, end). Record
 * coordinates remain revision-local and are consumed only during private update staging. The
 * result's root Content holds what full lowering gives the owner's Content over those children,
 * at any depth, when each end of the region is an edge, beside a child on lines of its own
 * (litryn_authored_region_edge) or with one whose node is its own (litryn_authored_run_edge, of a
 * paragraph), but for the children `left_out` of bodies and paragraphs inside, in order and apart:
 * `places` (litryn_authored_left_place) says where those stand, those of one node together, in
 * order, and by that node's number. No flag of a node round them tells of an issue in them. */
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
/* Whether a lowering may leave out some of the children of the node at `entry`: a body, a
 * paragraph, or a mark that no arguments follow. */
bool litryn_authored_run_holder(const litryn_syntax_tree *syntax, size_t entry);
/* Whether children left out may start or end with the one at `entry`: with one that gives a node of
 * its own, no text that goes on past it, whatever stands beside it on its line; and of a body, no
 * `paragraph`, beside one as a region does. A body that ends with its paragraph has its words. */
bool litryn_authored_run_edge(const litryn_source *source, const litryn_syntax_tree *syntax,
                              size_t entry, bool paragraph);

litryn_result litryn_authored_lower_region(litryn_allocator allocator, const litryn_source *source,
                                           const litryn_syntax_tree *syntax,
                                           litryn_source_id source_id,
                                           const litryn_authored_syntax_region *region,
                                           litryn_authored_lower_measurement *measurement,
                                           litryn_authored_result **out_result);

#endif
