#ifndef LITRYN_PLAN_STORES_H
#define LITRYN_PLAN_STORES_H

#include "publication_compile.h"

/* The plans the passes of a publication hand one another (litryn_publication_stores), a slot per
 * story by its id: its final pass's store and its sizing pass's, partners of each other. Taking
 * plans changes the work only, never what is composed: a paragraph's plan is taken where every
 * input of its search is equal. Zero is empty; both hosts of the one route hold it, the session
 * across its publications, `litryn compile` across the passes of one. */
typedef struct litryn_plan_stores
{
    litryn_allocator allocator;
    litryn_vector slots; /* No fixed count (DEVELOPMENT "No artificial limits"). */
    const litryn_font_opentype *fonts;
    litryn_u64 made; /* Stores made, for their identity ranges. */
    bool open;       /* In a transaction (litryn_plan_stores_begin). */
} litryn_plan_stores;

void litryn_plan_stores_init(litryn_plan_stores *, litryn_allocator);
void litryn_plan_stores_destroy(litryn_plan_stores *);
/* Releases every store. Numbers already given are not given again. */
void litryn_plan_stores_clear(litryn_plan_stores *);
/* Numbers the paragraphs of a store in a range no other store numbered here has. */
void litryn_plan_stores_number(litryn_plan_stores *, litryn_paragraph_reuse *);
/* Each of the graph's stories' final-pass stores into `out`, or its sizing-pass stores when
 * `sizing`, made where missing. Slots of stories the graph has not are released, and every slot
 * when `fonts` is not the last call's. */
litryn_result litryn_plan_stores_take(litryn_plan_stores *, const litryn_publishing_view *graph,
                                      const litryn_font_opentype *fonts, bool sizing,
                                      litryn_paragraph_reuse **out);
/* A transaction over every store (litryn_paragraph_reuse_begin): those a take hands out while it
 * is open join it. Settle or restore ends it. */
void litryn_plan_stores_begin(litryn_plan_stores *);
void litryn_plan_stores_settle(litryn_plan_stores *);
void litryn_plan_stores_restore(litryn_plan_stores *);
/* The final pass's store of the story `id` while the stores are of `fonts` (the last take's);
 * NULL when there is none. Makes and releases nothing: the store is valid until the next take or
 * clear, for a composition of that story beside the passes (a retained story made current). */
litryn_paragraph_reuse *litryn_plan_stores_find(const litryn_plan_stores *, const char *id,
                                                const litryn_font_opentype *fonts);
#endif
