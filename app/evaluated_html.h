#ifndef LITRYN_EVALUATED_HTML_H
#define LITRYN_EVALUATED_HTML_H
#include "evaluated_view.h"
#include "forward_targets.h"
#include "litryn/vector.h"
#include "section_units.h"
#include "stage_work.h"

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

/* Bytes of an output held outside its buffer: `length` bytes at `bytes` stand at logical offset
 * `at`, between the buffer's bytes before and after. The buffer holds everything else in order,
 * so logical offset at of the k-th piece is its buffer offset plus the lengths of the k pieces
 * before it. Sections refer to retained units; a complete output to what its owner holds (the
 * pages, the packet and the writer's filled blocks), so no part of it is copied into one buffer. */
typedef struct litryn_section_piece
{
    size_t at, length;
    const unsigned char *bytes;
    /* Nonzero: the piece is the base64 of this many bytes at `bytes` (a complete output's packet)
     * and `length` its encoded length, encoded only as it is written out. */
    size_t base64;
    /* 0, bytes the output's owner holds (complete output); 3, a unit of the snapshot, `held`, its
     * directory kind. Of the others the bytes are written nowhere and have no directory entries:
     * LITRYN_SECTION_RUN_PIECE: units of the snapshot that are `segment`'s, the last sections'
     * segment (litryn_native_html_parts.runs).
     * LITRYN_SECTION_LIST_PIECE: the segments of `list` (litryn_native_html_parts.body and
     * .packet_segments). */
    unsigned kind;
    litryn_section_unit *held;
    litryn_section_segment *segment;
    const litryn_section_list *list;
} litryn_section_piece;

/* The last sections' segments a stretch of snapshot units the writer refers to may be taken as,
 * whole: each of their entries a whole unit (kind 3) the segment holds, and a segment ending
 * wherever such entries start one (a cut after its last entry). Found by their first unit:
 * `table` of `slots` (a power of two) holds 1 + the index in `segments` of each, at the first free
 * slot from the hash of its first unit's address (litryn_section_run_slot). */
typedef struct litryn_section_runs
{
    litryn_section_segment *const *segments;
    const size_t *table;
    size_t slots;
} litryn_section_runs;

static inline size_t litryn_section_run_slot(const litryn_section_unit *u, size_t slots)
{
    return (size_t)(((litryn_u64)(uintptr_t)u * 0x9E3779B97F4A7C15u) >> 32) & (slots - 1);
}

typedef struct litryn_native_html_parts
{
    /* What the document element holds: a selected story's `svg`, or a publication's pages, which
     * `body` says in order (litryn_page_body.segments). They outlive the output: with pieces it
     * refers to them. Only section list pieces can carry a unit with length alone. A complete
     * output needs the bytes of each nonempty entry. */
    const unsigned char *svg;
    size_t svg_length;
    const litryn_section_list *body;
    /* The packet, packet_length bytes: whole at `packet`, with the ascending end offsets of its
     * units, whose bytes are relative to what they stand in, so that unchanged units keep
     * identical bytes (NULL: it is one unit); or in sections with pieces its units as
     * `packet_segments` says them, which these take as they are. */
    const unsigned char *packet;
    size_t packet_length;
    const size_t *packet_ends;
    size_t packet_end_count;
    const litryn_section_list *packet_segments;
    const litryn_forward_targets *edits;
    /* Optional, sections with pieces: where a story's known snapshot chunks, or the known source
     * chunks, are the units of one of these segments in order, they are written as one piece of
     * no bytes (LITRYN_SECTION_RUN_PIECE) and no directory entries, which the sections take as
     * that segment. */
    const litryn_section_runs *runs;
    /* Optional: an initialized vector of litryn_section_piece that receives what the output
     * refers to rather than copies. In sections, retained units; in a complete output with
     * `held`, the pages, the packet (as base64) and the writer's buffers as they fill. */
    litryn_vector *pieces;
    /* Optional, complete output with pieces: an initialized vector of litryn_vector receiving each
     * filled buffer of the writer, which then starts another instead of growing (and copying) its
     * one. The caller owns them, and keeps them with the svg and packet while the output lives. */
    litryn_vector *held;
    /* The document's pages. Some may be pending (PUBLISHING "Pending pages"; 0: every page is
     * exact), blank_pages of them having never been painted: page_states then gives each page's
     * (litryn_page_body.states), bit 0 pending, bit 1 blank. */
    size_t pages, pending_pages, blank_pages;
    const unsigned char *page_states;
    /* Optional, sections: the snapshot's source chunks as cut for this source
     * (litryn_source_chunk_end), source_chunk_count + 1 ascending offsets from 0 to its length,
     * and per chunk the unit of its bytes as written for an equal chunk before, or NULL. With
     * pieces a known chunk is referred to (a piece of kind 3), unread; the others are written.
     * NULL cuts: cut as written. */
    const size_t *source_cuts;
    litryn_section_unit *const *source_units;
    size_t source_chunk_count;
    /* Triples of size_t for newly encoded chunks only, in cut order.
     * Each gives the logical start and the buffer interval [first, end).
     * Known units may travel together as one segment. */
    litryn_vector *fresh_source;
    /* Diagnostic tuple v3 (hits, misses, key bytes, compared bytes, probes, restacked); no
     * reader/source authority. */
    size_t plan_reuse[6];
    /* Diagnostic tuple v1: paragraphs shaped, and paragraphs whose shaping signatures were made
     * (litryn_typesetting_work); no reader/source authority. */
    size_t shape_reuse[2];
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
     * stead: a restored caret's later place (LITRYN_AUTHORED_EDIT_POST_RESTORED), the next stop
     * after a caret before text or, past all those, the one beside a deletion's caret; the lowest
     * the best. */
    size_t relocation_rank;
    bool relocation_initial; /* Default for an empty story with no post-edit selection. */
    bool relocation_reveal;  /* A restored caret: the view scrolls to it. */
    litryn_u64 resource_namespace;
    litryn_authored_origin setup; /* litryn_evaluated_setup. */
    /* When not NULL, it gains the sections' work (stage_work.h): each directory entry written is a
     * record encoded, each segment of the lists taken as they are one walked.
     * Each target tuple written counts as made, each supplied for comparison as compared. */
    litryn_stage_count *counted;
} litryn_native_html_parts;

/* Diagnostic serialization scope, not a combined semantic/editing owner. Each
 * story keeps its own logical byte space; component/target IDs concatenate in
 * authored story order, exactly as in native_scene. */
typedef struct litryn_native_html_story
{
    const char *id;
    /* Its text and that text's targets, which several stories may have (copies of a repeated
     * text). Both NULL for one not composed yet, written as one without text. */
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
    /* Borrowed litryn_forward_run ranges from exactly this write's capture. */
    const litryn_vector *target_runs;
    /* Optional out, sections: what this write leaves, in written_allocator, the units it wrote
     * made of their bytes and listed in `made` (an initialized vector of litryn_snapshot_made, by
     * ascending offset), the units it referred to held. NULL when it could not all be kept, which
     * costs the next write only its reuse. The caller owns it, also when the write fails. */
    litryn_snapshot_written **writing;
    litryn_allocator written_allocator;
    litryn_vector *made;
} litryn_native_html_story;

/* The document's \\lua, the setup its own commands run with: of no length for none. */
litryn_result litryn_evaluated_setup(const litryn_authored_result *, litryn_authored_origin *);

/* The end of the snapshot source chunk starting at `at`: after the first blank line ending past
 * it ("\n\n"), at most 4 KiB on, or at the source's end. A cut depends only on the bytes from
 * `at`, so equal bytes from the same start cut alike. */
size_t litryn_source_chunk_end(const unsigned char *source, size_t length, size_t at);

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
