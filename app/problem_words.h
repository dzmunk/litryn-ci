#ifndef LITRYN_PROBLEM_WORDS_H
#define LITRYN_PROBLEM_WORDS_H
#include "document_evaluate.h"
#include "held_text.h"
#include "language_service.h"
#include "library.h"
#include "litryn/syntax.h"
#include "publishing.h"
#include "semantic_index.h"
#include <stdbool.h>
#include <stddef.h>

/* What a problem says to a reader that has no words of its own (`litryn compile`, `litryn lsp`):
 * its text (protocol/problems.txt) and, where a name it stands at names nothing, the closest of
 * what can stand there (litryn_language_meant), "did you mean `\\strong`?"; where none is close,
 * its note. Bytes that are not text say what they read as in Latin-1. */
typedef struct litryn_problem_words
{
    /* The document, set by whoever asks: its text, whose names `host` tells, the files it
     * includes once those are read, and its graph while there is one. Any but the allocator and
     * `texts` may be missing, and then nothing is read of it. */
    litryn_allocator allocator;
    litryn_held_text *texts; /* Holds every text said, whole, for as long as its owner does. */
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_language_host host;
    const litryn_publishing *graph;
    const litryn_library_book *book;
    const litryn_library_bank *libraries;
    /* A text could not be held: what was said instead is the problem's text alone, and whoever
     * asked is out of memory. */
    bool lost;
} litryn_problem_words;

/* Whether a command that `graph` declares, or a library it uses, has Lua for a body: what such a
 * call makes, a target among it, only running it tells. */
bool litryn_problem_words_lua(const litryn_publishing *graph);

/* What follows the text of the problem `code` at byte `start` of a text, added to `out`: what an
 * option takes, "`align` takes …", when its value is refused or the problem tells the option itself
 * (`option`, as litryn_publishing_problem's, else NULL); which commands take the option that its
 * own does not, "`font-weight` is an option of `\\block` and `\\style`", those that `graph`
 * declares last; nothing for any other. The view's names are used where it has any. */
litryn_result litryn_problem_note(const litryn_language_view *, const litryn_publishing *graph,
                                  unsigned code, size_t start,
                                  const struct litryn_value_row *option, litryn_spelling *out);

/* What a hint's problem at `origin` says: held in `texts`, or static. `option`: whose word a
 * refused name is (litryn_publishing_problem), NULL for another problem. */
const char *litryn_problem_hint_said(litryn_problem_words *, litryn_publishing_hint,
                                     litryn_authored_origin origin,
                                     const struct litryn_value_row *option);
/* A semantic issue's text and the id it is about, with the close name it suggests. */
const char *litryn_problem_issue_said(litryn_problem_words *, const litryn_semantic_issue *);
/* Static text. */
const char *litryn_problem_syntax_said(litryn_syntax_diagnostic_code);

/* A refusal of the document: what it says, and where. */
typedef struct litryn_problem_refusal
{
    unsigned code;                 /* Its problem's (protocol/problems.txt). */
    const char *text;              /* Held in `texts`, or static. */
    litryn_authored_origin origin; /* Its `start` is SIZE_MAX when it stands at no bytes. */
    /* It stands instead in a file's own bytes, that one's as the bank holds it: its path, held,
     * else NULL. */
    const char *file;
    size_t start, length, line, column; /* There; line and column from one. */
} litryn_problem_refusal;

/* Why the document has no publication graph: `hint` and `origin` are the refusal's own, and `file`
 * what of the files it names stops it, NULL for none. `searched`: a missing one was looked for in
 * the project's folder. */
litryn_problem_refusal litryn_problem_graph_said(litryn_problem_words *,
                                                 const litryn_publishing_dependency *file,
                                                 litryn_publishing_hint hint,
                                                 litryn_authored_origin origin, bool searched);
/* Why a text was not evaluated. `library` is the name of the library `report.library` counts, NULL
 * for none. */
litryn_problem_refusal litryn_problem_evaluation_said(litryn_problem_words *,
                                                      const litryn_document_report *report,
                                                      const char *library);
#endif
