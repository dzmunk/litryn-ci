/* The live session's state and the calls its files make into each other: live_session.c owns the
 * session. Its other files apply styles, set typing formats and read objects in text. */
#ifndef LITRYN_LIVE_SESSION_INTERNAL_H
#define LITRYN_LIVE_SESSION_INTERNAL_H

#include "command_manifest.h"
#include "edit_general.h"
#include "library.h"
#include "live_session.h"
#include "native_presentation.h"
#include "native_publication.h"
#include "native_scene.h"
#include "planned_revision.h"
#include "publication_compile.h"
#include "typesetting_harfbuzz.h"

/* A publication the session holds: the one it adopted (`good`) or the one prepared beside it
 * (`candidate`). */
typedef struct snapshot
{
    litryn_live_snapshot info;
    litryn_u64 bank; /* File generation whose placements and faces this scene describes. */
    litryn_native_presentation native;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication *complete;
#endif
    litryn_vector pieces; /* litryn_live_piece behind info.pieces. */
    /* Composed with Lua reached and no grant for it: its calls are needs-trust stand-ins
     * (LANGUAGE §9), so no output (facts, preflight, proof) is made from it. */
    bool needs_trust;
} snapshot;

/* A provider of declared faces and the face keys it was made from (live_session.c). */
typedef struct font_set font_set;

/* The release fallback's marks as its last scan left them (litryn_font_catalogue_fallback): for
 * faces `base`, the `font-family` lists, the families named before it and the bank's generation,
 * as of source `revision`. An edit that changes no character any list lacks, made as one splice
 * inside a story's text, moves `revision` on: the scan would mark the same. */
typedef struct faces_held
{
    bool held;
    litryn_u64 revision, bank;
    const litryn_font_opentype *base;
    litryn_vector lists;
    bool *named, *marked; /* One entry a family: before the scan, and after it. */
    bool any;
} faces_held;

/* What the questions asked of the whole document's fonts read (LANGUAGE "Font catalogue",
 * "Maths"): its `font-family` and `math-font` literals (litryn_font_catalogue_literals),
 * whether its own text sets maths or holds Lua, and whether it or a library has code
 * (litryn_font_catalogue_code); of `revision` and the library bank's generation `bank`. */
typedef struct questions_held
{
    bool held;
    litryn_u64 revision, bank;
    bool maths, code;
    litryn_vector literals;
} questions_held;

/* A deletion's text in the source, before the space or the blank bytes that go along were taken
 * into it (litryn_live_space_along, litryn_live_blank_along). `held`: a space that would go along
 * cannot, as a comment stands in it. */
typedef struct litryn_live_space_taken
{
    size_t start, end;
    bool held;
} litryn_live_space_taken;

/* The newest copy: the selection it took, and the length and hash of its text and of its source,
 * by which a paste of it is known. `left`: where the caret stood in `revision` once that selection
 * was deleted, SIZE_MAX before. */
typedef struct litryn_live_copied
{
    litryn_u64 revision; /* 0: none. */
    size_t start, length, left;
    size_t lengths[2];
    litryn_u64 hashes[2];
} litryn_live_copied;

struct litryn_live_session
{
    litryn_allocator caller, allocator;
    litryn_held_text report_names;   /* Its last report's issues' labels. */
    litryn_vector report_diagnostic; /* Its last report's diagnostic, whole. */
    /* The compile report of the preparation or measurement running now, released before it
     * returns: here rather than in its frame, whose budget it would fill (docs/VALIDATION.md
     * "Stack"). */
    litryn_publication_compile_report compile_report;
    snapshot preparing; /* The publication being prepared, held here for the same reason; empty
                         * between preparations. */
    litryn_live_policy policy;
    /* The caller trusts the document's Lua: its graph runs the Lua-valued calls in options
     * (LANGUAGE §9); otherwise such a call is refused as needing trust. The grant is bound to
     * the digest of the Lua reached when it was given (trusted_lua): any other Lua lapses it. */
    bool trusted;
    unsigned char trusted_lua[32];
    /* The digest of the Lua reached at lua_revision with the bank at lua_generation. */
    bool lua_known;
    bool lua_any; /* Any Lua body is reached at all. */
    litryn_u64 lua_revision, lua_generation;
    unsigned char lua[32];
    /* The same over the whole declarations holding that Lua (signatures, `returns:`, inputs):
     * what the values of Lua-valued calls are a function of, with the libraries a build uses. */
    unsigned char lua_declared[32];
    /* Those values, kept across builds and revisions while lua_declared and the uses they were
     * computed with (results_uses) are unchanged (LANGUAGE §9: scripts are deterministic), and
     * read by the compositions; the last build's alone where the policy keeps none. NULL before a
     * trusted build. */
    litryn_publishing_lua_values *results;
    unsigned char results_key[32], results_uses[32];

    litryn_live_state state;
    /* Advanced whenever the authored result is made anew rather than spliced from the one
     * before: the lineage within which a node's locator keeps naming it (visual answers). */
    litryn_u64 authored_lineage;
    /* What the edits since the last publication's revision did, stated to the next one
     * (litryn_document_change), its splices in change_splices. */
    litryn_document_change change;
    litryn_vector change_splices;
    /* The project's files (litryn_library_bank_generation) that publication was made with: a
     * change states only edits of the Source, so files changed since leave it unstated. */
    litryn_u64 change_files;
    /* Where the last edit of the Source ended, at the revision it made: the end `change` leaves
     * unstated when an edit splits or joins paragraphs. */
    size_t edit_end;
    litryn_u64 edit_revision;
    /* The last visual edit's named refusal and its source bytes (litryn_live_edit_refused). */
    litryn_live_edit_refusal refusal;
    bool limited;
    /* Options consumed by the next edit, and its proved repetitions for history. */
    bool taking;
    bool keying;   /* The edit is a key's deletion, Backspace's or Delete's. */
    bool breaking; /* The edit is Enter's. */
    litryn_live_space_taken along;
    litryn_live_copied copied;
    unsigned repeats;
    litryn_live_key_run run;
    bool keep_style;
    bool typing_compact; /* The formats at `typing` are written compact. */
    size_t refusal_start, refusal_length;
    /* What the last visual key selected instead of taking it (litryn_live_edit_selected): the
     * page's selection over a call standing apart and its source bytes. No length for none.
     * The next key over exactly that selection in the same publication takes
     * [taken_start, taken_end), the call with the spacing between it and the caret's text or the
     * objects that take no room before that. The caret goes back to taken_caret. */
    litryn_live_edit_target selected;
    size_t selected_start, selected_length, taken_start, taken_end, taken_caret;
    litryn_authored_edit_affinity taken_affinity;
    /* The formatting the last visual deletion took away with all of its text (EDITING "Inside
     * fixed formatting"): its headers then its closers, `kept_open` bytes of them headers, which
     * stood at byte `kept_at` of revision `kept_revision` (0: none), where its caret stays. The
     * next edit may write them around typed text there when `keep_style`
     * (litryn_live_typing_formats); `kept_written` the bytes its edit has before the typed text and
     * after it while that is applied. */
    litryn_vector kept_style;
    size_t kept_open, kept_at;
    litryn_u64 kept_revision;
    size_t kept_written[2];
    /* The formats chosen for the text the next edit types (litryn_live_typing_formats). */
    const litryn_live_typing_format *typing;
    size_t typing_count;
    /* The trial an edit is planned for, which commits nothing (litryn_live_typed_try). */
    struct litryn_live_typed_trial *trying;
    bool parting; /* The breaks in the text an edit types part paragraphs. */
    /* The current publication's recorded flow outcome, for explanation queries. */
    unsigned flow_outcome;
    size_t flow_failed;
    litryn_document_semantics *composed; /* Evaluated index of the last publication. */
    litryn_u64 composed_revision;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored; /* The main file alone, updated incrementally. */
    litryn_authored_sidecar *sidecar;
    /* What the edits of the last plan checked make of these, for the commit that makes them. */
    litryn_planned_revision *planned;
    /* A document with \\include (LANGUAGE §7): the main file and the files it includes, composed
     * at `book_revision` and bank generation `book_generation` (book_valid), or why not. Everything
     * derived reads document_authored(s); only the incremental update reads s->authored. */
    litryn_library_book book;
    litryn_publishing_report book_report;
    /* An included file's session within its book (litryn_live_book_context): the main file's
     * project path in the bank and this file's own, whole, held in book_paths; both NULL for
     * the main file's session. */
    const char *book_main, *book_own;
    litryn_held_text book_paths;
    litryn_u64 book_revision, book_generation;
    snapshot good, candidate;
    /* The graph font selection built for this preparation, handed to the compile rather than
     * built again: at the occurrences its speculation tries first when font_counted (its
     * request's `counted`), else with no occurrence counts (its `minimum`). */
    litryn_publishing_report font_graph;
    /* The text and numbering chunks of the graph fonts_select built for the last publication made
     * (litryn_publishing_text_chunks, each held), of revision text_chunks_revision (zero: none),
     * from which the next graph derives its own under the edit stated since; text_staged holds
     * the preparing publication's until it is made or fails (litryn_live_text_chunks_settle), when
     * staged is set. */
    litryn_vector text_chunks, text_staged;
    const struct litryn_driver_sequence *page_chunks, *page_staged;
    const litryn_semantic_numbers *semantic_numbers, *semantic_staged; /* Its index's. */
    litryn_u64 text_chunks_revision, text_staged_revision;
    /* The files the last composition's graph found missing or differing from their pins
     * (litryn_publishing_dependency), a picture's that only Lua in text names among them, and the
     * revision it was composed from; 0 when not recorded. */
    litryn_vector composed_missing;
    litryn_u64 composed_missing_revision;
    litryn_u64 composed_missing_generation; /* The file bank's when it was missed. */
    /* The files that composition's graph read (const char *, held in composed_text), a
     * picture's among them, and its revision; 0 when not recorded. */
    litryn_vector composed_reads;
    /* The texts of composed_reads and composed_missing: until the next composition. */
    litryn_held_text composed_text;
    litryn_u64 composed_reads_revision;
    /* What that composition's graph left out to build the rest (litryn_publishing_problem), and
     * its revision; 0 when not recorded (LANGUAGE "Problems and their stand-ins"). */
    litryn_vector composed_problems;
    size_t composed_graph_problems; /* Of composed_problems, the graph's: the rest composition's. */
    litryn_u64 composed_problems_revision;
    /* That composition's issues in text (the report's semantic_issues), for asking without its
     * report; listed while composed_issues_revision is the current revision. */
    litryn_semantic_issue composed_issues[8];
    size_t composed_issue_count;
    litryn_u64 composed_issues_revision;
    /* Shaping's buffers and font facts for every composition (litryn_live_native_policy
     * .shaping); NULL until the first, and where it could not be made. */
    litryn_typesetting_harfbuzz_cache *shaping;
#ifdef LITRYN_TEXT_OPTIMIZER
    /* The plans the last layout of a focused story left, made with `reuse_fonts`. */
    litryn_paragraph_reuse *reuse;
    const litryn_font_opentype *reuse_fonts;

    litryn_publication_retention *retention;
    /* What the last publication's compositions left of its stories; created with plan reuse. */
    litryn_story_store *stories;
    litryn_effect_cache *effects; /* Kept shadows and glows; created with plan reuse. */
#endif
#if LITRYN_NATIVE_RASTER
    /* The exact image inventory, grown as resources are staged (DEVELOPMENT "No artificial limits":
     * no table). */
    litryn_raster_image **resources;
    size_t resource_count, resource_capacity;
    /* While a transaction that grew the inventory is undecided: the array before it. */
    litryn_raster_image **resources_before;
    size_t capacity_before;
#endif
    litryn_authored_edit_post_selection post;
    /* The page of the repeated text last typed in, whose copy keeps the caret (EDITING "Headers
     * and footers on the page"); SIZE_MAX for none. */
    size_t typed_page;
    /* The running command's (litryn_live_before). */
    litryn_authored_edit_post_selection before;
    litryn_library_bank *libraries; /* Project library files, each with its own source. */
    litryn_font_opentype *fonts;    /* The document's faces: its declared ones, else the host's. */

    /* Providers of declared faces, by their digests. Publications hold them, so they stay; as
     * many as the document has used (DEVELOPMENT "No artificial limits": no table). Each lives
     * until the session ends: the story store, reuse_fonts and the story result key compare a
     * set by its address on that basis (DEVELOPMENT "Module map"). */
    font_set *font_sets;
    size_t font_set_count, font_set_capacity;
    /* The faces the release's join (release_fonts) at the last selection: what decides which
     * release fallback families the text needs. */
    const litryn_font_opentype *release_base;
    faces_held faces;
    questions_held questions;
    /* Where the records its publications make take their ids (record_ids.h): one counter for the
     * session, so a record kept by a later publication keeps its id and one made again never
     * takes an id given before. */
    litryn_record_ids record_ids;
    /* Each font set created in this session takes the next identity; 1 is the base fonts'. An
     * identity names one set's exact bytes, so layout reuse may key on it. */
    litryn_u64 font_identities;
    bool book_valid, text_staged_set, font_counted;
#if LITRYN_NATIVE_RASTER
    bool growing;
#endif
    bool faces_kept; /* The last selection took the fallback's marks without the scan. */
    /* Resolved flow occurrences of the last sized revision. Every graph query
     * of that revision uses them, so generated rows match the publication. */
    litryn_u64 flow_revision;
    bool flow_valid;
    bool flow_ready; /* flow_counts came from a ready composition, whatever its revision. */
    bool flow_calls; /* That composition evaluated calls for document semantics. */
    /* flow_count of them, then flow_after_count places of pages written inside paginate text, in
     * flow_capacity (DEVELOPMENT "No artificial limits": no table). */
    unsigned *flow_counts;
    size_t flow_capacity;
    size_t flow_count, flow_after_count;
    litryn_native_page_marks flow_marks; /* And what breaks made of the occurrences. */
    /* And each auto-size frame's text area (litryn_publishing_occurrences.grown), flow_grown_count
     * of them in flow_grown_capacity. */
    int64_t *flow_grown;
    size_t flow_grown_count, flow_grown_capacity;
    /* And where each copy of a use of an artwork holding text written in text stood
     * (litryn_publishing_occurrences.places), flow_place_count of them in flow_place_capacity. */
    litryn_publishing_text_place *flow_places;
    size_t flow_place_count, flow_place_capacity;
    /* And where each object written in text with a wrap stood
     * (litryn_publishing_occurrences.anchor_wraps), flow_wrap_count of them in flow_wrap_capacity.
     */
    litryn_publishing_anchor_wrap *flow_wraps;
    size_t flow_wrap_count, flow_wrap_capacity;
    /* What Lua in text made at revision `pictures_revision` (zero: none kept), as the last complete
     * compile drew it: every graph this revision builds again draws it too (graph_drawing), so
     * facts, proofs and edits read the graph that composed what is shown. */
    litryn_publication_pictures pictures;
    litryn_u64 pictures_revision;
};

/* A visual selection proved against the current frame (litryn_live_selection_get). */
typedef struct native_selection
{
    litryn_evaluated_snapshot view;
    const litryn_native_presentation *owner;
    size_t target;
    litryn_authored_edit_selection source;
    size_t first_target;
    size_t last_target;
    size_t logical;
    size_t logical_length;
    bool cross_target;
    /* paragraph_selection's: all of the paragraph's bytes, objects at its ends included. */
    size_t paragraph_start;
    size_t paragraph_end;
    /* The index that answers for the story's stops, and its first target's number there: the
     * scene's, or with none (`scene` NULL) the story's own. In a scene the story's own keeps its
     * descriptors alone (litryn_native_edit_release_queries). */
    const litryn_native_scene *scene;
    const litryn_native_edit *index;
    size_t index_target;
} native_selection;

/* A story's stops in the view that answers for them (native_selection.index). */
typedef struct litryn_live_stops
{
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    /* The story's targets in that view, in runs each in reading order: its texts and objects from
     * runs[0], its empty paragraphs from runs[1] and its gaps from runs[2] to runs[3]. */
    size_t runs[4];
    litryn_native_edit_stop caret;
} litryn_live_stops;

/* The stops of the story `proved` stands in, `caret` left at none of them. */
litryn_result litryn_live_stops_of(const native_selection *proved, litryn_live_stops *out);
/* With `caret` at the target's anchor. */
litryn_result litryn_live_stops_at(litryn_live_session *, litryn_live_edit_target,
                                   litryn_live_stops *out);
/* The story's next stop in reading order from `from` on `side` (1 after it, -1 before), found in
 * each run's order and never by reading its stops: *found false where the story has none. */
litryn_result litryn_live_stop_beside(const litryn_live_stops *,
                                      const litryn_native_edit_stop *from, int side,
                                      litryn_native_edit_stop *out, bool *found);

/* The content the source position `at` stands in: the innermost body there, else the root's. */
litryn_result litryn_live_content_at(const litryn_live_session *, size_t at,
                                     litryn_authored_handle *out);

/* The objects standing free (`anchor: free`, and margin notes) written in [from, to), or right
 * round `at` with only blank bytes between, in source order: litryn_authored_origin appended to
 * `out`, which this makes. They take no room, so that a key passes by them (EDITING "Objects
 * standing free"). */
litryn_result litryn_live_free_within(litryn_live_session *, litryn_source_id, size_t from,
                                      size_t to, litryn_vector *out);
litryn_result litryn_live_free_round(litryn_live_session *, litryn_source_id, size_t at,
                                     litryn_vector *out);
/* How many of them lie in [from, to). */
litryn_result litryn_live_free_count(litryn_live_session *, const native_selection *, size_t from,
                                     size_t to, size_t *out);
/* Whether the range holds such objects and nothing else of its text: the braces of scopes beside
 * them only. */
litryn_result litryn_live_free_alone(litryn_live_session *, const native_selection *range,
                                     bool *out);

/* A deleted selection with the space beside it that goes along (EDITING "The space beside a
 * deletion"): the target's end on that side moves past it. The session's `along` tells what was
 * selected from that space. */
litryn_result litryn_live_space_along(litryn_live_session *, litryn_live_edit_target *);

/* A deletion's range with the blank bytes it leaves of a format where they show nothing: all of the
 * format's text then, with which the format goes (EDITING "Inside fixed formatting"). With `parts`,
 * Enter's, each side of it is a paragraph of its own. *widened, whether there are any. */
litryn_result litryn_live_blank_along(litryn_live_session *, bool parts, native_selection *deleted,
                                      bool *widened);

/* The caret `post` after a deletion's `edits`, where the text before it ends: past a space there of
 * which they leave what stands in other formats, which still shows. */
litryn_result litryn_live_space_passed(const litryn_live_session *, const native_selection *deleted,
                                       const litryn_source_edit *edits, size_t count,
                                       litryn_authored_edit_post_selection *post);

/* The first and last target a selection takes something of, not those one of its ends only touches;
 * whether it takes all of the two, but for a space that others beside them show as well. */
bool litryn_live_texts_taken(const litryn_live_session *, const native_selection *, size_t *first,
                             size_t *last);
/* Whether the object at `logical` takes no room in its line, one standing free or in a margin:
 * alone in its paragraph it has no line, and no stop. */
bool litryn_live_stands_apart(const native_selection *, size_t logical);
/* Whether `paragraph` shows more than what a selection takes of it: text, the page's own too (a
 * caption's number) and a problem's bytes, or an object in its line. */
bool litryn_live_shows_more(const native_selection *, size_t paragraph);

/* The caret after `edits`, a deletion taking a paragraph or a block whole, at the stop beside the
 * caret `id` on `side` (-1 before, 1 after): *found is false where its story has none. */
litryn_result litryn_live_landing_beside(litryn_live_session *s, litryn_live_edit_target id,
                                         int side, const litryn_source_edit *edits, size_t count,
                                         litryn_authored_edit_post_selection *post, bool *found);

/* The caret after the deletion of the selection `id` by `edits`, whose plan puts it at a place of
 * the source: where the texts it is of are all deleted and nothing beside them reaches that place
 * (a formula, an object or a field with others between, a format's closer), it goes to the stop
 * beside the selection in its own paragraph, the one before it first; where that paragraph shows
 * nothing more, to the nearest in its story or note. */
litryn_result litryn_live_landing_kept(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved,
                                       const litryn_source_edit *edits, size_t count,
                                       litryn_authored_edit_post_selection *post);

/* A repeated key can use a preceding stop only in the same current story. */
bool litryn_live_previous_stop(litryn_live_session *s, litryn_live_edit_target *id,
                               native_selection *selection);

/* Widens a join's reach on each side to the outermost line ending of the blank bytes there: an
 * object's edge stop stands inside the blank line beside it, and the join takes all of it. Spaces
 * and tabs at either text's edge stay (EDITING "Joins"). */
litryn_result litryn_live_ends_reach(litryn_live_session *s, size_t *start, size_t *end);

/* The bytes between the caret and the text beside it that Backspace (`backward`) or Delete at its
 * own text's edge joins to: *from and *to, *found false where none stands there. */
litryn_result litryn_live_joined_texts(litryn_live_session *s, const native_selection *proved,
                                       bool backward, size_t *from, size_t *to, bool *found);

/* Whether the space a join keeps stands between two commands' braces, which the edit writes round
 * it (litryn_general_edit_shown). */
bool litryn_live_space_between(const litryn_general_seam *seam);

/* The reach of a join over the white space round [*from, *to), up to the texts either side: all of
 * it but the space that stays there, *seam, by Delete where `forward`. *joins, whether the two are
 * two paragraphs; else both ends stay as they are. */
litryn_result litryn_live_join_reach(const litryn_live_session *s, bool forward, size_t *from,
                                     size_t *to, litryn_general_seam *seam, bool *joins);

/* The same with the objects `free` standing free between the two texts, in order: the reach is the
 * paragraphs' break alone, and the objects and the spaces beside them stay as written. *alone is
 * false, and both ends as they are, where more parts the two or where the line an object has to
 * itself would leave a space no one typed: then all but the objects goes. */
litryn_result litryn_live_join_beside_free(const litryn_live_session *s, bool forward,
                                           const litryn_vector *free, size_t *from, size_t *to,
                                           litryn_general_seam *seam, bool *alone);

/* The caret *post after a key's join that its `edits` make: at the text it stood beside, the space
 * that stays on its other side. */
void litryn_live_seam_caret(const litryn_general_seam *seam, const litryn_vector *edits,
                            litryn_authored_edit_post_selection *post);

/* Backspace or Delete at a caret whose text has no stop beside it (beside an inline object, a
 * field, a note's mark, a paragraph's edge): the range from the caret to the nearest stop before
 * it (after it) in its story's reading order whose range holds source bytes, in whatever text or
 * object that stands. *found is false where there is none. Between two paragraphs it is their
 * join's reach, *joins where no two stops bound that or something between them stays, *seam. */
litryn_result litryn_live_adjacent_target(litryn_live_session *s, litryn_live_edit_target id,
                                          bool forward, litryn_live_edit_target *out,
                                          native_selection *ranged, bool *found, bool *joins,
                                          litryn_general_seam *seam);

/* Whether a selection in one Text shows `text` already. */
bool litryn_live_selection_shows(const native_selection *proved, const void *text, size_t length);

/* Whether a space written first in the text typed in place of `proved`, or last, would show nothing
 * for what stands beside it (litryn_general_edit_shown). */
litryn_result litryn_live_spaces_hidden(const litryn_live_session *, const native_selection *proved,
                                        bool hides[2]);

/* What stands beside the edit of `proved` shows as it did once `edits` (a list of
 * litryn_source_edit, in order) are made, which are changed for it, `post` moved with them: a
 * hyphen beside a soft one (litryn_general_edit_hyphens), and beside a key's deletion or a
 * selection Enter breaks at each space, written `\\space` where it would no longer show. */
litryn_result litryn_live_beside_kept(litryn_live_session *, const native_selection *proved,
                                      litryn_vector *edits,
                                      litryn_authored_edit_post_selection *post);

/* Keeps what a copy of `copied` took, its text or its `source`. */
void litryn_live_copied_keep(litryn_live_session *, const native_selection *copied, bool source,
                             const void *bytes, size_t length);

/* The selection of the command begun was deleted from `revision`: if the newest copy took it, a
 * paste of that is known at the caret the deletion left. */
void litryn_live_copied_deleted(litryn_live_session *, litryn_u64 revision);

/* Whether the caret stands at an object in a line, or one is beside it there on the key's side. */
bool litryn_live_object_beside(const native_selection *caret, bool forward);

/* Whether only spaces and line endings stand in the source's [at, end), read no further than the
 * first other byte. */
litryn_result litryn_live_blank_source(const litryn_live_session *, size_t at, size_t end,
                                       bool *out);

/* An insertion that is an empty body's first text, written on a line of its own there
 * (litryn_general_edit_vacant): *buffer, `*size` bytes of the session's, holds it when it is, what
 * was given `*lead` bytes in. `story`: at an empty text's caret line, which shapes that take no
 * room may stand before. */
litryn_result litryn_live_first_text(litryn_live_session *, bool story, litryn_source_edit *,
                                     litryn_authored_edit_post_selection *, unsigned char **buffer,
                                     size_t *size, size_t *lead);

/* Extends a key's one planned edit through as many of the `repeats` more of it, held down, as are
 * proved now: Enter's then writes from `bytes`, an empty vector. */
litryn_result litryn_live_extend_key(litryn_live_session *, litryn_live_edit_target,
                                     const native_selection *, litryn_live_edit_action,
                                     unsigned repeats, litryn_source_edit *,
                                     litryn_authored_edit_post_selection *, litryn_vector *bytes);

/* The source byte logical byte `logical` of paragraph `q` is written at, for an object written
 * before it: the start of the first text or object at or after it in its paragraph, else false. A
 * byte inside a text is its own when the text is spelled byte for byte. */
static inline bool free_source(const litryn_evaluated_snapshot *v, const litryn_text_paragraph *q,
                               size_t logical, size_t source_length, size_t *out)
{
    litryn_text_cursor chunk = {0};
    for (size_t i = q->first_mapping; i < q->first_mapping + q->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&v->records, &chunk, i);
        if ((m.role != LITRYN_TEXT_ITEM_TEXT && m.role != LITRYN_TEXT_ITEM_OBJECT) ||
            !m.logical_length || m.logical_start + m.logical_length <= logical)
        {
            continue;
        }
        if (!litryn_authored_handle_is_valid(m.text) || m.origin.source_entry ||
            m.origin.start > source_length || m.origin.length > source_length - m.origin.start)
        {
            return false; /* Generated, or another file's. */
        }
        if (logical <= m.logical_start)
        {
            *out = m.origin.start;
            return true;
        }
        if (m.role != LITRYN_TEXT_ITEM_TEXT || m.logical_length != m.origin.length)
        {
            return false;
        }
        *out = m.origin.start + (logical - m.logical_start);
        return true;
    }
    return false;
}

/* What an edit's selection stands on at a target: its text, its blank line's marker, or a gap. */
static inline litryn_authored_edit_post_kind
litryn_live_target_post_kind(const litryn_forward_targets *targets, size_t target)
{
    const litryn_forward_target_kind kind = litryn_forward_target_at(targets, NULL, target).kind;
    return kind == LITRYN_FORWARD_TARGET_BLANKLINE ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
           : kind == LITRYN_FORWARD_TARGET_GAP || kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
               ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
               : LITRYN_AUTHORED_EDIT_POST_TEXT;
}

static inline const litryn_authored_result *document_authored(const litryn_live_session *s)
{
    return s->book.authored ? s->book.authored : s->authored;
}

static inline litryn_result association(const litryn_live_session *s, litryn_u64 epoch,
                                        litryn_u64 revision)
{
    if (!s || !epoch || epoch != s->state.epoch)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return revision == s->state.revision ? LITRYN_OK : LITRYN_ERROR_REVISION_MISMATCH;
}

static inline const litryn_native_scene *snapshot_scene(const snapshot *p)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return litryn_native_publication_scene(p->complete);
#else
    (void)p;
    return NULL;
#endif
}

/* The graph of the current source, drawing what this revision's complete compile drew. */
litryn_result litryn_live_graph_build(litryn_live_session *s, litryn_source_id id,
                                      litryn_publishing_report *out);
/* A retained story grants nothing until it is made current from the current source. */
litryn_result litryn_live_story_current(litryn_live_session *s, size_t story);
/* The story a presentation of the current page shows, with nothing selected in it. */
litryn_result litryn_live_story_selection(const litryn_live_session *s,
                                          const litryn_native_presentation *owner,
                                          native_selection *out);
/* The session's source and what is read from it at its revision. */
litryn_revision litryn_live_revision_now(const litryn_live_session *s);
/* Whether the bytes `edits` would make parse with no more problems than the current revision's, and
 * the field they write takes them (litryn_live_paragraph_fields.admits; NULL: none). */
litryn_result litryn_live_planned_admits(litryn_live_session *s,
                                         const litryn_live_paragraph_fields *fields,
                                         const litryn_source_edit *edits, size_t count,
                                         bool *out_admitted);
/* Shared read-only proof for literal and formatting intentions. No planner may accept private
 * source endpoints before this complete current-frame check. */
litryn_result litryn_live_selection_get(litryn_live_session *s, litryn_live_edit_target id,
                                        native_selection *out);
/* Accumulate the authored update once for all readers of the next publication. */
void litryn_live_change_follow(litryn_live_session *, const litryn_text_transition *,
                               const litryn_authored_update_measurement *);
/* Change since the held publication. Its lists belong to the session. */
litryn_document_change litryn_live_change_at(const litryn_live_session *, litryn_u64 revision,
                                             litryn_u64 files);
/* Where the change's last splice ends now. */
size_t litryn_live_change_end(const litryn_live_session *);
/* The graph's text chunks the session holds and stages (app/live_session_chunks.c), let go. */
void litryn_live_text_chunks_drop(litryn_live_session *s);
/* Stages the text chunks of `graph`, a ready graph of revision `revision` (else NULL: none), for
 * the next graph to derive its own from once the publication is made; *made the text items `graph`
 * made. */
litryn_result litryn_live_text_chunks_stage(litryn_live_session *s, const litryn_publishing *graph,
                                            litryn_u64 revision, size_t *made);
/* The staged text chunks replace the held ones when the publication was `made`, else go. */
void litryn_live_text_chunks_settle(litryn_live_session *s, bool made);
/* The held graph chunks when the same change also covers them. */
litryn_publishing_derivation litryn_live_text_derivation(const litryn_live_session *,
                                                         const litryn_document_change *);
/* The evaluated context text typed at a caret has: its Text's, else its paragraph's. */
litryn_result litryn_live_caret_context(const native_selection *caret, size_t *out);
/* The Content of the source a caret's text stands in. */
litryn_result litryn_live_caret_content(const litryn_live_session *, const native_selection *caret,
                                        litryn_authored_handle *out);
/* Whether text in `values` shows the mark of `kind`. */
bool litryn_live_mark_shown(const litryn_typography_values *values,
                            litryn_authored_wrapper_kind kind);
/* Whether text typed at the caret takes what a deletion just took away there
 * (litryn_live_typing_formats). */
bool litryn_live_kept_applies(const litryn_live_session *, const native_selection *caret);
/* `edits`, which type or paste `text` at `caret` and leave the caret after it at `post`, made with
 * the formats chosen there (litryn_live_typing_formats), `post` then moved with the text; as they
 * stand where there are none, or the text takes none. An edit of anything else is only made.
 * `rewritten`: they are the general edit's, which are read before they are committed. */
litryn_result litryn_live_typed_apply(litryn_live_session *, litryn_live_edit_target id,
                                      const native_selection *caret, const void *text,
                                      size_t length, const litryn_source_edit *edits, size_t count,
                                      bool rewritten, litryn_authored_edit_post_selection *post,
                                      litryn_live_update *out);
/* Typed text `edit` at the caret a kept style's deletion left, its caret unmoved: rewritten into
 * *buffer (the caller's to free) with the style's headers before and closers after it, the caret
 * after the text inside them. *buffer stays NULL where no style applies. */
litryn_result litryn_live_kept_write(litryn_live_session *, bool keep, litryn_u64 revision,
                                     litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     unsigned char **buffer, size_t *buffer_size);
/* The formats that go with a deletion `edit` of the text `selection` are kept for text typed at the
 * caret it leaves, a link's not; called before the deletion is applied, while its bytes stand.
 * litryn_live_kept_made then says whether it was. */
litryn_result litryn_live_kept_record(litryn_live_session *, litryn_authored_edit_selection,
                                      const litryn_source_edit *edit);
void litryn_live_kept_made(litryn_live_session *, bool made);
size_t litryn_live_selection_paragraph(const native_selection *proof, size_t target);

/* The paragraphs a selection takes (EDITING "Properties over a selection"), by which every command
 * over them and every reading of them goes: from `first` to `last`, each the
 * litryn_live_paragraphs_taken_next of the one before. */
typedef struct litryn_live_paragraphs_taken
{
    const litryn_evaluated_snapshot *view;
    size_t first, last;
    bool notes; /* It starts in a note's text; else none of them is a note's. */
    litryn_text_cursor placed;
    litryn_typography_cursor contexts;
} litryn_live_paragraphs_taken;

/* Those of `proof`, which they read: LITRYN_ERROR_INVALID_ARGUMENT where one of its ends stands in
 * no paragraph. */
litryn_result litryn_live_paragraphs_taken_get(const native_selection *proof,
                                               litryn_live_paragraphs_taken *out);
size_t litryn_live_paragraphs_taken_next(litryn_live_paragraphs_taken *, size_t paragraph);
/* Whether a paragraph is a note's text, the cursors where the last one was read. */
bool litryn_live_paragraph_noted(const litryn_evaluated_snapshot *, litryn_text_cursor *placed,
                                 litryn_typography_cursor *contexts, size_t paragraph);
/* The source bytes [*from, *to) a typed edit over `proved` replaces, given its own: *own when both
 * its ends stand in this file's text, objects or empty lines. */
litryn_result litryn_live_edit_range(litryn_live_session *, const native_selection *proved,
                                     size_t *from, size_t *to, bool *own);

/* Whether the source position `at` stands in the body of a command that `takes: inline`, which
 * holds no second paragraph. */
litryn_result litryn_live_inline_body(litryn_live_session *, size_t at, bool *inline_body);
/* Whether `call` is one of a declared command that returns no blocks: what that makes is a part of
 * the line its call stands in. */
litryn_result litryn_live_call_in_line(litryn_live_session *, litryn_authored_handle call,
                                       bool *in_line);
/* Out of the calls that the words at one end of a paragraph of `story` are given to: *at, the
 * source byte where its text starts or, `after`, ends, becomes the start or end of the outermost
 * declared command round it that returns inline text, whose call is a part of the line it stands
 * in. A command that is given more paragraphs than this one, or returns blocks, keeps its words.
 * *content, the Content they are changed in, becomes the one the text at *at is changed in. */
litryn_result litryn_live_words_round(litryn_live_session *, litryn_source_id,
                                      litryn_authored_handle story, bool after, size_t *at,
                                      litryn_authored_handle *content);
/* The source ranges of the document's call `call` and of what stands between its body's braces;
 * *out_own false, and neither set, for one of another file or without a body written so. */
litryn_result litryn_live_call_extent(const litryn_live_session *, litryn_source_id,
                                      litryn_authored_handle call, size_t whole[2], size_t body[2],
                                      bool *out_own);
/* Whether `scope`, one round the paragraph `index`, holds anything else: a paragraph itself or in a
 * block there, or a block that makes none (contents with nothing to list); with `cell`, another
 * paragraph of the same table cell. A list item's generated marker, which hangs in its first
 * paragraph's indent and places nothing of its own, is none, nor is a note's text. The scope a
 * text's own style makes (`text-style:`) is the text's, however little it holds. */
litryn_result litryn_live_scope_shared(const litryn_live_session *, litryn_source_id,
                                       const litryn_evaluated_snapshot *, size_t index,
                                       size_t scope, bool cell, bool *out);
/* The scope `*scope` as written: a bare cell's paragraph stands in its row's. */
litryn_result litryn_live_written_scope(litryn_live_session *s,
                                        const litryn_evaluated_snapshot *view, size_t *scope);

/* The scope a paragraph stands in as written, and whether what is changed in that paragraph is
 * written there. */
typedef struct litryn_live_own_scope
{
    size_t scope;                   /* Zero where it stands in none but its text's. */
    litryn_authored_core_form core; /* Its command; none for a scope a script made. */
    /* Whether changes are written on it, a bare cell's on the new \\cell round it: it holds
     * nothing else (litryn_live_scope_shared), and is no note, whose paragraphs take theirs in its
     * body. */
    bool own;
} litryn_live_own_scope;

litryn_result litryn_live_own_scope_get(litryn_live_session *s, const native_selection *proof,
                                        size_t index, litryn_live_own_scope *out);
/* A source position's stop with an affinity on the publication's edit index, found through its
 * page (PUBLISHING "Pending pages"): the text its display holds gives its logical
 * position, the display's composition the lines holding it, each line's flow its page and display
 * line, and that line's cells alone its stop, so a reveal reads the logarithms of the text, its
 * lines and its pages, and the cells of one line. A place no written mapping holds (an empty
 * paragraph's, a blank line's, a gap's) is found among the cells of the pages from that of the
 * nearest placed position before it to that of the one after it (in a story with no text, its
 * first page). *matches counts the stops matched (the last in *stop, global); *pending the story
 * page of a line holding it that is left pending, else, when no stop matched, the first pending
 * page searched for a place no mapping holds, SIZE_MAX for none; *walked adds the records read
 * and *searched the pages whose cells were searched.
 * *known is false where a display holds no text (the control without plan stores, whose
 * itemization dies with its realization): every stop is read instead. */
litryn_result litryn_live_stop_by_source(litryn_live_session *s, size_t position,
                                         litryn_authored_edit_affinity affinity, size_t *stop,
                                         size_t *pending, size_t *matches, bool *known,
                                         size_t *walked, size_t *searched);
/* Every stop of the publication's edit index read for the positions' (the reveal's control):
 * how many stops each matches, and the last one matched. */
litryn_result litryn_live_stops_by_walk(litryn_live_session *s, const litryn_native_scene *scene,
                                        const litryn_native_edit *interaction,
                                        const litryn_native_edit_view *view,
                                        const size_t positions[2],
                                        const litryn_authored_edit_affinity affinities[2],
                                        size_t matches[2], size_t stops[2]);

#endif
