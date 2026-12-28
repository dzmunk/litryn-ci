#ifndef LITRYN_PAGE_ANSWERS_H
#define LITRYN_PAGE_ANSWERS_H
/* What a text that stands on many pages (a header, a footer, any text an artwork repeats) asks of
 * the one it is set on, and what that page answers (PUBLISHING "Copies of repeated texts"): its
 * label, the last page's, or the heading of a kind that is current there (LANGUAGE §8 "running
 * heads"). What a text asked is recorded with its answers, so that what was made for one page is
 * shown on every other that answers alike. */
#include "held_text.h"
#include "litryn/vector.h"
#include "publishing.h"

typedef enum litryn_page_question_kind
{
    LITRYN_PAGE_LABEL,      /* The page's: \\page-number. */
    LITRYN_PAGE_LAST_LABEL, /* The last page's: \\page-count. */
    LITRYN_PAGE_HEADING     /* A heading's text: \\ref(\\heading). */
} litryn_page_question_kind;

typedef enum litryn_page_heading_which
{
    LITRYN_PAGE_HEADING_BEFORE, /* The last one on an earlier page. */
    LITRYN_PAGE_HEADING_FIRST,  /* The first on the page; with none on it, as BEFORE. */
    LITRYN_PAGE_HEADING_LAST    /* The last on the page; with none on it, as BEFORE. */
} litryn_page_heading_which;

typedef struct litryn_page_question
{
    litryn_page_question_kind kind;
    /* Of a heading: its level, zero for any, and what of it is shown
     * (litryn_typography_reference_shown). */
    litryn_page_heading_which which;
    unsigned level, show;
    /* The id of the paginate or story whose headings are read; "" for the text the page is of, on
     * any other page every text, in reading order. */
    const char *from;
} litryn_page_question;

typedef struct litryn_page_answer
{
    const char *text; /* `length` bytes and a NUL; "" where there is no such heading. */
    size_t length;
    size_t title_at; /* Where a heading's title begins in it; SIZE_MAX for none. */
} litryn_page_answer;

/* Each question a text asked, once, in the order first asked, with its answer. */
typedef struct litryn_page_asked
{
    litryn_vector rows;     /* litryn_page_exchange */
    litryn_held_text names; /* What the rows spell. */
} litryn_page_asked;

typedef struct litryn_page_exchange
{
    litryn_page_question question;
    litryn_page_answer answer;
} litryn_page_exchange;

litryn_result litryn_page_asked_init(litryn_page_asked *, litryn_allocator);
void litryn_page_asked_destroy(litryn_page_asked *);
/* A name of the answers, equal for the same answers to the same questions; `seed` tells the texts
 * that asked them apart. */
litryn_u64 litryn_page_asked_name(const litryn_page_asked *, litryn_u64 seed);

/* A heading that was set on a page: its entry in the index, its text owner and level, and the page
 * of its first line. */
typedef struct litryn_page_heading
{
    size_t entry, story, page;
    unsigned level;
} litryn_page_heading;

typedef struct litryn_page_answers litryn_page_answers;
/* Appends every heading of the answers' index that was set and printed (litryn_page_heading), in
 * the index's order. */
typedef litryn_result litryn_page_headings_fn(const litryn_page_answers *, void *user,
                                              litryn_vector *out);

/* What the pages of one graph answer. A heading is read of `index`; where they were set is asked
 * for when a heading first is, and each table made from that once. With that goes what is known of
 * the texts' calls whatever page they stand on. */
struct litryn_page_answers
{
    litryn_allocator allocator;
    const litryn_publishing *graph;
    /* Of the graph: how many pages it has, its text owners and its paginates. */
    size_t page_count, story_count, sequence_count;
    const litryn_publishing_story *stories;
    const litryn_publishing_sequence *sequences;
    const litryn_semantic_index *index;
    litryn_page_headings_fn *headings;
    void *user;
    litryn_page_asked *asked; /* Where what is asked is recorded; NULL for nowhere. */
    bool listed;
    litryn_vector set;          /* litryn_page_heading */
    litryn_vector tables[7][2]; /* By level, zero for any; every owner's, and each one's own. */
    bool made[7][2];
    litryn_vector text; /* The last answer's. */
    /* The calls that met a limit of one call, by node, with the words that say which. */
    litryn_vector stopped;
    litryn_held_text words;
};

/* Borrows all but the allocator until litryn_page_answers_destroy. */
litryn_result litryn_page_answers_init(litryn_page_answers *, litryn_allocator,
                                       const litryn_publishing *graph,
                                       const litryn_semantic_index *,
                                       litryn_page_headings_fn *headings, void *user);
void litryn_page_answers_destroy(litryn_page_answers *);
/* What page `page` answers, valid until the next question; recorded where the answers say. Without
 * answers (a text evaluated apart from any publication) the graph gives its labels. *known false
 * for a heading then, and for one of a text the graph does not have. */
litryn_result litryn_page_answers_ask(litryn_page_answers *, const litryn_publishing *graph,
                                      size_t page, const litryn_page_question *,
                                      litryn_page_answer *out, bool *known);
/* Whether page `page` answers all that was asked as it was answered. */
litryn_result litryn_page_answers_same(litryn_page_answers *, size_t page,
                                       const litryn_page_asked *, bool *same);
/* The name (litryn_page_asked_name) of what page `page` answers to what was asked; *known false
 * where it does not answer. */
litryn_result litryn_page_answers_name(litryn_page_answers *, size_t page,
                                       const litryn_page_asked *, litryn_u64 seed, litryn_u64 *name,
                                       bool *known);
/* `call` of a repeated text met a limit of one call (SCRIPTING "Limits of one call"), which its
 * `words` say: what a run may take is the same on every page, so for no other is it run again. */
litryn_result litryn_page_answers_stop(litryn_page_answers *, litryn_authored_handle call,
                                       const char *words);
/* Those words, or NULL. */
const char *litryn_page_answers_stopped(const litryn_page_answers *, litryn_authored_handle call);
#endif
