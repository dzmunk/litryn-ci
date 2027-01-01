#ifndef LITRYN_TABLE_EDIT_H
#define LITRYN_TABLE_EDIT_H

#include "litryn/authored.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "source_change.h"
#include <stdbool.h>

/* What a command does with the table a selection stands in (EDITOR_APP "Tables from the page"). The
 * cells it takes are those of the smallest rectangle that holds the first and the last the
 * selection takes something of; an empty cell one of its ends stands in is one. */
typedef enum litryn_table_operation
{
    LITRYN_TABLE_JOIN = 0,      /* Makes them one cell, their texts one under another. */
    LITRYN_TABLE_ROW_ABOVE,     /* As many empty rows as they stand in, for one cell one, */
    LITRYN_TABLE_ROW_BELOW,     /* above or below them. */
    LITRYN_TABLE_COLUMN_BEFORE, /* Columns likewise. */
    LITRYN_TABLE_COLUMN_AFTER,
    LITRYN_TABLE_ROWS_OUT,    /* Takes out their rows, */
    LITRYN_TABLE_COLUMNS_OUT, /* or their columns. */
    LITRYN_TABLE_HEADER,      /* Repeats the first row on every page, or no longer. */
    LITRYN_TABLE_WHOLE,       /* Keeps it in one column that holds it, or no longer. */
    LITRYN_TABLE_NEXT,      /* Selects the text of the next cell; past the last, of a new row's, */
    LITRYN_TABLE_PREVIOUS,  /* or of the one before. */
    LITRYN_TABLE_OUT,       /* Takes the table out, with a gap that parted it from other text. */
    LITRYN_TABLE_UPRIGHT,   /* Sets their text upright, */
    LITRYN_TABLE_TURN_LEFT, /* a quarter to the left, */
    LITRYN_TABLE_TURN_OVER, /* upside down, */
    LITRYN_TABLE_TURN_RIGHT /* or a quarter to the right. */
} litryn_table_operation;

/* Why a command leaves the table as it is. */
typedef enum litryn_table_refusal
{
    LITRYN_TABLE_DONE = 0,
    LITRYN_TABLE_NO_CELL,     /* The selection's ends stand in no cells of one table. */
    LITRYN_TABLE_ONE_CELL,    /* One cell alone is to be joined, */
    LITRYN_TABLE_ACROSS,      /* or header or footer rows with others. */
    LITRYN_TABLE_PROBLEM,     /* It is not closed, a `\cell` has text beside it, or its rows do not
                               * agree on where a cell stands. */
    LITRYN_TABLE_NUMBER,      /* What it counts by is not written as a whole number. */
    LITRYN_TABLE_COLUMNS,     /* A list of its columns' is written elsewhere, for others too. */
    LITRYN_TABLE_LAST_ROW,    /* No row would be left, */
    LITRYN_TABLE_LAST_COLUMN, /* or no column. */
    LITRYN_TABLE_UNTURNED     /* A cell to be turned holds what only an upright one may (LANGUAGE
                               * "Turned cells"). */
} litryn_table_refusal;

/* Whether a table stands whole in a column that holds it (LANGUAGE `keep-together`), and whether it
 * would without an option of its own. */
typedef struct litryn_table_keeps
{
    bool whole, otherwise;
} litryn_table_keeps;

/* The edits of one, none where it refuses, and what is selected after it. */
typedef struct litryn_table_change
{
    litryn_table_refusal refusal;
    litryn_source_change made;
    size_t start, length; /* In the source as they leave it: a cell's text, or a caret's place. */
} litryn_table_change;

/* `operation` on the table round `first` and `last`, the ends of a selection in the source. What it
 * does not change keeps its bytes: cells, comments, options and the spaces between them; cells that
 * span over new or taken rows and columns grow or shrink by them, and `header-rows`, `footer-rows`
 * and `column-widths` follow. A row left without a cell of its own goes too. New options are
 * written `name:value` where `compact`. `keeps` is the table's; NULL: as its own option alone says.
 * Destroy `out` whatever the result. */
litryn_result litryn_table_edit(litryn_allocator, const litryn_source *, litryn_source_id,
                                litryn_u64 revision, const litryn_syntax_tree *,
                                const litryn_authored_result *, size_t first, size_t last,
                                litryn_table_operation operation, const litryn_table_keeps *keeps,
                                bool compact, litryn_table_change *out);

void litryn_table_change_destroy(litryn_table_change *);

#endif
