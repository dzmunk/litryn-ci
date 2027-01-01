#ifndef LITRYN_LANGUAGE_OFFERS_H
#define LITRYN_LANGUAGE_OFFERS_H
#include "close_name.h"
#include "language_meaning.h"

/* What can be written at a caret: after a backslash the commands that may stand there, in an
 * option list the options its command takes and has not been given, and as an option's value the
 * words, the names and the commands it takes. */

/* As the protocol numbers them. */
typedef enum litryn_offer_kind
{
    LITRYN_OFFER_FUNCTION = 3,
    LITRYN_OFFER_VARIABLE = 6,
    LITRYN_OFFER_CLASS = 7,
    LITRYN_OFFER_PROPERTY = 10,
    LITRYN_OFFER_VALUE = 12,
    LITRYN_OFFER_COLOR = 16,
    LITRYN_OFFER_FILE = 17,
    LITRYN_OFFER_REFERENCE = 18,
    LITRYN_OFFER_FOLDER = 19,
    LITRYN_OFFER_WORD = 20,
    LITRYN_OFFER_CONSTANT = 21,
    LITRYN_OFFER_PICTURE = 22
} litryn_offer_kind;

typedef struct litryn_language_offer
{
    litryn_language_bytes word;        /* In place of these bytes, the word at the caret, */
    const char *before, *name, *after; /* these are written. */
    size_t length;                     /* The name's. */
    litryn_offer_kind kind;
    const char *aside;           /* What it is, in a word, */
    const char *means;           /* what it does, in the words of the language's tables, */
    const char *says;            /* and what a name stands for. NULL or "" for none. */
    const litryn_value_row *row; /* What there is to know of an option; NULL for any other. */
} litryn_language_offer;

/* Whom each is given, one after another, borrowed for the call. */
typedef struct litryn_language_taker
{
    void *user;
    void (*take)(void *user, const litryn_language_offer *);
} litryn_language_taker;

/* Which there are to be: any that can be written there; or what a name that is there may be meant
 * as, of the names of options, or of what is written without one. A command that is there beside it
 * and can stand there but once is among these: what a name is meant as does not hang on what its
 * body holds else. */
typedef enum litryn_language_sought
{
    LITRYN_SOUGHT_ANY,
    LITRYN_SOUGHT_OPTIONS,
    LITRYN_SOUGHT_VALUES
} litryn_language_sought;

litryn_result litryn_language_offers(const litryn_language_caret *, litryn_language_sought,
                                     litryn_language_taker);

/* What the name a problem stands at may be meant to be, when it names nothing that can stand there:
 * the closest of what can, or for a command in a text, where none of those is close, of all there
 * are. The names found are the language's, or of the view's names. */
typedef struct litryn_language_meant
{
    litryn_language_bytes word; /* The name; none where the problem stands at no such one. */
    bool called;                /* It is written after a backslash. */
    litryn_spelling written;
    litryn_close_name search;
} litryn_language_meant;

/* Of the problem `code` at byte `start`, of a reference to nothing the id it is to, for the caller
 * to give back; a failure leaves nothing to. */
litryn_result litryn_language_meant_at(const litryn_language_view *, unsigned code, size_t start,
                                       litryn_language_meant *out);
void litryn_language_meant_release(litryn_language_meant *);
#endif
