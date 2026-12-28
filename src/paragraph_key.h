#ifndef LITRYN_PARAGRAPH_KEY_H
#define LITRYN_PARAGRAPH_KEY_H
#include "linebreak.h"
#include "litryn/vector.h"

/* A generated number in a run of its own (litryn_paragraph_numbers): its bytes and its run. */
typedef struct litryn_paragraph_number
{
    size_t logical_start, logical_length, run;
} litryn_paragraph_number;

/* Paragraph pi's generated numbers that composition reads only through their shaped glyphs and
 * the hang of their edge clusters (TEXT_COMPOSITION "Generated numbers"), appended to `out`
 * (litryn_paragraph_number) in order: each a generated mapping of ASCII digits that is one whole
 * shaping run, no object, tab, drop cap or maths and joined to no neighbour, in a paragraph
 * without a styled first line. Every digit has the same break, grapheme, bidirectional, script
 * and joining classes, and a run's text is only context to the shaping of its neighbours. `at`,
 * the caller's place in the text, is left at the paragraph. */
litryn_result litryn_paragraph_numbers(const litryn_linebreak_result *, size_t pi,
                                       litryn_text_cursor *at, litryn_vector *out);

/* Exact normalized current input values, appended while the vector stays within `cap` bytes, each
 * distinct style of the paragraph written once and then named. No source handles, padding, owner
 * pointers or placement; callers add policy/resource identity. A `protrusion-amounts` table is
 * written whole, read from the paragraph's typography or, for `defaults`, from `tables`. Each of
 * `numbers` (litryn_paragraph_numbers, NULL for none) is written as its run's shaped glyphs
 * without their glyph identities, its digits as zeros: the caller adds what its edges hang by. */
litryn_result litryn_paragraph_input_key(litryn_vector *, size_t cap,
                                         const litryn_linebreak_result *, size_t,
                                         const litryn_composition_spec *defaults,
                                         const litryn_protrusion_tables *tables,
                                         const litryn_vector *numbers);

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
