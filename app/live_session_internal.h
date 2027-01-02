/* The live session's state and the calls its files make into each other: live_session.c owns the
 * session. Its other files apply styles, set typing formats and read objects in text. */
#ifndef LITRYN_LIVE_SESSION_INTERNAL_H
#define LITRYN_LIVE_SESSION_INTERNAL_H

#include "command_manifest.h"
#include "document_problems.h"
#include "edit_general.h"
#include "font_catalogue.h"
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
    size_t story; /* A focused story's occurrence in its publication graph, SIZE_MAX for a scene. */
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

/* A deletion's text in the source, before the space or the blank bytes that go along were taken
 * into it (litryn_live_space_along, litryn_live_blank_along). */
typedef struct litryn_live_space_taken
{
    size_t start, end;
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

/* The formatting an edit left its caret for the text typed next there (EDITING "Formats an edit
 * leaves"): its headers, the outermost first, `open` bytes, then its closers. */
typedef struct litryn_live_kept
{
    litryn_vector style;
    size_t open;         /* 0 for none. */
    litryn_u64 revision; /* The one that edit made. */
} litryn_live_kept;

/* The call standing apart that a key selected instead of taking it (litryn_live_edit_selected): the
 * page's selection over it, zero for an object the page cannot show selected, and the source bytes
 * shown so. The next key over exactly that selection in the same publication takes the call
 * [call, end) as the first, `backward` or not, would have at its caret `from`. */
typedef struct litryn_live_chosen
{
    litryn_live_edit_target page;
    size_t start, length;
    size_t call, end;
    litryn_live_edit_target from;
    bool backward;
} litryn_live_chosen;

/* Borrowed by one visual edit until its transaction has been prepared.
 * Each additional insertion closes the preceding Undo step. A deletion
 * can extend only the one range. */
typedef struct litryn_live_input_steps
{
    const litryn_live_input *offer;
    litryn_live_input_result result;
    litryn_vector spelling;
    size_t start, erased;
    size_t cuts[LITRYN_LIVE_MAX_REPEATS];
} litryn_live_input_steps;

struct litryn_live_session
{
    litryn_allocator caller, allocator;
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
    bool lua_known;
    bool lua_any; /* Any Lua body is reached at all. */
    bool graph_trusted;
    bool book_valid, font_counted;
    bool unset;      /* The last composition's (litryn_publication_compile_report.unset). */
    bool faces_kept; /* The last selection took the fallback's marks without the scan. */
    unsigned char trusted_lua[32];
    /* The digest of the Lua reached at lua_revision with the bank at lua_generation. */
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
    /* A visual edit borrows its ordered inputs only during the call. */
    litryn_live_input_steps *inputs;
    bool taking;
    bool keying;         /* The edit is a key's deletion, Backspace's or Delete's. */
    bool breaking;       /* The edit is Enter's. */
    bool typing_compact; /* The formats at `typing` are written compact. */
    bool parting;        /* The breaks in the text an edit types part paragraphs. */
    litryn_live_space_taken along;
    litryn_live_copied copied;
    size_t refusal_start, refusal_length;
    litryn_live_chosen chosen; /* By the last visual key. No length for none. */
    /* What the last visual edit that left its caret formatting left it, and what the one being made
     * leaves. The next edit writes it round typed text where `keep` is that edit's revision
     * (litryn_live_typing_formats); `kept_written` the bytes its edit has before the typed text and
     * after it while that is applied. */
    litryn_live_kept kept, keeping;
    litryn_u64 keep;
    size_t kept_written[2];
    /* The formats chosen for the text the next edit types (litryn_live_typing_formats). */
    const litryn_live_typing_format *typing;
    size_t typing_count;
    /* The trial an edit is planned for, which commits nothing (litryn_live_typed_try). */
    struct litryn_live_typed_trial *trying;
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
     * derived reads document_authored(s); only the incremental update, and what is asked of the
     * file alone (litryn_live_authored_alone), read s->authored. */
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
    /* The semantic numbers of the last ready publication. A speculative
     * graph cannot replace these until its publication is complete. */
    const litryn_semantic_numbers *semantic_numbers;
    litryn_u64 semantic_revision;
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
    /* The parts of litryn_live_problems (litryn_document_problem): what the syntax and the lowering
     * of `authored` locate, followed through the edits (litryn_problems_follow) while
     * written_known; what the last complete composition told, publication problems_publication (0
     * for none), and what refused the last preparation, moved with the edits; and both together
     * while told_known, the told_made-th such list. */
    litryn_vector written_problems, composed_problems, told_problems;
    litryn_u64 told_made;
    bool written_known, told_known;
    litryn_u64 problems_publication;
    /* Where that publication's texts stand as they are written for a problem
     * (litryn_authored_origin), in order, once composed_written_known. */
    litryn_vector composed_written;
    bool composed_written_known;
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
    litryn_library_bank *libraries;         /* Project library files, each with its own source. */
    litryn_library_addition *planned_image; /* Only a trial of the planned source sees it. */
    litryn_font_opentype *fonts; /* The document's faces: its declared ones, else the host's. */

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
    /* Where the records its publications make take their ids (record_ids.h): one counter for the
     * session, so a record kept by a later publication keeps its id and one made again never
     * takes an id given before. */
    litryn_record_ids record_ids;
    /* Each font set created in this session takes the next identity; 1 is the base fonts'. An
     * identity names one set's exact bytes, so layout reuse may key on it. */
    litryn_u64 font_identities;
    /* Resolved flow occurrences of the last sized revision. A graph made again at that revision
     * (graph_make) uses them, so generated rows match the publication. */
    litryn_u64 flow_revision;
    /* The current publication's recorded flow outcome, for explanation queries. */
    size_t flow_failed;
    unsigned flow_outcome;
#if LITRYN_NATIVE_RASTER
    bool growing;
#endif
    bool flow_valid;
    bool flow_ready; /* flow_counts came from a ready composition, whatever its revision. */
    bool flow_drew;  /* Calls of that composition's text drew pictures. */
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
    /* Questions and edits borrow the graph of the current revision, files
     * and trust only. After an edit it can supply the next graph, using its
     * own held reading. Its old association is never followed. */
    litryn_publishing *graph;
    litryn_u64 graph_revision;
};

/* Follows what the syntax and the lowering locate from `authored` to `now`, what `t` made of it
 * (litryn_revision_update); and moves what the last composition told with `t`. What cannot be
 * followed is read again when it is asked for (live_session_composed.c). */
void litryn_live_written_follow(litryn_live_session *, const litryn_authored_result *now,
                                const litryn_text_transition *t);
void litryn_live_composed_move(litryn_live_session *, const litryn_text_transition *t);
/* Lets go of what the last composition told, before the next. */
void litryn_live_composed_drop(litryn_live_session *);
/* Keeps the files that a composition of `revision` read and the problems it told, which its
 * publication, `publication`, holds the words of. */
litryn_result litryn_live_record_composition(litryn_live_session *,
                                             const litryn_publication_compiled *,
                                             const litryn_publication_compile_report *,
                                             litryn_u64 revision, litryn_u64 publication);
/* Keeps what refused a preparation, by its report, or, for NULL, that nothing did, in place of what
 * refused the one before. */
litryn_result litryn_live_record_refusal(litryn_live_session *, const litryn_live_report *);

/* A visual selection proved against the current frame (litryn_live_selection_get). */
typedef struct native_selection
{
    litryn_evaluated_snapshot view;
    const litryn_native_presentation *owner;
    size_t story; /* The visual target's story occurrence, SIZE_MAX without a visual target. */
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
    size_t first, end; /* The story's targets in that view, in reading order. */
    litryn_native_edit_stop caret;
} litryn_live_stops;

/* The stops of the story `proved` stands in, `caret` left at none of them. */
litryn_result litryn_live_stops_of(const native_selection *proved, litryn_live_stops *out);
/* With `caret` at the target's anchor. */
litryn_result litryn_live_stops_at(litryn_live_session *, litryn_live_edit_target,
                                   litryn_live_stops *out);
/* The story's next stop in reading order from `from` on `side` (1 after it, -1 before), found
 * without reading its stops: *found false where the story has none. */
litryn_result litryn_live_stop_beside(const litryn_live_stops *,
                                      const litryn_native_edit_stop *from, int side,
                                      litryn_native_edit_stop *out, bool *found);

/* The objects standing free (`anchor: free`, and margin notes) written in [from, to), or right
 * round `at` with only blank bytes between, in source order: litryn_authored_origin appended to
 * `out`, which this makes. They take no room, so that a key passes by them (EDITING "Objects
 * standing free"). */
litryn_result litryn_live_free_within(litryn_live_session *, size_t from, size_t to,
                                      litryn_vector *out);
litryn_result litryn_live_free_round(litryn_live_session *, litryn_source_id, size_t at,
                                     litryn_vector *out);
/* Whether the range holds such objects and nothing else of its text: the braces of scopes beside
 * them only. */
litryn_result litryn_live_free_alone(litryn_live_session *, const native_selection *range,
                                     bool *out);

/* A selection's ends at displayed maths, or at another block among a paragraph's lines, moved to
 * the text beside it: what parts the two shows nothing and stays. With nothing `typed`, all of that
 * text goes with it, as a paragraph does. */
litryn_result litryn_live_ends_in_text(litryn_live_session *, bool typed,
                                       litryn_live_edit_target *);

/* A deleted selection, or a key's range, with the space beside it that goes along (EDITING "The
 * space beside a deletion"): the target's end on that side moves past it. The session's `along`
 * tells what was selected from that space. */
litryn_result litryn_live_space_along(litryn_live_session *, litryn_live_edit_target *);

/* A deletion's range with the blank bytes it leaves of a format where they show nothing: all of the
 * format's text then, with which the format goes (EDITING "Inside fixed formatting"). With `parts`,
 * Enter's, each side of it is a paragraph of its own. */
litryn_result litryn_live_blank_along(litryn_live_session *, bool parts, native_selection *);

/* Whether blank bytes that are all the deletion leaves of the text of a command's call show a
 * space: that of the call starting at `call`, which stands in a line, or of one in it. */
litryn_result litryn_live_call_blank(const litryn_live_session *, const native_selection *,
                                     size_t call, bool *out);

/* The caret `post` after a deletion's `edits`, where the text before it ends: past a space there of
 * which they leave what stands in other formats, which still shows. */
litryn_result litryn_live_space_passed(const litryn_live_session *, const native_selection *,
                                       const litryn_source_edit *edits, size_t count,
                                       litryn_authored_edit_post_selection *post);

/* The first and last target a selection takes something of, not those one of its ends only touches,
 * an empty paragraph's line at an end among them; whether it takes all of the two, but for a space
 * that others beside them show as well. */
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

/* Whether the space a join keeps stands between two commands' braces, which the edit writes round
 * it (litryn_general_edit_shown). */
bool litryn_live_space_between(const litryn_general_seam *seam);

/* The reach of the join of two paragraphs whose texts [*from, *to) parts, by Delete where
 * `forward`, past the objects `free` standing free between them, in order: the paragraphs' break
 * alone, but for the space that stays there, *seam, and the objects and the spaces beside them stay
 * as written. *alone is false where more parts the two or where the line an object has to itself
 * would leave a space no one typed: then all but the objects goes. */
litryn_result litryn_live_join(const litryn_live_session *s, bool forward,
                               const litryn_vector *free, size_t *from, size_t *to,
                               litryn_general_seam *seam, bool *alone);

/* The caret *post after a key's join that its `edits` make: at the text it stood beside, the space
 * that stays on its other side. */
void litryn_live_seam_caret(const litryn_general_seam *seam, const litryn_vector *edits,
                            litryn_authored_edit_post_selection *post);

/* `range`, the caret of a key that joins its paragraph to the one before it (`backward`) or after
 * it, as the page shows what parts them: from the end of the one's text to the start of the
 * other's. */
void litryn_live_shown_between(native_selection *range, bool backward);

/* Whether a selection in one Text shows `text` already. */
bool litryn_live_selection_shows(const native_selection *proved, const void *text, size_t length);

/* Whether spaces at the ends of the typed text need explicit spelling. When a word starts
 * after explicit spaces that can start with one ordinary one, extend the edit back over them and
 * put the word with those spaces in `word` (otherwise empty). */
litryn_result litryn_live_spaces_typed(const litryn_live_session *, const native_selection *proved,
                                       const unsigned char *text, size_t length, size_t *from,
                                       bool hides[2], litryn_vector *word);

/* Keep the ordinary space on either side of a break visible at the edge of its line. */
litryn_result litryn_live_break_spaces(litryn_live_session *, const native_selection *, bool before,
                                       bool after, litryn_vector *edits,
                                       litryn_authored_edit_post_selection *post);

/* What stands beside the edit of `proved` shows as it did once `edits` (a list of
 * litryn_source_edit, in order) are made, which are changed for it, `post` moved with them: a
 * hyphen beside a soft one (litryn_general_edit_hyphens), and beside a key's deletion or a
 * selection Enter breaks at each space, written `\\space` where it would no longer show. */
litryn_result litryn_live_beside_kept(litryn_live_session *, const native_selection *proved,
                                      litryn_vector *edits,
                                      litryn_authored_edit_post_selection *post);

/* What came of planning it. */
typedef struct litryn_live_put_outcome
{
    bool read;        /* It stands alone as source: its braces and quotes are paired. */
    bool fits;        /* The text takes it. */
    unsigned problem; /* What it would be there, in the innermost body that might hold it, where it
                       * may not stand: a problem's code, zero where none names it. */
} litryn_live_put_outcome;

/* Source the editor spelled itself put at a selection: in its line as copied source is pasted, or a
 * block on lines of its own in the innermost body that takes it there, with `here` in the innermost
 * that holds blocks or not at all. Where it fits, `edits` of the source as it stands make it (their
 * bytes in `bytes`), which leave *post: in the first text of what it holds, selected, else after
 * its last character, inside what ends with it, or at what follows where no caret stands behind it.
 */
litryn_result litryn_live_put_plan(litryn_live_session *, litryn_live_format_selection,
                                   litryn_live_insert_place, bool here, const void *source,
                                   size_t length, litryn_vector *edits, litryn_vector *bytes,
                                   litryn_authored_edit_post_selection *post,
                                   litryn_live_put_outcome *out);

/* A kind asked at Source's caret on a line with nothing on it, where no paragraph is yet
 * (litryn_general_edit_empty_place): an empty one of that kind is put there, the caret in it, as a
 * command's block is, or refused where it may not stand. *taken false for any other selection, and
 * for body text. */
litryn_result litryn_live_empty_kind(litryn_live_session *, litryn_live_format_selection,
                                     litryn_live_paragraph_kind, unsigned level, bool compact,
                                     bool apply, bool *taken, litryn_live_format_info *,
                                     litryn_live_update *,
                                     litryn_authored_edit_post_selection *post);

/* The selected text in reading order for Code, with a line feed at a line or
 * paragraph ending. Refuses objects and generated words. *whole is true when
 * the selection starts and ends at the outer edges of its paragraphs. */
litryn_result litryn_live_selected_code(const native_selection *, litryn_vector *bytes,
                                        bool *whole);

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

/* What Backspace or Delete at the caret *id reaches in its paragraph where its text has no stop
 * beside it: beside an object, a field, a note's mark, the braces of a command. *found: the nearest
 * cell past it, *id the range over that and *proved that range's. Else, with bytes in
 * proved->source, the space a line ending beside a call shows, *id the caret still. Neither at the
 * paragraph's edge, beside what stands there on lines of its own, nor where something else shows
 * first, as what a command made does. */
litryn_result litryn_live_key_reached(litryn_live_session *, litryn_live_edit_target *id,
                                      bool forward, native_selection *proved, bool *found);
/* Whether the paragraph beside the caret's, whose text ends (`forward`: starts) at the source byte
 * `at`, does so with a call that needs its line to itself (litryn_live_call_lined). */
litryn_result litryn_live_joins_lined(litryn_live_session *, const native_selection *proved,
                                      bool forward, size_t at, bool *out);
/* At the end of a story a bare blank marker can prove further Enter
 * or Backspace inputs at this caret. */
litryn_result litryn_live_marker_inputs(litryn_live_session *, litryn_live_edit_target,
                                        const native_selection *, litryn_source_edit *,
                                        litryn_authored_edit_post_selection *);
litryn_result litryn_live_insert_step(litryn_live_input_steps *, const void *bytes, size_t length);
/* Copied source is a proposal. Each fragment is read without execution,
 * with its plain text available for parts that the destination declines. */
litryn_result litryn_live_paste_source(litryn_live_session *, litryn_live_edit_target,
                                       const void *text, size_t length, const void *source,
                                       size_t source_length, litryn_live_paste *report,
                                       litryn_live_update *);

/* The source byte logical byte `logical` of paragraph `q` is written at, for an object written
 * before it: the start of the first word or object at or after it in its paragraph, else false. A
 * byte inside a text is its own when the text is spelled byte for byte, the space before a word
 * the word's. */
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
        *out = m.origin.start + (logical - m.logical_start) +
               (litryn_text_byte_at(&v->records, &chunk, logical) == ' ');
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

/* The session's book (live_session_book.c): a publication let go, and both, so that no query
 * reaches a result about to go; the graph with what it was made of; and the book composed again
 * where a file of it changed. */
void litryn_live_snapshot_drop(snapshot *);
void litryn_live_snapshots_drop(litryn_live_session *);
void litryn_live_graph_drop(litryn_live_session *);
litryn_result litryn_live_recompose(litryn_live_session *);

/* A build reads only answers of this trust, these Lua declarations
 * and these libraries. The session owns the table between builds. */
void litryn_live_results_drop(litryn_live_session *);
litryn_result litryn_live_graph_with_results(litryn_live_session *, bool trusted,
                                             const litryn_publishing_occurrences *,
                                             const litryn_publishing_pictures *,
                                             const litryn_publishing_derivation *,
                                             litryn_publishing_report *);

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

enum
{
    LITRYN_LIVE_EXACT_SOURCES = 4
};

/* The places of a publication of `request` whose pages are exact as the viewport's are (PUBLISHING
 * "Pending pages"), and how many: the edit's end, the caret's ends (a selection's two, a Find hit's
 * included; not the pages between them), and the text an Undo or a Redo restored, whose caret
 * stands at its last word where its end has no stop. */
size_t litryn_live_exact_sources(const litryn_live_session *,
                                 const litryn_document_request *request,
                                 litryn_native_exact_source out[LITRYN_LIVE_EXACT_SOURCES]);
/* The evaluated context text typed at a caret has: its Text's, else its paragraph's. */
litryn_result litryn_live_caret_context(const native_selection *caret, size_t *out);
/* The Content of the source a caret's text stands in. */
litryn_result litryn_live_caret_content(const litryn_live_session *, const native_selection *caret,
                                        litryn_authored_handle *out);
/* Whether text in `values` shows the mark of `kind`. */
bool litryn_live_mark_shown(const litryn_typography_values *values,
                            litryn_authored_wrapper_kind kind);
/* `edits`, which type or paste `text` at `caret` and leave the caret after it at `post`, made with
 * the formats of litryn_live_typing_formats, `post` then moved with the text; as they stand where
 * there are none, or the text takes none. An edit of anything else is only made. What formatting
 * either leaves its caret is kept. What they leave is read before they are committed. */
litryn_result litryn_live_typed_apply(litryn_live_session *, litryn_live_edit_target id,
                                      const native_selection *caret, const void *text,
                                      size_t length, const litryn_source_edit *edits, size_t count,
                                      litryn_authored_edit_post_selection *post,
                                      litryn_live_update *out);
/* What an edit leaves its caret, read before it is made, while the bytes stand: the inline commands
 * that go with a deletion `edit` of the text `selection`, a link not; or, of an edit that begins a
 * paragraph behind the text at `at`, the formats of that (litryn_general_edit_formats_round), and
 * `within` them those kept, which it wrote round what was typed there. litryn_live_kept_made then
 * says whether it was made. */
litryn_result litryn_live_kept_deleted(litryn_live_session *, litryn_authored_edit_selection,
                                       const litryn_source_edit *edit);
litryn_result litryn_live_kept_past(litryn_live_session *, size_t at, bool within);
void litryn_live_kept_made(litryn_live_session *, bool made);
size_t litryn_live_selection_paragraph(const native_selection *proof, size_t target);
/* Whether `target` shows nothing and is the caret's alone: the line of an empty paragraph or of an
 * empty body, or a gap. */
bool litryn_live_caret_alone(const litryn_forward_targets *, litryn_forward_cursor *,
                             size_t target);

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

/* Whether a selection is the caret on a line of its own, where a paragraph holds nothing: at its
 * marker, or in a body or a cell that shows nothing. */
bool litryn_live_line_alone(const native_selection *);

/* Those of `proof`, which they read: LITRYN_ERROR_INVALID_ARGUMENT where one of its ends stands in
 * no paragraph. */
/* An element that stands across its column by an `align` of its own (LANGUAGE "Where a table,
 * figure or equation stands"), as a selection takes it: its call, null for none, its last
 * paragraph, and whether it is an equation whose number stands at the end of its line. */
typedef struct litryn_live_placed
{
    litryn_authored_handle call;
    size_t last;
    bool numbered;
} litryn_live_placed;

/* The outermost of them the selection `proof`, which takes `taken`, holds from its paragraph
 * `paragraph` on: with text of its own, all of it. */
litryn_result litryn_live_placed_get(const litryn_live_session *, const native_selection *proof,
                                     const litryn_live_paragraphs_taken *taken, size_t paragraph,
                                     litryn_live_placed *out);

litryn_result litryn_live_paragraphs_taken_get(const native_selection *proof,
                                               litryn_live_paragraphs_taken *out);
size_t litryn_live_paragraphs_taken_next(litryn_live_paragraphs_taken *, size_t paragraph);
/* Whether a paragraph is a note's text, the cursors where the last one was read. */
bool litryn_live_paragraph_noted(const litryn_evaluated_snapshot *, litryn_text_cursor *placed,
                                 litryn_typography_cursor *contexts, size_t paragraph);
/* The quarter turns to the left of the table cell a paragraph stands in, none outside one. */
unsigned litryn_live_cell_turn(const litryn_evaluated_snapshot *,
                               litryn_typography_cursor *contexts, size_t paragraph);
/* The source bytes [*from, *to) a typed edit over `proved` replaces, given its own: *own when both
 * its ends stand in this file's text, objects or empty lines. */
litryn_result litryn_live_edit_range(litryn_live_session *, const native_selection *proved,
                                     size_t *from, size_t *to, bool *own);

/* Where the call starts of a command that `takes: inline` in whose body the source position `at`
 * stands, the outermost of several; 0 for none. Such a body holds no second paragraph: its text
 * goes on in the line the call stands in. */
litryn_result litryn_live_inline_call(litryn_live_session *, size_t at, size_t *out);
/* Where the call starts of a declared command whose output the empty paragraph at the source
 * position `at`, shown at the place `logical` of the evaluated text, is all of, the outermost of
 * several; SIZE_MAX for none. *bare: a command that is given inline text writes more beside it,
 * where the caret has a place in the braces once they hold nothing. */
litryn_result litryn_live_empty_call(litryn_live_session *, const litryn_evaluated_snapshot *,
                                     size_t logical, size_t at, size_t *out, bool *bare);
/* Past the outermost call round the source position *at of a command that the document declares to
 * take words or return them: what stands there is a part of a line. */
litryn_result litryn_live_line_past(litryn_live_session *, size_t *at);
/* Whether `call` is one of a declared command that returns no blocks: what that makes is a part of
 * the line its call stands in. */
litryn_result litryn_live_call_in_line(litryn_live_session *, litryn_authored_handle call,
                                       bool *in_line);
/* Whether the call that ends within the source bytes [from, to], or `after`, starts there, whose
 * text shows right before (after) `logical` in the evaluated text, needs the line it stands on to
 * itself: one of a declared command that returns blocks. */
litryn_result litryn_live_call_lined(litryn_live_session *, const litryn_evaluated_snapshot *,
                                     size_t logical, bool after, size_t from, size_t to, bool *out);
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

#if LITRYN_NATIVE_RASTER
/* Supply a file as part of Open. A held file with a readable header can be repaired later. */
litryn_result litryn_live_image_supply(litryn_live_session *, const char *path, const void *bytes,
                                       size_t length, bool hold);
#endif

#endif
