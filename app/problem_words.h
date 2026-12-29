#ifndef LITRYN_PROBLEM_WORDS_H
#define LITRYN_PROBLEM_WORDS_H
#include "document_evaluate.h"
#include "held_text.h"
#include "library.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "publishing.h"
#include "semantic_index.h"
#include <stdbool.h>
#include <stddef.h>

/* What a problem says to a reader that has no words of its own (`litryn compile`): its text
 * (protocol/problems.txt) and, where it names nothing by a name written in the document, the
 * closest current name in scope (app/scope_names.h), as the editor's Problems list offers it:
 * "did you mean `\\strong`?". An option no name close to it renames says which commands take it; a
 * value its option refuses, what the option takes (its value matrix row); bytes that are not text
 * say what they read as in Latin-1. */
typedef struct litryn_problem_words
{
    /* The document, set by whoever asks: its bytes, and what they lower to, with the files it
     * includes once those are read. Any but the allocator and `texts` may be missing, and then
     * nothing is read of it. */
    litryn_allocator allocator;
    litryn_held_text *texts; /* Holds every text said, whole, for as long as its owner does. */
    const unsigned char *bytes;
    size_t length;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *authored;
    const litryn_library_book *book;
    const litryn_library_bank *libraries;
    /* A text could not be held: what was said instead is the problem's text alone, and whoever
     * asked is out of memory. */
    bool lost;
    /* The commands the document and the libraries it uses declare, read when first asked for. */
    bool commands_read;
    litryn_command_manifest *commands;
    litryn_vector uses; /* litryn_library_use */
    litryn_held_text use_names;
} litryn_problem_words;

/* Whether a command the document or a library it uses declares has Lua for a body: what such a
 * call makes, a target among it, only running it tells. */
bool litryn_problem_words_lua(litryn_problem_words *);
/* Forgets the declared commands read: before anything they were read from changes or goes, and
 * when the words are done with. The fields a document sets stay. */
void litryn_problem_words_forget(litryn_problem_words *);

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
