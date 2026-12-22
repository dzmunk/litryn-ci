#ifndef LITRYN_NATIVE_EDIT_CAPTURE_H
#define LITRYN_NATIVE_EDIT_CAPTURE_H
#include "inspection_capture.h"
#include "native_edit.h"

static inline int64_t litryn_native_edit_line_top(const litryn_text_display_view *d, size_t line,
                                                  int64_t top)
{
    return d->framed && top < litryn_text_display_line_box(d, line).top
               ? litryn_text_display_line_box(d, line).top
               : top;
}

/* Private, native-only stop evidence. Dense order is identical to query stop IDs;
 * source/revision belong to the query identity. Never serialized to Wasm. */
typedef struct litryn_native_edit_source
{
    size_t position;
    litryn_authored_edit_affinity affinity;
} litryn_native_edit_source;

/* A run of stops' sources kept in a chunk (PUBLISHING "Proportionate updates"):
 * immutable once built, freed with its last reference, so a later capture of the story passes it
 * on instead of copying it. Its positions are relative to the segment's base (SIZE_MAX: none). */
typedef struct litryn_native_edit_source_chunk litryn_native_edit_source_chunk;

typedef struct litryn_native_edit_source_segment
{
    const litryn_native_edit_source_chunk *chunk;
    const litryn_native_edit_source *stops; /* Positions relative to base. */
    size_t first, count;                    /* Its stops' numbers in the capture. */
    size_t base;
    /* Greatest relative position in the whole chunk (zero when none). A slice keeps
     * that bound. The closed interval from base to base + reach may wrap. */
    size_t reach;
    /* Greatest end through this segment and least start from here to the last. */
    size_t prefix_end, suffix_start;
} litryn_native_edit_source_segment;

typedef struct litryn_native_edit_capture
{
    litryn_native_edit *geometry;
    /* Every stop's source, two per cell in the index's cell order, as segments in stop order
     * (read through litryn_native_edit_source_read). */
    litryn_vector source_segments;
    size_t stop_count;
    size_t sources_kept;   /* Segments placed from the last capture's chunks (diagnostic). */
    size_t reserved_cells; /* Cells reserved for lines this capture builds. */
    size_t break_clusters; /* Clusters read to reserve cells for hard breaks. */
    size_t lines_passed;   /* Moved lines whose cells were the last capture's (diagnostic). */
    size_t word_bytes, word_boundaries, word_visits;
    /* Targets whose word and sentence edges were read: with reuse, those the cells hold and the
     * other targets of their paragraphs; from nothing, every target, for each of the two. */
    size_t edge_targets;
    /* Every text target with cells had its word edges classified: only then may a later capture
     * keep the edges of cells it copies from this one. */
    bool words_complete;
    size_t visits,
        storage_bytes; /* Mapping visits plus index reservation; retained source/query storage. */
} litryn_native_edit_capture;

/* `records` allocates the index's page chunks, which a later capture of the story may share (as
 * litryn_inspection_capture_bands'): it must outlive every index that may reference them. A zero
 * allocator gives the index its own chunks and shares nothing. */
litryn_result litryn_native_edit_capture_create(
    litryn_allocator, litryn_allocator records, const litryn_render_frame *,
    const litryn_native_inspection *, const litryn_forward_targets *,
    const litryn_native_gap_placements *, const litryn_authored_result *,
    const litryn_inspection_reuse *, litryn_native_edit_limits, litryn_native_edit_capture *);
void litryn_native_edit_capture_destroy(litryn_native_edit_capture *);

/* The range of an earlier capture's segments for a page and the end
 * of a page passed whole. Both use the display's page order. */
litryn_result litryn_native_edit_page_range(const litryn_native_edit *index, size_t page,
                                            size_t *visits, size_t limit, size_t *first,
                                            size_t *end);
size_t litryn_native_edit_skipped_end(const litryn_text_display_view *,
                                      const litryn_inspection_reuse *, size_t line, size_t *page);
/* Check index quotas including passed pages and return the storage
 * needed for cells that this capture builds. */
litryn_result litryn_native_edit_cell_bound(const litryn_text_display_view *d,
                                            const litryn_evaluated_snapshot *s,
                                            const litryn_native_gap_placements *gaps,
                                            const litryn_inspection_reuse *reuse, bool fast,
                                            litryn_native_edit_limits limits, size_t *out,
                                            size_t *visited);

/* Reads stop sources in any order, in constant time while the order is the capture's: it keeps
 * the segment of the last read. Zero-initialize, then set capture. */
typedef struct litryn_native_edit_source_reader
{
    const litryn_native_edit_capture *capture;
    size_t segment;
} litryn_native_edit_source_reader;

/* Stop i's source with its position made the capture's; refuses a stop past the capture's. */
static inline litryn_result litryn_native_edit_source_read(litryn_native_edit_source_reader *r,
                                                           size_t i, litryn_native_edit_source *out)
{
    const litryn_native_edit_capture *c = r->capture;
    const litryn_native_edit_source_segment *g = c->source_segments.data;
    const size_t n = c->source_segments.length;
    if (i >= c->stop_count || !n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t k = r->segment < n ? r->segment : 0;
    if (i < g[k].first || i - g[k].first >= g[k].count)
    {
        if (k + 1 < n && i >= g[k + 1].first && i - g[k + 1].first < g[k + 1].count)
        {
            ++k;
        }
        else
        {
            size_t lo = 0;
            size_t hi = n;
            while (hi - lo > 1)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (g[mid].first <= i)
                {
                    lo = mid;
                }
                else
                {
                    hi = mid;
                }
            }
            k = lo;
        }
        r->segment = k;
    }
    const litryn_native_edit_source *s = &g[k].stops[i - g[k].first];
    *out = (litryn_native_edit_source){s->position == SIZE_MAX ? SIZE_MAX : g[k].base + s->position,
                                       s->affinity};
    return LITRYN_OK;
}

/* Whether two edit captures hold equal cells and stop sources on the pages x's display `view`
 * makes exact (NULL: every page, and as many of each, and equal line boxes), x holding none on
 * another page. */
bool litryn_native_edit_captures_equal(const litryn_native_edit_capture *x,
                                       const litryn_native_edit_capture *y,
                                       const litryn_text_display_view *view);

/* What a page's inspection regions and editing cells read beyond its display records: the items
 * and mappings over its bytes (with their components, forwards, targets, authorities and source
 * origins), its persistent empty paragraphs and its gaps. Each page's signature holds them with
 * every number relative to the page's own base; two pages with equal display records and equal
 * semantic signatures have equal regions and cells once those bases are subtracted. Word edges
 * read the text around a cell up to the nearest line feeds: a copied cell keeps its edges unless a
 * new cell shares its segment, which is then classified again. */
typedef struct litryn_page_semantics
{
    /* Per page its signature, in a chunk a later capture of the story may share: its items part
     * (with each line's piece of it, its items signed apart, which a moved line's next signature
     * takes unread), then its paragraphs' kinds and gaps (read the pages through the functions
     * below). */
    litryn_vector pages;
    litryn_vector bases; /* litryn_page_semantic_base per page. */
    litryn_vector runs;  /* The item ranges the pages read, theirs in turn. */
    size_t copied;       /* Pages whose items part was the last capture's (diagnostic). */
    size_t taken;        /* Of them, pages taken by a paragraph-local edit, unread. */
    size_t shared; /* Of them, pages whose whole chunk was the last capture's, by reference. */
    /* Line pieces taken from the last capture's (under verify, those that would be). */
    size_t taken_pieces;
    /* Per line: its extent read (walked); its piece signed (made) or copied from the last
     * capture's; its items compared with those of the line the last capture's page had. */
    litryn_stage_count work;
} litryn_page_semantics;

/* The last capture of the same story, for pages the display matched to its pages (matches: each
 * page's, SIZE_MAX for none): a page whose items are that page's moved (the same held chunks,
 * entered at the same items, every kind's values moved by one delta) takes that page's items
 * part, its bases moved by those deltas, and that page's chunk itself when the rest of it signs
 * the same. Under verify every page is signed, and one whose items part would have been taken
 * must equal it, bytes and bases. */
/* A paragraph-local edit (PUBLISHING "The paragraph-local edit"): only `paragraph`'s
 * records changed, every later source position moved by `source` (wrapping), the targets and
 * components the last capture's. A matched page none of whose lines is the paragraph's and none
 * of whose items is one of its items (here [first_item, first_item + item_count)) is that page
 * moved, read nowhere: its items part is copied without comparing its items. A page after the
 * paragraphs is so only when their lines kept their places (`later`): else its lines may start
 * elsewhere in the text. */
typedef struct litryn_page_semantics_local
{
    /* Paragraphs [paragraph, paragraph + count), items [first_item, first_item + item_count) of
     * this capture; past them every source byte moved by `source` and every target by `targets`
     * (modular). */
    size_t paragraph, count, first_item, item_count;
    size_t source, targets;
    bool later;
} litryn_page_semantics_local;

typedef struct litryn_page_semantics_previous
{
    const litryn_page_semantics *semantics;
    const litryn_evaluated_snapshot *view;
    const litryn_forward_targets *targets;
    const size_t *matches;
    size_t match_count;
    const litryn_page_semantics_local *local; /* NULL for none. */
    /* Per display line, its move from the last display (litryn_line_moves_create), proved over
     * its own items: its piece takes that line's, its items either side proved too. */
    const litryn_line_move *moves;
    size_t move_count;
    bool verify;
} litryn_page_semantics_previous;

/* `records` makes the page chunks, which a later capture of the story may share: it must outlive
 * every capture that may reference them. A zero allocator gives the capture its own chunks and
 * shares nothing. */
litryn_result
litryn_page_semantics_create(litryn_allocator, litryn_allocator records,
                             const litryn_render_frame *, const litryn_forward_targets *,
                             const litryn_native_gap_placements *, const litryn_authored_result *,
                             const litryn_page_semantics_previous *, litryn_page_semantics *);
void litryn_page_semantics_destroy(litryn_page_semantics *);
/* For each line of the frame's display, the proof that a line the display took from the last
 * display (litryn_text_display_view.line_matches) reads the same items as that line, moved:
 * every item its range reads (with the item ending just before it) lies in the same held chunk
 * at the same place, each supplier's and mapping's numbers moved by one difference per kind, it
 * keeps its height, and neither line is a persistent empty paragraph's or holds a gap. *out holds
 * a litryn_line_move per line; NULL data when the display took none. */
litryn_result litryn_line_moves_create(litryn_allocator, const litryn_render_frame *,
                                       const litryn_forward_targets *,
                                       const litryn_native_gap_placements *,
                                       const litryn_render_frame *previous,
                                       const litryn_forward_targets *previous_targets,
                                       litryn_vector *out);

/* Adds the same proof for the lines of each page the display took whole from a page of the last
 * display (matches) whose items are not that page's (same_pages[page] SIZE_MAX, one per page): each
 * against the line at its place there. The page after a paragraph being typed in reads that
 * paragraph's end, so it is not the last one's, though all its lines but the first are. Moves holds
 * a litryn_line_move per line of the frame's display. */
litryn_result litryn_line_moves_add_pages(const litryn_render_frame *,
                                          const litryn_forward_targets *,
                                          const litryn_native_gap_placements *,
                                          const litryn_render_frame *previous,
                                          const litryn_forward_targets *previous_targets,
                                          const size_t *same_pages, litryn_vector *moves);

size_t litryn_page_semantics_page_count(const litryn_page_semantics *);
/* Per page its bases, which an inspection reuse reads (litryn_inspection_reuse.bases). */
const litryn_page_semantic_base *litryn_page_semantics_bases(const litryn_page_semantics *);
/* Whether page p of a and page q of b have equal semantic signatures. */
bool litryn_page_semantics_equal(const litryn_page_semantics *a, size_t p,
                                 const litryn_page_semantics *b, size_t q);
#endif
