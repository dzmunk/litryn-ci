#ifndef LITRYN_LIVE_SESSION_H
#define LITRYN_LIVE_SESSION_H
#include "authored_edit.h"
#include "composition_diagnostics.h"
#include "document_preview.h"
#include "document_problems.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "native_inspection.h"
#include "native_proof.h"
#include "publishing.h"
#include "section_units.h"
#include "source_form.h"
#include "source_text.h"
#include "table_edit.h"

/* Optional native coordinator, no OS or EditorView dependency. Caller allocator
 * and baseline strings remain alive until destroy. Single-threaded; callbacks
 * cannot reenter/mutate this session. IDs are local to a nonreused host epoch. */
typedef struct litryn_live_session litryn_live_session;
typedef struct litryn_native_edit litryn_native_edit;
typedef struct litryn_live_native_policy litryn_live_native_policy;

/* One other file of a book that a transaction changes with the Source (litryn_live_apply_book):
 * its current bytes in the bank, their SHA-256 and that of its staged new bytes, and its edits. */
typedef struct litryn_live_file_change
{
    const char *path;
    const litryn_source *source;
    const unsigned char *before;
    const unsigned char *after;
    const litryn_source_edit *edits;
    size_t count;
} litryn_live_file_change;

/* Optional application commit participant. prepare owns all prospective journal
 * and source-acknowledgement storage before Source changes, the other files a book
 * transaction changes with it included (none for any other commit). finish is infallible,
 * allocation-free publication/discard. No callback may reenter the session.
 * A source-only operation may leave the participant empty. */
typedef struct litryn_live_commit_participant
{
    void *user;
    litryn_result (*prepare)(void *, const litryn_source *, const litryn_source_edit *, size_t,
                             const litryn_live_file_change *, size_t, void **);
    void (*finish)(void *, void *, bool committed);
} litryn_live_commit_participant;

typedef struct litryn_live_policy
{
    size_t source_bytes, edits, edit_bytes, storage_bytes, html_bytes;
    litryn_document_request document; /* association fields supplied by session */
    litryn_evaluated_limits projection;
    litryn_authored_edit_line_ending line_ending; /* Immutable; default LF. */
    bool editable; /* Explicit in-memory native reference mode, never saved-file mode. */
    /* Cache-off control: every build runs its Lua-valued calls again instead of reading the
     * values kept from earlier builds of the same Lua. */
    bool lua_results_uncached;
    const litryn_live_native_policy
        *native; /* Required native policy; immutable through session lifetime. */
    litryn_live_commit_participant commit;
} litryn_live_policy;

typedef enum litryn_live_phase
{
    LITRYN_LIVE_READY,
    LITRYN_LIVE_FRONTEND,
    LITRYN_LIVE_EVALUATION,
    LITRYN_LIVE_PROJECTION,
    LITRYN_LIVE_SERIALIZATION,
    LITRYN_LIVE_NATIVE_LAYOUT,
    LITRYN_LIVE_NATIVE_OUTLINES,
    LITRYN_LIVE_NATIVE_INSPECTION
} litryn_live_phase;

typedef struct litryn_live_update
{
    bool committed, canonical;
    litryn_u64 revision;
    litryn_result derived_status;
} litryn_live_update;

typedef struct litryn_live_report
{
    litryn_live_phase phase;
    litryn_result status;
    litryn_u64 epoch, generation, revision, attempt, publication;
    litryn_document_report document; /* detached copied diagnostic; result NULL */
    litryn_evaluated_work projection;
    size_t layout_phase, logical_start, logical_length, shaper_calls, outline_calls;
    size_t regions, query_bytes, packet_bytes, svg_bytes;
    size_t kept_units;   /* Packet units serialization took from a retained publication's. */
    size_t edge_targets; /* Targets and paragraphs whose edges the edit capture read. */
    size_t selected_lines, adjusted_spaces;
    /* Stories evaluated and captured for this publication, and stories that reused a retained
     * result instead. */
    size_t stories_evaluated, stories_retained;
    /* The text items whose chunks the graph faces were selected on made, its others taken from
     * the last such graph's (PUBLISHING "The graph's text chunks"). */
    size_t text_items_made;
    litryn_u64 cpu_us[10], command_cpu_us;
    size_t line_usage_count, provider_calls, total_shaper_calls;
    litryn_composition_line_usage line_usage[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    size_t expanded_fragments, tracked_pairs, optical_edges, overfull_lines;
    size_t automatic_candidates, automatic_breaks, unavailable_language_spans;
    size_t optimizer_states, optimizer_edges, optimizer_certified, optimizer_exact;
    size_t search_details[22];
    litryn_u64 total_overflow;
    bool optimized;
    bool composition_configured, composition_unavailable;
    bool native_has_origin;
    size_t native_origin_start, native_origin_length;
    /* A problem in an included file (LANGUAGE §7): the origin above is its \\include, and
     * this is the file's project path, whole and the session's until it prepares again, and the
     * problem's one-based line and column in it; "" or NULL for none. */
    const char *included;
    size_t included_line, included_column;
    litryn_publishing_hint publishing_hint; /* The problem a graph refusal names. */
    /* Automatic continuation: 0 ready, 1 page-number width; flow index of the first failure
     * (SIZE_MAX none), capacity passes. */
    unsigned flow_outcome;
    size_t flow_failed, flow_passes, flow_unplaced;
    /* litryn_publication_speculation: whether last counts skipped or wasted a composition. */
    unsigned flow_speculation;
    /* Of its compositions, those stopped once a story's lines were placed (counts not exact). */
    unsigned flow_speculation_stops;
    /* What it failed with (litryn_publication_compile_report.speculation_failure). */
    litryn_result flow_speculation_failure;
    /* Compositions until page references settled (LANGUAGE §12): 1 when none are read. */
    unsigned page_passes;
    /* Paragraphs whose lines the compositions before the last searched. */
    size_t page_pass_searches;
    /* Compositions until the places of objects in text with a wrap held (LANGUAGE "Text wrap"),
     * in the last of those: 1 when there are none. */
    unsigned wrap_passes;
} litryn_live_report;

/* Bytes of a publication's output held outside its html buffer: `length` bytes at `bytes` stand
 * at logical offset `at` (litryn_section_piece, as the session hands it on); where base64 is
 * nonzero they are the base64 of that many bytes at `bytes`, encoded only as they are written. */
typedef struct litryn_live_piece
{
    size_t at, length;
    const unsigned char *bytes;
    size_t base64;
} litryn_live_piece;

typedef struct litryn_live_snapshot
{
    litryn_u64 epoch, generation, revision, attempt, publication;
    /* The selected story's evaluated view; NULL for a complete publication, whose
     * stories are read through the scene: there is no fabricated joined view. */
    const litryn_evaluated_view *view;
    const unsigned char *source, *html;
    size_t source_length, html_length;
    /* A complete output's bytes standing between html's (litryn_section_piece: the svg, the
     * packet and the writer's filled buffers), and the whole output's length counting them.
     * Without pieces, html is the whole. Sections (segment_count nonzero): html is their header
     * alone (LITRYN_SECTIONS_HEADER bytes), the segments in order stand for the rest
     * (litryn_native_publication_sections), and sections_length is the whole with the directory
     * their entries make. */
    const litryn_live_piece *pieces;
    size_t piece_count, sections_length;
    litryn_section_segment *const *segments;
    size_t segment_count;
    /* The session holding the sections, which makes the bytes of a packet unit of theirs where it
     * is read (litryn_live_entry_bytes). */
    litryn_live_session *owner;
    const litryn_native_edit *interaction;
    const litryn_native_inspection *inspection; /* The scene's, or the one story's. */
} litryn_live_snapshot;

typedef struct litryn_live_state
{
    litryn_u64 epoch, revision, attempts, publications, edit_operations;
    size_t source_length, live_bytes, peak_bytes, canonical;
    /* Authored updates by the work they actually did: a spliced region, or lowering everything
     * inside the update route. Neither counts the canonical rebuild above. Of the spliced, those
     * that compacted the node store (PUBLISHING "Node handles"). */
    size_t authored_spliced, authored_full_lowerings, authored_compactions;
    /* Lua-valued calls its builds ran: a kept value is not run again. */
    litryn_u64 lua_runs;
    bool derived;
} litryn_live_state;

litryn_live_policy litryn_live_default_policy(void);
litryn_result litryn_live_create(litryn_allocator allocator, litryn_u64 epoch,
                                 const litryn_live_policy *policy, const void *bytes, size_t length,
                                 litryn_live_session **out);

/* Exact project resources, independent of source validity and execution trust.
 * Input bytes are borrowed for creation only; successful sessions own copies.
 * Output bytes are immutable and borrowed until session destruction. They grant
 * no source/publication authority. Only the bounded PNG profile is admitted. */
typedef struct litryn_live_resource
{
    const unsigned char *bytes;
    size_t length;
    unsigned char digest[32];
} litryn_live_resource;

/* One project file for a new session: the path a \\use, \\image or \\font names, and its exact
 * bytes. Both are borrowed for the call; the path is not NUL-terminated. */
typedef struct litryn_live_file
{
    const char *path;
    size_t path_length;
    const void *bytes;
    size_t length;
} litryn_live_file;

/* What a new session with these files would refuse before holding anything: a path that is no
 * library, PNG or font path (or holds NUL), a path named twice, a PNG in a build without raster
 * decoding, or source plus every PNG's and font's bytes past the policy's storage. *refused
 * (optional) is the index of the file refused, else SIZE_MAX. Allocates nothing. */
litryn_result litryn_live_files_admit(const litryn_live_policy *, size_t source_length,
                                      const litryn_live_file *files, size_t count, size_t *refused);
/* A new session holding the source and every file, supplied in order exactly as
 * litryn_live_library_supply supplies one. Atomic and detached: litryn_live_files_admit runs
 * first, and a file the session refuses (bytes that are no PNG, the storage quota) destroys the
 * candidate, so failure leaves *out unchanged and touches no other session. *refused (optional)
 * names the file a refusal belongs to, else SIZE_MAX. No Lua runs and nothing is composed. */
litryn_result litryn_live_create_with_files(litryn_allocator, litryn_u64 epoch,
                                            const litryn_live_policy *, const void *bytes,
                                            size_t length, const litryn_live_file *files,
                                            size_t count, size_t *refused,
                                            litryn_live_session **out);
/* The problem (LITRYN_PUBLISHING_HINT_PROBLEM_BASE + hint) a file at `path` (NULL: the image
 * tool's file, at no path yet) is refused with: an image's when its bytes are decoded
 * (litryn_publication_image_hint), a font's when it is opened (litryn_publication_font_hint); or 0:
 * a path that is neither, bytes that decode, or a refusal with no such problem (a PDF's or SVG's
 * own). Reads the bytes again; for naming why an Open, a supply or an image tool's file was
 * refused. */
unsigned litryn_live_file_problem(litryn_allocator, const char *path, const void *bytes,
                                  size_t length);
/* The selected raster picture's pixels per inch along each shown axis, rounded
 * down. No reading for vector art or an image without a materialized placement. */
bool litryn_live_image_resolution(const litryn_publishing_view *, size_t image, uint32_t ppi[2]);

/* How often the last good publication places the PNG or JPEG whose bytes have `digest`
 * (litryn_native_scene_image_uses), and its lowest effective resolution on a printing page
 * (UINT32_MAX when no placement prints). INVALID_ARGUMENT, outputs unchanged, when no publication
 * was composed from `revision` and the current file generation. */
litryn_result litryn_live_image_placed(const litryn_live_session *, litryn_u64 revision,
                                       const unsigned char digest[32], size_t *count,
                                       uint32_t *least);
/* The face values the last good publication's text is drawn in, each once, ascending
 * (litryn_native_scene_face_uses): which instances of a variable face are in use. Replaces *out (a
 * vector of litryn_u64 in the session's allocator, or zero-filled) on success; INVALID_ARGUMENT,
 * *out unchanged, when no publication was composed from `revision` and the current files. */
litryn_result litryn_live_face_uses(const litryn_live_session *, litryn_u64 revision,
                                    litryn_vector *out);

enum
{
    /* A gesture's steps to an inch: a place on the page is read to one, finer than any unit's own
     * step, which what is written then goes to (litryn_form_settle). */
    LITRYN_LIVE_STEPS = 65536
};

/* `count` of those steps, in lowest terms. */
litryn_quantity_length litryn_live_steps(litryn_u64 count, bool negative);

/* Where a drawing on a paginate's page is written as a free object (`anchor: free`, LANGUAGE
 * "Anchored objects"): `spot`, where its call goes, and its `x` and `y`, the drawn point from its
 * anchor's point, to the nearest of a gesture's steps (LITRYN_LIVE_STEPS). */
typedef struct litryn_live_free_place
{
    litryn_form_spot spot;
    litryn_quantity_length x, y;
    /* The story of the page's paginate and the paragraph of the line it found on that page
     * (litryn_live_text_object.paragraph); SIZE_MAX on a page holding no line of that text. */
    size_t story, paragraph;
} litryn_live_free_place;

/* The free place for a drawing whose top left is `point` (x, y; paper-local, of either sign) on
 * page `page` of `graph`, a page its paginate generated (EDITOR_APP "Drawing on a paginate's
 * page"): the line of the paginate's text under the point, or nearest it on that page (by height,
 * then across), its anchor that line's column's left edge and its top; its call goes before that
 * line's first character, on a line of its own where it is its paragraph's first
 * (litryn_general_edit_object_place). On a page holding no line of that text it goes to the text's
 * first line, anchored there, or, in a text holding none, after the free objects it starts with,
 * anchored at the left edge and top of the first column it has on the page. A line whose start no
 * character written in this document's source holds (a generated label, a turned cell's line,
 * another file's text), or one inside literal text, is passed over. REVISION_MISMATCH, *out
 * unchanged, when the last good publication was not composed from `revision`; INVALID_ARGUMENT for
 * any other page. */
litryn_result litryn_live_free_anchor(litryn_live_session *, litryn_u64 revision,
                                      const litryn_publishing *graph, size_t page,
                                      const litryn_quantity_length point[2],
                                      litryn_live_free_place *out);

/* The index in `graph` of the page `page_id` names when its paginate generated it, where a new
 * shape or picture is written free in that paginate's text (EDITOR_APP "Drawing on a paginate's
 * page"); SIZE_MAX for any other page, or none. */
size_t litryn_live_free_page(const litryn_publishing *graph, const char *page_id);

/* An object written in a story's text (LANGUAGE "Anchored objects"): a drawn shape, a group, a
 * bare \\image, an artwork's use or a visual call, as the editor selects, moves and edits it, or a
 * \\figure, which it selects and deletes (EDITOR_APP "Objects in text"). */
typedef struct litryn_live_text_object
{
    /* Its artwork name or drawn picture key. Borrowed until the next publication. */
    const char *artwork;
    size_t at, length;              /* Its command's own bytes in this document's source. */
    litryn_authored_handle command; /* Its command in the current authored result. */
    /* A \\figure: its settings are a figure's (`figure_set`), and it takes no object's option
     * and no move. */
    bool figure;
    bool list;    /* A direct contents or endnotes command. Only the command can be deleted. */
    bool free;    /* `anchor: free`. */
    bool in_line; /* Written after text of its paragraph, standing in that line. */
    /* The align word that says where it stands across its column without an `align` of its own: its
     * styles', that of the text round it or `center`. */
    const char *align;
    litryn_quantity_length size[2]; /* Its box's width and height as laid out. */
    /* Its own options size what it draws (litryn_text_paragraph.object_sized): Select resizes
     * it. Not a path, whose points do, or a call, which takes no option. */
    bool sized;
    size_t frame; /* The frame of the publication its line stands in. */
    /* Its story, and the paragraph of the text it stands with: an object on lines of its own its
     * own paragraph, a free one the paragraph of the line it stands at. */
    size_t story, paragraph;
    /* Where its box's top left is painted on its frame's page, paper-local, to the nearest of a
     * gesture's steps; `placed` false in a turned table cell, where it has none. */
    bool placed;
    litryn_quantity_length top_left[2];
} litryn_live_text_object;

/* Whether this object's drawing takes the default stroke. Pass its publication and its
 * artwork key. Other objects have none. */
bool litryn_live_default_stroke(const litryn_publishing_view *, const char *artwork);

/* How this object goes where it is a line with turns or a label, or NULL. */
const litryn_publishing_line_ends *litryn_live_line_ends(const litryn_publishing_view *,
                                                         const char *artwork);

/* Pass a zeroed cursor to enumerate the story's objects. Each successful read names its
 * publication-local index. Increment index once to continue. INVALID_ARGUMENT ends the reading. */
typedef struct litryn_live_object_cursor
{
    size_t index, line;
} litryn_live_object_cursor;

litryn_result litryn_live_text_object_next(litryn_live_session *, litryn_u64 revision, size_t story,
                                           litryn_live_object_cursor *,
                                           litryn_live_text_object *out);

/* One exact index in that reading. REVISION_MISMATCH when that publication was not composed
 * from revision. INVALID_ARGUMENT for another file, generated output or an absent index. */
litryn_result litryn_live_text_object_at(litryn_live_session *, litryn_u64 revision, size_t story,
                                         size_t figure, litryn_live_text_object *out);

/* An object deleted as its selection is, with the space that then parts nothing (EDITING "The space
 * beside a deletion") and a command it was all the text of. The object alone was chosen, so no
 * caret comes to its place. *done false, and nothing changed, where the shown pages have no stops
 * at its own two ends: one that is no part of a line, or on a page left pending. */
litryn_result litryn_live_text_object_delete(litryn_live_session *, litryn_u64 revision,
                                             const litryn_live_text_object *, bool *done,
                                             litryn_live_update *out);

/* The command that stands for an object in text this document's source does not write. One a call
 * made (LANGUAGE §9): that call, the nearest invocation above the object's occurrence, the call a
 * generated entry's litryn_semantic_origin names, found by the occurrences above that one alone.
 * One written in another file of the book: its own command there. */
typedef struct litryn_live_made_by
{
    bool made;                         /* The object read is such a one: `out` names no command. */
    litryn_authored_handle invocation; /* For reading the exact name, never for a change. */
    litryn_authored_origin call;       /* The command's whole, in its file (`source_entry`). */
    size_t steps; /* Occurrences read to find it, as many in any length of text. */
} litryn_live_made_by;

/* As litryn_live_text_object_next, with each object this document's source does not write between
 * those, in index order: for listing alone (text_objects), `by` naming its command and `out` its
 * story and frame. It grants nothing: no command finds one (litryn_live_text_object_at). */
litryn_result litryn_live_listed_object_next(litryn_live_session *, litryn_u64 revision,
                                             size_t story, litryn_live_object_cursor *,
                                             litryn_live_text_object *out, litryn_live_made_by *by);
/* The files the last composition from `revision` found missing or differing from their pins,
 * once Lua in text had run, a picture's that only Lua makes among them (LANGUAGE §9): their count,
 * *out the session's, valid until it composes again; 0 when it found none or the files changed. */
size_t litryn_live_composed_missing(const litryn_live_session *, litryn_u64 revision,
                                    const litryn_publishing_dependency **out);
/* Whether the last composition from `revision` read the file at `path`, a picture's that only
 * Lua in text names among them. */
bool litryn_live_composed_reads(const litryn_live_session *, litryn_u64 revision, const char *path);
/* Decoded PNGs, staged as the image tool acquires them or a file is supplied. */
size_t litryn_live_resource_count(const litryn_live_session *);
void litryn_live_destroy(litryn_live_session *session);
litryn_live_state litryn_live_get(const litryn_live_session *session);

/* How what the session derives from its last results follows an edit, by the publication reuse
 * and paragraph edit controls: made whole, derived, or derived and compared with the whole. */
typedef enum litryn_live_derivation
{
    LITRYN_LIVE_WHOLE,
    LITRYN_LIVE_DERIVED,
    LITRYN_LIVE_VERIFIED
} litryn_live_derivation;

litryn_live_derivation litryn_live_derivation_of(const litryn_live_session *session);
/* Where its policy counts each stage's work (litryn_live_native_policy.work), or NULL. */
litryn_stage_work *litryn_live_work(const litryn_live_session *session);
/* The caller trusts the document's Lua (LANGUAGE §9 "Trust"): its graphs run the Lua-valued
 * calls in options; until then such a call is refused as needing trust. The grant is bound to the
 * digest of the Lua reached now (litryn_live_lua_digest): while the Lua reached has another
 * digest it is not trusted (asks again), and Lua edited back to the granted bytes is trusted
 * again. Never kept past the session. */
litryn_result litryn_live_trust(litryn_live_session *);
bool litryn_live_trusted(litryn_live_session *);
/* SHA-256 over every Lua byte a document reaches: each `\lua` and `\command` Lua body of its own
 * bytes, then of each file of its bank in bank order, framed by the file's name, its count of
 * bodies and each body's length; prose, options and offsets do not enter it. A bank file with no
 * authored result counts whole. `declared` (optional) is the same over each body's whole
 * declaration, its signature included. */
litryn_result litryn_live_lua_digest(litryn_allocator, const litryn_source *,
                                     const litryn_authored_result *, const litryn_library_bank *,
                                     unsigned char out[32], unsigned char declared[32]);
litryn_result litryn_live_uses_digest(litryn_allocator, const litryn_publishing *,
                                      unsigned char out[32]);
/* Whether a grant covers Lua of this digest (a proposed revision's, say). */
bool litryn_live_trusts(const litryn_live_session *, const unsigned char lua[32]);
/* Parse/lower the current source only; never execute document Lua. */
litryn_result litryn_live_frontend_prepare(litryn_live_session *);
/* The graph of the current revision, its book and its files: the one its last complete publication
 * was composed on, or its next will begin with (litryn_live_languages), else one made now with
 * every flow at its fewest pages. Every question and every edit of the revision reads the same one,
 * which the session holds; the report has a holder of its own, the caller's to destroy. A refusal
 * is made again each time. Requires a prepared frontend. */
litryn_result litryn_live_publishing(litryn_live_session *, litryn_publishing_report *);
/* The languages the document and the libraries it uses write (litryn_publishing_view.languages), as
 * litryn_editor_session_languages gives them. The graph that says them is the first of the next
 * preparation, which takes it where nothing changed since: asked before one, they cost it nothing.
 * None where the graph is refused, which that preparation reports. */
litryn_result litryn_live_languages(litryn_live_session *, litryn_vector *tags);
/* That graph, borrowed until the next edit, while there is one: NULL before any was made. */
const litryn_publishing *litryn_live_graph(const litryn_live_session *);
size_t litryn_live_syntax_problem_count(const litryn_live_session *);
/* Every problem of the document (litryn_document_problem) in the order they are told
 * (litryn_problems_settle), placed in the session's own file: what its syntax and its lowering
 * locate in the current revision; what the last complete composition told, moved with the edits
 * since, or in its place what refused a preparation after it. The session's, until its next edit
 * or preparation. */
litryn_result litryn_live_problems(litryn_live_session *, const litryn_vector **out);
/* The number of that list, another for each one the session made; 0 before it made any. */
litryn_u64 litryn_live_problems_made(const litryn_live_session *);
/* What the command called said of the call in error that one of them is, NULL for nothing: read
 * where it was said, so not once the composition that told it is gone. */
const char *litryn_live_problem_said(const litryn_live_session *,
                                     const litryn_document_problem *problem);
/* Whether the pages that told those of the last composition show the current revision: not before
 * it is composed, and not where it is refused. */
bool litryn_live_composed(const litryn_live_session *);
/* Whether their text stands as it is written for a problem at `at`, a place in the source or in a
 * file it includes: a call's exact bytes hold it (LANGUAGE "Problems and their stand-ins"). */
litryn_result litryn_live_stands_as_written(litryn_live_session *, litryn_authored_origin at,
                                            bool *out);
/* The current revision's syntax tree, borrowed until the next edit; NULL while the session has none
 * of that revision (litryn_live_state derived). */
const litryn_syntax_tree *litryn_live_syntax(const litryn_live_session *);
const litryn_source *litryn_live_source(const litryn_live_session *session);
/* The host's own text of the source's revision, which its publications then share. */
void litryn_live_source_adopt(litryn_live_session *session, const litryn_source_text *);
/* Borrowed current frontend after frontend_prepare; invalidated by any mutation. */
const litryn_authored_result *litryn_live_authored(const litryn_live_session *);
/* What the session's own file lowers to by itself, whatever it includes or is part of. */
const litryn_authored_result *litryn_live_authored_alone(const litryn_live_session *);
/* The files the current revision includes (LANGUAGE §7), composed or refused; NULL for a
 * document that includes none. The book's files stay valid until the next edit or supply. */
const litryn_library_book *litryn_live_book(const litryn_live_session *);
/* The book an included file's session composes within (litryn_live_book_context): the main file's
 * and this file's project paths; both NULL when the session's file is a main file. */
void litryn_live_book_paths(const litryn_live_session *, const char **book, const char **own);
/* Why the current revision's book did not compose, located at its \\include; NULL when it did. */
const litryn_publishing_report *litryn_live_book_refusal(const litryn_live_session *);
/* The evaluated index of the last publication composed from exactly this revision, else NULL. */
const litryn_semantic_index *litryn_live_semantics(const litryn_live_session *,
                                                   litryn_u64 revision);
/* Precommit failure preserves source and *out. Once committed returns OK and
 * reports any later derived failure separately; never rolls source back. A no-op
 * does not rebuild unavailable derived state: query state.derived or explicitly prepare. */
litryn_result litryn_live_apply(litryn_live_session *session, litryn_u64 epoch, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count,
                                litryn_live_update *out);
/* The caret an Undo or Redo just committed as `revision` leaves at the end of the restored bytes
 * [start, end), for its publication to place (EDITING "Undo and Redo"). */
void litryn_live_restored_caret(litryn_live_session *session, litryn_u64 revision, size_t start,
                                size_t end);
/* The selection the last committed edit left for its publication to place, as that edit's planner
 * gave it (source_id 0: none). */
litryn_authored_edit_post_selection litryn_live_post(const litryn_live_session *session);
/* The caret after text typed where a page showed no header or footer, at source position `at` of
 * `revision`: the next publication places it in that page's copy (EDITING "Headers and footers on
 * the page"). */
void litryn_live_typed_caret(litryn_live_session *session, litryn_u64 revision, size_t at,
                             size_t page);
/* After litryn_live_restored_caret: the place beside the step, which the publication takes first
 * where it still has a stop. */
void litryn_live_restored_place(litryn_live_session *session,
                                litryn_authored_edit_post_selection place);
/* Where the caret or selection of the command begun stood, in the bytes before it: that of the
 * first visual target proved since (source_id 0: none, as for a Source edit or a setting). */
void litryn_live_command_begin(litryn_live_session *session);
litryn_authored_edit_post_selection litryn_live_before(const litryn_live_session *session);

/* Another file of the book a transaction edits: a file the bank holds, whose bytes must have
 * `digest` (SHA-256), and its ascending edits against those bytes. */
typedef struct litryn_live_file_edit
{
    const char *path;
    const unsigned char *digest;
    const litryn_source_edit *edits;
    size_t count;
} litryn_live_file_edit;

/* One transaction over several files of a book (LANGUAGE §7): the Source's structural edits,
 * which must change it, and each other file's, at most one entry per file. Every file's new
 * bytes are staged first (its edits ordered and in range, no retained -- moved to or from a line
 * prefix, its new module made) and the participant prepared with them; then the Source commits
 * and the bank installs every staged file before the book recomposes once. Any refusal or
 * failure before commitment leaves the Source, the bank and *out unchanged. A file whose bytes
 * no longer have its digest refuses with REVISION_MISMATCH. `replay`: an Undo or Redo of such a
 * transaction, which restores bytes that were there, so no file is checked for a -- moved. */
litryn_result litryn_live_apply_book(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                     const litryn_source_edit *edits, size_t count,
                                     const litryn_live_file_edit *files, size_t file_count,
                                     bool replay, litryn_live_update *out);

/* A planned commitment (a command's own edits, never Source typing, import or Undo): the same
 * commitment after refusing, as LITRYN_ERROR_INVALID_ARGUMENT with source and *out unchanged,
 * edits whose bytes would hold a syntax diagnostic or lowering issue more than the current
 * revision's, checked on a detached parse before anything commits. */
litryn_result litryn_live_apply_planned(litryn_live_session *session, litryn_u64 epoch,
                                        litryn_u64 revision, const litryn_source_edit *edits,
                                        size_t count, litryn_live_update *out);

/* Structural declaration/object edits: the planned commitment after refusing edits
 * that would move a retained -- to or from a line prefix (FRONTEND). */
litryn_result litryn_live_apply_structural(litryn_live_session *session, litryn_u64 epoch,
                                           litryn_u64 revision, const litryn_source_edit *edits,
                                           size_t count, litryn_live_update *out);
/* Checked source image mutation, CREATE or UPDATE, plus optional immutable PNG acquisition. All
 * resource decoding, placement validation and source/journal reservation precede commitment.
 * Encoded bytes must match request.digest. No implicit file/URL access or evaluation. Acquired
 * bytes are a project file at the path the image names. An acquisition that changes no source is
 * no journal edit. Failed actions leave source, bank and *out unchanged. Used and unreferenced
 * resources remain available for Undo until session destroy under the same session memory cap. Fit
 * once, crop and fit are tree actions. A CREATE on a page a paginate generated writes the picture
 * free in its text, where a shape drawn there goes (litryn_live_free_page, litryn_live_free_anchor,
 * litryn_publishing_free_image); *call_at, when asked for, is then the source byte its call starts
 * at, else SIZE_MAX. */
litryn_result litryn_live_image_apply(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                      litryn_publishing_image_operation,
                                      const litryn_publishing_image *, const void *png,
                                      size_t length, litryn_live_update *, bool compact_source,
                                      litryn_form_given, size_t *call_at);

typedef struct litryn_live_measurement
{
    bool found;   /* The story exists in the composed graph. */
    bool overset; /* That story has unplaced text. */
    /* Its paragraphs that no column has room for as they are written (LANGUAGE "Keeps", "Tables",
     * 3089 and 3091): set past a column's foot, or without what should stand with them. */
    size_t roomless;
    size_t pages; /* Resolved pages of the composed proposal. */
} litryn_live_measurement;

/* Compose proposed source bytes in memory through the canonical compile route with
 * this session's policy, fonts and resources, cold: no plan store, publication, source
 * or history is touched. The caller establishes authorization first. Failure to
 * compose is the returned result; *out is written on success only. */
litryn_result litryn_live_measure(litryn_live_session *, const void *bytes, size_t length,
                                  const char *story, litryn_live_measurement *out);
/* Explicit retry may rebuild unavailable frontend. No mutation of source.
 * Every attempt consumes fresh IDs. Success stages a detached complete artifact;
 * requires an empty candidate slot. Refusal/error preserves last-good and publishes
 * a detached report. Discard/adopt a staged candidate before another attempt. */
litryn_result litryn_live_prepare(litryn_live_session *session, litryn_u64 epoch,
                                  litryn_u64 revision, litryn_u64 generation,
                                  litryn_live_report *out);
/* Explicit selected-story view. Resolve stable ID against this current Source,
 * derive its graph, evaluate with the same caller trust and compose its authored
 * frame policy. No source/history mutation, second journal or persistent graph.
 * Preparation/adoption/failure ownership is identical to ordinary prepare. */
litryn_result litryn_live_prepare_story(litryn_live_session *, litryn_u64 epoch,
                                        litryn_u64 revision, litryn_u64 generation,
                                        const char *story_id, litryn_live_report *);
/* Borrowed immutable slot: valid until that slot is replaced/discarded or the
 * session dies. Source apply/compaction and failed prepare do not alter last-good.
 * Publication ordinals/inspection targets must retain their session epoch. */
litryn_result litryn_live_snapshot_get(const litryn_live_session *session, bool candidate,
                                       litryn_live_snapshot *out);
/* Frees the current publication's serialized paint after its response is written: only the
 * preparation that produced it sends it, and the next preparation serializes again. Later
 * snapshots carry no paint. */
void litryn_live_release_paint(litryn_live_session *session);
/* The bytes of an entry of the current sections (litryn_native_publication_entry_bytes). */
litryn_result litryn_live_entry_bytes(litryn_live_session *session,
                                      const litryn_section_segment *segment, size_t entry,
                                      const unsigned char **bytes);
/* Test hook: litryn_live_entry_bytes for the snapshot's own sections, the current publication's or
 * the candidate's. */
litryn_result litryn_live_snapshot_entry_bytes(const litryn_live_snapshot *snapshot,
                                               const litryn_section_segment *segment, size_t entry,
                                               const unsigned char **bytes);
/* Read-only canonical facts from the CURRENT adopted complete publication.
 * No implicit evaluation, preparation or adoption. Selected-story and stale
 * paint refuse. Failure preserves *out. Destroy the detached vector before the
 * session: its allocation is charged to the existing session memory allowance. */
litryn_result litryn_live_facts(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 publication, size_t cap, litryn_vector *out);
/* Same current adopted complete-publication association as facts. Preflight is
 * a read query; proof refuses any blocking story rather than omitting content.
 * pdf=true exports every page and requires page=SIZE_MAX; otherwise page is the
 * zero-based standalone SVG page. problems writes a document with problems as it composes, each
 * standing in (LANGUAGE "Problems and their stand-ins"); without it their stories block it as
 * preflight reports. No preparation, policy switch or history edit.
 * Detached proof uses the session allocator and must die before the session. */
litryn_result litryn_live_preflight(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                    litryn_u64 publication, litryn_native_preflight *);

/* What a proof is (NULL for plain PDF or SVG), and where its refusal's reasons and its warnings go:
 * PDF/X-4 made at `time` (seconds since 1970 UTC) where x4. Where the output is refused (a drawn
 * face whose licence keeps it out of output, 3360, and for X-4 what it cannot take,
 * litryn_native_scene_pdfx), the proof is INVALID_ARGUMENT with `count` reasons, the first
 * `reasons` in hints[] and origins[]. X-4's warnings, which never refuse, are `warning_count`, the
 * first `warning_room` in warnings[] and their ICC profiles' versions in versions[]. */
typedef struct litryn_live_output
{
    bool x4;
    int64_t time;
    /* Restricted faces whose embedding the person holds a licence for, by their files' SHA-256s
     * (litryn_publication_output). */
    const unsigned char *licensed;
    size_t licensed_count;
    litryn_publishing_hint *hints;
    litryn_authored_origin *origins;
    size_t reasons, count;
    litryn_publishing_warning *warnings;
    uint32_t *versions;
    size_t warning_room, warning_count;
} litryn_live_output;

litryn_result litryn_live_proof_output(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                       litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                       litryn_live_output *form, bool problems, litryn_vector *);
/* Reflowable output (OUTPUT "HTML and EPUB") of the same publication a proof takes, refused where
 * it is: an EPUB 3 made at `time` (seconds since 1970 UTC) where epub, else the HTML's files as
 * one stored ZIP archive; `title` names a document with no title of its own. Within `cap` bytes.
 * *pictures_as_text is how many pictures it holds as their alternative text only. Failure
 * preserves *out; the detached vector dies before the session. */
litryn_result litryn_live_reflowable(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                     litryn_u64 publication, bool epub, int64_t time,
                                     const char *title, size_t cap, bool problems,
                                     size_t *pictures_as_text, litryn_vector *out);
/* Exact candidate and CURRENT source association required. Atomic owner swap. */
litryn_result litryn_live_adopt(litryn_live_session *session, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 generation, litryn_u64 publication);
void litryn_live_discard(litryn_live_session *session);

typedef struct litryn_live_edit_target
{
    litryn_u64 epoch, generation, revision, attempt, publication, evaluation, resources;
    size_t target, anchor, focus;
} litryn_live_edit_target;

/* A settings planner's proved metadata edits, one or two of one transaction in ascending order.
 * An optional current visual target is bookmarked natively across their footprint; overlap
 * refuses. This is not exposed by reference HTTP/worker protocols. */
litryn_result litryn_live_config_apply_edits(litryn_live_session *, litryn_u64 revision,
                                             const litryn_source_edit *edits, size_t count,
                                             const litryn_live_edit_target *target,
                                             litryn_live_update *);

/* A key's action takes no text. Backspace and Delete take the caret (anchor == focus) or the range
 * from it (anchor) to the adjacent stop the host stepped to (focus), which the session widens to
 * whole graphemes. */
typedef enum litryn_live_edit_action
{
    LITRYN_LIVE_EDIT_REPLACE_RANGE,
    LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
    LITRYN_LIVE_EDIT_DELETE_BACKWARD,
    LITRYN_LIVE_EDIT_DELETE_FORWARD
} litryn_live_edit_action;

litryn_result litryn_live_edit(litryn_live_session *, litryn_live_edit_target,
                               litryn_live_edit_action, const void *, size_t, litryn_live_update *);

/* Why a paste's source is not in the document, and its plain text is (EDITING "Copied source").
 * The values travel on the editor's wire: each is fixed, and a new one is appended. */
typedef enum litryn_live_paste_reason
{
    LITRYN_LIVE_PASTE_NONE,        /* It is, or its plain text says as much. */
    LITRYN_LIVE_PASTE_DAMAGED = 2, /* No source that stands alone as text. */
    LITRYN_LIVE_PASTE_DECLARATION, /* It declares something of the document. */
    LITRYN_LIVE_PASTE_LUA,         /* It holds Lua, or calls a command that runs any. */
    LITRYN_LIVE_PASTE_FILE,        /* A file the document does not hold. */
    LITRYN_LIVE_PASTE_COMMAND,     /* A command or artwork the document does not declare. */
    LITRYN_LIVE_PASTE_TARGET,      /* A reference to an element the document does not have. */
    LITRYN_LIVE_PASTE_ADDRESS,     /* A link to a script. */
    LITRYN_LIVE_PASTE_PLACE,       /* The place cannot hold it, even as one paragraph. */
    LITRYN_LIVE_PASTE_PROBLEM      /* It would be a problem here: a style the document lacks. */
} litryn_live_paste_reason;

typedef struct litryn_live_paste
{
    bool used; /* Pasted from the source, including a checked adaptation. */
    litryn_live_paste_reason reason;
    size_t start, length; /* What of the source is the reason; none for no one place. */
    unsigned problem;     /* PROBLEM: its code. */
} litryn_live_paste;

/* The source a copy of the selection carries beside its plain text (litryn_live_extract),
 * appended to the empty `out`; nothing when the plain text says as much or no source stands alone
 * for it. */
litryn_result litryn_live_copy_source(litryn_live_session *, litryn_live_edit_target,
                                      litryn_vector *out);
/* Whether what is pasted at a caret, its text and its source, is the newest copy's, of the bytes
 * [start, start + length) which the newest edit deleted, leaving that caret. */
bool litryn_live_copied_back(litryn_live_session *, litryn_live_edit_target, size_t start,
                             size_t length, const void *text, size_t text_length,
                             const void *source, size_t source_length);

/* Why the last litryn_live_edit, litryn_live_table_edit, litryn_live_paragraph_kind_apply,
 * litryn_live_paragraph_level, litryn_live_link_edit or litryn_live_element_round refused (EDITING
 * "Planners and admission"), located at the source bytes it would have changed (the caret's byte
 * for a caret); cleared by every one of them. An edit the specialised planners refuse is the
 * general edit's (EDITING "The general edit"), so only these remain named; the general edit's check
 * failing is unnamed, an internal error. */
typedef enum litryn_live_edit_refusal
{
    LITRYN_LIVE_EDIT_REFUSAL_NONE = 0,
    /* A range from inside a table to text outside it, whose cells no one edit clears (part of a
     * block in a cell). */
    LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY,
    LITRYN_LIVE_EDIT_REFUSAL_PROFILE, /* The element or style admits no such edit (a style's
                                         mark). */
    LITRYN_LIVE_EDIT_REFUSAL_SOURCE,  /* Bytes only Source edits (malformed UTF-8, a NUL, a
                                         typed CR); an escape is one atom, never cut. */
    LITRYN_LIVE_EDIT_REFUSAL_CAPTION, /* Enter that would put a paragraph between a caption and
                                         its picture or table. */
    LITRYN_LIVE_EDIT_REFUSAL_PROBLEM, /* The text beside holds a problem (an unfinished form, an
                                         error) that only Source mends. */
    /* A table command's, as litryn_table_refusal says why. */
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_NO_CELL,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_ONE_CELL,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_ACROSS,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_PROBLEM,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_NUMBER,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_COLUMNS,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_ROW,
    LITRYN_LIVE_EDIT_REFUSAL_TABLE_LAST_COLUMN,
    /* Body text asked of headings that all have a name, which references may use. */
    LITRYN_LIVE_EDIT_REFUSAL_HEADING_NAMED,
    LITRYN_LIVE_EDIT_REFUSAL_LINK_NONE,    /* No link stands there to take away. */
    LITRYN_LIVE_EDIT_REFUSAL_LINK_TARGET,  /* It is no id and names no scheme. */
    LITRYN_LIVE_EDIT_REFUSAL_LINK_PLACE,   /* Nothing there is words, a formula or an object of a
                                            * line, and no link can be written there. */
    LITRYN_LIVE_EDIT_REFUSAL_LINK_COMMENT, /* A comment stands in what would go with the link. */
    /* What a command puts into the text. */
    LITRYN_LIVE_EDIT_REFUSAL_INSERT_PLACE,  /* It may stand nowhere there. */
    LITRYN_LIVE_EDIT_REFUSAL_INSERT_SOURCE, /* A brace or a quote in it has no partner. */
    /* A level command's (litryn_live_paragraph_level): it finds no heading, none that is not of
     * level 1 or 6 already, neither a heading nor a list's item; or no item can go in or out, as
     * litryn_level_refusal says why. */
    LITRYN_LIVE_EDIT_REFUSAL_HEADING_NONE,
    LITRYN_LIVE_EDIT_REFUSAL_HEADING_TOP,
    LITRYN_LIVE_EDIT_REFUSAL_HEADING_BOTTOM,
    LITRYN_LIVE_EDIT_REFUSAL_LEVEL_NONE,
    LITRYN_LIVE_EDIT_REFUSAL_LEVEL_OUTERMOST,
    LITRYN_LIVE_EDIT_REFUSAL_LEVEL_FIRST,
    LITRYN_LIVE_EDIT_REFUSAL_LEVEL_DEEP,
    /* Neither a list nor a numbered element is round it all (litryn_live_element_round). */
    LITRYN_LIVE_EDIT_REFUSAL_ELEMENT_NONE,
    /* Code takes text alone, within a line or across whole lines. */
    LITRYN_LIVE_EDIT_REFUSAL_CODE_TEXT,
    LITRYN_LIVE_EDIT_REFUSAL_CODE_LINES,
    /* Insert Reference needs a caret outside an entry the document can name. */
    LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_CARET,
    LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_OUTSIDE,
    LITRYN_LIVE_EDIT_REFUSAL_REFERENCE_TARGET
} litryn_live_edit_refusal;

litryn_live_edit_refusal litryn_live_edit_refused(const litryn_live_session *, size_t *start,
                                                  size_t *length);

/* Whether the last litryn_live_edit, Backspace or Delete at a caret beside displayed maths or an
 * object standing apart on lines of its own, selected that call instead of taking it, committing
 * nothing (EDITING "The general edit"): the page's selection over it, `page`, and its source
 * bytes. A figure, which the page cannot show selected, is chosen as the object in text its call
 * writes: `page` is then zero and the bytes are its call's (litryn_live_text_object.at). Replaced
 * or cleared by the next successful visual edit. */
bool litryn_live_edit_selected(const litryn_live_session *, litryn_live_edit_target *page,
                               size_t *start, size_t *length);

/* *caret is at an end of the selection `id` in reading order, whichever way it was made: with
 * `last` the later one, where the person goes on after it. */
litryn_result litryn_live_selection_edge(litryn_live_session *, litryn_live_edit_target id,
                                         bool last, litryn_live_edit_target *caret);

/* Up to this many additional inputs may accompany one visual edit. */
#define LITRYN_LIVE_MAX_REPEATS 255u

/* The end of one input in the text and optional source offered together at one caret. */
typedef struct litryn_live_input_end
{
    size_t text, source;
} litryn_live_input_end;

/* One visual input, with up to extra more at the same caret. For text,
 * ends marks the extra boundaries in the concatenated input. Keys have
 * no payload. Taking removes exactly what the preceding key selected. */
typedef struct litryn_live_input
{
    litryn_live_edit_action action;
    bool taking;
    unsigned extra;
    const void *text, *source;
    litryn_live_input_end total;
    const litryn_live_input_end *ends;
} litryn_live_input;

typedef struct litryn_live_input_result
{
    unsigned extra;     /* Additional inputs proved and committed. */
    size_t inset;       /* Distance back from each insertion's end to its Undo caret. */
    size_t trial_bytes; /* Text and copied source supplied to individual trials. */
} litryn_live_input_result;

litryn_result litryn_live_apply_inputs(litryn_live_session *, litryn_live_edit_target,
                                       const litryn_live_input *, litryn_live_paste *,
                                       litryn_live_update *, litryn_live_input_result *);
/* During preparation check the transaction against the proved inputs. Return
 * the cuts to use in the one journal. Deletions form one step and have none. */
litryn_result litryn_live_input_history(litryn_live_session *, const litryn_source_edit *,
                                        size_t count, const size_t **cuts, size_t *cut_count);

/* Deletes the object in text written in [at, at + length) in `revision`, which the last
 * litryn_live_edit chose by those bytes (litryn_live_edit_selected, `page` zero), as the next key
 * over a selection the page shows does. LITRYN_ERROR_REVISION_MISMATCH for any other; a committed
 * edit invalidates the choice. */
litryn_result litryn_live_take_object(litryn_live_session *, litryn_u64 revision, size_t at,
                                      size_t length, litryn_live_update *out);

/* A format chosen at a caret for the text typed there: a mark put on or taken off, or with a
 * `property` a text property, or `style` a named text style. */
typedef struct litryn_live_typing_format
{
    const char *property;
    const char *value; /* As an option writes it; none to take the property away. */
    size_t length;
    litryn_authored_wrapper_kind mark;
    bool on;
} litryn_live_typing_format;

/* Whether the edit that made this revision left its caret formatting for the text typed next there
 * (EDITING "Formats an edit leaves"): that of the text a deletion took all of, or behind which it
 * began a paragraph. */
bool litryn_live_formats_kept(const litryn_live_session *);

/* The formats of the text that a litryn_live_edit or litryn_live_paste_source writes at a caret
 * (EDITING "Formats at a caret"), until others or none are given. First what the edit that made the
 * revision `kept` left its caret (litryn_live_formats_kept), 0 for none: its headers and closers
 * are written round the text, the caret after it inside them. The caller says whether the caret is
 * still that one; what a later edit left has taken its place, and then there is none. Then
 * `formats`, borrowed until then, each changed of the typed text in turn as of selected text, new
 * options `compact`. */
void litryn_live_typing_formats(litryn_live_session *, litryn_u64 kept,
                                const litryn_live_typing_format *formats, size_t count,
                                bool compact);
/* While typed text is written inside formats: the bytes of its edit before the text and after it;
 * 0 and 0 otherwise. */
void litryn_live_kept_spelling(const litryn_live_session *, size_t *open, size_t *close);

/* App semantic selection: source bytes are accepted only after the app's native
 * source projection has mapped its UTF-16 range. Visual callers use opaque stops. */
typedef struct litryn_live_format_selection
{
    bool visual;
    litryn_live_edit_target target;
    litryn_authored_edit_selection source;
} litryn_live_format_selection;

/* Read-only exact mapping for the application source pane. No nearest stop,
 * source mutation, evaluation, or new visual permission. */
litryn_result litryn_live_reveal(litryn_live_session *, litryn_live_format_selection,
                                 litryn_authored_edit_selection *, litryn_live_edit_target *);
/* As litryn_live_reveal; a place on a page left pending refuses, with *pending_page (optional) that
 * page of its story, which a sections publication asking for it makes exact (EDITOR_APP
 * "Protocol"); SIZE_MAX otherwise. */
litryn_result litryn_live_reveal_at(litryn_live_session *, litryn_live_format_selection,
                                    litryn_authored_edit_selection *, litryn_live_edit_target *,
                                    size_t *pending_page);

/* A Find match's place (EDITOR_APP "Find"): counted when the text holds both of its ends, in one
 * story; its ends' stops (global) rounded outward to the nearest (a match ending inside a grapheme
 * takes it whole) and the target of its start's cell, where both of its pages are exact; else
 * `page`, the story page left pending that one of them stands on. A counted match with neither is
 * overset. SIZE_MAX for none. */
typedef struct litryn_live_found
{
    bool counted;
    size_t page, anchor, focus, target;
} litryn_live_found;

/* The places of `count` matches, each [ranges[2k], ranges[2k + 1]) of source bytes, non-empty, in
 * order and not overlapping, from the shown publication's text and the cells of the lines
 * its ends stand on; where no display holds one (the control without plan stores),
 * and beside it under verify, from every stop (a cell's source span holding an end places it).
 * *publication is the shown publication's identity; its reveal row's work counts the records read
 * and the pages whose cells were searched. */
litryn_result litryn_live_find(litryn_live_session *, const size_t *ranges, size_t count,
                               litryn_live_found *found, litryn_u64 *publication);
/* Inspect a current component's exact generating invocation, not its output
 * text union and not an editable range. target is explicitly a component here. */
litryn_result litryn_live_reveal_component(litryn_live_session *, litryn_live_edit_target,
                                           litryn_authored_edit_selection *);

typedef struct litryn_live_composition_state
{
    litryn_composition_resolution resolution;
    size_t paragraphs, style; /* style index + 1, zero means no named paragraph style. */
    unsigned mixed, scope_mixed;
    bool style_mixed;
} litryn_live_composition_state;

/* Current publication-bound observation only; never grants mutation authority. */
litryn_result litryn_live_paragraph_settings(litryn_live_session *, litryn_live_edit_target,
                                             litryn_live_composition_state *);

/* The supplier chain of one selected paragraph: every record setting each field, plus
 * its named style and semantic role, as explicit-query observation only. `named` is the
 * session's publication's, "" for none, until the session's next edit. */
typedef struct litryn_live_paragraph_chain
{
    litryn_composition_resolution resolution;
    litryn_composition_chain chain;
    const char *named;
    unsigned heading_level;
    size_t story;
} litryn_live_paragraph_chain;

litryn_result litryn_live_paragraph_suppliers(litryn_live_session *, litryn_live_edit_target,
                                              litryn_live_paragraph_chain *);

/* A paragraph scope round one paragraph (LANGUAGE §6): its call, the style it names ("" for none,
 * the session's publication's until its next edit), whether it is the paragraph's own (it holds
 * no other paragraph) and whether it is a \\cell; `after` its `indent-next` (LANGUAGE §4) as
 * the publication resolved it from its options, its style and its `for:` styles, 1 true and 2
 * false, where it takes one (a heading or a block), and 0 where it takes none. */
typedef struct litryn_live_paragraph_scope
{
    litryn_authored_handle call;
    const char *style;
    bool own, cell;
    unsigned char after;
} litryn_live_paragraph_scope;

/* The written scopes round the one paragraph the target selects, nearest first, appended to *out
 * (of litryn_live_paragraph_scope), and the source they are written in; none when it selects more
 * than one paragraph. A scope a script made is none. *indents is how many of them, from the nearest
 * on, the paragraph's start and end indents may be written on, one more where the text's own style
 * may give them too: what an item or a quote adds its own to is no value of theirs (LANGUAGE
 * "Indents"). Source-only; grants no edit authority. */
litryn_result litryn_live_paragraph_scopes(litryn_live_session *, litryn_live_edit_target,
                                           litryn_source_id *, litryn_vector *out, size_t *indents);

/* What text or a paragraph resolves to (LANGUAGE §6), as the publication composed it. */
typedef enum litryn_live_resolved_field
{
    LITRYN_LIVE_RESOLVED_FAMILY,
    LITRYN_LIVE_RESOLVED_WEIGHT,
    LITRYN_LIVE_RESOLVED_TRACKING,
    LITRYN_LIVE_RESOLVED_SIZE, /* A length, as each one after it; */
    LITRYN_LIVE_RESOLVED_SHIFT,
    LITRYN_LIVE_RESOLVED_LEADING, /* and a paragraph's own, as each one after it. */
    LITRYN_LIVE_RESOLVED_SPACE_BEFORE,
    LITRYN_LIVE_RESOLVED_SPACE_AFTER,
    LITRYN_LIVE_RESOLVED_START_INDENT,
    LITRYN_LIVE_RESOLVED_FIRST_INDENT,
    LITRYN_LIVE_RESOLVED_END_INDENT,
    LITRYN_LIVE_RESOLVED_FIELDS
} litryn_live_resolved_field;

typedef struct litryn_live_resolved
{
    unsigned has; /* The fields known, by their bits: no leading where it follows the face. */
    /* Decoded UTF-8 in the publication's text, valid until its next edit. */
    const unsigned char *font_family;
    size_t font_family_length;
    unsigned weight;
    litryn_quantity_rational tracking;
    /* A paragraph's start and end indents as its own, without what they are added to. */
    litryn_quantity_length lengths[LITRYN_LIVE_RESOLVED_FIELDS];
} litryn_live_resolved;

/* What the paragraphs the target selects resolve to, each where it starts: the fields they have
 * alike, and the bits of those they differ in; and whether the box of one paragraph is painted.
 * Read-only; grants no edit authority. */
typedef struct litryn_live_paragraph_values
{
    size_t paragraphs;
    bool box_painted;
    litryn_live_resolved shared;
    unsigned differ;
} litryn_live_paragraph_values;

litryn_result litryn_live_paragraph_resolve(litryn_live_session *, litryn_live_edit_target,
                                            litryn_live_paragraph_values *);

/* One text property of selected words (EDITOR_APP "Values of selected text"). */
typedef struct litryn_live_text_value
{
    bool mixed; /* The words differ in it, and nothing below is told. */
    /* What gives it stands nearer the words than their paragraph's own scope, or, over several
     * paragraphs, than what holds the whole text; it is not one and the same for all of them; */
    bool nearer, several;
    /* a command written round the words has the value, not a style or a command's own body; and
     * the value, the first of `several`, as the source has it or a mark's own; neither for a
     * built-in look's. */
    bool own;
    litryn_authored_origin written;
    const char *fixed;
    /* For text typed at a caret, the value as a format chosen there would write it, or as the
     * style it names has it: the source has it nowhere yet. NULL for another. */
    const char *chosen;
    size_t chosen_length;
} litryn_live_text_value;

typedef struct litryn_live_text_values
{
    /* False for a selection that holds no words, and for a caret where none can be typed. */
    bool known;
    /* Of a caret: what text typed there shows with the formats of litryn_live_typing_formats, and
     * the marks it has (1u << litryn_authored_wrapper_kind); and whether its paragraph has no text
     * yet. */
    bool caret, empty;
    unsigned marks;
    /* Of each of those formats whether it changes what text typed there shows, a byte each. */
    const char *changes;
    size_t formats;
    /* Why one of those formats cannot be written there, or the problem its value is, with nothing
     * else told; zero where all can. */
    unsigned refused, problem;
    litryn_live_resolved resolved; /* The text fields the words have alike. */
    litryn_live_text_value of[LITRYN_PRESENTATION_PROPERTY_COUNT];
    litryn_held_text text; /* What `chosen` and a caret's `resolved` name. */
} litryn_live_text_values;

/* The text properties of the words the target selects, or of text typed at its caret. Read-only;
 * grants no edit authority. The caller frees them (litryn_live_text_values_destroy), whatever is
 * returned. */
litryn_result litryn_live_text_values_get(litryn_live_session *, litryn_live_edit_target,
                                          litryn_live_text_values *);
void litryn_live_text_values_destroy(litryn_live_text_values *);

/* The \\list nearest round the one paragraph the target selects (LANGUAGE §6 "Lists"), and the
 * source it is written in; an invalid handle when the paragraph stands in no list, the target
 * selects more than one paragraph, or a script made the list. Source-only; grants no edit
 * authority. */
litryn_result litryn_live_paragraph_list(litryn_live_session *, litryn_live_edit_target,
                                         litryn_source_id *, litryn_authored_handle *list);

/* The list or the numbered element nearest round all that is selected, on the page or in Source,
 * where a caret on its header is in it, and the source it is written in; *at what is selected
 * there. In none it is refused by name (litryn_live_edit_refused). Grants no edit authority. */
litryn_result litryn_live_element_round(litryn_live_session *, litryn_live_format_selection,
                                        litryn_source_id *, litryn_authored_edit_selection *at,
                                        litryn_authored_handle *element);

/* The numbered element nearest round the one paragraph the target selects (LANGUAGE §8): a
 * \\heading, \\figure (a caption's), \\table (a cell's), \\footnote or \\endnote, or
 * \\equation; an invalid handle as for litryn_live_paragraph_list. Source-only; grants no edit
 * authority. */
litryn_result litryn_live_paragraph_counted(litryn_live_session *, litryn_live_edit_target,
                                            litryn_source_id *, litryn_authored_handle *counted);

/* The \\caption nearest round the one paragraph the target selects (LANGUAGE §8), whose
 * `label-separator:` its `for: \\caption` style writes; an invalid handle as for
 * litryn_live_paragraph_list. Source-only; grants no edit authority. */
litryn_result litryn_live_paragraph_caption(litryn_live_session *, litryn_live_edit_target,
                                            litryn_source_id *, litryn_authored_handle *caption);

/* The \\link nearest round the words the target selects, or round its caret, whose text holds them
 * as the source, which it names, writes it; an invalid handle for none, as for one a script made.
 * Source-only; grants no edit authority. */
litryn_result litryn_live_text_link(litryn_live_session *, litryn_live_edit_target,
                                    litryn_source_id *, litryn_authored_handle *link);

/* The table that litryn_live_table_edit acts on for what the target selects: whether there is one,
 * whether first rows of it repeat on every page, and whether it stands whole in a column that holds
 * it. */
typedef struct litryn_live_table_state
{
    bool found, headed, whole;
    unsigned turn; /* The quarter turns to the left of the cells the paragraphs selected stand in,
                    * 4 where they differ. */
} litryn_live_table_state;

litryn_result litryn_live_table_state_get(litryn_live_session *, litryn_live_edit_target,
                                          litryn_live_table_state *);

/* Current adopted publication's explanation records: same association as facts. */
litryn_result litryn_live_explain(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                  litryn_u64 publication, litryn_vector *out);
/* What the snapshot of the shown publication, and no other, leaves out
 * (litryn_native_publication_inspection), as JSON; an edit made since does not matter to it. */
litryn_result litryn_live_inspection(litryn_live_session *, litryn_u64 publication, size_t cap,
                                     litryn_vector *out);

/* The selection's text as a paste of it types it (EDITING "Pasted text"): U+2029 where a paragraph
 * or a listing's line ends, a line feed for a line break, a tab behind an item's marker. It runs no
 * script and changes no source. A NULL destination only measures; one that holds less is LIMIT, and
 * a failure leaves *length as it was. */
litryn_result litryn_live_extract(litryn_live_session *, litryn_live_edit_target, void *destination,
                                  size_t capacity, size_t *length);

typedef enum litryn_live_format_state
{
    LITRYN_LIVE_FORMAT_UNKNOWN,
    LITRYN_LIVE_FORMAT_OFF,
    LITRYN_LIVE_FORMAT_ON,
    LITRYN_LIVE_FORMAT_MIXED
} litryn_live_format_state;

/* What a change was to a paragraph with nothing typed in it (EDITING "Settings before any text").
 */
typedef enum litryn_live_empty
{
    LITRYN_LIVE_EMPTY_NONE,   /* Not made at one, or it made or changed a style. */
    LITRYN_LIVE_EMPTY_HELD,   /* A setting its text will have, gone as the caret leaves without. */
    LITRYN_LIVE_EMPTY_LASTING /* One that shows without text, or left the paragraph bare. */
} litryn_live_empty;

typedef struct litryn_live_format_info
{
    litryn_live_format_state state;
    bool set_on;
    bool set_off;
    litryn_authored_edit_capability reason;
    /* The problem (LANGUAGE "Problems and their stand-ins") the change would make where it was
     * asked, which refused it; zero for none. */
    unsigned problem;
    litryn_live_empty empty;
} litryn_live_format_info;

/* Same acquisition/certification for query and application. Query never commits,
 * executes Lua or rebuilds a frame. Operational failure preserves outputs. */
litryn_result litryn_live_format(litryn_live_session *, litryn_live_format_selection,
                                 litryn_authored_wrapper_kind, bool apply,
                                 litryn_authored_edit_wrapper_state, bool compact,
                                 litryn_live_format_info *, litryn_live_update *,
                                 litryn_authored_edit_post_selection *);
/* Explicit named text-style application through the same current source/native
 * range proof. The current source graph must define the name. No toggle/removal
 * semantics and no guessed authority from displayed glyphs. */
/* Exact bytes of one project library file. Identical bytes re-parse nothing; different bytes
 * replace the file's module and take effect at the next prepare. No Lua runs. */
litryn_result litryn_live_library_supply(litryn_live_session *, const char *path, const void *bytes,
                                         size_t length);
const litryn_library_bank *litryn_live_libraries(const litryn_live_session *);
/* Whether the host supplied the release's maths face (LITRYN_MATH_RELEASE_FAMILY). */
bool litryn_live_release_maths(const litryn_live_session *);
/* The text every document starts from below its own style (LANGUAGE §6): the host's family, size
 * and language, upright at weight 400 unless the policy says otherwise. */
const litryn_typography_baseline *litryn_live_baseline(const litryn_live_session *);

/* A release fallback family a document's text needs (LANGUAGE "Selection"): its name, how many
 * characters it sets that a `font-family` list lacks, and the first of them, UTF-8. */
typedef struct litryn_live_fallback_use
{
    const char *family;
    size_t characters;
    char sample[40];
} litryn_live_fallback_use;

/* The release's faces the document uses (LANGUAGE "Font catalogue"), which a portable project
 * carries: the name of each catalogue family it names in a literal and declares no \\font of
 * (`graph` its publishing view), and of each release fallback family its text needs (as of the
 * last composition's faces), in catalogue order, the first `cap` in names[] and their number in
 * *count; *maths when it holds maths; and each fallback family the text needs, the first
 * `fallback_cap` in fallback[] and their number in *fallback_count. Neither reads a face. */
litryn_result litryn_live_release_uses(litryn_live_session *, const litryn_publishing_view *graph,
                                       const char **names, size_t cap, size_t *count, bool *maths,
                                       litryn_live_fallback_use *fallback, size_t fallback_cap,
                                       size_t *fallback_count);
/* Makes this session's Source the file at project path `own` within the book whose main file
 * the bank holds at `book` (LANGUAGE §7): from now on it composes the whole book with its
 * own bytes in place, reading the main file and the other files from the bank, which only a
 * book transaction of its own records changes (litryn_live_apply_book). Once per session; the same
 * paths again change nothing. No Source change, no history, no Lua. */
litryn_result litryn_live_book_context(litryn_live_session *, const char *book, const char *own);

litryn_result litryn_live_named_style(litryn_live_session *, litryn_live_format_selection,
                                      const char *name, bool compact, litryn_live_format_info *,
                                      litryn_live_update *, litryn_authored_edit_post_selection *);

/* Applies to every native paragraph a selection touches, in one transaction and one Undo step. */
typedef struct litryn_live_composition_change
{
    litryn_composition_field field;
    long value; /* In the units of litryn_composition_value_text. */
    bool inherit;
    bool compact; /* A new list's option spelled `name:value`, else `name: value`. */
} litryn_live_composition_change;

litryn_result litryn_live_paragraph_composition(litryn_live_session *, litryn_live_format_selection,
                                                litryn_live_composition_change,
                                                litryn_live_format_info *, litryn_live_update *,
                                                litryn_authored_edit_post_selection *);

litryn_result litryn_live_paragraph_style(litryn_live_session *, litryn_live_format_selection,
                                          const char *name, litryn_live_format_info *,
                                          litryn_live_update *,
                                          litryn_authored_edit_post_selection *);

/* What the paragraphs a selection touches become (EDITING "Paragraph kinds"). */
typedef enum litryn_live_paragraph_kind
{
    LITRYN_LIVE_KIND_HEADING,  /* Each one a heading of the level asked for. */
    LITRYN_LIVE_KIND_LIST,     /* All of them one \\list; its items, paragraphs again. */
    LITRYN_LIVE_KIND_NUMBERED, /* As LIST, `kind: numbered`. */
    LITRYN_LIVE_KIND_QUOTE,    /* All of them one \\quote. */
    LITRYN_LIVE_KIND_BODY      /* Body text: no heading, title or author, and in no quote. */
} litryn_live_paragraph_kind;

/* Makes every paragraph a selection touches (a caret's paragraph alone) a heading of `level` (1 to
 * 6), or all of them one list or one quote, in one transaction and one Undo step: a scope is
 * written round each paragraph's own bytes (its own scope's, a heading's say, when it has one), or
 * round all of them, the bytes inside kept exact; a heading changes only its `level:`. A list is a
 * switch: ON where every paragraph is an item of that kind, whose items then leave their list, else
 * OFF, where lists touched change their kind and paragraphs beside them become their items. A
 * heading's state is ON where every one is of that level (nothing written). BODY takes away the
 * heading, title or author each one is, or the innermost quote it stands in, whole; ON where they
 * have none (nothing written). A paragraph that cannot take the kind (a heading with a name, which
 * references may use, is no body text) is passed over; where none can, or where the result would
 * not parse as cleanly as the source, it refuses, nothing written. `compact` spells a new
 * `level:2`, else `level: 2`. */
litryn_result litryn_live_paragraph_kind_apply(litryn_live_session *, litryn_live_format_selection,
                                               litryn_live_paragraph_kind, unsigned level,
                                               bool compact, bool apply, litryn_live_format_info *,
                                               litryn_live_update *,
                                               litryn_authored_edit_post_selection *);

/* What a level command acts on (EDITING "Levels"). */
typedef enum litryn_live_level_of
{
    LITRYN_LIVE_LEVEL_EITHER, /* The items of lists, and headings that stand in none; */
    LITRYN_LIVE_LEVEL_ITEM,   /* items alone; */
    LITRYN_LIVE_LEVEL_HEADING /* headings alone. */
} litryn_live_level_of;

/* One level in (`deeper`) or out for each item that a selection's paragraphs stand in, with all it
 * holds (list_level.h), and one level down or up for each heading, in one transaction and one Undo
 * step. What can go no further is passed over; where nothing goes it refuses, and
 * litryn_live_edit_refused says why. *post is what was selected. Of ITEM, a selection that stands
 * in no item succeeds with no `source_id` in *post, for Tab to do its other work. `compact` spells
 * a new option `level:2`, else `level: 2`. */
litryn_result litryn_live_paragraph_level(litryn_live_session *, litryn_live_format_selection,
                                          litryn_live_level_of, bool deeper, bool compact,
                                          litryn_live_update *,
                                          litryn_authored_edit_post_selection *post);

/* A table command (table_edit.h) on the table a selection stands in, in one transaction and one
 * Undo step; *post is what it leaves selected: the cell it goes to, a caret in the first new or the
 * joined one, the text beside a table taken out. NEXT and PREVIOUS commit nothing but the row past
 * the last, and outside tables succeed with no `source_id` in *post, for Tab to do its other work.
 * litryn_live_edit_refused says why one refuses, or *problem names the problem the table would
 * have: a list in a turned cell. */
litryn_result litryn_live_table_edit(litryn_live_session *, litryn_live_format_selection,
                                     litryn_table_operation, bool compact, litryn_live_update *,
                                     litryn_authored_edit_post_selection *post, unsigned *problem);

/* The links of a selection's text, in one transaction and one Undo step. With `target`, an address
 * or an id as a person reads it (`length` bytes), the words selected become one link in each
 * paragraph; a link that a caret stands in, or that all of them stand in, takes it for its own
 * target; and a caret elsewhere writes one whose text is the target. With NULL each link that the
 * selection reaches or the caret stands in is taken away, its text and its other options staying.
 * *post is what it leaves selected: the caret behind a new link, where the page has a place there,
 * else what was. litryn_live_edit_refused says why it refuses. */
litryn_result litryn_live_link_edit(litryn_live_session *, litryn_live_format_selection,
                                    const char *target, size_t length, bool compact,
                                    litryn_live_update *,
                                    litryn_authored_edit_post_selection *post);

/* Where what a command puts into the text goes (EDITING "Blocks at the caret"). */
typedef enum litryn_live_insert_place
{
    LITRYN_LIVE_INSERT_LINE,   /* Into its line, in place of what is selected, */
    LITRYN_LIVE_INSERT_BEHIND, /* or behind that, which stays: a note. */
    LITRYN_LIVE_INSERT_BLOCK,  /* After the paragraph there, in place of an empty one. */
    LITRYN_LIVE_INSERT_FIRST,  /* Before all of the text there: a title. */
    LITRYN_LIVE_INSERT_BREAK,  /* Between the text before it and the text after: a break. */
    LITRYN_LIVE_INSERT_CODE    /* The selection as code, or literal text at a caret. */
} litryn_live_insert_place;

/* The kind listed by Insert Reference, NULL for an entry that is no target. */
const char *litryn_live_reference_kind(const litryn_semantic_entry *,
                                       const litryn_publishing_view *);

/* A first id for an entry must be a name and may not bind a dangling reference. */
bool litryn_live_first_id(const litryn_publishing *, const litryn_semantic_index *,
                          const litryn_semantic_entry *, const char *name);

/* What an inserted reference shows (LANGUAGE §8). */
typedef enum litryn_live_reference_show
{
    LITRYN_LIVE_REFERENCE_LABEL,
    LITRYN_LIVE_REFERENCE_NUMBER,
    LITRYN_LIVE_REFERENCE_TITLE,
    LITRYN_LIVE_REFERENCE_LABEL_TITLE,
    LITRYN_LIVE_REFERENCE_PAGE
} litryn_live_reference_show;

/* The whole call of an entry to name for the first time, in bytes of this revision
 * of the file being edited. Both zero for a target already named. */
typedef struct litryn_live_reference
{
    size_t from;
    size_t to;
    litryn_live_reference_show show;
} litryn_live_reference;

/* Source the editor spelled, `length` bytes whose lines end in line feeds, put at a selection in
 * one transaction and one Undo step. For Code, literal text at a caret or no bytes over a
 * selection. For a reference, its target's id or the suggested name of its unnamed
 * target. A reference stands at a caret in a line. Its target takes a fresh id in
 * the same transaction when needed. *post is what it leaves selected: the text one writes in it
 * next, a caret behind it, or the text that follows where the page has no place there.
 * litryn_live_edit_refused says why it refuses; *problem is then the code of what it would be
 * where it may not stand, zero where none names it. */
litryn_result litryn_live_insert(litryn_live_session *, litryn_live_format_selection,
                                 litryn_live_insert_place, const void *source, size_t length,
                                 const litryn_live_reference *reference, bool compact,
                                 litryn_live_update *, litryn_authored_edit_post_selection *post,
                                 unsigned *problem);

/* Acquire one image and insert its call where the text is selected, or a figure after the
 * paragraph (LINE or BLOCK). Same selection and refusal as litryn_live_insert. */
litryn_result
litryn_live_insert_image(litryn_live_session *s, litryn_live_format_selection selected,
                         litryn_live_insert_place where, const unsigned char digest[32],
                         const void *file, size_t length, bool compact, litryn_live_update *out,
                         litryn_authored_edit_post_selection *post, unsigned *problem);

/* The kinds of the paragraphs a selection touches, a bit `1u << litryn_live_paragraph_kind` each:
 * `now`, what every one of them is; `can`, what one of them at least can be made, as
 * litryn_live_paragraph_kind_apply makes it; `level`, that of headings all of one level, else 0;
 * `problem`, where none can be a list, the code of the one a list would be there
 * (protocol/problems.txt), else 0; and `named`, whether all that is no body text among them are
 * headings whose names keep them from it. Read only. */
typedef struct litryn_live_paragraph_kinds
{
    unsigned now, can, level, problem;
    bool named;
} litryn_live_paragraph_kinds;

litryn_result litryn_live_paragraph_kinds_get(litryn_live_session *, litryn_live_edit_target,
                                              litryn_live_paragraph_kinds *);

/* What a paragraph's own fields undergo (LANGUAGE §6): its text, paragraph, composition and box
 * properties written among its own scope's options. */
typedef enum litryn_live_paragraph_action
{
    LITRYN_LIVE_PARAGRAPH_SET,          /* One field written, or removed. */
    LITRYN_LIVE_PARAGRAPH_CLEAR,        /* Every own field removed; its style stays. */
    LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE, /* Every own field moved into its style. */
    LITRYN_LIVE_PARAGRAPH_NEW_STYLE,    /* Every own field moved into a new style it takes. */
    LITRYN_LIVE_PARAGRAPH_NO_STYLE,     /* The style it takes itself removed; its fields stay. */
    LITRYN_LIVE_PARAGRAPH_BOX_ON,       /* A black stroke on an unpainted paragraph. */
    LITRYN_LIVE_PARAGRAPH_BOX_OFF       /* No fill and no stroke, in the same edit. */
} litryn_live_paragraph_action;

typedef struct litryn_live_paragraph_fields
{
    litryn_live_paragraph_action action;
    /* SET: the option's name and its value as source writes it, none to remove it; or, with
     * `box`, a part of its box's stroke (litryn_publishing_scope_box_edit's field: 1 its paint, 2
     * its width, 4 + k edge k's paint, 8 + k its width), `spelling` its value as there: the
     * stroke the paragraph's own scope or its style writes changes, else one is written. */
    const char *name;
    const unsigned char *spelling;
    size_t length;
    unsigned box;
    /* SET of `inset`: with 1 + k, side k alone (top, right, bottom, left;
     * litryn_options_edge_side), its length in points or none to take that side away. */
    unsigned side;
    /* NEW_STYLE: its name, based on the paragraph's style when it has one of its own. */
    const char *style;
    bool compact; /* A new declaration or option list written without spaces. */
    /* When given, whether the planned edits, in order and not overlapping, may commit: asked
     * after they parse and before they apply, so a refusal leaves nothing. */
    litryn_result (*admits)(void *context, const litryn_source_edit *edits, size_t count,
                            bool *admitted);
    void *context;
} litryn_live_paragraph_fields;

/* Whether an option of a paragraph's own scope is one of its fields (LANGUAGE §6): a text,
 * paragraph, composition or box property, never its style, an identifying or an element-only
 * option; a cell's `span` and its paint are the cell's own. */
bool litryn_live_paragraph_field(const char *name, bool cell);

/* A native paragraph's own fields changed, one checked edit and one Undo step: among its own
 * scope's options (a new \\block, or a bare cell's \\cell, round it when it has none), and, for
 * UPDATE_STYLE and NEW_STYLE, its style's declaration in the same transaction. A SET acts on every
 * paragraph the selection touches, all checked together, except a text property of selected text,
 * which is a format of those words (EDITING "Formatting"), taken from them where no value is given.
 * A field is an option of the text, paragraph, composition or box class that is neither identifying
 * nor element-only, nor a cell's own `span` or paint. A scope holding other paragraphs, a style of
 * a library or of another file, a name declared already and a comment in what changes refuse. */
litryn_result litryn_live_paragraph_fields_apply(litryn_live_session *,
                                                 litryn_live_format_selection,
                                                 const litryn_live_paragraph_fields *,
                                                 litryn_live_format_info *, litryn_live_update *,
                                                 litryn_authored_edit_post_selection *);
#endif
