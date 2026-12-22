#ifndef LITRYN_EVALUATED_RANGES_H
#define LITRYN_EVALUATED_RANGES_H
#include "evaluated_view.h"
#include <litryn/vector.h>

/* Compare the realization's held chunks with the last view's. When held, bases has
 * storage for every chunk. Entries outside again are filled. The caller checks the
 * rest, including any with nonuniform source displacement, before setting length. */
litryn_result litryn_evaluated_rebase(const litryn_evaluated_snapshot *before,
                                      const litryn_text_itemization_view *text,
                                      const litryn_edit_map *runs, const size_t *made, size_t count,
                                      litryn_vector *again, litryn_vector *bases, bool *held);
#endif
