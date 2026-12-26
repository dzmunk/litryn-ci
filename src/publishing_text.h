#ifndef LITRYN_PUBLISHING_TEXT_H
#define LITRYN_PUBLISHING_TEXT_H
/* Where a text stands in the publication, and the graph as that text sees it (PUBLISHING "A text's
 * own pages"). A text is composed, shown and edited on its own pages alone, numbered from the first
 * of them, so a page that comes or goes elsewhere changes none of its numbers. */
#include "publishing.h"

/* A page as its text numbers it, in the publication's order, and a frame, in the order the text
 * runs through them; SIZE_MAX for none. A plain number is the publication's. */
typedef struct litryn_text_page
{
    size_t own;
} litryn_text_page;

typedef struct litryn_text_frame
{
    size_t own;
} litryn_text_frame;

/* The text's numbers [own, own + count), which are the publication's [first, first + count). */
typedef struct litryn_text_run
{
    size_t own, first, count;
} litryn_text_run;

/* The runs of a text's pages or frames, `count` numbers in all: where there is one it is `only`,
 * and `rows` is NULL. */
typedef struct litryn_text_runs
{
    size_t count, run_count, capacity;
    litryn_text_run only, *rows;
} litryn_text_runs;

/* Where a text stands: a paginate's on the pages it needs, one run where no other page is set
 * between them; a story's on those its frames are on; a header's copy on one. */
typedef struct litryn_text_stand
{
    litryn_text_runs pages, frames;
} litryn_text_stand;

/* Where story `story` of the graph stands. */
litryn_result litryn_text_stand_make(litryn_allocator, const litryn_publishing *, size_t story,
                                     litryn_text_stand *out);
void litryn_text_stand_destroy(litryn_allocator, litryn_text_stand *);
/* A copy, the caller's to destroy. */
litryn_result litryn_text_stand_copy(litryn_allocator, const litryn_text_stand *,
                                     litryn_text_stand *out);

/* The publication's number of a text's page or frame, and the text's of the publication's;
 * SIZE_MAX for none, a page the text does not stand on among them. */
size_t litryn_text_stand_page(const litryn_text_stand *, litryn_text_page);
size_t litryn_text_stand_frame(const litryn_text_stand *, litryn_text_frame);
litryn_text_page litryn_text_stand_own(const litryn_text_stand *, size_t page);
litryn_text_frame litryn_text_stand_own_frame(const litryn_text_stand *, size_t frame);
/* How many of the text's pages stand before page `page` of the publication: the first of its pages
 * from there on, as the text numbers it. */
size_t litryn_text_stand_before(const litryn_text_stand *, size_t page);

/* The graph `base` as its text `story` alone sees it: the text's pages and frames, numbered as the
 * text numbers them, the text as its one story, 0, and of the objects standing in text its own.
 * What a page is by its place in the publication (its side, its label, its occurrence, the first
 * of its paginate) and what stands on it for the text to go round are the publication's, which
 * alone tells what stands on a page (litryn_publishing_page_anchors). All else
 * it borrows from `base`, which is no such view itself, and from `stand`, so both outlive it. It
 * lasts as long as what is composed on it is read: whoever composes the text, or goes on with it
 * or with its later pages, holds one for the call and hands on none. */
litryn_result litryn_publishing_text_view(litryn_allocator, const litryn_publishing *base,
                                          size_t story, const litryn_text_stand *stand,
                                          litryn_publishing **out);

/* A page or a frame of `*graph` as the graph that has them all numbers it, `*graph` then being that
 * one. */
size_t litryn_publishing_whole_page(const litryn_publishing **graph, size_t page);
size_t litryn_publishing_whole_frame(const litryn_publishing **graph, size_t frame);

#endif
