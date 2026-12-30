#ifndef LITRYN_AUTHORED_CHECK_H
#define LITRYN_AUTHORED_CHECK_H

#include "authored_measure.h"

/* Full-store validation and comparison: cold correctness oracles, not hot queries. */
litryn_result litryn_authored_result_check(const litryn_authored_result *result);
litryn_result litryn_authored_result_equal(const litryn_authored_result *left,
                                           const litryn_authored_result *right, bool *out_equal);
litryn_authored_measurement litryn_authored_measure(const litryn_authored_result *result);

#endif
