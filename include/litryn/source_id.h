#ifndef LITRYN_SOURCE_ID_H
#define LITRYN_SOURCE_ID_H

#include "litryn/types.h"
#include <stdbool.h>

/* Caller-assigned logical identity. Zero is invalid. This is neither a pointer
 * nor a promise of global, persisted, or cross-session identity. */
typedef struct litryn_source_id
{
    litryn_u64 value;
} litryn_source_id;

bool litryn_source_id_is_valid(litryn_source_id id);
bool litryn_source_id_equal(litryn_source_id left, litryn_source_id right);

#endif
