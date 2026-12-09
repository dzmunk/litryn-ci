#ifndef LITRYN_FONT_EXPANSION_INTERNAL_H
#define LITRYN_FONT_EXPANSION_INTERNAL_H
#include "font_expansion.h"

/* Private, allocation-free common analysis. Callback consumes one effective
 * fragment synchronously. No final publication index enters policy authority. */
typedef litryn_result (*litryn_expansion_visit_fn)(void *,
                                                   const litryn_font_expansion_opportunity *);
bool litryn_expansion_limit_valid(litryn_font_expansion_limit);
litryn_result litryn_expansion_capacity(litryn_layout_unit, litryn_font_expansion_limit,
                                        litryn_layout_unit *, litryn_layout_unit *);
litryn_result litryn_expansion_analyze_fragment(const litryn_font_expansion_policy_request *,
                                                litryn_font_expansion_policy_fn, void *,
                                                litryn_font_expansion_opportunity *, bool *);
litryn_result litryn_font_expansion_visit_view(const litryn_line_compose_view *,
                                               const litryn_justification_view *, size_t,
                                               litryn_font_expansion_policy_fn, void *,
                                               litryn_expansion_visit_fn, void *,
                                               litryn_font_expansion_line *,
                                               litryn_font_expansion_report *);
/* Exact transient candidate distribution, shared with the ordinary builder. */
litryn_result litryn_font_expansion_build_view(litryn_allocator,
                                               const litryn_font_expansion_request *,
                                               const litryn_line_compose_view *,
                                               const litryn_justification_view *,
                                               litryn_font_expansion_report *);
#endif
