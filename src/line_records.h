#ifndef LITRYN_LINE_RECORDS_H
#define LITRYN_LINE_RECORDS_H
#include "litryn/vector.h"

/* Both justification and font expansion produce the same three streams.
 * A directory belongs to just one stage. Its typed reader interprets the
 * records, this layer owns storage and numbering only. */
/* Records kept by reference between results (PUBLISHING "Proportionate updates"). */
typedef struct litryn_line_chunk litryn_line_chunk;

/* One paragraph's lines and their opportunities and adjustments: records of a chunk as the build
 * that made them numbered them, and what to add to each number to make it this result's. */
typedef struct litryn_line_segment
{
    const litryn_line_chunk *chunk;
    /* The paragraph in this composition and, for kept records, the alignment and fitting
     * used for it. Paragraphs without lines have no segment. */
    size_t paragraph;
    unsigned char flags;
    const void *lines;
    const void *opportunities;
    const void *adjustments;
    size_t line_count, opportunity_count, adjustment_count;
    /* This result's numbers of the first line, opportunity and adjustment. */
    size_t first_line, first_opportunity, first_adjustment;
    size_t line_delta, opportunity_delta, adjustment_delta, cluster_delta, fragment_delta;
    /* Nonzero space adjustments or expanded fragments, and overfull lines.
     * Prefixes are in the chunk, so slices have constant-time totals. */
    size_t adjusted, adjusted_before, overfull_lines, overfull_before;
    /* This result's numbers of the paragraph's first composed cluster and measurement fragment
     * (SIZE_MAX none): what a later result moves the paragraph by. */
    size_t first_cluster, first_fragment;
} litryn_line_segment;

/* The immutable directory lives with the records it names. Each piece
 * holds a consecutive run of paragraphs with identical request flags.
 * Positions are unsigned differences from the chunk's numbering. */
typedef struct litryn_line_piece
{
    const litryn_line_chunk *chunk;
    size_t first, from, count;
    size_t paragraph, line, opportunity, adjustment, cluster, fragment;
} litryn_line_piece;

struct litryn_line_chunk
{
    litryn_allocator allocator;
    size_t references;
    struct chunk_block *blocks;
    litryn_vector segments;
    size_t adjusted, overfull, block_size;
};

typedef struct litryn_line_directory
{
    /* A flat build has one segment inline or a vector. A kept build owns
     * one reference per piece, even on a failed append later in the build. */
    litryn_vector segments, pieces;
    litryn_line_segment one;
    size_t segment_count, adjusted, overfull;
    bool flat;
} litryn_line_directory;

typedef struct litryn_line_record_reader
{
    const litryn_line_piece *piece;
    const litryn_line_segment *row, *end;
} litryn_line_record_reader;

const litryn_line_piece *litryn_line_piece_at(const litryn_line_directory *, size_t);
litryn_line_segment litryn_line_piece_read(const litryn_line_piece *, size_t);
litryn_result litryn_line_piece_append(litryn_line_directory *, litryn_line_piece);

/* block_size: the largest block a chunk of kept records takes for more than one paragraph; zero for
 * a flat directory, without a chunk. */
litryn_result litryn_line_directory_init(litryn_line_directory *, litryn_allocator,
                                         size_t block_size, litryn_line_chunk **);
void litryn_line_directory_destroy(litryn_line_directory *);
void litryn_line_chunk_release(const litryn_line_chunk *);
litryn_result litryn_line_chunk_add(litryn_line_directory *, litryn_line_chunk *,
                                    const litryn_vector *, const litryn_vector *,
                                    const litryn_vector *, litryn_line_segment *);
litryn_line_segment litryn_line_segment_at(const litryn_line_directory *, size_t);
const litryn_line_segment *litryn_line_record_seek(const litryn_line_directory *,
                                                   litryn_line_record_reader *, unsigned kind,
                                                   size_t);
#endif
