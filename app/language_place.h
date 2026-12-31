#ifndef LITRYN_LANGUAGE_PLACE_H
#define LITRYN_LANGUAGE_PLACE_H
#include "held_text.h"
#include "language_syntax.h"
#include "litryn/vector.h"

/* Where a caret stands in a text, as far as a name can stand there: read from the syntax tree
 * alone, whose nodes keep their shape in a text that is not finished yet. */

typedef enum litryn_language_spot
{
    LITRYN_LANGUAGE_NOWHERE, /* In a text's words, a comment, maths, Lua or a text kept exact. */
    LITRYN_LANGUAGE_COMMAND, /* In the name of a command that stands in a body or at the root. */
    LITRYN_LANGUAGE_OPTION,  /* Where an entry of an option list, or of a record in one, begins. */
    LITRYN_LANGUAGE_VALUE    /* In an option's value. */
} litryn_language_spot;

typedef struct litryn_language_place
{
    litryn_language_spot spot;
    /* The name there as far as it is written, on both sides of the caret, and nothing where one
     * can begin: without the backslash it is written after, `called`, or the quotes it is written
     * in, `quoted`. */
    litryn_language_bytes word;
    bool called, quoted;
    /* The command whose option list it stands in, and the list, or the record in it, whose entries
     * are beside the caret; LITRYN_SYNTAX_NONE for one that stands in none. */
    litryn_language_call call;
    size_t list;
    bool valued; /* That call is an option's value. */
    /* The option whose value it stands in, a record's part after a dot (`stroke.paint`), that of
     * a built-in command's subject under its name; empty for an entry of the option list itself. */
    litryn_spelling option;
    bool first;    /* OPTION: the option list's first entry, which may be the subject's value. */
    bool grouped;  /* OPTION: its parentheses may be a sum's as well as a record's: `(a` */
    bool reckoned; /* VALUE: in a sum or a product, whose terms are numbers. */
    /* The calls whose bodies hold it, the outermost first: litryn_language_call. One without a name
     * is a text written as an option's value, or one raised or lowered, `script`. */
    litryn_vector around;
} litryn_language_place;

/* The place of byte `at`, for the caller to give back; a failure leaves nothing to. */
litryn_result litryn_language_place_at(litryn_allocator, const litryn_source *,
                                       const litryn_syntax_tree *, size_t at,
                                       litryn_language_place *out);
void litryn_language_place_release(litryn_language_place *);
#endif
