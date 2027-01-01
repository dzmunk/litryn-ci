#ifndef LITRYN_LANGUAGE_FIND_H
#define LITRYN_LANGUAGE_FIND_H
#include "language_meaning.h"

/* Where what a name names is declared, read from the texts of its document as they are written, so
 * that one with a mistake in it is answered too. */

typedef struct litryn_language_declaration
{
    litryn_language_text text;
    litryn_language_call call; /* The one that declares it, */
    litryn_language_bytes
        whole;                  /* all of that, or its entry in one that declares several things, */
    litryn_language_bytes name; /* and the name there. */
} litryn_language_declaration;

/* What the word at a caret names, as far as the part of it the caret is in, `house` or `rust` of
 * `house.rust`: `*part` that one's bytes, and each place it is declared at in `found`, an empty
 * vector of them. What the language has itself is declared nowhere. */
litryn_result litryn_language_find(const litryn_language_caret *, litryn_language_bytes *part,
                                   litryn_vector *found);

/* The text a view is of. */
litryn_language_text litryn_language_own_text(const litryn_language_view *);

/* A text of the document as the view an answer has of it, its places as the client that asked has
 * them: they are found for the call where they are not at hand. */
typedef struct litryn_language_other
{
    litryn_language_view view;
    litryn_line_index lines;
    litryn_vector bytes;
    litryn_source_projection *projection;
} litryn_language_other;

/* Destroy it whatever the result. */
litryn_result litryn_language_other_init(litryn_language_other *, const litryn_language_view *asked,
                                         const litryn_language_text *);
void litryn_language_other_destroy(litryn_language_other *);
#endif
