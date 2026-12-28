/* Copied source (EDITING "Copied source"): a piece of a document that stands alone, as a copy
 * carries it beside its plain text and a paste reads it. Reading lexes and parses the fragment by
 * itself and runs nothing; what it holds is only a proposal, which grants nothing. */
#ifndef LITRYN_EDIT_FRAGMENT_H
#define LITRYN_EDIT_FRAGMENT_H

#include "litryn/syntax.h"
#include "litryn/vector.h"

typedef struct litryn_fragment litryn_fragment;

/* One paragraph or block of a fragment, or one item of its list, at offsets of its bytes. */
typedef struct litryn_fragment_part
{
    size_t start, end;
    /* Where it is one paragraph (`text`): its text without the header and closer of the block it
     * stands in. */
    size_t text_start, text_end;
    size_t caret; /* Where the last character of its text ends, inside the wrappers that end with
                   * it; 0 for a part that ends with none, a table or a formula. */
    bool text;
    bool header;  /* It stands in a block of its own: a heading, a quote, a list of one item. */
    bool list;    /* It is a list, whose own parts are its items. */
    bool code;    /* It is one `\\verb` or `\\verbatim` alone: its plain text is what it holds. */
    bool in_line; /* Its text holds no block: it may stand where only one paragraph does. */
    bool breaks;  /* It is a `\\break`. */
    /* A list's, a quote's or a `\\block`'s own parts, among litryn_fragment_inner, and where its
     * opening ends. */
    size_t inner, inner_count, open_end;
} litryn_fragment_part;

/* A call or value of a fragment, or of a document, that names something. */
typedef enum litryn_fragment_name_kind
{
    LITRYN_FRAGMENT_CALL,        /* A call of no built-in command: `at` its name. */
    LITRYN_FRAGMENT_DECLARATION, /* A command that declares, or that only Source writes. */
    LITRYN_FRAGMENT_LUA,         /* Lua code. */
    LITRYN_FRAGMENT_ID,          /* An element's id. */
    LITRYN_FRAGMENT_TARGET,      /* The id a \\ref or \\link names. */
    LITRYN_FRAGMENT_ADDRESS,     /* The address a \\link names. */
    LITRYN_FRAGMENT_FILE         /* The project file an \\image names. */
} litryn_fragment_name_kind;

typedef struct litryn_fragment_name
{
    litryn_fragment_name_kind kind;
    size_t start, length;            /* The name's bytes: a string's without its quotes. */
    size_t option_start, option_end; /* An id's: what goes when it does, a separator with it. */
    size_t call_start, call_end;     /* The whole call it stands in. */
} litryn_fragment_name;

/* Reads `bytes`: well-formed UTF-8 with no NUL, whose line endings become line feeds and whose
 * literal groups of prose are written in braces, so that all its prose reads alike. *out is NULL
 * when they do not stand alone as text: not so written, with a syntax problem, or holding a
 * comment, which no copy carries. */
litryn_result litryn_fragment_read(litryn_allocator, const void *bytes, size_t length,
                                   litryn_fragment **out);
void litryn_fragment_destroy(litryn_fragment *);

const unsigned char *litryn_fragment_bytes(const litryn_fragment *, size_t *length);
/* A place in its bytes as one in those it was read from, its line endings line feeds. */
size_t litryn_fragment_read_from(const litryn_fragment *, size_t at);
const litryn_fragment_part *litryn_fragment_parts(const litryn_fragment *, size_t *count);
const litryn_fragment_part *litryn_fragment_inner(const litryn_fragment *);
/* Whether it is one paragraph of plain characters: its plain text says all of it. */
bool litryn_fragment_plain(const litryn_fragment *);
/* A space before its first text and after its last. */
void litryn_fragment_spaces(const litryn_fragment *, bool *lead, bool *tail);

/* The text one writes next in what goes into a document by a command: that of the first paragraph
 * the first of its calls with a text holds, a table's cell, a picture's caption, a note. An empty
 * one's is the place between its braces. False where no call of it holds text. */
bool litryn_fragment_first_text(const litryn_fragment *, size_t text[2]);
/* Whether a caret has a place at its end: not behind a table, a figure, generated text or a
 * `\\break`. */
bool litryn_fragment_goes_on(const litryn_fragment *);
/* Whether the byte `at` is one of a literal body's or a string's, which say what it is. */
bool litryn_fragment_data(const litryn_fragment *, size_t at);

/* A wrapper's opening as written, `\\strong{`. */
typedef struct litryn_fragment_opening
{
    const unsigned char *bytes;
    size_t length;
} litryn_fragment_opening;

/* The text of `part`, appended to `out` without the wrappers already in force where it goes:
 * `around`, the openings of those there, innermost first. *after is how many of its bytes follow
 * the caret. */
litryn_result litryn_fragment_text(const litryn_fragment *, const litryn_fragment_part *part,
                                   const litryn_fragment_opening *around, size_t count,
                                   litryn_vector *out, size_t *after);
/* Whether source ends with a bare command's name, which what follows could continue. */
bool litryn_fragment_ends_bare(const unsigned char *text, size_t length);
/* What it names, litryn_fragment_name in order. */
const litryn_fragment_name *litryn_fragment_names(const litryn_fragment *, size_t *count);
/* Whether it calls the built-in command `name`. */
bool litryn_fragment_calls(const litryn_fragment *, const char *name);

/* What `source` names, appended to `names` in order. */
litryn_result litryn_source_names(const litryn_source *source, const litryn_syntax_tree *syntax,
                                  litryn_vector *names);

/* The declarations at the root of `source` in order, one a line, the bodies of its stories and
 * pages left empty: what the document says of any text, appended to `out`. */
litryn_result litryn_source_declarations(const litryn_source *source,
                                         const litryn_syntax_tree *syntax, litryn_vector *out);

/* What the root of a document declares a command or an artwork as. */
typedef struct litryn_source_declared
{
    bool declared;
    bool lua; /* Its body, or a default of its inputs, holds Lua. */
} litryn_source_declared;

/* Reads what the root of `source` declares `name` as, what its body names appended to `names`. */
litryn_result litryn_source_declared_as(const litryn_source *source,
                                        const litryn_syntax_tree *syntax, const void *name,
                                        size_t length, litryn_source_declared *out,
                                        litryn_vector *names);

/* The fragment without the options `ids` give, names of kind ID in order, read again. */
litryn_result litryn_fragment_without(const litryn_fragment *, const litryn_fragment_name *ids,
                                      size_t count, litryn_fragment **out);

/* Tries the same text in one paragraph, where the destination cannot take blocks.
 * A list label is plain text from the corresponding line of the copy. *out is NULL
 * when a block cannot be accounted for or the lines do not correspond. */
litryn_result litryn_fragment_lines(const litryn_fragment *, const void *text, size_t length,
                                    litryn_fragment **out);

/* One byte per fragment byte, zero except at the beginning of a name the
 * destination declines. The scratch marks are consumed. *out is NULL when
 * no matching option can be omitted. */
enum
{
    LITRYN_FRAGMENT_MISSING_STYLE = 1,
    LITRYN_FRAGMENT_MISSING_COLOR
};

litryn_result litryn_fragment_omit_appearance(const litryn_fragment *, unsigned char *marks,
                                              litryn_fragment **out);

#endif
