#ifndef LITRYN_LINE_INDEX_H
#define LITRYN_LINE_INDEX_H
#include "litryn/change.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include <stddef.h>

/* Lines of a text, and places in them. LF, CRLF and CR each end a line. */

/* The line of byte `byte`, at most the length, and the byte's column in it, both from one, as a
 * message to a person gives them. A column counts bytes. Reads the text up to there. */
void litryn_line_column(const litryn_source *, size_t byte, size_t *line, size_t *column);

/* Where the lines begin, kept with a text, for places as a language server and its clients write
 * them: a line from zero and a character in it. */

/* What a character counts. */
typedef enum litryn_line_unit
{
    LITRYN_LINE_UTF16,
    LITRYN_LINE_UTF8 /* Bytes. */
} litryn_line_unit;

typedef struct litryn_line_place
{
    size_t line, character;
} litryn_line_place;

/* The starts of the lines up to the last change count from the text's start, and those after it
 * from its end, so that a change beside the last one moves none, however long the text is. */
typedef struct litryn_line_index
{
    litryn_vector before; /* size_t: from the start, ascending. The first line's is always there. */
    litryn_vector after;  /* size_t: from the end, ascending, so the last line's is the first. */
    size_t length;        /* The text's. */
} litryn_line_index;

/* Reads the whole text. A failure leaves nothing to destroy. */
litryn_result litryn_line_index_create(litryn_allocator, const litryn_source *,
                                       litryn_line_index *out);
void litryn_line_index_destroy(litryn_line_index *);
/* The index of the source a committed transition made, from that of the one before it: reads the
 * new bytes and one on each side. A failure leaves the index as it was. */
litryn_result litryn_line_index_update(litryn_line_index *, const litryn_source *,
                                       const litryn_text_transition *);

size_t litryn_line_index_count(const litryn_line_index *);
/* Where line `line`, below the count, starts. */
size_t litryn_line_index_start(const litryn_line_index *, size_t line);
/* The line that holds byte `byte`, at most the text's length. */
size_t litryn_line_index_line(const litryn_line_index *, size_t byte);

/* The place of byte `byte`, at most the length of the source the index is of. In UTF-16 a byte that
 * no UTF-8 holds is one unit, as the U+FFFD an editor shows for it, and a byte inside a character
 * stands where that begins. */
litryn_result litryn_line_index_place(const litryn_line_index *, const litryn_source *,
                                      litryn_line_unit, size_t byte, litryn_line_place *out);
/* The byte at a place. One inside a character is where that begins; one past the end of its line is
 * that end, before what ends the line; one past the last line is the end of the text. */
litryn_result litryn_line_index_byte(const litryn_line_index *, const litryn_source *,
                                     litryn_line_unit, litryn_line_place, size_t *out);
#endif
