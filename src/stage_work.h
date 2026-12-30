#ifndef LITRYN_STAGE_WORK_H
#define LITRYN_STAGE_WORK_H
#include <stddef.h>
#include <stdint.h>

/* What one stage did with its records in one publication, each record in the stage's own unit (a
 * paragraph, a line, a page, a unit of the reply): those it made anew, copied or moved from a held
 * result, compared with another record, encoded as bytes for a reader, and walked, read past
 * without any of those. A record taken by reference counts in none. Work that grows with the
 * document shows here as counts that grow with it. */
typedef struct litryn_stage_count
{
    size_t made, copied, compared, encoded, walked;
} litryn_stage_count;

/* The stages of a publication, in the order they run. */
typedef enum litryn_stage
{
    LITRYN_STAGE_REALIZATION,
    LITRYN_STAGE_VIEW,
    LITRYN_STAGE_GRAPH,
    LITRYN_STAGE_PROJECTION,
    LITRYN_STAGE_LAYOUT_INPUTS,
    LITRYN_STAGE_SHAPING,
    LITRYN_STAGE_LINE_BREAKS,
    LITRYN_STAGE_COMPOSER,
    LITRYN_STAGE_LINE_GEOMETRY,
    LITRYN_STAGE_PAGINATION,
    LITRYN_STAGE_GLYPH_GEOMETRY,
    /* What the text's lines are drawn in: the paragraphs read, and their pieces walked. */
    LITRYN_STAGE_DECORATIONS,
    LITRYN_STAGE_DISPLAY,
    LITRYN_STAGE_DISPLAY_PIECES,
    LITRYN_STAGE_SEMANTICS,
    /* A row for each chunk of the view, whatever it holds. */
    LITRYN_STAGE_TARGETS,
    /* What the inspection and the editing capture take from the last ones, by runs of pages and
     * line by line (page_moves.h). */
    LITRYN_STAGE_PAGE_MOVES,
    /* Placed tables made, old rows checked, table parts, bands and repeats copied,
     * and tables, ranges and lines visited. */
    LITRYN_STAGE_TABLES,
    LITRYN_STAGE_INSPECTION,
    /* Its texts put together: runs of lines made the publication's, segments of their indexes
     * copied to where they stand, their pages walked. */
    LITRYN_STAGE_SCENE,
    LITRYN_STAGE_SERIALIZATION,
    LITRYN_STAGE_HTML,
    /* Not a publication's: a reveal finding a source place's stop or its pending page, walking the
     * text's chunks and mappings, the composition's lines and the page's cells (the
     * control without held chunks, every stop); compared counts the pages whose cells it
     * searched. */
    LITRYN_STAGE_REVEAL,
    /* Not a publication's either: what is wrong with the document, told with each reply
     * (litryn_live_problems): read where they are found (made), taken over into the list of them
     * all (copied), held against what the host has (compared), and told it (encoded). */
    LITRYN_STAGE_PROBLEMS,
    LITRYN_STAGES
} litryn_stage;

typedef struct litryn_stage_work
{
    litryn_stage_count stage[LITRYN_STAGES];
    /* Subset of graph records made across all attempts, including sizing retries. */
    size_t graph_text_made;
    size_t graph_entries_numbered; /* Entries the semantic index numbered, not those it held. */
    /* Paragraph shaper input, including probes and retries, excluding context. */
    size_t shaper_bytes;
    /* Glyph records built by shaping (including replay) and shaping record
     * pairs read when locating the change in a kept paragraph search. */
    size_t glyphs_built, shapes_compared;
    size_t language_comparisons; /* Checks between groups of graphemes during discovery. */
    size_t spacing_clusters, edge_clusters, tracking_pairs;
    /* Lines the composer's searches composed to know them, rather than work them out from their two
     * ends (PARAGRAPH_OPTIMIZATION "A line from its two ends"); those composed to be placed, of
     * breaks a search had chosen; and the kept ones that follow another line than they did ("Kept
     * lines"). */
    size_t exact_lines, placed_lines, kept_edges;
    size_t resume_inputs, resume_item_bytes;
    /* Glyph geometry's runs made (litryn_glyph_geometry_work.runs_made), its walks of its runs
     * whose change was found over every line and not in the composition's patch alone
     * (runs_rederived), and those made whole, a defect (runs_redone): always zero. */
    size_t runs_made, runs_rederived, runs_redone;
    /* Searches for paragraph labels in paragraph order, excluding sequential reads. */
    size_t label_seeks;
    /* Cells the editing indexes, each text's and the publication's, read one by one to check, and
     * those of kept lines read again for their word, sentence and paragraph edges. */
    size_t checked_cells;
    size_t edge_visits;    /* Cells, targets and text read for word and sentence edges. */
    size_t reserved_cells; /* Cells reserved for lines this capture builds. */
    size_t break_clusters; /* Clusters inspected for hard-break cell storage. */
    /* Post-edit relocation reads of stop-source segments and individual stop positions.
     * Excludes the verification walk. */
    size_t relocation_segments, relocation_stops;
    /* The composer's resumed searches that took the kept selection past a checkpoint where every
     * state moved by one offset, and where the state it crosses from was least by its cost to go
     * (PARAGRAPH_OPTIMIZATION "Resumed search"); and those that composed another state's kept least
     * completion where that state was ("Least completions"). */
    size_t converged_by_offset, converged_by_cost, converged_by_completion;
} litryn_stage_work;

static inline size_t litryn_stage_sum(size_t a, size_t b)
{
    return b > SIZE_MAX - a ? SIZE_MAX : a + b;
}

/* `to` gains `from`'s counts, each saturating. */
static inline void litryn_stage_count_add(litryn_stage_count *to, const litryn_stage_count *from)
{
    to->made = litryn_stage_sum(to->made, from->made);
    to->copied = litryn_stage_sum(to->copied, from->copied);
    to->compared = litryn_stage_sum(to->compared, from->compared);
    to->encoded = litryn_stage_sum(to->encoded, from->encoded);
    to->walked = litryn_stage_sum(to->walked, from->walked);
}

static inline void litryn_stage_work_add(litryn_stage_work *to, const litryn_stage_work *from)
{
    for (size_t i = 0; i < LITRYN_STAGES; ++i)
    {
        litryn_stage_count_add(&to->stage[i], &from->stage[i]);
    }
    to->graph_text_made = litryn_stage_sum(to->graph_text_made, from->graph_text_made);
    to->graph_entries_numbered =
        litryn_stage_sum(to->graph_entries_numbered, from->graph_entries_numbered);
    to->relocation_segments = litryn_stage_sum(to->relocation_segments, from->relocation_segments);
    to->relocation_stops = litryn_stage_sum(to->relocation_stops, from->relocation_stops);
    to->reserved_cells = litryn_stage_sum(to->reserved_cells, from->reserved_cells);
    to->break_clusters = litryn_stage_sum(to->break_clusters, from->break_clusters);
    to->label_seeks = litryn_stage_sum(to->label_seeks, from->label_seeks);
    to->checked_cells = litryn_stage_sum(to->checked_cells, from->checked_cells);
    to->edge_visits = litryn_stage_sum(to->edge_visits, from->edge_visits);
    to->runs_made = litryn_stage_sum(to->runs_made, from->runs_made);
    to->runs_rederived = litryn_stage_sum(to->runs_rederived, from->runs_rederived);
    to->shaper_bytes = litryn_stage_sum(to->shaper_bytes, from->shaper_bytes);
    to->glyphs_built = litryn_stage_sum(to->glyphs_built, from->glyphs_built);
    to->shapes_compared = litryn_stage_sum(to->shapes_compared, from->shapes_compared);
    to->spacing_clusters = litryn_stage_sum(to->spacing_clusters, from->spacing_clusters);
    to->edge_clusters = litryn_stage_sum(to->edge_clusters, from->edge_clusters);
    to->language_comparisons =
        litryn_stage_sum(to->language_comparisons, from->language_comparisons);
    to->tracking_pairs = litryn_stage_sum(to->tracking_pairs, from->tracking_pairs);
    to->exact_lines = litryn_stage_sum(to->exact_lines, from->exact_lines);
    to->placed_lines = litryn_stage_sum(to->placed_lines, from->placed_lines);
    to->kept_edges = litryn_stage_sum(to->kept_edges, from->kept_edges);
    to->resume_inputs = litryn_stage_sum(to->resume_inputs, from->resume_inputs);
    to->resume_item_bytes = litryn_stage_sum(to->resume_item_bytes, from->resume_item_bytes);
    to->runs_redone = litryn_stage_sum(to->runs_redone, from->runs_redone);
    to->converged_by_offset = litryn_stage_sum(to->converged_by_offset, from->converged_by_offset);
    to->converged_by_cost = litryn_stage_sum(to->converged_by_cost, from->converged_by_cost);
    to->converged_by_completion =
        litryn_stage_sum(to->converged_by_completion, from->converged_by_completion);
}
#endif
