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

/* Offsets in one input key. Policy precedes its text. Each item names a value
 * in the dictionary by its byte offset. The names and dictionary together
 * [first, end) are the search's position-independent proof at either end. */
typedef struct litryn_paragraph_key_layout
{
    size_t policy, first, dictionary, end;
} litryn_paragraph_key_layout;

typedef struct litryn_paragraph_key_items
{
    const unsigned char *data;
    size_t dictionary, length;
} litryn_paragraph_key_items;

static inline litryn_paragraph_key_items
litryn_paragraph_key_items_of(const unsigned char *key, litryn_paragraph_key_layout layout)
{
    return (litryn_paragraph_key_items){key + layout.first, layout.dictionary - layout.first,
                                        layout.end - layout.first};
}

/* The bytes covered by equal items from the start or end, up to limit. */
size_t litryn_paragraph_key_common(litryn_paragraph_key_items, litryn_paragraph_key_items,
                                   bool tail, size_t limit);

/* Exact normalized current input values, appended while the vector stays within `cap` bytes, each
 * item's places relative to it, repeated items named by value. No source handles, padding, owner
 * pointers or placement; callers add policy/resource identity. A `protrusion-amounts` table is
 * written whole, read from the paragraph's typography or, for `defaults`, from `tables`. Each of
 * `numbers` (litryn_paragraph_numbers, NULL for none) is written as its run's shaped glyphs
 * without their glyph identities, its digits as zeros: the caller adds what its edges hang by. */
litryn_result litryn_paragraph_input_key(litryn_vector *, size_t cap,
                                         const litryn_linebreak_result *, size_t,
                                         const litryn_composition_spec *defaults,
                                         const litryn_protrusion_tables *tables,
                                         const litryn_vector *numbers,
                                         litryn_paragraph_key_layout *);

/* Appends one exact key field as a self-delimiting unsigned LEB128 value; every key
 * field uses this encoding, so equal field sequences are equal byte strings. */
litryn_result litryn_paragraph_key_number(litryn_vector *, size_t cap, litryn_u64);
#endif
