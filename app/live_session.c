#include "live_session.h"
#include "authored_plan.h"
#include "authored_update.h"
#include "edit_general.h"
#include "evaluated_html.h"
#include "font_catalogue.h"
#include "forward_range.h"
#include "native_presentation.h"
#include "native_publication.h"
#include "native_scene.h"
#if LITRYN_NATIVE_RASTER
#include "page_geometry.h"
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
#include "authored_lower.h"
#include "library.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "publication_compile.h"
#include "resource_digest.h"
#endif
#include "native_timing.h"
#include "preview_policy.h"
#include "syntax_evidence.h"
#include "typesetting_harfbuzz.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

typedef struct snapshot
{
    litryn_live_snapshot info;
    litryn_native_presentation native;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication *complete;
#endif
    litryn_vector pieces; /* litryn_live_piece behind info.pieces. */
    /* Composed with Lua reached and no grant for it: its calls are needs-trust stand-ins
     * (LANGUAGE §9), so no output (facts, preflight, proof) is made from it. */
    bool needs_trust;
} snapshot;

/* A declared face's key in a font set: its file's digest, then its declared weight, width, italic
 * and collection index, so a \font that changes a face of the same file makes a new set. */
#define FACE_KEY 48u

/* A provider of declared faces and the face keys it was made from. */
typedef struct font_set
{
    litryn_font_opentype *fonts;
    unsigned char *digests; /* FACE_KEY bytes a face. */
    size_t count;
    /* A release set: `base`'s faces, then the release's faces the document uses (LANGUAGE "Font
     * catalogue", "Maths"); NULL for a declared set. */
    const litryn_font_opentype *base;
    /* A release set's key: one byte a catalogue family, set when it joined, then the maths face's.
     */
    unsigned char *release;
} font_set;

/* A story's plan stores, by id: its final pass and its sizing pass, partners of each other. */
typedef struct reuse_slot
{
    char *id; /* Its story's, whole, in id_bytes allocated bytes; NULL while the slot is free. */
    size_t id_bytes;
    litryn_paragraph_reuse *store, *sizing;
} reuse_slot;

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

static void faces_drop(litryn_live_session *);
static bool faces_edit_kept(const litryn_live_session *, litryn_u64 revision,
                            const litryn_source_edit *, size_t count);

struct litryn_live_session
{
    litryn_allocator caller, allocator;
    litryn_held_text report_names;   /* Its last report's issues' labels. */
    litryn_vector report_diagnostic; /* Its last report's diagnostic, whole. */
    litryn_live_policy policy;
    /* The caller trusts the document's Lua: its graph runs the Lua-valued calls in options
     * (LANGUAGE §9); otherwise such a call is refused as needing trust. The grant is bound to
     * the digest of the Lua reached when it was given (trusted_lua): any other Lua lapses it. */
    bool trusted;
    unsigned char trusted_lua[32];
    /* The digest of the Lua reached at lua_revision with the bank at lua_generation. */
    bool lua_known;
    litryn_u64 lua_revision, lua_generation;
    unsigned char lua[32];
    bool lua_any; /* Any Lua body is reached at all. */
    /* The same over the whole declarations holding that Lua (signatures, `returns:`, inputs):
     * what the values of Lua-valued calls are a function of, with the libraries a build uses. */
    unsigned char lua_declared[32];
    /* Those values, kept across builds and revisions while lua_declared and the uses they were
     * computed with (results_uses) are unchanged (LANGUAGE §9: scripts are deterministic);
     * NULL when none is kept or the policy keeps none. */
    litryn_publishing_lua_values *results;
    unsigned char results_key[32], results_uses[32];

    litryn_live_state state;
    /* Advanced whenever the authored result is made anew rather than spliced from the one
     * before: the lineage within which a node's locator keeps naming it (visual answers). */
    litryn_u64 authored_lineage;
    /* What the edits since the last publication's revision did, stated to the next one
     * (litryn_document_local_edit). */
    litryn_document_local_edit local;
    bool limited;
    /* The last visual edit's named refusal and its source bytes (litryn_live_edit_refused). */
    litryn_live_edit_refusal refusal;
    size_t refusal_start, refusal_length;
    /* The formatting the last visual deletion took away with all of its text (EDITING "Inside
     * fixed formatting"): its headers then its closers, `kept_open` bytes of them headers, which
     * stood at byte `kept_at` of revision `kept_revision` (0: none), where its caret stays. The
     * next edit may write them around typed text there when `keep_style`
     * (litryn_live_keep_style); `kept_written` the header and closer bytes while that edit is
     * applied. */
    litryn_vector kept_style;
    size_t kept_open, kept_at;
    litryn_u64 kept_revision;
    bool keep_style;
    size_t kept_written[2];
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
    bool book_valid;
    snapshot good, candidate;
    /* The graph font selection built for this preparation, handed to the compile rather than
     * built again: at the occurrences its speculation tries first when font_counted (its
     * request's `counted`), else with no occurrence counts (its `minimum`). */
    litryn_publishing_report font_graph;
    bool font_counted;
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
    litryn_paragraph_reuse *reuse;
    const litryn_font_opentype *reuse_fonts;

    /* Selected plans per story and pass. Continuing-flow sizing composes against
     * the capacity graph and the final pass against the resolved graph; their
     * exact keys differ, so each keeps its own previous generation. */
    litryn_vector story_reuse; /* reuse_slot, one per story seen (DEVELOPMENT "No artificial
                                  limits": no table). */

    litryn_publication_retention *retention;
    litryn_story_store *stories;  /* Retained story results; created with plan reuse. */
    litryn_effect_cache *effects; /* Kept shadows and glows; created with plan reuse. */

    const litryn_font_opentype *story_fonts;
#endif
#if LITRYN_NATIVE_RASTER
    /* The exact image inventory, grown as resources are staged (DEVELOPMENT "No artificial limits":
     * no table). */
    litryn_raster_image **resources;
    size_t resource_count, resource_capacity;
    /* While a transaction that grew the inventory is undecided: the array before it. */
    litryn_raster_image **resources_before;
    size_t capacity_before;
    bool growing;
#endif
    litryn_authored_edit_post_selection post;
    litryn_library_bank *libraries; /* Project library files, each with its own source. */
    litryn_font_opentype *fonts;    /* The document's faces: its declared ones, else the host's. */

    /* Providers of declared faces, by their digests. Publications hold them, so they stay; as
     * many as the document has used (DEVELOPMENT "No artificial limits": no table). */
    font_set *font_sets;
    size_t font_set_count, font_set_capacity;
    /* The faces the release's join (release_fonts) at the last selection: what decides which
     * release fallback families the text needs. */
    const litryn_font_opentype *release_base;
    faces_held faces;
    bool faces_kept; /* The last selection took the fallback's marks without the scan. */
    /* Each font set created in this session takes the next identity; 1 is the base fonts'. An
     * identity names one set's exact bytes, so layout reuse may key on it. */
    litryn_u64 font_identities;
    litryn_u64 stores_made; /* Plan stores made, for their identity ranges. */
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

static void drop_snapshot(snapshot *p);

static const litryn_authored_result *document_authored(const litryn_live_session *s)
{
    return s->book.authored ? s->book.authored : s->authored;
}

/* The book of the current revision and bank: composed afresh when either changed. A refusal is
 * kept to be the graph's report. */
static litryn_result recompose(litryn_live_session *s)
{
    const litryn_u64 generation = litryn_library_bank_generation(s->libraries);
    if (s->book_valid && s->book_revision == s->state.revision && s->book_generation == generation)
    {
        return LITRYN_OK;
    }
    const bool had = s->book.authored != NULL;
    if (had && s->book_valid && s->book_revision == s->state.revision)
    {
        /* New bytes of an included file at this revision: the adopted publication read the
         * composed result about to go, so no query may reach it again; the next prepare
         * publishes from the new one. */
        drop_snapshot(&s->candidate);
        drop_snapshot(&s->good);
    }
    litryn_library_book_destroy(&s->book);
    litryn_publishing_report_destroy(&s->book_report);
    s->book_report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
    s->book_valid = false;
    if (!s->authored || !s->syntax)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_library_book_compose(
        s->allocator, s->source, s->syntax, (litryn_source_id){11103}, s->authored, s->libraries,
        s->book_main, s->book_main ? s->book_own : NULL, &s->book, &s->book_report);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (had || s->book.authored)
    {
        ++s->authored_lineage; /* A composed result's nodes are its own. */
    }
    litryn_u64 settled = generation;
    if (s->book.library)
    {
        /* A library session (EDITOR_APP "Library sessions"): its own bytes are the library the
         * book's \use reads, supplied to the bank at its path (identical bytes change nothing). */
        const size_t length = litryn_source_length(s->source);
        unsigned char *bytes = NULL;
        litryn_result supplied =
            length ? litryn_allocate(s->allocator, length, 1, (void **)&bytes) : LITRYN_OK;
        if (supplied == LITRYN_OK && length)
        {
            supplied =
                litryn_source_copy(s->source, litryn_source_revision(s->source), 0, length, bytes);
        }
        if (supplied == LITRYN_OK)
        {
            supplied = litryn_library_bank_supply(s->libraries, s->book_own, bytes, length);
        }
        if (bytes)
        {
            litryn_deallocate(s->allocator, bytes, length, 1);
        }
        if (supplied != LITRYN_OK)
        {
            return supplied;
        }
        settled = litryn_library_bank_generation(s->libraries);
        /* New bytes holding artworks, or bytes that held them: the book composed those
         * artworks from the bytes before these, so once more from them (LANGUAGE §7
         * "Project-local libraries"). */
        const litryn_library_module *own = litryn_library_bank_find(s->libraries, s->book_own);
        bool stale = settled != generation && own && litryn_library_module_view(own).artworks;
        for (size_t i = 0; settled != generation && i < s->book.count; ++i)
        {
            stale = stale || (s->book.files[i].used && !strcmp(s->book.files[i].path, s->book_own));
        }
        if (stale)
        {
            litryn_library_book_destroy(&s->book);
            litryn_publishing_report_destroy(&s->book_report);
            s->book_report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
            const litryn_result again = litryn_library_book_compose(
                s->allocator, s->source, s->syntax, (litryn_source_id){11103}, s->authored,
                s->libraries, s->book_main, s->book_own, &s->book, &s->book_report);
            if (again != LITRYN_OK)
            {
                return again;
            }
        }
    }
    s->book_valid = true;
    s->book_revision = s->state.revision;
    s->book_generation = settled;
    return LITRYN_OK;
}

/* Where a problem stands. In an included file it is located at the \\include naming that file,
 * with the file's own line and column (LANGUAGE §7): never at that file's offsets here. */
static void locate_at(litryn_live_session *s, litryn_live_report *report,
                      litryn_authored_origin origin)
{
    const litryn_library_include *file = litryn_library_book_file(&s->book, origin);
    report->native_has_origin = true;
    const litryn_authored_origin at = litryn_library_book_place(&s->book, origin);
    report->native_origin_start = at.start;
    report->native_origin_length = at.length;
    report->included = "";
    if (file)
    {
        report->included = file->path; /* Held by the session's book. */
        litryn_library_position(file->module, origin.start, &report->included_line,
                                &report->included_column);
    }
}

/* A library's own session (EDITOR_APP "Library sessions"): the document refuses the library at
 * its \\use, and the problem stands in the library's bytes, which are this session's Source. */
static void locate_own_library(litryn_live_session *s, litryn_live_report *report,
                               const litryn_publishing_dependency *d)
{
    if (s->book.library && d->kind == LITRYN_PUBLISHING_DEPENDENCY_LIBRARY && !d->asset &&
        !d->include && !strcmp(d->path, s->book_own))
    {
        report->native_has_origin = true;
        report->native_origin_start = d->start;
        report->native_origin_length = d->length;
        report->included = "";
        report->included_line = 0;
        report->included_column = 0;
    }
}

static litryn_result lua_reached_trusted(litryn_live_session *s, bool *out);

static void drop_results(litryn_live_session *s)
{
    litryn_publishing_lua_values_destroy(s->results);
    s->results = NULL;
}

/* The libraries a graph used, by qualifier, path and bytes: a value kept for `house.round` is
 * the value of the file `house` named when it was run. */
static litryn_result uses_digest(litryn_allocator allocator, const litryn_publishing *graph,
                                 unsigned char out[32])
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    litryn_vector named = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&named, allocator, 1, 1) : r;
    for (size_t i = 0; r == LITRYN_OK && i < view.use_count; ++i)
    {
        const litryn_publishing_use *use = &view.uses[i];
        r = litryn_vector_append(&named, use->library, strlen(use->library) + 1);
        r = r == LITRYN_OK ? litryn_vector_append(&named, use->path, strlen(use->path) + 1) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&named, use->digest, sizeof(use->digest)) : r;
    }
    r = r == LITRYN_OK ? litryn_resource_digest(named.data, named.length, out) : r;
    litryn_vector_destroy(&named);
    return r;
}

/* The graph with its Lua-valued calls (litryn_preview_graph_results), reading the values kept
 * from earlier builds of the same Lua declarations (s->results) unless the policy keeps none. A
 * kept table is checked after the build: when the libraries it used differ from those its values
 * were run with, or the build refused, the graph is built again with a fresh table, so a kept
 * value never decides what a cold build would not. A table with a miss outstanding is dropped: a
 * miss names a node of this revision. */
static litryn_result graph_with_results(litryn_live_session *s, litryn_source_id id,
                                        const litryn_publishing_occurrences *occurrences,
                                        const litryn_publishing_pictures *pictures,
                                        litryn_publishing_report *out)
{
    bool trusted = false;
    const litryn_result reached = lua_reached_trusted(s, &trusted);
    if (reached != LITRYN_OK)
    {
        return reached;
    }
    const bool keep = trusted && !s->policy.lua_results_uncached;
    if (s->results && (!keep || memcmp(s->results_key, s->lua_declared, 32)))
    {
        drop_results(s);
    }
    for (int round = 0;; ++round)
    {
        const bool kept = s->results != NULL;
        litryn_result r = LITRYN_OK;
        if (keep && !kept)
        {
            r = litryn_publishing_lua_values_create(s->allocator, &s->results);
            memcpy(s->results_key, s->lua_declared, 32);
        }
        size_t ran = 0;
        litryn_publishing_report report = {0};
        r = r == LITRYN_OK
                ? litryn_preview_graph_results(s->allocator, s->source, id, document_authored(s),
                                               occurrences, s->libraries, trusted, !trusted,
                                               s->results, pictures, &ran, &report)
                : r;
        s->state.lua_runs += ran;
        unsigned char uses[32] = {0};
        if (r == LITRYN_OK && report.result)
        {
            r = uses_digest(s->allocator, report.result, uses);
        }
        const bool stale = r == LITRYN_OK && kept && !round &&
                           (!report.result || memcmp(uses, s->results_uses, sizeof(uses)));
        /* After a failure the answered values stand (only a finished run answers one), so the
         * table goes only with a miss outstanding; a table holding no value is not kept (a
         * document without Lua-valued calls keeps nothing between builds). */
        if (stale || (s->results && (litryn_publishing_lua_values_misses(s->results) ||
                                     !litryn_publishing_lua_values_count(s->results))))
        {
            drop_results(s);
        }
        if (r == LITRYN_OK && stale)
        {
            litryn_publishing_report_destroy(&report);
            continue;
        }
        if (r == LITRYN_OK && s->results)
        {
            memcpy(s->results_uses, uses, sizeof(uses));
        }
        if (r == LITRYN_OK)
        {
            *out = report;
        }
        else
        {
            litryn_publishing_report_destroy(&report);
        }
        return r;
    }
}

/* The graph of the current source, drawing `pictures`, what Lua in text made (NULL: what this
 * revision's complete compile drew, when it drew any). */
static litryn_result graph_drawing(litryn_live_session *s, litryn_source_id id,
                                   const litryn_publishing_pictures *pictures,
                                   litryn_publishing_report *out)
{
    const litryn_result composed = recompose(s);
    if (composed != LITRYN_OK)
    {
        return composed;
    }
    if (s->book_report.outcome != LITRYN_PUBLISHING_READY)
    {
        *out = s->book_report;
        out->result = NULL;
        litryn_held_text_init(&out->text, s->allocator); /* Its texts stay the session's. */
        return LITRYN_OK;
    }
    const litryn_publishing_pictures kept = {s->pictures.items, s->pictures.count};
    if (!pictures && kept.count && s->pictures_revision == s->state.revision)
    {
        pictures = &kept;
    }
    if (s->flow_valid && s->flow_revision == s->state.revision)
    {
        const litryn_publishing_occurrences resolved = {.counts = s->flow_counts,
                                                        .count = s->flow_count,
                                                        .after = s->flow_counts + s->flow_count,
                                                        .after_count = s->flow_after_count,
                                                        .marks = s->flow_marks.marks,
                                                        .mark_count = s->flow_marks.count,
                                                        .grown = s->flow_grown,
                                                        .grown_count = s->flow_grown_count,
                                                        .places = s->flow_places,
                                                        .place_count = s->flow_place_count,
                                                        .anchor_wraps = s->flow_wraps,
                                                        .anchor_wrap_count = s->flow_wrap_count};
        return graph_with_results(s, id, &resolved, pictures, out);
    }
    return graph_with_results(s, id, NULL, pictures, out);
}

static litryn_result graph_build(litryn_live_session *s, litryn_source_id id,
                                 litryn_publishing_report *out)
{
    return graph_drawing(s, id, NULL, out);
}

/* One Lua body's bytes in its file. */
typedef struct lua_body
{
    size_t start, length;
} lua_body;

static int lua_body_order(const void *a, const void *b)
{
    const size_t x = ((const lua_body *)a)->start, y = ((const lua_body *)b)->start;
    return (x > y) - (x < y);
}

/* One file's Lua: its name, its count of bodies, each body's length and bytes in source order (an
 * authored result spliced by edits numbers its nodes otherwise than a full lowering), so no byte
 * can move between bodies or files unseen; a file holding none adds nothing. Without an authored
 * result (a library refused before lowering) the whole file counts. */
static litryn_result lua_of_file(litryn_vector *out, const char *name, const litryn_source *source,
                                 const litryn_authored_result *authored, bool whole)
{
    litryn_vector bodies = {0};
    litryn_result r =
        litryn_vector_init(&bodies, out->allocator, sizeof(lua_body), _Alignof(lua_body));
    const size_t count = authored ? litryn_authored_result_node_count(authored) : 0;
    if (!authored && r == LITRYN_OK)
    {
        const lua_body file = {0, litryn_source_length(source)};
        r = litryn_vector_append(&bodies, &file, 1);
    }
    for (size_t i = 0; i < count && r == LITRYN_OK; ++i)
    {
        const litryn_authored_handle h = {(litryn_u32)i};
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, h, &info);
        lua_body body = {0}, declaration = {0};
        bool lua = false, declared = false;
        for (size_t k = 0; r == LITRYN_OK && k < info.origin_count; ++k)
        {
            litryn_authored_origin o;
            r = litryn_authored_result_origin(authored, h, k, &o);
            if (r == LITRYN_OK && !o.source_entry && o.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY)
            {
                body = (lua_body){o.start, o.length};
                lua = true;
            }
            if (r == LITRYN_OK && !o.source_entry && o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                declaration = (lua_body){o.start, o.length};
                declared = true;
            }
        }
        if (r == LITRYN_OK && lua)
        {
            r = litryn_vector_append(&bodies, whole && declared ? &declaration : &body, 1);
        }
    }
    const size_t start = out->length;
    const size_t name_length = strlen(name) + 1;
    if (r == LITRYN_OK && bodies.length)
    {
        qsort(bodies.data, bodies.length, sizeof(lua_body), lua_body_order);
        unsigned char frame[8];
        for (size_t b = 0; b < sizeof(frame); ++b)
        {
            frame[b] = (unsigned char)((litryn_u64)bodies.length >> (8 * b));
        }
        r = litryn_vector_append(out, name, name_length);
        r = r == LITRYN_OK ? litryn_vector_append(out, frame, sizeof(frame)) : r;
        const litryn_u64 revision = litryn_source_revision(source);
        const lua_body *body = bodies.data;
        for (size_t k = 0; k < bodies.length && r == LITRYN_OK; ++k)
        {
            for (size_t b = 0; b < sizeof(frame); ++b)
            {
                frame[b] = (unsigned char)((litryn_u64)body[k].length >> (8 * b));
            }
            const size_t at = out->length + sizeof(frame);
            r = litryn_vector_append(out, frame, sizeof(frame));
            r = r == LITRYN_OK ? litryn_vector_reserve(out, at + body[k].length) : r;
            r = r == LITRYN_OK ? litryn_source_copy(source, revision, body[k].start, body[k].length,
                                                    (unsigned char *)out->data + at)
                               : r;
            out->length = r == LITRYN_OK ? at + body[k].length : out->length;
        }
    }
    out->length = r == LITRYN_OK ? out->length : start;
    litryn_vector_destroy(&bodies);
    return r;
}

/* The digest of one framing of the Lua reached: its bodies, or (`whole`) their declarations. */
static litryn_result lua_framed(litryn_allocator allocator, const litryn_source *source,
                                const litryn_authored_result *authored,
                                const litryn_library_bank *bank, bool whole, unsigned char out[32],
                                bool *any)
{
    litryn_vector reached = {0};
    litryn_result r = litryn_vector_init(&reached, allocator, 1, 1);
    r = r == LITRYN_OK ? lua_of_file(&reached, "", source, authored, whole) : r;
    for (size_t i = 0; i < litryn_library_bank_count(bank) && r == LITRYN_OK; ++i)
    {
        const char *path = NULL;
        const litryn_library_module *module = NULL;
        r = litryn_library_bank_at(bank, i, &path, &module);
        if (r == LITRYN_OK)
        {
            const litryn_library_view view = litryn_library_module_view(module);
            r = lua_of_file(&reached, path, view.source, view.authored, whole);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_resource_digest(reached.data, reached.length, out);
    }
    if (any)
    {
        *any = reached.length != 0; /* A file frames nothing when it holds no Lua. */
    }
    litryn_vector_destroy(&reached);
    return r;
}

static litryn_result lua_digests(litryn_allocator allocator, const litryn_source *source,
                                 const litryn_authored_result *authored,
                                 const litryn_library_bank *bank, unsigned char out[32],
                                 unsigned char declared[32], bool *any)
{
    if (!source || !authored || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result r = lua_framed(allocator, source, authored, bank, false, out, any);
    return r == LITRYN_OK && declared
               ? lua_framed(allocator, source, authored, bank, true, declared, NULL)
               : r;
}

litryn_result litryn_live_lua_digest(litryn_allocator allocator, const litryn_source *source,
                                     const litryn_authored_result *authored,
                                     const litryn_library_bank *bank, unsigned char out[32],
                                     unsigned char declared[32])
{
    return lua_digests(allocator, source, authored, bank, out, declared, NULL);
}

/* The digest of the Lua the current revision reaches, made once per revision and bank. */
static litryn_result lua_reached(litryn_live_session *s)
{
    const litryn_u64 generation = litryn_library_bank_generation(s->libraries);
    if (s->lua_known && s->lua_revision == s->state.revision && s->lua_generation == generation)
    {
        return LITRYN_OK;
    }
    s->lua_known = false;
    litryn_result r = litryn_live_frontend_prepare(s);
    r = r == LITRYN_OK ? lua_digests(s->allocator, s->source, s->authored, s->libraries, s->lua,
                                     s->lua_declared, &s->lua_any)
                       : r;
    if (r == LITRYN_OK)
    {
        s->lua_known = true;
        s->lua_revision = s->state.revision;
        s->lua_generation = generation;
    }
    return r;
}

litryn_result litryn_live_trust(litryn_live_session *s)
{
    if (!s)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result r = lua_reached(s);
    if (r == LITRYN_OK)
    {
        s->trusted = true;
        memcpy(s->trusted_lua, s->lua, sizeof(s->lua));
    }
    return r;
}

bool litryn_live_trusts(const litryn_live_session *s, const unsigned char lua[32])
{
    return s && s->trusted && !memcmp(s->trusted_lua, lua, sizeof(s->trusted_lua));
}

/* Whether trusted, with s->lua and s->lua_declared made current when a grant exists; a failure
 * to read the Lua reached (out of memory) is the caller's, never a lapse of the grant. */
static litryn_result lua_reached_trusted(litryn_live_session *s, bool *out)
{
    *out = false;
    const litryn_result r = s->trusted ? lua_reached(s) : LITRYN_OK;
    *out = r == LITRYN_OK && s->trusted && litryn_live_trusts(s, s->lua);
    return r;
}

bool litryn_live_trusted(litryn_live_session *s)
{
    return s && s->trusted && lua_reached(s) == LITRYN_OK && litryn_live_trusts(s, s->lua);
}

/* Whether a composition now must stand its Lua calls in (LANGUAGE §9): Lua is reached and no
 * grant covers its bytes. A document reaching no Lua needs no grant. A failure to read the Lua
 * reached (out of memory) is the composition's failure. */
static litryn_result needs_trust(litryn_live_session *s, bool *out)
{
    const litryn_result r = lua_reached(s);
    *out = r != LITRYN_OK || (s->lua_any && !litryn_live_trusts(s, s->lua));
    return r;
}

/* A library's refused setup has its offsets in that library's bytes. In this document's
 * problem list it is located at the \\use that brought the library in. */
static void locate_library_refusal(litryn_live_session *s, litryn_live_report *report)
{
    if (!report->document.library)
    {
        return;
    }
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    if (graph_build(s, (litryn_source_id){11103}, &graph) == LITRYN_OK && graph.result &&
        litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        /* The same source's graph: its uses are the rows the evaluation read. */
        const size_t i = report->document.library - 1;
        if (i < view.use_count)
        {
            locate_at(s, report, view.uses[i].declaration);
        }
    }
    litryn_publishing_report_destroy(&graph);
}

#if LITRYN_NATIVE_RASTER
static litryn_result resource_stage(litryn_live_session *s, const unsigned char digest[32],
                                    const void *bytes, size_t length, litryn_raster_image **staged,
                                    litryn_raster_image **resolved);
static void inventory_finish(litryn_live_session *s, bool transferred);
#endif

static litryn_result library_supply(litryn_live_session *s, const char *path, const void *bytes,
                                    size_t length, bool hold);

litryn_result litryn_live_library_supply(litryn_live_session *s, const char *path,
                                         const void *bytes, size_t length)
{
    return library_supply(s, path, bytes, length, false);
}

/* `hold`: Open's files. An image file whose header reads but whose decoder refuses it is held,
 * refused, so the document still opens and refuses at each \image naming it (Repair image… and
 * Replace work from there); a refusal of memory still refuses the whole Open. */
static litryn_result library_supply(litryn_live_session *s, const char *path, const void *bytes,
                                    size_t length, bool hold)
{
    if (!s || !s->libraries)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 before = litryn_library_bank_generation(s->libraries);
    const bool png = litryn_resource_path_valid((const unsigned char *)path, strlen(path));
    /* A font and a CMYK profile are bytes the graph locates, as an image is. */
    const bool font = litryn_font_path_valid((const unsigned char *)path, strlen(path)) ||
                      litryn_profile_path_valid((const unsigned char *)path, strlen(path));
    litryn_result r = LITRYN_OK;
    if (png)
    {
#if LITRYN_NATIVE_RASTER
        /* Decoded first, so a refused file changes neither the bank nor the inventory. */
        unsigned char digest[32];
        r = litryn_resource_digest(bytes, length, digest);
        litryn_raster_image *staged = NULL;
        litryn_raster_image *resolved = NULL;
        if (r == LITRYN_OK)
        {
            r = resource_stage(s, digest, bytes, length, &staged, &resolved);
        }
        if (r == LITRYN_OK)
        {
            size_t rows = 0;
            const uint32_t *outline = litryn_publication_outline(resolved, &rows);
            r = litryn_library_bank_supply_image(s->libraries, path, bytes, length, outline, rows);
        }
        else if (hold && r == LITRYN_ERROR_INVALID_ARGUMENT && !staged)
        {
            const unsigned problem = litryn_live_file_problem(s->allocator, path, bytes, length);
            /* Held only when its header reads (its size and resolution are known, so a repair
             * can keep its placed size); bytes that are no image at all still refuse Open. */
            if (problem > LITRYN_PUBLISHING_HINT_PROBLEM_BASE &&
                problem !=
                    LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_IMAGE_MEMORY &&
                problem !=
                    LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_IMAGE_HEADER)
            {
                r = litryn_library_bank_hold_asset(
                    s->libraries, path, bytes, length,
                    (litryn_publishing_hint)(problem - LITRYN_PUBLISHING_HINT_PROBLEM_BASE));
            }
        }
        const bool transferred = r == LITRYN_OK && staged;
        if (transferred)
        {
            s->resources[s->resource_count++] = staged;
            staged = NULL;
        }
        inventory_finish(s, transferred);
        litryn_raster_image_destroy(staged);
#else
        r = LITRYN_ERROR_INVALID_ARGUMENT;
#endif
    }
    else
    {
        /* A font file is read when it arrives, as composition reads it: a file that is no usable
         * font refuses its supply, named (litryn_live_file_problem); at Open it is held with its
         * problem, and each face naming it stands in (LANGUAGE "Problems and their stand-ins"). A
         * CMYK profile is read where the graph locates it. */
        litryn_publishing_hint hint = LITRYN_PUBLISHING_HINT_NONE;
        if (litryn_font_path_valid((const unsigned char *)path, strlen(path)))
        {
            r = litryn_publication_font_hint(bytes, length, &hint);
            r = r == LITRYN_OK && hint != LITRYN_PUBLISHING_HINT_NONE && !hold
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : r;
        }
        if (r == LITRYN_OK)
        {
            r = font ? litryn_library_bank_hold_asset(s->libraries, path, bytes, length, hint)
                     : litryn_library_bank_supply(s->libraries, path, bytes, length);
        }
    }
    if (r == LITRYN_OK && before != litryn_library_bank_generation(s->libraries))
    {
        /* An included file's new bytes recompose the book now (LANGUAGE §7). */
        r = recompose(s);
        /* Library bytes are a publication input with no source revision of their own:
         * sized occurrences are stale and the next prepare resolves afresh. */
        s->flow_valid = false;
        s->flow_ready = false;
    }
    return r;
}

litryn_result litryn_live_book_context(litryn_live_session *s, const char *book, const char *own)
{
    if (!s || !book || !own ||
        !litryn_library_path_valid((const unsigned char *)book, strlen(book)) ||
        !litryn_library_path_valid((const unsigned char *)own, strlen(own)) || !strcmp(book, own) ||
        !litryn_library_bank_find(s->libraries, book) ||
        (s->book_main && (strcmp(s->book_main, book) || strcmp(s->book_own, own))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Once per session, and the same again. */
    }
    if (s->book_main)
    {
        return LITRYN_OK;
    }
    const char *main_path = NULL, *own_path = NULL;
    litryn_result held = litryn_held_text_copy(&s->book_paths, book, &main_path);
    held = held == LITRYN_OK ? litryn_held_text_copy(&s->book_paths, own, &own_path) : held;
    if (held != LITRYN_OK)
    {
        litryn_held_text_destroy(&s->book_paths);
        return held;
    }
    s->book_main = main_path;
    s->book_own = own_path;
    /* The book composes afresh: no publication of this file alone is queried again. */
    drop_snapshot(&s->candidate);
    drop_snapshot(&s->good);
    s->book_valid = false;
    s->flow_valid = false;
    s->flow_ready = false;
    return recompose(s);
}

const litryn_library_bank *litryn_live_libraries(const litryn_live_session *s)
{
    return s ? s->libraries : NULL;
}

bool litryn_live_release_maths(const litryn_live_session *s)
{
    return s && s->policy.native && s->policy.native->math_font.length;
}

const litryn_typography_baseline *litryn_live_baseline(const litryn_live_session *s)
{
    return &s->policy.document.baseline;
}

litryn_result litryn_live_publishing(litryn_live_session *s, litryn_source_id id,
                                     litryn_publishing_report *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return graph_build(s, id, out);
}

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_live_session *s = user;
    if (size > s->policy.storage_bytes - s->state.live_bytes)
    {
        s->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(s->caller, size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    s->state.live_bytes += size;
    if (s->state.live_bytes > s->state.peak_bytes)
    {
        s->state.peak_bytes = s->state.live_bytes;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    litryn_live_session *s = user;
    if (p)
    {
        s->state.live_bytes -= size;
        litryn_deallocate(s->caller, p, size, alignment);
    }
}

static void drop_snapshot(snapshot *p)
{
    litryn_vector_destroy(&p->pieces);
    litryn_native_presentation_destroy(&p->native);
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication_destroy(p->complete);
#endif
    *p = (snapshot){0};
}

/* A retained story grants nothing until it is made current from the current source. */
static litryn_result story_current(litryn_live_session *s, size_t story)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    if (!litryn_native_publication_story_retained(s->good.complete, story))
    {
        return LITRYN_OK;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = graph_build(s, (litryn_source_id){11103}, &graph);
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_native_publication_story_current(s->good.complete, graph.result, story)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    return s->limited ? LITRYN_ERROR_LIMIT : r;
#else
    (void)s;
    (void)story;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

static litryn_i64 story_shift(const litryn_live_session *s, size_t story)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return story == SIZE_MAX ? 0 : litryn_native_publication_story_shift(s->good.complete, story);
#else
    (void)s;
    (void)story;
    return 0;
#endif
}

static const litryn_native_scene *snapshot_scene(const snapshot *p)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return litryn_native_publication_scene(p->complete);
#else
    (void)p;
    return NULL;
#endif
}

static void drop_frontend(litryn_live_session *s)
{
    litryn_library_book_destroy(&s->book);
    s->book_valid = false;
    litryn_publishing_report_destroy(&s->book_report);
    litryn_authored_sidecar_destroy(s->sidecar);
    litryn_authored_result_destroy(s->authored);
    litryn_syntax_tree_destroy(s->syntax);
    litryn_token_stream_destroy(s->tokens);
    s->sidecar = NULL;
    s->authored = NULL;
    s->syntax = NULL;
    s->tokens = NULL;
    s->state.derived = false;
    s->local.stated = false;
}

static litryn_result canonical(litryn_live_session *s)
{
    if (s->state.canonical == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    drop_frontend(s);
    litryn_result r = litryn_token_stream_create(s->allocator, &s->tokens);
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(s->allocator, &s->syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(s->tokens, s->source, s->state.revision);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(s->syntax, s->source, s->tokens, s->state.revision);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_update_initialize(s->allocator, s->source, s->syntax,
                                              (litryn_source_id){11103}, &s->authored, &s->sidecar,
                                              NULL);
        ++s->authored_lineage;
    }
    if (r == LITRYN_OK)
    {
        r = recompose(s); /* A book's guard and listing hold before any prepare. */
    }
    if (r != LITRYN_OK)
    {
        drop_frontend(s);
    }
    else
    {
        s->state.derived = true;
        ++s->state.canonical;
    }
    return r;
}

litryn_live_policy litryn_live_default_policy(void)
{
    return (litryn_live_policy){.line_ending = LITRYN_AUTHORED_EDIT_LINE_LF,
                                .source_bytes = LITRYN_PUBLICATION_SOURCE_BYTES,
                                .edits = SIZE_MAX,
                                .edit_bytes = SIZE_MAX,
                                .storage_bytes = LITRYN_PUBLICATION_STORAGE_BYTES,
                                .html_bytes = SIZE_MAX,
                                .document = litryn_preview_policy(NULL, NULL),
                                .projection = litryn_publication_projection_limits()};
}

#if LITRYN_NATIVE_RASTER
/* One admission path for detached project creation and checked image edits.
 * The caller either transfers staged after its commit point or destroys it. */
static litryn_result resource_stage(litryn_live_session *s, const unsigned char digest[32],
                                    const void *bytes, size_t length, litryn_raster_image **staged,
                                    litryn_raster_image **resolved)
{
    *staged = NULL;
    *resolved = NULL;
    if (length)
    {
        litryn_result r =
            litryn_raster_image_create(s->allocator, bytes, length,
                                       litryn_publication_resource_limits(), digest, staged, NULL);
        if (r != LITRYN_OK)
        {
            return r;
        }
        *resolved = *staged;
    }
    for (size_t i = 0; i < s->resource_count; ++i)
    {
        const litryn_raster_view present = litryn_raster_image_view(s->resources[i]);
        if (!memcmp(present.digest, digest, sizeof(present.digest)))
        {
            if (length &&
                (present.encoded_bytes != length || memcmp(present.encoded, bytes, length)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_raster_image_destroy(*staged);
            *staged = NULL;
            *resolved = s->resources[i];
            break;
        }
    }
    if (!*resolved)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A new resource's slot is reserved here, before any commitment, so the transfer after it
     * cannot fail. */
    if (*staged && s->resource_count == s->resource_capacity)
    {
        const size_t grown = s->resource_capacity ? s->resource_capacity * 2 : 8;
        if (s->resource_capacity > SIZE_MAX / 2 / sizeof(*s->resources))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        litryn_raster_image **next = NULL;
        litryn_result r = litryn_allocate(s->allocator, grown * sizeof(*next),
                                          _Alignof(litryn_raster_image *), (void **)&next);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (s->resource_count)
        {
            memcpy(next, s->resources, s->resource_count * sizeof(*next));
        }
        /* Kept until the transaction decides (inventory_finish): a refusal restores it, so a
         * failed transaction leaves no trace, not even a larger inventory. */
        s->resources_before = s->resources;
        s->capacity_before = s->resource_capacity;
        s->growing = true;
        s->resources = next;
        s->resource_capacity = grown;
    }
    return LITRYN_OK;
}

/* Settles a staged resource's reservation: kept when it was transferred, else undone. */
static void inventory_finish(litryn_live_session *s, bool transferred)
{
    if (!s->growing)
    {
        return;
    }
    litryn_raster_image **dropped = transferred ? s->resources_before : s->resources;
    const size_t dropped_capacity = transferred ? s->capacity_before : s->resource_capacity;
    if (!transferred)
    {
        s->resources = s->resources_before;
        s->resource_capacity = s->capacity_before;
    }
    if (dropped)
    {
        litryn_deallocate(s->allocator, dropped, dropped_capacity * sizeof(*dropped),
                          _Alignof(litryn_raster_image *));
    }
    s->resources_before = NULL;
    s->capacity_before = 0;
    s->growing = false;
}
#endif

litryn_result litryn_live_create(litryn_allocator allocator, litryn_u64 epoch,
                                 const litryn_live_policy *policy, const void *bytes, size_t length,
                                 litryn_live_session **out)
{
    if (!litryn_allocator_is_valid(allocator) || !epoch || !policy || !out || !policy->native ||
        policy->native->publishing || policy->native->story || policy->native->direct_story ||
        !policy->source_bytes || (length && !bytes) || !policy->edits || !policy->edit_bytes ||
        !policy->projection.bytes || !policy->projection.records || !policy->projection.visits ||
        !policy->projection.depth || !policy->projection.storage_bytes ||
        policy->storage_bytes < sizeof(litryn_live_session) || !policy->html_bytes ||
        policy->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        policy->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        (!!policy->commit.prepare != !!policy->commit.finish))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > policy->source_bytes || policy->storage_bytes < sizeof(litryn_live_session))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_live_session *s = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*s), _Alignof(litryn_live_session), (void **)&s);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *s = (litryn_live_session){.caller = allocator,
                               .policy = *policy,
                               .state = {.epoch = epoch,
                                         .revision = 1,
                                         .source_length = length,
                                         .live_bytes = sizeof(*s),
                                         .peak_bytes = sizeof(*s)}};
    s->allocator = (litryn_allocator){.user = s, .allocate = allocate, .deallocate = release};
    litryn_held_text_init(&s->report_names, s->allocator);
    litryn_vector_init(&s->report_diagnostic, s->allocator, 1, 1);
    litryn_held_text_init(&s->book_paths, s->allocator);
    litryn_held_text_init(&s->composed_text, s->allocator);
    s->fonts = policy->native->fonts;
    r = litryn_source_create(s->allocator, bytes, length, &s->source);
    if (r == LITRYN_OK)
    {
        r = litryn_library_bank_create(s->allocator, &s->libraries);
    }
    if (r != LITRYN_OK)
    {
        const bool limited = s->limited;
        litryn_live_destroy(s);
        return limited ? LITRYN_ERROR_LIMIT : r;
    }
    *out = s;
    return LITRYN_OK;
}

litryn_result litryn_live_files_admit(const litryn_live_policy *policy, size_t source_length,
                                      const litryn_live_file *files, size_t count, size_t *refused)
{
    if (refused)
    {
        *refused = SIZE_MAX;
    }
    if (!policy || (count && !files))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A lower bound of what the session holds: its source, its own header and a copy of every
     * PNG and font at its path. Libraries share one module per digest, so they are not summed. */
    size_t held = source_length;
    const size_t room = policy->storage_bytes > sizeof(litryn_live_session)
                            ? policy->storage_bytes - sizeof(litryn_live_session)
                            : 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_live_file *f = files + i;
        const unsigned char *path = (const unsigned char *)f->path;
        litryn_result r = LITRYN_OK;
        if (!path || !f->path_length || f->path_length == SIZE_MAX ||
            memchr(path, 0, f->path_length) || (!f->bytes && f->length))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool png = r == LITRYN_OK && litryn_resource_path_valid(path, f->path_length);
        const bool font = r == LITRYN_OK && (litryn_font_path_valid(path, f->path_length) ||
                                             litryn_profile_path_valid(path, f->path_length));
        if (r == LITRYN_OK && !png && !font && !litryn_library_path_valid(path, f->path_length))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
#if !LITRYN_NATIVE_RASTER
        if (png)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
#endif
        /* Supplying one path twice would silently keep the second. */
        for (size_t j = 0; r == LITRYN_OK && j < i; ++j)
        {
            if (files[j].path_length == f->path_length &&
                !memcmp(files[j].path, f->path, f->path_length))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (r == LITRYN_OK && (png || font))
        {
            r = f->length > room || held > room - f->length ? LITRYN_ERROR_LIMIT : LITRYN_OK;
            held += r == LITRYN_OK ? f->length : 0;
        }
        if (r != LITRYN_OK)
        {
            if (refused)
            {
                *refused = i;
            }
            return r;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_live_create_with_files(litryn_allocator allocator, litryn_u64 epoch,
                                            const litryn_live_policy *policy, const void *bytes,
                                            size_t length, const litryn_live_file *files,
                                            size_t count, size_t *refused,
                                            litryn_live_session **out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = litryn_live_files_admit(policy, length, files, count, refused);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_live_session *s = NULL;
    r = litryn_live_create(allocator, epoch, policy, bytes, length, &s);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        /* NUL-terminated for the bank, which holds its own copy. */
        char *path = NULL;
        r = litryn_allocate(s->allocator, files[i].path_length + 1, 1, (void **)&path);
        if (r == LITRYN_OK)
        {
            memcpy(path, files[i].path, files[i].path_length);
            path[files[i].path_length] = 0;
            r = library_supply(s, path, files[i].bytes, files[i].length, true);
            litryn_deallocate(s->allocator, path, files[i].path_length + 1, 1);
        }
        if (r != LITRYN_OK && refused)
        {
            *refused = i;
        }
    }
    if (r != LITRYN_OK)
    {
        const bool limited = s && s->limited;
        litryn_live_destroy(s);
        return limited ? LITRYN_ERROR_LIMIT : r;
    }
    *out = s;
    return LITRYN_OK;
}

unsigned litryn_live_file_problem(litryn_allocator allocator, const char *path, const void *bytes,
                                  size_t length)
{
    if (path && bytes && length &&
        litryn_font_path_valid((const unsigned char *)path, strlen(path)))
    {
        litryn_publishing_hint hint = LITRYN_PUBLISHING_HINT_NONE;
        return litryn_publication_font_hint(bytes, length, &hint) == LITRYN_OK &&
                       hint != LITRYN_PUBLISHING_HINT_NONE
                   ? LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint
                   : 0;
    }
#if LITRYN_NATIVE_RASTER
    if (!bytes || !length ||
        (path && !litryn_resource_path_valid((const unsigned char *)path, strlen(path))))
    {
        return 0;
    }
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why;
    const litryn_result r = litryn_raster_image_create(
        allocator, bytes, length, litryn_publication_resource_limits(), NULL, &image, &why);
    litryn_raster_image_destroy(image);
    const litryn_publishing_hint hint =
        r == LITRYN_OK ? LITRYN_PUBLISHING_HINT_NONE : litryn_publication_image_hint(why, r);
    return hint == LITRYN_PUBLISHING_HINT_NONE
               ? 0
               : LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint;
#else
    (void)allocator;
    (void)path;
    (void)bytes;
    (void)length;
    return 0;
#endif
}

litryn_result litryn_live_image_placed(const litryn_live_session *s, litryn_u64 revision,
                                       const unsigned char digest[32], size_t *count,
                                       uint32_t *least)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !digest || !count || !least || s->good.info.revision != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector uses = {0};
    const litryn_result r = litryn_native_scene_image_uses(scene, s->allocator, &uses);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_image_use *u = uses.data;
    *count = 0;
    *least = UINT32_MAX;
    for (size_t k = 0; k < uses.length; ++k)
    {
        if (!memcmp(u[k].digest, digest, 32))
        {
            const uint32_t own = u[k].ppi[0] < u[k].ppi[1] ? u[k].ppi[0] : u[k].ppi[1];
            ++*count;
            *least = !u[k].omitted && own < *least ? own : *least;
        }
    }
    litryn_vector_destroy(&uses);
    return LITRYN_OK;
}

litryn_result litryn_live_face_uses(const litryn_live_session *s, litryn_u64 revision,
                                    litryn_vector *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !out || s->good.info.revision != revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_native_scene_face_uses(scene, s->allocator, out);
}

size_t litryn_live_composed_missing(const litryn_live_session *s, litryn_u64 revision,
                                    const litryn_publishing_dependency **out)
{
    if (!s || !out || !revision || s->composed_missing_revision != revision || !s->libraries ||
        s->composed_missing_generation != litryn_library_bank_generation(s->libraries))
    {
        return 0;
    }
    *out = s->composed_missing.data;
    return s->composed_missing.length;
}

bool litryn_live_composed_reads(const litryn_live_session *s, litryn_u64 revision, const char *path)
{
    if (!s || !path || !revision || s->composed_reads_revision != revision)
    {
        return false;
    }
    const char *const *paths = s->composed_reads.data;
    for (size_t i = 0; i < s->composed_reads.length; ++i)
    {
        if (!strcmp(paths[i], path))
        {
            return true;
        }
    }
    return false;
}

/* The source byte logical byte `logical` of paragraph `q` is written at, for an object written
 * before it: the start of the first text or object at or after it in its paragraph, else false. A
 * byte inside a text is its own when the text is spelled byte for byte. */
static bool free_source(const litryn_evaluated_snapshot *v, const litryn_text_paragraph *q,
                        size_t logical, size_t source_length, size_t *out)
{
    size_t chunk = 0;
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

/* A layout length as an exact length on the drawing grid (litryn_live_free_place). */
static litryn_quantity_length grid_length(litryn_layout_unit value)
{
    const litryn_u64 step = (litryn_u64)LITRYN_LAYOUT_ONE_INCH / 64u;
    const bool negative = value < 0;
    const litryn_u64 magnitude = negative ? 0u - (litryn_u64)value : (litryn_u64)value;
    litryn_u64 sixty_fourths = (magnitude + step / 2u) / step, denominator = 64;
    /* In lowest terms, as every exact length is. */
    while (sixty_fourths && !(sixty_fourths & 1u) && denominator > 1)
    {
        sixty_fourths >>= 1;
        denominator >>= 1;
    }
    return (litryn_quantity_length){
        .absolute = {sixty_fourths, sixty_fourths ? denominator : 1, negative && sixty_fourths},
        .em = {0, 1, false}};
}

litryn_result litryn_live_free_anchor(litryn_live_session *s, litryn_u64 revision,
                                      const litryn_publishing *graph, size_t page,
                                      const litryn_quantity_length point[2],
                                      litryn_live_free_place *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !graph || !point || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit drawn[2] = {0, 0};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_quantity_length magnitude = point[k];
        magnitude.absolute.negative = false;
        const litryn_result r = magnitude.absolute.numerator || magnitude.em.numerator
                                    ? litryn_layout_from_length(magnitude, &drawn[k])
                                    : LITRYN_OK;
        if (r != LITRYN_OK)
        {
            return r;
        }
        drawn[k] = point[k].absolute.negative ? -drawn[k] : drawn[k];
    }
    const litryn_layout_unit x = drawn[0], y = drawn[1];
    if (s->good.info.revision != revision || s->state.revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_publishing_view model;
    litryn_result r = litryn_publishing_get(graph, &model);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (page >= model.page_count || model.pages[page].sequence >= model.sequence_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t story = model.sequences[model.pages[page].sequence].story;
    if (story >= model.story_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_presentation *child = NULL;
    r = story_current(s, story);
    r = r == LITRYN_OK ? litryn_native_scene_child(scene, story, &child) : r;
    litryn_text_display_view d;
    litryn_evaluated_snapshot v;
    r = r == LITRYN_OK ? litryn_text_display_get(litryn_render_frame_display(child->frame), &d) : r;
    r = r == LITRYN_OK ? litryn_evaluated_get(litryn_render_frame_semantics(child->frame), &v) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!d.line_frames || !d.line_boxes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The line under the point, or nearest it on the page; on a page with none, the text's
     * first. */
    size_t best = SIZE_MAX, first = SIZE_MAX, at = 0, first_at = 0;
    litryn_layout_unit best_down = 0, best_across = 0;
    for (size_t l = 0; l < d.exact_lines; ++l)
    {
        const litryn_glyph_geometry_line *line = &d.lines[l];
        const size_t frame = d.line_frames[l];
        size_t written = 0;
        if (frame >= model.frame_count || line->paragraph >= v.paragraph_count || line->turned ||
            v.paragraphs[line->paragraph].object || v.paragraphs[line->paragraph].list_marker ||
            v.paragraphs[line->paragraph].kind != LITRYN_TEXT_PARAGRAPH_TEXT ||
            !free_source(&v, &v.paragraphs[line->paragraph], line->logical_start,
                         s->state.source_length, &written))
        {
            continue;
        }
        if (first == SIZE_MAX || line->logical_start < d.lines[first].logical_start)
        {
            first = l;
            first_at = written;
        }
        if (model.frames[frame].page != page)
        {
            continue;
        }
        const litryn_line_box *box = &d.line_boxes[l];
        const litryn_layout_unit down = y < line->block_start ? line->block_start - y
                                        : y > line->block_end ? y - line->block_end
                                                              : 0;
        const litryn_layout_unit across = x < box->left    ? box->left - x
                                          : x > box->right ? x - box->right
                                                           : 0;
        if (best == SIZE_MAX || down < best_down || (down == best_down && across < best_across))
        {
            best = l;
            at = written;
            best_down = down;
            best_across = across;
        }
    }
    const bool on_page = best != SIZE_MAX;
    if (best == SIZE_MAX && first != SIZE_MAX)
    {
        best = first;
        at = first_at;
    }
    if (best != SIZE_MAX)
    {
        /* Its column: the one of its frame holding the line's start (a wrap's stretch is not). */
        const size_t frame = d.line_frames[best];
        litryn_layout_unit left = d.line_boxes[best].left;
        for (size_t k = 0; k < model.frames[frame].columns; ++k)
        {
            litryn_publishing_column_box column;
            r = litryn_publishing_column_materialize(graph, frame, k, &column);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (column.left <= d.line_boxes[best].left && d.line_boxes[best].left < column.right)
            {
                left = column.left;
                break;
            }
        }
        *out = (litryn_live_free_place){.at = at,
                                        .x = grid_length(x - left),
                                        .y = grid_length(y - d.lines[best].block_start),
                                        .story = story,
                                        .paragraph = on_page ? d.lines[best].paragraph : SIZE_MAX};
        return LITRYN_OK;
    }
    /* A text holding no line: inside its braces, at its first frame's first column there. */
    const litryn_authored_origin text = model.stories[story].text;
    if (text.source_entry || text.length < 2 || text.start > s->state.source_length - 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t f = 0; f < model.frame_count; ++f)
    {
        if (model.frames[f].page == page && model.frames[f].story == story &&
            model.frames[f].columns)
        {
            litryn_publishing_column_box column;
            r = litryn_publishing_column_materialize(graph, f, 0, &column);
            if (r == LITRYN_OK)
            {
                *out = (litryn_live_free_place){.at = text.start + 1,
                                                .x = grid_length(x - column.left),
                                                .y = grid_length(y - column.top),
                                                .story = story,
                                                .paragraph = SIZE_MAX};
            }
            return r;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

size_t litryn_live_figure_count(const litryn_live_session *s, size_t story)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    const litryn_native_presentation *child = NULL;
    return scene && litryn_native_scene_child(scene, story, &child) == LITRYN_OK
               ? child->figures.length
               : 0;
}

litryn_result litryn_live_text_object_at(litryn_live_session *s, litryn_u64 revision, size_t story,
                                         size_t figure, litryn_live_text_object *out)
{
    const litryn_native_scene *scene = s ? snapshot_scene(&s->good) : NULL;
    if (!scene || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s->good.info.revision != revision || s->state.revision != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_native_presentation *child = NULL;
    litryn_result r = story_current(s, story);
    r = r == LITRYN_OK ? litryn_native_scene_child(scene, story, &child) : r;
    litryn_evaluated_snapshot v;
    r = r == LITRYN_OK ? litryn_evaluated_get(litryn_render_frame_semantics(child->frame), &v) : r;
    litryn_text_display_view display;
    r = r == LITRYN_OK
            ? litryn_text_display_get(litryn_render_frame_display(child->frame), &display)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* An object, not a \\figure: one on lines of its own is its paragraph's, one in a line of
     * text the object at its logical byte. */
    const litryn_native_figure *f = figure < child->figures.length
                                        ? (const litryn_native_figure *)child->figures.data + figure
                                        : NULL;
    if (!f || !f->anchored || f->line >= display.line_count || !display.line_frames)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_handle owner = {0};
    litryn_authored_origin origin = {0};
    const size_t paragraph = display.lines[f->line].paragraph;
    if (!f->in_text && paragraph < v.paragraph_count && v.paragraphs[paragraph].object)
    {
        owner = v.paragraphs[paragraph].owner;
        origin = v.paragraphs[paragraph].marker_origin;
    }
    size_t chunk = 0;
    for (size_t i = 0; f->in_text && i < v.mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&v.records, &chunk, i);
        if (m.role == LITRYN_TEXT_ITEM_OBJECT && m.logical_start == f->logical)
        {
            owner = m.text;
            origin = m.origin;
            break;
        }
    }
    /* Generated, or another file's, it is none of this source's. */
    if (!litryn_authored_handle_is_valid(owner) || origin.source_entry ||
        origin.start > s->state.source_length ||
        origin.length > s->state.source_length - origin.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A free object written before its paragraph's first word is a paragraph of its own, which
     * stands at the first line of the text after it (litryn_native_figure.free), past any other
     * object written there. */
    size_t anchored = paragraph;
    for (size_t q = paragraph + 1; f->free && !f->in_text && q < v.paragraph_count; ++q)
    {
        if (!v.paragraphs[q].object)
        {
            anchored = q;
            break;
        }
    }
    litryn_layout_unit left = 0, top = 0;
    const bool placed =
        litryn_native_figure_top_left(f, &display.lines[f->line], &left, &top) == LITRYN_OK;
    *out = (litryn_live_text_object){.at = origin.start,
                                     .length = origin.length,
                                     .command = owner,
                                     .free = f->free,
                                     .in_line = f->in_text,
                                     .size = {f->width, f->height},
                                     .sized = f->sized,
                                     .frame = display.line_frames[f->line],
                                     .story = story,
                                     .paragraph = anchored,
                                     .placed = placed,
                                     .top_left = {grid_length(left), grid_length(top)}};
    return LITRYN_OK;
}

size_t litryn_live_resource_count(const litryn_live_session *s)
{
#if LITRYN_NATIVE_RASTER
    return s ? s->resource_count : 0;
#else
    (void)s;
    return 0;
#endif
}

void litryn_live_destroy(litryn_live_session *s)
{
    if (!s)
    {
        return;
    }
    drop_snapshot(&s->candidate);
    drop_snapshot(&s->good);
    litryn_held_text_destroy(&s->report_names);
    litryn_vector_destroy(&s->report_diagnostic);
    litryn_held_text_destroy(&s->book_paths);
    litryn_typesetting_harfbuzz_cache_destroy(s->shaping);
    litryn_publishing_report_destroy(&s->font_graph);
    faces_drop(s);
    for (size_t i = 0; i < s->font_set_count; ++i)
    {
        litryn_font_opentype_destroy(s->font_sets[i].fonts);
        if (s->font_sets[i].digests)
        {
            litryn_deallocate(s->allocator, s->font_sets[i].digests,
                              s->font_sets[i].count * FACE_KEY, 1);
        }
        if (s->font_sets[i].release)
        {
            litryn_deallocate(s->allocator, s->font_sets[i].release,
                              litryn_font_catalogue_family_count() + 1, 1);
        }
    }
    if (s->font_sets)
    {
        litryn_deallocate(s->allocator, s->font_sets, s->font_set_capacity * sizeof(font_set),
                          _Alignof(font_set));
    }
    drop_results(s);
    litryn_library_bank_destroy(s->libraries);
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_publication_retention_destroy(s->retention);
    litryn_document_semantics_release(s->composed);
    litryn_story_store_destroy(s->stories);
    litryn_effect_cache_destroy(s->effects);
    litryn_text_layout_reuse_destroy(s->reuse);
    reuse_slot *slots = s->story_reuse.data;
    for (size_t i = 0; i < s->story_reuse.length; ++i)
    {
        litryn_text_layout_reuse_destroy(slots[i].store);
        litryn_text_layout_reuse_destroy(slots[i].sizing);
        litryn_deallocate(s->allocator, slots[i].id, slots[i].id_bytes, 1);
    }
    litryn_vector_destroy(&s->story_reuse);
#endif
    litryn_vector_destroy(&s->composed_reads);
    litryn_vector_destroy(&s->composed_missing);
    litryn_held_text_destroy(&s->composed_text);
    litryn_vector_destroy(&s->composed_problems);
    litryn_vector_destroy(&s->kept_style);
    if (s->flow_counts)
    {
        litryn_deallocate(s->allocator, s->flow_counts, s->flow_capacity * sizeof(unsigned),
                          _Alignof(unsigned));
    }
    litryn_native_page_marks_release(&s->flow_marks);
    litryn_publication_pictures_release(&s->pictures);
    if (s->flow_places)
    {
        litryn_deallocate(s->allocator, s->flow_places,
                          s->flow_place_capacity * sizeof(litryn_publishing_text_place),
                          _Alignof(litryn_publishing_text_place));
    }
    if (s->flow_wraps)
    {
        litryn_deallocate(s->allocator, s->flow_wraps,
                          s->flow_wrap_capacity * sizeof(litryn_publishing_anchor_wrap),
                          _Alignof(litryn_publishing_anchor_wrap));
    }
    if (s->flow_grown)
    {
        litryn_deallocate(s->allocator, s->flow_grown, s->flow_grown_capacity * sizeof(int64_t),
                          _Alignof(int64_t));
    }
#if LITRYN_NATIVE_RASTER
    for (size_t i = 0; i < s->resource_count; ++i)
    {
        litryn_raster_image_destroy(s->resources[i]);
    }
    if (s->resources)
    {
        litryn_deallocate(s->allocator, s->resources, s->resource_capacity * sizeof(*s->resources),
                          _Alignof(litryn_raster_image *));
    }
#endif
    drop_frontend(s);
    litryn_source_destroy(s->source);
    litryn_deallocate(s->caller, s, sizeof(*s), _Alignof(litryn_live_session));
}

litryn_live_state litryn_live_get(const litryn_live_session *s)
{
    return s ? s->state : (litryn_live_state){0};
}

litryn_result litryn_live_frontend_prepare(litryn_live_session *s)
{
    if (!s)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return s->state.derived ? LITRYN_OK : canonical(s);
}

size_t litryn_live_syntax_problem_count(const litryn_live_session *s)
{
    return s && s->state.derived ? litryn_syntax_tree_diagnostic_count(s->syntax) : 0;
}

litryn_result litryn_live_syntax_problem(const litryn_live_session *s, size_t index,
                                         litryn_syntax_diagnostic *out)
{
    if (!s || !s->state.derived || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_syntax_tree_diagnostic(s->syntax, index, out);
}

const litryn_source *litryn_live_source(const litryn_live_session *s)
{
    return s ? s->source : NULL;
}

const litryn_semantic_index *litryn_live_semantics(const litryn_live_session *s,
                                                   litryn_u64 revision)
{
    return s && s->composed && s->composed_revision == revision
               ? litryn_document_semantics_index(s->composed)
               : NULL;
}

void litryn_live_book_paths(const litryn_live_session *s, const char **book, const char **own)
{
    const bool within = s && s->book_main;
    *book = within ? s->book_main : NULL;
    *own = within ? s->book_own : NULL;
}

const litryn_library_book *litryn_live_book(const litryn_live_session *s)
{
    return s && (s->book.count || s->book_report.outcome != LITRYN_PUBLISHING_READY) ? &s->book
                                                                                     : NULL;
}

const litryn_publishing_report *litryn_live_book_refusal(const litryn_live_session *s)
{
    return s && s->book_report.outcome != LITRYN_PUBLISHING_READY ? &s->book_report : NULL;
}

const litryn_authored_result *litryn_live_authored(const litryn_live_session *s)
{
    return s ? document_authored(s) : NULL;
}

static litryn_result association(const litryn_live_session *s, litryn_u64 epoch,
                                 litryn_u64 revision)
{
    if (!s || !epoch || epoch != s->state.epoch)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return revision == s->state.revision ? LITRYN_OK : LITRYN_ERROR_REVISION_MISMATCH;
}

/* The problems a revision's own text holds: its syntax diagnostics and the issues its lowering
 * located (a heading inside a formatting command, say). */
static litryn_result source_problems(const litryn_syntax_tree *syntax,
                                     const litryn_authored_result *authored, size_t *out)
{
    size_t count = litryn_syntax_tree_diagnostic_count(syntax);
    const size_t nodes = litryn_authored_result_node_count(authored);
    for (size_t i = 0; i < nodes; ++i)
    {
        litryn_authored_node_info info;
        const litryn_result r =
            litryn_authored_result_node(authored, (litryn_authored_handle){(litryn_u32)i}, &info);
        if (r != LITRYN_OK)
        {
            return r;
        }
        count += info.issue_count;
    }
    *out = count;
    return LITRYN_OK;
}

/* The problems of `source` parsed on its own, detached from any session. */
static litryn_result detached_problems(litryn_allocator allocator, const litryn_source *source,
                                       size_t *out)
{
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_result r = litryn_token_stream_create(allocator, &tokens);
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(allocator, &syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(tokens, source, litryn_source_revision(source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_lower_full(allocator, source, syntax, (litryn_source_id){11103},
                                       &authored);
    }
    if (r == LITRYN_OK)
    {
        r = source_problems(syntax, authored, out);
    }
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    return r;
}

/* A planned commitment never writes source that does not parse (AGENTS: complete staged
 * transactions, failed ones unobservable): the bytes `edits` would make are lexed, parsed and
 * lowered on their own, detached from the session, before anything commits, and `*out_parses` is
 * false when they hold more problems than the current revision. Source typing is no plan and
 * keeps whatever bytes it writes. */
static litryn_result planned_source_parses(litryn_live_session *s, const litryn_source_edit *edits,
                                           size_t count, bool *out_parses)
{
    *out_parses = !count;
    if (!count)
    {
        return LITRYN_OK; /* No edit commits nothing: nothing to parse. */
    }
    s->limited = false;
    size_t before = 0;
    /* The main file's own lowering on both sides (a book's included files are not reparsed). */
    litryn_result r = s->state.derived ? source_problems(s->syntax, s->authored, &before)
                                       : detached_problems(s->allocator, s->source, &before);
    size_t length = s->state.source_length;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        if (edits[i].delete_length > length ||
            edits[i].insert_length > SIZE_MAX - (length - edits[i].delete_length))
        {
            r = LITRYN_ERROR_OVERFLOW;
        }
        else
        {
            length = length - edits[i].delete_length + edits[i].insert_length;
        }
    }
    unsigned char *bytes = NULL;
    if (r == LITRYN_OK && length)
    {
        r = litryn_allocate(s->allocator, length, 1, (void **)&bytes);
    }
    size_t from = 0;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t to = i < count ? edits[i].start : s->state.source_length;
        if (to < from || to > s->state.source_length || to - from > length - at)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (to > from)
        {
            r = litryn_source_copy(s->source, s->state.revision, from, to - from, bytes + at);
            at += to - from;
        }
        if (r == LITRYN_OK && i < count)
        {
            if (edits[i].insert_length > length - at)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            if (edits[i].insert_length)
            {
                memcpy(bytes + at, edits[i].insert, edits[i].insert_length);
            }
            at += edits[i].insert_length;
            from = to + edits[i].delete_length;
        }
    }
    litryn_source *source = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_source_create(s->allocator, bytes, length, &source);
    }
    if (bytes)
    {
        litryn_deallocate(s->allocator, bytes, length, 1);
    }
    size_t after = 0;
    if (r == LITRYN_OK)
    {
        r = detached_problems(s->allocator, source, &after);
    }
    litryn_source_destroy(source);
    *out_parses = r == LITRYN_OK && after <= before;
    /* Its storage counts against the session's, as a measurement's does: at the quota the plan is
     * refused as a limit, nothing committed. */
    return s->limited ? LITRYN_ERROR_LIMIT : r;
}

litryn_result litryn_live_apply_structural(litryn_live_session *s, litryn_u64 epoch,
                                           litryn_u64 revision, const litryn_source_edit *edits,
                                           size_t count, litryn_live_update *out)
{
    litryn_result r = association(s, epoch, revision);
    bool hazard = false;
    if (r == LITRYN_OK)
    {
        r = litryn_source_comment_prefix_hazard(s->source, revision, edits, count, &hazard);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return hazard ? LITRYN_ERROR_INVALID_ARGUMENT
                  : litryn_live_apply_planned(s, epoch, revision, edits, count, out);
}

litryn_result litryn_live_apply_planned(litryn_live_session *s, litryn_u64 epoch,
                                        litryn_u64 revision, const litryn_source_edit *edits,
                                        size_t count, litryn_live_update *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r == LITRYN_OK && (!out || (count && !edits)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool parses = false;
    if (r == LITRYN_OK)
    {
        r = planned_source_parses(s, edits, count, &parses);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return parses ? litryn_live_apply(s, epoch, revision, edits, count, out)
                  : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* A book transaction's other files, as many as it changes: one allocation of each file's
 * change, its staged module and its digests before and after. */
typedef struct staged_files
{
    litryn_live_file_change *changes;
    litryn_library_module **modules;
    unsigned char (*digests)[2][32];
    size_t count, capacity, bytes;
} staged_files;

static void staged_release(staged_files *f)
{
    for (size_t i = 0; f && i < f->count; ++i)
    {
        litryn_library_module_release(f->modules[i]);
    }
}

/* Room for `count` files, none staged; LITRYN_ERROR_OVERFLOW when they cannot be counted. */
static litryn_result staged_open(litryn_live_session *s, size_t count, staged_files *out)
{
    *out = (staged_files){0};
    const size_t each = sizeof(*out->changes) + sizeof(*out->modules) + sizeof(*out->digests);
    if (!count || count > SIZE_MAX / each)
    {
        return count ? LITRYN_ERROR_OVERFLOW : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *block = NULL;
    const litryn_result r = litryn_allocate(s->allocator, count * each,
                                            _Alignof(litryn_live_file_change), (void **)&block);
    if (r != LITRYN_OK)
    {
        return r;
    }
    out->changes = (litryn_live_file_change *)(void *)block;
    out->modules = (litryn_library_module **)(void *)(block + count * sizeof(*out->changes));
    out->digests = (unsigned char (*)[2][32])(
        void *)(block + count * (sizeof(*out->changes) + sizeof(*out->modules)));
    out->capacity = count;
    out->bytes = count * each;
    return LITRYN_OK;
}

static void staged_close(litryn_live_session *s, staged_files *f)
{
    if (f->changes)
    {
        litryn_deallocate(s->allocator, f->changes, f->bytes, _Alignof(litryn_live_file_change));
    }
    *f = (staged_files){0};
}

/* Each other file's new module, made before commitment from its bank bytes and edits. */
static litryn_result stage_files(litryn_live_session *s, const litryn_live_file_edit *files,
                                 size_t file_count, bool replay, staged_files *out)
{
    out->count = 0;
    if (file_count > out->capacity || (file_count && !files))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < file_count; ++i)
    {
        const litryn_live_file_edit *f = files + i;
        const litryn_library_module *module =
            f->path ? litryn_library_bank_find(s->libraries, f->path) : NULL;
        for (size_t k = 0; module && k < i; ++k)
        {
            module = strcmp(files[k].path, f->path) ? module : NULL; /* One entry per file. */
        }
        if (!module || !f->digest || !f->count || !f->edits)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const litryn_library_view view = litryn_library_module_view(module);
        if (memcmp(view.digest, f->digest, sizeof(view.digest)))
        {
            r = LITRYN_ERROR_REVISION_MISMATCH;
            break;
        }
        const litryn_u64 at = litryn_source_revision(view.source);
        const size_t length = litryn_source_length(view.source);
        size_t next = length;
        size_t end = 0;
        for (size_t k = 0; r == LITRYN_OK && k < f->count; ++k)
        {
            const litryn_source_edit e = f->edits[k];
            if (e.start > length || e.delete_length > length - e.start ||
                (e.insert_length && !e.insert) ||
                (k && (e.start < end || e.start <= f->edits[k - 1].start)) ||
                e.insert_length > SIZE_MAX / 2 - next)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            end = e.start + e.delete_length;
            next = next - e.delete_length + e.insert_length;
        }
        bool hazard = false;
        if (r == LITRYN_OK && !replay)
        {
            r = litryn_source_comment_prefix_hazard(view.source, at, f->edits, f->count, &hazard);
        }
        if (r == LITRYN_OK && (hazard || next > s->policy.source_bytes))
        {
            r = hazard ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_ERROR_LIMIT;
        }
        unsigned char *bytes = NULL;
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(s->allocator, next + 1, 1, (void **)&bytes);
        }
        size_t old_at = 0;
        size_t new_at = 0;
        for (size_t k = 0; r == LITRYN_OK && k <= f->count; ++k)
        {
            const size_t stop = k == f->count ? length : f->edits[k].start;
            r = litryn_source_copy(view.source, at, old_at, stop - old_at, bytes + new_at);
            new_at += stop - old_at;
            if (r == LITRYN_OK && k != f->count)
            {
                if (f->edits[k].insert_length)
                {
                    memcpy(bytes + new_at, f->edits[k].insert, f->edits[k].insert_length);
                }
                new_at += f->edits[k].insert_length;
                old_at = stop + f->edits[k].delete_length;
            }
        }
        litryn_library_module *staged = NULL;
        if (r == LITRYN_OK)
        {
            r = litryn_library_bank_stage(s->libraries, f->path, bytes, next, &staged);
        }
        if (bytes)
        {
            litryn_deallocate(s->allocator, bytes, next + 1, 1);
        }
        if (r == LITRYN_OK)
        {
            const size_t n = out->count++;
            out->modules[n] = staged;
            memcpy(out->digests[n][0], view.digest, sizeof(view.digest));
            memcpy(out->digests[n][1], litryn_library_module_view(staged).digest, 32);
            out->changes[n] = (litryn_live_file_change){
                .path = f->path,
                .source = view.source,
                .before = out->digests[n][0],
                .after = out->digests[n][1],
                .edits = f->edits,
                .count = f->count,
            };
        }
    }
    if (r != LITRYN_OK)
    {
        staged_release(out);
        out->count = 0;
    }
    return r;
}

static litryn_result apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                           const litryn_source_edit *edits, size_t count,
                           const litryn_live_file_edit *files, size_t file_count, bool replay,
                           litryn_live_update *out);

/* A book transaction never writes a file that does not parse, as a planned commitment never
 * writes source that does not (planned_source_parses): each staged file's new bytes, lexed,
 * parsed and lowered on their own, hold no more problems than its bytes now. */
static litryn_result staged_files_parse(litryn_live_session *s, const staged_files *staged,
                                        bool *out_parses)
{
    *out_parses = true;
    s->limited = false;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && *out_parses && i < staged->count; ++i)
    {
        size_t before = 0;
        size_t after = 0;
        r = detached_problems(s->allocator, staged->changes[i].source, &before);
        r = r == LITRYN_OK
                ? detached_problems(s->allocator,
                                    litryn_library_module_view(staged->modules[i]).source, &after)
                : r;
        *out_parses = r == LITRYN_OK && after <= before;
    }
    return s->limited ? LITRYN_ERROR_LIMIT : r;
}

static bool is_blank(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
}

void litryn_live_restored_caret(litryn_live_session *s, litryn_u64 revision, size_t start,
                                size_t end)
{
    /* The whitespace on either side of it, which a paragraph break leaves unshown: at most a
     * window's, as a caret needs no more. */
    size_t space[2] = {0, 0};
    unsigned char window[64];
    const size_t length = litryn_source_length(s->source);
    const size_t before = start < sizeof(window) ? start : sizeof(window);
    const size_t after = length - end < sizeof(window) ? length - end : sizeof(window);
    if (litryn_source_copy(s->source, revision, start - before, before, window) == LITRYN_OK)
    {
        while (space[0] < before && is_blank(window[before - 1 - space[0]]))
        {
            ++space[0];
        }
    }
    if (litryn_source_copy(s->source, revision, end, after, window) == LITRYN_OK)
    {
        while (space[1] < after && is_blank(window[space[1]]))
        {
            ++space[1];
        }
    }
    s->post =
        (litryn_authored_edit_post_selection){.source_id = {11103},
                                              .revision = revision,
                                              .start = start,
                                              .length = end - start,
                                              .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .kind = LITRYN_AUTHORED_EDIT_POST_RESTORED,
                                              .space_before = space[0],
                                              .space_after = space[1]};
}

litryn_result litryn_live_apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                const litryn_source_edit *edits, size_t count,
                                litryn_live_update *out)
{
    return apply(s, epoch, revision, edits, count, NULL, 0, false, out);
}

litryn_result litryn_live_apply_book(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                     const litryn_source_edit *edits, size_t count,
                                     const litryn_live_file_edit *files, size_t file_count,
                                     bool replay, litryn_live_update *out)
{
    litryn_result r = association(s, epoch, revision);
    bool hazard = false;
    if (r == LITRYN_OK && (!count || !file_count))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* A transaction changes this file and another. */
    }
    if (r == LITRYN_OK && !replay)
    {
        r = litryn_source_comment_prefix_hazard(s->source, revision, edits, count, &hazard);
    }
    /* The Source's new bytes parse as a planned commitment's must; an Undo or Redo restores bytes
     * that were there, and is not reparsed. Each other file's are checked once staged (apply). */
    bool parses = true;
    if (r == LITRYN_OK && !replay && !hazard)
    {
        r = planned_source_parses(s, edits, count, &parses);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return hazard || !parses
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : apply(s, epoch, revision, edits, count, files, file_count, replay, out);
}

/* An edit the authored update made as one splice inside a story's text, one item for one, extends
 * the statement it continues; any other edit ends it until the next publication states anew. */
static void state_local_edit(litryn_document_local_edit *local, const litryn_text_transition *t,
                             const litryn_authored_update_measurement *work)
{
    const bool one = work->body_spliced && work->full_lower_calls == 0 && work->body_count == 1 &&
                     work->body_made == 1;
    if (!local->stated || local->revision != t->old_revision || !one || !t->count ||
        (local->edited &&
         (local->root_child != work->body_story || local->item != work->body_first)))
    {
        local->stated = false;
        return;
    }
    /* The bytes this transaction changed, in its old revision and its new. */
    const litryn_text_change *first = &t->changes[0];
    const litryn_text_change *last = &t->changes[t->count - 1];
    const litryn_i64 difference = (litryn_i64)t->new_length - (litryn_i64)t->old_length;
    const size_t old_end = last->old_start + last->old_length;
    const size_t new_end = (size_t)((litryn_i64)old_end + difference);
    if (!local->edited)
    {
        local->start = first->old_start;
        local->end = new_end;
    }
    else
    {
        /* The bytes changed before, moved by this transaction, with its own. */
        const size_t end = local->end >= old_end
                               ? (size_t)((litryn_i64)local->end + difference)
                               : (local->end > first->old_start ? new_end : local->end);
        local->start = first->old_start < local->start ? first->old_start : local->start;
        local->end = end > new_end ? end : new_end;
    }
    local->edited = true;
    local->root_child = work->body_story;
    local->item = work->body_first;
    local->source += difference;
    local->revision = t->new_revision;
}

static litryn_result apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                           const litryn_source_edit *edits, size_t count,
                           const litryn_live_file_edit *files, size_t file_count, bool replay,
                           litryn_live_update *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!out || (count && !edits))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s->state.authored_spliced == SIZE_MAX || s->state.authored_full_lowerings == SIZE_MAX ||
        s->state.canonical == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count > s->policy.edits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count > SIZE_MAX / sizeof(litryn_text_change))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t size = s->state.source_length;
    size_t removed = 0;
    size_t inserted = 0;
    size_t end = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit e = edits[i];
        if (e.start > size || e.delete_length > size - e.start || (e.insert_length && !e.insert) ||
            (i && (e.start < end || e.start <= edits[i - 1].start)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (e.insert_length > SIZE_MAX - inserted)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        if (e.insert_length > s->policy.edit_bytes - inserted)
        {
            return LITRYN_ERROR_LIMIT;
        }
        inserted += e.insert_length;
        removed += e.delete_length;
        end = e.start + e.delete_length;
    }
    if (inserted > SIZE_MAX - (size - removed))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (size - removed > s->policy.source_bytes ||
        inserted > s->policy.source_bytes - (size - removed))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_text_change *changes = NULL;
    s->limited = false;
    const size_t bytes = count * sizeof(*changes);
    if (count)
    {
        r = litryn_allocate(s->allocator, bytes, _Alignof(litryn_text_change), (void **)&changes);
    }
    if (r != LITRYN_OK)
    {
        return s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    for (size_t i = 0; i < count; ++i)
    {
        changes[i] =
            (litryn_text_change){edits[i].start, edits[i].delete_length, edits[i].insert_length};
    }
    /* A book transaction's other files are staged whole before anything commits. */
    staged_files held = {0};
    staged_files *staged = NULL;
    if (file_count)
    {
        r = staged_open(s, file_count, &held);
        if (r == LITRYN_OK)
        {
            staged = &held;
            r = stage_files(s, files, file_count, replay, staged);
            bool parses = true;
            if (r == LITRYN_OK && !replay)
            {
                r = staged_files_parse(s, staged, &parses);
                r = r == LITRYN_OK && !parses ? LITRYN_ERROR_INVALID_ARGUMENT : r;
                if (r != LITRYN_OK)
                {
                    staged_release(staged);
                }
            }
            if (r != LITRYN_OK)
            {
                staged_close(s, staged);
                staged = NULL;
            }
        }
        if (r != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, changes, bytes, _Alignof(litryn_text_change));
            return s->limited ? LITRYN_ERROR_LIMIT : r;
        }
    }
    /* Whether these edits keep the release fallback's held marks, read before they commit. */
    const bool faces = faces_edit_kept(s, revision, edits, count);
    /* Application history/projection preparation joins this same commit point;
     * visual plans cannot bypass it. Reference hosts have no participant. */
    void *ticket = NULL;
    if (s->policy.commit.prepare)
    {
        r = s->policy.commit.prepare(s->policy.commit.user, s->source, edits, count,
                                     staged ? staged->changes : NULL, staged ? staged->count : 0,
                                     &ticket);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_source_apply(s->source, revision, edits, count);
        if (s->policy.commit.finish)
        {
            s->policy.commit.finish(s->policy.commit.user, ticket,
                                    r == LITRYN_OK &&
                                        litryn_source_revision(s->source) != revision);
        }
    }
    if (staged)
    {
        /* Installed in the same commit, before the book recomposes from every file. */
        const bool committed = r == LITRYN_OK && litryn_source_revision(s->source) != revision;
        for (size_t i = 0; i < staged->count; ++i)
        {
            if (committed)
            {
                litryn_library_bank_install(s->libraries, staged->changes[i].path,
                                            staged->modules[i]);
            }
            else
            {
                litryn_library_module_release(staged->modules[i]);
            }
        }
        if (committed)
        {
            s->flow_valid = false;
            s->flow_ready = false;
        }
        staged_close(s, staged);
    }
    if (r != LITRYN_OK)
    {
        litryn_deallocate(s->allocator, changes, bytes, _Alignof(litryn_text_change));
        return s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    const litryn_u64 next = litryn_source_revision(s->source);
    litryn_live_update result = {.committed = next != revision, .revision = next};
    s->state.revision = next;
    s->state.source_length = litryn_source_length(s->source);
    if (result.committed)
    {
        s->post = (litryn_authored_edit_post_selection){0};
        litryn_text_transition t = {revision, next, size, s->state.source_length, changes, count};
        litryn_syntax_evidence *evidence = NULL;
        if (s->state.derived)
        {
            r = litryn_token_stream_update(s->tokens, s->source, &t);
            if (r == LITRYN_OK)
            {
                r = litryn_syntax_tree_update_evidenced(s->syntax, s->source, s->tokens, &t,
                                                        &evidence);
            }
            litryn_authored_result *authored = NULL;
            litryn_authored_sidecar *sidecar = NULL;
            litryn_authored_update_measurement work = {0};
            if (r == LITRYN_OK)
            {
                r = litryn_authored_update(s->authored, s->sidecar, s->source, s->syntax,
                                           (litryn_source_id){11103}, &t, evidence, &authored,
                                           &sidecar, &work);
            }
            if (r == LITRYN_OK)
            {
                state_local_edit(&s->local, &t, &work);
                s->local.stated &= !file_count; /* Another file's text is no story's item. */
                /* A splice inside one story's text that replaced and made no Lua body leaves every
                 * Lua body's bytes as they were: the digest of the Lua reached holds. */
                if (s->lua_known && s->lua_revision == t.old_revision && work.body_spliced &&
                    !work.full_lower_calls && !work.storage.lua_bodies_replaced && !file_count &&
                    !s->policy.native->paragraph_edits_full)
                {
                    s->lua_revision = t.new_revision;
                }
                /* So does it the fallback's marks when it changed no character a list lacks. */
                if (faces && s->faces.revision == t.old_revision && work.body_spliced &&
                    !work.full_lower_calls && !file_count)
                {
                    s->faces.revision = t.new_revision;
                }
                litryn_authored_sidecar_destroy(s->sidecar);
                litryn_authored_result_destroy(s->authored);
                s->authored = authored;
                s->sidecar = sidecar;
                if (work.full_lower_calls != 0)
                {
                    ++s->state.authored_full_lowerings;
                    ++s->authored_lineage;
                }
                else
                {
                    ++s->state.authored_spliced;
                }
            }
        }
        else
        {
            r = LITRYN_ERROR_REVISION_MISMATCH;
        }
        litryn_syntax_evidence_destroy(evidence);
        if (r != LITRYN_OK)
        {
            result.canonical = true;
            s->limited = false;
            r = canonical(s);
        }
        if (r == LITRYN_OK)
        {
            r = recompose(s);
        }
        result.derived_status = s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    litryn_deallocate(s->allocator, changes, bytes, _Alignof(litryn_text_change));
    *out = result;
    return LITRYN_OK;
}

#if LITRYN_NATIVE_RASTER
/* The page and box an existing image `#N` shows of its PDF (its `pdf-page:` and `pdf-box:`, which
 * an update keeps), so its new placement is checked at that page's size. */
static void placed_page(const litryn_publishing *graph, const litryn_publishing_image *request,
                        litryn_publishing_resource *file)
{
    litryn_publishing_view view;
    if (request->id[0] != '#' || litryn_publishing_get(graph, &view) != LITRYN_OK)
    {
        return;
    }
    size_t node = 0;
    for (const char *c = request->id + 1; *c >= '0' && *c <= '9' && node < SIZE_MAX / 10; ++c)
    {
        node = node * 10 + (size_t)(*c - '0');
    }
    for (size_t i = 0; i < view.image_count; ++i)
    {
        if (view.images[i].node == node && view.images[i].resource < view.resource_count)
        {
            file->pdf_page = view.resources[view.images[i].resource].pdf_page;
            file->pdf_box = view.resources[view.images[i].resource].pdf_box;
        }
    }
}
#endif

litryn_result litryn_live_image_apply(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                      litryn_publishing_image_operation operation,
                                      const litryn_publishing_image *request, const void *png,
                                      size_t length, litryn_live_update *out, bool compact_source)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!request || !out || !s->policy.editable || (!png != !length) ||
        operation < LITRYN_PUBLISHING_IMAGE_CREATE || operation > LITRYN_PUBLISHING_IMAGE_UPDATE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > s->policy.edit_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->limited = false;
    r = litryn_live_frontend_prepare(s);
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK)
    {
        r = graph_build(s, (litryn_source_id){11103}, &graph);
    }
    if (r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_image image = *request;
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *staged = NULL;
    litryn_raster_image *resolved = NULL;
    if (r == LITRYN_OK)
    {
        r = resource_stage(s, image.digest, png, length, &staged, &resolved);
        if (r == LITRYN_OK)
        {
            /* A placement that cannot be materialized refuses before anything commits: the
             * file's header gives its natural size, as the graph will read it. */
            const litryn_raster_view resource = litryn_raster_image_view(resolved);
            /* Its acquired path's ending; a PDF places its first page's crop box. */
            image.format = resource.format == LITRYN_RASTER_JPEG   ? LITRYN_PUBLISHING_JPEG
                           : resource.format == LITRYN_RASTER_PDF  ? LITRYN_PUBLISHING_PDF
                           : resource.format == LITRYN_RASTER_SVG  ? LITRYN_PUBLISHING_SVG
                           : resource.format == LITRYN_RASTER_TIFF ? LITRYN_PUBLISHING_TIFF
                                                                   : LITRYN_PUBLISHING_PNG;
            litryn_publishing_resource file = {0};
            if (r == LITRYN_OK && operation == LITRYN_PUBLISHING_IMAGE_UPDATE)
            {
                placed_page(graph.result, request, &file);
            }
            r = litryn_publishing_resource_read(s->allocator, resource.encoded,
                                                resource.encoded_bytes, &file);
            /* A drawing's text is set in the document's declared faces: one they do not set
             * would be refused at the image (3115), so it is refused here, nothing committed. */
            litryn_publishing_view placing;
            r = r == LITRYN_OK && resource.format == LITRYN_RASTER_SVG
                    ? litryn_publishing_get(graph.result, &placing)
                    : r;
            r = r == LITRYN_OK && resource.format == LITRYN_RASTER_SVG &&
                        !litryn_publishing_svg_text_set(placing.fonts, placing.font_count,
                                                        resource.drawing)
                    ? LITRYN_ERROR_INVALID_ARGUMENT
                    : r;
            litryn_publishing_image_box box;
            r = r == LITRYN_OK ? litryn_publishing_image_materialize(&image, &file, &box) : r;
        }
    }
#else
    if (r == LITRYN_OK)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
#endif
    char bytes[8192];
    litryn_publishing_image_plan plan;
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_image_edit(graph.result, s->source, (litryn_source_id){11103},
                                         revision, operation, &image, bytes, sizeof(bytes), &plan,
                                         compact_source);
    }
    litryn_publishing_report_destroy(&graph);
#if LITRYN_NATIVE_RASTER
    /* A new resource's source names a project path, whose bytes must be there when it resolves.
     * Supplied before commit: a refused commit leaves one unreferenced file, never a dangling path.
     */
    char located[LITRYN_PUBLISHING_RESOURCE_PATH_SIZE];
    bool supplied = false;
    if (r == LITRYN_OK && length)
    {
        litryn_library_asset present;
        litryn_publishing_resource_path(image.digest, image.format, located, sizeof(located));
        if (!litryn_library_bank_asset(s->libraries, located, &present))
        {
            size_t rows = 0;
            const uint32_t *outline = resolved ? litryn_publication_outline(resolved, &rows) : NULL;
            r = litryn_library_bank_supply_image(s->libraries, located, png, length, outline, rows);
            supplied = r == LITRYN_OK;
        }
    }
#endif
    litryn_live_update update;
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply_structural(s, epoch, revision, plan.edits, plan.count, &update);
    }
#if LITRYN_NATIVE_RASTER
    if (r != LITRYN_OK && supplied)
    {
        litryn_library_bank_remove_asset(s->libraries, located);
    }
#endif
#if LITRYN_NATIVE_RASTER
    const bool transferred = r == LITRYN_OK && staged;
    if (transferred)
    {
        /* resource_stage reserved this slot before source commitment. This
         * transfer cannot fail, even if the committed frontend is unavailable. */
        s->resources[s->resource_count++] = staged;
        staged = NULL;
    }
    inventory_finish(s, transferred);
    litryn_raster_image_destroy(staged);
#endif
    if (r == LITRYN_OK)
    {
        *out = update;
    }
    return s->limited && r != LITRYN_OK ? LITRYN_ERROR_LIMIT : r;
}

static void native_report_copy(litryn_live_session *s, litryn_live_report *report,
                               const litryn_native_report *native_report)
{
    const litryn_live_phase phases[] = {LITRYN_LIVE_PROJECTION,      LITRYN_LIVE_NATIVE_LAYOUT,
                                        LITRYN_LIVE_NATIVE_OUTLINES, LITRYN_LIVE_NATIVE_INSPECTION,
                                        LITRYN_LIVE_SERIALIZATION,   LITRYN_LIVE_READY};
    report->phase = phases[native_report->phase];
    report->layout_phase = native_report->layout.phase;
    memcpy(report->cpu_us, native_report->cpu_us, sizeof(report->cpu_us));
    report->selected_lines = native_report->layout.selected_lines;
    report->line_usage_count = native_report->layout.line_usage_count;
    report->provider_calls = native_report->layout.provider_calls;
    report->total_shaper_calls = native_report->layout.total_shaper_calls;
    memcpy(report->line_usage, native_report->layout.line_usage, sizeof(report->line_usage));
    report->adjusted_spaces = native_report->layout.adjusted_spaces;
    report->expanded_fragments = native_report->layout.expanded_fragments;
    report->tracked_pairs = native_report->layout.tracked_pairs;
    report->optical_edges = native_report->layout.optical_edges;
    report->overfull_lines = native_report->layout.overfull_lines;
    report->automatic_candidates = native_report->layout.automatic_candidates;
    report->automatic_breaks = native_report->layout.automatic_breaks;
    report->unavailable_language_spans = native_report->layout.unavailable_language_spans;
    report->optimized = native_report->layout.optimized;
    report->optimizer_states = native_report->layout.optimizer_states;
    report->optimizer_edges = native_report->layout.optimizer_edges;
    report->optimizer_certified = native_report->layout.optimizer_certified;
    report->optimizer_exact = native_report->layout.optimizer_exact;
    memcpy(report->search_details, native_report->layout.search_details,
           sizeof(report->search_details));
    report->total_overflow = native_report->layout.total_overflow;
    report->composition_configured = native_report->layout.configured;
    report->composition_unavailable = native_report->layout.unavailable_policy;
    report->logical_start = native_report->layout.logical_start;
    report->logical_length = native_report->layout.logical_length;
    report->shaper_calls = native_report->layout.shaping.work.shaper_calls;
    report->outline_calls = native_report->bounds.calls;
    report->regions = native_report->regions;
    report->query_bytes = native_report->query_bytes;
    report->packet_bytes = native_report->packet_bytes;
    report->svg_bytes = native_report->svg_bytes;
    report->kept_units = native_report->kept_units;
    report->native_has_origin = false;
    if (native_report->has_origin)
    {
        locate_at(s, report, native_report->origin);
    }
    if (native_report->hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report->publishing_hint = native_report->hint;
    }
}

#ifdef LITRYN_TEXT_OPTIMIZER
/* Fills `out` with each story's final-pass store, or with its sizing-pass store
 * when `sizing` is set. Both follow one slot lifecycle. */
/* Each store this session makes numbers its paragraphs in its own range, so an identity names
 * one store's paragraph wherever its results meet: 2^40 identities a store, a width no session
 * reaches (a store past it only gives none). */
static void identities(litryn_live_session *s, litryn_paragraph_reuse *store)
{
    const litryn_u64 width = UINT64_C(1) << 40;
    if (s->stores_made < (UINT64_MAX >> 40) - 1)
    {
        ++s->stores_made;
        litryn_text_layout_reuse_identities(store, s->stores_made * width,
                                            s->stores_made * width + width - 1);
    }
    else
    {
        litryn_text_layout_reuse_identities(store, 0, 0);
    }
}

/* Whether a slot holds the stores of the story `id`. */
static bool slot_is(const reuse_slot *slot, const char *id)
{
    return slot->id && !strcmp(slot->id, id);
}

static litryn_result story_stores(litryn_live_session *s, const litryn_publishing_view *graph,
                                  bool sizing, litryn_paragraph_reuse **out)
{
    if (!s->story_reuse.element_size)
    {
        const litryn_result r = litryn_vector_init(&s->story_reuse, s->allocator,
                                                   sizeof(reuse_slot), _Alignof(reuse_slot));
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    reuse_slot *slots = s->story_reuse.data;
    for (size_t i = 0; i < s->story_reuse.length; ++i)
    {
        bool retained = false;
        for (size_t j = 0; j < graph->story_count && !retained; ++j)
        {
            retained = slot_is(&slots[i], graph->stories[j].id);
        }
        if (!retained || s->story_fonts != s->fonts || !s->policy.native->reuse_plans)
        {
            litryn_text_layout_reuse_destroy(slots[i].store);
            litryn_text_layout_reuse_destroy(slots[i].sizing);
            slots[i].store = slots[i].sizing = NULL;
            litryn_deallocate(s->allocator, slots[i].id, slots[i].id_bytes, 1);
            slots[i].id = NULL;
            slots[i].id_bytes = 0;
        }
    }
    s->story_fonts = s->fonts;
    if (!s->policy.native->reuse_plans)
    {
        return LITRYN_OK;
    }
    for (size_t j = 0; j < graph->story_count; ++j)
    {
        size_t slot = SIZE_MAX;
        slots = s->story_reuse.data;
        for (size_t i = 0; i < s->story_reuse.length; ++i)
        {
            if (slots[i].store && slot_is(&slots[i], graph->stories[j].id))
            {
                slot = i;
                break;
            }
        }
        if (slot == SIZE_MAX)
        {
            for (size_t i = 0; i < s->story_reuse.length; ++i)
            {
                if (!slots[i].store)
                {
                    slot = i;
                    break;
                }
            }
            if (slot == SIZE_MAX)
            {
                const reuse_slot empty = {0};
                const litryn_result grown = litryn_vector_append(&s->story_reuse, &empty, 1);
                if (grown != LITRYN_OK)
                {
                    return grown;
                }
                slots = s->story_reuse.data;
                slot = s->story_reuse.length - 1;
            }
            const size_t bytes = strlen(graph->stories[j].id) + 1;
            char *id = NULL;
            litryn_result r = litryn_allocate(s->allocator, bytes, 1, (void **)&id);
            if (r == LITRYN_OK)
            {
                r = litryn_text_layout_reuse_create(s->allocator, &slots[slot].store);
                if (r != LITRYN_OK)
                {
                    litryn_deallocate(s->allocator, id, bytes, 1);
                }
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            identities(s, slots[slot].store);
            memcpy(id, graph->stories[j].id, bytes);
            litryn_deallocate(s->allocator, slots[slot].id, slots[slot].id_bytes, 1);
            slots[slot].id = id;
            slots[slot].id_bytes = bytes;
        }
        if (sizing && !slots[slot].sizing)
        {
            litryn_result r = litryn_text_layout_reuse_create(s->allocator, &slots[slot].sizing);
            if (r != LITRYN_OK)
            {
                return r;
            }
            identities(s, slots[slot].sizing);
            /* The final pass finds what sizing searched, and sizing what the final passes did,
             * since the two keys of a position-free paragraph are equal (disjoint identities). */
            litryn_text_layout_reuse_partner(slots[slot].store, slots[slot].sizing);
        }
        out[j] = sizing ? slots[slot].sizing : slots[slot].store;
    }
    return LITRYN_OK;
}

/* A document holding maths, or Lua that may generate it, composes with its faces and then the
 * host's maths face (LANGUAGE §7): one provider per base, made once and kept as the declared
 * sets are. */
#define MATHS_TRY(x) \
    do \
    { \
        const litryn_result maths_try_ = (x); \
        if (maths_try_ != LITRYN_OK) \
        { \
            return maths_try_; \
        } \
    } while (0)

/* Whether the document sets maths: written in it, or possibly generated by Lua. */
static litryn_result holds_maths(const litryn_live_session *s, const litryn_publishing_view *graph,
                                 bool *holds)
{
    const litryn_authored_result *authored = document_authored(s);
    *holds = false;
    const size_t count = litryn_authored_result_node_count(authored);
    for (size_t i = 0; i < count && !*holds; ++i)
    {
        litryn_authored_node_info info;
        const litryn_authored_handle h = {(litryn_u32)i};
        MATHS_TRY(litryn_authored_result_node(authored, h, &info));
        litryn_authored_construct_info construct = {0};
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            MATHS_TRY(litryn_authored_result_construct(authored, h, &construct));
        }
        *holds = info.kind == LITRYN_AUTHORED_MATH || info.kind == LITRYN_AUTHORED_LUA ||
                 construct.core_form == LITRYN_AUTHORED_CORE_EQUATION;
        /* Lua may generate maths (`doc.math`, `doc.equation`): a \\command body holding it. */
        for (size_t k = 0; !*holds && k < info.origin_count; ++k)
        {
            litryn_authored_origin origin;
            MATHS_TRY(litryn_authored_result_origin(authored, h, k, &origin));
            *holds = origin.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY;
        }
    }
    /* A used library's Lua likewise (its setup or a command's body), as the CLI decides. */
    for (size_t i = 0; i < graph->use_count && !*holds; ++i)
    {
        const litryn_library_view library = litryn_library_module_view(graph->uses[i].module);
        *holds = litryn_authored_handle_is_valid(library.setup) ||
                 litryn_command_manifest_has_lua(library.manifest);
    }
    return LITRYN_OK;
}

litryn_result litryn_live_release_uses(const litryn_live_session *s,
                                       const litryn_publishing_view *graph, const char **names,
                                       size_t cap, size_t *count, bool *maths,
                                       litryn_live_fallback_use *fallback, size_t fallback_cap,
                                       size_t *fallback_count)
{
    if (!s || !graph || !count || !maths || (cap && !names) || !fallback_count ||
        (fallback_cap && !fallback))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t families = litryn_font_catalogue_family_count();
    bool *named = NULL;
    litryn_font_catalogue_set *sets = NULL;
    bool any = false;
    *fallback_count = 0;
    litryn_result r =
        litryn_allocate(s->allocator, families * sizeof(bool), _Alignof(bool), (void **)&named);
    r = r == LITRYN_OK ? litryn_allocate(s->allocator, families * sizeof(*sets),
                                         _Alignof(litryn_font_catalogue_set), (void **)&sets)
                       : r;
    if (r == LITRYN_OK)
    {
        r = litryn_font_catalogue_named(s->allocator, document_authored(s), s->source, s->libraries,
                                        graph->font_count ? graph : NULL, named, &any);
    }
    if (r == LITRYN_OK && s->release_base)
    {
        r = litryn_font_catalogue_fallback(s->allocator, document_authored(s), s->release_base,
                                           s->policy.document.baseline.font_family,
                                           s->policy.document.baseline.font_family_length,
                                           s->source, s->libraries, named, sets, &any);
    }
    *count = 0;
    for (size_t f = 0; r == LITRYN_OK && f < families; ++f)
    {
        if (named[f] && *count < cap)
        {
            names[*count] = litryn_font_catalogue_family_at(f)->name;
        }
        *count += named[f];
        if (s->release_base && sets[f].count && *fallback_count < fallback_cap)
        {
            litryn_live_fallback_use *use = &fallback[*fallback_count];
            *use = (litryn_live_fallback_use){.family = litryn_font_catalogue_family_at(f)->name,
                                              .characters = sets[f].count};
            size_t n = 0;
            for (size_t i = 0; i < sets[f].count && i < LITRYN_FONT_CATALOGUE_SAMPLE; ++i)
            {
                n += litryn_utf8_encode_scalar(sets[f].first[i], (unsigned char *)use->sample + n);
            }
        }
        *fallback_count += s->release_base && sets[f].count;
    }
    if (named)
    {
        litryn_deallocate(s->allocator, named, families * sizeof(bool), _Alignof(bool));
    }
    if (sets)
    {
        litryn_deallocate(s->allocator, sets, families * sizeof(*sets),
                          _Alignof(litryn_font_catalogue_set));
    }
    return r == LITRYN_OK ? holds_maths(s, graph, maths) : r;
}

static void faces_drop(litryn_live_session *s)
{
    const size_t families = litryn_font_catalogue_family_count();
    litryn_vector_destroy(&s->faces.lists);
    if (s->faces.named)
    {
        litryn_deallocate(s->allocator, s->faces.named, 2 * families * sizeof(bool),
                          _Alignof(bool));
    }
    s->faces = (faces_held){0};
}

/* Whether bytes are whole UTF-8 holding no character the held lists lack (a control lacks none). */
typedef struct faces_scan
{
    const litryn_live_session *s;
    litryn_utf8_decoder decoder;
    bool lacked;
} faces_scan;

static litryn_result faces_bytes(void *user, const unsigned char *bytes, size_t length)
{
    faces_scan *f = user;
    for (size_t i = 0; i < length && !f->lacked; ++i)
    {
        if (bytes[i] < 0x80u && !f->decoder.need)
        {
            f->lacked =
                litryn_font_catalogue_lacked(f->s->faces.base, &f->s->faces.lists, bytes[i]);
            continue;
        }
        if (litryn_utf8_decode_byte(&f->decoder, bytes[i]))
        {
            f->lacked = litryn_font_catalogue_lacked(f->s->faces.base, &f->s->faces.lists,
                                                     litryn_utf8_decoded_scalar(&f->decoder));
        }
        f->lacked = f->lacked || !f->decoder.valid;
    }
    return LITRYN_OK;
}

/* Whether edits of `revision` change no character the held lists lack: each removed range and
 * each inserted text whole UTF-8 of characters every list holds, between an ASCII byte (or the
 * start) and a byte that begins a character (or the end), so no character across an edge
 * changes either. */
static bool faces_edit_kept(const litryn_live_session *s, litryn_u64 revision,
                            const litryn_source_edit *edits, size_t count)
{
    if (!s->faces.held || s->faces.revision != revision || s->policy.native->paragraph_edits_full)
    {
        return false;
    }
    const size_t length = litryn_source_length(s->source);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit *e = &edits[i];
        faces_scan f = {.s = s, .decoder = {.valid = true}};
        unsigned char edge[2] = {0, 0};
        if ((e->start &&
             litryn_source_copy(s->source, revision, e->start - 1, 1, edge) != LITRYN_OK) ||
            (e->start + e->delete_length < length &&
             litryn_source_copy(s->source, revision, e->start + e->delete_length, 1, edge + 1) !=
                 LITRYN_OK) ||
            edge[0] >= 0x80u || (edge[1] >= 0x80u && edge[1] < 0xC0u) ||
            (e->delete_length &&
             litryn_source_visit(s->source, revision, e->start, e->delete_length, faces_bytes,
                                 &f) != LITRYN_OK) ||
            f.lacked || f.decoder.need)
        {
            return false;
        }
        f = (faces_scan){.s = s, .decoder = {.valid = true}};
        (void)faces_bytes(&f, e->insert, e->insert_length);
        if (f.lacked || f.decoder.need)
        {
            return false;
        }
    }
    return true;
}

/* The release fallback's families the text needs, marked in named[] after the families the
 * document names: the held marks when the edits since the last scan were stated kept and its
 * inputs are the same, else a scan, which is held. Under verify a held answer is scanned too and
 * must equal it. */
static litryn_result faces_fallback(litryn_live_session *s, const litryn_font_opentype *base,
                                    bool *named, bool *any)
{
    const size_t families = litryn_font_catalogue_family_count();
    litryn_vector lists = {0};
    litryn_result r = litryn_font_catalogue_lists(
        s->allocator, document_authored(s), s->policy.document.baseline.font_family,
        s->policy.document.baseline.font_family_length, s->source, s->libraries, &lists);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_u64 bank = s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    const litryn_u64 revision = litryn_source_revision(s->source);
    s->faces_kept = s->faces.held && s->faces.revision == revision && s->faces.base == base &&
                    s->faces.bank == bank && s->faces.lists.length == lists.length &&
                    !memcmp(s->faces.lists.data, lists.data, lists.length) &&
                    !memcmp(s->faces.named, named, families * sizeof(bool)) &&
                    !s->policy.native->paragraph_edits_full;
    const bool verify = s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    if (s->faces_kept)
    {
        memcpy(named, s->faces.marked, families * sizeof(bool));
        *any = s->faces.any;
        litryn_vector_destroy(&lists);
        if (!verify)
        {
            return LITRYN_OK;
        }
        bool *scanned = NULL;
        bool again = false;
        r = litryn_allocate(s->allocator, families * sizeof(bool), _Alignof(bool),
                            (void **)&scanned);
        if (r == LITRYN_OK)
        {
            memcpy(scanned, s->faces.named, families * sizeof(bool));
            r = litryn_font_catalogue_fallback_of(s->allocator, base, &s->faces.lists, s->source,
                                                  s->libraries, scanned, NULL, &again);
        }
        /* The verify control: a held answer the scan does not give refuses the selection. */
        if (r == LITRYN_OK && (again != *any || memcmp(scanned, named, families * sizeof(bool))))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (scanned)
        {
            litryn_deallocate(s->allocator, scanned, families * sizeof(bool), _Alignof(bool));
        }
        return r;
    }
    faces_drop(s);
    bool *held = NULL;
    r = litryn_allocate(s->allocator, 2 * families * sizeof(bool), _Alignof(bool), (void **)&held);
    if (r == LITRYN_OK)
    {
        memcpy(held, named, families * sizeof(bool));
        r = litryn_font_catalogue_fallback_of(s->allocator, base, &lists, s->source, s->libraries,
                                              named, NULL, any);
    }
    if (r != LITRYN_OK)
    {
        if (held)
        {
            litryn_deallocate(s->allocator, held, 2 * families * sizeof(bool), _Alignof(bool));
        }
        litryn_vector_destroy(&lists);
        return r;
    }
    memcpy(held + families, named, families * sizeof(bool));
    s->faces = (faces_held){.held = true,
                            .revision = revision,
                            .bank = bank,
                            .base = base,
                            .lists = lists,
                            .named = held,
                            .marked = held + families,
                            .any = *any};
    return LITRYN_OK;
}

/* The release's faces the document uses join `chosen`, after its faces, as the CLI adds them: each
 * catalogue family it names whose faces are loaded, in catalogue order, then the maths face when
 * it holds maths. */
static litryn_result release_fonts(litryn_live_session *s, const litryn_publishing_view *graph,
                                   litryn_font_opentype **chosen)
{
    const litryn_live_native_policy *native = s->policy.native;
    const size_t families = litryn_font_catalogue_family_count();
    unsigned char *key = NULL;
    MATHS_TRY(litryn_allocate(s->allocator, families + 1, 1, (void **)&key));
    memset(key, 0, families + 1);
    bool any = false;
    litryn_result r = LITRYN_OK;
    if (native->catalogue)
    {
        bool *named = NULL;
        r = litryn_allocate(s->allocator, families * sizeof(bool), _Alignof(bool), (void **)&named);
        if (r == LITRYN_OK)
        {
            r = litryn_font_catalogue_named(s->allocator, document_authored(s), s->source,
                                            s->libraries, graph->font_count ? graph : NULL, named,
                                            &any);
        }
        bool fallback = false;
        if (r == LITRYN_OK)
        {
            /* The release fallback's families the text needs after its lists. */
            r = faces_fallback(s, *chosen, named, &fallback);
            any = any || fallback;
            s->release_base = *chosen;
        }
        for (size_t f = 0; r == LITRYN_OK && any && f < families; ++f)
        {
            const litryn_font_catalogue_family *family = litryn_font_catalogue_family_at(f);
            bool complete = named[f];
            for (size_t i = 0; complete && i < family->count; ++i)
            {
                complete = native->catalogue[family->first + i].length != 0;
            }
            if (named[f] && !complete && native->load_catalogue)
            {
                native->load_catalogue(native->load_catalogue_user, f);
                complete = true;
                for (size_t i = 0; complete && i < family->count; ++i)
                {
                    complete = native->catalogue[family->first + i].length != 0;
                }
            }
            key[f] = complete;
        }
        if (named)
        {
            litryn_deallocate(s->allocator, named, families * sizeof(bool), _Alignof(bool));
        }
    }
    bool holds = false;
    if (r == LITRYN_OK && (native->math_font.length || native->load_math_font))
    {
        r = holds_maths(s, graph, &holds);
    }
    if (r == LITRYN_OK && holds && !native->math_font.length)
    {
        native->load_math_font(native->load_math_font_user);
    }
    key[families] = holds && native->math_font.length;
    bool joins = key[families];
    for (size_t f = 0; f < families && !joins; ++f)
    {
        joins = key[f];
    }
    for (size_t i = 0; r == LITRYN_OK && joins && i < s->font_set_count; ++i)
    {
        if (s->font_sets[i].base == *chosen && !memcmp(s->font_sets[i].release, key, families + 1))
        {
            *chosen = s->font_sets[i].fonts;
            joins = false;
        }
    }
    if (r == LITRYN_OK && joins && s->font_set_count == s->font_set_capacity)
    {
        const size_t at = s->font_set_count;
        const size_t grown = at ? at * 2 : 4;
        font_set *next = NULL;
        r = at > SIZE_MAX / 2 / sizeof(font_set)
                ? LITRYN_ERROR_OVERFLOW
                : litryn_allocate(s->allocator, grown * sizeof(font_set), _Alignof(font_set),
                                  (void **)&next);
        if (r == LITRYN_OK)
        {
            if (at)
            {
                memcpy(next, s->font_sets, at * sizeof(font_set));
                litryn_deallocate(s->allocator, s->font_sets,
                                  s->font_set_capacity * sizeof(font_set), _Alignof(font_set));
            }
            s->font_sets = next;
            s->font_set_capacity = grown;
        }
    }
    litryn_font_opentype *with = NULL;
    if (r == LITRYN_OK && joins)
    {
        bool *named = NULL;
        r = litryn_allocate(s->allocator, families * sizeof(bool), _Alignof(bool), (void **)&named);
        for (size_t f = 0; r == LITRYN_OK && f < families; ++f)
        {
            named[f] = key[f];
        }
        if (r == LITRYN_OK)
        {
            r = litryn_font_catalogue_provider(
                s->allocator, ++s->font_identities + 1, *chosen, named, native->catalogue,
                key[families] ? native->math_font : (litryn_font_resource){0}, &with);
        }
        if (named)
        {
            litryn_deallocate(s->allocator, named, families * sizeof(bool), _Alignof(bool));
        }
    }
    if (r == LITRYN_OK && with)
    {
        s->font_sets[s->font_set_count++] =
            (font_set){.fonts = with, .base = *chosen, .release = key};
        *chosen = with;
        return LITRYN_OK;
    }
    litryn_deallocate(s->allocator, key, families + 1, 1);
    return r;
}

#undef MATHS_TRY

static void face_key(const litryn_publishing_font *f, unsigned char key[FACE_KEY])
{
    memcpy(key, f->digest, 32);
    const litryn_u32 parts[4] = {f->weight, f->width, f->italic, f->index};
    for (size_t i = 0; i < 4; ++i)
    {
        for (size_t b = 0; b < 4; ++b)
        {
            key[32 + i * 4 + b] = (unsigned char)(parts[i] >> (8 * b));
        }
    }
}

/* The last ready composition's occurrences, which the compile's speculation tries first. Cache-off
 * stays the independent cold route. */
static void expected_fields(const litryn_live_session *s, litryn_publication_compile_request *q)
{
    const bool ready = s->flow_ready && s->policy.native->reuse_plans;
    q->expected_counts = ready ? s->flow_counts : NULL;
    q->expected_count = ready ? s->flow_count : 0;
    q->expected_after = ready ? s->flow_counts + s->flow_count : NULL;
    q->expected_after_count = ready ? s->flow_after_count : 0;
    q->expected_marks = ready ? s->flow_marks.marks : NULL;
    q->expected_mark_count = ready ? s->flow_marks.count : 0;
    q->expected_grown = ready ? s->flow_grown : NULL;
    q->expected_grown_count = ready ? s->flow_grown_count : 0;
    q->expected_places = s->flow_places;
    q->expected_place_count = s->flow_place_count;
    q->expected_placed = ready;
    q->expected_wraps = s->flow_valid && s->flow_wrap_count && s->policy.native->reuse_plans;
}

/* The graph at the occurrences the compile's speculation tries first, for a complete
 * publication whose last ready composition continued a flow, grew a frame or placed text, stood
 * no object with a wrap and evaluated no calls: its composition then reads no other graph
 * (litryn_publication_compile_request.counted). The control takes the minimum graph. */
static litryn_result fonts_graph(litryn_live_session *s, bool complete, bool trusted,
                                 litryn_publishing_report *out)
{
    litryn_publication_compile_request q = {0};
    expected_fields(s, &q);
    litryn_publishing_occurrences at;
    litryn_publication_compile_expected(&q, &at);
    s->font_counted = complete && q.expected_placed && !q.expected_wraps && !s->flow_calls &&
                      (q.expected_count || q.expected_grown_count || q.expected_place_count) &&
                      !s->policy.native->paragraph_edits_full;
    if (s->font_counted)
    {
        const litryn_result r = litryn_preview_graph_composing(
            s->allocator, s->source, (litryn_source_id){11103}, document_authored(s), &at,
            s->libraries, trusted, NULL, out);
        /* Counts that no longer fit the source refuse as invalid (a flow added or taken away):
         * the minimum graph then stands, and says what refuses. */
        if ((r != LITRYN_OK && r != LITRYN_ERROR_INVALID_ARGUMENT) ||
            (r == LITRYN_OK && out->outcome == LITRYN_PUBLISHING_READY))
        {
            return r;
        }
        litryn_publishing_destroy(out->result);
        *out = (litryn_publishing_report){0};
        s->font_counted = false;
    }
    return litryn_preview_graph_composing(s->allocator, s->source, (litryn_source_id){11103},
                                          document_authored(s), NULL, s->libraries, trusted, NULL,
                                          out);
}

/* Under verify, the faces the minimum graph declares must be those the counted graph read. */
static litryn_result fonts_counted_verify(litryn_live_session *s, bool trusted,
                                          const litryn_publishing_view *counted)
{
    litryn_publishing_report minimum = {0};
    litryn_result r = litryn_preview_graph_composing(
        s->allocator, s->source, (litryn_source_id){11103}, document_authored(s), NULL,
        s->libraries, trusted, NULL, &minimum);
    litryn_publishing_view view = {0};
    r = r == LITRYN_OK && minimum.outcome == LITRYN_PUBLISHING_READY
            ? litryn_publishing_get(minimum.result, &view)
            : (r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r);
    r = r == LITRYN_OK && view.font_count != counted->font_count ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                 : r;
    for (size_t k = 0; r == LITRYN_OK && k < counted->font_count; ++k)
    {
        unsigned char a[FACE_KEY], b[FACE_KEY];
        face_key(&counted->fonts[k], a);
        face_key(&view.fonts[k], b);
        r = memcmp(a, b, FACE_KEY) ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    litryn_publishing_destroy(minimum.result);
    return r;
}

/* Which faces this source composes with: what it declares, else the host's. Bytes are found by
 * digest, so two families of one file and a restored Undo reuse one provider. Declared faces do
 * not depend on occurrence counts, so the graph a complete publication composes with serves
 * (fonts_graph). */
static litryn_result fonts_select(litryn_live_session *s, bool complete, litryn_live_report *report)
{
    s->faces_kept = false;
    litryn_publishing_report_destroy(&s->font_graph);
    s->font_graph = (litryn_publishing_report){0};
    litryn_publishing_report graph = {0};
    bool trusted = false;
    litryn_result r = lua_reached_trusted(s, &trusted);
    r = r == LITRYN_OK ? fonts_graph(s, complete, trusted, &graph) : r;
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK && graph.result)
    {
        r = litryn_publishing_get(graph.result, &view);
    }
    if (r == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY && s->font_counted &&
        s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = fonts_counted_verify(s, trusted, &view);
    }
    if (r == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY)
    {
        litryn_font_opentype *chosen = s->policy.native->fonts;
        if (view.font_count)
        {
            chosen = NULL;
            for (size_t i = 0; i < s->font_set_count && !chosen; ++i)
            {
                bool same = !s->font_sets[i].base && s->font_sets[i].count == view.font_count;
                for (size_t k = 0; same && k < view.font_count; ++k)
                {
                    unsigned char key[FACE_KEY];
                    face_key(&view.fonts[k], key);
                    same = !memcmp(s->font_sets[i].digests + k * FACE_KEY, key, FACE_KEY);
                }
                chosen = same ? s->font_sets[i].fonts : NULL;
            }
            if (!chosen)
            {
                size_t failed = SIZE_MAX;
                const size_t at = s->font_set_count;
                /* Room for one more set and its digests, before its provider exists. */
                unsigned char *digests = NULL;
                r = view.font_count > SIZE_MAX / FACE_KEY
                        ? LITRYN_ERROR_OVERFLOW
                        : litryn_allocate(s->allocator, view.font_count * FACE_KEY, 1,
                                          (void **)&digests);
                if (r == LITRYN_OK && at == s->font_set_capacity)
                {
                    const size_t grown = at ? at * 2 : 4;
                    font_set *next = NULL;
                    r = at > SIZE_MAX / 2 / sizeof(font_set)
                            ? LITRYN_ERROR_OVERFLOW
                            : litryn_allocate(s->allocator, grown * sizeof(font_set),
                                              _Alignof(font_set), (void **)&next);
                    if (r == LITRYN_OK)
                    {
                        if (at)
                        {
                            memcpy(next, s->font_sets, at * sizeof(font_set));
                            litryn_deallocate(s->allocator, s->font_sets,
                                              s->font_set_capacity * sizeof(font_set),
                                              _Alignof(font_set));
                        }
                        s->font_sets = next;
                        s->font_set_capacity = grown;
                    }
                }
                litryn_font_opentype_reason reason = LITRYN_FONT_OPENTYPE_USABLE;
                if (r == LITRYN_OK)
                {
                    /* A face whose file cannot be used is set in the host's default family's
                     * (LANGUAGE "Problems and their stand-ins"). */
                    r = litryn_publication_declared_fonts(
                        s->allocator, ++s->font_identities + 1, &view, s->libraries,
                        s->policy.native->fonts, &failed, &reason, &chosen);
                }
                if (r == LITRYN_ERROR_INVALID_ARGUMENT && failed < view.font_count)
                {
                    locate_at(s, report, view.fonts[failed].declaration);
                    report->publishing_hint =
                        reason == LITRYN_FONT_OPENTYPE_COLOUR ? LITRYN_PUBLISHING_HINT_FONT_COLOUR
                        : reason == LITRYN_FONT_OPENTYPE_AXIS ? LITRYN_PUBLISHING_HINT_FONT_AXIS
                                                              : LITRYN_PUBLISHING_HINT_FONT_REFUSED;
                }
                if (r == LITRYN_OK)
                {
                    s->font_sets[at] =
                        (font_set){.fonts = chosen, .digests = digests, .count = view.font_count};
                    for (size_t k = 0; k < view.font_count; ++k)
                    {
                        face_key(&view.fonts[k], digests + k * FACE_KEY);
                    }
                    ++s->font_set_count;
                }
                else if (digests)
                {
                    litryn_deallocate(s->allocator, digests, view.font_count * FACE_KEY, 1);
                }
            }
        }
        if (r == LITRYN_OK && chosen)
        {
            r = release_fonts(s, &view, &chosen);
        }
        if (r == LITRYN_OK)
        {
            s->fonts = chosen;
        }
    }
    if (r == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY)
    {
        s->font_graph = graph;
    }
    else
    {
        litryn_publishing_report_destroy(&graph);
    }
    return r;
}

/* The session's shaping cache, made at its first composition. NULL where it could not be made:
 * each layout then makes its own, and answers are the same. */
static litryn_typesetting_harfbuzz_cache *session_shaping(litryn_live_session *s)
{
    if (!s->shaping)
    {
        (void)litryn_typesetting_harfbuzz_cache_create(s->allocator, &s->shaping);
    }
    return s->shaping;
}

static litryn_result session_stores(void *user, const litryn_publishing_view *graph, bool sizing,
                                    litryn_paragraph_reuse **out)
{
    return story_stores(user, graph, sizing, out);
}

/* The session's half of a complete publication: the shared route composes, and this
 * retains its resolved occurrences and reports it through the session vocabulary. */
static void graph_geometry_diagnostic(litryn_live_report *report)
{
    static const char message[] =
        "this declaration takes an absolute Length such as 6in or a whole number, in "
        "range: a Ratio or Relative needs a containing measure and em a font size, and "
        "neither exists here";
    report->document.diagnostic = (const unsigned char *)message;
    report->document.runtime.diagnostic_length = sizeof(message) - 1;
}

/* An evaluation's report as the live report's, its diagnostic held by the session past the
 * publication that found it, whole, until the session prepares again. Without room for it, the
 * report keeps no diagnostic, and the preparation fails as the allocation does. */
static litryn_result report_document(litryn_live_session *s, litryn_live_report *report,
                                     const litryn_document_report *from)
{
    report->document = *from;
    report->document.text = (litryn_held_text){0};
    report->document.diagnostic = NULL;
    report->document.runtime.diagnostic_length = 0;
    s->report_diagnostic.length = 0;
    const size_t length = from->runtime.diagnostic_length;
    litryn_result r =
        length ? litryn_vector_append(&s->report_diagnostic, from->diagnostic, length) : LITRYN_OK;
    r = r == LITRYN_OK && length ? litryn_vector_append(&s->report_diagnostic, "", 1) : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    report->document.diagnostic = length ? s->report_diagnostic.data : NULL;
    report->document.runtime.diagnostic_length = length;
    return LITRYN_OK;
}

/* Records the files `graph` reads, composed from `revision`; on failure none is recorded. */
/* Adds each call to no command the publication stood in that the semantic index does not list
 * (one in an artwork's text, which no story's index reaches), as litryn compile names it. */
static void unindexed_unknown(litryn_live_report *report,
                              const litryn_native_publication_report *produced,
                              const litryn_semantic_index *semantics)
{
    const size_t met =
        produced->unknown_count < sizeof(produced->unknown) / sizeof(produced->unknown[0])
            ? produced->unknown_count
            : sizeof(produced->unknown) / sizeof(produced->unknown[0]);
    const size_t room = sizeof(report->semantic_issues) / sizeof(report->semantic_issues[0]);
    const litryn_semantic_issue *listed = semantics->issues.data;
    for (size_t i = 0; i < met && report->semantic_issue_count < room; ++i)
    {
        const litryn_semantic_issue *issue = &produced->unknown[i];
        bool indexed = false;
        for (size_t k = 0; k < semantics->issues.length && !indexed; ++k)
        {
            indexed = listed[k].kind == issue->kind &&
                      listed[k].origin.source_entry == issue->origin.source_entry &&
                      listed[k].origin.start == issue->origin.start;
        }
        if (!indexed)
        {
            report->semantic_issues[report->semantic_issue_count++] = *issue;
        }
    }
}

static void composed_reads(litryn_live_session *s, const litryn_publishing *graph,
                           litryn_u64 revision)
{
    litryn_publishing_view view;
    litryn_result r = litryn_publishing_get(graph, &view);
    if (r == LITRYN_OK && !s->composed_reads.element_size)
    {
        r = litryn_vector_init(&s->composed_reads, s->allocator, sizeof(const char *),
                               _Alignof(const char *));
    }
    if (r == LITRYN_OK)
    {
        litryn_vector_clear(&s->composed_reads);
    }
    for (size_t i = 0; r == LITRYN_OK && i < view.resource_count; ++i)
    {
        const char *path = NULL;
        r = litryn_held_text_copy(&s->composed_text, view.resources[i].path, &path);
        r = r == LITRYN_OK ? litryn_vector_append(&s->composed_reads, &path, 1) : r;
    }
    s->composed_reads_revision = r == LITRYN_OK ? revision : 0;
    if (r == LITRYN_OK && view.missing_count)
    {
        for (size_t i = 0; r == LITRYN_OK && i < view.missing_count; ++i)
        {
            litryn_publishing_dependency held;
            r = litryn_publishing_dependency_hold(&s->composed_text, view.missing + i, &held);
            r = r == LITRYN_OK ? litryn_vector_append(&s->composed_missing, &held, 1) : r;
        }
        s->composed_missing_revision = r == LITRYN_OK ? revision : 0;
        s->composed_missing_generation = litryn_library_bank_generation(s->libraries);
    }
    if (r == LITRYN_OK && !s->composed_problems.element_size)
    {
        r = litryn_vector_init(&s->composed_problems, s->allocator,
                               sizeof(litryn_publishing_problem),
                               _Alignof(litryn_publishing_problem));
    }
    if (r == LITRYN_OK)
    {
        litryn_vector_clear(&s->composed_problems);
        r = litryn_vector_append(&s->composed_problems, view.problems, view.problem_count);
        s->composed_graph_problems = view.problem_count;
    }
    s->composed_problems_revision = r == LITRYN_OK ? revision : 0;
}

/* The page each composed problem is marked on (LANGUAGE "Problems and their stand-ins"), as
 * `graph` orders its pages: a left-out object's declared page, a paragraph's frame's page. A mark
 * whose page is not there is no mark. */
static void composed_marks(litryn_live_session *s, const litryn_publishing *graph)
{
    litryn_publishing_view view;
    if (litryn_publishing_get(graph, &view) != LITRYN_OK)
    {
        view = (litryn_publishing_view){0};
    }
    litryn_publishing_problem *problems = s->composed_problems.data;
    for (size_t i = 0; i < s->composed_problems.length; ++i)
    {
        litryn_publishing_problem *p = &problems[i];
        size_t page = SIZE_MAX;
        if (p->marked && p->mark_frame != SIZE_MAX)
        {
            page = p->mark_frame < view.frame_count ? view.frames[p->mark_frame].page : SIZE_MAX;
        }
        for (size_t k = 0; p->marked && p->mark_frame == SIZE_MAX && k < view.page_count; ++k)
        {
            if (view.pages[k].owner == p->mark_owner && view.pages[k].sequence == SIZE_MAX)
            {
                page = k;
                break;
            }
        }
        p->mark_page = page;
        p->marked = p->marked && page < view.page_count;
    }
}

const litryn_semantic_issue *litryn_live_composed_issues(const litryn_live_session *s,
                                                         size_t *count)
{
    const bool current =
        s && s->composed_issues_revision && s->composed_issues_revision == s->state.revision;
    *count = current ? s->composed_issue_count : 0;
    return current ? s->composed_issues : NULL;
}

size_t litryn_live_composed_problem_count(const litryn_live_session *s)
{
    return s && s->composed_problems_revision && s->composed_problems_revision == s->state.revision
               ? s->composed_problems.length
               : 0;
}

size_t litryn_live_graph_problem_count(const litryn_live_session *s)
{
    return litryn_live_composed_problem_count(s) ? s->composed_graph_problems : 0;
}

const litryn_publishing_problem *litryn_live_composed_problem(const litryn_live_session *s,
                                                              size_t index)
{
    return index < litryn_live_composed_problem_count(s)
               ? (const litryn_publishing_problem *)s->composed_problems.data + index
               : NULL;
}

static litryn_result prepare_complete(litryn_live_session *s, litryn_document_request request,
                                      snapshot *p, litryn_live_report *report)
{
    if (!s->policy.editable)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The store follows plan reuse: cache-off stays the independent cold route. */
    if (s->policy.native->reuse_plans && !s->stories)
    {
        const litryn_result created = litryn_story_store_create(
            s->allocator,
            s->policy.native->story_retention_bytes ? s->policy.native->story_retention_bytes
                                                    : LITRYN_PUBLICATION_STORAGE_BYTES / 4,
            &s->stories);
        if (created != LITRYN_OK)
        {
            return created;
        }
    }
    if (s->policy.native->reuse_plans && !s->effects)
    {
        /* Its pixels are the session's memory as the stories' are, under the same bound. */
        const litryn_result created = litryn_effect_cache_create(
            s->allocator, LITRYN_PUBLICATION_STORAGE_BYTES / 4, &s->effects);
        if (created != LITRYN_OK)
        {
            return created;
        }
    }
    /* The edit's end and the caret's ends, whose pages are exact as the viewport's are
     * (PUBLISHING "Pending pages"). */
    size_t sources[3];
    size_t source_count = 0;
    if (s->local.stated && s->local.edited && s->local.revision == request.revision)
    {
        sources[source_count++] = s->local.end;
    }
    if (s->post.revision == request.revision &&
        s->post.source_id.value == request.document.source_id.value)
    {
        sources[source_count++] = s->post.start;
        sources[source_count++] = s->post.start + s->post.length;
    }
    litryn_publication_compile_request q = {
        .document = request,
        .syntax = s->syntax,
        .publication = report->publication,
        .fonts = s->fonts,
        .shaping = session_shaping(s),
        .hyphenation = s->policy.native->hyphenation,
        .projection = s->policy.projection,
        .storage_bytes = s->policy.storage_bytes,
#if LITRYN_NATIVE_RASTER
        .resources = s->resource_count ? s->resources : NULL,
        .resource_count = s->resource_count,
#endif
        .stores = {.user = s, .acquire = session_stores, .reuse = s->policy.native->reuse_plans},
        .stories = s->stories,
        .effects = s->effects,
        .pages = (litryn_publication_reuse)s->policy.native->publication_reuse,
        .exact_pages = s->policy.native->exact_pages,
        .exact_sources = source_count ? sources : NULL,
        .exact_source_count = source_count,
        .painted_pages = litryn_publication_retention_painted(
            s->retention,
            litryn_font_resources_namespace(litryn_font_opentype_resources(s->fonts))),
        .paragraph_edits_full = s->policy.native->paragraph_edits_full,
        .authored_lineage = s->authored_lineage,
        .local = s->local.stated && s->local.revision == request.revision
                     ? s->local
                     : (litryn_document_local_edit){0},
        .faces_kept = s->faces_kept,
        .queries_elsewhere = s->policy.native->queries_elsewhere,
        .inspection_part_regions = s->policy.native->capture_limits
                                       ? s->policy.native->capture_limits->inspection.part_regions
                                       : 0,
        .libraries = s->libraries,
        .minimum = s->font_graph.result && s->policy.native->reuse_plans && !s->font_counted
                       ? &s->font_graph
                       : NULL,
        .counted = s->font_graph.result && s->font_counted ? &s->font_graph : NULL};
    expected_fields(s, &q);
    litryn_publication_compiled compiled = {0};
    litryn_publication_compile_report c = {0};
    litryn_result r = litryn_publication_compile(s->allocator, &q, &compiled, &c);
    /* Every story it evaluated is of this revision: the next edits are stated from it. */
    s->local = (litryn_document_local_edit){
        .stated = true, .since = request.revision, .revision = request.revision};
    report->page_passes = c.page_passes;
    report->wrap_passes = c.wrap_passes;
    litryn_publishing_report_destroy(&s->font_graph);
    s->font_graph = (litryn_publishing_report){0};
    s->composed_missing_revision = 0;
    s->composed_reads_revision = 0;
    litryn_held_text_destroy(&s->composed_text);
    if (!s->composed_missing.element_size)
    {
        /* Allocates nothing: it cannot fail for a valid allocator. */
        (void)litryn_vector_init(&s->composed_missing, s->allocator,
                                 sizeof(litryn_publishing_dependency),
                                 _Alignof(litryn_publishing_dependency));
    }
    litryn_vector_clear(&s->composed_missing);
    litryn_publishing_dependency missed;
    if (c.stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c.graph == LITRYN_PUBLISHING_DEPENDENCY &&
        c.dependency.asset &&
        litryn_publishing_dependency_hold(&s->composed_text, &c.dependency, &missed) == LITRYN_OK &&
        litryn_vector_append(&s->composed_missing, &missed, 1) == LITRYN_OK)
    {
        s->composed_missing_revision = request.revision;
        s->composed_missing_generation =
            s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    }
    if (c.stage == LITRYN_PUBLICATION_COMPILE_GRAPH)
    {
        if (c.graph != LITRYN_PUBLISHING_READY)
        {
            locate_at(s, report, c.origin);
            locate_own_library(s, report, &c.dependency);
            if (c.graph == LITRYN_PUBLISHING_GEOMETRY)
            {
                graph_geometry_diagnostic(report);
            }
            report->publishing_hint = c.hint;
        }
        litryn_publication_compile_report_release(&c);
        return r;
    }
    s->composed_reads_revision = 0;
    s->composed_problems_revision = 0;
    s->composed_issues_revision = 0;
    if (compiled.graph)
    {
        composed_reads(s, compiled.graph, request.revision);
    }
    /* With what composition stood in: a paragraph set without lanes or a span it cannot take. */
    if (s->composed_problems_revision == request.revision &&
        litryn_native_publication_stand_ins(compiled.publication, &s->composed_problems) !=
            LITRYN_OK)
    {
        s->composed_problems_revision = 0;
    }
    if (s->composed_problems_revision == request.revision)
    {
        composed_marks(s, compiled.graph);
    }
    /* Its pictures, taken from the report: this revision's graphs draw them from now on. */
    litryn_publication_pictures_release(&s->pictures);
    s->pictures = c.pictures;
    c.pictures = (litryn_publication_pictures){0};
    s->pictures_revision = compiled.graph && s->pictures.count ? request.revision : 0;
    if (compiled.graph)
    {
        const litryn_semantic_index *semantics = litryn_publication_semantics(&compiled);
        const litryn_semantic_issue *issues = semantics->issues.data;
        report->semantic_issue_count = semantics->issues.length < 8 ? semantics->issues.length : 8;
        litryn_publishing_view placed;
        if (litryn_publishing_get(compiled.graph, &placed) == LITRYN_OK)
        {
            for (size_t i = 0; i < placed.source_story_count; ++i)
            {
                report->flow_unplaced += placed.stories[i].first_frame == SIZE_MAX;
            }
            report->warning_count = placed.warning_count < 16 ? placed.warning_count : 16;
            if (report->warning_count)
            {
                memcpy(report->warnings, placed.warnings,
                       report->warning_count * sizeof(*report->warnings));
            }
            /* Pictures placed past what their pixels print sharply, found in the scene; one a
             * file, at the \image naming it (a figure's alone is listed in Dependencies). */
            const litryn_native_scene *scene =
                compiled.publication ? litryn_native_publication_scene(compiled.publication) : NULL;
            litryn_publishing_warning low[16];
            size_t found = 0;
            const size_t room = 16 - report->warning_count;
            /* Its walk allocates: a failed allocation refuses this publication as any would. */
            const litryn_result walked =
                r == LITRYN_OK && scene && room
                    ? litryn_publication_resolution_warnings(scene, compiled.graph, s->allocator,
                                                             low, NULL, NULL, room, &found)
                    : LITRYN_OK;
            r = walked != LITRYN_OK ? walked : r;
            if (walked == LITRYN_OK)
            {
                for (size_t i = 0; i < found && i < room; ++i)
                {
                    if (low[i].origin.length)
                    {
                        report->warnings[report->warning_count++] = low[i];
                    }
                }
            }
            /* Runs not hyphenated for want of patterns, each where it stands: none in the
             * release, or none to be had until the host retries. */
            const litryn_text_layout_report *laid = &c.produced.total.layout;
            for (size_t i = 0; i < laid->unpatterned_origin_count && report->warning_count < 16;
                 ++i)
            {
                if (laid->unpatterned_origins[i].length)
                {
                    report->warnings[report->warning_count++] =
                        (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_NO_PATTERNS,
                                                    .origin = laid->unpatterned_origins[i]};
                }
            }
            for (size_t i = 0; i < laid->unloaded_origin_count && report->warning_count < 16; ++i)
            {
                if (laid->unloaded_origins[i].length)
                {
                    report->warnings[report->warning_count++] = (litryn_publishing_warning){
                        .kind = LITRYN_PUBLISHING_WARNING_PATTERNS_UNAVAILABLE,
                        .origin = laid->unloaded_origins[i]};
                }
            }
            /* Text whose script's word list could not be had, at its script's first run. */
            for (size_t i = 0; i < laid->undivided_origin_count && report->warning_count < 16; ++i)
            {
                if (laid->undivided_origins[i].length)
                {
                    report->warnings[report->warning_count++] =
                        (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_UNDIVIDED,
                                                    .origin = laid->undivided_origins[i]};
                }
            }
            /* Han text set in the default region's face, at each run. */
            for (size_t i = 0; i < laid->regional_origin_count && report->warning_count < 16; ++i)
            {
                if (laid->regional_origins[i].length)
                {
                    report->warnings[report->warning_count++] = (litryn_publishing_warning){
                        .kind = LITRYN_PUBLISHING_WARNING_REGION_DEFAULT,
                        .origin = laid->regional_origins[i]};
                }
            }
            /* Paragraphs set with lines beyond their tolerance, at each first such line. */
            for (size_t i = 0; i < laid->tolerance_origin_count && report->warning_count < 16; ++i)
            {
                if (laid->tolerance_origins[i].length)
                {
                    report->warnings[report->warning_count++] =
                        (litryn_publishing_warning){.kind = LITRYN_PUBLISHING_WARNING_TOLERANCE,
                                                    .origin = laid->tolerance_origins[i]};
                }
            }
        }
        /* Objects in text whose wraps did not settle: the last composition is shown. */
        if (c.wraps_unsettled && c.unsettled.length && report->warning_count < 16)
        {
            report->warnings[report->warning_count++] = (litryn_publishing_warning){
                .kind = LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, .origin = c.unsettled};
        }
        for (size_t i = 0; i < report->semantic_issue_count; ++i)
        {
            report->semantic_issues[i] = issues[i];
        }
        unindexed_unknown(report, &c.produced, semantics);
        /* A page number read of a page that has none, found once references settled. */
        const size_t room = sizeof(report->semantic_issues) / sizeof(report->semantic_issues[0]);
        for (size_t i = 0;
             i < c.unlabelled_count && i < sizeof(c.unlabelled) / sizeof(c.unlabelled[0]) &&
             report->semantic_issue_count < room;
             ++i)
        {
            report->semantic_issues[report->semantic_issue_count++] = c.unlabelled[i];
        }
        /* Each issue's label held again in the session, which the graph and publication that
         * found them do not outlive: until its next composition. */
        litryn_held_text_destroy(&s->report_names);
        for (size_t i = 0; r == LITRYN_OK && i < report->semantic_issue_count; ++i)
        {
            litryn_semantic_issue *issue = &report->semantic_issues[i];
            r = litryn_held_text_copy(&s->report_names, issue->label, &issue->label);
        }
        /* Listed only when every label is held: a failed copy leaves the rest pointing into
         * what this composition frees. */
        memcpy(s->composed_issues, report->semantic_issues, sizeof(s->composed_issues));
        s->composed_issue_count = r == LITRYN_OK ? report->semantic_issue_count : 0;
        s->composed_issues_revision = r == LITRYN_OK ? request.revision : 0;
    }
    /* Reset per prepare: a removed \\paginate must not leave an earlier outcome behind. */
    s->flow_outcome = c.continuing ? c.flow.outcome : LITRYN_NATIVE_FLOW_READY;
    s->flow_failed = c.continuing ? c.flow.failed : SIZE_MAX;
    /* Sized also when only the places of an artwork's text in text, or of objects in text with a
     * wrap, were settled. */
    if (c.continuing || c.sized)
    {
        const litryn_native_flow_report *flow = &c.flow;
        report->flow_outcome = flow->outcome;
        report->flow_failed = flow->failed;
        report->flow_speculation = (unsigned)c.speculation;
        report->flow_speculation_stops = c.speculation_stops;
        report->flow_passes = flow->passes;
        if (flow->evaluation_refused)
        {
            report->phase = LITRYN_LIVE_EVALUATION;
            const litryn_result held = report_document(s, report, &flow->document);
            r = held != LITRYN_OK ? held : r; /* Its loss is the preparation's failure. */
        }
        if (flow->layout_refused && flow->layout.has_origin)
        {
            /* Layout refused a pass sizing the flow (text no more pages could place, a table's
             * rows): located as the presentation's own refusal is. */
            locate_at(s, report, flow->layout.origin);
            report->publishing_hint = flow->layout.hint;
        }
        if (flow->unavailable_policy)
        {
            report->composition_unavailable = true;
            locate_at(s, report, flow->policy_origin);
        }
        const size_t places = flow->count + flow->after_count;
        if (c.sized && places > s->flow_capacity)
        {
            /* Growing them may fail: then only the next prepare's speculation is lost. */
            unsigned *grown = NULL;
            if (places <= SIZE_MAX / sizeof(unsigned) &&
                litryn_allocate(s->allocator, places * sizeof(unsigned), _Alignof(unsigned),
                                (void **)&grown) == LITRYN_OK)
            {
                if (s->flow_counts)
                {
                    litryn_deallocate(s->allocator, s->flow_counts,
                                      s->flow_capacity * sizeof(unsigned), _Alignof(unsigned));
                }
                s->flow_counts = grown;
                s->flow_capacity = places;
            }
        }
        if (c.sized && flow->grown_count > s->flow_grown_capacity)
        {
            /* As the counts: failing only loses the next prepare's speculation. */
            int64_t *grown = NULL;
            if (flow->grown_count <= SIZE_MAX / sizeof(int64_t) &&
                litryn_allocate(s->allocator, flow->grown_count * sizeof(int64_t),
                                _Alignof(int64_t), (void **)&grown) == LITRYN_OK)
            {
                if (s->flow_grown)
                {
                    litryn_deallocate(s->allocator, s->flow_grown,
                                      s->flow_grown_capacity * sizeof(int64_t), _Alignof(int64_t));
                }
                s->flow_grown = grown;
                s->flow_grown_capacity = flow->grown_count;
            }
        }
        if (c.sized && flow->place_count > s->flow_place_capacity)
        {
            /* As the counts: failing only loses the next prepare's speculation. */
            litryn_publishing_text_place *grown = NULL;
            if (flow->place_count <= SIZE_MAX / sizeof(*grown) &&
                litryn_allocate(s->allocator, flow->place_count * sizeof(*grown),
                                _Alignof(litryn_publishing_text_place),
                                (void **)&grown) == LITRYN_OK)
            {
                if (s->flow_places)
                {
                    litryn_deallocate(s->allocator, s->flow_places,
                                      s->flow_place_capacity * sizeof(*grown),
                                      _Alignof(litryn_publishing_text_place));
                }
                s->flow_places = grown;
                s->flow_place_capacity = flow->place_count;
            }
        }
        if (c.sized && flow->anchor_wrap_count > s->flow_wrap_capacity)
        {
            /* As the counts: failing only loses the graph the session builds again. */
            litryn_publishing_anchor_wrap *grown = NULL;
            if (flow->anchor_wrap_count <= SIZE_MAX / sizeof(*grown) &&
                litryn_allocate(s->allocator, flow->anchor_wrap_count * sizeof(*grown),
                                _Alignof(litryn_publishing_anchor_wrap),
                                (void **)&grown) == LITRYN_OK)
            {
                if (s->flow_wraps)
                {
                    litryn_deallocate(s->allocator, s->flow_wraps,
                                      s->flow_wrap_capacity * sizeof(*grown),
                                      _Alignof(litryn_publishing_anchor_wrap));
                }
                s->flow_wraps = grown;
                s->flow_wrap_capacity = flow->anchor_wrap_count;
            }
        }
        if (c.sized && places <= s->flow_capacity && flow->grown_count <= s->flow_grown_capacity &&
            flow->place_count <= s->flow_place_capacity &&
            flow->anchor_wrap_count <= s->flow_wrap_capacity &&
            litryn_native_page_marks_set(&s->flow_marks, s->allocator, flow->marks.marks,
                                         flow->marks.count) == LITRYN_OK)
        {
            if (flow->place_count)
            {
                memcpy(s->flow_places, flow->places, flow->place_count * sizeof(*flow->places));
            }
            s->flow_place_count = flow->place_count;
            if (flow->anchor_wrap_count)
            {
                memcpy(s->flow_wraps, flow->anchor_wraps,
                       flow->anchor_wrap_count * sizeof(*flow->anchor_wraps));
            }
            s->flow_wrap_count = flow->anchor_wrap_count;
            if (flow->grown_count)
            {
                memcpy(s->flow_grown, flow->grown, flow->grown_count * sizeof(int64_t));
            }
            s->flow_grown_count = flow->grown_count;
            if (places)
            {
                memcpy(s->flow_counts, flow->counts, places * sizeof(unsigned));
            }
            s->flow_count = flow->count;
            s->flow_after_count = flow->after_count;
            s->flow_revision = s->state.revision;
            s->flow_valid = true;
            s->flow_ready = flow->outcome == LITRYN_NATIVE_FLOW_READY;
            s->flow_calls = c.semantic_calls != 0;
        }
        else if (c.sized)
        {
            s->flow_valid = false;
            s->flow_ready = false;
        }
    }
    else
    {
        s->flow_valid = false;
        s->flow_ready = false;
    }
    if (c.stage < LITRYN_PUBLICATION_COMPILE_PRODUCE)
    {
        litryn_publication_compile_report_release(&c);
        return r;
    }
    litryn_native_publication_report produced = c.produced;
    report->stories_evaluated = produced.stories_captured;
    report->stories_retained = produced.stories_retained;
    report->phase = LITRYN_LIVE_EVALUATION;
    const litryn_result held = report_document(s, report, &produced.document);
    r = held != LITRYN_OK ? held : r; /* Its loss is the preparation's failure. */
    if (r == LITRYN_OK || produced.document.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        native_report_copy(s, report, r == LITRYN_OK ? &produced.total : &produced.native);
    }
    litryn_publishing_view graph = {0};
    if (r == LITRYN_OK)
    {
        p->complete = compiled.publication;
        compiled.publication = NULL;
        r = litryn_publishing_get(compiled.graph, &graph);
    }
    if (r == LITRYN_OK && s->policy.native->publication_reuse != LITRYN_PUBLICATION_REUSE_OFF &&
        !s->retention)
    {
        r = litryn_publication_retention_create(s->policy.native->retention_allocator,
                                                &s->retention);
    }
    if (r == LITRYN_OK)
    {
        litryn_native_publication_retain(
            p->complete, s->retention,
            (litryn_publication_reuse)s->policy.native->publication_reuse);
        litryn_native_publication_flat_snapshot(p->complete, s->policy.native->flat_snapshot);
        litryn_native_publication_one_buffer(p->complete, s->policy.native->one_buffer);
        litryn_native_publication_glyph_runs(p->complete, s->policy.native->glyph_runs);
        r = litryn_native_publication_serialize(p->complete, s->policy.native->update_sections,
                                                s->policy.html_bytes, &s->post, &produced.total,
                                                s->policy.native->serialization);
        native_report_copy(s, report, &produced.total);
    }
    if (r == LITRYN_OK)
    {
        litryn_native_scene_view scene;
        r = litryn_native_scene_get(litryn_native_publication_scene(p->complete), &scene);
        if (r == LITRYN_OK)
        {
            p->info = (litryn_live_snapshot){.epoch = report->epoch,
                                             .generation = report->generation,
                                             .revision = report->revision,
                                             .attempt = report->attempt,
                                             .publication = report->publication,
                                             .interaction = scene.interaction,
                                             .inspection = scene.inspection};
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_source(p->complete, &p->info.source,
                                                 &p->info.source_length);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_html(p->complete, &p->info.html, &p->info.html_length);
        }
        const litryn_section_piece *pieces = NULL;
        size_t piece_count = 0;
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_pieces(p->complete, &pieces, &piece_count,
                                                 &p->info.sections_length);
        }
        litryn_vector_destroy(&p->pieces);
        if (r == LITRYN_OK && piece_count)
        {
            r = litryn_vector_init(&p->pieces, s->allocator, sizeof(litryn_live_piece),
                                   _Alignof(litryn_live_piece));
            if (r == LITRYN_OK)
            {
                r = litryn_vector_reserve_exact(&p->pieces, piece_count);
            }
            for (size_t k = 0; r == LITRYN_OK && k < piece_count; ++k)
            {
                const litryn_live_piece piece = {pieces[k].at, pieces[k].length, pieces[k].bytes,
                                                 pieces[k].base64};
                r = litryn_vector_append(&p->pieces, &piece, 1);
            }
        }
        p->info.pieces = p->pieces.data;
        p->info.piece_count = p->pieces.length;
        if (r == LITRYN_OK)
        {
            r = litryn_native_publication_unit_reuse(p->complete, &p->info.unit_reuse,
                                                     &p->info.unit_reuse_count, &p->info.reuse_base,
                                                     &p->info.sections_generation);
        }
    }
    if (r == LITRYN_OK)
    {
        /* Only a publication that is really kept may answer for this revision. */
        litryn_document_semantics_release(s->composed);
        s->composed = litryn_document_semantics_retain(
            litryn_native_publication_semantics_shared(p->complete));
        s->composed_revision = report->revision;
    }
    litryn_publication_compile_report_release(&c);
    litryn_publication_compiled_destroy(&compiled);
    return r;
}
#endif

#ifdef LITRYN_TEXT_OPTIMIZER
static litryn_result measure_frontend(litryn_live_session *s, const litryn_source *source,
                                      litryn_syntax_tree *syntax, litryn_authored_result *authored,
                                      const char *story, litryn_live_measurement *out)
{
    litryn_document_request request = s->policy.document;
    request.document = (litryn_content_document_context){
        .source = source, .authored = authored, .source_id = {11103}};
    request.revision = litryn_source_revision(source);
    request.source_length = litryn_source_length(source);
    request.identity = 1;
    const litryn_publication_compile_request q = {
        .document = request,
        .syntax = syntax,
        .publication = 1,
        .fonts = s->fonts,
        .shaping = session_shaping(s),
        .hyphenation = s->policy.native->hyphenation,
        .projection = s->policy.projection,
        .storage_bytes = s->policy.storage_bytes,
#if LITRYN_NATIVE_RASTER
        .resources = s->resource_count ? s->resources : NULL,
        .resource_count = s->resource_count,
#endif
        .queries_elsewhere = s->policy.native->queries_elsewhere,
        .libraries = s->libraries,
    };
    litryn_publication_compiled compiled = {0};
    litryn_publication_compile_report report = {0};
    litryn_result r = litryn_publication_compile(s->allocator, &q, &compiled, &report);
    litryn_publication_compile_report_release(&report);
    litryn_native_preflight preflight = {0};
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = litryn_native_scene_preflight(litryn_native_publication_scene(compiled.publication),
                                          source, authored, compiled.graph, &preflight);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_get(compiled.graph, &view);
    }
    if (r == LITRYN_OK)
    {
        litryn_live_measurement measured = {.pages = view.page_count};
        for (size_t i = 0; i < view.story_count && i < preflight.stories; ++i)
        {
            if (!strcmp(view.stories[i].id, story))
            {
                measured.found = true;
                measured.overset = (preflight.flags[i] & LITRYN_NATIVE_PROOF_OVERSET) != 0;
                break;
            }
        }
        *out = measured;
    }
    litryn_native_preflight_release(&preflight);
    litryn_publication_compiled_destroy(&compiled);
    return r;
}
#endif

litryn_result litryn_live_measure(litryn_live_session *s, const void *bytes, size_t length,
                                  const char *story, litryn_live_measurement *out)
{
    if (!s || (!bytes && length) || !story || !out || !s->policy.editable)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    s->limited = false;
    litryn_result r = litryn_source_create(s->allocator, bytes, length, &source);
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_create(s->allocator, &tokens);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_create(s->allocator, &syntax);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_token_stream_lex(tokens, source, litryn_source_revision(source));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source));
    }
    if (r == LITRYN_OK && litryn_syntax_tree_diagnostic_count(syntax))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_lower_full(s->allocator, source, syntax, (litryn_source_id){11103},
                                       &authored);
    }
    /* In a book the proposal is the session's own file: measured in its book, every other file
     * read from the bank as the session's own composition reads them (recompose). */
    litryn_library_book book = {0};
    litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
    if (r == LITRYN_OK)
    {
        r = litryn_library_book_compose(s->allocator, source, syntax, (litryn_source_id){11103},
                                        authored, s->libraries, s->book_main,
                                        s->book_main ? s->book_own : NULL, &book, &composed);
    }
    if (r == LITRYN_OK && composed.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = measure_frontend(s, source, syntax, book.authored ? book.authored : authored, story,
                             out);
    }
    litryn_library_book_destroy(&book);
    litryn_publishing_report_destroy(&composed);
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return s->limited ? LITRYN_ERROR_LIMIT : r;
#else
    (void)out;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

/* A document refusal that names where it stands (a declaration, a misplaced \\lua) is located
 * there, in this document's bytes; a library's own offsets are located at its \\use instead. A
 * setup that does not run stands at its \\lua, a call that fails at the call, as the CLI reports
 * them: in a book (one grant runs every file's Lua) at the \\include of the file holding it. */
static void locate_document_refusal(litryn_live_session *s, litryn_live_report *report)
{
    const litryn_document_report *d = &report->document;
    if (d->library)
    {
        return;
    }
    if (d->has_origin)
    {
        locate_at(s, report, d->origin);
    }
    else if (d->outcome == LITRYN_DOCUMENT_SETUP &&
             litryn_authored_handle_is_valid(d->assembly.setup))
    {
        locate_at(s, report, d->assembly.setup_origin);
    }
    else if (d->outcome == LITRYN_DOCUMENT_CALL && d->route_count)
    {
        locate_at(s, report, d->route[0].whole);
    }
    /* Located, it travels as its problem when it is one. */
    if (report->native_has_origin && d->hint != LITRYN_PUBLISHING_HINT_NONE)
    {
        report->publishing_hint = d->hint;
    }
}

static litryn_result prepare_publication(litryn_live_session *s, litryn_u64 epoch,
                                         litryn_u64 revision, litryn_u64 generation,
                                         const char *story_id, litryn_live_report *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!out || !generation || s->candidate.info.publication || (story_id && !*story_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s->state.attempts == UINT64_MAX || s->state.publications == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_live_report report = {.included = "",
                                 .flow_failed = SIZE_MAX,
                                 .epoch = epoch,
                                 .revision = revision,
                                 .generation = generation,
                                 .attempt = ++s->state.attempts,
                                 .publication = ++s->state.publications,
                                 .phase = LITRYN_LIVE_FRONTEND};
    s->limited = false;
    snapshot p = {0};
    if (!s->state.derived)
    {
        r = canonical(s);
    }
    if (r == LITRYN_OK)
    {
        r = recompose(s);
    }
    if (r == LITRYN_OK && s->book_report.outcome != LITRYN_PUBLISHING_READY)
    {
        /* The files it includes did not compose: nothing of the book does. A refusal inside
         * another file of the book names it, with its line and column there. */
        const litryn_publishing_dependency *d = &s->book_report.dependency;
        locate_at(s, &report, s->book_report.origin);
        report.publishing_hint = s->book_report.hint;
        if (d->include && d->kind == LITRYN_PUBLISHING_DEPENDENCY_INCLUDED && d->line)
        {
            report.included = d->path; /* Held by the session's book report. */
            report.included_line = d->line;
            report.included_column = d->column;
        }
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = fonts_select(s, !story_id, &report);
    }
    litryn_publishing_report graph = {0};
    size_t story = SIZE_MAX;
    if (r == LITRYN_OK && story_id)
    {
        /* A focused story uses the occurrences of the publication it is read beside;
         * a complete publication resolves its own graph in the shared route. */
        r = graph_build(s, (litryn_source_id){11103}, &graph);
        if (r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY)
        {
            locate_at(s, &report, graph.origin);
            locate_own_library(s, &report, &graph.dependency);
            if (graph.outcome == LITRYN_PUBLISHING_GEOMETRY)
            {
                graph_geometry_diagnostic(&report);
            }
            report.publishing_hint = graph.hint;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK)
        {
            litryn_publishing_view model;
            r = litryn_publishing_get(graph.result, &model);
            for (size_t i = 0; r == LITRYN_OK && i < model.story_count; ++i)
            {
                if (!strcmp(model.stories[i].id, story_id))
                {
                    story = i;
                    break;
                }
            }
            if (r == LITRYN_OK && story == SIZE_MAX)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_document_request request = s->policy.document;
    /* Before trust the page renders with each Lua call a needs-trust stand-in (LANGUAGE §9);
     * the snapshot is marked so that facts, preflight and proof refuse it (needs_trust). */
    if (r == LITRYN_OK)
    {
        r = needs_trust(s, &request.untrusted);
    }
    else
    {
        request.untrusted = true;
    }
    request.document = (litryn_content_document_context){.source = s->source,
                                                         .authored = document_authored(s),
                                                         .source_id = {11103},
                                                         .publishing = graph.result,
                                                         .story = story_id ? story : 0};
    request.revision = revision;
    request.source_length = s->state.source_length;
    request.identity = report.attempt;
    /* A focused story's graph draws what Lua in text made, as the shared route's does
     * (litryn_document_semantics_pictures): read once more after that Lua has run. */
    litryn_document_semantics *semantics = NULL;
    if (r == LITRYN_OK && story_id && !request.untrusted)
    {
        r = litryn_document_semantics_collect(s->allocator, &request, &semantics);
        request.document.pictures = litryn_document_semantics_pictures(semantics);
    }
    if (r == LITRYN_OK && request.document.pictures)
    {
        litryn_publishing_report drawn = {0};
        r = graph_drawing(s, (litryn_source_id){11103}, request.document.pictures, &drawn);
        if (r == LITRYN_OK && drawn.outcome != LITRYN_PUBLISHING_READY)
        {
            locate_at(s, &report, drawn.origin);
            report.publishing_hint = drawn.hint;
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK)
        {
            litryn_publishing_report_destroy(&graph);
            graph = drawn;
            request.document.publishing = graph.result;
            /* Kept for this revision: its facts and proofs draw them too (graph_drawing). */
            r = litryn_publication_pictures_copy(s->allocator, request.document.pictures,
                                                 &s->pictures);
            s->pictures_revision = r == LITRYN_OK && s->pictures.count ? revision : 0;
        }
        else
        {
            litryn_publishing_report_destroy(&drawn);
        }
    }
    if (r == LITRYN_OK && !story_id)
    {
#ifdef LITRYN_TEXT_OPTIMIZER
        r = prepare_complete(s, request, &p, &report);
        locate_document_refusal(s, &report);
        locate_library_refusal(s, &report);
#else
        r = LITRYN_ERROR_INVALID_ARGUMENT;
#endif
        if (r == LITRYN_OK)
        {
            drop_snapshot(&s->candidate);
            s->candidate = p;
            s->candidate.needs_trust = request.untrusted;
            p = (snapshot){0};
            report.phase = LITRYN_LIVE_READY;
        }
        litryn_publishing_report_destroy(&graph);
        litryn_publishing_report_destroy(&s->font_graph);
        s->font_graph = (litryn_publishing_report){0};
        drop_snapshot(&p);
        report.status = s->limited ? LITRYN_ERROR_LIMIT : r;
        *out = report;
        return LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        report.phase = LITRYN_LIVE_EVALUATION;
        r = litryn_document_evaluate(s->allocator, &request, &report.document);
    }
    if (r == LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_COMPOSITION)
    {
        locate_at(s, &report, report.document.composition.origin);
    }
    if (r == LITRYN_OK)
    {
        locate_document_refusal(s, &report);
    }
    if (r == LITRYN_OK)
    {
        locate_library_refusal(s, &report);
        /* A refusal reports its document outcome with a refused status, as on the complete
         * route; report.phase stays at evaluation. */
        r = litryn_native_document_refusal(&report.document);
    }
    litryn_document_result *document = report.document.result;
    if (r == LITRYN_OK && report.document.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        report.phase = LITRYN_LIVE_PROJECTION;
        {
            litryn_native_report native_report = {0};
            litryn_live_native_policy native = *s->policy.native;
            native.fonts = s->fonts;
            native.shaping = session_shaping(s);
            if (story_id)
            {
                /* Explicit selected-story request. Source owns the composition policy. */
                native.publishing = graph.result;
                native.story = story;
                native.direct_story = s->policy.editable;
            }
#ifdef LITRYN_TEXT_OPTIMIZER
            if (s->reuse && s->reuse_fonts != native.fonts)
            {
                litryn_text_layout_reuse_destroy(s->reuse);
                s->reuse = NULL;
            }
            s->reuse_fonts = native.fonts;
            if (native.reuse_plans && !s->reuse)
            {
                r = litryn_text_layout_reuse_create(s->allocator, &s->reuse);
                if (r == LITRYN_OK)
                {
                    identities(s, s->reuse);
                }
            }
            native.reuse = native.reuse_plans ? s->reuse : NULL;
#endif
            if (r == LITRYN_OK)
            {
                r = litryn_native_presentation_create(
                    s->allocator, document, s->source, s->policy.editable ? s->syntax : NULL,
                    s->policy.editable ? document_authored(s) : NULL, report.publication, &native,
                    s->policy.projection, s->policy.html_bytes, &s->post, &p.native,
                    &native_report);
            }
            native_report_copy(s, &report, &native_report);
            if (native_report.layout.unavailable_policy)
            {
                locate_at(s, &report,
                          report.document.composition.origins[LITRYN_COMPOSITION_HYPHENATION]);
            }
            if (r == LITRYN_OK)
            {
                const litryn_evaluated_view *view = litryn_render_frame_semantics(p.native.frame);
                litryn_evaluated_snapshot data;
                r = litryn_evaluated_get(view, &data);
                report.projection = data.work;
                p.info = (litryn_live_snapshot){.epoch = epoch,
                                                .generation = generation,
                                                .revision = revision,
                                                .attempt = report.attempt,
                                                .publication = report.publication,
                                                .view = view,
                                                .source = p.native.source.data,
                                                .html = p.native.html.data,
                                                .source_length = p.native.source.length,
                                                .html_length = p.native.html.length};
                p.info.interaction = p.native.interaction.geometry;
                p.info.inspection = p.native.inspection;
            }
        }
        if (r == LITRYN_OK)
        {
            drop_snapshot(&s->candidate);
            s->candidate = p;
            s->candidate.needs_trust = request.untrusted;
            p = (snapshot){0};
            report.phase = LITRYN_LIVE_READY;
        }
    }
    litryn_document_destroy(document);
    litryn_publishing_report_destroy(&graph);
    litryn_document_semantics_release(semantics);
    litryn_publishing_report_destroy(&s->font_graph);
    s->font_graph = (litryn_publishing_report){0};
    report.document.result = NULL;
    /* Its diagnostic is held by the session, as the complete route's. */
    litryn_document_report evaluated = report.document;
    const litryn_result held = report_document(s, &report, &evaluated);
    litryn_document_report_release(&evaluated);
    r = held != LITRYN_OK ? held : r; /* Its loss is the preparation's failure. */
    drop_snapshot(&p);
    report.status = s->limited ? LITRYN_ERROR_LIMIT : r;
    *out = report;
    return LITRYN_OK;
}

litryn_result litryn_live_prepare(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                  litryn_u64 generation, litryn_live_report *out)
{
    return prepare_publication(s, epoch, revision, generation, NULL, out);
}

litryn_result litryn_live_prepare_story(litryn_live_session *s, litryn_u64 epoch,
                                        litryn_u64 revision, litryn_u64 generation,
                                        const char *story_id, litryn_live_report *out)
{
    return story_id ? prepare_publication(s, epoch, revision, generation, story_id, out)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_snapshot_get(const litryn_live_session *s, bool candidate,
                                       litryn_live_snapshot *out)
{
    if (!s || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const snapshot *p = candidate ? &s->candidate : &s->good;
    if (!p->info.publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = p->info;
    return LITRYN_OK;
}

void litryn_live_release_paint(litryn_live_session *s)
{
    if (!s)
    {
        return;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication_release_html(s->good.complete);
#endif
    litryn_vector_destroy(&s->good.native.html);
    s->good.info.html = NULL;
    s->good.info.html_length = 0;
    litryn_vector_destroy(&s->good.pieces);
    s->good.info.pieces = NULL;
    s->good.info.piece_count = s->good.info.sections_length = 0;
}

litryn_result litryn_live_facts(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 publication, size_t cap, litryn_vector *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    if (!out || !scene || !publication || s->good.info.epoch != epoch ||
        s->good.info.revision != revision || s->good.info.publication != publication ||
        !s->state.derived || s->good.needs_trust)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Nor while the Lua reached now has no grant: its graph would hold stand-ins (a library
     * supplied since, with another Lua, changes no revision). */
    bool untrusted = false;
    r = needs_trust(s, &untrusted);
    if (r != LITRYN_OK || untrusted)
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->limited = false;
    litryn_authored_source_entry entry;
    litryn_publishing_report graph = {0};
    litryn_vector facts = {0};
    r = litryn_authored_result_source(document_authored(s), 0, &entry);
    if (r == LITRYN_OK)
    {
        r = graph_build(s, entry.id, &graph);
    }
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_native_scene_facts(scene, s->source, document_authored(s), graph.result,
                                            s->allocator, cap, &facts)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    if (s->limited)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        *out = facts;
    }
    else
    {
        litryn_vector_destroy(&facts);
    }
    return r;
}

/* Current publication queries share one association gate. The graph is rebuilt
 * from the current nonexecuting frontend, never from a stale copied source. */
static litryn_result proof_query(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                 litryn_u64 publication, litryn_native_preflight *report,
                                 litryn_vector *output, bool pdf, size_t page, size_t cap,
                                 litryn_publication_output *form, bool problems)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    if (!report || !scene || !publication || s->good.info.epoch != epoch ||
        s->good.info.revision != revision || s->good.info.publication != publication ||
        !s->state.derived || s->good.needs_trust || (output && (!cap || (pdf && page != SIZE_MAX))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool untrusted = false; /* As litryn_live_facts. */
    r = needs_trust(s, &untrusted);
    if (r != LITRYN_OK || untrusted)
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->limited = false;
    litryn_authored_source_entry entry;
    litryn_publishing_report graph = {0};
    litryn_native_preflight checked = {0};
    litryn_vector bytes = {0};
    r = litryn_authored_result_source(document_authored(s), 0, &entry);
    if (r == LITRYN_OK)
    {
        r = graph_build(s, entry.id, &graph);
    }
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_publication_proof(scene, s->source, document_authored(s), graph.result,
                                           s->allocator, pdf, page, cap, form, false, problems,
                                           &checked, output ? &bytes : NULL)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    if (s->limited)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        *report = checked;
        if (output)
        {
            *output = bytes;
        }
    }
    else
    {
        litryn_vector_destroy(&bytes);
        litryn_native_preflight_release(&checked);
    }
    return r;
}

litryn_result litryn_live_explain(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                  litryn_u64 publication, litryn_vector *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    if (!out || !scene || !publication || s->good.info.epoch != epoch ||
        s->good.info.revision != revision || s->good.info.publication != publication ||
        !s->state.derived)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_source_entry entry;
    litryn_publishing_report graph = {0};
    r = litryn_authored_result_source(document_authored(s), 0, &entry);
    if (r == LITRYN_OK)
    {
        r = graph_build(s, entry.id, &graph);
    }
    litryn_vector staged = {0};
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_vector_init(&staged, s->allocator, sizeof(litryn_native_explanation),
                                     _Alignof(litryn_native_explanation))
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_native_scene_explain(scene, s->source, document_authored(s), graph.result,
                                        s->flow_outcome, s->flow_failed, &staged);
    }
    litryn_publishing_report_destroy(&graph);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&staged);
        return r;
    }
    *out = staged;
    return LITRYN_OK;
}

litryn_result litryn_live_preflight(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                    litryn_u64 publication, litryn_native_preflight *out)
{
    return proof_query(s, epoch, revision, publication, out, NULL, false, SIZE_MAX, 0, NULL, false);
}

litryn_result litryn_live_proof_output(litryn_live_session *s, litryn_u64 epoch,
                                       litryn_u64 revision, litryn_u64 publication, bool pdf,
                                       size_t page, size_t cap, litryn_live_output *form,
                                       bool with_problems, litryn_vector *out)
{
    litryn_native_output_problem problems[64];
    litryn_native_pdfx_warning warned[64];
    if (!out || (form && ((form->reasons && (!form->hints || !form->origins)) ||
                          (form->warning_room && (!form->warnings || !form->versions)))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publication_output output = {.x4 = form && form->x4,
                                        .time = form ? form->time : 0,
                                        .licensed = form ? form->licensed : NULL,
                                        .licensed_count = form ? form->licensed_count : 0,
                                        .problems = problems,
                                        .cap = 64,
                                        .warnings = warned,
                                        .warning_cap = 64};
    litryn_native_preflight report = {0};
    const litryn_result r = proof_query(s, epoch, revision, publication, &report, out, pdf, page,
                                        cap, &output, with_problems);
    litryn_native_preflight_release(&report);
    if (form)
    {
        form->count = output.count;
        form->warning_count = output.warning_count;
        for (size_t i = 0; i < output.count && i < form->reasons && i < 64; ++i)
        {
            form->hints[i] = problems[i].hint;
            form->origins[i] = problems[i].origin;
        }
        for (size_t i = 0; i < output.warning_count && i < form->warning_room && i < 64; ++i)
        {
            form->warnings[i] = warned[i].warning;
            form->versions[i] = warned[i].version;
        }
    }
    return r;
}

litryn_result litryn_live_adopt(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 generation, litryn_u64 publication)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_live_snapshot *p = &s->candidate.info;
    if (!s->candidate.info.publication || p->epoch != epoch || p->revision != revision ||
        p->generation != generation || p->publication != publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    drop_snapshot(&s->good);
    s->good = s->candidate;
    s->candidate = (snapshot){0};
    return LITRYN_OK;
}

void litryn_live_discard(litryn_live_session *s)
{
    if (s)
    {
        drop_snapshot(&s->candidate);
    }
}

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
} native_selection;

/* Shared read-only proof for literal and formatting intentions. No planner may
 * accept private source endpoints before this complete current-frame check. */
static litryn_result native_selection_get(litryn_live_session *s, litryn_live_edit_target id,
                                          native_selection *out)
{
    if (!s || !out || !s->policy.editable || !s->policy.native || !s->state.derived)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = association(s, id.epoch, id.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (s->state.edit_operations == 1000000)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_live_snapshot *good = &s->good.info;
    if (!good->publication || good->epoch != id.epoch || good->generation != id.generation ||
        good->revision != id.revision || good->attempt != id.attempt ||
        good->publication != id.publication)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    const litryn_native_presentation *owner = &s->good.native;
    if (scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(scene, &current);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (id.evaluation != current.identity.evaluation ||
            id.resources != current.identity.resources)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        litryn_native_scene_ref target;
        litryn_native_scene_ref anchor;
        litryn_native_scene_ref focus;
        r = litryn_native_scene_target(scene, current.identity, id.target, &target);
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_stop(scene, current.identity, id.anchor, &anchor);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_stop(scene, current.identity, id.focus, &focus);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (target.story != anchor.story || target.story != focus.story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t count;
        size_t visits;
        r = litryn_native_edit_range(current.interaction, current.identity, id.anchor, id.focus,
                                     (litryn_inspection_scratch){0}, NULL, 0, &count, &visits);
        if (r == LITRYN_OK)
        {
            r = story_current(s, target.story);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_child(scene, target.story, &owner);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        id.target = target.local;
        id.anchor = anchor.local;
        id.focus = focus.local;
    }
    litryn_evaluated_snapshot view;
    r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if ((!scene && view.identity.evaluation != id.evaluation) ||
        litryn_font_resources_namespace(litryn_font_opentype_resources(s->fonts)) != id.resources)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_forward_targets *targets = &owner->edits;
    if (id.target >= targets->targets.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_edit_capture *geometry = &owner->interaction;
    litryn_native_edit_view descriptors;
    r = litryn_native_edit_get(geometry->geometry, &descriptors);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_native_edit_stop anchor;
    litryn_native_edit_stop focus;
    r = litryn_native_edit_stop_get(geometry->geometry, descriptors.identity, id.anchor, &anchor);
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_stop_get(geometry->geometry, descriptors.identity, id.focus, &focus);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (anchor.target != id.target || id.anchor >= geometry->stop_count ||
        id.focus >= geometry->stop_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In a publication the range was proved on its index above, over these same cells, and
     * the story keeps only its descriptors; a selected story is its own index. */
    if (!scene)
    {
        size_t count;
        size_t visits;
        r = litryn_native_edit_range(geometry->geometry, descriptors.identity, id.anchor, id.focus,
                                     (litryn_inspection_scratch){0}, NULL, 0, &count, &visits);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_native_edit_source_reader sources = {.capture = geometry};
    litryn_native_edit_source left;
    litryn_native_edit_source right;
    r = litryn_native_edit_source_read(&sources, id.anchor, &left);
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_source_read(&sources, id.focus, &right);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t first_target = anchor.target;
    size_t last_target = focus.target;
    if (left.position > right.position)
    {
        first_target = focus.target;
        last_target = anchor.target;
        litryn_native_edit_source t = left;
        left = right;
        right = t;
    }
    if (left.position == right.position)
    {
        /* Coincident source positions may be distinct wrap placements. The
         * active focus supplies the affinity of a collapsed selection. */
        left = right;
    }
    litryn_authored_edit_selection selection = {left.position, right.position - left.position,
                                                left.affinity, right.affinity};
    if (selection.length)
    {
        selection.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    size_t logical = anchor.logical < focus.logical ? anchor.logical : focus.logical;
    size_t logical_length = anchor.logical < focus.logical ? focus.logical - anchor.logical
                                                           : anchor.logical - focus.logical;
    *out = (native_selection){view,
                              owner,
                              id.target,
                              selection,
                              first_target,
                              last_target,
                              logical,
                              logical_length,
                              anchor.target != focus.target,
                              0,
                              0};
    return LITRYN_OK;
}

static size_t target_paragraph(const litryn_evaluated_snapshot *view,
                               const litryn_forward_targets *targets, size_t target);

static size_t selection_paragraph(const native_selection *proof, size_t target)
{
    return target_paragraph(&proof->view, &proof->owner->edits, target);
}

/* The paragraph of a target's text, SIZE_MAX for none. */
static size_t target_paragraph(const litryn_evaluated_snapshot *view,
                               const litryn_forward_targets *targets, size_t target)
{
    if (target >= targets->targets.length)
    {
        return SIZE_MAX;
    }
    const litryn_forward_target *t =
        &((const litryn_forward_target *)targets->targets.data)[target];
    if (t->kind == LITRYN_FORWARD_TARGET_BLANKLINE || t->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        return t->paragraph;
    }
    if ((t->kind != LITRYN_FORWARD_TARGET_TEXT && t->kind != LITRYN_FORWARD_TARGET_OBJECT) ||
        !t->logical_length)
    {
        return SIZE_MAX;
    }
    /* Text targets own one authored Text occurrence, an inline object's its cells. Their
     * paragraph field is deliberately unused; resolve the nonempty logical interval in the real
     * semantic paragraphs, including persistent empty paragraphs at ties. */
    for (size_t i = 0; i < view->paragraph_count; ++i)
    {
        const litryn_text_paragraph p = view->paragraphs[i];
        if (t->logical_start >= p.logical_start &&
            t->logical_start - p.logical_start < p.logical_length &&
            t->logical_length <= p.logical_length - (t->logical_start - p.logical_start))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* Compare the closed semantic values, never padding or borrowed identities. */
static unsigned composition_difference(const litryn_composition_spec *a,
                                       const litryn_composition_spec *b)
{
    unsigned different = 0;
#define DIFFERENT(field, member) \
    do \
    { \
        if (a->member != b->member) \
            different |= 1u << (field); \
    } while (0)
    DIFFERENT(LITRYN_COMPOSITION_ALIGNMENT, justify);
    DIFFERENT(LITRYN_COMPOSITION_ALIGNMENT, placement);
    DIFFERENT(LITRYN_COMPOSITION_HYPHENATION, hyphenation);
    for (size_t i = 0; i < 3; ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_WORD_SPACING_MIN + i, word_spacing[i]);
        DIFFERENT(LITRYN_COMPOSITION_GLYPH_SCALING_MIN + i, glyph_scaling[i]);
        DIFFERENT(LITRYN_COMPOSITION_LETTER_SPACING_MIN + i, letter_spacing[i]);
    }
    DIFFERENT(LITRYN_COMPOSITION_PROTRUSION, protrusion);
    DIFFERENT(LITRYN_COMPOSITION_DIRECTION, direction);
    DIFFERENT(LITRYN_COMPOSITION_COMPOSER, composer);
    DIFFERENT(LITRYN_COMPOSITION_PROTRUSION_AMOUNTS, protrusion_amounts);
    for (size_t i = 0; i < sizeof(a->scoring) / sizeof(*a->scoring); ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_LINE_PENALTY + i, scoring[i]);
    }
#undef DIFFERENT
    return different;
}

/* A paragraph scope a script made (doc.block): its composition is typography's, resolved where it
 * was made over everything outside it. */
static bool generated_scope(const litryn_typography_context *contexts, size_t at)
{
    return at && contexts[at].identity.domain == LITRYN_FLOW_GENERATED &&
           contexts[at].paragraph_composition.present;
}

/* The paragraph scopes enclosing `context`'s own, the outermost first (LANGUAGE §6 step 4),
 * each its style and own options as typography read them; *out is allocated when *count is
 * nonzero. A scope a script made has its style and its resolved composition (generated_scope) in
 * place of own options. */
static litryn_result enclosing_layers(litryn_allocator a, const litryn_typography_context *contexts,
                                      size_t context_count, size_t context,
                                      litryn_composition_layer **out, size_t *count)
{
    *out = NULL;
    *count = 0;
    const size_t own = contexts[context].paragraph_scope;
    size_t n = 0;
    for (size_t at = own; at && at < context_count;)
    {
        const size_t parent = contexts[at].parent;
        const size_t next = parent < context_count ? contexts[parent].paragraph_scope : 0;
        if (next >= at)
        {
            if (next)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        n += next != 0;
        at = next;
    }
    if (!n)
    {
        return LITRYN_OK;
    }
    litryn_composition_layer *layers = NULL;
    if (n > SIZE_MAX / sizeof(*layers))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result r = litryn_allocate(a, n * sizeof(*layers), _Alignof(litryn_composition_layer),
                                      (void **)&layers);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t i = n;
    for (size_t at = own; i; at = contexts[contexts[at].parent].paragraph_scope)
    {
        if (at == own)
        {
            continue;
        }
        const bool made = generated_scope(contexts, at);
        layers[--i] = (litryn_composition_layer){
            .style = contexts[at].paragraph_style[0] ? contexts[at].paragraph_style : NULL,
            .local = made ? litryn_authored_handle_null() : contexts[at].local_composition,
            .generated = made ? &contexts[at].paragraph_composition : NULL};
    }
    *out = layers;
    *count = n;
    return LITRYN_OK;
}

static litryn_result paragraph_settings(litryn_live_session *s, litryn_live_edit_target id,
                                        litryn_live_composition_state *out,
                                        litryn_live_paragraph_chain *chain)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proof;
    litryn_result r = native_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t first = selection_paragraph(&proof, proof.first_target);
    const size_t last = selection_paragraph(&proof, proof.last_target);
    if (first > last || last >= proof.view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    r = graph_build(s, proof.owner->edits.identity.source_id, &graph);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t story = SIZE_MAX;
    if (r == LITRYN_OK)
    {
        for (size_t i = 0; i < view.story_count; ++i)
        {
            if (litryn_authored_handle_equal(view.stories[i].body, proof.view.story_content))
            {
                if (story != SIZE_MAX)
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                story = i;
            }
        }
        if (story == SIZE_MAX)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_live_composition_state state = {.paragraphs = last - first + 1};
    /* A paragraph's settings are its context's: each distinct context resolves once, under its
     * own per-declaration budget, so any selection costs its contexts, not its paragraphs
     * (DEVELOPMENT "No artificial limits"). */
    bool *seen = NULL;
    if (r == LITRYN_OK && proof.view.context_count)
    {
        r = litryn_allocate(s->allocator, proof.view.context_count, 1, (void **)&seen);
        if (r == LITRYN_OK)
        {
            memset(seen, 0, proof.view.context_count);
        }
    }
    for (size_t i = first; r == LITRYN_OK && i <= last; ++i)
    {
        const size_t context = proof.view.paragraphs[i].context;
        if (context >= proof.view.context_count)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (seen[context])
        {
            continue;
        }
        seen[context] = true;
        const litryn_typography_context *c = &proof.view.contexts[context];
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution resolved;
        litryn_composition_layer *layers = NULL;
        size_t layer_count = 0;
        r = enclosing_layers(s->allocator, proof.view.contexts, proof.view.context_count, context,
                             &layers, &layer_count);
        /* Text in a scope a script made has no own options: the script's composition is. */
        const litryn_composition_spec *made =
            c->paragraph_scope < proof.view.context_count &&
                    generated_scope(proof.view.contexts, c->paragraph_scope)
                ? &proof.view.contexts[c->paragraph_scope].paragraph_composition
                : NULL;
        const char *own_style =
            c->paragraph_scope && c->paragraph_style[0] ? c->paragraph_style : NULL;
        const litryn_authored_handle own_local =
            c->paragraph_scope && !made ? c->local_composition : litryn_authored_handle_null();
        if (r == LITRYN_OK)
        {
            r = chain && i == first
                    ? litryn_composition_resolve_chain(
                          s->allocator, s->source, proof.owner->edits.identity.source_id,
                          document_authored(s), &budget, graph.result, story, layers, layer_count,
                          own_style, own_local, made, &resolved, &chain->chain)
                    : litryn_composition_resolve_enclosed(
                          s->allocator, s->source, proof.owner->edits.identity.source_id,
                          document_authored(s), &budget, graph.result, story, layers, layer_count,
                          own_style, own_local, made, &resolved);
        }
        if (layers)
        {
            litryn_deallocate(s->allocator, layers, layer_count * sizeof(*layers),
                              _Alignof(litryn_composition_layer));
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        if (chain && i == first)
        {
            chain->resolution = resolved;
            chain->story = story;
            chain->heading_level = proof.view.paragraphs[i].heading_level;
            if (c->paragraph_scope)
            {
                chain->named = c->paragraph_style;
            }
        }
        size_t style = 0;
        for (size_t j = 0; c->paragraph_scope && j < view.style_count; ++j)
        {
            if (!strcmp(c->paragraph_style, view.styles[j].id))
            {
                style = j + 1;
            }
        }
        if (i == first)
        {
            state.resolution = resolved;
            state.style = style;
        }
        else
        {
            state.mixed |= composition_difference(&state.resolution.spec, &resolved.spec);
            state.style_mixed |= state.style != style;
            for (size_t field = 0; field < LITRYN_COMPOSITION_FIELD_COUNT; ++field)
            {
                if (state.resolution.scopes[field] != resolved.scopes[field] ||
                    !litryn_authored_handle_equal(state.resolution.values[field],
                                                  resolved.values[field]))
                {
                    state.scope_mixed |= 1u << field;
                }
            }
        }
    }
    if (seen)
    {
        litryn_deallocate(s->allocator, seen, proof.view.context_count, 1);
    }
    litryn_publishing_report_destroy(&graph);
    if (r == LITRYN_OK)
    {
        *out = state;
    }
    return r;
}

litryn_result litryn_live_paragraph_settings(litryn_live_session *s, litryn_live_edit_target id,
                                             litryn_live_composition_state *out)
{
    return paragraph_settings(s, id, out, NULL);
}

litryn_result litryn_live_paragraph_suppliers(litryn_live_session *s, litryn_live_edit_target id,
                                              litryn_live_paragraph_chain *out)
{
    litryn_live_composition_state ignored;
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_live_paragraph_chain){.named = ""};
    return paragraph_settings(s, id, &ignored, out);
}

/* The scope `*scope` as written: a bare cell's paragraph, which `for: \\cell` styles make a
 * scope of its own (LANGUAGE §8), stands in its row's. */
static litryn_result written_scope(litryn_live_session *s, const litryn_evaluated_snapshot *view,
                                   size_t *scope)
{
    if (!*scope || *scope >= view->context_count)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *c = &view->contexts[*scope];
    if (c->identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(c->owner))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info node;
    const litryn_result r = litryn_authored_result_node(document_authored(s), c->owner, &node);
    if (r == LITRYN_OK && node.kind == LITRYN_AUTHORED_PARAGRAPH && c->parent < view->context_count)
    {
        *scope = view->contexts[c->parent].paragraph_scope;
    }
    return r;
}

litryn_result litryn_live_paragraph_scopes(litryn_live_session *s, litryn_live_edit_target id,
                                           litryn_source_id *source, litryn_vector *out)
{
    if (!source || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proof;
    litryn_result r = native_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    const size_t index = selection_paragraph(&proof, proof.first_target);
    if (index != selection_paragraph(&proof, proof.last_target))
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *contexts = proof.view.contexts;
    const size_t count = proof.view.context_count;
    const size_t context =
        index < proof.view.paragraph_count ? proof.view.paragraphs[index].context : SIZE_MAX;
    if (context >= count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each scope's parent's scope encloses it, nearer the root (enclosing_layers). */
    size_t next = 0;
    for (size_t at = contexts[context].paragraph_scope, depth = 0; r == LITRYN_OK && at;
         at = next, ++depth)
    {
        next = at < count && contexts[at].parent < count
                   ? contexts[contexts[at].parent].paragraph_scope
                   : SIZE_MAX;
        if (next && next >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_typography_context *c = &contexts[at];
        if (c->identity.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_is_valid(c->owner))
        {
            continue; /* A scope a script made. */
        }
        litryn_authored_node_info node;
        r = litryn_authored_result_node(document_authored(s), c->owner, &node);
        if (r == LITRYN_OK && node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            continue; /* A bare cell's paragraph, its row's `for: \\cell` styles' scope. */
        }
        litryn_authored_construct_info construct;
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_construct(document_authored(s), c->owner, &construct);
        }
        /* The nearest scope is the paragraph's own unless it holds another paragraph; a bare
         * cell's scope is its row's (format_selection). */
        bool shared = depth != 0 || construct.core_form == LITRYN_AUTHORED_CORE_ROW;
        for (size_t i = 0; r == LITRYN_OK && !shared && i < proof.view.paragraph_count; ++i)
        {
            const size_t other = proof.view.paragraphs[i].context;
            shared = i != index && !proof.view.paragraphs[i].list_marker && other < count &&
                     contexts[other].paragraph_scope == at;
        }
        litryn_live_paragraph_scope scope = {
            .call = c->owner,
            .style = c->paragraph_style,
            .own = !shared,
            .cell = construct.core_form == LITRYN_AUTHORED_CORE_CELL,
            .after =
                (unsigned char)(!litryn_publishing_indent_after_element(construct.core_form) ? 0
                                : c->unindent_next                                           ? 2
                                                                                             : 1)};
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(out, &scope, 1);
        }
    }
    return r;
}

/* The nearest command round the one paragraph `id` selects whose core form `wanted` admits. */
static litryn_result paragraph_owner(litryn_live_session *s, litryn_live_edit_target id,
                                     bool (*wanted)(litryn_authored_core_form),
                                     litryn_source_id *source, litryn_authored_handle *owner)
{
    if (!source || !owner)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *owner = litryn_authored_handle_null();
    native_selection proof;
    litryn_result r = native_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    const size_t index = selection_paragraph(&proof, proof.first_target);
    if (index != selection_paragraph(&proof, proof.last_target) ||
        index >= proof.view.paragraph_count)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *contexts = proof.view.contexts;
    const size_t count = proof.view.context_count;
    /* Each context's parent stands nearer the root; the root is its own parent. */
    for (size_t at = proof.view.paragraphs[index].context, steps = 0; at < count && steps < count;
         at = contexts[at].parent, ++steps)
    {
        const litryn_typography_context *c = &contexts[at];
        if (c->identity.domain == LITRYN_FLOW_AUTHORED && litryn_authored_handle_is_valid(c->owner))
        {
            /* A context a story, a frame or a page owns is no command's. */
            litryn_authored_construct_info construct;
            if (litryn_authored_result_construct(document_authored(s), c->owner, &construct) ==
                    LITRYN_OK &&
                wanted(construct.core_form))
            {
                *owner = c->owner;
                return LITRYN_OK;
            }
        }
        if (c->parent == at)
        {
            break;
        }
    }
    return r;
}

static bool core_list(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_LIST;
}

/* The numbered kinds (LANGUAGE §8) besides lists and pages. */
static bool core_counted(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_HEADING || form == LITRYN_AUTHORED_CORE_FIGURE ||
           form == LITRYN_AUTHORED_CORE_TABLE || form == LITRYN_AUTHORED_CORE_NOTE ||
           form == LITRYN_AUTHORED_CORE_EQUATION;
}

litryn_result litryn_live_paragraph_list(litryn_live_session *s, litryn_live_edit_target id,
                                         litryn_source_id *source, litryn_authored_handle *list)
{
    return paragraph_owner(s, id, core_list, source, list);
}

litryn_result litryn_live_paragraph_counted(litryn_live_session *s, litryn_live_edit_target id,
                                            litryn_source_id *source,
                                            litryn_authored_handle *counted)
{
    return paragraph_owner(s, id, core_counted, source, counted);
}

static bool core_caption(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_CAPTION;
}

litryn_result litryn_live_paragraph_caption(litryn_live_session *s, litryn_live_edit_target id,
                                            litryn_source_id *source,
                                            litryn_authored_handle *caption)
{
    return paragraph_owner(s, id, core_caption, source, caption);
}

litryn_result litryn_live_extract(litryn_live_session *s, litryn_live_edit_target id,
                                  void *destination, size_t capacity, size_t *length)
{
    if (!length || (!destination && capacity))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proof;
    litryn_result result = native_selection_get(s, id, &proof);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (!proof.source.length && !proof.logical_length)
    {
        *length = 0;
        return LITRYN_OK;
    }
    const size_t first = selection_paragraph(&proof, proof.first_target);
    const size_t last = selection_paragraph(&proof, proof.last_target);
    const litryn_evaluated_snapshot *view = &proof.view;
    if (first > last || last >= view->paragraph_count || proof.logical > view->text_length ||
        proof.logical_length > view->text_length - proof.logical)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = proof.logical + proof.logical_length;
    const litryn_text_paragraph left = view->paragraphs[first];
    const litryn_text_paragraph right = view->paragraphs[last];
    if (proof.logical < left.logical_start ||
        proof.logical - left.logical_start > left.logical_length || end < right.logical_start ||
        end - right.logical_start > right.logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (last - first > SIZE_MAX - proof.logical_length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    /* An inline object (LANGUAGE §5) is no text: a selection holding one is not copied (its
     * U+FFFC would paste as a character). Source copies its command. */
    size_t chunk = 0, probes = 0;
    for (size_t i = litryn_text_item_search(&view->records, &chunk, LITRYN_TEXT_ITEM_ENDS_PAST,
                                            proof.logical, 0, &probes);
         i < view->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(view, &chunk, i);
        if (item.logical_start >= end)
        {
            break;
        }
        if (item.kind == LITRYN_TEXT_ITEM_OBJECT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t count = proof.logical_length + last - first;
    if (destination && capacity < count)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (destination)
    {
        unsigned char *out = destination;
        size_t at = 0;
        for (size_t i = first; i <= last; ++i)
        {
            const litryn_text_paragraph p = view->paragraphs[i];
            const size_t begin = i == first ? proof.logical : p.logical_start;
            const size_t finish = i == last ? end : p.logical_start + p.logical_length;
            const size_t bytes = finish - begin;
            if (bytes)
            {
                memcpy(out + at, view->text + begin, bytes);
                at += bytes;
            }
            if (i != last)
            {
                out[at++] = '\n';
            }
        }
    }
    *length = count;
    return LITRYN_OK;
}

litryn_result litryn_live_reveal_component(litryn_live_session *s, litryn_live_edit_target id,
                                           litryn_authored_edit_selection *out)
{
    if (!s || !out || !s->state.derived || !s->policy.native || id.anchor || id.focus)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = association(s, id.epoch, id.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_live_snapshot *good = &s->good.info;
    if (!good->publication || good->generation != id.generation || good->attempt != id.attempt ||
        good->publication != id.publication || good->revision != id.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    const litryn_native_presentation *owner = &s->good.native;
    if (scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(scene, &current);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (id.evaluation != current.identity.evaluation ||
            id.resources != current.identity.resources)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        litryn_native_scene_ref component;
        r = litryn_native_scene_component(scene, current.identity, id.target, &component);
        if (r == LITRYN_OK)
        {
            r = story_current(s, component.story);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_child(scene, component.story, &owner);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        id.target = component.local;
    }
    litryn_evaluated_snapshot view;
    r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if ((!scene && view.identity.evaluation != id.evaluation) ||
        litryn_font_resources_namespace(litryn_font_opentype_resources(s->fonts)) != id.resources ||
        id.target >= view.component_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t call = view.components[id.target].call;
    if (call >= view.call_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_origin origin = view.calls[call].whole;
    if (origin.source_entry || origin.start > s->state.source_length ||
        origin.length > s->state.source_length - origin.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_edit_selection){origin.start, origin.length,
                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    return LITRYN_OK;
}

litryn_result litryn_live_reveal(litryn_live_session *s, litryn_live_format_selection selected,
                                 litryn_authored_edit_selection *out_source,
                                 litryn_live_edit_target *out_target)
{
    if (!s || !out_source || !out_target || !s->state.derived || !s->policy.native)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_live_edit_target target = selected.target;
    litryn_result r = association(s, target.epoch, target.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!selected.visual)
    {
        if (selected.source.start > s->state.source_length ||
            selected.source.length > s->state.source_length - selected.source.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_native_scene *scene = snapshot_scene(&s->good);
        const litryn_native_edit *interaction = s->good.info.interaction;
        litryn_native_edit_view geometry;
        r = litryn_native_edit_get(interaction, &geometry);
        if (r != LITRYN_OK)
        {
            return r;
        }
        size_t matches[2] = {0, 0};
        size_t stops[2] = {0, 0};
        const size_t positions[2] = {selected.source.start,
                                     selected.source.start + selected.source.length};
        const litryn_authored_edit_affinity affinities[2] = {selected.source.start_affinity,
                                                             selected.source.end_affinity};
        litryn_native_edit_reader cells = {.index = interaction};
        for (size_t i = 0; i < geometry.count * 2; ++i)
        {
            litryn_native_edit_cell cell;
            r = litryn_native_edit_read(&cells, i / 2, &cell);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (cell.suppressed)
            {
                continue;
            }
            const litryn_native_presentation *owner = &s->good.native;
            size_t local = i;
            size_t scene_story = SIZE_MAX;
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(interaction, geometry.identity, i, &stop) != LITRYN_OK)
            {
                continue;
            }
            if (scene)
            {
                litryn_native_scene_ref ref;
                r = litryn_native_scene_stop(scene, geometry.identity, i, &ref);
                if (r == LITRYN_OK)
                {
                    r = litryn_native_scene_child(scene, ref.story, &owner);
                }
                if (r != LITRYN_OK)
                {
                    return r;
                }
                local = ref.local;
                scene_story = ref.story;
            }
            litryn_native_edit_source_reader reader = {.capture = &owner->interaction};
            litryn_native_edit_source source;
            r = litryn_native_edit_source_read(&reader, local, &source);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (source.position == SIZE_MAX)
            {
                continue;
            }
            /* A retained story's stops are where its bytes were; only the distance moved. */
            const size_t position = source.position + (size_t)story_shift(s, scene_story);
            for (size_t side = 0; side < 2; ++side)
            {
                if (position == positions[side] && source.affinity == affinities[side])
                {
                    ++matches[side];
                    stops[side] = i;
                }
            }
        }
        if (matches[0] != 1 || matches[1] != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_cell first;
        r = litryn_native_edit_read(&cells, stops[0] / 2, &first);
        if (r != LITRYN_OK)
        {
            return r;
        }
        target = (litryn_live_edit_target){
            s->good.info.epoch,
            s->good.info.generation,
            s->good.info.revision,
            s->good.info.attempt,
            s->good.info.publication,
            geometry.identity.evaluation,
            litryn_font_resources_namespace(litryn_font_opentype_resources(s->fonts)),
            first.target,
            stops[0],
            stops[1]};
    }
    native_selection proof;
    r = native_selection_get(s, target, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *out_source = proof.source;
    *out_target = target;
    return LITRYN_OK;
}

litryn_result litryn_live_config_apply_edits(litryn_live_session *s, litryn_u64 revision,
                                             const litryn_source_edit *edits, size_t count,
                                             const litryn_live_edit_target *target,
                                             litryn_live_update *out)
{
    if (!s || !edits || !count || count > 2 || !out || revision != s->state.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_edit_post_selection post = {0};
    if (target)
    {
        native_selection proof;
        litryn_result r = native_selection_get(s, *target, &proof);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (revision == UINT64_MAX || proof.source.length > SIZE_MAX - proof.source.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* Every edit lies wholly before the selection, which shifts by its net change, or after
         * it. */
        size_t start = proof.source.start;
        for (size_t i = 0; i < count; ++i)
        {
            const litryn_source_edit *edit = &edits[i];
            if (edit->start <= proof.source.start &&
                edit->delete_length <= proof.source.start - edit->start)
            {
                if (start - edit->delete_length > SIZE_MAX - edit->insert_length)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                start = start - edit->delete_length + edit->insert_length;
            }
            else if (edit->start <= proof.source.start ||
                     edit->start < proof.source.start + proof.source.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        const litryn_forward_target *t =
            &((const litryn_forward_target *)proof.owner->edits.targets.data)[proof.first_target];
        post = (litryn_authored_edit_post_selection){
            .source_id = proof.view.identity.source_id,
            .revision = revision + 1,
            .start = start,
            .length = proof.source.length,
            .start_affinity = proof.source.start_affinity,
            .end_affinity = proof.source.end_affinity,
            .kind = t->kind == LITRYN_FORWARD_TARGET_BLANKLINE ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                    : t->kind == LITRYN_FORWARD_TARGET_GAP ||
                            t->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
                        ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                        : LITRYN_AUTHORED_EDIT_POST_TEXT};
    }
    litryn_result r = litryn_live_apply_structural(s, s->state.epoch, revision, edits, count, out);
    if (r == LITRYN_OK && out->committed)
    {
        s->post = post;
    }
    return r;
}

/* Deleting a story's last text leaves it empty. The planner's persistent marker keeps a
 * paragraph in other Content; a story has its own caret line, so it would only persist a
 * caret-only marker. Comments or other authored bytes in the story keep the marker. */
static litryn_result empty_story_edit(litryn_live_session *s, const litryn_forward_targets *targets,
                                      litryn_source_edit *edit,
                                      litryn_authored_edit_post_selection *post)
{
    static const char marker[] = "\\blankline{}";
    if (!targets->story_authored || !edit->delete_length ||
        edit->insert_length != sizeof(marker) - 1 ||
        memcmp(edit->insert, marker, sizeof(marker) - 1))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole;
    litryn_result r = litryn_edit_node_whole(document_authored(s), targets->story_content, &whole);
    if (r == LITRYN_OK && whole.source_entry != 0)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book's story. */
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (whole.length < 2 || edit->start <= whole.start ||
        edit->start + edit->delete_length >= whole.start + whole.length ||
        whole.length - 2 - edit->delete_length > 256)
    {
        return LITRYN_OK;
    }
    const size_t first = whole.start + 1;
    const size_t end = whole.start + whole.length - 1;
    const size_t gaps[][2] = {{first, edit->start}, {edit->start + edit->delete_length, end}};
    for (size_t g = 0; g < 2; ++g)
    {
        for (size_t at = gaps[g][0]; at < gaps[g][1]; ++at)
        {
            unsigned char byte;
            r = litryn_source_copy(s->source, s->state.revision, at, 1, &byte);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
            {
                return LITRYN_OK;
            }
        }
    }
    *edit = (litryn_source_edit){.start = first, .delete_length = end - first};
    post->start = first;
    post->length = 0;
    post->start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    return LITRYN_OK;
}

/* A closer for this level occurs in the payload, or forms with the payload's last bytes. */
static bool literal_closes(const unsigned char *payload, size_t length, size_t level)
{
    for (size_t i = 0; i < length; ++i)
    {
        if (payload[i] != ']')
        {
            continue;
        }
        size_t k = i + 1;
        size_t equals = 0;
        while (k < length && payload[k] == '=' && equals < level)
        {
            ++k;
            ++equals;
        }
        /* Reaching the end with a partial closer would join the real one. */
        if (k == length || (equals == level && payload[k] == ']'))
        {
            return true;
        }
    }
    return false;
}

/* What \\verbatim leaves unshown in a payload (LANGUAGE §12, "Verbatim"; text layout reads the
 * same rule in text_itemize.c): the `shared` indentation every line holding more than spaces and
 * tabs begins with, the first such line starting at `first`, and from `tail` (else `n`) a last line
 * of only spaces and tabs, the closer's own, with the line ending before it. */
static void verbatim_unshown(const unsigned char *p, size_t n, size_t *shared, size_t *first,
                             size_t *tail)
{
    size_t common = SIZE_MAX, line = 0, lead = 0, matched = 0, line_break = n;
    bool blank = true;
    *first = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const unsigned char c = p[i];
        if (c == '\n' || c == '\r')
        {
            if (c == '\r' || !i || p[i - 1] != '\r')
            {
                line_break = i;
            }
            line = i + 1;
            lead = matched = 0;
            blank = true;
        }
        else if (blank && (c == ' ' || c == '\t'))
        {
            matched +=
                common != SIZE_MAX && matched == lead && lead < common && p[*first + lead] == c;
            ++lead;
        }
        else if (blank)
        {
            blank = false;
            if (common == SIZE_MAX)
            {
                common = lead;
                *first = line;
            }
            else if (matched < common)
            {
                common = matched;
            }
        }
    }
    *shared = common == SIZE_MAX ? 0 : common;
    *tail = blank && line != n && line_break != n ? line_break : n;
}

/* The start of the line holding payload offset `at`, and how much of its indentation is unshown. */
static size_t verbatim_line(const unsigned char *p, size_t n, size_t shared, size_t at,
                            size_t *hidden)
{
    size_t line = at;
    while (line && p[line - 1] != '\n' && p[line - 1] != '\r')
    {
        --line;
    }
    size_t h = 0;
    while (h < shared && line + h < n && (p[line + h] == ' ' || p[line + h] == '\t'))
    {
        ++h;
    }
    *hidden = h;
    return line;
}

/* An edit in \\verbatim's payload changes what it shows by the edit alone. A caret in unshown
 * indentation stands at its end, and one in the closer's line at the end of the last line shown;
 * Backspace at a line's start and Delete at its end join the lines with the indentation between;
 * typed line endings, Enter's too, take the shared indentation, and so does text typed on a line
 * holding less. Bytes outside \\verbatim, or a
 * payload with nothing unshown, are left to the plain literal plan. */
static litryn_result verbatim_edit(litryn_live_session *s, const unsigned char *all, size_t body,
                                   size_t body_length, litryn_live_edit_action action, size_t *from,
                                   size_t *to, const unsigned char **text, size_t *length,
                                   unsigned char **indented, size_t *indented_size, bool *joined)
{
    size_t at = body;
    if (at && all[at - 1] == '\n')
    {
        --at;
        at -= at && all[at - 1] == '\r';
    }
    else if (at && all[at - 1] == '\r')
    {
        --at;
    }
    /* A group's `[=*[` back to its first `[`; a braced body's `{` is its whole opener. */
    if (at && all[at - 1] == '[')
    {
        --at;
        while (at && all[at - 1] == '=')
        {
            --at;
        }
    }
    if (!at || (all[at - 1] != '[' && all[at - 1] != '{') || at - 1 < 9 ||
        memcmp(all + at - 10, "\\verbatim", 9) != 0)
    {
        return LITRYN_OK;
    }
    const unsigned char *p = all + body;
    const size_t n = body_length;
    size_t shared, first, tail;
    verbatim_unshown(p, n, &shared, &first, &tail);
    if (!shared && tail == n)
    {
        return LITRYN_OK;
    }
    size_t *const ends[2] = {from, to};
    for (size_t e = 0; e < 2; ++e)
    {
        size_t x = *ends[e] - body;
        size_t hidden;
        const size_t line = verbatim_line(p, n, shared, x, &hidden);
        x = x < line + hidden ? line + hidden : x;
        *ends[e] = body + (x > tail ? tail : x);
    }
    const size_t caret = *from - body;
    if (*from == *to && action == LITRYN_LIVE_EDIT_DELETE_BACKWARD)
    {
        size_t hidden;
        const size_t line = verbatim_line(p, n, shared, caret, &hidden);
        if (caret != line + hidden)
        {
            return LITRYN_OK;
        }
        if (!line)
        {
            *from = body; /* Nothing shown before it in the payload: the planners' key. */
            return LITRYN_OK;
        }
        const size_t ending = line - 1 - (line >= 2 && p[line - 1] == '\n' && p[line - 2] == '\r');
        size_t before;
        const size_t previous = verbatim_line(p, n, shared, ending, &before);
        /* After a line holding less than the indentation, that line goes instead. */
        *from = body + (before < shared ? previous : ending);
        *to = body + (before < shared ? line : *to - body);
        *joined = true;
        return LITRYN_OK;
    }
    if (*from == *to && action == LITRYN_LIVE_EDIT_DELETE_FORWARD)
    {
        if (caret == tail)
        {
            *to = body + n; /* Nothing shown after it in the payload: the planners' key. */
            return LITRYN_OK;
        }
        if (p[caret] != '\n' && p[caret] != '\r')
        {
            return LITRYN_OK;
        }
        size_t next = caret + 1 + (p[caret] == '\r' && caret + 1 < n && p[caret + 1] == '\n');
        size_t hidden, own;
        const size_t line = verbatim_line(p, n, shared, caret, &own);
        (void)verbatim_line(p, n, shared, next, &hidden);
        /* A line holding less than the indentation goes whole, with its line ending. */
        *from = body + (own < shared ? line : caret);
        *to = body + next + (own < shared ? 0 : hidden);
        *joined = true;
        return LITRYN_OK;
    }
    const bool enter = action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    const unsigned char *typed = enter ? (const unsigned char *)"\n" : *text;
    const size_t typed_length = enter ? 1 : *length;
    size_t breaks = 0;
    for (size_t i = 0; i < typed_length; ++i)
    {
        breaks += typed[i] == '\n';
    }
    /* Text typed on a line shorter than the shared indentation (one of only spaces and tabs) starts
     * it with the whole indentation, replacing what it held before the caret. */
    size_t hidden;
    const size_t line = verbatim_line(p, n, shared, caret, &hidden);
    const bool lead = hidden < shared && typed_length && typed[0] != '\n';
    if (!shared || (!breaks && !lead))
    {
        return LITRYN_OK;
    }
    if (breaks + lead > (SIZE_MAX - typed_length) / shared)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *indented_size = typed_length + (breaks + lead) * shared;
    const litryn_result r = litryn_allocate(s->allocator, *indented_size, 1, (void **)indented);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t w = 0;
    if (lead)
    {
        memcpy(*indented, p + first, shared);
        w = shared;
        *from = body + line;
    }
    for (size_t i = 0; i < typed_length; ++i)
    {
        (*indented)[w++] = typed[i];
        if (typed[i] == '\n')
        {
            memcpy(*indented + w, p + first, shared);
            w += shared;
        }
    }
    *text = *indented;
    *length = w;
    *joined = enter; /* Enter's line ending is written here. */
    return LITRYN_OK;
}

static litryn_result general_edit(litryn_live_session *s, litryn_live_edit_target id,
                                  litryn_live_edit_action action, const native_selection *proved,
                                  const void *bytes, size_t length, litryn_live_update *out,
                                  bool *taken);

/* Typing in a literal payload, a literal group's or a brace-literal body's (FRONTEND "Literal
 * groups"): the bytes are the text, with no escapes and no structure, so the plan is one
 * replacement. If the new payload would hold a group's closer, its delimiters grow to a level it
 * does not hold; if a braced body's braces would no longer balance, its braces become the literal
 * group of the lowest level the payload does not close, in the same transaction. A key at a
 * payload's edge that reaches past it is the ordinary planners' to decide. Unrelated bytes stay
 * exact. */
static litryn_result literal_edit(litryn_live_session *s, litryn_live_edit_target id,
                                  litryn_live_edit_action action, const native_selection *proved,
                                  const char *bytes, size_t length, bool *handled,
                                  litryn_live_update *out)
{
    *handled = false;
    const litryn_forward_target *target =
        (const litryn_forward_target *)proved->owner->edits.targets.data + proved->target;
    if (proved->cross_target || target->kind != LITRYN_FORWARD_TARGET_TEXT)
    {
        return LITRYN_OK;
    }
    litryn_authored_text_fragment fragment;
    if (litryn_authored_result_text_fragment(document_authored(s), target->owner, 0, &fragment) !=
            LITRYN_OK ||
        fragment.kind != LITRYN_AUTHORED_TEXT_VERBATIM)
    {
        return LITRYN_OK;
    }
    *handled = true;
    if (fragment.origin.source_entry != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book: not this Source. */
    }
    const size_t body = fragment.origin.start;
    const size_t body_length = fragment.origin.length;
    const size_t total = s->state.source_length;
    size_t from = proved->source.start;
    size_t to = from + proved->source.length;
    if (from < body || to > body + body_length || total < body + body_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char c = (unsigned char)bytes[i];
        if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7F)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    unsigned char *all = NULL;
    litryn_result r = litryn_allocate(s->allocator, total + 1, 1, (void **)&all);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_source_copy(s->source, s->state.revision, 0, total, all);
    const unsigned char *text = (const unsigned char *)bytes;
    unsigned char *indented = NULL; /* The typed text with each line ending indented. */
    size_t indented_size = 0;
    bool joined = false;
    if (r == LITRYN_OK)
    {
        r = verbatim_edit(s, all, body, body_length, action, &from, &to, &text, &length, &indented,
                          &indented_size, &joined);
    }
    /* One UTF-8 scalar each way, at the payload's edges nothing. */
    if (r == LITRYN_OK && joined)
    {
        /* verbatim_edit wrote the range and the text. */
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_BACKWARD && from == body)
    {
        *handled = false;
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_BACKWARD)
    {
        do
        {
            --from;
        } while (from > body && (all[from] & 0xC0) == 0x80);
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_FORWARD &&
             to == body + body_length)
    {
        *handled = false;
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_FORWARD)
    {
        do
        {
            ++to;
        } while (to < body + body_length && (all[to] & 0xC0) == 0x80);
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        text = (const unsigned char *)"\n";
        length = 1;
    }
    /* The delimiters around the payload: an optional line ending, then `[=*[` and `]=*]`. */
    size_t open = body;
    size_t close = body + body_length;
    bool open_line = false;
    bool close_line = false;
    if (r == LITRYN_OK)
    {
        if (open && all[open - 1] == '\n')
        {
            --open;
            open_line = true;
            open -= open && all[open - 1] == '\r';
        }
        else if (open && all[open - 1] == '\r')
        {
            --open;
            open_line = true;
        }
        if (close < total && all[close] == '\r')
        {
            ++close;
            close_line = true;
            close += close < total && all[close] == '\n';
        }
        else if (close < total && all[close] == '\n')
        {
            ++close;
            close_line = true;
        }
    }
    size_t level = 0;
    const bool braced = r == LITRYN_OK && *handled && open && all[open - 1] == '{';
    if (r == LITRYN_OK && *handled && braced)
    {
        if (close >= total || all[close] != '}')
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (r == LITRYN_OK && *handled)
    {
        if (!open || all[open - 1] != '[')
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            size_t at = open - 1;
            while (at && all[at - 1] == '=')
            {
                --at;
                ++level;
            }
            if (!at || all[at - 1] != '[')
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    const size_t new_length = body_length - (to - from) + length;
    if (r == LITRYN_OK && *handled && !new_length)
    {
        /* A payload left empty goes with its command, as the general edit takes it. */
        native_selection emptied = *proved;
        emptied.source.start = from;
        emptied.source.length = to - from;
        bool taken = false;
        r = general_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, &emptied, "", 0, out, &taken);
        if (r == LITRYN_OK && !taken)
        {
            *out = (litryn_live_update){.revision = id.revision};
        }
    }
    unsigned char *payload = NULL;
    if (r == LITRYN_OK && *handled && new_length)
    {
        r = litryn_allocate(s->allocator, new_length + 1, 1, (void **)&payload);
    }
    if (r == LITRYN_OK && *handled)
    {
        memcpy(payload, all + body, from - body);
        if (length) /* A removal may name no bytes. */
        {
            memcpy(payload + (from - body), text, length);
        }
        memcpy(payload + (from - body) + length, all + to, body + body_length - to);
        /* An edge line ending in the payload would be read as the delimiter's own. */
        const bool first_line = new_length && (payload[0] == '\n' || payload[0] == '\r');
        const bool last_line =
            new_length && (payload[new_length - 1] == '\n' || payload[new_length - 1] == '\r');
        /* A braced body stays braced while its braces balance: none closes before its start. */
        size_t depth = 0;
        bool balanced = braced;
        for (size_t i = 0; balanced && i < new_length; ++i)
        {
            depth += payload[i] == '{';
            balanced = payload[i] != '}' || depth-- != 0;
        }
        balanced = balanced && depth == 0;
        const size_t delimiter = braced ? 1 : level + 2; /* The opener's (and closer's) bytes. */
        size_t next = braced ? 0 : level;
        while (!balanced && literal_closes(payload, new_length, next))
        {
            ++next;
        }
        const bool regrouped = braced ? !balanced : next != level;
        char opener[72];
        char closer[72];
        if (next >= 64)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else
        {
            size_t opened = 0;
            if (braced && balanced)
            {
                opener[opened++] = '{';
            }
            else
            {
                opener[opened++] = '[';
                memset(opener + opened, '=', next);
                opened += next;
                opener[opened++] = '[';
            }
            /* A line ending after the opener makes the one before the closer a delimiter too. */
            const bool open_added = first_line && !open_line;
            const bool close_added = (open_line || open_added) && last_line && !close_line;
            if (open_added)
            {
                opener[opened++] = '\n';
            }
            size_t closed = 0;
            if (close_added)
            {
                closer[closed++] = '\n';
            }
            if (braced && balanced)
            {
                closer[closed++] = '}';
            }
            else
            {
                closer[closed++] = ']';
                memset(closer + closed, '=', next);
                closed += next;
                closer[closed++] = ']';
            }
            litryn_source_edit edits[3];
            size_t count = 0;
            /* The opener ends at `open`: `{`, or `[=*[` with `level` equals signs. */
            if (regrouped || open_added)
            {
                edits[count++] = (litryn_source_edit){.start = open - delimiter,
                                                      .delete_length = delimiter,
                                                      .insert = opener,
                                                      .insert_length = opened};
            }
            /* Text typed at the closer goes in the closer's own edit: edits start in order. */
            const bool at_closer = (regrouped || close_added) && from == close;
            char *joined_closer = NULL;
            if (at_closer && length + closed > sizeof closer)
            {
                r = litryn_allocate(s->allocator, length + closed, 1, (void **)&joined_closer);
            }
            if (r == LITRYN_OK && !at_closer)
            {
                edits[count++] = (litryn_source_edit){.start = from,
                                                      .delete_length = to - from,
                                                      .insert = (const char *)text,
                                                      .insert_length = length};
            }
            if (r == LITRYN_OK && (regrouped || close_added))
            {
                const char *end = closer;
                if (at_closer)
                {
                    char *both = joined_closer ? joined_closer : closer;
                    memmove(both + length, closer, closed);
                    if (length)
                    {
                        memcpy(both, text, length);
                    }
                    end = both;
                }
                edits[count++] =
                    (litryn_source_edit){.start = close,
                                         .delete_length = delimiter,
                                         .insert = end,
                                         .insert_length = closed + (at_closer ? length : 0)};
            }
            if (r == LITRYN_OK)
            {
                r = litryn_live_apply(s, id.epoch, id.revision, edits, count, out);
            }
            if (joined_closer)
            {
                litryn_deallocate(s->allocator, joined_closer, length + closed, 1);
            }
            if (r == LITRYN_OK && out->committed)
            {
                const size_t moved = opened - delimiter;
                s->post = (litryn_authored_edit_post_selection){
                    .source_id = {11103},
                    .revision = out->revision,
                    .start = from + moved + length,
                    .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                    .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                    .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
            }
        }
        litryn_deallocate(s->allocator, payload, new_length + 1, 1);
    }
    if (indented)
    {
        litryn_deallocate(s->allocator, indented, indented_size, 1);
    }
    litryn_deallocate(s->allocator, all, total + 1, 1);
    return r;
}

litryn_live_edit_refusal litryn_live_edit_refused(const litryn_live_session *s, size_t *start,
                                                  size_t *length)
{
    if (!s || !start || !length)
    {
        return LITRYN_LIVE_EDIT_REFUSAL_NONE;
    }
    *start = s->refusal_start;
    *length = s->refusal_length;
    return s->refusal;
}

void litryn_live_keep_style(litryn_live_session *s, bool kept)
{
    if (s)
    {
        s->keep_style = kept;
    }
}

void litryn_live_kept_spelling(const litryn_live_session *s, size_t *open, size_t *close)
{
    *open = s ? s->kept_written[0] : 0;
    *close = s ? s->kept_written[1] : 0;
}

/* A deletion `edit` of all of the text `selection` with the formatting around it, nothing else
 * (EDITING "Inside fixed formatting"): its headers [edit start, selection) and closers (selection,
 * edit end), kept for typing at its caret; a link goes with its target and is not kept. Called
 * before the deletion is applied, while its bytes stand. */
static litryn_result kept_style_record(litryn_live_session *s,
                                       litryn_authored_edit_selection selection,
                                       const litryn_source_edit *edit)
{
    s->kept_revision = 0;
    const size_t end = edit->start + edit->delete_length;
    const size_t text_end = selection.start + selection.length;
    if (edit->insert_length || !selection.length || edit->start >= selection.start ||
        text_end >= end || selection.start - edit->start < 2)
    {
        return LITRYN_OK;
    }
    if (!s->kept_style.element_size)
    {
        litryn_result r = litryn_vector_init(&s->kept_style, s->allocator, 1, 1);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const size_t open = selection.start - edit->start, close = end - text_end;
    litryn_vector_clear(&s->kept_style);
    litryn_result r = litryn_vector_reserve(&s->kept_style, open + close);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *bytes = s->kept_style.data;
    r = litryn_source_copy(s->source, s->state.revision, edit->start, open, bytes);
    r = r == LITRYN_OK
            ? litryn_source_copy(s->source, s->state.revision, text_end, close, bytes + open)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* Headers each end at their `{` and closers are `}` alone; a \link's does not carry over. */
    bool kept = bytes[open - 1] == '{';
    for (size_t i = 0; kept && i < close; ++i)
    {
        kept = bytes[open + i] == '}';
    }
    static const char link[] = "\\link";
    for (size_t i = 0; kept && i + sizeof(link) - 1 <= open; ++i)
    {
        kept = memcmp(bytes + i, link, sizeof(link) - 1) != 0;
    }
    if (kept)
    {
        s->kept_style.length = open + close;
        s->kept_open = open;
        s->kept_at = edit->start;
        s->kept_revision = UINT64_MAX; /* Set to the deletion's revision once it commits. */
    }
    return LITRYN_OK;
}

/* Typed text `edit` at the caret a kept style's deletion left, its caret unmoved
 * (litryn_live_keep_style): rewritten into *buffer (the caller's to free) with the style's headers
 * before and closers after it, the caret after the text inside them. *buffer stays NULL where the
 * style does not apply. */
static litryn_result kept_style_write(litryn_live_session *s, bool keep, litryn_u64 revision,
                                      litryn_source_edit *edit,
                                      litryn_authored_edit_post_selection *post,
                                      unsigned char **buffer, size_t *buffer_size)
{
    *buffer = NULL;
    *buffer_size = 0;
    if (!keep || !s->kept_revision || s->kept_revision != revision || edit->delete_length ||
        !edit->insert_length || edit->start != s->kept_at)
    {
        return LITRYN_OK;
    }
    const size_t open = s->kept_open, close = s->kept_style.length - open;
    if (edit->insert_length > SIZE_MAX - s->kept_style.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t size = s->kept_style.length + edit->insert_length;
    litryn_result r = litryn_allocate(s->allocator, size, 1, (void **)buffer);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const unsigned char *style = s->kept_style.data;
    memcpy(*buffer, style, open);
    memcpy(*buffer + open, edit->insert, edit->insert_length);
    memcpy(*buffer + open + edit->insert_length, style + open, close);
    *buffer_size = size;
    post->start = edit->start + open + edit->insert_length;
    post->length = 0;
    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    edit->insert = *buffer;
    edit->insert_length = size;
    s->kept_written[0] = open;
    s->kept_written[1] = close;
    return LITRYN_OK;
}

/* The displayed paragraph holding logical `at`: the last whose text reaches it from before
 * (`before`), else the first whose text starts at or holds it. SIZE_MAX for none. */
static size_t displayed_paragraph(const litryn_evaluated_snapshot *v, size_t at, bool before)
{
    size_t found = SIZE_MAX;
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const size_t start = v->paragraphs[i].logical_start;
        const size_t end = start + v->paragraphs[i].logical_length;
        if (before ? start < at && at <= end : start <= at && at < end)
        {
            found = i;
            if (!before)
            {
                break;
            }
        }
    }
    return found;
}

/* An edit's Unicode seam into the kept text after it as its result shows it (EDITING
 * "Displayed seams"): the kept text before it from its paragraph's start, the typed text, and the
 * kept text after it, streamed as one. Where the seam joins the kept text after to the grapheme
 * before it (a combining mark brought against a letter), `joined` is the source range of the kept
 * bytes that grapheme continues into, which the caret lands after; else it is empty. A range's ends
 * lie in the paragraphs of its first and last stops' targets; Backspace at a paragraph's start or
 * Delete at its end joins it to the paragraph before or after. Any other edit joins nothing here,
 * nor does a join whose bytes are not written byte for byte. */
static litryn_result displayed_seam(const native_selection *proved, litryn_live_edit_action action,
                                    const void *bytes, size_t length, size_t joined[2])
{
    joined[0] = joined[1] = 0;
    const litryn_evaluated_snapshot *v = &proved->view;
    size_t left_start, left_end, right_start, right_end, right_paragraph;
    if (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && proved->logical_length)
    {
        size_t p = selection_paragraph(proved, proved->first_target);
        size_t q = selection_paragraph(proved, proved->last_target);
        if (p == SIZE_MAX)
        {
            p = displayed_paragraph(v, proved->logical, false);
        }
        if (q == SIZE_MAX)
        {
            q = displayed_paragraph(v, proved->logical + proved->logical_length, true);
        }
        if (p == SIZE_MAX || q == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        left_start = v->paragraphs[p].logical_start;
        left_end = proved->logical;
        right_start = proved->logical + proved->logical_length;
        right_end = v->paragraphs[q].logical_start + v->paragraphs[q].logical_length;
        right_paragraph = q;
    }
    else if ((action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ||
              action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
             !proved->logical_length)
    {
        const size_t p = selection_paragraph(proved, proved->target);
        if (p == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_text_paragraph *at = &v->paragraphs[p];
        const bool backward = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        if (backward ? proved->logical != at->logical_start || !p
                     : proved->logical != at->logical_start + at->logical_length ||
                           p + 1 == v->paragraph_count)
        {
            return LITRYN_OK;
        }
        const litryn_text_paragraph *left = backward ? &v->paragraphs[p - 1] : at;
        const litryn_text_paragraph *right = backward ? at : &v->paragraphs[p + 1];
        left_start = left->logical_start;
        left_end = left->logical_start + left->logical_length;
        right_start = right->logical_start;
        right_end = right->logical_start + right->logical_length;
        right_paragraph = backward ? p : p + 1;
    }
    else
    {
        return LITRYN_OK;
    }
    if (left_start > left_end || left_end > right_start || right_start > right_end ||
        right_end > v->text_length)
    {
        return LITRYN_OK; /* Not one stream here: nothing joins across it. */
    }
    litryn_editor_delete_pass_measurement measured;
    bool valid = true;
    size_t joining = 0;
    litryn_result r = litryn_editor_delete_validate_text_seam(
        v->text + left_start, left_end - left_start, bytes, length, v->text + right_start,
        right_end - right_start, &valid, &joining, &measured);
    const litryn_text_paragraph *q = &v->paragraphs[right_paragraph];
    const size_t n = v->identity.source_length;
    size_t first = 0, last = 0;
    if (r == LITRYN_OK && joining && free_source(v, q, right_start, n, &first) &&
        free_source(v, q, right_start + joining - 1, n, &last) && first <= last &&
        last - first == joining - 1)
    {
        joined[0] = first; /* One text's bytes, as shown. */
        joined[1] = last + 1;
    }
    return r;
}

/* The caret after an edit whose seam joined kept text to the grapheme before it stands after
 * that grapheme (EDITING "Displayed seams"): the kept bytes `joined` (old source) map through the
 * edits, which address the old source in order, to the new; an edit reaching into them leaves the
 * planned caret. */
static void after_join(const size_t joined[2], const litryn_source_edit *edits, size_t count,
                       litryn_authored_edit_post_selection *post)
{
    if (joined[0] == joined[1] || post->length || post->kind != LITRYN_AUTHORED_EDIT_POST_TEXT)
    {
        return;
    }
    size_t end = joined[1];
    for (size_t i = 0; i < count && edits[i].start < joined[1]; ++i)
    {
        if (edits[i].start + edits[i].delete_length > joined[0] || edits[i].start > joined[0])
        {
            return;
        }
        end = end - edits[i].delete_length + edits[i].insert_length;
    }
    if (end >= post->start)
    {
        post->start = end;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
}

/* Whether two texts of the selection's owner, `first` before `second` (local targets), meet as
 * one paragraph's ordinary text in this file: one paragraph, neither a literal group's payload, and
 * no table cell's boundary between them. */
static litryn_result local_texts_meet(litryn_live_session *s, const native_selection *proved,
                                      size_t first, size_t second, bool *meet)
{
    *meet = false;
    const size_t local[2] = {first, second};
    const litryn_forward_targets *targets = &proved->owner->edits;
    const size_t paragraph = target_paragraph(&proved->view, targets, local[0]);
    if (paragraph == SIZE_MAX || paragraph != target_paragraph(&proved->view, targets, local[1]))
    {
        return LITRYN_OK;
    }
    /* Ordinary text on both sides, in this file: not a literal group's payload, nor two cells. */
    const litryn_authored_result *authored = document_authored(s);
    litryn_authored_origin whole[2];
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_forward_target *t =
            &((const litryn_forward_target *)targets->targets.data)[local[i]];
        litryn_authored_text_fragment fragment;
        if (t->kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            return LITRYN_OK;
        }
        r = litryn_authored_result_text_fragment(authored, t->owner, 0, &fragment);
        if (r == LITRYN_OK)
        {
            r = litryn_edit_node_whole(authored, t->owner, &whole[i]);
        }
        if (r != LITRYN_OK || fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM ||
            whole[i].source_entry != 0)
        {
            return r;
        }
    }
    const size_t from = whole[0].start + whole[0].length;
    const size_t to = whole[1].start;
    litryn_authored_handle root;
    bool crosses = false;
    r = litryn_authored_result_root_content(authored, &root);
    if (r == LITRYN_OK && from <= to)
    {
        r = litryn_authored_cell_boundary(authored, root, from, to, &crosses);
    }
    *meet = r == LITRYN_OK && from <= to && !crosses;
    return r;
}

/* local_texts_meet for two stops' targets of the interaction, in one story. */
static litryn_result texts_meet(litryn_live_session *s, const native_selection *proved,
                                litryn_inspection_identity identity, size_t first, size_t second,
                                bool *meet)
{
    *meet = false;
    size_t local[2] = {first, second};
    size_t story[2] = {0, 0};
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    for (size_t i = 0; scene && i < 2; ++i)
    {
        litryn_native_scene_ref ref;
        const litryn_result r = litryn_native_scene_target(scene, identity, local[i], &ref);
        if (r != LITRYN_OK)
        {
            return r;
        }
        local[i] = ref.local;
        story[i] = ref.story;
    }
    return story[0] != story[1] ? LITRYN_OK : local_texts_meet(s, proved, local[0], local[1], meet);
}

/* The stop of one transparent boundary's other source representative beside `stop` (after `a`
 * in `a\strong{bc}`, before `b` inside it): where `stop` stands at its text's edge, with nothing
 * of that text beyond it, and the neighbouring text, in the same paragraph, begins (ends) there.
 * SIZE_MAX for none. */
static litryn_result representative(litryn_live_session *s, const native_selection *proved,
                                    const litryn_native_edit *v,
                                    litryn_inspection_identity identity, size_t stop, bool next,
                                    size_t *out)
{
    *out = SIZE_MAX;
    litryn_native_edit_hit hit;
    litryn_result r = litryn_native_edit_adjacent(v, identity, stop, next, &hit);
    if (r != LITRYN_OK || hit.outcome != LITRYN_NATIVE_EDIT_NONE)
    {
        return r;
    }
    litryn_native_edit_stop at;
    r = litryn_native_edit_stop_get(v, identity, stop, &at);
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_beside(v, identity, stop, next, &hit);
    }
    if (r != LITRYN_OK || hit.outcome != LITRYN_NATIVE_EDIT_CARET)
    {
        return r;
    }
    bool meet = false;
    r = texts_meet(s, proved, identity, next ? at.target : hit.stop.target,
                   next ? hit.stop.target : at.target, &meet);
    if (r == LITRYN_OK && meet)
    {
        *out = hit.stop.id;
    }
    return r;
}

/* One transparent boundary's two source representatives reach the same character (EDITING
 * "Inside fixed formatting"). Backspace or Delete from a stop at its text's edge,
 * which a host sends as the action itself (it finds no stop beside it in that text), deletes the
 * character beside the other representative, as the range from there to its adjacent stop; a
 * range whose end stands at its text's edge, holding none of that text, ends at the other
 * representative instead. Texts in different paragraphs share no such boundary. */
static litryn_result edit_representatives(litryn_live_session *s, litryn_live_edit_target *id,
                                          litryn_live_edit_action *action, const void **bytes,
                                          size_t *length, native_selection *proved)
{
    const bool deletion =
        *action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || *action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
    if (id->anchor == id->focus ? !deletion : !proved->logical_length || deletion)
    {
        return LITRYN_OK;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    const litryn_native_edit *v = proved->owner->interaction.geometry;
    litryn_native_edit_view g;
    litryn_result r;
    if (scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(scene, &current);
        v = current.interaction;
    }
    else
    {
        r = LITRYN_OK;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_get(v, &g);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_live_edit_target moved = *id;
    if (id->anchor == id->focus)
    {
        const bool forward = *action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
        size_t other;
        litryn_native_edit_hit far;
        r = representative(s, proved, v, g.identity, id->anchor, forward, &other);
        if (r != LITRYN_OK || other == SIZE_MAX)
        {
            return r;
        }
        r = litryn_native_edit_adjacent(v, g.identity, other, forward, &far);
        if (r != LITRYN_OK || far.outcome != LITRYN_NATIVE_EDIT_CARET)
        {
            return r;
        }
        moved.anchor = other;
        moved.focus = far.stop.id;
    }
    else
    {
        litryn_native_edit_stop a;
        litryn_native_edit_stop f;
        r = litryn_native_edit_stop_get(v, g.identity, id->anchor, &a);
        if (r == LITRYN_OK)
        {
            r = litryn_native_edit_stop_get(v, g.identity, id->focus, &f);
        }
        const bool anchor_first = a.logical < f.logical;
        size_t ends[2] = {id->anchor, id->focus};
        for (size_t e = 0; r == LITRYN_OK && e < 2; ++e)
        {
            /* The range's earlier end looks forward, its later one back. */
            size_t other;
            r = representative(s, proved, v, g.identity, ends[e], (e == 0) == anchor_first, &other);
            if (r == LITRYN_OK && other != SIZE_MAX)
            {
                ends[e] = other;
            }
        }
        if (r != LITRYN_OK || (ends[0] == id->anchor && ends[1] == id->focus))
        {
            return r;
        }
        moved.anchor = ends[0];
        moved.focus = ends[1];
    }
    litryn_native_edit_stop first;
    r = litryn_native_edit_stop_get(v, g.identity, moved.anchor, &first);
    if (r != LITRYN_OK)
    {
        return r;
    }
    moved.target = first.target;
    native_selection again;
    r = native_selection_get(s, moved, &again);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *proved = again;
    *id = moved;
    if (deletion)
    {
        *action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
        *bytes = "";
        *length = 0;
    }
    return LITRYN_OK;
}

/* The forward planners' allowances (forward_targets.h). A plan inspects its paragraph's text, a
 * single word or run as long as the source allows (DEVELOPMENT "No artificial limits"), so the
 * planner's byte allowance grows with the source: four times its length, never less than the fixed
 * allowance that bounds an ordinary paragraph. Measured in a 1 MiB word, an edit needs: typing less
 * than its length, erasing a letter more than it, Enter more than twice it but less than three
 * times. The storage holds the allowance twice beside the targets' index (a scoped plan's source
 * copy and fragments). */
static litryn_forward_limits forward_limits(const litryn_live_session *s)
{
    litryn_forward_limits limits = {10000,  200000,  2000000, 64000000,
                                    100000, 1000000, 10000,   10000};
    const size_t length = litryn_source_length(s->source);
    const size_t bytes = length > SIZE_MAX / 16 ? SIZE_MAX / 4 : length * 4;
    if (bytes > limits.planner_bytes)
    {
        limits.planner_bytes = bytes;
        limits.storage_bytes = limits.storage_bytes > SIZE_MAX - 2 * bytes
                                   ? SIZE_MAX
                                   : limits.storage_bytes + 2 * bytes;
    }
    return limits;
}

/* The name a planner's refusal reaches the person by (litryn_live_edit_refusal), when the
 * general edit does not take it either: none for a form the general edit's check refused. */
static litryn_live_edit_refusal capability_refusal(litryn_authored_edit_capability capability)
{
    switch (capability)
    {
        case LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE:
            return LITRYN_LIVE_EDIT_REFUSAL_PROFILE;
        case LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT:
        case LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT:
            return LITRYN_LIVE_EDIT_REFUSAL_SOURCE;
        default:
            return LITRYN_LIVE_EDIT_REFUSAL_NONE;
    }
}

/* Reading order of two stops of one story: by logical position, story-wide; at one position a
 * text's end comes before the next one's start. Negative when A comes first. */
static int stop_order(const litryn_native_edit_stop *a, const litryn_native_edit_stop *b)
{
    if (a->logical != b->logical)
    {
        return a->logical < b->logical ? -1 : 1;
    }
    return a->after == b->after ? 0 : a->after ? -1 : 1;
}

/* Backspace or Delete at a caret whose text has no stop beside it (beside an inline object, a
 * field, a note's mark, a paragraph's edge): the range from the caret to the nearest stop before
 * it (after it) in its story's reading order whose range holds source bytes, in whatever text or
 * object that stands. *found is false where there is none. */
static litryn_result adjacent_target(litryn_live_session *s, litryn_live_edit_target id,
                                     bool forward, litryn_live_edit_target *out,
                                     native_selection *ranged, bool *found)
{
    *found = false;
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    native_selection proved;
    litryn_result r = native_selection_get(s, id, &proved);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_edit *v = proved.owner->interaction.geometry;
    if (scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(scene, &current);
        v = current.interaction;
    }
    litryn_native_edit_view g;
    litryn_native_edit_stop floor;
    r = r == LITRYN_OK ? litryn_native_edit_get(v, &g) : r;
    r = r == LITRYN_OK ? litryn_native_edit_stop_get(v, g.identity, id.anchor, &floor) : r;
    size_t story = 0;
    if (r == LITRYN_OK && scene)
    {
        litryn_native_scene_ref ref;
        r = litryn_native_scene_target(scene, g.identity, floor.target, &ref);
        story = ref.story;
    }
    const int side = forward ? 1 : -1;
    litryn_native_edit_stop here = floor;
    /* Stops at the caret's own position (an object's edge beside it) span no bytes: past them. */
    for (int tries = 0; r == LITRYN_OK && tries < 4; ++tries)
    {
        size_t best = SIZE_MAX;
        litryn_native_edit_stop chosen = {0};
        for (size_t i = 0; i < g.count * 2; ++i)
        {
            litryn_native_edit_stop stop;
            if (litryn_native_edit_stop_get(v, g.identity, i, &stop) != LITRYN_OK ||
                stop_order(&stop, &floor) * side <= 0 ||
                (best != SIZE_MAX && stop_order(&stop, &chosen) * side >= 0))
            {
                continue;
            }
            litryn_native_scene_ref ref;
            if (scene &&
                (litryn_native_scene_target(scene, g.identity, stop.target, &ref) != LITRYN_OK ||
                 ref.story != story))
            {
                continue;
            }
            best = i;
            chosen = stop;
        }
        if (best == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        *out = id;
        out->anchor = here.id;
        out->target = here.target;
        out->focus = best;
        r = native_selection_get(s, *out, ranged);
        if (r == LITRYN_OK && ranged->source.length)
        {
            /* The far side of another paragraph's first (last) cluster, whose near side the
             * caret's own stop stands for: the key joins the two paragraphs, not that cluster. */
            *found = true;
            if (chosen.target != here.target && chosen.after == forward)
            {
                const size_t start = ranged->source.start;
                const size_t end = start + ranged->source.length;
                r = litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax,
                                                       forward ? start : end, forward ? end : start,
                                                       found);
            }
            return r;
        }
        /* A stop at the caret's own place (the end of the text before an object) stands for the
         * caret from there on; one no range reaches from the caret: the next. */
        here = r == LITRYN_OK && chosen.target != here.target ? chosen : here;
        r = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
        floor = chosen;
    }
    return r;
}

/* The general edit (EDITING "The general edit"): a typed edit over a selection, or Backspace or
 * Delete joining a text to the one beside it, that the specialised planners do not take, made by
 * rewriting the affected paragraphs' source and committed when their paragraph-scoped check adds
 * no problem, as one transaction. *taken is false when the source holds no form it rewrites (the
 * caller's refusal stands); a check that fails is an internal error, never a named refusal. */
static litryn_result general_edit(litryn_live_session *s, litryn_live_edit_target id,
                                  litryn_live_edit_action action, const native_selection *proved,
                                  const void *bytes, size_t length, litryn_live_update *out,
                                  bool *taken)
{
    *taken = false;
    size_t from = proved->source.start;
    size_t to = from + proved->source.length;
    const litryn_forward_targets *targets = &proved->owner->edits;
    const litryn_forward_target *all = targets->targets.data;
    const bool deletion =
        action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
    if (deletion && from == to)
    {
        /* The text beside, whose end (Backspace) or start (Delete) the key joins to. */
        const bool backward = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        size_t beside = backward ? proved->target - 1 : proved->target + 1;
        /* Past texts showing nothing (the line ending between two blocks). */
        while (beside < targets->targets.length && (!backward || proved->target) &&
               all[beside].kind == LITRYN_FORWARD_TARGET_TEXT && !all[beside].logical_length &&
               all[beside].authority == all[proved->target].authority)
        {
            if (backward && !beside)
            {
                return LITRYN_OK;
            }
            beside = backward ? beside - 1 : beside + 1;
        }
        litryn_authored_origin text;
        if (beside >= targets->targets.length || (backward && !proved->target) ||
            all[beside].authority != all[proved->target].authority ||
            all[beside].kind != LITRYN_FORWARD_TARGET_TEXT ||
            litryn_edit_node_whole(document_authored(s), all[beside].owner, &text) != LITRYN_OK ||
            text.source_entry)
        {
            return LITRYN_OK;
        }
        from = backward ? text.start + text.length : from;
        to = backward ? to : text.start;
    }
    else if (deletion || (from == to && action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !length))
    {
        return LITRYN_OK;
    }
    /* Both ends in this file's own text or objects. */
    const size_t ends[2] = {proved->first_target, proved->last_target};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_origin text;
        if (ends[i] >= targets->targets.length ||
            (all[ends[i]].kind != LITRYN_FORWARD_TARGET_TEXT &&
             all[ends[i]].kind != LITRYN_FORWARD_TARGET_OBJECT) ||
            litryn_edit_node_whole(document_authored(s), all[ends[i]].owner, &text) != LITRYN_OK ||
            text.source_entry)
        {
            return LITRYN_OK;
        }
    }
    if (from > to || (from == to && deletion))
    {
        return LITRYN_OK;
    }
    /* A grapheme the seam joins takes the caret after it (EDITING "Displayed seams"). */
    size_t joined[2];
    litryn_result r = displayed_seam(proved, action, bytes, length, joined);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* No one displayed stream (a range from a note's text into the story, which the plan
         * keeps to the note): nothing joins. */
        r = LITRYN_OK;
        joined[0] = joined[1] = 0;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_general_edit *g = NULL;
    r = litryn_general_edit_plan(s->allocator, s->source, s->state.revision, s->syntax, from, to,
                                 action == LITRYN_LIVE_EDIT_REPLACE_RANGE ? bytes : NULL,
                                 action == LITRYN_LIVE_EDIT_REPLACE_RANGE ? length : 0,
                                 action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                     ? LITRYN_GENERAL_EDIT_SPLIT
                                     : LITRYN_GENERAL_EDIT_REPLACE,
                                 s->policy.line_ending, &g);
    if (r != LITRYN_OK || !g)
    {
        return r;
    }
    *taken = true;
    bool clean = false;
    const litryn_source_edit *edits = litryn_general_edit_edits(g);
    const size_t count = litryn_general_edit_count(g);
    if (!count)
    {
        /* Nothing to change (a range from a note's end into the story, deleted). */
        *out = (litryn_live_update){.revision = id.revision};
        litryn_general_edit_destroy(g);
        return LITRYN_OK;
    }
    r = litryn_general_edit_verify(g, &clean);
    if (r == LITRYN_OK && !clean)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* Internal: the rewrite would not stay well formed. */
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply(s, id.epoch, id.revision, edits, count, out);
        if (r == LITRYN_OK && out->committed)
        {
            s->post = litryn_general_edit_post(g);
            after_join(joined, edits, count, &s->post);
        }
    }
    litryn_general_edit_destroy(g);
    return r;
}

/* Backspace at a text's start after a call standing apart from it, an object or a generated
 * block, with only spacing between (Delete at a text's end before one): the call goes whole with
 * the spacing after it, the text moving up to its place (EDITING "The general edit"). *taken is
 * false where no such call stands beside. */
static litryn_result call_beside(litryn_live_session *s, litryn_live_edit_target id, bool backward,
                                 const native_selection *proved, litryn_live_update *out,
                                 bool *taken)
{
    *taken = false;
    const litryn_forward_targets *targets = &proved->owner->edits;
    const litryn_forward_target *all = targets->targets.data;
    if (backward ? !proved->target : proved->target + 1 >= targets->targets.length)
    {
        return LITRYN_OK;
    }
    const size_t beside = backward ? proved->target - 1 : proved->target + 1;
    litryn_authored_origin text;
    if (all[beside].authority != all[proved->target].authority ||
        (all[beside].kind != LITRYN_FORWARD_TARGET_TEXT &&
         all[beside].kind != LITRYN_FORWARD_TARGET_OBJECT) ||
        litryn_edit_node_whole(document_authored(s), all[beside].owner, &text) != LITRYN_OK ||
        text.source_entry)
    {
        return LITRYN_OK;
    }
    const size_t caret = proved->source.start;
    /* The bytes between the caret and the text or object beside, that object's own too. */
    const bool object = all[beside].kind == LITRYN_FORWARD_TARGET_OBJECT;
    const size_t from = backward ? (object ? text.start : text.start + text.length) : caret;
    const size_t to = backward ? caret : (object ? text.start + text.length : text.start);
    if (from >= to || (backward ? text.start + text.length > caret : text.start < caret))
    {
        return LITRYN_OK;
    }
    size_t start = 0, end = 0;
    bool found = false;
    litryn_result r = litryn_general_edit_lone_call(s->source, s->state.revision, s->syntax, from,
                                                    to, &start, &end, &found);
    if (r != LITRYN_OK || !found)
    {
        return r;
    }
    native_selection range = *proved;
    range.source.start = backward ? start : caret;
    range.source.length = backward ? caret - start : end - caret;
    return general_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, &range, "", 0, out, taken);
}

litryn_result litryn_live_edit(litryn_live_session *s, litryn_live_edit_target id,
                               litryn_live_edit_action action, const void *bytes, size_t length,
                               litryn_live_update *out, litryn_authored_edit_measurement *work)
{
    if (!s || !out || !work || !s->policy.editable || !s->policy.native || !s->state.derived ||
        (!bytes && length) || action < LITRYN_LIVE_EDIT_REPLACE_RANGE ||
        action > LITRYN_LIVE_EDIT_DELETE_FORWARD || (action && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    const bool keep = s->keep_style;
    s->keep_style = false;
    native_selection proved;
    litryn_result r = native_selection_get(s, id, &proved);
    if (r == LITRYN_OK && id.anchor != id.focus &&
        (action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD))
    {
        /* Backspace or Delete with the range the host stepped to its adjacent stop: a stop stands
         * only at a grapheme boundary (a grapheme's pieces are joined cells), so the key deletes
         * whole graphemes as the range's deletion (EDITING "Unicode boundaries"). */
        action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
        bytes = "";
    }
    if (r == LITRYN_OK)
    {
        r = edit_representatives(s, &id, &action, &bytes, &length, &proved);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        /* Enter in a table's cell writes a line break, `\newline{}`, as one typed there: a bare
         * cell holds no blank line, and a cell's paragraphs are written in Source (LANGUAGE
         * "Tables"). An Enter from a cell's text to another's stays a range's, and refuses. */
        litryn_authored_handle root;
        bool same = false;
        r = litryn_authored_result_root_content(document_authored(s), &root);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_same_cell(document_authored(s), root, proved.source.start,
                                          proved.source.start + proved.source.length, &same);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (same)
        {
            action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
            bytes = "\n";
            length = 1;
        }
    }
    bool literal = false;
    r = literal_edit(s, id, action, &proved, bytes, length, &literal, out);
    if (literal)
    {
        if (r == LITRYN_OK)
        {
            ++s->state.edit_operations;
            *work = (litryn_authored_edit_measurement){0};
        }
        return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    const litryn_evaluated_view *semantic = litryn_render_frame_semantics(proved.owner->frame);
    const litryn_forward_targets *targets = &proved.owner->edits;
    const litryn_evaluated_snapshot view = proved.view;
    const litryn_authored_edit_selection selection = proved.source;
    const size_t logical = proved.logical;
    const size_t logical_length = proved.logical_length;
    const size_t first_target = proved.first_target;
    const size_t last_target = proved.last_target;
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && id.anchor != id.focus && !selection.length)
    {
        /* A range holding no source (two stops at one place): Enter at its caret. */
        litryn_live_edit_target caret = id;
        caret.focus = id.anchor;
        return litryn_live_edit(s, caret, action, bytes, length, out, work);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement measured;
    s->limited = false;
    /* A selected deletion needs survivor affinity and persistent-empty policy,
     * including when both stops belong to one Text. Literal empty replacement
     * alone can leave BEFORE_NEXT at a Text end with no following native stop. */
    if (proved.cross_target ||
        (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !length && selection.length))
    {
        litryn_editor_range_measurement unicode;
        if (!selection.length)
        {
            /* Two stops at one place: typing goes in at the caret; a deletion has nothing. */
            litryn_live_edit_target caret = id;
            caret.focus = id.anchor;
            if (length)
            {
                return litryn_live_edit(s, caret, action, bytes, length, out, work);
            }
            *out = (litryn_live_update){.revision = id.revision};
            ++s->state.edit_operations;
            *work = (litryn_authored_edit_measurement){0};
            return LITRYN_OK;
        }
        if (logical_length)
        {
            r = litryn_forward_range_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                          document_authored(s), first_target, last_target,
                                          selection, (unsigned)action, s->policy.line_ending, bytes,
                                          length, forward_limits(s), &plan, &disposition,
                                          &capability, &measured, &unicode);
        }
        else
        {
            /* Source with no text of its own (a space the line drops, a mark): the general
             * edit's. */
            disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            measured = (litryn_authored_edit_measurement){0};
        }
    }
    else
    {
        r = litryn_forward_target_plan(
            s->allocator, targets, semantic, s->source, s->syntax, document_authored(s),
            proved.target, selection, (unsigned)action, s->policy.line_ending, bytes, length,
            forward_limits(s), &plan, &disposition, &capability, &measured);
        /* Enter over a selection in one Text that its paragraph's whole projection refuses (a
         * \block's body beside a heading, list, table or nested block) is the range planner's,
         * whose projection is windowed: structure a separator parts from it is an opaque
         * neighbour (EDITING "Presentation flow"). */
        /* Spaces typed over all of a Text, which its own planner keeps no Text of only, are the
         * range planner's too: a wrapper holding all of it keeps the space (`a\strong{ }d`). */
        if (r == LITRYN_OK && selection.length && logical_length &&
            disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
            (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK ||
             (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && length &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK)))
        {
            litryn_authored_text_edit_plan_destroy(plan);
            plan = NULL;
            litryn_editor_range_measurement unicode;
            r = litryn_forward_range_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                          document_authored(s), first_target, last_target,
                                          selection, (unsigned)action, s->policy.line_ending, bytes,
                                          length, forward_limits(s), &plan, &disposition,
                                          &capability, &measured, &unicode);
        }
    }
    if (r == LITRYN_ERROR_INVALID_ARGUMENT && !s->limited)
    {
        /* A form the specialised planners cannot read (a range from a note's text to an object
         * in it): the general edit's. */
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
        disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        measured = (litryn_authored_edit_measurement){0};
        r = LITRYN_OK;
    }
    if (r != LITRYN_OK)
    {
        return s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    if (disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
        bool taken = false;
        if ((action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ||
             action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
            id.anchor == id.focus)
        {
            r = call_beside(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, &proved, out,
                            &taken);
            if (r != LITRYN_OK || taken)
            {
                if (r == LITRYN_OK)
                {
                    ++s->state.edit_operations;
                    *work = measured;
                }
                return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
            }
            /* The key's reach, as a range: the object, field or mark beside the caret goes
             * whole, and a paragraph's edge joins; a table cell's edge holds. */
            litryn_live_edit_target reach;
            native_selection ranged;
            r = adjacent_target(s, id, action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &reach, &ranged,
                                &taken);
            litryn_authored_handle root;
            bool crosses = false;
            if (r == LITRYN_OK && taken)
            {
                r = litryn_authored_result_root_content(document_authored(s), &root);
                r = r == LITRYN_OK ? litryn_authored_cell_boundary(
                                         document_authored(s), root, ranged.source.start,
                                         ranged.source.start + ranged.source.length, &crosses)
                                   : r;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (taken && !crosses)
            {
                return litryn_live_edit(s, reach, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 0, out, work);
            }
            taken = false;
        }
        r = general_edit(s, id, action, &proved, bytes, length, out, &taken);
        if (r == LITRYN_OK && !taken &&
            (action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ||
             action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
            id.anchor == id.focus)
        {
            /* At its story's first (last) place or a table cell's edge the key does nothing, as
             * in Word. */
            *out = (litryn_live_update){.revision = id.revision};
            taken = true;
        }
        if (taken || r != LITRYN_OK)
        {
            if (r == LITRYN_OK)
            {
                ++s->state.edit_operations;
                *work = measured;
            }
            return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
        }
        /* Refused: say so when the range crossed a table cell's edge (from a cell to text outside
         * its table, which no clearing takes). */
        const size_t from = selection.start, to = selection.start + selection.length;
        litryn_authored_handle root;
        bool crosses = false;
        if (from < to &&
            litryn_authored_result_root_content(document_authored(s), &root) == LITRYN_OK &&
            litryn_authored_cell_boundary(document_authored(s), root, from, to, &crosses) ==
                LITRYN_OK &&
            crosses)
        {
            s->refusal = LITRYN_LIVE_EDIT_REFUSAL_CELL_BOUNDARY;
            s->refusal_start = from;
            s->refusal_length = to - from;
        }
        else
        {
            s->refusal = capability_refusal(capability);
            s->refusal_start = selection.start;
            s->refusal_length = selection.length;
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Visible no-op preserves intentional source spelling, including escapes
     * and collapsed spaces. Permission and payload were validated above. */
    if ((!proved.cross_target && action == LITRYN_LIVE_EDIT_REPLACE_RANGE &&
         length == logical_length && (!length || !memcmp(bytes, view.text + logical, length))) ||
        disposition == LITRYN_AUTHORED_EDIT_NOOP)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        *out = (litryn_live_update){.revision = id.revision};
        ++s->state.edit_operations;
        *work = measured;
        return LITRYN_OK;
    }
    /* A grapheme the seam joins (a combining mark brought against the letter before, two
     * regional indicators made one flag) takes the caret after it. */
    size_t joined[2];
    r = displayed_seam(&proved, action, bytes, length, joined);
    if (r != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return r;
    }
    const size_t edit_count = litryn_authored_text_edit_plan_edit_count(plan);
    litryn_source_edit *edits = NULL;
    size_t edit_storage = 0;
    if (!edit_count || edit_count > s->policy.edits || edit_count > SIZE_MAX / sizeof(*edits))
    {
        r = LITRYN_ERROR_LIMIT;
    }
    else
    {
        edit_storage = edit_count * sizeof(*edits);
        r = litryn_allocate(s->allocator, edit_storage, _Alignof(litryn_source_edit),
                            (void **)&edits);
        if (r == LITRYN_OK)
        {
            ++measured.allocation_calls;
            if (edit_storage > SIZE_MAX - measured.allocated_bytes)
            {
                r = LITRYN_ERROR_OVERFLOW;
            }
            else
            {
                measured.allocated_bytes += edit_storage;
            }
        }
        for (size_t i = 0; r == LITRYN_OK && i < edit_count; ++i)
        {
            r = litryn_authored_text_edit_plan_edit(plan, i, &edits[i]);
        }
    }
    litryn_authored_edit_post_selection post = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_authored_text_edit_plan_post_selection(plan, &post);
    }
    if (r == LITRYN_OK && edit_count == 1)
    {
        r = empty_story_edit(s, targets, edits, &post);
    }
    /* Enter at a story's end reuses the line ending before its closing brace as the
     * separator. The brace keeps its own line: the same ending follows the new marker. */
    char story_end[64];
    size_t story_ending = 0;
    unsigned char story_last[2] = {0, 0};
    if (r == LITRYN_OK && edit_count == 1 && action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
        !edits[0].delete_length && targets->story_authored && edits[0].start &&
        edits[0].insert_length + 2 <= sizeof(story_end))
    {
        litryn_authored_origin whole;
        r = litryn_edit_node_whole(document_authored(s), targets->story_content, &whole);
        if (r == LITRYN_OK && !whole.source_entry &&
            edits[0].start == whole.start + whole.length - 1)
        {
            const size_t back = edits[0].start >= 2 ? 2 : 1;
            r = litryn_source_copy(s->source, s->state.revision, edits[0].start - back, back,
                                   story_last + 2 - back);
            story_ending = r != LITRYN_OK                                   ? 0
                           : story_last[1] == '\n' && story_last[0] == '\r' ? 2
                           : story_last[1] == '\n' || story_last[1] == '\r' ? 1
                                                                            : 0;
            if (story_ending)
            {
                memcpy(story_end, edits[0].insert, edits[0].insert_length);
                memcpy(story_end + edits[0].insert_length, story_last + 2 - story_ending,
                       story_ending);
                edits[0].insert = story_end;
                edits[0].insert_length += story_ending;
            }
        }
    }
    /* Enter on an empty story's caret line makes two real paragraphs and moves to the
     * second, as Enter does on any empty paragraph. The caret line itself is not one. An empty
     * item's caret line, whose Enter ends its list, replaces bytes and is planned whole. */
    static const char *const two_paragraphs[] = {"\\blankline{}\n\n\\blankline{}",
                                                 "\\blankline{}\r\n\r\n\\blankline{}",
                                                 "\\blankline{}\r\r\\blankline{}"};
    if (r == LITRYN_OK && edit_count == 1 && !edits[0].delete_length &&
        action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
        ((const litryn_forward_target *)targets->targets.data)[proved.target].kind ==
            LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        const char *spelled = two_paragraphs[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
        const size_t spelled_length = strlen(spelled);
        memcpy(story_end, spelled, spelled_length);
        memcpy(story_end + spelled_length, story_last + 2 - story_ending, story_ending);
        edits[0] = (litryn_source_edit){.start = edits[0].start,
                                        .insert = story_end,
                                        .insert_length = spelled_length + story_ending};
        post.start = edits[0].start + spelled_length - (sizeof("\\blankline{}") - 1);
        post.length = 0;
        post.kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    /* Typing at once where a deletion took formatting away writes it again around the text; a
     * deletion that takes it away keeps it for that (EDITING "Inside fixed formatting"). */
    unsigned char *styled = NULL;
    size_t styled_size = 0;
    const bool typed_kept = r == LITRYN_OK && edit_count == 1 &&
                            action == LITRYN_LIVE_EDIT_REPLACE_RANGE && length && !selection.length;
    if (typed_kept)
    {
        r = kept_style_write(s, keep, id.revision, edits, &post, &styled, &styled_size);
    }
    const bool deleting =
        r == LITRYN_OK && edit_count == 1 && !length && action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    if (deleting)
    {
        r = kept_style_record(s, selection, edits);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply(s, id.epoch, id.revision, edits, edit_count, out);
        if (r == LITRYN_OK && out->committed)
        {
            after_join(joined, edits, edit_count, &post);
            s->post = post;
        }
    }
    const bool recorded = deleting && s->kept_revision == UINT64_MAX;
    s->kept_revision = recorded && r == LITRYN_OK && out->committed ? s->state.revision
                       : recorded                                   ? 0
                                                                    : s->kept_revision;
    s->kept_written[0] = s->kept_written[1] = 0;
    if (styled)
    {
        litryn_deallocate(s->allocator, styled, styled_size, 1);
    }
    litryn_deallocate(s->allocator, edits, edit_storage, _Alignof(litryn_source_edit));
    litryn_authored_text_edit_plan_destroy(plan);
    if (r == LITRYN_OK)
    {
        ++s->state.edit_operations;
        *work = measured;
    }
    return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
}

/* Source selection endpoints do not require a shaped stop. The current admitted
 * Text owners only narrow candidates; scoped acquisition certifies exact source
 * boundaries and the complete intervening structure. */
static litryn_result format_source_targets(litryn_live_session *s,
                                           const litryn_native_presentation *owner,
                                           litryn_authored_edit_selection selection, size_t *first,
                                           size_t *last)
{
    const litryn_forward_targets *targets = &owner->edits;
    const litryn_forward_target *t = targets->targets.data;
    size_t found[2] = {SIZE_MAX, SIZE_MAX};
    if (!selection.length || selection.start > s->state.source_length ||
        selection.length > s->state.source_length - selection.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = selection.start + selection.length;
    for (size_t i = 0; i < targets->targets.length; ++i)
    {
        if (t[i].kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        litryn_authored_origin origin;
        litryn_result r = litryn_edit_node_whole(document_authored(s), t[i].owner, &origin);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (origin.source_entry != 0)
        {
            continue; /* Another file of the book: not in this Source's selection. */
        }
        const bool contains[2] = {selection.start >= origin.start &&
                                  selection.start - origin.start<origin.length, end> origin.start &&
                                  end - origin.start <= origin.length};
        for (size_t side = 0; side < 2; ++side)
        {
            if (contains[side])
            {
                if (found[side] != SIZE_MAX)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                found[side] = i;
            }
        }
    }
    if (found[0] == SIZE_MAX || found[1] == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *first = found[0];
    *last = found[1];
    return LITRYN_OK;
}

/* Whether the selection's mark of `kind` comes, anywhere in [first, last]'s text, from outside
 * what the planner's profile reads (*external): a named style's, a document's or the host's, a
 * `strike` or `underline` property's, or a `\\format`'s or `\\block`'s outside the body; or where
 * a named style takes away a mark a wrapper or property around it sets. *all_on: every selected
 * character shows the mark, as the evaluated text has it. A prose script is the profile's alone:
 * never external. */
/* Ascending source ranges by start. */
static int shown_order(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a, y = *(const size_t *)b;
    return (x > y) - (x < y);
}

/* `shown` receives the source ranges, as [start, end) pairs, of the selected text the mark shows
 * on, ascending and merged. */
static litryn_result format_external_style(const litryn_evaluated_snapshot *view,
                                           const litryn_authored_result *authored,
                                           const litryn_forward_target *targets, size_t first,
                                           size_t last, size_t body_start, size_t body_end,
                                           litryn_authored_wrapper_kind kind, bool *external,
                                           bool *all_on, bool *any_on, litryn_vector *shown)
{
    const size_t start = targets[first].logical_start;
    const size_t end = targets[last].logical_start + targets[last].logical_length;
    size_t at = 0;
    size_t probes = 0;
    const size_t low = litryn_text_item_search(&view->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                               start, SIZE_MAX, &probes);
    size_t previous = SIZE_MAX;
    *external = false;
    *all_on = true;
    *any_on = false;
    size_t mapped = 0;
    if (kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT || kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT)
    {
        *all_on = false;
        return LITRYN_OK;
    }
    /* The property the mark's provenance is recorded on, the contribution of its own wrapper,
     * and whether a `\\format`'s or `\\block`'s property in the body is read as the mark too
     * (font-weight and italic; a `strike` or `underline` property is not). */
    const litryn_typography_property field =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG      ? LITRYN_TYPOGRAPHY_FONT_WEIGHT
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS  ? LITRYN_TYPOGRAPHY_FONT_STYLE
        : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE_LINE
                                                    : LITRYN_TYPOGRAPHY_TEXT_DECORATION;
    const litryn_typography_contribution fixed =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG      ? LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS  ? LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION
        : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE_CONTRIBUTION
                                                    : LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION;
    const bool property_mark =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG || kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS;
    const litryn_u32 line = kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE ? LITRYN_TYPOGRAPHY_UNDERLINE
                                                                      : LITRYN_TYPOGRAPHY_STRIKE;
    for (size_t i = low; i < view->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(view, &at, i);
        if (item.logical_start >= end)
        {
            break;
        }
        for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
        {
            const litryn_text_mapping mapping = litryn_text_mapping_at(&view->records, &mapped, j);
            /* Only the selected text's: a scope beside it is a neighbour. */
            if (!mapping.logical_length || mapping.logical_start >= end ||
                mapping.logical_start + mapping.logical_length <= start)
            {
                continue;
            }
            size_t context = mapping.context;
            if (context >= view->context_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_typography_values *values = view->contexts[context].values;
            const bool marked = kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                    ? values->weight >= LITRYN_TYPOGRAPHY_BOLD
                                : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                    ? values->style == LITRYN_TYPOGRAPHY_ITALIC
                                    : (values->decoration & line) != 0;
            if (marked && !mapping.origin.source_entry && mapping.origin.length)
            {
                const size_t range[2] = {mapping.origin.start,
                                         mapping.origin.start + mapping.origin.length};
                litryn_result r = litryn_vector_append(shown, range, 1);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
            if (context == previous)
            {
                continue;
            }
            previous = context;
            /* Each walk is its context chain; a chain longer than the contexts is a cycle. Any
             * selection may be walked (DEVELOPMENT "No artificial limits"). */
            size_t visits = 0;
            bool leaf = true, taken = false;
            while (context != SIZE_MAX)
            {
                if (++visits > view->context_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (context >= view->context_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_typography_context *c = &view->contexts[context];
                /* Bold from 700 up, as the planner's profile reads a weight (LANGUAGE §6). */
                const bool on = kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                    ? c->values->weight >= LITRYN_TYPOGRAPHY_BOLD
                                : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                    ? c->values->style == LITRYN_TYPOGRAPHY_ITALIC
                                    : (c->values->decoration & line) != 0;
                const litryn_typography_provenance property = c->properties[field];
                if (leaf)
                {
                    *all_on = *all_on && on;
                    *any_on = *any_on || on;
                    /* A named style taking the mark away inside a wrapper or property that sets
                     * it: the profile would read the mark as on. */
                    taken = !on && property.contribution == LITRYN_TYPOGRAPHY_NAMED_CONTRIBUTION;
                }
                else if (on && taken)
                {
                    *external = true;
                }
                leaf = false;
                if (on)
                {
                    /* The wrapper's own mark, or a `\\format`'s or `\\block`'s `font-weight` or
                     * `italic` in the body, which the planner's profile reads as the mark too (ON
                     * is then a no-op and OFF refuses there); a `strike` or `underline` property,
                     * a named style's, a document's or the host's is not. */
                    bool outside =
                        property.owner.domain != LITRYN_FLOW_AUTHORED ||
                        (property.contribution != fixed &&
                         (property.contribution != LITRYN_TYPOGRAPHY_STYLE_CONTRIBUTION ||
                          !property_mark)) ||
                        !litryn_authored_handle_is_valid(property.supplier);
                    if (!outside)
                    {
                        litryn_authored_origin origin;
                        litryn_result r =
                            litryn_edit_node_whole(authored, property.supplier, &origin);
                        if (r != LITRYN_OK)
                        {
                            return r;
                        }
                        outside = origin.source_entry || origin.start < body_start ||
                                  origin.start > body_end ||
                                  origin.length > body_end - origin.start;
                    }
                    *external = *external || outside;
                }
                if (c->parent != SIZE_MAX && c->parent >= context)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                context = c->parent;
            }
        }
    }
    /* Sorted and merged, as the planner reads them. */
    size_t *ranges = shown->data;
    if (shown->length > 1)
    {
        qsort(ranges, shown->length, 2 * sizeof(size_t), shown_order);
    }
    size_t merged = 0;
    for (size_t i = 0; i < shown->length; ++i)
    {
        if (merged && ranges[2 * i] <= ranges[2 * merged - 1])
        {
            if (ranges[2 * i + 1] > ranges[2 * merged - 1])
            {
                ranges[2 * merged - 1] = ranges[2 * i + 1];
            }
        }
        else
        {
            ranges[2 * merged] = ranges[2 * i];
            ranges[2 * merged + 1] = ranges[2 * i + 1];
            ++merged;
        }
    }
    shown->length = merged;
    return LITRYN_OK;
}

/* With `checked`, `*out_refused` when the plan's bytes would not parse (planned_source_parses):
 * nothing commits. `extra`, when it changes anything, is one more edit outside the plan's (a
 * paragraph's style declaration), committed in the same transaction. */
static litryn_result apply_source_plan(litryn_live_session *s, litryn_authored_text_edit_plan *plan,
                                       const litryn_source_edit *extra, bool checked,
                                       const litryn_live_paragraph_fields *fields,
                                       litryn_live_update *out,
                                       litryn_authored_edit_post_selection *out_post,
                                       bool *out_refused)
{
    *out_refused = false;
    const bool more = extra && (extra->delete_length || extra->insert_length);
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    if (count + more > s->policy.edits || count > SIZE_MAX / sizeof(litryn_source_edit) - 1)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&edits, count + more);
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit;
        r = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&edits, &edit, 1);
        }
    }
    litryn_authored_edit_post_selection post;
    if (r == LITRYN_OK)
    {
        r = litryn_authored_text_edit_plan_post_selection(plan, &post);
    }
    if (r == LITRYN_OK && more)
    {
        /* In order among the plan's, overlapping none; a selection after it moves with it. */
        litryn_source_edit *all = edits.data;
        size_t at = 0;
        while (at < edits.length && all[at].start < extra->start)
        {
            ++at;
        }
        if ((at && all[at - 1].start + all[at - 1].delete_length > extra->start) ||
            (at < edits.length && extra->start + extra->delete_length > all[at].start))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            r = litryn_vector_append(&edits, extra, 1);
            all = edits.data;
            memmove(all + at + 1, all + at, (edits.length - 1 - at) * sizeof(*all));
            all[at] = *extra;
            if (r == LITRYN_OK && !at) /* Before the paragraph, and so before its selection. */
            {
                post.start = post.start - extra->delete_length + extra->insert_length;
            }
        }
    }
    bool parses = !checked;
    if (r == LITRYN_OK && checked)
    {
        r = planned_source_parses(s, edits.data, edits.length, &parses);
        *out_refused = r == LITRYN_OK && !parses;
    }
    if (r == LITRYN_OK && parses && fields && fields->admits)
    {
        r = fields->admits(fields->context, edits.data, edits.length, &parses);
        *out_refused = r == LITRYN_OK && !parses;
    }
    if (r == LITRYN_OK && parses)
    {
        r = litryn_live_apply(s, s->state.epoch, s->state.revision, edits.data, edits.length, out);
        if (r == LITRYN_OK)
        {
            s->post = post;
            *out_post = post;
        }
    }
    litryn_vector_destroy(&edits);
    return r;
}

/* A paragraph intention may begin at a caret. Current native stops locate its
 * endpoints; the forwarding authority and source range planner below independently
 * prove the entire editable paragraph. Missing/ambiguous boundaries refuse. */
static litryn_result paragraph_selection(native_selection *proof, size_t index)
{
    if (index >= proof->view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_paragraph *p = &proof->view.paragraphs[index];
    const litryn_native_edit_capture *capture = &proof->owner->interaction;
    litryn_native_edit_view descriptors;
    litryn_result status = litryn_native_edit_get(capture->geometry, &descriptors);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (descriptors.count > SIZE_MAX / 2 || capture->stop_count != descriptors.count * 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_edit_source_reader sources = {.capture = capture};
    size_t left = SIZE_MAX;
    size_t right = SIZE_MAX;
    size_t left_position = 0;
    size_t right_position = 0;
    size_t left_logical = 0;
    size_t right_logical = 0;
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    /* A paragraph starting or ending with an inline object (a field, say) is selected by its
     * Texts: from its first Text's first stop to its last Text's last (the style or composition
     * change is the whole paragraph's either way). */
    size_t first_text = SIZE_MAX;
    size_t last_text = SIZE_MAX;
    size_t first_text_position = 0;
    size_t last_text_position = 0;
    litryn_native_edit_reader cells = {.index = capture->geometry};
    for (size_t i = 0; i < capture->stop_count; ++i)
    {
        litryn_native_edit_cell value;
        status = litryn_native_edit_read(&cells, i / 2, &value);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_native_edit_cell *cell = &value;
        /* Suppressed wrap spaces and source breaks cover bytes but deliberately
         * have no caret stops. Singleton markers expose just their proved side, a broken
         * formula's pieces its start where it starts. */
        if (!litryn_native_edit_has_stop(cell, i % 2 != 0))
        {
            continue;
        }
        litryn_native_edit_stop stop;
        status = litryn_native_edit_stop_get(capture->geometry, descriptors.identity, i, &stop);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (stop.target >= proof->owner->edits.targets.length ||
            selection_paragraph(proof, stop.target) != index)
        {
            continue;
        }
        litryn_native_edit_source source;
        status = litryn_native_edit_source_read(&sources, i, &source);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (((const litryn_forward_target *)proof->owner->edits.targets.data)[stop.target].kind ==
            LITRYN_FORWARD_TARGET_TEXT)
        {
            if (first_text == SIZE_MAX || source.position < first_text_position)
            {
                first_text = stop.target;
                first_text_position = source.position;
            }
            if (last_text == SIZE_MAX || source.position > last_text_position)
            {
                last_text = stop.target;
                last_text_position = source.position;
            }
        }
        /* The paragraph's first and last stops; they must lie at its logical edges (below). */
        if (left == SIZE_MAX || stop.logical < left_logical ||
            (stop.logical == left_logical && source.position < left_position))
        {
            left = i;
            left_logical = stop.logical;
            left_position = source.position;
            first = stop.target;
        }
        if (right == SIZE_MAX || stop.logical > right_logical ||
            (stop.logical == right_logical && source.position > right_position))
        {
            right = i;
            right_logical = stop.logical;
            right_position = source.position;
            last = stop.target;
        }
    }
    if (left == SIZE_MAX || right == SIZE_MAX || right_position <= left_position ||
        right_logical != p->logical_start + p->logical_length ||
        p->context >= proof->view.context_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its first stop is at its logical start, or after the label its own scope generates there,
     * which takes no caret: a caption's or a numbered heading's, mapped to that scope itself.
     * Other generated text before it (a script's, round forwarded text) leaves the paragraph
     * unproved. */
    if (left_logical != p->logical_start)
    {
        const size_t scope = proof->view.contexts[p->context].paragraph_scope;
        size_t cursor = 0;
        for (size_t j = p->first_mapping; j < p->first_mapping + p->mapping_count; ++j)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&proof->view.records, &cursor, j);
            if (m.logical_length && m.logical_start < left_logical &&
                (!scope || m.context != scope))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    proof->paragraph_start = left_position;
    proof->paragraph_end = right_position;
    if (first_text != SIZE_MAX && last_text_position > first_text_position)
    {
        left_position = first_text_position;
        right_position = last_text_position;
        first = first_text;
        last = last_text;
    }
    proof->source = (litryn_authored_edit_selection){left_position, right_position - left_position,
                                                     LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                     LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    proof->first_target = first;
    proof->last_target = last;
    proof->logical = p->logical_start;
    proof->logical_length = p->logical_length;
    proof->cross_target = first != last;
    return LITRYN_OK;
}

/* A paragraph's composition change: among its own scope's options, or a new scope round it
 * holding the one field, `\\block(field:value){…}`, or for a bare table cell's paragraph the
 * \\cell holding its text, `\\cell(field:value){…}` (`cell`, LANGUAGE §8: a cell that is
 * exactly one \\cell(…){…} takes options). */
static litryn_result paragraph_composition_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    const litryn_live_composition_change *change, bool cell, litryn_authored_text_edit_plan **out,
    litryn_authored_edit_disposition *disposition, litryn_authored_edit_capability *capability,
    litryn_authored_edit_measurement *work)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_authored_paragraph_header header = {0};
    char bytes[640];
    litryn_result r;
    if (litryn_authored_handle_is_valid(scope))
    {
        litryn_publishing_style_plan plan;
        r = litryn_composition_scope_plan(s->allocator, s->source, source_id, document_authored(s),
                                          s->state.revision, scope, change->field, change->value,
                                          change->inherit, bytes, sizeof(bytes), &plan);
        if (r != LITRYN_OK)
        {
            return r;
        }
        memcpy(header.edits, plan.edits, sizeof(header.edits));
        header.count = plan.count;
    }
    else
    {
        if (change->inherit)
        {
            return litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                               disposition, capability, work);
        }
        char record[192];
        size_t length;
        r = litryn_composition_field_record(change->field, change->value, record, sizeof(record),
                                            &length);
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* `(field:value)` becomes the block's own flat option:
         * `\\block(field:value){`, or the cell's. */
        const char *prefix = cell ? "\\cell" : "\\block";
        const size_t prefix_length = strlen(prefix);
        memcpy(bytes, prefix, prefix_length);
        memcpy(bytes + prefix_length, record, length);
        memcpy(bytes + prefix_length + length, "{", 1);
        header.opening = (const unsigned char *)bytes;
        header.opening_length = prefix_length + length + 1;
    }
    return litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                       disposition, capability, work);
}

/* A bare table cell's paragraph style: the \\cell holding its text, with the style its own
 * `style:` option, `\\cell(style:name){…}` (LANGUAGE §6, §8). */
static litryn_result cell_style_plan(litryn_live_session *s,
                                     const litryn_authored_format_range *range, const char *named,
                                     litryn_authored_text_edit_plan **out,
                                     litryn_authored_edit_disposition *disposition,
                                     litryn_authored_edit_capability *capability,
                                     litryn_authored_edit_measurement *work)
{
    litryn_spelling opening;
    litryn_spelling_init(&opening, s->allocator);
    litryn_result r = litryn_spelling_add(&opening, "\\cell(style:");
    r = r == LITRYN_OK ? litryn_spelling_add(&opening, named) : r;
    r = r == LITRYN_OK ? litryn_spelling_add(&opening, "){") : r;
    const litryn_authored_paragraph_header header = {
        .opening = (const unsigned char *)opening.bytes, .opening_length = opening.length};
    r = r == LITRYN_OK ? litryn_authored_paragraph_header_range_plan(
                             s->allocator, range, &header, out, disposition, capability, work)
                       : r;
    litryn_spelling_destroy(&opening);
    return r;
}

/* A change of a paragraph's own scope's options: one composition field, or its own fields. */
typedef struct paragraph_header
{
    const litryn_live_composition_change *composition;
    const litryn_live_paragraph_fields *fields;
} paragraph_header;

bool litryn_live_paragraph_field(const char *name, bool cell)
{
    const size_t n = strlen(name);
    const litryn_property_class kind = litryn_property_class_of((const unsigned char *)name, n);
    return (kind == LITRYN_PROPERTY_TEXT || kind == LITRYN_PROPERTY_PARAGRAPH ||
            kind == LITRYN_PROPERTY_COMPOSITION || (kind == LITRYN_PROPERTY_BOX && !cell)) &&
           litryn_option_class_of((const unsigned char *)name, n) == LITRYN_OPTION_OTHER &&
           !(cell && !strcmp(name, "span"));
}

/* The bytes an option's value is written with. */
static litryn_result written_value(const litryn_live_session *s, litryn_authored_origin value,
                                   litryn_vector *out, size_t *at)
{
    *at = out->length;
    litryn_result r = litryn_vector_reserve(out, out->length + value.length);
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(s->source, s->state.revision, value.start, value.length,
                               (unsigned char *)out->data + out->length);
    }
    if (r == LITRYN_OK)
    {
        out->length += value.length;
    }
    return r;
}

/* A paragraph's own fields as changes of its scope, each removed, in *removed and, with
 * `to_style`, as changes of a style, each written as the paragraph writes it, in *styled: with
 * `by_part`, a composition record by its parts, which merge by name. `options` and `parts` hold
 * what the changes name, `values` their bytes. */
static litryn_result own_field_changes(litryn_live_session *s, litryn_source_id id,
                                       litryn_authored_handle scope, bool cell, bool to_style,
                                       bool by_part, litryn_vector *options, litryn_vector *parts,
                                       litryn_vector *values, litryn_vector *removed,
                                       litryn_vector *styled)
{
    litryn_result r = litryn_options_read(s->source, id, document_authored(s), scope, options);
    const litryn_option_written *own = options->data;
    /* Every record's parts first: the changes then point into vectors that no longer grow. */
    for (size_t i = 0; r == LITRYN_OK && by_part && i < options->length; ++i)
    {
        litryn_authored_node_info value;
        r = litryn_authored_result_node(document_authored(s), own[i].value_node, &value);
        if (r == LITRYN_OK && litryn_live_paragraph_field(own[i].name, cell) &&
            value.kind == LITRYN_AUTHORED_RECORD &&
            litryn_property_class_of((const unsigned char *)own[i].name, strlen(own[i].name)) ==
                LITRYN_PROPERTY_COMPOSITION)
        {
            const size_t first = parts->length;
            r = litryn_options_read(s->source, id, document_authored(s), own[i].value_node, parts);
            /* Each part remembers its record by the binding it was written in. */
            litryn_option_written *read = parts->data;
            for (size_t k = first; r == LITRYN_OK && k < parts->length; ++k)
            {
                read[k].binding = own[i].binding;
            }
        }
    }
    const litryn_option_written *part = parts->data;
    size_t *at = NULL;
    const size_t spelled = options->length + parts->length;
    if (r != LITRYN_OK || !spelled)
    {
        return r; /* No option, so no field. */
    }
    r = litryn_allocate(s->allocator, spelled * sizeof(*at), _Alignof(size_t), (void **)&at);
    if (r != LITRYN_OK)
    {
        return r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < options->length; ++i)
    {
        r = written_value(s, own[i].value, values, &at[i]);
    }
    for (size_t k = 0; r == LITRYN_OK && k < parts->length; ++k)
    {
        r = written_value(s, part[k].value, values, &at[options->length + k]);
    }
    const unsigned char *bytes = values->data;
    for (size_t i = 0; r == LITRYN_OK && i < options->length; ++i)
    {
        if (!litryn_live_paragraph_field(own[i].name, cell))
        {
            continue;
        }
        const litryn_option_change gone = {.name = own[i].name};
        r = litryn_vector_append(removed, &gone, 1);
        bool split = false;
        for (size_t k = 0; r == LITRYN_OK && to_style && k < parts->length; ++k)
        {
            if (part[k].binding.start != own[i].binding.start)
            {
                continue;
            }
            split = true;
            const litryn_option_change change = {
                own[i].name, part[k].name, bytes + at[options->length + k], part[k].value.length};
            r = part[k].name[0] ? litryn_vector_append(styled, &change, 1)
                                : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK && to_style && !split)
        {
            const litryn_option_change change = {own[i].name, NULL, bytes + at[i],
                                                 own[i].value.length};
            r = litryn_vector_append(styled, &change, 1);
        }
    }
    litryn_deallocate(s->allocator, at, spelled * sizeof(*at), _Alignof(size_t));
    return r;
}

/* A new style's declaration holding the paragraph's own fields as it writes them, based on its
 * style: `\style(name, base: style, field: value, …)`, placed by litryn_publishing_style_declare
 * with its bytes in *out. */
static litryn_result new_style_declaration(litryn_live_session *s, litryn_source_id id,
                                           const litryn_live_paragraph_fields *f, const char *base,
                                           const litryn_option_change *fields, size_t count,
                                           litryn_vector *out, litryn_source_edit *edit)
{
    litryn_vector spelled = {0};
    litryn_result r = litryn_vector_init(&spelled, s->allocator, 1, 1);
    const char *sep = f->compact ? "," : ", ";
    const char *colon = f->compact ? ":" : ": ";

    const struct
    {
        const void *bytes;
        size_t length;
    } head[] = {
        {"\\style(", 7},         {f->style, strlen(f->style)},       {sep, *base ? strlen(sep) : 0},
        {"base", *base ? 4 : 0}, {colon, *base ? strlen(colon) : 0}, {base, strlen(base)}};

    for (size_t i = 0; r == LITRYN_OK && i < sizeof(head) / sizeof(*head); ++i)
    {
        r = head[i].length ? litryn_vector_append(&spelled, head[i].bytes, head[i].length) : r;
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(&spelled, sep, strlen(sep));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, fields[i].name, strlen(fields[i].name));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, colon, strlen(colon));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_append(&spelled, fields[i].spelling, fields[i].length);
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&spelled, ")", 1);
    }
    /* Room for the line endings round it, at most two bytes each. */
    out->length = 0;
    if (r == LITRYN_OK)
    {
        r = spelled.length > SIZE_MAX - 8 ? LITRYN_ERROR_OVERFLOW
                                          : litryn_vector_reserve(out, spelled.length + 8);
    }
    litryn_publishing_report graph = {0};
    if (r == LITRYN_OK)
    {
        r = graph_build(s, id, &graph);
    }
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_publishing_style_declare(graph.result, s->source, id, s->state.revision,
                                                  f->style, spelled.data, spelled.length, out->data,
                                                  spelled.length + 8, edit)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_vector_destroy(&spelled);
    return r;
}

/* The paragraph's style declaration with its own fields written into it, merged by name. */
static litryn_result style_update(litryn_live_session *s, litryn_source_id id, const char *named,
                                  const litryn_option_change *fields, size_t count,
                                  litryn_vector *out, litryn_source_edit *edit)
{
    litryn_publishing_report graph = {0};
    litryn_result r = graph_build(s, id, &graph);
    litryn_publishing_view view;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY ? litryn_publishing_get(graph.result, &view)
                                                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_style *style = NULL;
    for (size_t i = 0; r == LITRYN_OK && i < view.style_count && !style; ++i)
    {
        style = !strcmp(view.styles[i].id, named) ? &view.styles[i] : NULL;
    }
    /* A library's style is edited in its library, another file's in that file. */
    if (r == LITRYN_OK && (!style || style->library || style->whole.source_entry ||
                           !litryn_authored_handle_is_valid(style->call)))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_options_plan(s->allocator, s->source, id, s->state.revision,
                                document_authored(s), style->call, NULL, fields, count, out, edit);
    }
    litryn_publishing_report_destroy(&graph);
    return r;
}

/* Whether the options list `list` is written `a:b,c:d` rather than `a: b, c: d`, from its first
 * separator; *compact is kept for a list with none (the document's spacing). */
static litryn_result list_compact(litryn_live_session *s, litryn_authored_origin list,
                                  bool *compact)
{
    litryn_result r = LITRYN_OK;
    bool decided = false;
    unsigned char chunk[256];
    for (size_t at = list.start; r == LITRYN_OK && !decided && at + 1 < list.start + list.length;)
    {
        const size_t left = list.start + list.length - at;
        const size_t take = left < sizeof(chunk) ? left : sizeof(chunk);
        r = litryn_source_copy(s->source, s->state.revision, at, take, chunk);
        for (size_t i = 0; r == LITRYN_OK && !decided && i + 1 < take; ++i)
        {
            decided = chunk[i] == ':' || chunk[i] == ',';
            *compact = decided ? chunk[i + 1] != ' ' : *compact;
        }
        at += take - 1;
    }
    return r;
}

/* The options list of `scope`, a zero length when it has none. */
static litryn_result scope_list(litryn_live_session *s, litryn_authored_handle scope,
                                litryn_authored_origin *list)
{
    *list = (litryn_authored_origin){0};
    litryn_authored_node_info n;
    litryn_result r = litryn_authored_result_node(document_authored(s), scope, &n);
    for (size_t i = 0; r == LITRYN_OK && i < n.origin_count && !list->length; ++i)
    {
        litryn_authored_origin o;
        r = litryn_authored_result_origin(document_authored(s), scope, i, &o);
        *list = r == LITRYN_OK && o.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST ? o : *list;
    }
    return r;
}

/* A part of a paragraph's box stroke on its own scope (litryn_publishing_scope_box_edit), as
 * the header's one edit, its bytes in *bytes: *boxed when the scope has an options list to write
 * it in, else false and nothing planned. */
static litryn_result box_scope_edits(litryn_live_session *s, litryn_source_id id,
                                     litryn_authored_handle scope, const char *style,
                                     const litryn_live_paragraph_fields *f, litryn_vector *bytes,
                                     litryn_authored_paragraph_header *header, bool *boxed)
{
    *boxed = false;
    if (!litryn_authored_handle_is_valid(scope))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin list;
    litryn_result r = scope_list(s, scope, &list);
    if (r != LITRYN_OK || !list.length)
    {
        return r;
    }
    /* The list's own spacing is followed; a list with no separator takes the document's. */
    bool compact = f->compact;
    r = list_compact(s, list, &compact);
    if (!f->length || f->length > SIZE_MAX / 8 || memchr(f->spelling, 0, f->length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The value whole, and the plan's bytes sized to it (DEVELOPMENT "No artificial limits"). */
    litryn_spelling value, planned;
    litryn_spelling_init(&value, s->allocator);
    litryn_spelling_init(&planned, s->allocator);
    char *room = NULL;
    const size_t capacity = 4 * f->length + 2048;
    r = litryn_spelling_append(&value, f->spelling, f->length);
    r = r == LITRYN_OK ? litryn_spelling_extend(&planned, capacity, &room) : r;
    litryn_publishing_report graph = {0};
    r = r == LITRYN_OK ? graph_build(s, id, &graph) : r;
    if (r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_graphic_plan plan = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_publishing_scope_box_edit(graph.result, s->source, id, s->state.revision, scope,
                                             style && *style ? style : NULL, f->box, value.bytes,
                                             room, capacity, &plan, compact);
    }
    /* The plan's edits, in order, as one: what lies between them kept. */
    const size_t start = plan.count ? plan.edits[0].start : 0;
    const size_t end =
        plan.count ? plan.edits[plan.count - 1].start + plan.edits[plan.count - 1].delete_length
                   : 0;
    for (size_t i = 0, at = start; r == LITRYN_OK && i < plan.count; ++i)
    {
        const litryn_source_edit *e = &plan.edits[i];
        const size_t kept = e->start - at;
        r = e->start < at || kept > SIZE_MAX - bytes->length
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : litryn_vector_reserve(bytes, bytes->length + kept);
        if (r == LITRYN_OK && kept)
        {
            r = litryn_source_copy(s->source, s->state.revision, at, kept,
                                   (unsigned char *)bytes->data + bytes->length);
            bytes->length += r == LITRYN_OK ? kept : 0;
        }
        if (r == LITRYN_OK && e->insert_length)
        {
            r = litryn_vector_append(bytes, e->insert, e->insert_length);
        }
        at = e->start + e->delete_length;
    }
    if (r == LITRYN_OK)
    {
        header->edits[0] = (litryn_source_edit){.start = start,
                                                .delete_length = end - start,
                                                .insert = bytes->data,
                                                .insert_length = bytes->length};
        header->count = plan.count != 0;
        *boxed = true;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_spelling_destroy(&planned);
    litryn_spelling_destroy(&value);
    return r;
}

/* A paragraph's own fields changed (litryn_live_paragraph_fields): among its own scope's options,
 * or in a new scope round it, `\block(field:value){…}` (`\cell(…){…}` for a bare cell's); and,
 * moving them, its style's declaration as `extra`, its bytes in *extra_bytes. */
static litryn_result paragraph_fields_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    const char *scope_style, const litryn_live_paragraph_fields *f, bool cell,
    litryn_authored_text_edit_plan **out, litryn_authored_edit_disposition *disposition,
    litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *work,
    litryn_vector *extra_bytes, litryn_source_edit *extra)
{
    const litryn_authored_handle scope = litryn_authored_paragraph_scope(range);
    litryn_vector options = {0};
    litryn_vector parts = {0};
    litryn_vector values = {0};
    litryn_vector removed = {0};
    litryn_vector styled = {0};
    litryn_vector header_bytes = {0};
    litryn_result r = litryn_vector_init(&options, s->allocator, sizeof(litryn_option_written),
                                         _Alignof(litryn_option_written));
    litryn_vector *bytes[] = {&values, &header_bytes, extra_bytes};
    for (size_t i = 0; r == LITRYN_OK && i < sizeof(bytes) / sizeof(*bytes); ++i)
    {
        r = litryn_vector_init(bytes[i], s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&parts, s->allocator, sizeof(litryn_option_written),
                               _Alignof(litryn_option_written));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&removed, s->allocator, sizeof(litryn_option_change),
                               _Alignof(litryn_option_change));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&styled, s->allocator, sizeof(litryn_option_change),
                               _Alignof(litryn_option_change));
    }
    const bool scoped = litryn_authored_handle_is_valid(scope);
    litryn_authored_construct_info construct = {0};
    if (r == LITRYN_OK && scoped)
    {
        r = litryn_authored_result_construct(document_authored(s), scope, &construct);
    }
    if (r == LITRYN_OK && scoped && f->action != LITRYN_LIVE_PARAGRAPH_SET &&
        f->action != LITRYN_LIVE_PARAGRAPH_NO_STYLE)
    {
        r = own_field_changes(s, source_id, scope, construct.core_form == LITRYN_AUTHORED_CORE_CELL,
                              f->action != LITRYN_LIVE_PARAGRAPH_CLEAR,
                              f->action == LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE, &options, &parts,
                              &values, &removed, &styled);
    }
    /* A part of the box's stroke: the stroke written on the paragraph's scope, or the one its style
     * writes, changed as a frame's is (box_scope_edits); else, with none written, the new stroke's
     * spelling, `rust` or `(top: rust)`. */
    litryn_spelling fresh;
    litryn_spelling_init(&fresh, s->allocator);
    litryn_option_change set = {f->name, NULL, f->spelling, f->length};
    litryn_authored_paragraph_header header = {0};
    bool boxed = false;
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->box)
    {
        r = box_scope_edits(s, source_id, scoped ? scope : litryn_authored_handle_null(),
                            scope_style, f, &header_bytes, &header, &boxed);
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && f->box && !boxed)
    {
        static const char *const edges[] = {"top", "right", "bottom", "left"};
        /* A width needs its line painted; `none` removes nothing written. */
        const bool edge = f->box >= 4 && f->box < 8;
        const char *name = edge ? edges[f->box - 4] : "";
        const size_t named = strlen(name);
        /* `:` or `: ` as the document writes them: the paragraph has no list of its own. */
        const size_t gap = f->compact ? 1 : 2;
        const bool none = f->length == 4 && !memcmp(f->spelling, "none", 4);
        if ((f->box != 1 && !edge) || none || !f->length)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (edge)
        {
            /* `(top: rust)` */
            r = litryn_spelling_add(&fresh, "(");
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, name, named) : r;
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, ": ", gap) : r;
            r = r == LITRYN_OK ? litryn_spelling_append(&fresh, f->spelling, f->length) : r;
            r = r == LITRYN_OK ? litryn_spelling_add(&fresh, ")") : r;
        }
        else
        {
            r = litryn_spelling_append(&fresh, f->spelling, f->length);
        }
        set = (litryn_option_change){"stroke", NULL, (const unsigned char *)fresh.bytes,
                                     r == LITRYN_OK ? fresh.length : 0};
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET &&
        !litryn_live_paragraph_field(f->name,
                                     construct.core_form == LITRYN_AUTHORED_CORE_CELL || cell))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_SET && !boxed)
    {
        r = litryn_vector_append(&removed, &set, 1);
    }
    if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE)
    {
        r = *scope_style ? style_update(s, source_id, scope_style, styled.data, styled.length,
                                        extra_bytes, extra)
                         : LITRYN_ERROR_INVALID_ARGUMENT; /* No style of its own to update. */
    }
    else if (r == LITRYN_OK && f->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE)
    {
        r = new_style_declaration(s, source_id, f, scoped ? scope_style : "", styled.data,
                                  styled.length, extra_bytes, extra);
    }
    /* A \block's style is its subject; a heading's, an item's, a caption's or a cell's its own
     * `style:` option (LANGUAGE §6). Removed, the subject goes (an empty one), and only a scope
     * that takes a style itself has one to remove. */
    const bool unstyled = f->action == LITRYN_LIVE_PARAGRAPH_NO_STYLE;
    const bool restyling = f->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE || unstyled;
    const bool subject =
        restyling && (!scoped || construct.core_form == LITRYN_AUTHORED_CORE_BLOCK) && !cell;
    const litryn_option_change restyled = {"style", NULL,
                                           unstyled ? NULL : (const unsigned char *)f->style,
                                           !unstyled && f->style ? strlen(f->style) : 0};
    if (r == LITRYN_OK && unstyled && (!scoped || !*scope_style))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* No style of its own to remove. */
    }
    if (r == LITRYN_OK && restyling && !subject)
    {
        r = litryn_vector_append(&removed, &restyled, 1);
    }
    if (r == LITRYN_OK && scoped && !boxed)
    {
        litryn_source_edit edit = {0};
        r = litryn_options_plan(s->allocator, s->source, source_id, s->state.revision,
                                document_authored(s), scope,
                                subject ? (unstyled ? "" : f->style) : NULL, removed.data,
                                removed.length, &header_bytes, &edit);
        header.edits[0] = edit;
        header.count = edit.delete_length || edit.insert_length;
    }
    /* No scope of its own: one is written round it holding what is set, or nothing is. */
    if (r == LITRYN_OK && !scoped &&
        (subject || (f->action != LITRYN_LIVE_PARAGRAPH_UPDATE_STYLE && removed.length &&
                     ((const litryn_option_change *)removed.data)[removed.length - 1].spelling)))
    {
        const litryn_option_change *last =
            &((const litryn_option_change *)removed.data)[removed.length - 1];
        const char *prefix = cell ? "\\cell(" : "\\block(";

        const struct
        {
            const void *bytes;
            size_t length;
        } opening[] = {{prefix, strlen(prefix)},
                       {f->style, subject ? strlen(f->style) : 0},
                       {last->name, subject ? 0 : strlen(last->name)},
                       {":", subject ? 0 : 1},
                       {last->spelling, subject ? 0 : last->length},
                       {"){", 2}};

        for (size_t i = 0; r == LITRYN_OK && i < sizeof(opening) / sizeof(*opening); ++i)
        {
            r = opening[i].length
                    ? litryn_vector_append(&header_bytes, opening[i].bytes, opening[i].length)
                    : r;
        }
        header.opening = header_bytes.data;
        header.opening_length = header_bytes.length;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                        disposition, capability, work);
    }
    litryn_vector *owned[] = {&options, &parts, &values, &removed, &styled, &header_bytes};
    for (size_t i = 0; i < sizeof(owned) / sizeof(*owned); ++i)
    {
        litryn_vector_destroy(owned[i]);
    }
    litryn_spelling_destroy(&fresh);
    return r;
}

/* One paragraph's part of a selection across paragraphs (format_split), in `owner`'s text: its
 * plan's edits appended to `edits` instead of applied, their inserted bytes copied to `bytes` (the
 * plan and its payload are gone before the edits are made) and each one's offset there in
 * `offsets`, and the selection they leave in `post`, `planned` once they are. */
typedef struct format_collect
{
    const litryn_native_presentation *owner;
    litryn_vector *edits;
    litryn_vector *bytes;
    litryn_vector *offsets;
    litryn_authored_edit_post_selection post;
    bool planned;
} format_collect;

/* Where a selection's text stands: its story and its first and last Text targets; `only` to find
 * them and plan nothing. */
typedef struct format_reach
{
    const litryn_native_presentation *owner;
    size_t first;
    size_t last;
    litryn_authored_edit_selection selection;
    bool only;
} format_reach;

/* A part's plan collected (format_collect): its edits, in order after those before, and the
 * selection it leaves. */
static litryn_result collect_plan(litryn_authored_text_edit_plan *plan, format_collect *collect)
{
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    litryn_result r = litryn_vector_reserve(collect->edits, collect->edits->length + count);
    r = r == LITRYN_OK ? litryn_vector_reserve(collect->offsets, collect->offsets->length + count)
                       : r;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_source_edit edit;
        r = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        const size_t at = collect->bytes->length;
        if (r == LITRYN_OK && edit.insert_length)
        {
            r = litryn_vector_append(collect->bytes, edit.insert, edit.insert_length);
        }
        edit.insert = NULL; /* Pointed into the copy once every part is planned. */
        r = r == LITRYN_OK ? litryn_vector_append(collect->edits, &edit, 1) : r;
        r = r == LITRYN_OK ? litryn_vector_append(collect->offsets, &at, 1) : r;
    }
    r = r == LITRYN_OK ? litryn_authored_text_edit_plan_post_selection(plan, &collect->post) : r;
    collect->planned = r == LITRYN_OK;
    return r;
}

static litryn_result format_planned(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_authored_wrapper_kind kind, bool apply,
                                    litryn_authored_edit_wrapper_state state, const char *named,
                                    bool paragraph, const paragraph_header *header,
                                    format_collect *collect, format_reach *reach,
                                    litryn_live_format_info *out_info,
                                    litryn_live_update *out_update,
                                    litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post || !s->policy.editable || !s->policy.native ||
        !s->state.derived || (paragraph && ((!named && !header) || !selected.visual)) ||
        kind > LITRYN_AUTHORED_WRAPPER_UNDERLINE || kind < LITRYN_AUTHORED_WRAPPER_STRONG ||
        state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF || state > LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = association(s, selected.target.epoch, selected.target.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!s->good.info.publication || s->good.info.revision != s->state.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    litryn_authored_edit_selection selection = selected.source;
    litryn_authored_edit_selection retained = selection;
    const litryn_native_presentation *owner = &s->good.native;
    litryn_authored_handle paragraph_style = litryn_authored_handle_null();
    size_t paragraph_start = 0, paragraph_end = 0; /* A selected paragraph's bytes. */
    bool same_style = false;      /* A shared scope's own style: planned, then a no-op. */
    bool bare_cell = false;       /* A bare table cell's paragraph: its scope is a new \cell. */
    const char *scope_style = ""; /* The style its own scope names, "" for none. */
    size_t first = 0;
    size_t last = 0;
    if (selected.visual)
    {
        native_selection proof;
        r = native_selection_get(s, selected.target, &proof);
        if (r != LITRYN_OK)
        {
            return r;
        }
        owner = proof.owner;
        selection = proof.source;
        retained = selection;
        first = proof.first_target;
        last = proof.last_target;
        if (paragraph)
        {
            const size_t index = selection_paragraph(&proof, first);
            if (index == SIZE_MAX || selection_paragraph(&proof, last) != index)
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
                return LITRYN_OK;
            }
            r = paragraph_selection(&proof, index);
            if (r != LITRYN_OK)
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
                return r;
            }
            selection = proof.source;
            first = proof.first_target;
            last = proof.last_target;
            paragraph_start = proof.paragraph_start;
            paragraph_end = proof.paragraph_end;
            const size_t context = proof.view.paragraphs[index].context;
            if (context >= proof.view.context_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t scope_context = proof.view.contexts[context].paragraph_scope;
            r = written_scope(s, &proof.view, &scope_context);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (scope_context)
            {
                if (scope_context >= proof.view.context_count ||
                    proof.view.contexts[scope_context].paragraph_scope != scope_context ||
                    proof.view.contexts[scope_context].identity.domain != LITRYN_FLOW_AUTHORED)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                /* A scope holding other paragraphs too (a text's starting \block(style), say) is
                 * not this paragraph's own. A named style inserts a new scope round this paragraph
                 * inside that body, as where there is none, and the siblings keep their style; the
                 * scope's own style is a no-op, as an equal reference is. A local composition
                 * change there refuses. A list item's generated marker, which hangs in its first
                 * paragraph's indent and places nothing of its own, is no other paragraph. A bare
                 * cell's paragraph stands in its row's scope (LANGUAGE §8: the row's text
                 * between `|`s): its own scope is the \cell written round it, so only a paragraph
                 * of the same cell shares it, and it refuses then. */
                if (proof.view.contexts[scope_context].table_kind == 2)
                {
                    litryn_authored_construct_info construct;
                    r = litryn_authored_result_construct(
                        document_authored(s), proof.view.contexts[scope_context].owner, &construct);
                    if (r != LITRYN_OK)
                    {
                        return r;
                    }
                    bare_cell = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
                }
                bool shared = false;
                for (size_t i = 0; i < proof.view.paragraph_count && !shared; ++i)
                {
                    const size_t other = proof.view.paragraphs[i].context;
                    if (other >= proof.view.context_count)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    shared = i != index && !proof.view.paragraphs[i].list_marker &&
                             proof.view.contexts[other].paragraph_scope == scope_context &&
                             (!bare_cell || proof.view.contexts[other].table_ordinal ==
                                                proof.view.contexts[context].table_ordinal);
                }
                if (bare_cell && shared)
                {
                    *out_info = info;
                    *out_update = update;
                    *out_post = post;
                    return LITRYN_OK;
                }
                if (shared && !named)
                {
                    *out_info = info;
                    *out_update = update;
                    *out_post = post;
                    return LITRYN_OK;
                }
                same_style =
                    shared && !strcmp(proof.view.contexts[scope_context].paragraph_style, named);
                if (!shared)
                {
                    /* This copied handle locates the scope; it grants no permission.
                     * The source planner must prove the entire wrapper lies within
                     * the original native forwarding/story authority below. */
                    paragraph_style = proof.view.contexts[scope_context].owner;
                    scope_style = proof.view.contexts[scope_context].paragraph_style;
                    if (!litryn_authored_handle_is_valid(paragraph_style))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
            }
        }
    }
    else if (collect)
    {
        owner = collect->owner;
        r = format_source_targets(s, owner, selection, &first, &last);
    }
    else
    {
        const litryn_native_scene *scene = snapshot_scene(&s->good);
        if (!scene)
        {
            r = format_source_targets(s, owner, selection, &first, &last);
        }
        else
        {
            litryn_native_scene_view current;
            r = litryn_native_scene_get(scene, &current);
            size_t matches = 0;
            for (size_t i = 0; r == LITRYN_OK && i < current.story_count; ++i)
            {
                const litryn_native_presentation *child;
                /* A story elsewhere holds no target, and a retained one need not become current. */
                if (litryn_native_publication_story_retained(s->good.complete, i) &&
                    !litryn_native_publication_story_holds(s->good.complete, i, selection.start))
                {
                    continue;
                }
                r = story_current(s, i);
                if (r == LITRYN_OK)
                {
                    r = litryn_native_scene_child(scene, i, &child);
                }
                if (r != LITRYN_OK)
                {
                    break;
                }
                size_t a;
                size_t b;
                const litryn_result found = format_source_targets(s, child, selection, &a, &b);
                if (found == LITRYN_OK)
                {
                    ++matches;
                    owner = child;
                    first = a;
                    last = b;
                }
                else if (found != LITRYN_ERROR_INVALID_ARGUMENT)
                {
                    r = found;
                }
            }
            if (r == LITRYN_OK && matches != 1)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (r == LITRYN_OK && reach)
    {
        *reach = (format_reach){owner, first, last, selection, reach->only};
        if (reach->only)
        {
            return LITRYN_OK;
        }
    }
    if (r != LITRYN_OK || !selection.length)
    {
        if (r != LITRYN_OK && r != LITRYN_ERROR_INVALID_ARGUMENT)
        {
            return r;
        }
        *out_info = info;
        *out_update = update;
        *out_post = post;
        return LITRYN_OK;
    }
    selection.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    const litryn_forward_targets *targets = &owner->edits;
    litryn_forward_range_authority authority;
    r = litryn_forward_range_authority_get(targets, litryn_render_frame_semantics(owner->frame),
                                           s->source, document_authored(s), first, last,
                                           &authority);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (named)
    {
        litryn_publishing_report graph = {0};
        r = graph_build(s, targets->identity.source_id, &graph);
        if (r == LITRYN_OK)
        {
            size_t style;
            r = graph.outcome == LITRYN_PUBLISHING_READY
                    ? litryn_publishing_named_style(graph.result, s->source,
                                                    targets->identity.source_id,
                                                    document_authored(s), named, &style, NULL)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_report_destroy(&graph);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const litryn_authored_text_edit_request request = {.source = s->source,
                                                       .syntax = s->syntax,
                                                       .result = document_authored(s),
                                                       .source_id = targets->identity.source_id,
                                                       .expected_revision = s->state.revision,
                                                       .expected_length = s->state.source_length,
                                                       .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                                       .target = authority.text[0],
                                                       .selection = selection};
    /* An artwork's use the publication realized as one object of its line is formatted around
     * as an inline group is. */
    const litryn_forward_nearby near = {targets, first};
    /* Wrappers and named formats are written in a cell's, an item's or a caption's own text, a
     * container looked through to its own Paragraph; a paragraph style or composition change
     * reaches such an element's paragraph through its own scope (paragraph_scope_range_create),
     * never by looking through the container that holds it. */
    const litryn_authored_content_scope scope = {.content = authority.content,
                                                 .records = SIZE_MAX,
                                                 .bytes = SIZE_MAX,
                                                 .containers = !paragraph && !header,
                                                 .realized = litryn_forward_realized(&near)};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plans[2] = {NULL, NULL};
    /* A paragraph's style declaration changed with its own fields, in the same transaction. */
    litryn_source_edit extra = {0};
    litryn_vector extra_bytes = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t body_start = 0;
    size_t body_end = 0;
    /* Where a windowed paragraph style or composition change may write: the paragraph's own
     * bytes, or its own scope's. */
    bool windowed_paragraph = false;
    size_t own_start = paragraph_end ? paragraph_start : selection.start;
    size_t own_end = paragraph_end ? paragraph_end : selection.start + selection.length;
    /* A mark from outside the profile on the selection: both directions write a `\\format`
     * override where the mark differs, from what the evaluated text shows (`shown`). */
    bool override = false, override_off = false, all_on = false, any_on = false;
    litryn_vector shown = {0};
    r = litryn_edit_content_interior(&request, scope, &body_start, &body_end, &work, &capability);
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        r = header      ? litryn_authored_paragraph_composition_range_create(
                              s->allocator, &request, authority.text[1], scope, paragraph_style, &range,
                              &capability, &work)
            : paragraph ? litryn_authored_paragraph_style_range_create(
                              s->allocator, &request, authority.text[1], scope, paragraph_style,
                              &range, &capability, &work)
                        : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                      authority.text[1], scope,
                                                                      &range, &capability, &work);
        if (r == LITRYN_OK && (scope.containers || paragraph) &&
            capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
        {
            /* A caption's text stands in its figure's Paragraph beside the picture, which a whole
             * projection refuses: a window at the selection reads the caption as the text's scope
             * and leaves the picture out, as a deletion's does (authored_profile.c
             * read_profile_shape). A paragraph holding an inline object (LANGUAGE §5) is
             * refused likewise, and a window reads the object as one atom of its flow: a
             * paragraph style or composition change planned so writes only the paragraph's own
             * bytes or its own scope's (below), never round the table or list a cell's or an
             * item's paragraph stands in. Taken only after the whole projection refused. */
            windowed_paragraph = paragraph;
            if (paragraph && litryn_authored_handle_is_valid(paragraph_style))
            {
                litryn_authored_origin own;
                r = litryn_edit_node_whole(document_authored(s), paragraph_style, &own);
                if (r == LITRYN_OK &&
                    (own.source_entry || own.start > own_start || own.length < own_end - own.start))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                own_start = own.start;
                own_end = own.start + own.length;
            }
            litryn_authored_content_scope windowed = scope;
            windowed.windowed = true;
            windowed.window_start = selection.start;
            /* A paragraph's window is a caret at its start: it selects the paragraph as the whole
             * one would, and a note's mark or a \ref inside it stays beside the window, an atom,
             * where a window over it would plan in its body. */
            windowed.window_end = paragraph ? selection.start : selection.start + selection.length;
            litryn_authored_edit_measurement again = {0};
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            if (r == LITRYN_OK)
            {
                r = header ? litryn_authored_paragraph_composition_range_create(
                                 s->allocator, &request, authority.text[1], windowed,
                                 paragraph_style, &range, &capability, &again)
                    : paragraph
                        ? litryn_authored_paragraph_style_range_create(
                              s->allocator, &request, authority.text[1], windowed, paragraph_style,
                              &range, &capability, &again)
                        : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                      authority.text[1], windowed,
                                                                      &range, &capability, &again);
            }
            if (r == LITRYN_OK && paragraph && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                /* As Enter's retry (structure_plan): only a paragraph holding an atom (an inline
                 * object, a note's mark, a \ref's label) is admitted so; one refused for another
                 * reason keeps the whole projection's refusal. */
                bool atoms = false;
                r = litryn_authored_format_range_atoms(range, &atoms, &again);
                if (r == LITRYN_OK && !atoms)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
                    litryn_authored_format_range_destroy(range);
                    range = NULL;
                }
            }
            if (r == LITRYN_OK)
            {
                r = litryn_edit_include_edit_measurement(&work, again);
            }
        }
    }
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_editor_range_measurement unicode;
        r = litryn_editor_range_certify(
            s->source, s->state.revision, document_authored(s), authority.text[0], range,
            litryn_authored_format_range_count(range) > 1, LITRYN_EDITOR_RANGE_CERTIFY, NULL, 0,
            &capability, &unicode);
    }
    if (!named && !header && r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_evaluated_snapshot view;
        bool external = false;
        r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
        r = r == LITRYN_OK
                ? litryn_vector_init(&shown, s->allocator, 2 * sizeof(size_t), _Alignof(size_t))
                : r;
        if (r == LITRYN_OK)
        {
            r = format_external_style(&view, document_authored(s), targets->targets.data, first,
                                      last, body_start, body_end, kind, &external, &all_on, &any_on,
                                      &shown);
        }
        /* A mark from outside the profile (a named style's, a `strike` property's, a named style
         * taking a wrapper's away): the wrappers alone cannot set or clear it, so each direction
         * writes the property itself where the shown mark differs (EDITING "Formatting"). */
        override = r == LITRYN_OK && external;
    }
    info.reason = capability;
    litryn_authored_edit_disposition dispositions[2] = {LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                                                        LITRYN_AUTHORED_EDIT_UNSUPPORTED};
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        for (unsigned i = (named || header) ? 1 : 0; r == LITRYN_OK && i < 2; ++i)
        {
            if (header && header->composition)
            {
                r = paragraph_composition_plan(s, range, targets->identity.source_id,
                                               header->composition, bare_cell, &plans[i],
                                               &dispositions[i], &capability, &work);
            }
            else if (header)
            {
                r = paragraph_fields_plan(s, range, targets->identity.source_id, scope_style,
                                          header->fields, bare_cell, &plans[i], &dispositions[i],
                                          &capability, &work, &extra_bytes, &extra);
            }
            else if (paragraph && bare_cell)
            {
                r = cell_style_plan(s, range, named, &plans[i], &dispositions[i], &capability,
                                    &work);
            }
            else if (paragraph)
            {
                r = litryn_authored_paragraph_style_range_plan(
                    s->allocator, range, (const unsigned char *)named, strlen(named), &plans[i],
                    &dispositions[i], &capability, &work);
            }
            else if (named)
            {
                r = litryn_authored_named_style_range_plan(
                    s->allocator, range, (const unsigned char *)named, strlen(named), &plans[i],
                    &dispositions[i], &capability, &work);
            }
            else if (override && (i ? all_on : !any_on))
            {
                dispositions[i] = LITRYN_AUTHORED_EDIT_NOOP;
            }
            else
            {
                if (!override)
                {
                    r = litryn_authored_format_range_plan(
                        s->allocator, range, kind, (litryn_authored_edit_wrapper_state)i, &plans[i],
                        &dispositions[i], &capability, &work);
                }
                /* OFF where a `\\format`'s or `\\block`'s own property sets the mark, which no
                 * wrapper's removal clears: written over as a mark from outside is. */
                if (r == LITRYN_OK && !i && !override &&
                    capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
                {
                    litryn_authored_text_edit_plan_destroy(plans[0]);
                    plans[0] = NULL;
                    capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                    override_off = true;
                }
                if (r == LITRYN_OK && (override || override_off))
                {
                    const litryn_authored_format_shown marks = {
                        .ranges = shown.data, .count = shown.length, .on = i != 0};
                    r = litryn_authored_format_override_range_plan(
                        s->allocator, range, kind, &marks, &plans[i], &dispositions[i], &capability,
                        &work);
                    override_off = false;
                }
            }
            if (r == LITRYN_OK && plans[i])
            {
                size_t start;
                size_t length;
                r = litryn_authored_text_edit_plan_footprint(plans[i], &start, &length);
                if (r == LITRYN_OK &&
                    (start < body_start || start > body_end || length > body_end - start ||
                     (windowed_paragraph &&
                      (start < own_start || start > own_end || length > own_end - start))))
                {
                    dispositions[i] = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                }
            }
            if (same_style && dispositions[i] != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            {
                dispositions[i] = LITRYN_AUTHORED_EDIT_NOOP;
            }
            if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                info.reason = capability;
            }
        }
        info.set_off = dispositions[0] != LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        info.set_on = dispositions[1] != LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        info.state = dispositions[1] == LITRYN_AUTHORED_EDIT_NOOP   ? LITRYN_LIVE_FORMAT_ON
                     : dispositions[0] == LITRYN_AUTHORED_EDIT_NOOP ? LITRYN_LIVE_FORMAT_OFF
                     : info.set_off && info.set_on                  ? LITRYN_LIVE_FORMAT_MIXED
                                                                    : LITRYN_LIVE_FORMAT_UNKNOWN;
        if (r == LITRYN_OK && apply && dispositions[state] != LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
            dispositions[state] != LITRYN_AUTHORED_EDIT_NOOP)
        {
            litryn_authored_edit_post_selection restored;
            if (paragraph)
            {
                /* The caret or selection kept, within the paragraph's bytes (an object at its
                 * edge included), at its place relative to the planned selection's start. */
                const size_t from = paragraph_end ? paragraph_start : selection.start;
                const size_t to =
                    paragraph_end ? paragraph_end : selection.start + selection.length;
                r = litryn_authored_text_edit_plan_post_selection(plans[state], &restored);
                if (r == LITRYN_OK &&
                    (retained.start < from || retained.start > to ||
                     retained.length > to - retained.start ||
                     (retained.start >= selection.start &&
                      retained.start - selection.start > SIZE_MAX - restored.start) ||
                     (retained.start < selection.start &&
                      selection.start - retained.start > restored.start)))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (r == LITRYN_OK)
                {
                    restored.start = retained.start >= selection.start
                                         ? restored.start + (retained.start - selection.start)
                                         : restored.start - (selection.start - retained.start);
                    restored.length = retained.length;
                    restored.start_affinity = retained.start_affinity;
                    restored.end_affinity = retained.end_affinity;
                }
            }
            if (r == LITRYN_OK)
            {
                bool refused = false;
                /* A paragraph's new or changed scope is checked to parse; a wrapper or named
                 * format inside one paragraph is proved by its planner's own boundary checks
                 * and is not reparsed (a whole front end per click on a large document). */
                r = collect ? collect_plan(plans[state], collect)
                            : apply_source_plan(s, plans[state], &extra, paragraph,
                                                header ? header->fields : NULL, &update, &post,
                                                &refused);
                if (refused)
                {
                    info.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                }
                else if (r == LITRYN_OK && paragraph)
                {
                    size_t planned = 0;
                    size_t span = 0;
                    if ((extra.delete_length || extra.insert_length) &&
                        litryn_authored_text_edit_plan_footprint(plans[state], &planned, &span) ==
                            LITRYN_OK &&
                        extra.start < planned)
                    {
                        restored.start = restored.start - extra.delete_length + extra.insert_length;
                    }
                    post = restored;
                    s->post = restored;
                }
            }
        }
    }
    litryn_authored_format_range_destroy(range);
    litryn_authored_text_edit_plan_destroy(plans[0]);
    litryn_authored_text_edit_plan_destroy(plans[1]);
    litryn_vector_destroy(&extra_bytes);
    litryn_vector_destroy(&shown);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* The source bytes from the first to the end of the last Text stop of each paragraph `from`…`to`
 * of `proof`'s story, in `bounds` (one pair each; start SIZE_MAX for a paragraph with none), read
 * in one pass over the story's stops. */
static litryn_result paragraph_text_bounds(const native_selection *proof, size_t from, size_t to,
                                           size_t (*bounds)[2])
{
    const litryn_native_edit_capture *capture = &proof->owner->interaction;
    const litryn_forward_target *targets = proof->owner->edits.targets.data;
    litryn_native_edit_view descriptors;
    litryn_result r = litryn_native_edit_get(capture->geometry, &descriptors);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (descriptors.count > SIZE_MAX / 2 || capture->stop_count != descriptors.count * 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = from; p <= to; ++p)
    {
        bounds[p - from][0] = SIZE_MAX;
        bounds[p - from][1] = 0;
    }
    litryn_native_edit_source_reader sources = {.capture = capture};
    litryn_native_edit_reader cells = {.index = capture->geometry};
    for (size_t i = 0; i < capture->stop_count; ++i)
    {
        litryn_native_edit_cell cell;
        r = litryn_native_edit_read(&cells, i / 2, &cell);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (!litryn_native_edit_has_stop(&cell, i % 2 != 0))
        {
            continue;
        }
        litryn_native_edit_stop stop;
        r = litryn_native_edit_stop_get(capture->geometry, descriptors.identity, i, &stop);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (stop.target >= proof->owner->edits.targets.length ||
            targets[stop.target].kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        const size_t p = selection_paragraph(proof, stop.target);
        if (p < from || p > to)
        {
            continue;
        }
        litryn_native_edit_source source;
        r = litryn_native_edit_source_read(&sources, i, &source);
        if (r != LITRYN_OK)
        {
            return r;
        }
        size_t *b = bounds[p - from];
        b[0] = source.position < b[0] ? source.position : b[0];
        b[1] = source.position > b[1] ? source.position : b[1];
    }
    return LITRYN_OK;
}

/* A selection across paragraphs of one story (`reach`), its ends in different ones: each
 * paragraph's part of it planned alone, as a selection inside that paragraph is, a mark a style or
 * property sets written over as there (a heading's Strong cleared by `\\format(font-weight: 400)`),
 * and every part's edits committed together, one transaction and one Undo step (EDITOR_APP
 * "Select, then apply"). The state is on or off when every part's is, else mixed; a part that
 * refuses refuses the whole, nothing written. *split false, nothing done, for a selection inside
 * one paragraph. */
static litryn_result format_split(litryn_live_session *s, litryn_live_format_selection selected,
                                  const format_reach *reach, litryn_authored_wrapper_kind kind,
                                  bool apply, litryn_authored_edit_wrapper_state state,
                                  const char *named, bool *split, litryn_live_format_info *out_info,
                                  litryn_live_update *out_update,
                                  litryn_authored_edit_post_selection *out_post)
{
    native_selection proof = {.owner = reach->owner};
    litryn_result r =
        litryn_evaluated_get(litryn_render_frame_semantics(reach->owner->frame), &proof.view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t from = selection_paragraph(&proof, reach->first);
    const size_t to = selection_paragraph(&proof, reach->last);
    if (from == SIZE_MAX || to == SIZE_MAX || from >= to)
    {
        return LITRYN_OK;
    }
    *split = true;
    litryn_live_format_info info = {.set_on = true, .set_off = true};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    litryn_vector edits = {0};
    litryn_vector bytes = {0};
    litryn_vector offsets = {0};
    litryn_vector bounds = {0};
    r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&offsets, s->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&bounds, s->allocator, sizeof(size_t[2]), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&bounds, to - from + 1);
    }
    if (r == LITRYN_OK)
    {
        r = paragraph_text_bounds(&proof, from, to, bounds.data);
    }
    bool on = false, off = false, parts = false;
    size_t end = 0;
    long long moved = 0; /* What the parts planned so far add to the bytes after them. */
    const litryn_authored_edit_selection selection = reach->selection;
    const size_t selection_end = selection.start + selection.length;
    for (size_t p = from; r == LITRYN_OK && p <= to; ++p)
    {
        const size_t *b = ((const size_t (*)[2])bounds.data)[p - from];
        const size_t start = b[0] > selection.start ? b[0] : selection.start;
        const size_t stop = b[1] < selection_end ? b[1] : selection_end;
        if (b[0] == SIZE_MAX || start >= stop)
        {
            continue; /* No text of its own selected: a blank line, an object's line. */
        }
        const litryn_live_format_selection part = {
            .target = selected.target, .source = {.start = start, .length = stop - start}};
        const size_t before = edits.length;
        format_collect collect = {
            .owner = reach->owner, .edits = &edits, .bytes = &bytes, .offsets = &offsets};
        litryn_live_format_info got = {0};
        litryn_live_update unused = {0};
        litryn_authored_edit_post_selection left = {0};
        r = format_planned(s, part, kind, apply, state, named, false, NULL, &collect, NULL, &got,
                           &unused, &left);
        if (r != LITRYN_OK)
        {
            break;
        }
        on |= got.state == LITRYN_LIVE_FORMAT_ON || got.state == LITRYN_LIVE_FORMAT_MIXED;
        off |= got.state == LITRYN_LIVE_FORMAT_OFF || got.state == LITRYN_LIVE_FORMAT_MIXED;
        info.set_on &= got.set_on;
        info.set_off &= got.set_off;
        if (got.state == LITRYN_LIVE_FORMAT_UNKNOWN || !(got.set_on || got.set_off))
        {
            info.set_on = info.set_off = false;
            info.reason = info.reason ? info.reason : got.reason;
        }
        /* The part as it stands once every edit before it is made: the whole selection runs
         * from the first part's start to the last part's end. */
        litryn_authored_edit_post_selection now = {
            .start = start,
            .length = stop - start,
            .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        if (collect.planned)
        {
            now = collect.post;
            post.source_id = now.source_id;
            post.revision = now.revision;
        }
        const size_t at = (size_t)((long long)now.start + moved);
        if (!parts)
        {
            post.start = at;
            post.start_affinity = now.start_affinity;
            post.kind = now.kind;
            parts = true;
        }
        end = at + now.length;
        post.end_affinity = now.end_affinity;
        for (size_t i = before; i < edits.length; ++i)
        {
            const litryn_source_edit *e = &((const litryn_source_edit *)edits.data)[i];
            moved += (long long)e->insert_length - (long long)e->delete_length;
        }
    }
    if (r == LITRYN_OK && !parts)
    {
        info = (litryn_live_format_info){.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    }
    else if (r == LITRYN_OK)
    {
        info.state = on && off ? LITRYN_LIVE_FORMAT_MIXED
                     : on      ? LITRYN_LIVE_FORMAT_ON
                     : off     ? LITRYN_LIVE_FORMAT_OFF
                               : LITRYN_LIVE_FORMAT_UNKNOWN;
        if (info.set_on || info.set_off)
        {
            info.reason = LITRYN_AUTHORED_EDIT_CAPABLE;
        }
        const bool allowed = state == LITRYN_AUTHORED_EDIT_WRAPPER_ON ? info.set_on : info.set_off;
        if (apply && allowed && edits.length)
        {
            post.length = end - post.start;
            litryn_source_edit *all = edits.data;
            const unsigned char *copied = bytes.data;
            for (size_t i = 0; i < edits.length; ++i)
            {
                all[i].insert =
                    all[i].insert_length ? copied + ((const size_t *)offsets.data)[i] : NULL;
            }
            r = litryn_live_apply(s, s->state.epoch, s->state.revision, edits.data, edits.length,
                                  &update);
            if (r == LITRYN_OK)
            {
                s->post = post;
            }
        }
    }
    litryn_vector_destroy(&bounds);
    litryn_vector_destroy(&offsets);
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
}

/* A selection's formats: one across paragraphs planned per paragraph (format_split), one inside a
 * paragraph as one range. */
static litryn_result format_selection(litryn_live_session *s, litryn_live_format_selection selected,
                                      litryn_authored_wrapper_kind kind, bool apply,
                                      litryn_authored_edit_wrapper_state state, const char *named,
                                      bool paragraph, const paragraph_header *header,
                                      litryn_live_format_info *out_info,
                                      litryn_live_update *out_update,
                                      litryn_authored_edit_post_selection *out_post)
{
    if (!paragraph && !header)
    {
        format_reach reach = {.only = true};
        litryn_live_format_info info = {0};
        litryn_live_update update = {0};
        litryn_authored_edit_post_selection post = {0};
        litryn_result r = format_planned(s, selected, kind, apply, state, named, false, NULL, NULL,
                                         &reach, &info, &update, &post);
        bool split = false;
        if (r == LITRYN_OK && reach.owner && reach.selection.length)
        {
            r = format_split(s, selected, &reach, kind, apply, state, named, &split, &info, &update,
                             &post);
        }
        if (r != LITRYN_OK || split)
        {
            if (r == LITRYN_OK)
            {
                *out_info = info;
                *out_update = update;
                *out_post = post;
            }
            return r;
        }
    }
    return format_planned(s, selected, kind, apply, state, named, paragraph, header, NULL, NULL,
                          out_info, out_update, out_post);
}

litryn_result litryn_live_format(litryn_live_session *s, litryn_live_format_selection selected,
                                 litryn_authored_wrapper_kind kind, bool apply,
                                 litryn_authored_edit_wrapper_state state,
                                 litryn_live_format_info *info, litryn_live_update *update,
                                 litryn_authored_edit_post_selection *post)
{
    return format_selection(s, selected, kind, apply, state, NULL, false, NULL, info, update, post);
}

litryn_result litryn_live_named_style(litryn_live_session *s, litryn_live_format_selection selected,
                                      const char *name, litryn_live_format_info *info,
                                      litryn_live_update *update,
                                      litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, name, false, NULL, info, update, post);
}

litryn_result litryn_live_paragraph_style(litryn_live_session *s,
                                          litryn_live_format_selection selected, const char *name,
                                          litryn_live_format_info *info, litryn_live_update *update,
                                          litryn_authored_edit_post_selection *post)
{
    if (!name || !*name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, name, true, NULL, info, update, post);
}

litryn_result litryn_live_paragraph_composition(litryn_live_session *s,
                                                litryn_live_format_selection selected,
                                                litryn_live_composition_change change,
                                                litryn_live_format_info *info,
                                                litryn_live_update *update,
                                                litryn_authored_edit_post_selection *post)
{
    const paragraph_header header = {.composition = &change};
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, true, &header, info, update,
                            post);
}

litryn_result litryn_live_paragraph_fields_apply(litryn_live_session *s,
                                                 litryn_live_format_selection selected,
                                                 const litryn_live_paragraph_fields *fields,
                                                 litryn_live_format_info *info,
                                                 litryn_live_update *update,
                                                 litryn_authored_edit_post_selection *post)
{
    if (!fields || fields->action > LITRYN_LIVE_PARAGRAPH_NO_STYLE ||
        (fields->action == LITRYN_LIVE_PARAGRAPH_SET &&
         (!fields->name || !*fields->name || (fields->length && !fields->spelling) ||
          (fields->spelling && !fields->length))) ||
        (fields->action == LITRYN_LIVE_PARAGRAPH_NEW_STYLE && (!fields->style || !*fields->style)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const paragraph_header header = {.fields = fields};
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, true, &header, info, update,
                            post);
}
