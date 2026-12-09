#ifndef LITRYN_VALUE_MATRIX_H
#define LITRYN_VALUE_MATRIX_H
#include <stdbool.h>
#include <stddef.h>

/* The normative table of what each native property and argument admits and what it is when
 * omitted. It is data, not a parallel admission path: tests/test_value_matrix.c drives every row
 * through the real resolvers, proves every default against lowering and generates
 * docs/VALUE_MATRIX.md, so neither can drift from the code. */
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
    LITRYN_VALUE_RECORD,
    LITRYN_VALUE_CONTENT,
    LITRYN_VALUE_GEOMETRY, /* A geometry call written as a value: an outline. */
    LITRYN_VALUE_KIND_COUNT
} litryn_value_kind;

typedef enum litryn_value_stage
{
    LITRYN_VALUE_GRAPH,     /* Refused while the publishing graph is built. */
    LITRYN_VALUE_EVALUATION /* Refused while the document is resolved and realized. */
} litryn_value_stage;

#define LITRYN_VALUE_MATRIX_SAMPLES 10u
#define LITRYN_VALUE_MATRIX_WORDS 17u

typedef struct litryn_value_sample
{
    litryn_value_kind kind;
    const char *spelling;
} litryn_value_sample;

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
    const char *context;  /* Where it is written, e.g. `composition`. */
    const char *property; /* Dotted within its record, e.g. `word-spacing.min`. */
    const char *expected; /* What it admits, with its range, as a sentence fragment. */
    const char *inherits; /* Supplier chain, or `no`. */
    litryn_value_default default_value; /* What it is when omitted. */
    /* What a relative value (em, a Ratio, a path in the project) is measured against; "" where
     * the row admits none. */
    const char *basis;
    litryn_value_stage stage;
    /* Source with `@` where the value goes; the row's own resolver route. */
    const char *probe;
    /* Each admitted kind with an in-range spelling; every other kind must refuse. */
    litryn_value_sample accepted[LITRYN_VALUE_MATRIX_SAMPLES];
    /* Spellings of admitted kinds that the range or closed set must refuse. */
    const char *refused[LITRYN_VALUE_MATRIX_SAMPLES];
    /* Every word it admits as a Symbol, its closed set complete; none where its Symbols only name
     * declared things (a style, an artwork, a shared value); "*" alone where any word is one (a
     * language tag, a figure's kind). `none`, `true` and `false` are literals, never words. */
    const char *words[LITRYN_VALUE_MATRIX_WORDS];
} litryn_value_row;

size_t litryn_value_matrix_count(void);
const litryn_value_row *litryn_value_matrix_find(const char *context, const char *property);

/* Oracle: the specification's rows by index, and whether a quantity at a row may be read through
 * a shared value's name: what the conformance walk proves each row's real resolver against. */
const litryn_value_row *litryn_value_matrix_row(size_t index);
bool litryn_value_row_reads_names(const litryn_value_row *row);

/* Oracle: whether `word` is one of the words the row admits, which the conformance walk proves
 * each row's own word reader against. */
bool litryn_value_row_word(const litryn_value_row *row, const char *word);
/* Whether `word` (`length` bytes) is one of the language's words: a word some option takes (every
 * row's closed set), a built-in colour, a type name of `inputs:` or a literal. Any declared name
 * may be spelled so (LANGUAGE §12 "Names"); in a library's artwork such a name stays the word
 * unless the library declares it. */
bool litryn_value_word(const char *word, size_t length);
/* Whether `word` is a word of an option that also reads a declared name of `kind` (an open set,
 * `*`, aside): such a name would read as the word there, so declaring one is an error at its
 * declaration (LANGUAGE §12 "Names"). A colour, a gradient, a line and a record are `RECORD` and
 * an outline `GEOMETRY`, read through a name wherever the row admits one; any other kind only
 * where the row reads names (litryn_value_row_reads_names). */
bool litryn_value_word_of_kind(litryn_value_kind kind, const char *word);
#endif
