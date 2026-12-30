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
/* A line whose demerits are known set after state *next, which goes on past it: its totals. What
 * the break leaves of a word, or a hyphen in the text there, is its candidate's to say. */
litryn_result litryn_optimizer_line_after(const litryn_optimizer_builder *,
                                          litryn_paragraph_optimizer_line *,
                                          litryn_optimizer_state *next);
/* The least width at which the builder's pass can admit a nonempty soft line whose target is
 * `measure` or more (litryn_optimizer_score_line's tolerance), *widening times the line's stretch
 * counted in its width; 0 where it admits any. */
litryn_layout_unit litryn_optimizer_shortest(const litryn_optimizer_builder *,
                                             litryn_layout_unit measure, unsigned *widening);
/* What `l` leaves of its measure, or has too much for it, after glyph scaling (*x) and after letter
 * spacing (*t) too, from what they apply: with neither, what word spacing leaves. */
void litryn_optimizer_line_left(const litryn_paragraph_optimizer_line *l,
                                litryn_paragraph_expansion_line *x,
                                litryn_paragraph_tracking_line *t);
/* The least measure at which line `k` of an edge has no overflow (litryn_optimizer_score_line), at
 * least one unit: its width, less what its ends may hang past the measure and, where it is adjusted
 * to its measure, less all it can lose. */
litryn_result litryn_optimizer_line_least(const litryn_optimizer_builder *,
                                          const litryn_optimizer_evaluated *, size_t k,
                                          litryn_layout_unit *out);
/* Whether, of two paths alike in every total, the one whose last line starts at state p is
 * preferred to the one whose starts at q: in a ragged paragraph the later start's, whose lines
 * before set more; else the lower state's, whose candidate is the earlier, or whose key is the
 * lower at one candidate. Neither reads a total. */
bool litryn_optimizer_precedes(const litryn_optimizer_builder *, size_t p, size_t q);
/* Whether state a is preferred to z: overflow, then score and its parts, then the counts, then
 * litryn_optimizer_precedes.
 *
 * The search compares only states that descend from one frontier; no decision may read an
 * absolute total or a bound from outside that set. A resumed search (PARAGRAPH_OPTIMIZATION
 * "Resumed search") relies on it: where its frontier equals a kept one but for one offset of every
 * total, each comparison of two of its totals is the kept search's, so the rest of the search is
 * the kept one's, moved by the offset. */
bool litryn_optimizer_better(const litryn_optimizer_builder *, const litryn_optimizer_state *,
                             const litryn_optimizer_state *);
#endif
