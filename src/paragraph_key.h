#ifndef LITRYN_PARAGRAPH_KEY_H
#define LITRYN_PARAGRAPH_KEY_H
#include "linebreak.h"
#include "litryn/vector.h"
/* Exact normalized current input values, appended while the vector stays within `cap` bytes.
 * No source handles, padding, owner pointers or placement; callers add policy/resource
 * identity. */
litryn_result litryn_paragraph_input_key(litryn_vector *, size_t cap,
                                         const litryn_linebreak_result *, size_t,
                                         const litryn_composition_spec *defaults);
/* Appends one exact key field as a self-delimiting unsigned LEB128 value; every key
 * field uses this encoding, so equal field sequences are equal byte strings. */
litryn_result litryn_paragraph_key_number(litryn_vector *, size_t cap, litryn_u64);
#endif
