#ifndef LITRYN_DOCUMENT_PROBLEMS_H
#define LITRYN_DOCUMENT_PROBLEMS_H
#include "document_evaluate.h"
#include "evaluated_view.h"
#include "publishing.h"
#include "semantic_index.h"
#include <stddef.h>

/* What is wrong with a document, found without setting a page and without running Lua, besides the
 * problems of its syntax: what its publication graph left out, what lowering located, what its
 * index of labels and references finds, and what the evaluation of each of its texts does. */

typedef struct litryn_document_problem
{
    unsigned code; /* protocol/problems.txt */
    litryn_authored_origin origin;
    const litryn_semantic_issue *issue;    /* What a semantic one is, during the call; else NULL. */
    const struct litryn_value_row *option; /* As litryn_publishing_problem's. */
} litryn_document_problem;

/* Takes one problem. A failure ends the search, which returns it. */
typedef litryn_result (*litryn_document_problem_taker)(void *user, const litryn_document_problem *);

/* Those of a graph (litryn_publishing_problem_told) and of the authored result it was built from,
 * in the order above. One that both lowering and the graph meet is given twice. */
litryn_result litryn_document_problems(const litryn_publishing *, const litryn_authored_result *,
                                       litryn_document_problem_taker, void *user);

/* The stories (size_t, of litryn_publishing_story_at) by which each text of a graph is evaluated
 * once, whatever pages show it, put into the empty `out`: every single one, then of each repeated
 * text the copy on the first page that shows it. One no page shows has none. */
litryn_result litryn_document_texts(const litryn_publishing *, litryn_vector *out);

/* Evaluates the text `document` names, no Lua run and no page known, into *report, and gives what
 * names nothing in it. A refused evaluation gives none: *report says why. The caller gives *report
 * back (litryn_document_evaluation_release), whatever is returned. */
litryn_result litryn_document_text_problems(litryn_allocator, const litryn_document_request *policy,
                                            const litryn_content_document_context *document,
                                            litryn_document_report *report,
                                            litryn_document_problem_taker, void *user);
void litryn_document_evaluation_release(litryn_document_report *);

/* Gives each run of bytes in an evaluated text that is no text and stands in it as one U+FFFD
 * (LANGUAGE "Problems and their stand-ins", 3380). `limits` is of the view it reads a text through
 * that holds one. */
litryn_result litryn_document_no_text(litryn_allocator, const litryn_document_result *,
                                      litryn_evaluated_limits limits, litryn_document_problem_taker,
                                      void *user);
#endif
