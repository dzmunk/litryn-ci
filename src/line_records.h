#ifndef LITRYN_LINE_RECORDS_H
#define LITRYN_LINE_RECORDS_H
#include "line_compose.h"
#include "litryn/vector.h"
#include "packed_records.h"
#include <string.h>

/* Justification, font expansion, tracking and margin protrusion each make a record of each line
 * and, in the lines' order, records of its opportunities and its adjustments: three streams, of
 * which protrusion leaves the last two empty. The records stand with the composition's lines
 * (PUBLISHING "Proportionate updates"): a stage makes those of the lines a build composed, and the
 * results that take the lines read them there. The stage's typed readers interpret them. */
typedef enum litryn_line_stream
{
    LITRYN_LINE_STREAM_LINES,
    LITRYN_LINE_STREAM_OPPORTUNITIES,
    LITRYN_LINE_STREAM_ADJUSTMENTS,
    LITRYN_LINE_STREAMS
} litryn_line_stream;

/* What stands before a line of a chunk: records of the two other streams, and what a stage
 * counts. As many as a composition's records are, 32 bits hold them. */
typedef struct litryn_line_tally
{
    litryn_u32 opportunities, adjustments, adjusted, overfull;
} litryn_line_tally;

/* What one stage made of the lines one build composed: a line's records name lines, clusters and
 * measurement fragments as that composition numbers its own (litryn_line_compose_piece), and
 * opportunities and adjustments by their place in the streams. Those of many lines are packed once
 * all are made, and then their streams are empty. */
struct litryn_line_records
{
    litryn_allocator allocator;
    litryn_vector streams[LITRYN_LINE_STREAMS];
    litryn_packed_records *packed; /* LITRYN_LINE_STREAMS of them, NULL for fewer lines. */
    litryn_vector tallies; /* litryn_line_tally, before each line and past the last; or none. */
};

/* By how much the numbers a record names differ from the result's. */
typedef struct litryn_line_numbers
{
    size_t line, cluster, fragment;
} litryn_line_numbers;

/* A stage's result: its records of a composition's lines, kept with them, or all its own when
 * `flat`, numbered as the result numbers them. */
typedef struct litryn_line_set
{
    litryn_line_compose_view composed; /* Its pieces are read unless it is flat. */
    litryn_line_stage stage;
    bool flat, kept;          /* `kept`: `own` is the composition's now. */
    litryn_line_records *own; /* What its build makes: `alone` of a flat one. */
    litryn_line_records alone;
    litryn_line_numbers at; /* What the line at hand, being made, is numbered from. */
    size_t total[LITRYN_LINE_STREAMS];
    size_t adjusted, overfull; /* What its lines count (litryn_line_set_add). */
    size_t taken, ranges;      /* The lines others made, and in how many pieces. */
} litryn_line_set;

/* The records at hand: those of the result's lines [first, end), where their chunk has them.
 * Zero-initialize. */
typedef struct litryn_line_record_reader
{
    const litryn_line_records *records;
    size_t first, end;
    litryn_line_numbers at;
} litryn_line_record_reader;

/* An empty set for the composition's lines, its records of these sizes: with `keep` they are to
 * stand with the composition, which has none of the stage yet, else it is flat. A set stays where
 * it is. */
litryn_result litryn_line_set_init(litryn_line_set *, litryn_allocator,
                                   const litryn_line_compose_view *, litryn_line_stage,
                                   const size_t sizes[LITRYN_LINE_STREAMS],
                                   const size_t alignments[LITRYN_LINE_STREAMS], bool keep);

/* Makes line `line` of the result, the set's next, and ends with litryn_line_set_add; or adds
 * nothing: the stage refuses the line. */
typedef litryn_result (*litryn_line_make_fn)(void *user, size_t line);

/* Gives an empty set its lines in order, each that no other build made as `make` makes it, and
 * keeps its records with the composition unless it is flat. It has them all unless `make` refused
 * one, where it ends. */
litryn_result litryn_line_set_build(litryn_line_set *, litryn_line_make_fn make, void *user);
/* The last record of the lines' stream is the result's next line, with the last ones of the other
 * two, all numbered from `at`. `adjusted` and `overfull` add to the set's. */
litryn_result litryn_line_set_add(litryn_line_set *, size_t adjusted, bool overfull);
void litryn_line_set_destroy(litryn_line_set *);
void litryn_line_records_destroy(litryn_line_records *);

/* Moves the reader to the records of line i of the set. */
void litryn_line_record_seek(const litryn_line_set *, litryn_line_record_reader *, size_t i);

/* Line i's place in the records at hand, one of the set's lines. Its opportunities and adjustments
 * are read while it is at hand. */
static inline size_t litryn_line_record_at(const litryn_line_set *s, litryn_line_record_reader *r,
                                           size_t i)
{
    if (i < r->first || i >= r->end)
    {
        litryn_line_record_seek(s, r, i);
    }
    return i - r->at.line;
}

/* Record i of a stream of the records at hand, as it is stored, into `out`, of the stream's size.
 */
static inline void litryn_line_record_read(const litryn_line_record_reader *r,
                                           litryn_line_stream stream, size_t i, void *out,
                                           size_t size)
{
    const litryn_packed_records *packed = r->records->packed;
    if (packed && packed[stream].count)
    {
        litryn_packed_record_read(&packed[stream], i, out);
        return;
    }
    memcpy(out, (const unsigned char *)r->records->streams[stream].data + i * size, size);
}
#endif
