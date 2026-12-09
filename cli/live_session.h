#ifndef LITRYN_LIVE_SESSION_H
#define LITRYN_LIVE_SESSION_H
#include "authored_edit.h"
#include "composition_diagnostics.h"
#include "document_preview.h"
#include "litryn/source.h"
#include "litryn/vector.h"
#include "native_inspection.h"
#include "native_proof.h"
#include "publishing.h"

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
    size_t compared_bytes;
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
    size_t selected_lines, adjusted_spaces;
    /* Stories evaluated and captured for this publication, and stories that reused a retained
     * result instead. */
    size_t stories_evaluated, stories_retained;
    litryn_u64 cpu_us[10], command_cpu_us;
    size_t line_usage_count, provider_calls, total_shaper_calls;
    litryn_composition_line_usage line_usage[LITRYN_COMPOSITION_DIAGNOSTIC_LINES];
    size_t expanded_fragments, tracked_pairs, optical_edges, overfull_lines;
    size_t automatic_candidates, automatic_breaks, unavailable_language_spans;
    size_t optimizer_states, optimizer_edges, optimizer_certified, optimizer_exact;
    size_t search_details[22];
    litryn_u64 total_overflow;
    bool optimized;
    size_t search_used[4];
    unsigned search_exhausted;
    bool composition_configured, composition_unavailable;
    /* Stage-2 issues of the composed graph: visible in output, blocking for proof. */
    litryn_semantic_issue semantic_issues[8];
    size_t semantic_issue_count;
    /* The composed graph's warnings (LANGUAGE_12 §12): never blocking, shown with the problems. */
    litryn_publishing_warning warnings[16];
    size_t warning_count;
    bool native_has_origin;
    size_t native_origin_start, native_origin_length;
    /* A problem in an included file (LANGUAGE_12 §7): the origin above is its \\include, and
     * this is the file's project path and the problem's one-based line and column in it; "". */
    char included[LITRYN_PUBLISHING_PATH_BYTES];
    size_t included_line, included_column;
    litryn_publishing_hint publishing_hint; /* Removed spelling behind a graph refusal. */
    /* Automatic continuation: 0 ready, 1 unplaceable content, 2 page-number width;
     * flow index of the first failure (SIZE_MAX none), capacity passes. */
    unsigned flow_outcome;
    size_t flow_failed, flow_passes, flow_unplaced;
    /* litryn_publication_speculation: whether last counts skipped or wasted a composition. */
    unsigned flow_speculation;
    /* Compositions until page references settled (LANGUAGE_12 §12): 1 when none are read. */
    unsigned page_passes;
} litryn_live_report;

/* Bytes of complete sections held outside their html buffer: `length` bytes at `bytes` stand at
 * logical offset `at` (litryn_section_piece, as the session hands it on). */
typedef struct litryn_live_piece
{
    size_t at, length;
    const unsigned char *bytes;
} litryn_live_piece;

typedef struct litryn_live_snapshot
{
    litryn_u64 epoch, generation, revision, attempt, publication;
    /* The selected story's evaluated view; NULL for a complete publication, whose
     * stories are read through the scene: there is no fabricated joined view. */
    const litryn_evaluated_view *view;
    const unsigned char *source, *html;
    size_t source_length, html_length;
    /* Sections only: bytes standing between html's (litryn_section_piece), and the whole
     * sections' length counting them. Without pieces, html is the whole. */
    const litryn_live_piece *pieces;
    size_t piece_count, sections_length;
    const litryn_native_edit *interaction;
    const litryn_native_inspection *inspection; /* The scene's, or the one story's. */
    /* Sections of a complete publication: per directory entry, 1 + the ordinal of the previous
     * sections publication's unit of its kind it equals (litryn_native_publication_unit_reuse),
     * relative to sections generation reuse_base; this one is sections_generation. Else empty. */
    const size_t *unit_reuse;
    size_t unit_reuse_count;
    litryn_u64 reuse_base, sections_generation;
} litryn_live_snapshot;

typedef struct litryn_live_state
{
    litryn_u64 epoch, revision, attempts, publications, edit_operations;
    size_t source_length, live_bytes, peak_bytes, source_compared, canonical;
    /* Authored updates by the work they actually did: a spliced region, or lowering everything
     * inside the update route. Neither counts the canonical rebuild above. */
    size_t authored_spliced, authored_full_lowerings;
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
/* The problem (LITRYN_PUBLISHING_HINT_PROBLEM_BASE + hint) an image file at `path` (NULL: the
 * image tool's file, at no path yet) is refused with when its bytes are decoded
 * (litryn_publication_image_hint), or 0: a path that is no image path, bytes that decode, or a
 * refusal with no image problem (a PDF's or SVG's own). Decodes the bytes again; for naming why an
 * Open, a supply or an image tool's file was refused. */
unsigned litryn_live_image_problem(litryn_allocator, const char *path, const void *bytes,
                                   size_t length);
/* How often the last good publication places the PNG or JPEG whose bytes have `digest`
 * (litryn_native_scene_image_uses), and its lowest effective resolution on a printing page
 * (UINT32_MAX when no placement prints). INVALID_ARGUMENT, outputs unchanged, when no publication
 * was composed from `revision` (none yet, or a newer source not composed). */
litryn_result litryn_live_image_placed(const litryn_live_session *, litryn_u64 revision,
                                       const unsigned char digest[32], size_t *count,
                                       uint32_t *least);
/* Decoded PNGs, staged as the image tool acquires them or a file is supplied. */
size_t litryn_live_resource_count(const litryn_live_session *);
void litryn_live_destroy(litryn_live_session *session);
litryn_live_state litryn_live_get(const litryn_live_session *session);
/* The caller trusts the document's Lua (LANGUAGE_12 §9a "Trust"): its graphs run the Lua-valued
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
/* Whether a grant covers Lua of this digest (a proposed revision's, say). */
bool litryn_live_trusts(const litryn_live_session *, const unsigned char lua[32]);
/* Parse/lower the current source only; never execute document Lua. */
litryn_result litryn_live_frontend_prepare(litryn_live_session *);
/* The current graph with the occurrences of the last complete publication of this
 * revision (minimum occurrences otherwise). Requires a prepared frontend. */
litryn_result litryn_live_publishing(litryn_live_session *, litryn_source_id,
                                     litryn_publishing_report *);
size_t litryn_live_syntax_problem_count(const litryn_live_session *);
litryn_result litryn_live_syntax_problem(const litryn_live_session *, size_t,
                                         litryn_syntax_diagnostic *);
const litryn_source *litryn_live_source(const litryn_live_session *session);
/* Borrowed current frontend after frontend_prepare; invalidated by any mutation. */
const litryn_authored_result *litryn_live_authored(const litryn_live_session *);
/* The files the current revision includes (LANGUAGE_12 §7), composed or refused; NULL for a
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

/* Another file of the book a transaction edits: a file the bank holds, whose bytes must have
 * `digest` (SHA-256), and its ascending edits against those bytes. */
typedef struct litryn_live_file_edit
{
    const char *path;
    const unsigned char *digest;
    const litryn_source_edit *edits;
    size_t count;
} litryn_live_file_edit;

/* One transaction over several files of a book (LANGUAGE_12 §7): the Source's structural edits,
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

/* Structural declaration/object edits: the same commitment after refusing edits
 * that would move a retained -- to or from a line prefix (GRAMMAR). */
litryn_result litryn_live_apply_structural(litryn_live_session *session, litryn_u64 epoch,
                                           litryn_u64 revision, const litryn_source_edit *edits,
                                           size_t count, litryn_live_update *out);
/* Checked source image mutation, CREATE or UPDATE, plus optional immutable PNG acquisition. All
 * resource decoding, placement validation and source/journal reservation precede commitment.
 * Encoded bytes must match request.digest. No implicit file/URL access or evaluation. Acquired
 * bytes are a project file at the path the image names. An acquisition that changes no source is
 * no journal edit. Failed actions leave source, bank and *out unchanged. Used and unreferenced
 * resources remain available for Undo until session destroy, under the same session memory cap
 * and a bounded 512-resource inventory. Fit once, crop and fit are tree actions. */
litryn_result litryn_live_image_apply(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                      litryn_publishing_image_operation,
                                      const litryn_publishing_image *, const void *png,
                                      size_t length, litryn_live_update *, bool compact_source);
litryn_result litryn_live_import(litryn_live_session *session, litryn_u64 epoch,
                                 litryn_u64 revision, const void *bytes, size_t length,
                                 litryn_live_update *out);

typedef struct litryn_live_measurement
{
    bool found;   /* The story exists in the composed graph. */
    bool overset; /* That story has unplaced text. */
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
/* Read-only canonical facts from the CURRENT adopted complete publication.
 * No implicit evaluation, preparation or adoption. Selected-story and stale
 * paint refuse. Failure preserves *out. Destroy the detached vector before the
 * session: its allocation is charged to the existing session memory allowance. */
litryn_result litryn_live_facts(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 publication, size_t cap, litryn_vector *out);
/* Same current adopted complete-publication association as facts. Preflight is
 * a read query; proof refuses any blocking story rather than omitting content.
 * pdf=true exports every page and requires page=SIZE_MAX; otherwise page is the
 * zero-based standalone SVG page. No preparation, policy switch or history edit.
 * Detached proof uses the session allocator and must die before the session. */
litryn_result litryn_live_preflight(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                    litryn_u64 publication, litryn_native_preflight *);
litryn_result litryn_live_proof(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                litryn_vector *);
/* The same PDF as PDF/X-4 (LIVE_PUBLISHING "PDF/X-4"), made at `time` (seconds since 1970 UTC):
 * where X-4 cannot take the publication, INVALID_ARGUMENT with *count reasons, the first `reasons`
 * in hints[] and origins[] (litryn_native_scene_pdfx). Its warnings, which never refuse, are
 * *warning_count, the first `warning_room` in warnings[] and their ICC profiles' versions in
 * versions[]. */
litryn_result litryn_live_proof_pdfx(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                     litryn_u64 publication, int64_t time,
                                     litryn_publishing_hint *hints, litryn_authored_origin *origins,
                                     size_t reasons, size_t *count,
                                     litryn_publishing_warning *warnings, uint32_t *versions,
                                     size_t warning_room, size_t *warning_count, size_t cap,
                                     litryn_vector *);
/* Exact candidate and CURRENT source association required. Atomic owner swap. */
litryn_result litryn_live_adopt(litryn_live_session *session, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 generation, litryn_u64 publication);
litryn_result litryn_live_compact(litryn_live_session *session, litryn_u64 epoch,
                                  litryn_u64 revision);
void litryn_live_discard(litryn_live_session *session);

typedef struct litryn_live_edit_target
{
    litryn_u64 epoch, generation, revision, attempt, publication, evaluation, resources;
    size_t target, anchor, focus;
} litryn_live_edit_target;

/* Application-native settings planner supplies one proved metadata edit. An
 * optional current visual target is bookmarked natively across that footprint;
 * overlap refuses. This is not exposed by reference HTTP/worker protocols. */
litryn_result litryn_live_config_apply(litryn_live_session *, litryn_u64 revision,
                                       const litryn_source_edit *, const litryn_live_edit_target *,
                                       litryn_live_update *);
/* The same for one or two edits of one transaction (a planner's edits), in ascending order. */
litryn_result litryn_live_config_apply_edits(litryn_live_session *, litryn_u64 revision,
                                             const litryn_source_edit *edits, size_t count,
                                             const litryn_live_edit_target *target,
                                             litryn_live_update *);

typedef enum litryn_live_edit_action
{
    LITRYN_LIVE_EDIT_REPLACE_RANGE,
    LITRYN_LIVE_EDIT_PARAGRAPH_BREAK,
    LITRYN_LIVE_EDIT_DELETE_BACKWARD,
    LITRYN_LIVE_EDIT_DELETE_FORWARD
} litryn_live_edit_action;

litryn_result litryn_live_edit(litryn_live_session *, litryn_live_edit_target,
                               litryn_live_edit_action, const void *, size_t, litryn_live_update *,
                               litryn_authored_edit_measurement *);

/* Why the last litryn_live_edit refused, when that is named (LANGUAGE_12 §8): a range across a
 * table cell's edge, located at the range's source bytes. Cleared by every visual edit. */
typedef enum litryn_live_edit_refusal
{
    LITRYN_LIVE_EDIT_REFUSAL_NONE = 0,
    LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY
} litryn_live_edit_refusal;

litryn_live_edit_refusal litryn_live_edit_refused(const litryn_live_session *, size_t *start,
                                                  size_t *length);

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
/* Inspect a current component's exact generating invocation, not its output
 * text union and not an editable range. target is explicitly a component here. */
litryn_result litryn_live_reveal_component(litryn_live_session *, litryn_live_edit_target,
                                           litryn_authored_edit_selection *);

/* Extract plain UTF-8 from one currently admitted native selection. Paragraph
 * boundaries become LF; hard breaks retain LF. No script, source mutation or
 * allocation occurs. NULL/zero measures; insufficient capacity and all other
 * failures leave destination and length untouched. Maximum output is 64 KiB. */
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
 * its named style and semantic role, as explicit-query observation only. */
typedef struct litryn_live_paragraph_chain
{
    litryn_composition_resolution resolution;
    litryn_composition_chain chain;
    char named[LITRYN_PUBLISHING_ID_BYTES];
    unsigned heading_level;
    size_t story;
} litryn_live_paragraph_chain;

litryn_result litryn_live_paragraph_suppliers(litryn_live_session *, litryn_live_edit_target,
                                              litryn_live_paragraph_chain *);

/* Current adopted publication's explanation records: same association as facts. */
litryn_result litryn_live_explain(litryn_live_session *, litryn_u64 epoch, litryn_u64 revision,
                                  litryn_u64 publication, litryn_vector *out);

litryn_result litryn_live_extract(litryn_live_session *, litryn_live_edit_target, void *destination,
                                  size_t capacity, size_t *length);

typedef enum litryn_live_format_state
{
    LITRYN_LIVE_FORMAT_UNKNOWN,
    LITRYN_LIVE_FORMAT_OFF,
    LITRYN_LIVE_FORMAT_ON,
    LITRYN_LIVE_FORMAT_MIXED
} litryn_live_format_state;

typedef struct litryn_live_format_info
{
    litryn_live_format_state state;
    bool set_on;
    bool set_off;
    litryn_authored_edit_capability reason;
} litryn_live_format_info;

/* Same acquisition/certification for query and application. Query never commits,
 * executes Lua or rebuilds a frame. Operational failure preserves outputs. */
litryn_result litryn_live_format(litryn_live_session *, litryn_live_format_selection,
                                 litryn_authored_wrapper_kind, bool apply,
                                 litryn_authored_edit_wrapper_state, litryn_live_format_info *,
                                 litryn_live_update *, litryn_authored_edit_post_selection *);
/* Explicit named text-style application through the same current source/native
 * range proof. The current source graph must define the name. No toggle/removal
 * semantics and no guessed authority from displayed glyphs. */
/* Exact bytes of one project library file. Identical bytes re-parse nothing; different bytes
 * replace the file's module and take effect at the next prepare. No Lua runs. */
litryn_result litryn_live_library_supply(litryn_live_session *, const char *path, const void *bytes,
                                         size_t length);
const litryn_library_bank *litryn_live_libraries(const litryn_live_session *);
/* Makes this session's Source the file at project path `own` within the book whose main file
 * the bank holds at `book` (LANGUAGE_12 §7): from now on it composes the whole book with its
 * own bytes in place, reading the main file and the other files from the bank, which only a
 * book transaction of its own records changes (litryn_live_apply_book). Once per session; the same
 * paths again change nothing. No Source change, no history, no Lua. */
litryn_result litryn_live_book_context(litryn_live_session *, const char *book, const char *own);

litryn_result litryn_live_named_style(litryn_live_session *, litryn_live_format_selection,
                                      const char *name, litryn_live_format_info *,
                                      litryn_live_update *, litryn_authored_edit_post_selection *);

/* Applies only to one fully selected current native paragraph. */
typedef struct litryn_live_composition_change
{
    litryn_composition_field field;
    long value; /* In the units of litryn_composition_value_text. */
    bool inherit;
} litryn_live_composition_change;

litryn_result litryn_live_paragraph_composition(litryn_live_session *, litryn_live_format_selection,
                                                litryn_live_composition_change,
                                                litryn_live_format_info *, litryn_live_update *,
                                                litryn_authored_edit_post_selection *);

litryn_result litryn_live_paragraph_style(litryn_live_session *, litryn_live_format_selection,
                                          const char *name, litryn_live_format_info *,
                                          litryn_live_update *,
                                          litryn_authored_edit_post_selection *);
#endif
