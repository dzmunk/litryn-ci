#ifndef LITRYN_CLUSTER_PARTS_H
#define LITRYN_CLUSTER_PARTS_H
#include "forward_targets.h"
#include "litryn/vector.h"

/* A shaped cluster of a line: the displayed text's bytes [start, end) it draws, among the line's
 * [line_start, line_end), and its box. */
typedef struct litryn_cluster_box
{
    size_t line, line_start, line_end;
    size_t start, end;
    litryn_i64 left, right;
    bool rtl;
} litryn_cluster_box;

/* The bytes of one grapheme of a cluster that one text holds, and their part of its box. */
typedef struct litryn_cluster_part
{
    size_t start, end, target;
    litryn_i64 left, right;
    bool joined; /* Its grapheme goes on in the next part, another text's. */
    bool empty;  /* Its grapheme shows nothing and has no width (a soft hyphen, a word joiner). */
} litryn_cluster_part;

/* Cuts one evaluated text's clusters, those of a line after one another. */
typedef struct litryn_cluster_cuts
{
    const litryn_evaluated_snapshot *text;
    const litryn_forward_targets *targets;
    litryn_vector parts; /* litryn_cluster_part: of the cluster cut last, in logical order. */
    litryn_vector marks; /* A byte for each of line `line`'s and one for its end. */
    litryn_vector held;  /* A line's or a cluster's text that lies in two chunks. */
    size_t line;
    litryn_text_cursor near;
} litryn_cluster_cuts;

litryn_result litryn_cluster_cuts_init(litryn_cluster_cuts *, litryn_allocator,
                                       const litryn_evaluated_snapshot *,
                                       const litryn_forward_targets *);
void litryn_cluster_cuts_destroy(litryn_cluster_cuts *);

/* A sufficient condition for the last grapheme to have a visible part:
 * the final scalar itself shows. An invisible final scalar alone proves
 * nothing about the rest of the grapheme. */
bool litryn_cluster_end_shows(const unsigned char *text, size_t length);

/* Whether a grapheme boundary stands before byte `at` of the box's line: one does at its two ends,
 * and at every scalar's start where the text does not decode. */
litryn_result litryn_cluster_boundary(litryn_cluster_cuts *, const litryn_cluster_box *, size_t at,
                                      size_t *visits, size_t limit, bool *out);

/* Cuts a cluster at every grapheme boundary in it and at every border between texts (EDITING
 * "Unicode boundaries"): a ligature's letters, a letter in one text and its accent in another.
 * The graphemes that show something share its box evenly, the first at its left, or at its right in
 * right-to-left text; the texts of one grapheme share the grapheme's. `count` receives how many
 * parts it has: two or more, in cuts->parts, or 1 for a whole cluster, one grapheme of one text, or
 * where the box is too narrow for every part to have a width or something but a text holds some of
 * it. */
litryn_result litryn_cluster_cut(litryn_cluster_cuts *, const litryn_cluster_box *, size_t *visits,
                                 size_t limit, size_t *count);
#endif
