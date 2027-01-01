#ifndef LITRYN_LINE_DICTIONARY_H
#define LITRYN_LINE_DICTIONARY_H

#include "litryn/allocator.h"
#include "litryn/result.h"
#include "litryn/types.h"
#include <stdbool.h>

/* One script's word list for line breaking, read from its pack (docs/TEXT_COMPOSITION.md
 * "Dictionary line breaking"): Thai, Lao, Khmer and Myanmar write no space between words, and a
 * run of their text breaks between the words its list finds. Immutable once read; no I/O, no
 * global state. */
typedef struct litryn_line_dictionary litryn_line_dictionary;

/* The pack of the script whose ISO 15924 tag (as itemization resolves it, "Thai") is `script`:
 * its static, NUL-terminated file stem ("thai", "laoo", "khmr", "mymr"), or NULL for a script
 * with no list. */
const char *litryn_line_dictionary_pack(const unsigned char script[4]);

/* Reads a pack for `script` (its stem): *out NULL, and LITRYN_OK, when the bytes are not a whole,
 * undamaged pack of this format for exactly that script; a refusal only for allocation. */
litryn_result litryn_line_dictionary_read(litryn_allocator, const unsigned char *bytes,
                                          size_t length, const char *script, size_t script_length,
                                          litryn_line_dictionary **out);
void litryn_line_dictionary_destroy(litryn_line_dictionary *);

typedef struct litryn_line_dictionary_work
{
    litryn_u64 runs, graphemes, steps, words, unknown;
} litryn_line_dictionary_work;

/* Segments one run of the dictionary's script: scalars[0, count), whose extended grapheme
 * clusters begin at starts[0, graphemes) (starts[0] == 0, strictly ascending, each < count). Of
 * all segmentations into listed words and single unknown graphemes it takes the one with the
 * fewest unknown graphemes, then the fewest pieces, then the first differing boundary furthest
 * along; adjacent unknown graphemes form one piece. breaks[i] (count bytes) is set to 1 where a
 * piece begins at scalar i > 0, unless that piece begins with a repetition or abbreviation mark
 * (U+0E2F, U+0E46, U+0EAF, U+0EC6), and to 0 elsewhere. O(count) scratch from the allocator,
 * released before return; *work grows only on success. */
litryn_result litryn_line_dictionary_segment(const litryn_line_dictionary *, litryn_allocator,
                                             const litryn_u32 *scalars, size_t count,
                                             const size_t *starts, size_t graphemes,
                                             unsigned char *breaks,
                                             litryn_line_dictionary_work *work);

#endif
