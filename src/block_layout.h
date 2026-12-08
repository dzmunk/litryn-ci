#ifndef LITRYN_BLOCK_LAYOUT_H
#define LITRYN_BLOCK_LAYOUT_H
#include "line_geometry.h"

/* Private continuous Paragraph flow. Signed Q31.32 inches, positive downward
 * from zero. Inline origin is always zero; lower inline geometry is unchanged. */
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

typedef struct litryn_block_layout_request
{
    const litryn_line_geometry_result *geometry;
    litryn_block_layout_spacing_fn spacing;
    void *spacing_user;
} litryn_block_layout_request;

typedef struct litryn_block_layout_paragraph
{
    size_t input_paragraph, first_line, line_count;
    litryn_layout_unit before, after;
    litryn_layout_unit outer_start, content_start, content_end, outer_end;
} litryn_block_layout_paragraph;

typedef struct litryn_block_layout_line
{
    size_t input_line; /* Index into the borrowed geometry's lines. */
    size_t paragraph;  /* Ordinal in this result. */
    litryn_layout_unit block_start, baseline, block_end;
} litryn_block_layout_line;

typedef struct litryn_block_layout_work
{
    size_t paragraphs, lines, spacing_policy_calls;
    size_t zero_spacing_paragraphs, nonzero_before, nonzero_after;
    size_t empty_paragraphs; /* Zero-line records, not strut-only text Paragraphs. */
    size_t max_lines_per_paragraph;
} litryn_block_layout_work;

typedef enum litryn_block_layout_outcome
{
    LITRYN_BLOCK_LAYOUT_READY = 0,
    LITRYN_BLOCK_LAYOUT_INVALID_SPACING
} litryn_block_layout_outcome;
typedef struct litryn_block_layout_result litryn_block_layout_result;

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
    litryn_layout_unit block_extent;
    const litryn_block_layout_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_block_layout_line *lines;
    size_t line_count;
} litryn_block_layout_view;

/* NULL spacing means exactly zero, without callbacks. Otherwise call once per
 * Paragraph, synchronously and deterministically; no mutation/reentry of the
 * lower chain. No callback is retained. Spacing never collapses or trims:
 * adjacent gap = previous.after + next.before, including outer spacing.
 * Owns only placement vectors; destroy before the borrowed geometry.
 * Operational failures leave the report untouched. Invalid spacing publishes
 * a semantic refusal with NULL result. Malformed lower topology is an argument
 * error. All placement additions are checked; no reflow or metric callbacks. */
litryn_result litryn_block_layout_build(litryn_allocator, const litryn_block_layout_request *,
                                        litryn_block_layout_report *);
void litryn_block_layout_destroy(litryn_block_layout_result *);
litryn_result litryn_block_layout_get(const litryn_block_layout_result *,
                                      litryn_block_layout_view *);
#endif
