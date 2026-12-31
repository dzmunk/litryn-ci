#ifndef LITRYN_LINEFLOW_INTERNAL_H
#define LITRYN_LINEFLOW_INTERNAL_H
#include "lineflow.h"
#include "litryn/vector.h"
#include "shaped_fragment.h"
/* Operation-local selection/measurement/bidi engine. Lineflow, composition and
 * the optimizer safe-fact implementation may use it. No font, policy, source or patch ownership
 * lives here. */
typedef struct litryn_flow_engine litryn_flow_engine;

typedef struct litryn_flow_selection
{
    litryn_lineflow_line line;
    size_t opportunity, boundary;
    litryn_lineflow_outcome outcome;
    litryn_lineflow_reshape_reason reason;
} litryn_flow_selection;

/* The engine measures what a query reaches, once: the runs of its paragraph, from what the rows of
 * the shaping say of them, and the clusters of its row. */
litryn_result litryn_flow_create(litryn_allocator allocator, const litryn_typesetting_result *input,
                                 litryn_layout_unit measure, litryn_flow_engine **out);
void litryn_flow_destroy(litryn_flow_engine *b);
/* It was made of this shaping at this measure, so it can serve another of its users. */
bool litryn_flow_serves(const litryn_flow_engine *b, const litryn_typesetting_result *input,
                        litryn_layout_unit measure);
litryn_lineflow_work litryn_flow_work(const litryn_flow_engine *b);
/* Indexes a paragraph's opportunities from `first`, one the engine numbers from zero, to the next
 * mandatory one, *out, for selections in that paragraph alone; and opportunity i of it. */
litryn_result litryn_flow_segment(litryn_flow_engine *b, size_t paragraph, size_t first,
                                  size_t *out);
litryn_linebreak_opportunity litryn_flow_opportunity(const litryn_flow_engine *b, size_t i);
/* Prefix [start,prefix_end) is atomic and replaces old shaping with prefix_width.
 * first..last must exclude opportunities strictly inside it. */
litryn_result litryn_flow_select(litryn_flow_engine *b, size_t paragraph, size_t start,
                                 size_t first, size_t last, size_t prefix_end,
                                 litryn_layout_unit prefix_width, const litryn_flow_join *before,
                                 litryn_flow_selection *out);
/* Exact indexed sum of run-fragment magnitudes. Cluster-aligned half-open range;
 * no allocations, glyph copying or bidi. Same rounding as selection/composition. */
litryn_result litryn_flow_measure_range(const litryn_flow_engine *b, size_t start, size_t end,
                                        litryn_layout_unit *out);
size_t litryn_flow_cluster_lower(const litryn_flow_engine *b, size_t byte);
bool litryn_flow_cluster_boundary(const litryn_flow_engine *b, size_t byte);
/* Both in one search: *index is litryn_flow_cluster_lower(byte); true when byte is a boundary. */
bool litryn_flow_cluster_find(const litryn_flow_engine *b, size_t byte, size_t *index);

/* One side of a stretch of a paragraph's text: all that the stretch's width owes to where it
 * starts, or to where it ends, whatever its other side is (litryn_flow_between). */
typedef struct litryn_flow_side
{
    size_t run;                /* The run of the text inside it there, */
    int64_t design;            /* that run's units before it, a joined patch's glyphs counted, */
    litryn_layout_unit joined; /* those glyphs' own width, which is their patch's, */
    litryn_layout_unit part; /* and what the run and they take where the other side is not in it. */
    litryn_u64 distance;     /* The width of the paragraph's runs up to that run's other end. */
    litryn_layout_unit size; /* The run's font size, or an object's width, */
    litryn_u32 units_per_em; /* which has none. */
    bool joins;              /* Whether a patch's glyphs are one group with the run's there. */
} litryn_flow_side;

/* The side of the stretches whose first cluster (`starts`), or whose last, is `cluster`; `join` (or
 * NULL) the glyphs of a patch beside it there. */
litryn_result litryn_flow_side_at(const litryn_flow_engine *b, size_t cluster, bool starts,
                                  const litryn_flow_join *join, litryn_flow_side *out);
/* The width of the text from one side to one after it in its paragraph. Each run's slice
 * includes its joined glyphs in rounding, then deducts their own widths. */
litryn_result litryn_flow_between(const litryn_flow_side *from, const litryn_flow_side *to,
                                  litryn_layout_unit *out);
/* What such a stretch has of `run`, the glyphs joined there with it, `from` and `to` its sides in
 * that run (NULL: it runs on past the run there): one measurement group, as original text. */
litryn_result litryn_flow_group(const litryn_flow_engine *b, size_t run,
                                const litryn_flow_side *from, const litryn_flow_side *to,
                                litryn_shaped_fragment *out);
/* Measure the range or visit its run fragments with both boundaries already found. First
 * and last are their litryn_flow_cluster_find indexes, checked without a search. */
litryn_result litryn_flow_measure_found(const litryn_flow_engine *b, size_t start, size_t first,
                                        size_t end, size_t last, litryn_layout_unit *out);
litryn_result litryn_flow_visit_found(const litryn_flow_engine *b, size_t start, size_t first,
                                      size_t end, size_t last, litryn_shaped_fragment_fn visit,
                                      void *user);
/* What [start, end) adds to a line whose patches beside it end in `before` and begin with `after`
 * (either NULL). With neither, litryn_flow_measure_range. */
litryn_result litryn_flow_width_joined(const litryn_flow_engine *b, size_t start, size_t end,
                                       const litryn_flow_join *before,
                                       const litryn_flow_join *after, litryn_layout_unit *out);
/* The fixed letter spacing and the desired spacing of the text (LANGUAGE §6), which the index's
 * widths lack, are summed for the clusters the queries below reach, once while these stay near each
 * other in one paragraph; then each takes constant time. */
/* The desired spacing of each run, `fn` asked for it by those queries; NULL for none. */
void litryn_flow_desired_from(litryn_flow_engine *b, litryn_desired_fn fn, void *user);

/* What a paragraph has of both. */
typedef struct litryn_flow_spacing
{
    /* The least fixed letter spacing a run asks for, or zero: a lower bound on what one cluster's
     * adds to a line. */
    litryn_layout_unit floor;
    size_t tracked; /* The first cluster of the first run that asks for some; SIZE_MAX for none. */
    bool desired;   /* Some run has desired spacing. */
    bool backward;  /* Some cluster advances less than nothing: the widths of a line's parts do not
                     * add up to its own. */
    bool negative;  /* That, or some letter spacing is less than none: a line may lose width by more
                     * text. */
} litryn_flow_spacing;

litryn_result litryn_flow_spacing_of(const litryn_flow_engine *engine, size_t paragraph,
                                     litryn_flow_spacing *out);
/* Clusters [first, last) as one piece of a line: their tracked clusters' amounts, the last one's
 * and whether there is one (litryn_fixed_tracking_join). */
litryn_result litryn_flow_tracking_span(const litryn_flow_engine *b, size_t first, size_t last,
                                        litryn_fixed_tracking_span *out);
/* What a line of clusters [first, last) whose suppressed suffix starts at kept (last for none)
 * adds: the desired word spacing of its clusters before kept and the desired letter spacing of its
 * pairs, as composition adds them (litryn_desired_line). */
litryn_result litryn_flow_desired_sum(const litryn_flow_engine *b, size_t first, size_t kept,
                                      size_t last, litryn_layout_unit *out);
/* A difference of two lines' desired spacing over original text, in the paragraph of cluster
 * letter_from: the word spacing of clusters [word_from, word_to) and the letter spacing of the
 * pairs starting in [letter_from, letter_to), each negative when its range runs backwards; zero
 * without any. */
litryn_result litryn_flow_desired_change(const litryn_flow_engine *b, size_t word_from,
                                         size_t word_to, size_t letter_from, size_t letter_to,
                                         litryn_layout_unit *out);
/* A cluster's desired letter spacing class (litryn_desired_pair), empty without any. */
litryn_result litryn_flow_desired_class(const litryn_flow_engine *engine, size_t cluster,
                                        litryn_desired_class *out);
/* The most that fixed letter spacing and desired spacing take from the width a line sets a cluster
 * at: the cluster's own, and that of the pair it may form with the cluster before it. */
litryn_result litryn_flow_spacing_taken(const litryn_flow_engine *b, size_t cluster,
                                        litryn_layout_unit *out);
litryn_result litryn_flow_bidi(litryn_flow_engine *b, size_t paragraph, size_t line, size_t byte,
                               size_t length, litryn_vector *out);
#endif
