#ifndef LITRYN_CONTENT_OCCURRENCES_H
#define LITRYN_CONTENT_OCCURRENCES_H

#include "content_calls.h"
#include "litryn/vector.h"

/* One node of a story's content where it was realized: its place in the tree of them, whose parents
 * come before their children, and what made it. */
typedef struct litryn_content_occurrence
{
    litryn_flow_owner owner;
    size_t parent;
    litryn_u32 level; /* In how many it stands, one more than its parent: the text's own in none. */
    bool invocation;  /* Explicit authored call-placement boundary, including empty output. */
    bool forward;     /* Explicit permission declaration, never inferred from a reference. */
    /* The story's call that made it or is made there (content_calls.h); SIZE_MAX for none, and in a
     * standalone realization. */
    size_t call;
    bool has_reference;
    litryn_content_reference reference; /* Its source, the text's, is not told. */
    /* Its maker gives `reference_call`, the others being found from what it stands in: SIZE_MAX for
     * a reference of a standalone realization. */
    litryn_content_placement placed;
    litryn_authored_handle authored; /* AUTHORED only, no retained snapshot. */
    litryn_semantic_made made;       /* GENERATED only: its name, a null call for no call's. */
    size_t context;
} litryn_content_occurrence;

/* Occurrence `i` of a text's sequence, less than their count (litryn_text_sequence_end), every
 * number the story's. */
litryn_content_occurrence litryn_content_occurrence_at(const litryn_text_sequence *,
                                                       litryn_content_cursor *, size_t i);

/* Where it stands among the calls alone. */
litryn_content_placement litryn_content_placement_at(const litryn_text_sequence *,
                                                     litryn_content_cursor *, size_t i);

/* Its node, level and parent alone, and its parent alone. */
typedef struct litryn_content_occurrence_node
{
    litryn_authored_handle authored; /* Null for a generated one. */
    size_t parent;
    litryn_u32 level;
    litryn_flow_domain domain; /* Its owner's. */
    bool called;               /* A call made it or is made there. */
} litryn_content_occurrence_node;

litryn_content_occurrence_node litryn_content_occurrence_node_at(const litryn_text_sequence *,
                                                                 litryn_text_cursor *, size_t i);
size_t litryn_content_occurrence_parent(const litryn_text_sequence *, litryn_text_cursor *,
                                        size_t i);
bool litryn_content_occurrence_same(const litryn_content_occurrence *,
                                    const litryn_content_occurrence *);

/* What the command of an occurrence found when it was opened, which what stands in it needs past a
 * cut and no context tells. Of a figure or an anchored object whose `object` stands in no line of
 * text: that, its wrap's places counted from the construct's own (litryn_text_wrap_moved), its
 * `place` (litryn_text_paragraph.object_place) and how many columns it spans as one, `span`;
 * `above`: its caption is written first and keeps with it, the object made after that. Of a
 * \\contents: what it lists, and the `least` level of those, which its headings' entries indent
 * from. */
typedef struct litryn_content_found
{
    litryn_text_object object;
    unsigned place, span;
    bool above;
    litryn_typography_listing contents;
    unsigned least;
} litryn_content_found;

/* The occurrences a realization is making, every number the story's: those of the scope enclosing
 * every item and those open inside it at the last cut, which what follows reads, and those since.
 */
typedef struct litryn_content_occurrences
{
    litryn_vector records; /* litryn_content_occurrence: the scope's, then those since the cut. */
    litryn_vector open;    /* The same: those open at the cut, the one at level k + 1 the k-th. */
    litryn_vector levels;  /* litryn_text_level: theirs, lent to the build. */
    litryn_vector found;   /* What those open found, where they did, by level. */
    size_t scope;          /* How many are the scope's; 0 before the first cut. */
    size_t cut;            /* So many were made before the last cut. */
    litryn_content_calls calls;
    litryn_vector marks; /* The generated notes' marks (litryn_content_occurrences_mark). */
} litryn_content_occurrences;

litryn_result litryn_content_occurrences_init(litryn_content_occurrences *, litryn_allocator);
void litryn_content_occurrences_destroy(litryn_content_occurrences *);
size_t litryn_content_occurrences_count(const litryn_content_occurrences *);
/* The next one, placed among the calls: its own call is met before it (litryn_content_calls_meet),
 * each time its invocation is entered. A generated note's body, entered after its text or under an
 * \\endnotes, stands in the call its mark does, `mark` its occurrence; SIZE_MAX for all else. */
litryn_result litryn_content_occurrences_add(litryn_content_occurrences *,
                                             const litryn_content_occurrence *, size_t mark);
/* The one last added found this as it was opened: while it is open it is told of it, past every cut
 * made in it too, where it is kept with its node. What it names outlives every holder of the text.
 */
litryn_result litryn_content_occurrences_find(litryn_content_occurrences *,
                                              const litryn_content_found *);
/* What the one at `level` of those open found, and itself at *of; NULL for nothing. Until the next
 * is added. */
const litryn_content_found *litryn_content_occurrences_found(const litryn_content_occurrences *,
                                                             size_t level,
                                                             const litryn_content_occurrence **of);
/* The one last added is a generated note's mark, whose body comes later. */
litryn_result litryn_content_occurrences_mark(litryn_content_occurrences *);
/* Occurrence `i` while it is the scope's, was open at the last cut or was made since, else NULL.
 * Until the next is added. */
const litryn_content_occurrence *litryn_content_occurrences_get(const litryn_content_occurrences *,
                                                                size_t i);
/* The one at `level` of those open at the last cut, or the scope's own at none; NULL for none. */
const litryn_content_occurrence *
litryn_content_occurrences_level(const litryn_content_occurrences *, size_t level);
/* Whether what is open at the last cut, as many as `depth` inside the text's own, nodes of
 * `authored` whose contexts are of `store`, gives what stands in it all that what was open round
 * chunk `at` of the text `then` of store `had` gave: the same nodes, called with what no byte of
 * `touched` is in, or others whose contexts give the same (litryn_typography_context_gives_same)
 * and tell all, as those of a paragraph parted. */
bool litryn_content_occurrences_open_same(
    const litryn_content_occurrences *, const litryn_authored_result *authored,
    const litryn_edit_index *touched, const litryn_typography_store *store,
    const litryn_text_sequence *then, const litryn_typography_store *had, size_t at, size_t depth);
/* The build cut (litryn_text_build_cut) after those made, `contexts` before what is next, which
 * stands in as many as `depth` inside the scope and in no call: those since the last cut are given
 * to it with the calls met, in memory of `lasting`, which outlives every holder of the text. With
 * no chunk made since the scope's cut there may be none. */
litryn_result litryn_content_occurrences_cut(litryn_content_occurrences *, litryn_text_build *,
                                             litryn_allocator lasting, size_t contexts,
                                             size_t depth);
/* After chunks taken by the build, every occurrence made before them cut: theirs are made, as many
 * as it counts, and the scope and what is open inside it, as many as `depth`, are read. */
litryn_result litryn_content_occurrences_taken(litryn_content_occurrences *, litryn_text_build *,
                                               size_t depth);

#endif
