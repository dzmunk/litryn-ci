#ifndef LITRYN_PAGE_BOX_H
#define LITRYN_PAGE_BOX_H
#include "litryn/types.h"
#include <stdbool.h>

/* Source-free Q31.32-inch page descriptor, not edit permission. Extents and body
 * endpoints are nonnegative signed-domain values. Overflow ink remains unclipped. */
typedef struct litryn_page_box
{
    litryn_i64 paper_width, paper_height;
    litryn_i64 body_left, body_top, body_right, body_bottom;
    litryn_i64 consumed_flow_extent;
    bool source_page, blank, overfull;
} litryn_page_box;

/* The flows whose lines a page sets: the text's own, and its notes' bodies', which are composed
 * after the whole text and stand in footnote areas (litryn_publishing_flow_column.area_of) at the
 * feet of earlier pages. What is put into the text moves the numbers of the lines after it by as
 * much, and those of every note's lines: so of the lines of a page, only those of one flow are
 * numbered alike wherever the page stands. */
#define LITRYN_PAGE_FLOW_TEXT 0u
#define LITRYN_PAGE_FLOW_NOTES 1u
#define LITRYN_PAGE_FLOWS 2u

/* One placed line's column and reading ordinal. Paint order may differ from
 * story order; neither these bounds nor order grant editing permission. */
typedef struct litryn_line_box
{
    litryn_i64 left, top, right, bottom;
    size_t page, order;
    size_t frame; /* The graph frame this line is placed in. */
} litryn_line_box;

bool litryn_line_box_equal(litryn_line_box, litryn_line_box);
bool litryn_page_box_valid(litryn_page_box);
bool litryn_page_box_same_layout(litryn_page_box, litryn_page_box);
bool litryn_page_box_equal(litryn_page_box, litryn_page_box);
#endif
