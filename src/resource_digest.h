#ifndef LITRYN_RESOURCE_DIGEST_H
#define LITRYN_RESOURCE_DIGEST_H

#include "litryn/result.h"
#include <stddef.h>

/* SHA-256 of exact resource bytes. No allocation, I/O, mutable globals or trust
 * implication. A digest identifies bytes; it does not establish availability or
 * permission to execute them. NULL input is allowed only for empty bytes.
 * Failure leaves output unchanged; output may overlap the input. */
litryn_result litryn_resource_digest(const unsigned char *bytes, size_t count,
                                     unsigned char output[32]);

#endif
