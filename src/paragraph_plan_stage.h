#ifndef LITRYN_PARAGRAPH_PLAN_STAGE_H
#define LITRYN_PARAGRAPH_PLAN_STAGE_H
#include "litryn/vector.h"

/* Which records of a generation being made are the last one's, held, and which are fresh. The fresh
 * ones lie dense in an array of their own. One index numbers either paragraphs or lines, never
 * both. */
typedef struct litryn_plan_range
{
    size_t first, count;
    size_t prior; /* The records held before it. */
} litryn_plan_range;

typedef struct litryn_plan_ranges
{
    litryn_vector runs; /* litryn_plan_range, ascending and apart. */
    size_t held;
} litryn_plan_ranges;

litryn_result litryn_plan_ranges_init(litryn_plan_ranges *r, litryn_allocator allocator);
void litryn_plan_ranges_destroy(litryn_plan_ranges *r);
/* Records [first, first + count) are held, after every record held or made before. */
litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, size_t first, size_t count);
/* Whether record `at` is held; else *slot is its place among the fresh ones. */
bool litryn_plan_ranges_held(const litryn_plan_ranges *r, size_t at, size_t *slot);
/* The end of the records held together from `at` on; `at` for a fresh one. */
size_t litryn_plan_ranges_end(const litryn_plan_ranges *r, size_t at);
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
