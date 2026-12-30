#ifndef LITRYN_LINE_RECORDS_H
#define LITRYN_LINE_RECORDS_H
#include "line_compose.h"
#include "litryn/vector.h"

/* Justification, font expansion, tracking and margin protrusion each make a record of each line
 * and, in the lines' order, records of its opportunities and its adjustments: three streams, of
 * which protrusion leaves the last two empty. This layer stores and numbers a stage's streams, by
 * reference where a result takes lines of an earlier one (PUBLISHING "Proportionate updates"); the
 * stage's typed readers interpret them. */
typedef enum litryn_line_stream
{
    LITRYN_LINE_STREAM_LINES,
    LITRYN_LINE_STREAM_OPPORTUNITIES,
    LITRYN_LINE_STREAM_ADJUSTMENTS,
    LITRYN_LINE_STREAMS
} litryn_line_stream;

/* The records of the lines one build made, in rows of LITRYN_LINE_ROW lines. The results that take
 * some of them share it. */
typedef struct litryn_line_chunk litryn_line_chunk;
#define LITRYN_LINE_ROW 64u

/* Consecutive lines of a chunk with their opportunities and adjustments, as a result numbers them:
 * by stream its first record, one past its last, and what the chunk's number of a record adds to
 * become the result's. */
typedef struct litryn_line_piece
{
    const litryn_line_chunk *chunk;
    size_t first[LITRYN_LINE_STREAMS], end[LITRYN_LINE_STREAMS], delta[LITRYN_LINE_STREAMS];
    /* By how much the lines, clusters and measurement fragments its records name moved from those
     * their build named. */
    size_t line, cluster, fragment;
} litryn_line_piece;

/* A result's records: in pieces, each holding its chunk, or all in the stage's streams when it is
 * `flat`. */
typedef struct litryn_line_directory
{
    /* Where the stage makes a line's records, and which outlive the directory: every line's when it
     * is flat, else those of the row at hand. */
    litryn_vector *streams[LITRYN_LINE_STREAMS];
    size_t size[LITRYN_LINE_STREAMS]; /* Of a record of each. */
    bool flat;
    litryn_vector pieces;
    litryn_line_chunk *made; /* The chunk of the lines its build made. */
    size_t total[LITRYN_LINE_STREAMS];
    size_t adjusted, overfull; /* What its lines count (litryn_line_directory_add). */
    size_t taken, ranges;      /* The lines it takes, and in how many of its pieces. */
} litryn_line_directory;

/* The records at hand, by stream: the result's numbers of the first and of one past the last, and
 * the first; and by how much the numbers they name moved, a line's own opportunities' and
 * adjustments' too. Zero-initialize. */
typedef struct litryn_line_record_reader
{
    size_t first[LITRYN_LINE_STREAMS], end[LITRYN_LINE_STREAMS];
    const unsigned char *records[LITRYN_LINE_STREAMS];
    size_t line, opportunity, adjustment, cluster, fragment;
} litryn_line_record_reader;

/* A directory without lines yet of the stage's three empty streams; with `keep` later results can
 * take lines from it, else it is flat. */
litryn_result litryn_line_directory_init(litryn_line_directory *, litryn_allocator,
                                         litryn_vector *const streams[LITRYN_LINE_STREAMS],
                                         bool keep);

/* The lines a result takes from an earlier one, `from`, not flat: those that its composition,
 * `now`, took from the earlier one's, `then`. */
typedef struct litryn_line_reuse
{
    const litryn_line_directory *from;
    const litryn_line_compose_result *now, *then;
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_line_reuse;

/* Makes line `line` of the stage at hand, the directory's next, and ends with
 * litryn_line_directory_add, or takes lines from it on (litryn_line_directory_take), or adds
 * nothing: the stage refuses the line. */
typedef litryn_result (*litryn_line_make_fn)(void *user, size_t line);

/* Gives a directory that has none its `lines` lines in order: those it takes by reference, moved as
 * their composition moved them, and each other one as `make` makes it. It has them all unless
 * `make` refused one, where it ends. */
litryn_result litryn_line_directory_build(litryn_line_directory *, size_t lines,
                                          const litryn_line_reuse *, litryn_line_make_fn make,
                                          void *user);
/* The next `lines` lines are those of `from`, not flat, from its line `earlier` on, their clusters
 * and fragments moved by `moved`. */
litryn_result litryn_line_directory_take(litryn_line_directory *, const litryn_line_directory *from,
                                         size_t earlier, size_t lines,
                                         const litryn_line_compose_shift *moved);
/* The first of a built directory's lines [line, end) that its build made; `end` when it took them
 * all. */
size_t litryn_line_directory_made(const litryn_line_directory *, size_t line, size_t end);
/* The last record of the lines' stream is the result's next line, with the last ones of the other
 * two. They name lines, clusters and fragments as the result numbers them, opportunities and
 * adjustments by their place in the streams, which are emptied when a row is full. `adjusted` and
 * `overfull` add to the directory's. */
litryn_result litryn_line_directory_add(litryn_line_directory *, size_t adjusted, bool overfull);
void litryn_line_directory_destroy(litryn_line_directory *);

/* Moves the reader to the records about record i of a stream, one of the directory's. */
void litryn_line_record_seek(const litryn_line_directory *, litryn_line_record_reader *,
                             litryn_line_stream, size_t i);

/* Record i of a stream, one of the directory's. */
static inline const void *litryn_line_record(const litryn_line_directory *d,
                                             litryn_line_record_reader *r, litryn_line_stream s,
                                             size_t i)
{
    if (i < r->first[s] || i >= r->end[s])
    {
        litryn_line_record_seek(d, r, s, i);
    }
    return r->records[s] + (i - r->first[s]) * d->size[s];
}
#endif
