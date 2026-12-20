#ifndef LITRYN_BLOCK_LAYOUT_H
#define LITRYN_BLOCK_LAYOUT_H
#include "chunk_driver.h"
#include "line_geometry.h"
#include "record_ids.h"
#include "stage_work.h"

/* Private paragraph blocks: each paragraph's lines (line geometry's) between its space before and
 * after. Signed Q31.32 inches, positive downward. A paragraph's positions are relative to its own
 * outer start, zero: a paragraph is placed by what stands before it, which block layout does not
 * keep, so a paragraph whose lines and spacing are unchanged is the same record wherever it
 * stands (the frame flow places paragraphs, litryn_block_layout_stacked_line stacks them).
 * Inline origin is always zero; lower inline geometry is unchanged. */
typedef struct litryn_block_layout_spacing_request
{
    const litryn_line_geometry_result *geometry;
    size_t paragraph, input_paragraph, line_count;
    litryn_layout_unit content_extent;
} litryn_block_layout_spacing_request;

typedef struct litryn_block_layout_spacing
{
    litryn_layout_unit before, after;
} litryn_block_layout_spacing;

typedef litryn_result (*litryn_block_layout_spacing_fn)(void *,
                                                        const litryn_block_layout_spacing_request *,
                                                        litryn_block_layout_spacing *);

typedef struct litryn_block_layout_result litryn_block_layout_result;

typedef struct litryn_block_layout_request
{
    const litryn_line_geometry_result *geometry;
    litryn_block_layout_spacing_fn spacing;
    void *spacing_user;
    /* Optional: the result built on the line geometry `geometry`'s paragraphs were walked from
     * (litryn_line_geometry_walk). A paragraph line geometry took, whose spacing is the one it was
     * made with, is taken by reference unmade (chunk_driver.h); the others are made. Only its
     * records are read. Any other previous is ignored. */
    const litryn_block_layout_result *previous;
    /* With previous, when spacing_stated: the only input paragraphs whose spacing may differ from
     * the one previous's paragraph was made with, numbered as now, as spacing_range_count
     * ascending, disjoint [first, end) pairs. Not spacing_stated: every paragraph taken has its
     * spacing asked and compared. */
    bool spacing_stated;
    const size_t *spacing_ranges;
    size_t spacing_range_count;
    /* Optional, borrowed for the call: the session's record ids, which each paragraph made anew
     * takes. NULL: every id is zero. */
    litryn_record_ids *ids;
    /* The oracle, with previous: every paragraph taken is made again and compared with the one
     * taken (litryn_driver_stage.verify); a difference refuses the build. */
    bool verify;
} litryn_block_layout_request;

/* A paragraph, its positions from its outer start (zero): its content starts after its space
 * before and ends its lines' extent later, its outer end its space after past that. */
typedef struct litryn_block_layout_paragraph
{
    size_t input_paragraph, first_line, line_count;
    litryn_layout_unit before, after;
    litryn_layout_unit content_start, content_end, outer_end;
} litryn_block_layout_paragraph;

/* A line, its positions from its paragraph's outer start. */
typedef struct litryn_block_layout_line
{
    size_t input_line; /* Index into the borrowed geometry's lines. */
    size_t paragraph;  /* Ordinal in this result. */
    litryn_layout_unit block_start, baseline, block_end;
} litryn_block_layout_line;

typedef struct litryn_block_layout_work
{
    /* Of the paragraphs made, not those taken. */
    size_t paragraphs, lines, spacing_policy_calls;
    size_t zero_spacing_paragraphs, nonzero_before, nonzero_after;
    size_t empty_paragraphs; /* Zero-line records, not strut-only text Paragraphs. */
    size_t max_lines_per_paragraph;
    size_t carried_paragraphs; /* Taken from previous. */
    /* The walk's work (litryn_driver_report_count) and the spacing of taken paragraphs compared
     * with the ones their records were made with. */
    litryn_stage_count counted;
} litryn_block_layout_work;

typedef enum litryn_block_layout_outcome
{
    LITRYN_BLOCK_LAYOUT_READY = 0,
    LITRYN_BLOCK_LAYOUT_INVALID_SPACING
} litryn_block_layout_outcome;

typedef struct litryn_block_layout_report
{
    litryn_block_layout_outcome outcome;
    litryn_block_layout_result *result;
    size_t paragraph; /* SIZE_MAX unless reporting invalid spacing. */
    litryn_block_layout_work work;
} litryn_block_layout_report;

typedef struct litryn_block_layout_view
{
    const litryn_line_geometry_result *geometry;
    const litryn_block_layout_result *result;
    size_t paragraph_count, line_count;
} litryn_block_layout_view;

/* Reads a result's paragraphs and lines by number: in constant time while reading them in order,
 * else in time logarithmic in the paragraphs. Set up in place by litryn_block_layout_read and not
 * copied (it reads line geometry through its own view); valid while the result is. */
typedef struct litryn_block_layout_reader
{
    const litryn_line_geometry_result *geometry;
    size_t paragraph_count, line_count;
    const litryn_block_layout_result *result;
    litryn_line_geometry_view lines_view;
    litryn_line_geometry_reader lines;
    litryn_driver_cursor cursor;
    litryn_driver_chunk at; /* The cursor's paragraph; its record NULL for none. */
} litryn_block_layout_reader;

/* NULL spacing means exactly zero, without callbacks. Otherwise asked for each paragraph made,
 * synchronously and deterministically; no mutation/reentry of the lower chain. No callback is
 * retained. Spacing never collapses or trims: adjacent gap = previous.after + next.before,
 * including outer spacing. Destroy before the borrowed geometry. Operational failures leave the
 * report untouched. Invalid spacing publishes a semantic refusal with NULL result. Malformed lower
 * topology is an argument error. All placement additions are checked; no reflow or metric
 * callbacks. */
litryn_result litryn_block_layout_build(litryn_allocator, const litryn_block_layout_request *,
                                        litryn_block_layout_report *);
void litryn_block_layout_destroy(litryn_block_layout_result *);
/* Another result of the same records and geometry, in `allocator`, held apart from r: O(1). */
litryn_result litryn_block_layout_share(litryn_allocator allocator,
                                        const litryn_block_layout_result *r,
                                        litryn_block_layout_result **out);
litryn_result litryn_block_layout_get(const litryn_block_layout_result *,
                                      litryn_block_layout_view *);
/* Whether two results hold equal records: the check of one that took records. */
bool litryn_block_layout_equal(const litryn_block_layout_result *,
                               const litryn_block_layout_result *);

litryn_result litryn_block_layout_read(const litryn_block_layout_result *,
                                       litryn_block_layout_reader *);
/* Paragraph `paragraph` (in range), numbered as the result numbers it. */
litryn_block_layout_paragraph litryn_block_layout_paragraph_at(litryn_block_layout_reader *,
                                                               size_t paragraph);
/* Line `line` (in range), from its paragraph's outer start. */
litryn_block_layout_line litryn_block_layout_line_at(litryn_block_layout_reader *, size_t line);

/* Paragraphs stacked one after another from zero, each outer start the outer end before it: the
 * flow of a layout set without frames, read line by line in order. */
typedef struct litryn_block_layout_stack
{
    size_t paragraph;         /* The paragraph `start` is of. */
    litryn_layout_unit start; /* Its outer start in the stack. */
} litryn_block_layout_stack;

/* Line `line` (in range, not before the last one read with `stack`, which starts zero) placed in
 * the stack. */
static inline litryn_result litryn_block_layout_stacked_line(litryn_block_layout_reader *r,
                                                             litryn_block_layout_stack *stack,
                                                             size_t line,
                                                             litryn_block_layout_line *out)
{
    if (line >= r->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_block_layout_line l = litryn_block_layout_line_at(r, line);
    if (l.paragraph < stack->paragraph)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (; stack->paragraph < l.paragraph; ++stack->paragraph)
    {
        const litryn_layout_unit outer =
            litryn_block_layout_paragraph_at(r, stack->paragraph).outer_end;
        if (outer < 0 || stack->start > INT64_MAX - outer)
        {
            return LITRYN_ERROR_LIMIT;
        }
        stack->start += outer;
    }
    if (l.block_start < 0 || l.block_end < 0 || l.baseline < 0 ||
        stack->start > INT64_MAX - l.block_start || stack->start > INT64_MAX - l.block_end ||
        stack->start > INT64_MAX - l.baseline)
    {
        return LITRYN_ERROR_LIMIT;
    }
    l.block_start += stack->start;
    l.baseline += stack->start;
    l.block_end += stack->start;
    *out = l;
    return LITRYN_OK;
}

/* The stack's extent: every paragraph's outer extent summed, in time linear in the paragraphs. */
static inline litryn_result litryn_block_layout_extent(litryn_block_layout_reader *r,
                                                       litryn_layout_unit *out)
{
    litryn_layout_unit extent = 0;
    for (size_t pi = 0; pi < r->paragraph_count; ++pi)
    {
        const litryn_layout_unit outer = litryn_block_layout_paragraph_at(r, pi).outer_end;
        if (outer < 0 || extent > INT64_MAX - outer)
        {
            return LITRYN_ERROR_LIMIT;
        }
        extent += outer;
    }
    *out = extent;
    return LITRYN_OK;
}
#endif
