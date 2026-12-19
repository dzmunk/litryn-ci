#ifndef LITRYN_PAGE_VIEW_H
#define LITRYN_PAGE_VIEW_H
#include <stddef.h>

/* The flows a page sets lines of (PUBLISHING "Pending pages"): the text, then its notes' bodies,
 * which are composed after the text and set at the feet of earlier pages. */
#define LITRYN_PAGE_FLOW_TEXT 0u
#define LITRYN_PAGE_FLOW_NOTES 1u
#define LITRYN_PAGE_FLOWS 2u

/* A run of one flow's lines on a page: composition lines [first, first + count), the page's lines
 * [line, line + count), and the logical bytes [logical_start, logical_start + logical_length) they
 * set, every number relative to the page's own bases (its first line, composition line and logical
 * start), so a page taken whole keeps its runs wherever it moves. A page holds its runs in flow
 * order and, within a flow, in composition order; a flow with no lines on the page has no run
 * there, and the page's entry still states where that flow stands at its start (`flow_at`), which a
 * search over pages by composition line reads. Indices and offsets only: a run held in a shared
 * chunk is valid in every later generation. */
typedef struct litryn_page_flow_view
{
    size_t first, count, line, logical_start, logical_length;
    unsigned flow;
} litryn_page_flow_view;

#endif
