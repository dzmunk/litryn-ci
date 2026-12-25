#ifndef LITRYN_PARAGRAPH_SCORE_H
#define LITRYN_PARAGRAPH_SCORE_H
#include "paragraph_optimizer_internal.h"
litryn_result litryn_optimizer_score_line(litryn_optimizer_builder *,
                                          const litryn_optimizer_candidate *,
                                          const litryn_justification_line *,
                                          const litryn_line_compose_line *,
                                          const litryn_paragraph_expansion_line *,
                                          const litryn_paragraph_tracking_line *,
                                          litryn_optimizer_state *, size_t);
/* Whether state a is preferred to z: overflow, then score and its parts, then the counts.
 *
 * The search compares only states that descend from one frontier; no decision may read an
 * absolute total or a bound from outside that set. A resumed search (PARAGRAPH_OPTIMIZATION
 * "Resumed search") relies on it: where its frontier equals a kept one but for one offset of every
 * total, each comparison of two of its totals is the kept search's, so the rest of the search is
 * the kept one's, moved by the offset. */
bool litryn_optimizer_better(const litryn_optimizer_builder *, const litryn_optimizer_state *,
                             const litryn_optimizer_state *);
#endif
