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
void litryn_plan_ranges_rewind(litryn_plan_ranges *r, size_t first);

/* The lines of a last generation's plan that a paragraph of the build being staged holds with their
 * origins. A line is held once, so that no two of a build's have one origin: paragraphs claim in
 * order, and of each plan only lines past those claimed before, as the two parts of a paragraph
 * that was split claim its first lines and its last. The last generation lives until every claim
 * has been returned. */
typedef struct litryn_plan_claim
{
    size_t *held;     /* The plan's count of lines from its first on that are held or passed by, */
    size_t before;    /* what it was before this claim, */
    size_t paragraph; /* and who made it. */
} litryn_plan_claim;

/* Lines [first, end) of the plan with the count `*held` for `paragraph`, added to `claims`
 * (litryn_plan_claim): *taken unless one is claimed already, or a later paragraph has claimed. */
litryn_result litryn_plan_claim_take(litryn_vector *claims, size_t *held, size_t paragraph,
                                     size_t first, size_t end, bool *taken);
/* The claims of paragraphs from `first` on are returned. */
void litryn_plan_claims_rewind(litryn_vector *claims, size_t first);
#endif
