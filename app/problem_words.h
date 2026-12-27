#ifndef LITRYN_PROBLEM_WORDS_H
#define LITRYN_PROBLEM_WORDS_H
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
 * value its option refuses, what the option takes (its value matrix row); text that is not UTF-8
 * says what its bytes read as in Latin-1. */
typedef struct litryn_problem_words
{
    /* The document, set by whoever asks: its bytes, what they lower to alone, and that with the
     * files it includes. Any but the allocator and `texts` may be missing, and then nothing is
     * read of it. */
    litryn_allocator allocator;
    litryn_held_text *texts; /* Holds every text said, whole, for as long as its owner does. */
    const unsigned char *bytes;
    size_t length;
    const litryn_source *source;
    litryn_source_id id;
    const litryn_authored_result *lowered, *composed;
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

/* Forgets the declared commands read: before anything they were read from changes or goes, and
 * when the words are done with. The fields a document sets stay. */
void litryn_problem_words_forget(litryn_problem_words *);

/* What the problem `code` at `origin` says, whose own text is `text` (NULL: none): held in
 * `texts`, or `text` itself. */
const char *litryn_problem_said(litryn_problem_words *, unsigned code, const char *text,
                                litryn_authored_origin origin);
const char *litryn_problem_hint_said(litryn_problem_words *, litryn_publishing_hint,
                                     litryn_authored_origin origin);
/* A semantic issue's text and the id it is about, with the close name it suggests. */
const char *litryn_problem_issue_said(litryn_problem_words *, const litryn_semantic_issue *);
/* Static text. */
const char *litryn_problem_syntax_said(litryn_syntax_diagnostic_code);
#endif
