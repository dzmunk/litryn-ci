#ifndef LITRYN_LANGUAGE_EVALUATIONS_H
#define LITRYN_LANGUAGE_EVALUATIONS_H
#include "evaluated_view.h"
#include "held_text.h"
#include "story_inputs.h"

/* The texts of a document that is edited, each with what its evaluation left (story_inputs.h), so
 * that finding what is wrong with them evaluates none that reads what it did, and of any other what
 * changed. */
typedef struct litryn_language_evaluations
{
    litryn_allocator allocator;
    litryn_evaluated_limits limits; /* Of a view of each. */
    litryn_held_names ids;          /* Of the texts it has had. */
    litryn_vector all; /* litryn_language_evaluated: the texts as the document was last read
                        * whole, in the order of litryn_document_texts. */
    size_t count;      /* How many texts it has: all of those, or none while it has no graph. */
    litryn_story_inputs *inputs;    /* What they read beside their own keys now, */
    const litryn_story_inputs *was; /* what those last compared with that read, */
    bool alike;                     /* and whether every text's share of the two is the same, */
    unsigned same;                  /* and what else is. */
    litryn_u64 readings;            /* How often the document was read. */
    size_t made, whole; /* The evaluations made so far, and those of them that took nothing of an
                         * earlier one's text, for a measurement. */
} litryn_language_evaluations;

litryn_result litryn_language_evaluations_init(litryn_language_evaluations *, litryn_allocator,
                                               litryn_evaluated_limits);
void litryn_language_evaluations_destroy(litryn_language_evaluations *);
/* The document was read again, to the graph that `request` names: its texts keep what was left of
 * them, found by their ids. A failure leaves it none. */
litryn_result litryn_language_evaluations_read(litryn_language_evaluations *,
                                               const litryn_document_request *request);
/* Adds what is wrong with text `at`, less than its count, labelled by these evaluations and *report
 * until either changes. It is evaluated as `request` asks, but where its last evaluation stands,
 * which leaves *report without a result. A refused evaluation adds none: *report says why. The
 * caller gives *report back (litryn_document_evaluation_release), whatever is returned. A failure
 * leaves it to do again. */
litryn_result litryn_language_evaluations_find(litryn_language_evaluations *,
                                               const litryn_document_request *request, size_t at,
                                               litryn_document_report *report, litryn_vector *out);
#endif
