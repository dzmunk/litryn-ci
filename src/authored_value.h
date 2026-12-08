#ifndef LITRYN_AUTHORED_VALUE_H
#define LITRYN_AUTHORED_VALUE_H

#include "litryn/authored.h"
#include "litryn/vector.h"
#include "semantic_flow.h"

/* Internal staging operation: append decoded String fragments, preserving the
 * caller's prefix on refusal/error. UTF-8 is strict; escaped NUL is data. Fragment
 * suppliers remain inspectable through the original String handle. No source
 * reparse, property-specific normalization or implicit Symbol conversion.
 * With a budget, each fragment charges max(source spelling bytes, decoded UTF-8
 * bytes) before append/validation; NULL keeps the unbounded authored profile.
 * source_bytes counts actual literal copies, not predecoded escape admission.
 * Decoded length is the successful vector-length delta. Budget work is retained
 * on refusal; valid/source_bytes outputs publish only on LITRYN_OK. */
litryn_result litryn_authored_decode_string(const litryn_source *source, litryn_source_id id,
                                            const litryn_authored_result *authored,
                                            litryn_authored_handle value,
                                            litryn_flow_budget *budget, litryn_vector *bytes,
                                            size_t *source_bytes, bool *valid);
#endif
