#ifndef LITRYN_EVALUATED_HTML_H
#define LITRYN_EVALUATED_HTML_H
#include "evaluated_view.h"
#include "forward_targets.h"
#include "litryn/vector.h"

typedef struct litryn_native_html_kept_unit
{
    const unsigned char *bytes;
    size_t length;
    /* The bytes outlive the output (a retained unit): with parts.pieces the output refers to them
     * instead of holding a copy. */
    bool external;
    /* The packet leaves this unit out (litryn_native_inspection_segments with kept): its offsets
     * after it are less by the unit's length. */
    bool absent;
} litryn_native_html_kept_unit;

/* Bytes of a sections output held outside its buffer: `length` bytes at `bytes` stand at logical
 * offset `at`, between the buffer's bytes before and after; `unit` is the packet unit they are.
 * The buffer holds everything else in order, so logical offset at of the k-th piece is its buffer
 * offset plus the lengths of the k pieces before it. */
typedef struct litryn_section_piece
{
    size_t at, length, unit;
    const unsigned char *bytes;
    unsigned kind; /* The directory kind: 1, page `unit`'s paint; 2, packet unit `unit`. */
} litryn_section_piece;

typedef struct litryn_native_html_parts
{
    const unsigned char *svg, *packet;
    const litryn_forward_targets *edits;
    size_t svg_length, packet_length;
    /* Ascending end offsets of the packet's transport units, whose bytes are page-relative so
     * unchanged units keep identical bytes. NULL makes the whole packet one unit. */
    const size_t *packet_ends;
    size_t packet_end_count;
    /* Optional, one per unit: its retained bytes, proved current by the caller. */
    const litryn_native_html_kept_unit *packet_reuse;
    /* Optional, sections only: an initialized vector of litryn_section_piece that receives the
     * external units the output refers to rather than copies. */
    litryn_vector *pieces;
    /* Optional [start, end) byte range of each page's paint element within svg. */
    const size_t *page_spans;
    size_t page_span_count;
    /* Optional, sections with page_spans: per page, the paint svg leaves out, its span empty
     * (litryn_text_svg_paging.refer), or NULL. It stands at its span, as a piece when pieces
     * are given and copied otherwise. */
    const unsigned char *const *external_paint;
    const size_t *external_paint_lengths;
    /* Optional [start, end) of the outline definitions within svg, reused like a page. */
    size_t definitions[2];
    /* Optional, sections: [start, end) within svg of each file's picture definition, after the
     * outline definitions and before the pages (litryn_text_svg_paging.image_units). */
    const size_t *image_spans;
    size_t image_span_count;
    /* Diagnostic tuple v2; no reader/source authority. */
    size_t plan_reuse[9];
    size_t story_reuse[2]; /* Stories captured for this publication, and stories retained. */
    /* Pages of the captured stories, those matching their last pages, those whose inspection
     * and editing records were taken from there too, lines taken from the last display on other
     * pages, and those of them whose editing cells were taken from the last capture. */
    size_t page_reuse[5];
    litryn_u64 optimizer_cpu[4]; /* collect, key, searched paragraphs, ordinary replay */
    size_t publication_work[4];  /* schema 1: visited full bytes, materialized full bytes,
                                  * reserved counters */
    /* Optional expected output length, usually the previous publication's: reserved exactly up
     * front, so output about that size is written without growing its buffer. */
    size_t expected_length;
    const char *story_id; /* Optional selected-story diagnostic, borrowed during serialization. */
    bool overset;         /* Selected story has unplaced text; never grants authority. */
    bool flat_snapshot;   /* Snapshot 3 instead of 4: the same-build control. */
    bool sections;        /* LITRYNU2 envelope; complete-equivalent cap includes omitted shell. */
    bool relocated;
    bool relocated_range;
    size_t relocation_focus;
    size_t relocation_target, relocation_stop;
    litryn_u64 resource_namespace, measure, page_extent;
} litryn_native_html_parts;

/* Diagnostic serialization scope, not a combined semantic/editing owner. Each
 * story keeps its own logical byte space; component/target IDs concatenate in
 * authored story order, exactly as in native_scene. */
typedef struct litryn_native_html_story
{
    const char *id;
    const litryn_evaluated_view *view;
    const litryn_forward_targets *edits;
    bool overset;
    /* A retained story, written as its current self: its source moved by shift and the rest of its
     * data is unchanged. Its own identity is an earlier one and is not compared. */
    bool retained;
    litryn_i64 shift;
    /* Optional, per snapshot chunk (each paragraph, then the remainder): chunk bytes already
     * written for this view, at [chunk_ends[i - 1], chunk_ends[i]) (from zero), where
     * chunk_known[i]; the others are written. */
    const unsigned char *chunk_bytes;
    const size_t *chunk_ends;
    const bool *chunk_known;
    size_t chunk_count;
    /* Optional out, an initialized vector of size_t: each chunk's [start, end) in the output. */
    litryn_vector *chunk_ranges;
} litryn_native_html_story;

/* For each chunk of now (each paragraph, then the remainder): a chunk of last that writes the same
 * bytes, or SIZE_MAX. The same index is tried, then the one as far from the end. Two views
 * holding the same itemization chunk compare its suppliers only; under verify every pair is also
 * compared by value, and a disagreement refuses. */
litryn_result litryn_snapshot_chunks_match(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify);

/* Trusted native-presentation owner supplies an already checked matching SVG
 * fragment and query packet. Uses the same semantic serializer/inspector. */
litryn_result litryn_evaluated_native_html(litryn_allocator, const litryn_evaluated_view *,
                                           const unsigned char *source, size_t source_length,
                                           const litryn_native_html_parts *, size_t output_cap,
                                           litryn_vector *);

/* Snapshot 4 (3 under `flat_snapshot`) carries scoped story metadata and one
 * source/packet/page set; see PUBLICATION_UPDATES for its position-relative units.
 * The trusted producer supplies the combined packet identity and matching scene
 * paint. Duplicate story IDs, mismatched original owners or aggregate limits
 * refuse before serialization. No evaluation, source mutation or authority
 * synthesis occurs. Ordinary prose/selected-story snapshots remain version 2. */
litryn_result litryn_evaluated_publication_html(litryn_allocator, litryn_evaluated_identity,
                                                const litryn_native_html_story *, size_t count,
                                                const unsigned char *source, size_t length,
                                                const litryn_native_html_parts *, size_t cap,
                                                litryn_vector *);
#endif
