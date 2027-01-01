#ifndef LITRYN_PARAGRAPH_SEARCH_ORACLE_H
#define LITRYN_PARAGRAPH_SEARCH_ORACLE_H

#include "paragraph_optimizer_internal.h"

/* The line search's test oracle (litryn_paragraph_interactive_options.retirement_oracle): the lines
 * a decision of the search rests on, composed exactly and counted where they differ (report
 * retirement_oracle_*). The search asks for each line from byte `start` to candidate `ci`. */

/* With the oracle, the lines of `count` states from `first`, none of which the search composes
 * (dead starts): each must overflow by at least `bound`. */
litryn_result litryn_optimizer_oracle_dead(litryn_optimizer_builder *, size_t ci, size_t start,
                                           size_t first, size_t count, litryn_layout_unit bound);

/* With the oracle, the lines of `count` states from `first`, all refused unseen as too short: the
 * pass must refuse each. */
litryn_result litryn_optimizer_oracle_short(litryn_optimizer_builder *, size_t ci, size_t start,
                                            size_t first, size_t count);

/* A fast line (from the index or a compact prefix, in `edge`): the facts its overflow and score
 * read are the same, its protrusion's allowances and target among them. */
litryn_result litryn_optimizer_oracle_facts(litryn_optimizer_builder *, size_t ci, size_t start,
                                            const litryn_compose_prefix *prefix, size_t lines,
                                            const litryn_optimizer_evaluated *edge);

/* A group the search retired: its start, a state, the midpoint candidate and what a line gains by
 * running on past it (retirement_point.gain). */
typedef struct litryn_optimizer_oracle_retired
{
    size_t byte, state, midpoint;
    litryn_layout_unit joined;
} litryn_optimizer_oracle_retired;

/* With the oracle, each group retired at the midpoint `start`, held to the discharge the line from
 * there to `ci` gave, or was told to give: whether it is `fast`, its `estimate`, and what the
 * longer line may have `lost` of it, which the estimate leaves out. */
litryn_result litryn_optimizer_oracle_discharges(litryn_optimizer_builder *,
                                                 const litryn_optimizer_oracle_retired *retired,
                                                 size_t count, size_t start, size_t ci, bool fast,
                                                 litryn_layout_unit estimate,
                                                 litryn_layout_unit lost);

#endif
