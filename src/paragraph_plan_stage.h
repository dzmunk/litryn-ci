#ifndef LITRYN_PARAGRAPH_PLAN_STAGE_H
#define LITRYN_PARAGRAPH_PLAN_STAGE_H
#include "chunk_driver.h"

/* In a staging, the fresh plans sit side by side. Interleave them with runs
 * from one complete generation, held once for the lifetime of those runs. */
typedef struct litryn_plan_ranges
{
    const litryn_driver_sequence *source;
    litryn_vector runs;
    size_t held;
} litryn_plan_ranges;

litryn_result litryn_plan_ranges_init(litryn_plan_ranges *r, litryn_allocator allocator);
void litryn_plan_ranges_destroy(litryn_plan_ranges *r);
litryn_result litryn_plan_ranges_take(litryn_plan_ranges *r, const litryn_driver_sequence *source,
                                      size_t first, size_t from, size_t count);
/* True for the prior generation. In either case index is in that plan's own storage. */
bool litryn_plan_ranges_index(const litryn_plan_ranges *r, size_t paragraph, size_t *index);
void litryn_plan_ranges_rewind(litryn_plan_ranges *r, size_t first);
#endif
