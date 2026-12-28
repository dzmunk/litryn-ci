#ifndef LITRYN_TABLE_READ_H
#define LITRYN_TABLE_READ_H

#include "litryn/source.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include <stdbool.h>

/* A table as its source writes it (LANGUAGE "\table, \row, \cell"): its rows, what the `|`s of each
 * part, and the rows and columns each cell covers. It is read from the syntax tree, comments and
 * literal bodies as they stand there, so that a problem in a cell's text is none of the table's. */

/* One cell. Its text, what it is written as and what it holds are without the blanks and comments
 * round them; where there is none, both ends are the start of the place it would stand in. */
typedef struct litryn_table_form_cell
{
    size_t part, part_end; /* Its place in its row, between the braces and the `|`s round it. */
    size_t lead;           /* Where the comments above it begin, else its start. */
    size_t start, end;     /* Its bare text, or its `\cell`. */
    size_t held, held_end; /* What it holds. */
    size_t row, column;    /* The first of the rows and columns it covers, */
    size_t rows, columns;  /* and how many of those there are. */
    bool call;             /* A `\cell`, else bare text. */
    bool literal;          /* It holds a literal group's text. */
} litryn_table_form_cell;

typedef struct litryn_table_form_row
{
    size_t start, end;     /* Its `\row`. */
    size_t body, body_end; /* What it holds, its braces or the brackets of a literal group too. */
    size_t first, count;   /* Its cells among the table's: one at least. */
    size_t columns;        /* How many it reaches over, what spans into it counted. */
    bool literal;          /* `\row[[…]]`, one cell of all its text. */
} litryn_table_form_row;

typedef struct litryn_table_form
{
    size_t node;         /* Its `\table` in the syntax tree. */
    size_t start, end;   /* The same in the source, */
    size_t open, close;  /* and what stands between its braces. */
    litryn_vector rows;  /* litryn_table_form_row */
    litryn_vector cells; /* litryn_table_form_cell, row by row */
    size_t columns;      /* The widest row's. */
    bool counted;        /* Every span is written as a whole number. */
    bool even;           /* The rows agree: as wide as one another, each place one cell's, and
                          * none spans past the last. */
    bool parted;         /* No `\cell` has text beside it before the next `|`. */
    bool whole;          /* It and its rows are closed, and it has one. */
    bool alone;          /* It is closed, and holds nothing but rows and a caption. */
} litryn_table_form;

/* The innermost table with both places between its braces: *found false where there is none.
 * Destroy `out` whatever the result. */
litryn_result litryn_table_read(litryn_allocator, const litryn_source *, litryn_u64 revision,
                                const litryn_syntax_tree *, size_t first, size_t last,
                                litryn_table_form *out, bool *found);

void litryn_table_form_destroy(litryn_table_form *);

/* That table's `\table` in the syntax tree, LITRYN_SYNTAX_NONE for none, its cells unread. */
litryn_result litryn_table_round(const litryn_source *, litryn_u64 revision,
                                 const litryn_syntax_tree *, size_t first, size_t last,
                                 size_t *node);

/* The cell whose place holds the position `at`, NULL for one in none: a `|` ends the cell before
 * it. */
const litryn_table_form_cell *litryn_table_form_at(const litryn_table_form *, size_t at);

/* The number the option `name` of the call `node` is written as: 0 without it, SIZE_MAX for
 * anything but a whole number. */
litryn_result litryn_table_count(const litryn_source *, litryn_u64 revision,
                                 const litryn_syntax_tree *, size_t node, const char *name,
                                 size_t *out);

#endif
