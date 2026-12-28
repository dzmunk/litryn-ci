#ifndef LITRYN_AUTHORED_CHECK_H
#define LITRYN_AUTHORED_CHECK_H

#include "authored_measure.h"

/* Full-store validation and comparison: cold correctness oracles, not hot queries. */
litryn_result litryn_authored_result_check(const litryn_authored_result *result);
litryn_result litryn_authored_result_equal(const litryn_authored_result *left,
                                           const litryn_authored_result *right, bool *out_equal);
/* Whether two subtrees are one but for their place, the right one `moved` bytes (modular) further
 * on: each node with its kind, flags, counts, payload, origins and issues. Costs what they hold. */
litryn_result litryn_authored_subtree_equal(const litryn_authored_result *left,
                                            litryn_authored_handle left_root,
                                            const litryn_authored_result *right,
                                            litryn_authored_handle right_root, size_t moved,
                                            bool *out_equal);
litryn_authored_measurement litryn_authored_measure(const litryn_authored_result *result);

#endif
