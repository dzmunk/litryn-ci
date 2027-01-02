#ifndef LITRYN_PUBLISHING_ROWS_H
#define LITRYN_PUBLISHING_ROWS_H

#include "chunk_driver.h"
#include "publishing_internal.h"
#include "record_ids.h"
#include <stddef.h>

/* The locations a row owns. A member can be one origin, an array of them
 * or a record containing them. An origin names its file: a position alone
 * would move with an edit of another.
 * Both the graph and its table rows use their declared member offsets.
 * The count and stride of an array come from the declaration. */
typedef struct location
{
    size_t at, count, stride;
    const struct location *inside;
} location;

/* Where a table is, as links say it: at its place in the graph, or so far behind it at its place in
 * the collector. */
#define ROW_TABLE_COLLECTED sizeof(litryn_publishing)

/* How a row names another. A number below the rows its own declaration added is of a row made
 * before the declarations, whose tables must then begin them where they did. What a later stage
 * names is no link: `later` has it. */
typedef enum row_link_form
{
    ROW_LINK_TO,        /* A row of table `in` by its number less `plus`; SIZE_MAX for none. */
    ROW_LINK_OBJECT,    /* A tree node's row, of the table its kind has. */
    ROW_LINK_PAGES,     /* How many pages the document declares before it, */
    ROW_LINK_SET_IN,    /* and how many are written in texts before it. */
    ROW_LINK_APART,     /* Nonzero where it names what no table lists: such a row isn't taken. */
    ROW_LINK_APART_64,  /* The same of a litryn_u64, */
    ROW_LINK_APART_FLAG /* and of a bool. */
} row_link_form;

typedef struct row_link
{
    size_t at, count, stride;
    const struct row_link *inside; /* Of the record there. */
    row_link_form form;
    size_t in, plus; /* The table, by its place in the graph. */
    size_t some;     /* The place of how many rows it names from there on; zero: the one. */
} row_link;

/* What a member is as its row is read, which only a later stage fills. */
typedef enum row_read
{
    ROW_READ_ZERO,
    ROW_READ_NONE,      /* SIZE_MAX, */
    ROW_READ_NO_NAME,   /* a name's "", */
    ROW_READ_PLACE,     /* the map that moves nothing, */
    ROW_READ_NO_LENGTH, /* lengths of nothing, */
    ROW_READ_GIVEN      /* and a pointer that its graph gives each row, whatever it was. */
} row_read;

/* Where a row says that a later stage fills a member: always, where a name is given, or where a
 * flag is set. */
typedef enum row_when
{
    ROW_ALWAYS,
    ROW_NAMED,
    ROW_FLAGGED
} row_when;

typedef struct row_late
{
    size_t at, size;
    row_read as;
    row_when when;
    size_t where; /* The name's place, or the flag's. */
} row_late;

/* Where a table stands in what holds it, and its rows: their places in the source, NULL for none,
 * the rows they name, and what of them later stages fill. Rows of a table without links are not
 * taken from one graph into the next. */
typedef struct graph_table
{
    size_t at, size, alignment;
    const location *fields;
    const row_link *links;
    const row_late *later;
    /* Zero, or the graph's list of where each row stands that was read, for a table that a later
     * stage puts in an order of its own. */
    size_t places;
    void (*settle)(void *row); /* Zeroes what lies between a row's members (ROW_SETTLE). */
} graph_table;

/* Room for a row of any table. */
typedef struct row_unit
{
    _Alignas(max_align_t) unsigned char bytes[_Alignof(max_align_t)];
} row_unit;

/* So that two rows that say the same are the same bytes: the oracle's, on copies of its own. Of a
 * large record GCC 13 zeroes members as well. */
#if defined(__has_builtin) && (defined(__clang__) || __GNUC__ >= 15)
#if __has_builtin(__builtin_clear_padding)
#define ROW_SETTLE(row) __builtin_clear_padding(row)
#define ROWS_SETTLE true
#endif
#endif
#ifndef ROW_SETTLE
#define ROW_SETTLE(row) ((void)(row))
#define ROWS_SETTLE false
#endif

/* Table `t`, below LITRYN_PUBLISH_TABLES, and its rows in the graph being collected. */
const graph_table *litryn_publish_table(size_t t);
litryn_vector *litryn_publish_table_rows(collector *c, size_t t);
/* The same of a finished graph's own table. */
const litryn_vector *litryn_publish_graph_rows(const litryn_publishing *p, size_t t);
/* `each` at every origin of `row`, in one order, with the one in its place in `other` (NULL
 * without), until one is refused. */
typedef bool row_origin_visit(void *user, litryn_authored_origin *at,
                              const litryn_authored_origin *other);
bool litryn_publish_row_origins(const location *fields, void *row, const void *other,
                                row_origin_visit *each, void *user);

/* How many rows each table has before a declaration's, and how many pages are declared. */
typedef struct row_count
{
    size_t rows[LITRYN_PUBLISH_TABLES], pages;
} row_count;

/* A graph's declarations: a chunk each, its record how many rows it added to each table. */
struct litryn_publishing_rows
{
    litryn_allocator allocator;
    litryn_driver_sequence *chunks;
    litryn_vector answers; /* What each name gave, by name. */
    litryn_vector beside;  /* The statements between the declarations. */
    litryn_vector edited;  /* litryn_u64: those edited since, though every answer stood. */
    litryn_record_ids versions;
    size_t name_bytes; /* What the names took when every declaration was read last. */
    row_count end;     /* Behind the last declaration. */
};

#endif
