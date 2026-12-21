#ifndef LITRYN_MARGIN_PROTRUSION_INTERNAL_H
#define LITRYN_MARGIN_PROTRUSION_INTERNAL_H
#include "litryn/vector.h"
#include "margin_protrusion.h"

struct litryn_margin_protrusion_result
{
    litryn_allocator allocator;
    const litryn_tracking_result *tracking;
    /* The records it holds, numbered as its view numbers them, and the view's pieces: of these
     * and of the results it takes records from, each holding a reference. Its opportunities are
     * counted, not held: their own lines' (`held`) and the view's (`count`). */
    litryn_vector lines, adjustments, pieces;
    size_t held, held_aligned;
    size_t count[LITRYN_MARGIN_PROTRUSION_KINDS]; /* The view's records of each kind. */
    size_t references;
    litryn_u64 origin; /* Its composition's (litryn_line_compose_patch), zero for none. */
};

litryn_result litryn_protrusion_open_piece(litryn_margin_protrusion_result *r,
                                           const litryn_margin_protrusion_piece *next);
litryn_result litryn_protrusion_seal(litryn_margin_protrusion_result *r);
#endif
