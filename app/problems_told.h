#ifndef LITRYN_PROBLEMS_TOLD_H
#define LITRYN_PROBLEMS_TOLD_H
#include "litryn/vector.h"
#include "source_projection.h"
#include <stddef.h>

/* What a host holds of a document's problems, and what each reply tells it: what changed since the
 * last one, and no more (EDITOR_APP "Problems"). The host moves what it holds with the source, as
 * litryn_problems_told_move does here, and then makes the changes. */

/* A problem as it is told, each a word of its record: its code; its bytes in the source, `length`
 * from `at` on; the text that shows them, [from, to) UTF-16; and where a page marks it, if one does
 * (litryn_document_problem.marked): the page, all ones for none, its frame, all ones for the page
 * itself, and the box. */
typedef struct litryn_told_problem
{
    litryn_u64 code, at, length, from, to, page, frame;
    litryn_i64 box[4];
} litryn_told_problem;

/* Behind `kept` more that stay, `removed` go and `added` come. */
typedef struct litryn_told_change
{
    size_t kept, removed, added;
} litryn_told_change;

/* What was replaced of a text: [from, to) by `inserted`. */
typedef struct litryn_told_span
{
    size_t from, to, inserted;
} litryn_told_span;

typedef struct litryn_problems_told
{
    litryn_vector held;    /* litryn_told_problem, in order: what the host holds. */
    litryn_vector next;    /* What it holds once it has read a reply with `changes`. */
    litryn_vector changes; /* litryn_told_change: what the reply tells, */
    size_t added;          /* and how many come with them, each in its place in `next`. */
    /* The document and the number of its list (litryn_live_problems_made) that the reply tells: one
     * that is told again has not changed. 0 where the host was not told of one: all of the next is
     * placed anew. */
    litryn_u64 document, made;
} litryn_problems_told;

litryn_result litryn_problems_told_init(litryn_problems_told *, litryn_allocator);
void litryn_problems_told_destroy(litryn_problems_told *);

/* Holds none, as a host that is told the whole list does. */
void litryn_problems_told_forget(litryn_problems_told *);
/* Moves what the host holds with a replacement in the source's bytes and in the text that shows
 * them. One the replacement cuts goes. */
void litryn_problems_told_move(litryn_problems_told *, const litryn_told_span *bytes,
                               const litryn_told_span *text);

/* Finds what a reply tells of the `made`th list of `document`'s problems (litryn_document_problem,
 * in the order they are told), each placed in the source that `shown` shows, which `bytes` was last
 * replaced in. After a failure it tells nothing, and the next reply puts the host's list right: as
 * after a list that could not be made, `problems` NULL. */
litryn_result litryn_problems_told_change(litryn_problems_told *, litryn_u64 document,
                                          litryn_u64 made, const litryn_vector *problems,
                                          const litryn_source_projection *shown,
                                          const litryn_told_span *bytes);

/* How many the host holds once it has read the reply, and that it has. */
size_t litryn_problems_told_count(const litryn_problems_told *);
void litryn_problems_told_read(litryn_problems_told *);
#endif
