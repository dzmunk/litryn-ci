#ifndef LITRYN_TEXT_NOTES_H
#define LITRYN_TEXT_NOTES_H

#include "blocks.h"

/* Where a text's footnotes stand (LANGUAGE §8), in its order: each one's mark, in the text, and the
 * paragraph its body begins with, the bodies after the text and the k-th the k-th mark's. A place
 * is held by how far it is past the one before it, so that a text made from another by an edit
 * holds those the edit did not come to, however far they moved. Zero: a text without footnotes. */
typedef struct litryn_text_notes
{
    litryn_blocks places;
} litryn_text_notes;

/* A place: a paragraph's number, and a logical byte in it: a mark's first, a body's paragraph's. */
typedef struct litryn_text_note_place
{
    size_t paragraph, byte;
} litryn_text_note_place;

/* One more, a mark or a `body`, after the last: no two marks at one byte, and no body in the
 * paragraph of another place. */
litryn_result litryn_text_notes_add(litryn_text_notes *, litryn_allocator, bool body,
                                    litryn_text_note_place at);
/* Those of paragraphs [first.paragraph, end) of a finished `from`, the first of which began at
 * first.byte and now begins at `now`. */
litryn_result litryn_text_notes_take(litryn_text_notes *, litryn_allocator,
                                     const litryn_text_notes *from, litryn_text_note_place first,
                                     size_t end, litryn_text_note_place now);
litryn_result litryn_text_notes_finish(litryn_text_notes *);
/* Another holder of the same places. */
litryn_result litryn_text_notes_share(litryn_text_notes *, const litryn_text_notes *of);
/* Leaves it without footnotes. */
void litryn_text_notes_destroy(litryn_text_notes *);
bool litryn_text_notes_equal(const litryn_text_notes *, const litryn_text_notes *);
/* What the places take. */
size_t litryn_text_notes_bytes(const litryn_text_notes *);

/* How many marks there are, and whether each has its body, every one after the last mark. */
size_t litryn_text_notes_count(const litryn_text_notes *);
bool litryn_text_notes_paired(const litryn_text_notes *);

/* The k-th mark, and where the k-th body begins, for less than so many of them: each a search of
 * the index's depth. */
litryn_text_note_place litryn_text_notes_mark(const litryn_text_notes *, size_t k);
litryn_text_note_place litryn_text_notes_body(const litryn_text_notes *, size_t k);
/* How many marks begin before a byte; the footnote, from one, whose body a paragraph stands in, or
 * past it where no other's begins: zero for one of the text; and whether a body begins with it.
 * Each goes on from `near`, where the last ask came to, zero before any: asks in the text's order
 * search no more than once. */
size_t litryn_text_notes_before(const litryn_text_notes *, size_t byte, litryn_blocks_place *near);
size_t litryn_text_notes_of(const litryn_text_notes *, size_t paragraph, litryn_blocks_place *near);
bool litryn_text_notes_begins(const litryn_text_notes *, size_t paragraph,
                              litryn_blocks_place *near);

/* How many of `most` paragraphs, those from the first of body j of `a` on and those from the first
 * of body k of `b` on, are parted into footnotes alike: the last of them goes on in both or begins
 * one in both. What the two share is passed at once. */
size_t litryn_text_notes_alike(const litryn_text_notes *a, size_t j, const litryn_text_notes *b,
                               size_t k, size_t most);
#endif
