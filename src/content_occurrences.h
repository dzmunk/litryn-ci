#ifndef LITRYN_CONTENT_OCCURRENCES_H
#define LITRYN_CONTENT_OCCURRENCES_H

#include "content_value.h"
#include "litryn/vector.h"
#include "text_sequence.h"

/* One node of a story's content where it was realized: its place in the tree of them, whose parents
 * come before their children, and what made it. */
typedef struct litryn_content_occurrence
{
    litryn_flow_owner owner;
    size_t parent, edge; /* Its place among its parent's children. */
    bool invocation;     /* Explicit authored call-placement boundary, including empty output. */
    bool forward;        /* Explicit permission declaration, never inferred from a reference. */
    size_t call; /* Assembly-local call; SIZE_MAX outside a call or standalone realization. */
    /* Its command is its realization's `command - 1`th (litryn_content_realization_occurrence):
     * NULL in a text's sequence, which outlives it. */
    litryn_content_generator generator;
    size_t command; /* Zero for none. */
    bool has_reference;
    size_t reference_call; /* Assembly-local supplier namespace; SIZE_MAX for standalone. */
    litryn_content_reference reference;
    litryn_authored_handle authored; /* AUTHORED only, no retained snapshot. */
    size_t context;
    /* A generated note's body, entered again after its text or under an \\endnotes: 1 + its
     * mark's occurrence, whose call it belongs to; zero otherwise. */
    size_t note_mark;
} litryn_content_occurrence;

/* Whether an occurrence is an authored node's alone: no call made it or is made there, and nothing
 * generated or referred to it. */
bool litryn_content_occurrence_plain(const litryn_content_occurrence *);

/* Occurrence `i` of a text's sequence, less than their count (litryn_text_sequence_end), every
 * number the story's. The cursor is the reader's own: one near the last costs a constant. */
litryn_content_occurrence litryn_content_occurrence_at(const litryn_text_sequence *,
                                                       litryn_text_cursor *, size_t i);

/* Its node, call and parent alone, and its parent alone. */
typedef struct litryn_content_occurrence_node
{
    litryn_authored_handle authored; /* Null for a generated one. */
    size_t parent, call;
    litryn_flow_domain domain; /* Its owner's. */
} litryn_content_occurrence_node;

litryn_content_occurrence_node litryn_content_occurrence_node_at(const litryn_text_sequence *,
                                                                 litryn_text_cursor *, size_t i);
size_t litryn_content_occurrence_parent(const litryn_text_sequence *, litryn_text_cursor *,
                                        size_t i);

bool litryn_content_occurrence_same(const litryn_content_occurrence *,
                                    const litryn_content_occurrence *);

/* The occurrences a realization is making, every number the story's: those of the scope enclosing
 * every item, which what follows reads, and those since the last cut. */
typedef struct litryn_content_occurrences
{
    litryn_vector records; /* litryn_content_occurrence: the scope's, then those since the cut. */
    size_t scope;          /* How many are the scope's; 0 before the first cut. */
    size_t cut;            /* So many were made before the last cut. */
} litryn_content_occurrences;

litryn_result litryn_content_occurrences_init(litryn_content_occurrences *, litryn_allocator);
void litryn_content_occurrences_destroy(litryn_content_occurrences *);
size_t litryn_content_occurrences_count(const litryn_content_occurrences *);
litryn_result litryn_content_occurrences_add(litryn_content_occurrences *,
                                             const litryn_content_occurrence *);
/* Whether any were made since the last cut. */
bool litryn_content_occurrences_uncut(const litryn_content_occurrences *);
/* Occurrence `i` while it is the scope's or made since the last cut, else NULL. Until the next is
 * added. */
const litryn_content_occurrence *litryn_content_occurrences_get(const litryn_content_occurrences *,
                                                                size_t i);
/* The build cut (litryn_text_build_cut) after those made, `contexts` and `children` before what is
 * next: those since the last cut are given to it, in memory of `lasting`, which outlives every
 * holder of the text. With no chunk made since the scope's cut there may be none. */
litryn_result litryn_content_occurrences_cut(litryn_content_occurrences *, litryn_text_build *,
                                             litryn_allocator lasting, size_t contexts,
                                             size_t children);
/* After chunks taken by the build, every occurrence made before them cut: theirs are made, as many
 * as it counts, and the scope is read. */
litryn_result litryn_content_occurrences_taken(litryn_content_occurrences *,
                                               const litryn_text_build *);

#endif
