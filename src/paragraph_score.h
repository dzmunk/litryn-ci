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
bool litryn_optimizer_better(const litryn_optimizer_builder *, const litryn_optimizer_state *,
                             const litryn_optimizer_state *);
#endif
