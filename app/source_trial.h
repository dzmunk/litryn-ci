/* The graph other bytes than the session's would give: what an edit proposes, read before it is
 * made. Nothing of it reaches the session. */
#ifndef LITRYN_SOURCE_TRIAL_H
#define LITRYN_SOURCE_TRIAL_H

#include "document_evaluate.h"
#include "evaluated_view.h"
#include "library.h"
#include "live_session.h"
#include "publishing.h"

typedef struct litryn_source_trial
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* NULL when the bytes hold a syntax problem. */
    litryn_library_book book;         /* Composed with the session's other files. */
    litryn_publishing_report graph;
    bool ready;                  /* The graph composes. */
    litryn_publishing_hint hint; /* Why it does not. */
} litryn_source_trial;

/* The source id a trial's bytes are read as. */
#define LITRYN_SOURCE_TRIAL_ID UINT64_C(11105)

/* A trial's native front end, also used by the standalone compiler. With recover, lower even a
 * tree with syntax problems so the compiler can report them together with the other problems.
 * The caller owns *out on every return. This step reads no other files and runs no code. */
litryn_result litryn_source_trial_read(litryn_allocator, const void *bytes, size_t length,
                                       litryn_source_id, bool recover, litryn_source_trial *out);

/* Reads `bytes` as the session's own file, beside the files it holds, and builds their graph. Lua
 * runs only when the session's grant covers all these bytes reach (SCRIPTING "Trust"). */
litryn_result litryn_source_trial_create(const litryn_live_session *, litryn_allocator,
                                         const void *bytes, size_t length,
                                         litryn_source_trial *out);
/* What the graph and the text's meaning are read from. */
const litryn_authored_result *litryn_source_trial_authored(const litryn_source_trial *);
void litryn_source_trial_destroy(litryn_source_trial *);

/* Where bytes offered to the document's text would stand: for [from, to) of its source, inside
 * the scopes that hold it (litryn_general_edit_headers; `text` as there), in a page's header where
 * those stand in a header or footer, `before` and `after` written round them. */
typedef struct litryn_trial_place
{
    size_t from, to;
    bool text;
    const char *before, *after;
} litryn_trial_place;

/* A problem found in those bytes: its code, zero where none names it, and where in them. */
typedef struct litryn_trial_problem
{
    unsigned code;
    size_t start, length;
} litryn_trial_problem;

/* What the document finds wrong with `bytes` standing there, appended to `out`
 * (litryn_trial_problem) in the order of their places, then what the whole of them has: its
 * declarations with one text, which holds the bytes and is evaluated and not set. Not what the rest
 * of the document decides: a target there and the page a number is read on. No Lua runs in the
 * text. */
litryn_result litryn_source_trial_text(litryn_live_session *, const litryn_trial_place *,
                                       const void *bytes, size_t length, litryn_vector *out);

/* The first such problem, when the caller can report only one. */
litryn_result litryn_source_trial_first(litryn_live_session *, const litryn_trial_place *,
                                        const void *bytes, size_t length,
                                        litryn_trial_problem *first, bool *found);

/* `bytes` as one text of the document's, evaluated beside its declarations and not set. */
typedef struct litryn_trial_shown
{
    litryn_source_trial trial;
    litryn_document_report evaluated;
    litryn_evaluated_report shown; /* Its `view` NULL where the text cannot be evaluated. */
    size_t at;                     /* Where the bytes start in the trial's source. */
} litryn_trial_shown;

/* A caret's preview uses the page's stand-ins for Lua awaiting trust. Problems are appended as by
 * litryn_source_trial_text. The caller frees *out (litryn_trial_shown_destroy), whatever is
 * returned. */
litryn_result litryn_source_trial_show(litryn_live_session *, const void *bytes, size_t length,
                                       litryn_vector *problems, litryn_trial_shown *out);
void litryn_trial_shown_destroy(litryn_trial_shown *);

#endif
