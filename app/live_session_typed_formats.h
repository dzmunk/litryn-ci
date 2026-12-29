/* Text typed at a caret with formats chosen there (EDITING "Formats at a caret"): it is typed as
 * any text is, and what was chosen is then changed of it as of selected text (edit_format.h), in
 * one transaction. */
#ifndef LITRYN_LIVE_SESSION_TYPED_FORMATS_H
#define LITRYN_LIVE_SESSION_TYPED_FORMATS_H

#include "live_session_text_formats.h"

/* A command round the text typed at a caret, as the chosen formats leave it. */
typedef struct litryn_live_typed_round
{
    size_t start, open_end, end; /* Where it stands in the text that was read, and its opening. */
    /* The context its text stands in where the publication has it as it is, and all that stand
     * round it; SIZE_MAX for one that is new, whose options are changed or that stands in such a
     * one. */
    size_t context;
    bool part; /* It holds items, rows or cells: no text stands directly in it. */
} litryn_live_typed_round;

/* What a letter typed at a caret would be, planned and not made. */
typedef struct litryn_live_typed_trial
{
    bool planned; /* It was: something can be typed there. */
    /* An insertion trial needs only the planned edit, text at source byte at.
     * A format trial needs the paragraphs and their formatting instead. */
    bool insertion;
    /* Why a chosen format cannot be written there, the first's that cannot. */
    litryn_authored_edit_capability refused;
    litryn_vector text; /* The paragraphs round the caret, the letter among them, */
    size_t at;          /* its place there, */
    litryn_vector
        rounds;     /* and the commands round it, outermost first (litryn_live_typed_round). */
    size_t context; /* The context text outside all of them stands in. */
    litryn_vector changes; /* Of each chosen format whether it changes the letter, a byte each. */
} litryn_live_typed_trial;

/* The letter `x` typed at the caret `id` with the formats of litryn_live_typing_formats, nothing
 * written. The caller frees *out (litryn_live_typed_trial_destroy), whatever is returned. */
litryn_result litryn_live_typed_try(litryn_live_session *, litryn_live_edit_target id,
                                    litryn_live_typed_trial *out);
void litryn_live_typed_trial_destroy(litryn_live_typed_trial *);

/* Where the typed `text` begins in an edit's insert that ends it at `end`, no sooner than `from`:
 * past what the plan writes before it, or `from` where it is spelled otherwise than typing spells
 * it. */
size_t litryn_live_typed_start(const unsigned char *insert, size_t from, size_t end,
                               const unsigned char *text, size_t length);

#endif
