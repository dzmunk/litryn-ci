#ifndef LITRYN_PARAGRAPH_KEY_H
#define LITRYN_PARAGRAPH_KEY_H
#include "linebreak.h"
#include "litryn/vector.h"
/* Exact normalized current input values, appended while the vector stays within `cap` bytes, each
 * distinct style of the paragraph written once and then named. No source handles, padding, owner
 * pointers or placement; callers add policy/resource identity. A `protrusion-amounts` table is
 * written whole, read from the paragraph's typography or, for `defaults`, from `tables`. */
litryn_result litryn_paragraph_input_key(litryn_vector *, size_t cap,
                                         const litryn_linebreak_result *, size_t,
                                         const litryn_composition_spec *defaults,
                                         const litryn_protrusion_tables *tables);

/* One item or styled range of a paragraph's resume key: its place, and where its bytes are. */
typedef struct litryn_paragraph_key_span
{
    size_t start, end, bytes, bytes_end;
} litryn_paragraph_key_span;

/* The input key less every place (PARAGRAPH_OPTIMIZATION "Resumed search"): the paragraph's
 * fields, then each item and styled range without its start and length, which `spans`
 * (litryn_paragraph_key_span) receives with where its bytes are; no text. */
litryn_result litryn_paragraph_resume_key(litryn_vector *, litryn_vector *spans,
                                          const litryn_linebreak_result *, size_t,
                                          const litryn_composition_spec *defaults,
                                          const litryn_protrusion_tables *tables);
/* Appends one exact key field as a self-delimiting unsigned LEB128 value; every key
 * field uses this encoding, so equal field sequences are equal byte strings. */
litryn_result litryn_paragraph_key_number(litryn_vector *, size_t cap, litryn_u64);
#endif
