#ifndef LITRYN_EVALUATED_HTML_H
#define LITRYN_EVALUATED_HTML_H
#include "evaluated_view.h"
#include "forward_targets.h"
#include "litryn/vector.h"
#include "section_units.h"
#include "stage_work.h"

/* What the sections of a story left for the next ones: the units its edit targets were written in,
 * which a later write of the same targets refers to (litryn_native_html_story.written). Immutable
 * once made and reference counted. */
typedef struct litryn_snapshot_written litryn_snapshot_written;
void litryn_snapshot_written_hold(litryn_snapshot_written *);
/* Drops a reference; the last lets its units go and frees it. NULL is ignored. */
void litryn_snapshot_written_drop(litryn_snapshot_written *);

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
    /* Zero for bytes the output's owner holds. In sections, a list piece
     * supplies its own directory entries and bytes. */
    unsigned kind;
    const litryn_section_list *list;
} litryn_section_piece;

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
     * layout continued, and pages left pending. */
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
    /* Of the last stop inside what was restored: its source position. Of several texts' the later
     * is the caret's. */
    size_t relocation_place;
    bool relocation_initial; /* Default for an empty story with no post-edit selection. */
    bool relocation_reveal;  /* A restored caret: the view scrolls to it. */
    litryn_u64 resource_namespace;
    litryn_authored_origin setup; /* litryn_evaluated_setup. */
    /* When not NULL, it gains the sections' work (stage_work.h): each directory entry written is a
     * record encoded, each segment of the lists taken as they are one walked.
     * Each target tuple written counts as made. Each old directory entry
     * carried to a changed block counts as copied. */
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
    /* Optional for sections. A current write can be shared as it stands.
     * With target_changes, written belongs to the capture these exact driver
     * replacements began from. */
    const litryn_snapshot_written *written;
    const litryn_vector *target_changes;
    /* Optional out, initially NULL. A story and copies showing the same
     * text share this slot. The caller owns it, including on failure. */
    litryn_snapshot_written **writing;
    litryn_allocator written_allocator;
} litryn_native_html_story;

/* The document's \\lua, the setup its own commands run with: of no length for none. With its graph
 * or, NULL, none (litryn_publishing_setup). */
litryn_result litryn_evaluated_setup(const litryn_publishing *, const litryn_authored_result *,
                                     litryn_authored_origin *);

/* Trusted native-presentation owner supplies an already checked matching SVG
 * fragment and query packet. Uses the same semantic serializer/inspector. */
litryn_result litryn_evaluated_native_html(litryn_allocator, const litryn_evaluated_view *,
                                           const unsigned char *source, size_t source_length,
                                           const litryn_native_html_parts *, size_t output_cap,
                                           litryn_vector *);

/* A complete publication's snapshot is version 3, scoped story metadata and one source/packet/page
 * set. Its sections carry the head of that alone, version 7 (PUBLISHING "Update transport"): what
 * staging and editing its pages read. litryn_evaluated_inspection gives the rest.
 * The trusted producer supplies the combined packet identity and matching scene
 * paint. Duplicate story IDs, mismatched original owners or aggregate limits
 * refuse before serialization. No evaluation, source mutation or authority
 * synthesis occurs. Ordinary prose/selected-story snapshots remain version 2. */
litryn_result litryn_evaluated_publication_html(litryn_allocator, litryn_evaluated_identity,
                                                const litryn_native_html_story *, size_t count,
                                                const unsigned char *source, size_t length,
                                                const litryn_native_html_parts *, size_t cap,
                                                litryn_vector *);

/* What a publication's sections leave out of its snapshot, as JSON: the source and each story's
 * text with its paragraphs, items, contexts and mappings, as a complete output of version 3 has
 * them. It names the publication it is of. */
litryn_result litryn_evaluated_inspection(litryn_allocator, litryn_evaluated_identity,
                                          const litryn_native_html_story *, size_t count,
                                          const unsigned char *source, size_t cap, litryn_vector *);
#endif
