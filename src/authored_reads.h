#ifndef LITRYN_AUTHORED_READS_H
#define LITRYN_AUTHORED_READS_H

#include "authored_reuse.h"

/* What a reading of a document hangs on. A share of an authored result keeps note of what is asked
 * of it, wherever it is asked, so that a later result can be told apart by it: where that answers
 * all of it as this one did, the reading is the same reading, and none of it is done again.
 * A question is noted where the storage answers it (authored_reuse_query.c), so a reader need not
 * say what it reads. An origin is the exception: a reader keeps it as a place in the source, which
 * litryn_authored_followed_origin moves; what it copies from there is noted as those bytes.
 * One reader at a time asks a share that keeps note. */
typedef struct litryn_authored_reads litryn_authored_reads;
typedef struct litryn_authored_followed litryn_authored_followed;

/* What is asked of a node. */
enum
{
    LITRYN_ASKED_NODE = 1u << 0, /* Its kind, flags and origins, and how much it has else; */
    LITRYN_ASKED_SAYS = 1u << 1, /* what it says itself: a name, a number, the bytes of a text; */
    LITRYN_ASKED_ENTRIES = 1u << 2,  /* what its entries hold; */
    LITRYN_ASKED_HOLDS = 1u << 3,    /* whether it has a child, */
    LITRYN_ASKED_COUNT = 1u << 4,    /* and how many; */
    LITRYN_ASKED_BLANK = 1u << 5,    /* whether it is blank text, */
    LITRYN_ASKED_IS_BLANK = 1u << 6, /* which it is. */
    /* The reader updates its chunks from differences between this body's children. One of them that
     * holds a body whose own are held as a sequence in one result alone
     * (litryn_authored_reuse_sequence) differs. */
    LITRYN_ASKED_ITEMS = 1u << 7,
    LITRYN_ASKED_ONLY = 1u << 8, /* Which call is all a text holds (litryn_authored_only_call), */
    LITRYN_ASKED_IS_ONLY = 1u << 9, /* whether one is, and of that call, that it is; */
    LITRYN_ASKED_PASSED = 1u << 10, /* and of a child, that it stood as if not written. */
    /* What holds it, a paragraph aside: one asked nothing else may go, and what it held is asked
     * the same of itself. */
    LITRYN_ASKED_HELD = 1u << 11,
    LITRYN_ASKED_CHILD = 1u << 12 /* From this bit on: how many children up to the last told. */
};

/* An owned share of `result` that keeps note from now on; NULL in *out where a result was lowered
 * without what an update needs (litryn_authored_result_has_locators): nothing is known of what its
 * readers ask. */
litryn_result litryn_authored_reads_begin(const litryn_authored_result *result,
                                          litryn_authored_result **out);
/* `noted`, begun on a later result and asked nothing yet, knows all that `was` was asked too, a
 * share ended: for a reader that reads again only what changed. `followed` says what did, NULL
 * where both are one result. Who read what it replaced, or across it, asks again: of what it put
 * there nothing is known. */
litryn_result litryn_authored_reads_keep(litryn_authored_result *noted,
                                         const litryn_authored_result *was,
                                         const litryn_authored_followed *followed);
/* No more is noted: the share answers as any result does. Fails where a note could not be kept. */
litryn_result litryn_authored_reads_end(litryn_authored_result *noted);
void litryn_authored_reads_destroy(litryn_authored_reads *reads);

/* A reading compared with a later result. A new numbering or a new document leaves it
 * unstated. A changed answer makes the reading invalid. When it stands, positions can move
 * across the changed ranges of the source. Nodes enclosing a change also give the positions
 * of their individual origins, including endpoints inside changed ranges.
 * The vectors and the map are owned even on failure. Destroy them after the last query. */
struct litryn_authored_followed
{
    const litryn_authored_result *was, *now; /* Borrowed. */
    bool stated;
    bool items;  /* `bodies` has every recorded text whose children changed, and those in it. */
    bool stands; /* All answers still stand, including those within changed items. */
    size_t visited;
    litryn_edit_map changes;
    litryn_vector around;   /* litryn_followed_origin */
    litryn_vector bodies;   /* litryn_followed_body */
    litryn_vector children; /* litryn_authored_child_change */
};

typedef struct litryn_followed_origin
{
    litryn_authored_handle node;
    litryn_authored_origin was, now;
} litryn_followed_origin;

typedef struct litryn_followed_body
{
    litryn_authored_handle content;
    size_t first, count; /* In children. */
} litryn_followed_body;

/* `was` is the ended share, `now` the current result over `source`. Borrow both results. */
litryn_result litryn_authored_reads_follow(const litryn_authored_result *was,
                                           const litryn_authored_result *now,
                                           const litryn_source *source,
                                           litryn_authored_followed *out);
void litryn_authored_followed_destroy(litryn_authored_followed *out);

/* Whether what ends at `end` ends before every change, and so stands where it stood. */
bool litryn_authored_followed_before(const litryn_authored_followed *followed, size_t end);
/* Whether a recorded origin can be placed in the new source. */
bool litryn_authored_followed_origin(const litryn_authored_followed *followed,
                                     litryn_authored_origin *origin);

/* Make an owned share of the new result, transferring the notes from `was` only on success.
 * All earlier borrowers of the reading must first have finished. */
litryn_result litryn_authored_reads_transfer(litryn_authored_result *was,
                                             const litryn_authored_result *now,
                                             const litryn_authored_followed *followed,
                                             litryn_authored_result **out);

/* For the comparison. A node added since the reading has no notes. The byte ranges are
 * half-open. An insertion inside a range meets it. */
litryn_u32 litryn_authored_reads_asked(const litryn_authored_reads *reads, litryn_u32 index);
/* The same of the share `result`; every answer where it keeps no note. */
litryn_u32 litryn_authored_result_asked(const litryn_authored_result *result,
                                        litryn_authored_handle node);
bool litryn_authored_reads_meet(const litryn_authored_reads *reads, size_t start, size_t end);
bool litryn_authored_reads_whole(const litryn_authored_reads *reads);

/* For the storage: `reads` is a result's that keeps note, ended or not. */
void litryn_authored_reads_note(litryn_authored_reads *reads, litryn_authored_handle node,
                                litryn_u32 what);
void litryn_authored_reads_note_child(litryn_authored_reads *reads, litryn_authored_handle owner,
                                      size_t index);
void litryn_authored_reads_note_bytes(const litryn_authored_result *result,
                                      const litryn_authored_origin *bytes);
void litryn_authored_reads_note_all(litryn_authored_reads *reads);

/* litryn_authored_result_node for a reader that asks no more of the children than whether there
 * are any: `child_count` is one where there are. */
litryn_result litryn_authored_result_itself(const litryn_authored_result *result,
                                            litryn_authored_handle node,
                                            litryn_authored_node_info *out);
/* The child at `index` of `owner`, null in *out past the last: for a reader that takes them one by
 * one and stops when it has what it looks for, which asks no more than those before. */
litryn_result litryn_authored_result_next_child(const litryn_authored_result *result,
                                                litryn_authored_handle owner, size_t index,
                                                litryn_authored_handle *out);

/* A question with an answer of its own (litryn_authored_blank_text): what is asked between the two
 * is not noted, but `what` of `node`, zero where the question failed. `noting` is what the first
 * returned. */
bool litryn_authored_reads_pause(const litryn_authored_result *result);
void litryn_authored_reads_resume(const litryn_authored_result *result, bool noting,
                                  litryn_authored_handle node, litryn_u32 what);

#endif
