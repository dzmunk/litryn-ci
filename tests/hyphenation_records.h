#ifndef LITRYN_TEST_HYPHENATION_RECORDS_H
#define LITRYN_TEST_HYPHENATION_RECORDS_H
#include "blocks.h"
#include "hyphenation.h"

/* Flat oracles and provider fixtures address records by their global
 * number. Check both the block's prefix search and its local numbering. */
static inline litryn_hyphenation_span test_span_at(const litryn_hyphenation_view *v, size_t *at,
                                                   size_t i)
{
    *at = litryn_blocks_find(v->paragraphs, 3, i);
    const litryn_hyphenation_paragraph p = litryn_hyphenation_paragraph_at(v, *at);
    return litryn_hyphenation_paragraph_span(&p, i - p.first_span);
}

static inline litryn_hyphenation_candidate test_candidate_at(const litryn_hyphenation_view *v,
                                                             size_t *at, size_t i)
{
    *at = litryn_blocks_find(v->paragraphs, 4, i);
    const litryn_hyphenation_paragraph p = litryn_hyphenation_paragraph_at(v, *at);
    return litryn_hyphenation_paragraph_candidate(&p, i - p.first_candidate);
}

#endif
