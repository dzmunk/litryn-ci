#ifndef LITRYN_VALUE_MATRIX_H
#define LITRYN_VALUE_MATRIX_H
#include <stdbool.h>
#include <stddef.h>

/* The normative table of what each native property and argument admits. It is data, not
 * a parallel admission path: tests/test_value_matrix.c drives every row through the real
 * resolvers and generates docs/VALUE_MATRIX.md, so neither can drift from the code. */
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

typedef struct litryn_value_sample
{
    litryn_value_kind kind;
    const char *spelling;
} litryn_value_sample;

typedef struct litryn_value_row
{
    const char *context;  /* Where it is written, e.g. `composition`. */
    const char *property; /* Dotted within its record, e.g. `word-spacing.min`. */
    const char *expected; /* What it admits, with its range, as a sentence fragment. */
    const char *inherits; /* Supplier chain, or `no`. */
    const char *basis;    /* What a contextual value is measured against, or `none`. */
    litryn_value_stage stage;
    /* Source with `@` where the value goes; the row's own resolver route. */
    const char *probe;
    /* Each admitted kind with an in-range spelling; every other kind must refuse. */
    litryn_value_sample accepted[LITRYN_VALUE_MATRIX_SAMPLES];
    /* Spellings of admitted kinds that the range or closed set must refuse. */
    const char *refused[LITRYN_VALUE_MATRIX_SAMPLES];
} litryn_value_row;

size_t litryn_value_matrix_count(void);
const litryn_value_row *litryn_value_matrix_row(size_t index);
const litryn_value_row *litryn_value_matrix_find(const char *context, const char *property);
const char *litryn_value_kind_name(litryn_value_kind kind);
/* Whether a quantity at this row may be read through a shared value's name. */
bool litryn_value_row_reads_names(const litryn_value_row *row);
#endif
