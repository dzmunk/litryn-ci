#ifndef LITRYN_EVALUATED_HTML_H
#define LITRYN_EVALUATED_HTML_H
#include "evaluated_view.h"
#include "forward_targets.h"
#include "litryn/vector.h"

/* Bytes of a publication kept for later ones: a page's paint or key, a packet unit, a story's
 * snapshot chunk. Immutable once made and reference counted. Its allocator outlives every holder
 * (a story store's, or the publication's caller's). A unit whose bytes its publication can make
 * again from records it holds may let them go between uses (litryn_section_unit_release): then
 * `bytes` is NULL, and its length and identity stay, until they are given back exactly. */
typedef struct litryn_section_unit
{
    litryn_allocator allocator;
    size_t references, length;
    unsigned char *bytes;
} litryn_section_unit;

static inline const unsigned char *litryn_section_unit_bytes(const litryn_section_unit *u)
{
    return u->bytes;
}

/* A unit holding a copy of length bytes, with one reference. */
litryn_result litryn_section_unit_create(litryn_allocator, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **);
/* A unit of `length` bytes not yet held: released from the start (litryn_section_unit_restore). */
litryn_result litryn_section_unit_create_released(litryn_allocator, size_t length,
                                                  litryn_section_unit **);
void litryn_section_unit_hold(litryn_section_unit *);
/* Lets a unit's bytes go; its length stays. */
void litryn_section_unit_release(litryn_section_unit *);
/* Gives a released unit its bytes again: `length` bytes equal to its length, copied. */
litryn_result litryn_section_unit_restore(litryn_section_unit *, const unsigned char *bytes,
                                          size_t length);
/* Drops a reference; the last frees the unit. NULL is ignored. */
void litryn_section_unit_drop(litryn_section_unit *);

/* What a story's snapshot write left for the next one: its bindings units and its edit targets'
 * units, each held with the values it was written from as written (relative to the chunk or target
 * before), so a later write whose unit has the same values refers to that unit, unread
 * (litryn_native_html_story.written). Immutable once made and reference counted. */
typedef struct litryn_snapshot_written litryn_snapshot_written;
void litryn_snapshot_written_hold(litryn_snapshot_written *);
/* Drops a reference; the last lets its units go and frees it. NULL is ignored. */
void litryn_snapshot_written_drop(litryn_snapshot_written *);

/* A snapshot unit a write made of bytes it wrote, standing at logical offset `at` of the output. */
typedef struct litryn_snapshot_made
{
    size_t at;
    litryn_section_unit *unit;
} litryn_snapshot_made;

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

/* Bytes of an output held outside its buffer: `length` bytes at `bytes` stand at logical offset
 * `at`, between the buffer's bytes before and after. The buffer holds everything else in order,
 * so logical offset at of the k-th piece is its buffer offset plus the lengths of the k pieces
 * before it. Sections refer to retained units; a complete output to what its owner holds (the
 * svg, the packet and the writer's filled blocks), so no part of it is copied into one buffer. */
typedef struct litryn_section_piece
{
    size_t at, length, unit;
    const unsigned char *bytes;
    /* Nonzero: the piece is the base64 of this many bytes at `bytes` (a complete output's packet)
     * and `length` its encoded length, encoded only as it is written out. */
    size_t base64;
    /* 0, bytes the output's owner holds (complete output); the directory kind otherwise: 1, page
     * `unit`'s paint; 2, packet unit `unit`; 3, a story's snapshot chunk, whose unit is `held`. */
    unsigned kind;
    litryn_section_unit *held;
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
    /* Optional: an initialized vector of litryn_section_piece that receives what the output
     * refers to rather than copies. In sections, the external units; in a complete output with
     * `held`, the svg, the packet (as base64) and the writer's buffers as they fill. */
    litryn_vector *pieces;
    /* Optional, complete output with pieces: an initialized vector of litryn_vector receiving each
     * filled buffer of the writer, which then starts another instead of growing (and copying) its
     * one. The caller owns them, and keeps them with the svg and packet while the output lives. */
    litryn_vector *held;
    /* Optional [start, end) byte range of each page's paint element within svg. */
    const size_t *page_spans;
    size_t page_span_count;
    /* Without page_spans, the pages the body holds (a selected story's), each exact: the page
     * table's count. */
    size_t pages;
    /* The pages that are pending (PUBLISHING "Pending pages"); 0: every page is exact. Of them,
     * blank_pages have no last paint and are drawn blank. With pending pages, page_states gives
     * each page's (litryn_text_svg_paging.states): bit 0 pending, bit 1 blank. */
    size_t pending_pages, blank_pages;
    const unsigned char *page_states;
    /* Optional, sections with page_spans: per page, the paint svg leaves out, its span empty
     * (litryn_text_svg_paging.refer), or NULL. It stands at its span, as a piece when pieces
     * are given and copied otherwise. */
    const unsigned char *const *external_paint;
    const size_t *external_paint_lengths;
    /* Optional, sections with page_spans: each page's lines of glyph run text within its paint,
     * [start, end) pairs relative to the paint's start in ascending order, and per page the end
     * of its pairs (paint_cut_ends, page_span_count / 2 of them). A page's paint is then its
     * units: its lead before its first line and the rest after each line (kind 1), and each line
     * (kind 5), so a line moved elsewhere keeps its unit. NULL: each page's paint is one unit. */
    const size_t *paint_cuts;
    const size_t *paint_cut_ends;
    /* Optional [start, end) of the outline definitions within svg, reused like a page. */
    size_t definitions[2];
    /* Optional, sections: the snapshot's source chunks as cut for this source
     * (litryn_source_chunk_end), source_chunk_count + 1 ascending offsets from 0 to its length,
     * and per chunk the unit of its bytes as written for an equal chunk before, or NULL. With
     * pieces a known chunk is referred to (a piece of kind 3), unread; the others are written.
     * NULL cuts: cut as written. */
    const size_t *source_cuts;
    litryn_section_unit *const *source_units;
    size_t source_chunk_count;
    /* Optional out, an initialized vector of size_t: each source chunk's [start, end) in the
     * output. */
    litryn_vector *source_ranges;
    /* Optional, sections: [start, end) within svg of each file's picture definition, after the
     * outline definitions and before the pages (litryn_text_svg_paging.image_units). */
    const size_t *image_spans;
    size_t image_span_count;
    /* Diagnostic tuple v3 (hits, misses, key bytes, compared bytes, probes, restacked); no
     * reader/source authority. */
    size_t plan_reuse[6];
    size_t story_reuse[2]; /* Stories captured for this publication, and stories retained. */
    /* Pages of the captured stories, those matching their last pages, those whose inspection
     * and editing records were taken from there too, lines taken from the last display on other
     * pages, those of them whose editing cells were taken from the last capture, and those of
     * them carried, their display records referenced unbuilt; the items pieces taken, whether the
     * layout continued, and the pending pages left undecided and unsigned. */
    size_t page_reuse[9];
    /* The captured stories by how each took its edit (litryn_paragraph_edit_outcome, in order),
     * then by how each one's composition took it (litryn_paragraph_splice, in order), then by each
     * stage that took the rest of the story from its last capture (litryn_paragraph_stage), then
     * whether the session took its face selection from the last one, then whether the compile
     * built no minimum graph, then the paragraphs whose semantic lists were made, not moved. */
    size_t paragraph_edits[22];
    /* Pages left pending (PUBLISHING "Pending pages"): compositions made again because a story
     * stopped short of another's stop, stories made whole instead of stopping because of repeated
     * footer rows (LITRYN_NATIVE_STOP_REPEATED_ROWS), pending pages with no last paint (blank,
     * blank_pages), then the pending pages' lines geometry left unbuilt
     * (litryn_text_display_view.unbuilt_lines): the snapshot's pendingPages, after
     * pending_pages. */
    size_t stops[4];
    litryn_u64 optimizer_cpu[4]; /* collect, key, searched paragraphs, ordinary replay */
    size_t publication_work[4];  /* schema 1: visited full bytes, materialized full bytes,
                                  * reserved counters */
    /* Optional expected output length, usually the previous publication's: reserved exactly up
     * front, so output about that size is written without growing its buffer. */
    size_t expected_length;
    const char *story_id; /* Optional selected-story diagnostic, borrowed during serialization. */
    bool overset;         /* Selected story has unplaced text; never grants authority. */
    bool flat_snapshot;   /* Snapshot 3 instead of 5: the same-build control. */
    bool sections;        /* LITRYNU3 envelope; complete-equivalent cap includes omitted shell. */
    bool relocated;
    bool relocated_range;
    size_t relocation_focus;
    size_t relocation_target, relocation_stop;
    /* 0 for the stop at the selection's own position; else the rank of the stop taken in its
     * stead: a restored caret's later place (LITRYN_AUTHORED_EDIT_POST_RESTORED) or the next stop
     * after a caret before text, the lowest the best. */
    size_t relocation_rank;
    bool relocation_reveal; /* A restored caret: the view scrolls to it. */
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
    /* Optional, per snapshot chunk (each paragraph, then the remainder): the unit of the chunk's
     * bytes as written for this view before any shift, or NULL. Sections refer to a known unit (a
     * piece of kind 3) instead of copying it; the others are written. */
    litryn_section_unit *const *chunk_units;
    size_t chunk_count;
    /* Optional out, an initialized vector of size_t: each chunk's [start, end) in the output. */
    litryn_vector *chunk_ranges;
    /* Optional, per context unit of this view (context_firsts, litryn_snapshot_context_firsts):
     * the unit's bytes as written for contexts that write the same (litryn_snapshot_context_
     * units_match), or NULL. Sections refer to a known unit (a piece of kind 3) instead of
     * copying it; the others are written. Ignored unless the firsts are this view's. */
    litryn_section_unit *const *context_units;
    const size_t *context_firsts;
    size_t context_unit_count;
    /* Optional out, an initialized vector of size_t: each context unit's first context and its
     * [start, end) in the output. */
    litryn_vector *context_ranges;
    /* Optional, sections: what this story's last write left. A bindings or edit targets unit
     * whose values equal those of the unit as many units from the start, or from the end, of that
     * write's is referred to (a piece of kind 3), unread; the others are written. */
    const litryn_snapshot_written *written;
    /* Optional out, sections: what this write leaves, in written_allocator, the units it wrote
     * made of their bytes and listed in `made` (an initialized vector of litryn_snapshot_made, by
     * ascending offset), the units it referred to held. NULL when it could not all be kept, which
     * costs the next write only its reuse. The caller owns it, also when the write fails. */
    litryn_snapshot_written **writing;
    litryn_allocator written_allocator;
    litryn_vector *made;
} litryn_native_html_story;

/* The end of the snapshot source chunk starting at `at`: after the first blank line ending past
 * it ("\n\n"), at most 4 KiB on, or at the source's end. A cut depends only on the bytes from
 * `at`, so equal bytes from the same start cut alike. */
size_t litryn_source_chunk_end(const unsigned char *source, size_t length, size_t at);

/* Whether the contexts of now write the same bytes as those of last: every written value compared.
 */
litryn_result litryn_snapshot_contexts_match(const litryn_evaluated_view *last,
                                             const litryn_evaluated_view *now, bool *equal);

/* The first context of each of the view's snapshot context units, appended to *firsts (an
 * initialized vector of size_t, emptied first): none without contexts. A unit's bytes depend on
 * its contexts alone, and a paragraph inserted changes only the units of its own contexts. */
litryn_result litryn_snapshot_context_firsts(const litryn_evaluated_view *, litryn_vector *firsts);

/* For each context unit k of now (from now_firsts[k] to the next first or the end): a unit of
 * last that writes the same bytes, or SIZE_MAX, in match[k]. The same unit is tried, then the one
 * as far from the end; every value written is compared. */
litryn_result litryn_snapshot_context_units_match(const litryn_evaluated_view *last,
                                                  const size_t *last_firsts, size_t last_count,
                                                  const litryn_evaluated_view *now,
                                                  const size_t *now_firsts, size_t now_count,
                                                  size_t *match);

/* For two views of one story whose paragraphs [p, p + m) of last became [p, p + n) of now:
 * whether every context and occurrence outside those paragraphs' is the one it was, the same
 * before them and moved past them by their growth, its values and placement the same and each
 * index it holds (parent, basis, context, owner) mapped alike. */
litryn_result litryn_snapshot_range_match(const litryn_evaluated_view *last,
                                          const litryn_evaluated_view *now, size_t p, size_t m,
                                          size_t n, bool *equal);

/* For each chunk of now (each paragraph, then the remainder): a chunk of last that writes the same
 * bytes, or SIZE_MAX. The same index is tried, then the one as far from the end. Two views
 * holding the same itemization chunk compare its suppliers only; under verify every pair is also
 * compared by value, and a disagreement refuses. */
litryn_result litryn_snapshot_chunks_match(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify);

/* The same comparison for two views of one story with equal paragraph counts, each chunk with the
 * one at its own index only: match[i] is i where chunk i writes as it did, else SIZE_MAX, and
 * *changed counts the chunks that do not. A view that took last's records but for the chunks its
 * realization made again, nothing else numbered anew (litryn_evaluated_taken_from), has every other
 * chunk equal by that statement, compared too under verify. */
litryn_result litryn_snapshot_chunks_in_place(const litryn_evaluated_view *last,
                                              const litryn_evaluated_view *now, size_t *match,
                                              size_t count, bool verify, size_t *changed);

/* The same comparison for two views of one story, as one range of paragraphs replaced: the
 * chunks writing as they did at their own index from the start, then those at their place from
 * the end, so that last's chunks [first, first + was_count) became now's [first, first +
 * now_count). match[i] is the chunk of last chunk i of now writes as, SIZE_MAX in the range. */
litryn_result litryn_snapshot_chunks_range(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify, size_t *first,
                                           size_t *was_count, size_t *now_count);

/* Trusted native-presentation owner supplies an already checked matching SVG
 * fragment and query packet. Uses the same semantic serializer/inspector. */
litryn_result litryn_evaluated_native_html(litryn_allocator, const litryn_evaluated_view *,
                                           const unsigned char *source, size_t source_length,
                                           const litryn_native_html_parts *, size_t output_cap,
                                           litryn_vector *);

/* Snapshot 5 (3 under `flat_snapshot`) carries scoped story metadata and one
 * source/packet/page set; see PUBLISHING "Update transport" for its position-relative units.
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
