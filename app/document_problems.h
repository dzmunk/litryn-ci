#ifndef LITRYN_DOCUMENT_PROBLEMS_H
#define LITRYN_DOCUMENT_PROBLEMS_H
#include "authored_reuse.h"
#include "document_evaluate.h"
#include "edit_map.h"
#include "evaluated_view.h"
#include "library.h"
#include "litryn/change.h"
#include "publishing.h"
#include "semantic_index.h"
#include <stdbool.h>
#include <stddef.h>

/* What is wrong with a document, in a list. Here is what is found without setting a page and
 * without running Lua: what the syntax and the lowering of a file locate, what the publication
 * graph left out, what its index of labels and references finds, and what the evaluation of each
 * text does. What setting the pages tells is composed_problems.h's. */

/* Who finds a problem: of several who find one, the first of these tells it
 * (litryn_problems_settle). */
typedef enum litryn_problem_finder
{
    LITRYN_PROBLEM_OF_FILE,  /* Syntax and lowering, of a file as a whole: its document node. */
    LITRYN_PROBLEM_WRITTEN,  /* Syntax and lowering, of a node in it. */
    LITRYN_PROBLEM_LEFT_OUT, /* The graph, or a composition, by what stands in for it. */
    LITRYN_PROBLEM_REFUSING, /* What refused the whole document. */
    LITRYN_PROBLEM_MEANT,    /* What a label, a reference or a call in text means. */
    LITRYN_PROBLEM_WARNED    /* A warning, its code from LITRYN_PUBLISHING_WARNING_BASE on. */
} litryn_problem_finder;

typedef struct litryn_document_problem
{
    unsigned code; /* protocol/problems.txt */
    litryn_problem_finder finder;
    litryn_authored_origin origin; /* Where it is, in whichever file; at SIZE_MAX for nowhere. */
    /* Where it is in the text its list is told of: at `origin`, but for one in a file that text
     * includes (litryn_problems_place). */
    size_t at, length;
    /* The id or name one of meaning is about, the file of a picture one warns of, or, with
     * `called`, what the command called said of the call; "" for none. Its finder's, as long as
     * that lives. */
    const char *label;
    bool called;
    litryn_u32 ppi; /* What that picture prints at where it prints least, pixels an inch. */
    /* Whether a page marks it (LANGUAGE "Problems and their stand-ins"): page `page`, at `box`, as
     * litryn_publishing_problem's `mark` in the coordinates of its `mark_frame`. */
    bool marked;
    size_t page, frame;
    litryn_i64 box[4];
    const struct litryn_value_row *option; /* As litryn_publishing_problem's. */
} litryn_document_problem;

/* An empty list. */
litryn_result litryn_problems_init(litryn_vector *out, litryn_allocator);

/* Puts a list into the order it is told in: by place in the text it is told of, warnings after all
 * else. One found several times, of one code at one place, stays once. */
litryn_result litryn_problems_settle(litryn_vector *problems);

/* Places each in the text of `book`'s own file: one in a file it includes, at the \\include leading
 * there. One that is nowhere, or in bytes the book does not hold, is taken out. */
void litryn_problems_place(litryn_vector *problems, const litryn_library_book *book);

/* Moves a list with edits of the text it is told of, in order and apart: a place becomes what is
 * left of its bytes, and one of whose bytes none is left goes. What an edit writes at either end of
 * a place is no part of it; one of no bytes moves behind what is written there. */
void litryn_problems_move(litryn_vector *problems, const litryn_text_change *changes, size_t count);

/* Adds what the syntax and the lowering located in `authored`, and puts the list in order. */
litryn_result litryn_problems_written(const litryn_authored_result *authored, litryn_vector *out);

/* Adds those of the files that the book `authored` is of includes, each where it is in its own. */
litryn_result litryn_problems_included(const litryn_authored_result *authored, litryn_vector *out);

/* `problems`, what litryn_problems_written gave of a result one or more edits before `authored`,
 * become what it gives of `authored`: `touched` is what litryn_authored_reuse_changes states of the
 * two, asked of their root Content. Only what `touched` holds is read. After a failure the list is
 * neither. */
litryn_result litryn_problems_follow(litryn_vector *problems,
                                     const litryn_authored_result *authored,
                                     const litryn_edit_range *touched, size_t count);

/* Adds those of `problems`, what `graph` left out or its composition stood in for, that are told
 * (litryn_publishing_problem_told), each with the page of `graph` that marks it: a mark on none is
 * no mark. */
litryn_result litryn_problems_left_out(const litryn_publishing_view *graph,
                                       const litryn_publishing_problem *problems, size_t count,
                                       litryn_vector *out);

/* Adds one of meaning, and a warning. */
litryn_result litryn_problems_meant(const litryn_semantic_issue *issue, litryn_vector *out);
litryn_result litryn_problems_warned(litryn_publishing_warning warning, litryn_vector *out);

/* Adds those of a graph, its warnings too, and of the index of its labels and references: its own,
 * or that of its composition. */
litryn_result litryn_problems_of_graph(const litryn_publishing_view *graph,
                                       const litryn_semantic_index *index, litryn_vector *out);

/* Adds those of a graph, its own index and the authored result it was built from. */
litryn_result litryn_document_problems(const litryn_publishing *, const litryn_authored_result *,
                                       litryn_vector *out);

/* Takes out what only the Lua of `graph` would tell where it has not run: that a value waits for
 * it, and that nothing has a label which a command's Lua may make. */
void litryn_problems_untrusted(litryn_vector *problems, const litryn_publishing *graph);
/* Takes out those in a library that `graph` uses and that has problems of its own, which its \use
 * tells. */
void litryn_problems_of_uses(litryn_vector *problems, const litryn_publishing *graph);

/* The stories (size_t, of litryn_publishing_story_at) by which each text of a graph is evaluated
 * once, whatever pages show it, put into the empty `out`: every single one, then of each repeated
 * text the copy on the first page that shows it. One no page shows has none. */
litryn_result litryn_document_texts(const litryn_publishing *, litryn_vector *out);

/* Evaluates the text `document` names, no Lua run and no page known, into *report, and adds what
 * names nothing in it, labelled by *report. A refused evaluation adds none: *report says why. The
 * caller gives *report back (litryn_document_evaluation_release), whatever is returned. */
litryn_result litryn_document_text_problems(litryn_allocator, const litryn_document_request *policy,
                                            const litryn_content_document_context *document,
                                            litryn_document_report *report, litryn_vector *out);
void litryn_document_evaluation_release(litryn_document_report *);

/* Adds each run of bytes in an evaluated text that is no text and stands in it as one U+FFFD
 * (LANGUAGE "Problems and their stand-ins", 3380), the text `moved` since its view was made. */
litryn_result litryn_problems_no_text(const litryn_evaluated_view *, litryn_text_moved moved,
                                      litryn_vector *out);
/* Adds what the evaluation of a text found that its view holds, all but the options of declarations
 * it left out (litryn_document_left_out), labelled by the view. */
litryn_result litryn_problems_of_text(const litryn_evaluated_view *, litryn_text_moved moved,
                                      litryn_vector *out);
/* The runs that are no text of one without a view: it is read through one made with `limits` where
 * it holds any. */
litryn_result litryn_document_no_text(litryn_allocator, const litryn_document_result *,
                                      litryn_evaluated_limits limits, litryn_vector *out);
#endif
