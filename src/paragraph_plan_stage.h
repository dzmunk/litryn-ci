#ifndef LITRYN_PARAGRAPH_PLAN_STAGE_H
#define LITRYN_PARAGRAPH_PLAN_STAGE_H
#include "chunk_driver.h"

/* A paragraph range also maps line numbers and a line range maps paragraph
 * numbers. Retain the two origins to avoid signed offsets. */
typedef struct litryn_plan_bases
{
    size_t first, from;
} litryn_plan_bases;

enum
{
    LITRYN_PLAN_PARAGRAPHS,
    LITRYN_PLAN_LINES,
    LITRYN_PLAN_HYPHENS,
    LITRYN_PLAN_BEYOND,
    LITRYN_PLAN_MISSING
};

/* Interleave fresh, densely stored records with runs from one complete
 * generation, held once for the lifetime of those runs. One index holds
 * either paragraphs or lines, never both. */
typedef struct litryn_plan_ranges
{
    const litryn_driver_sequence *source;
    litryn_vector runs;
    size_t held;
} litryn_plan_ranges;

litryn_result litryn_plan_ranges_init(litryn_plan_ranges *r, litryn_allocator allocator);
void litryn_plan_ranges_destroy(litryn_plan_ranges *r);
litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, const litryn_driver_sequence *source,
                                      size_t first, size_t from, size_t count,
                                      litryn_plan_bases bases);
litryn_result litryn_plan_ranges_take_lines(litryn_plan_ranges *, const litryn_driver_sequence *,
                                            size_t space, size_t first, size_t from, size_t count,
                                            litryn_plan_bases bases);
/* For a held record return the bases of its other coordinate. */
const litryn_plan_bases *litryn_plan_ranges_read(const litryn_plan_ranges *, size_t, size_t *);
/* True for the prior generation. In either case index is in that plan's own storage. */
bool litryn_plan_ranges_index(const litryn_plan_ranges *r, size_t paragraph, size_t *index);
void litryn_plan_ranges_rewind(litryn_plan_ranges *r, size_t first);

/* An origin set in the previous generation can supply lines to one
 * paragraph of this build. Link the claims in staging order. The
 * previous generation lives until all claims have been returned. */
typedef struct litryn_plan_claim
{
    struct litryn_plan_claim *previous;
    size_t owner; /* Paragraph plus one, zero while available. */
} litryn_plan_claim;

bool litryn_plan_claim_take(litryn_plan_claim **last, litryn_plan_claim *claim, size_t paragraph);
void litryn_plan_claims_rewind(litryn_plan_claim **last, size_t first);
#endif
