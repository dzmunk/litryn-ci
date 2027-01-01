#ifndef LITRYN_VALUE_MATRIX_H
#define LITRYN_VALUE_MATRIX_H
#include "command_names.h"
#include <stdbool.h>
#include <stddef.h>

/* The normative table of the options each command takes: what each admits and what it is when
 * omitted. Its rows are written in value_matrix_rows.h, each with what proves it. It is data, not
 * a parallel admission path: tests/test_value_matrix.c drives every row through the real
 * resolvers, proves every default against lowering and that a command takes the options its rows
 * give it and no other, and generates docs/VALUE_MATRIX.md, so neither can drift from the code. */
typedef enum litryn_value_kind
{
    LITRYN_VALUE_STRING,
    LITRYN_VALUE_BOOLEAN,
    LITRYN_VALUE_SYMBOL,
    LITRYN_VALUE_NONE,
    LITRYN_VALUE_INTEGER,
    LITRYN_VALUE_FRACTION,
    LITRYN_VALUE_LENGTH,
    LITRYN_VALUE_EM,
    LITRYN_VALUE_RATIO,
    LITRYN_VALUE_ANGLE,
    LITRYN_VALUE_COLOR, /* `#0a0ac8`. */
    LITRYN_VALUE_RECORD,
    LITRYN_VALUE_LIST,
    LITRYN_VALUE_CONTENT,
    LITRYN_VALUE_GEOMETRY, /* A geometry call written as a value: an outline. */
    LITRYN_VALUE_KIND_COUNT
} litryn_value_kind;

/* What an option is when it is omitted, as lowering reads it. Only a WRITTEN default is a value:
 * writing it lowers exactly as leaving the option out does, which tests/test_value_matrix.c
 * proves for every such row. */
typedef enum litryn_value_default_kind
{
    LITRYN_VALUE_DEFAULT_WRITTEN,   /* `text` is source an author could write in its place. */
    LITRYN_VALUE_DEFAULT_INHERITED, /* What it inherits; at the chain's root no value spells it. */
    LITRYN_VALUE_DEFAULT_FONT,      /* The face's own. */
    LITRYN_VALUE_DEFAULT_REQUIRED,  /* Leaving it out is refused. */
    /* From what the element holds or stands on (its text, its file, its path, layout), or a state
     * no value spells (no drop cap, unclipped). */
    LITRYN_VALUE_DEFAULT_DERIVED
} litryn_value_default_kind;

typedef struct litryn_value_default
{
    litryn_value_default_kind kind;
    const char *text; /* The value as written, or a short phrase. */
} litryn_value_default;

typedef struct litryn_value_row
{
    /* Where it is written: a command, or a name for what several take alike (`composition`), for
     * what a declared name draws (`artwork's use`), or for what the records of several options make
     * (`a line`). More than one, ", " between them, where each takes the option as this row
     * says. */
    const char *context;
    const char *property; /* Dotted within its record, e.g. `word-spacing.min`. */
    /* What it does, in one sentence of at most 100 bytes for a person who reads it beside the
     * caret. */
    const char *means;
    const char *expected; /* What it admits, with its range, as a sentence fragment. */
    /* Every word it admits as a Symbol, ", " between them, its closed set complete; "" where its
     * Symbols only name declared things (a style, an artwork, a shared value); "*" where any word
     * is one (a language tag, a figure's kind). `none`, `true` and `false` are literals, never
     * words. */
    const char *words;
    /* What a name written there, or in a list there, names besides its words, ", " between them: a
     * shared `number` (a length, a share or an angle too, of a kind it admits), `colour`,
     * `gradient`, `line`, `outline`, `record` or `list`; a `style`, an `artwork`, a `layer`, a
     * `page`, a `frame`, a `story` (a paginate too), an `object` of the same drawing, a `place` (an
     * element's id) or an `input` of the same declaration; and what a String there names: a font
     * `family`, an `image file`, a `font file`, a `library file`, a `chapter file` or a `profile
     * file`. Then the commands it takes a call of, `\\heading`, but for those that make a colour, a
     * gradient or an outline, which it takes where it takes the name of one. "" where neither is
     * read. */
    const char *names;
    unsigned kinds;                     /* The bit `1 << kind` of each kind it admits. */
    litryn_value_default default_value; /* What it is when omitted. */
} litryn_value_row;

/* The name that the rows of a colour's parts are under, of which a colour has those of its kind. */
#define LITRYN_VALUE_COLOUR "a colour"
/* And those of the edges of a margin and its like. */
#define LITRYN_VALUE_EDGE "an edge"

size_t litryn_value_matrix_count(void);
const litryn_value_row *litryn_value_matrix_find(const char *context, const char *property);
/* Whether there is an option called `property`, whatever takes it. */
bool litryn_value_matrix_has(const char *property);

/* A row's contexts or words one by one: each call the name after the last, from `*at` 0, and its
 * bytes in `length`; NULL after the last. */
const char *litryn_value_name_next(const char *list, size_t *at, size_t *length);

/* Whether the row is one of `context`'s, a command or another name rows are written under. */
bool litryn_value_row_in(const litryn_value_row *row, const char *context);

/* The row that says what the command, or another context, bytes[0, length) admits for the option
 * `property`: one of its own before one of a context whose options it takes too (`text`), and for
 * a part of an option's record (`stroke.top.width`) its own row or, that failing, the one it
 * shares; NULL when it takes no such option. */
const litryn_value_row *litryn_command_option(const char *command, size_t length,
                                              const char *property);

/* The command's rows one by one, its own before those it shares with others, those of a record's
 * own parts among them (`shadow.blur`). */
typedef struct litryn_command_options
{
    const char *command;
    size_t length, at;
    unsigned shares; /* The contexts whose options it takes too, a bit each. */
} litryn_command_options;

litryn_command_options litryn_command_options_of(const char *command, size_t length);
/* Each call the one after the last, NULL after the last. */
const litryn_value_row *litryn_command_options_next(litryn_command_options *);

/* The context whose rows are the options of a call of `command` that is an option's value: an
 * outline's (`clip: \\rectangle(…)`), or what tells the elements that are meant from the others
 * (`for: \\heading(level: 2)`); "" for one that takes none there. */
const char *litryn_value_call_context(const litryn_built_in_command *command);

/* The parts that a record written as the row's value, or in a list there, holds as others hold
 * them, each its row under a name for what they make (`a line`): each call the one after the last,
 * from `*at` 0, NULL after the last. */
const litryn_value_row *litryn_value_part_next(const litryn_value_row *row, size_t *at);
/* The one called part[0, length); NULL for none. */
const litryn_value_row *litryn_value_part(const litryn_value_row *row, const char *part,
                                          size_t length);

/* Whether a name written as the row's value names a `thing` (litryn_value_row.names). */
bool litryn_value_row_names(const litryn_value_row *row, const char *thing);
/* Whether a call of `command` may be written as the row's value. */
bool litryn_value_row_calls(const litryn_value_row *row, const litryn_built_in_command *command);

/* The rows by index; NULL past the last. */
const litryn_value_row *litryn_value_matrix_row(size_t index);

/* Whether `word` is one of the words the row admits, any where they are `*`. The conformance walk
 * proves each option's own reader against it. */
bool litryn_value_row_word(const litryn_value_row *row, const char *word);
/* Whether `word` (`length` bytes) is one of the language's words: a word some option takes (every
 * row's closed set), a built-in colour, a type name of `inputs:` or a literal. Any declared name
 * may be spelled so (LANGUAGE §12 "Names"); in a library's artwork such a name stays the word
 * unless the library declares it. */
bool litryn_value_word(const char *word, size_t length);
/* The option one of whose words is `word` and which also reads a declared name of `kind` (an open
 * set, `*`, aside), NULL for none: such a name would read as the word there, so declaring one is an
 * error at its declaration (LANGUAGE §12 "Names"). Of several it is the first of those that admit
 * the fewest kinds, what it takes being said of the name. A colour, a gradient, a line and a record
 * are `RECORD` and an outline `GEOMETRY`; no option reads a string's name or a list's. */
const litryn_value_row *litryn_value_word_of_kind(litryn_value_kind kind, const char *word);
#endif
