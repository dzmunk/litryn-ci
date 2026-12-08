#include "live_session.h"
#include "authored_plan.h"
#include "authored_update.h"
#include "evaluated_html.h"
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
     * (LANGUAGE_12 §9a), so no output (facts, preflight, proof) is made from it. */
    bool needs_trust;
} snapshot;

/* A provider of declared faces and the digests (32 bytes each) it was made from. */
typedef struct font_set
{
    litryn_font_opentype *fonts;
    unsigned char *digests;
    size_t count;
    /* A maths set (LANGUAGE_12 §12): `base`'s faces and the release's maths face; NULL for a
     * declared set. */
    const litryn_font_opentype *base;
} font_set;

/* A story's plan stores, by id: its final pass and its sizing pass, partners of each other. */
typedef struct reuse_slot
{
    char id[LITRYN_PUBLISHING_ID_BYTES];
    litryn_paragraph_reuse *store, *sizing;
} reuse_slot;

struct litryn_live_session
{
    litryn_allocator caller, allocator;
    litryn_live_policy policy;
    /* The caller trusts the document's Lua: its graph runs the Lua-valued calls in options
     * (LANGUAGE_12 §9a); otherwise such a call is refused as needing trust. The grant is bound to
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
     * computed with (results_uses) are unchanged (LANGUAGE_12 §9a: scripts are deterministic);
     * NULL when none is kept or the policy keeps none. */
    litryn_publishing_lua_values *results;
    unsigned char results_key[32], results_uses[32];

    litryn_live_state state;
    /* Advanced whenever the authored result is made anew rather than spliced from the one
     * before: the lineage within which a node's locator keeps naming it (visual answers). */
    litryn_u64 authored_lineage;
    bool limited;
    /* The last visual edit's named refusal and its source bytes (litryn_live_edit_refused). */
    litryn_live_edit_refusal refusal;
    size_t refusal_start, refusal_length;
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
    /* A document with \\include (LANGUAGE_12 §7): the main file and the files it includes, composed
     * at `book_revision` and bank generation `book_generation` (book_valid), or why not. Everything
     * derived reads document_authored(s); only the incremental update reads s->authored. */
    litryn_library_book book;
    litryn_publishing_report book_report;
    /* An included file's session within its book (litryn_live_book_context): the main file's
     * project path in the bank and this file's own; both "" for the main file's session. */
    char book_main[LITRYN_PUBLISHING_PATH_BYTES], book_own[LITRYN_PUBLISHING_PATH_BYTES];
    litryn_u64 book_revision, book_generation;
    bool book_valid;
    snapshot good, candidate;
    /* The graph font selection built for this preparation, with no occurrence counts: the
     * compile's own minimum graph, handed to it rather than built again. */
    litryn_publishing_report font_graph;
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_paragraph_reuse *reuse;
    const litryn_font_opentype *reuse_fonts;

    /* Selected plans per story and pass. Continuing-flow sizing composes against
     * the capacity graph and the final pass against the resolved graph; their
     * exact keys differ, so each keeps its own previous generation. */
    litryn_vector story_reuse; /* reuse_slot, one per story seen (ROADMAP D11: no table). */

    litryn_publication_retention *retention;
    litryn_story_store *stories;  /* Retained story results; created with plan reuse. */
    litryn_effect_cache *effects; /* Kept shadows and glows; created with plan reuse. */

    const litryn_font_opentype *story_fonts;
#endif
#if LITRYN_NATIVE_RASTER
    /* The exact image inventory, grown as resources are staged (ROADMAP D11: no table). */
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
     * many as the document has used (ROADMAP D11: no table). */
    font_set *font_sets;
    size_t font_set_count, font_set_capacity;
    /* Each font set created in this session takes the next identity; 1 is the base fonts'. An
     * identity names one set's exact bytes, so layout reuse may key on it. */
    litryn_u64 font_identities;
    litryn_u64 stores_made; /* Plan stores made, for their identity ranges. */
    /* Resolved flow occurrences of the last sized revision. Every graph query
     * of that revision uses them, so generated rows match the publication. */
    litryn_u64 flow_revision;
    bool flow_valid;
    bool flow_ready; /* flow_counts came from a ready composition, whatever its revision. */
    /* flow_count of them, then flow_after_count places of pages written inside paginate text, in
     * flow_capacity (ROADMAP D11: no table). */
    unsigned *flow_counts;
    size_t flow_capacity;
    size_t flow_count, flow_after_count;
    litryn_native_page_marks flow_marks; /* And what breaks made of the occurrences. */
    /* And each auto-size frame's text area (litryn_publishing_occurrences.grown), flow_grown_count
     * of them in flow_grown_capacity. */
    int64_t *flow_grown;
    size_t flow_grown_count, flow_grown_capacity;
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
    s->book_report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
    s->book_valid = false;
    if (!s->authored || !s->syntax)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_library_book_compose(
        s->allocator, s->source, s->syntax, (litryn_source_id){11103}, s->authored, s->libraries,
        s->book_main[0] ? s->book_main : NULL, s->book_main[0] ? s->book_own : NULL, &s->book,
        &s->book_report);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (had || s->book.authored)
    {
        ++s->authored_lineage; /* A composed result's nodes are its own. */
    }
    s->book_valid = true;
    s->book_revision = s->state.revision;
    s->book_generation = generation;
    return LITRYN_OK;
}

/* Where a problem stands. In an included file it is located at the \\include naming that file,
 * with the file's own line and column (LANGUAGE_12 §7): never at that file's offsets here. */
static void locate_at(litryn_live_session *s, litryn_live_report *report,
                      litryn_authored_origin origin)
{
    const litryn_library_include *file = litryn_library_book_file(&s->book, origin);
    report->native_has_origin = true;
    const litryn_authored_origin at = litryn_library_book_place(&s->book, origin);
    report->native_origin_start = at.start;
    report->native_origin_length = at.length;
    report->included[0] = 0;
    if (file)
    {
        memcpy(report->included, file->path, sizeof(report->included)); /* Both are paths. */
        litryn_library_position(file->module, origin.start, &report->included_line,
                                &report->included_column);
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
                                               s->results, &ran, &report)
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
            litryn_publishing_destroy(report.result);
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
            litryn_publishing_destroy(report.result);
        }
        return r;
    }
}

static litryn_result graph_build(litryn_live_session *s, litryn_source_id id,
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
        return LITRYN_OK;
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
                                                        .grown_count = s->flow_grown_count};
        return graph_with_results(s, id, &resolved, out);
    }
    return graph_with_results(s, id, NULL, out);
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

/* Whether a composition now must stand its Lua calls in (LANGUAGE_12 §9a): Lua is reached and no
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
    if (!report->document.library[0])
    {
        return;
    }
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    if (graph_build(s, (litryn_source_id){11103}, &graph) == LITRYN_OK && graph.result &&
        litryn_publishing_get(graph.result, &view) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.use_count; ++i)
        {
            if (!strcmp(view.uses[i].library, report->document.library))
            {
                locate_at(s, report, view.uses[i].declaration);
            }
        }
    }
    litryn_publishing_destroy(graph.result);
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
            const unsigned problem = litryn_live_image_problem(s->allocator, path, bytes, length);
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
        r = font ? litryn_library_bank_supply_asset(s->libraries, path, bytes, length)
                 : litryn_library_bank_supply(s->libraries, path, bytes, length);
    }
    if (r == LITRYN_OK && before != litryn_library_bank_generation(s->libraries))
    {
        /* An included file's new bytes recompose the book now (LANGUAGE_12 §7). */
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
    if (!s || !book || !own || strlen(book) >= sizeof(s->book_main) ||
        strlen(own) >= sizeof(s->book_own) ||
        !litryn_library_path_valid((const unsigned char *)book, strlen(book)) ||
        !litryn_library_path_valid((const unsigned char *)own, strlen(own)) || !strcmp(book, own) ||
        !litryn_library_bank_find(s->libraries, book) ||
        (s->book_main[0] && (strcmp(s->book_main, book) || strcmp(s->book_own, own))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Once per session, and the same again. */
    }
    if (s->book_main[0])
    {
        return LITRYN_OK;
    }
    memcpy(s->book_main, book, strlen(book) + 1);
    memcpy(s->book_own, own, strlen(own) + 1);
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
    litryn_publishing_destroy(graph.result);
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
    s->book_report = (litryn_publishing_report){0};
    litryn_authored_sidecar_destroy(s->sidecar);
    litryn_authored_result_destroy(s->authored);
    litryn_syntax_tree_destroy(s->syntax);
    litryn_token_stream_destroy(s->tokens);
    s->sidecar = NULL;
    s->authored = NULL;
    s->syntax = NULL;
    s->tokens = NULL;
    s->state.derived = false;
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
        !policy->projection.query_visits || !policy->projection.candidates ||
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
        if (!path || !f->path_length || f->path_length >= LITRYN_PUBLISHING_PATH_BYTES ||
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
        char path[LITRYN_PUBLISHING_PATH_BYTES];
        memcpy(path, files[i].path, files[i].path_length);
        path[files[i].path_length] = 0;
        r = library_supply(s, path, files[i].bytes, files[i].length, true);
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

unsigned litryn_live_image_problem(litryn_allocator allocator, const char *path, const void *bytes,
                                   size_t length)
{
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
    litryn_publishing_destroy(s->font_graph.result);
    for (size_t i = 0; i < s->font_set_count; ++i)
    {
        litryn_font_opentype_destroy(s->font_sets[i].fonts);
        if (s->font_sets[i].digests)
        {
            litryn_deallocate(s->allocator, s->font_sets[i].digests, s->font_sets[i].count * 32, 1);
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
    }
    litryn_vector_destroy(&s->story_reuse);
#endif
    if (s->flow_counts)
    {
        litryn_deallocate(s->allocator, s->flow_counts, s->flow_capacity * sizeof(unsigned),
                          _Alignof(unsigned));
    }
    litryn_native_page_marks_release(&s->flow_marks);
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
    const bool within = s && s->book_main[0];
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
                  : litryn_live_apply(s, epoch, revision, edits, count, out);
}

typedef struct staged_files
{
    litryn_live_file_change changes[LITRYN_LIBRARY_INCLUDE_FILES];
    litryn_library_module *modules[LITRYN_LIBRARY_INCLUDE_FILES];
    unsigned char before[LITRYN_LIBRARY_INCLUDE_FILES][32];
    unsigned char after[LITRYN_LIBRARY_INCLUDE_FILES][32];
    size_t count;
} staged_files;

static void staged_release(staged_files *f)
{
    for (size_t i = 0; f && i < f->count; ++i)
    {
        litryn_library_module_release(f->modules[i]);
    }
}

/* Each other file's new module, made before commitment from its bank bytes and edits. */
static litryn_result stage_files(litryn_live_session *s, const litryn_live_file_edit *files,
                                 size_t file_count, bool replay, staged_files *out)
{
    out->count = 0;
    if (file_count > LITRYN_LIBRARY_INCLUDE_FILES || (file_count && !files))
    {
        return LITRYN_ERROR_LIMIT;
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
            memcpy(out->before[n], view.digest, sizeof(view.digest));
            memcpy(out->after[n], litryn_library_module_view(staged).digest, 32);
            out->changes[n] = (litryn_live_file_change){
                .path = f->path,
                .source = view.source,
                .before = out->before[n],
                .after = out->after[n],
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
    if (r != LITRYN_OK)
    {
        return r;
    }
    return hazard ? LITRYN_ERROR_INVALID_ARGUMENT
                  : apply(s, epoch, revision, edits, count, files, file_count, replay, out);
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
    staged_files *staged = NULL;
    if (file_count)
    {
        r = litryn_allocate(s->allocator, sizeof(*staged), _Alignof(staged_files),
                            (void **)&staged);
        if (r == LITRYN_OK)
        {
            r = stage_files(s, files, file_count, replay, staged);
            if (r != LITRYN_OK)
            {
                litryn_deallocate(s->allocator, staged, sizeof(*staged), _Alignof(staged_files));
                staged = NULL;
            }
        }
        if (r != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, changes, bytes, _Alignof(litryn_text_change));
            return s->limited ? LITRYN_ERROR_LIMIT : r;
        }
    }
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
        litryn_deallocate(s->allocator, staged, sizeof(*staged), _Alignof(staged_files));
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
    litryn_publishing_destroy(graph.result);
#if LITRYN_NATIVE_RASTER
    /* A new resource's source names a project path, whose bytes must be there when it resolves.
     * Supplied before commit: a refused commit leaves one unreferenced file, never a dangling path.
     */
    char located[LITRYN_PUBLISHING_PATH_BYTES];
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

typedef struct compare
{
    const unsigned char *bytes;
    size_t length, old_length, offset, prefix, suffix;
    bool different;
} compare;

static litryn_result compare_span(void *user, const unsigned char *bytes, size_t length)
{
    compare *c = user;
    const size_t common = c->length < c->old_length ? c->length : c->old_length;
    for (size_t i = 0; i < length; ++i)
    {
        const size_t at = c->offset + i;
        if (!c->different)
        {
            if (at < common && bytes[i] == c->bytes[at])
            {
                ++c->prefix;
            }
            else
            {
                c->different = true;
            }
        }
        if (at >= c->old_length - common)
        {
            const size_t j = c->length - common + (at - (c->old_length - common));
            if (bytes[i] == c->bytes[j])
            {
                ++c->suffix;
            }
            else
            {
                c->suffix = 0;
            }
        }
    }
    c->offset += length;
    return LITRYN_OK;
}

litryn_result litryn_live_import(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                 const void *bytes, size_t length, litryn_live_update *out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!out || (length && !bytes))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > s->policy.source_bytes ||
        s->state.source_length > SIZE_MAX - s->state.source_compared)
    {
        return LITRYN_ERROR_LIMIT;
    }
    compare c = {.bytes = bytes, .length = length, .old_length = s->state.source_length};
    r = litryn_source_visit(s->source, revision, 0, c.old_length, compare_span, &c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    s->state.source_compared += c.offset;
    if (c.prefix == length && length == c.old_length)
    {
        *out = (litryn_live_update){.revision = revision, .compared_bytes = c.offset};
        return LITRYN_OK;
    }
    const size_t common = length < c.old_length ? length : c.old_length;
    if (c.suffix > common - c.prefix)
    {
        c.suffix = common - c.prefix;
    }
    const litryn_source_edit edit = {c.prefix, c.old_length - c.prefix - c.suffix,
                                     length ? (const unsigned char *)bytes + c.prefix : NULL,
                                     length - c.prefix - c.suffix};
    litryn_live_update result;
    r = litryn_live_apply(s, epoch, revision, &edit, 1, &result);
    if (r == LITRYN_OK)
    {
        result.compared_bytes = c.offset;
        *out = result;
    }
    return r;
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
    report->search_exhausted = native_report->layout.search_exhausted;
    for (size_t i = 0; i < 4; ++i)
    {
        report->search_used[i] = native_report->layout.search_used[i];
    }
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
            retained = !strcmp(slots[i].id, graph->stories[j].id);
        }
        if (!retained || s->story_fonts != s->fonts || !s->policy.native->reuse_plans)
        {
            litryn_text_layout_reuse_destroy(slots[i].store);
            litryn_text_layout_reuse_destroy(slots[i].sizing);
            slots[i].store = slots[i].sizing = NULL;
            slots[i].id[0] = 0;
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
            if (slots[i].store && !strcmp(slots[i].id, graph->stories[j].id))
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
                const reuse_slot empty = {{0}, NULL, NULL};
                const litryn_result grown = litryn_vector_append(&s->story_reuse, &empty, 1);
                if (grown != LITRYN_OK)
                {
                    return grown;
                }
                slots = s->story_reuse.data;
                slot = s->story_reuse.length - 1;
            }
            litryn_result r = litryn_text_layout_reuse_create(s->allocator, &slots[slot].store);
            if (r != LITRYN_OK)
            {
                return r;
            }
            identities(s, slots[slot].store);
            memcpy(slots[slot].id, graph->stories[j].id, LITRYN_PUBLISHING_ID_BYTES);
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
 * host's maths face (LANGUAGE_12 §7): one provider per base, made once and kept as the declared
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

static litryn_result maths_fonts(litryn_live_session *s, const litryn_publishing_view *graph,
                                 litryn_font_opentype **chosen)
{
    const litryn_font_resource math = s->policy.native->math_font;
    if (!math.length)
    {
        return LITRYN_OK;
    }
    const litryn_authored_result *authored = document_authored(s);
    bool holds = false;
    const size_t count = litryn_authored_result_node_count(authored);
    for (size_t i = 0; i < count && !holds; ++i)
    {
        litryn_authored_node_info info;
        const litryn_authored_handle h = {(litryn_u32)i};
        MATHS_TRY(litryn_authored_result_node(authored, h, &info));
        litryn_authored_construct_info construct = {0};
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            MATHS_TRY(litryn_authored_result_construct(authored, h, &construct));
        }
        holds = info.kind == LITRYN_AUTHORED_MATH || info.kind == LITRYN_AUTHORED_LUA ||
                construct.core_form == LITRYN_AUTHORED_CORE_EQUATION;
        /* Lua may generate maths (`doc.math`, `doc.equation`): a \\command body holding it. */
        for (size_t k = 0; !holds && k < info.origin_count; ++k)
        {
            litryn_authored_origin origin;
            MATHS_TRY(litryn_authored_result_origin(authored, h, k, &origin));
            holds = origin.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY;
        }
    }
    /* A used library's Lua likewise (its setup or a command's body), as the CLI decides. */
    for (size_t i = 0; i < graph->use_count && !holds; ++i)
    {
        const litryn_library_view library = litryn_library_module_view(graph->uses[i].module);
        holds = litryn_authored_handle_is_valid(library.setup) ||
                litryn_command_manifest_has_lua(library.manifest);
    }
    if (!holds)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < s->font_set_count; ++i)
    {
        if (s->font_sets[i].base == *chosen)
        {
            *chosen = s->font_sets[i].fonts;
            return LITRYN_OK;
        }
    }
    if (s->font_set_count == s->font_set_capacity)
    {
        const size_t at = s->font_set_count;
        const size_t grown = at ? at * 2 : 4;
        font_set *next = NULL;
        MATHS_TRY(at > SIZE_MAX / 2 / sizeof(font_set)
                      ? LITRYN_ERROR_OVERFLOW
                      : litryn_allocate(s->allocator, grown * sizeof(font_set), _Alignof(font_set),
                                        (void **)&next));
        if (at)
        {
            memcpy(next, s->font_sets, at * sizeof(font_set));
            litryn_deallocate(s->allocator, s->font_sets, s->font_set_capacity * sizeof(font_set),
                              _Alignof(font_set));
        }
        s->font_sets = next;
        s->font_set_capacity = grown;
    }
    litryn_font_opentype *with = NULL;
    MATHS_TRY(litryn_font_opentype_with_math(s->allocator, ++s->font_identities + 1, *chosen, math,
                                             &with));
    s->font_sets[s->font_set_count++] = (font_set){.fonts = with, .base = *chosen};
    *chosen = with;
    return LITRYN_OK;
}

#undef MATHS_TRY

/* Which faces this source composes with: what it declares, else the host's. Bytes are found by
 * digest, so two families of one file and a restored Undo reuse one provider. */
static litryn_result fonts_select(litryn_live_session *s, litryn_live_report *report)
{
    /* Declared faces do not depend on occurrence counts, so the minimum graph serves. */
    litryn_publishing_destroy(s->font_graph.result);
    s->font_graph = (litryn_publishing_report){0};
    litryn_publishing_report graph = {0};
    bool trusted = false;
    litryn_result r = lua_reached_trusted(s, &trusted);
    r = r == LITRYN_OK
            ? litryn_preview_graph_composing(s->allocator, s->source, (litryn_source_id){11103},
                                             document_authored(s), NULL, s->libraries, trusted,
                                             &graph)
            : r;
    litryn_publishing_view view = {0};
    if (r == LITRYN_OK && graph.result)
    {
        r = litryn_publishing_get(graph.result, &view);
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
                    same = !memcmp(s->font_sets[i].digests + k * 32, view.fonts[k].digest, 32);
                }
                chosen = same ? s->font_sets[i].fonts : NULL;
            }
            if (!chosen)
            {
                size_t failed = SIZE_MAX;
                const size_t at = s->font_set_count;
                /* Room for one more set and its digests, before its provider exists. */
                unsigned char *digests = NULL;
                r = view.font_count > SIZE_MAX / 32
                        ? LITRYN_ERROR_OVERFLOW
                        : litryn_allocate(s->allocator, view.font_count * 32, 1, (void **)&digests);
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
                if (r == LITRYN_OK)
                {
                    r = litryn_publication_declared_fonts(s->allocator, ++s->font_identities + 1,
                                                          &view, s->libraries, &failed, &chosen);
                }
                if (r == LITRYN_ERROR_INVALID_ARGUMENT && failed < view.font_count)
                {
                    locate_at(s, report, view.fonts[failed].declaration);
                    report->publishing_hint = LITRYN_PUBLISHING_HINT_FONT_REFUSED;
                }
                if (r == LITRYN_OK)
                {
                    s->font_sets[at] =
                        (font_set){.fonts = chosen, .digests = digests, .count = view.font_count};
                    for (size_t k = 0; k < view.font_count; ++k)
                    {
                        memcpy(digests + k * 32, view.fonts[k].digest, 32);
                    }
                    ++s->font_set_count;
                }
                else if (digests)
                {
                    litryn_deallocate(s->allocator, digests, view.font_count * 32, 1);
                }
            }
        }
        if (r == LITRYN_OK && chosen)
        {
            r = maths_fonts(s, &view, &chosen);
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
        litryn_publishing_destroy(graph.result);
    }
    return r;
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
    const size_t length = sizeof(message) - 1;
    memcpy(report->document.diagnostic, message, length);
    report->document.runtime.diagnostic_length = length;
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
    const litryn_publication_compile_request q = {
        .document = request,
        .syntax = s->syntax,
        .publication = report->publication,
        .fonts = s->fonts,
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
        .authored_lineage = s->authored_lineage,
        .queries_elsewhere = s->policy.native->queries_elsewhere,
        .libraries = s->libraries,
        /* Cache-off stays the independent cold route. */
        .expected_counts = s->flow_ready && s->policy.native->reuse_plans ? s->flow_counts : NULL,
        .expected_count = s->flow_ready && s->policy.native->reuse_plans ? s->flow_count : 0,
        .expected_after =
            s->flow_ready && s->policy.native->reuse_plans ? s->flow_counts + s->flow_count : NULL,
        .expected_after_count =
            s->flow_ready && s->policy.native->reuse_plans ? s->flow_after_count : 0,
        .expected_marks =
            s->flow_ready && s->policy.native->reuse_plans ? s->flow_marks.marks : NULL,
        .expected_mark_count =
            s->flow_ready && s->policy.native->reuse_plans ? s->flow_marks.count : 0,
        .expected_grown = s->flow_ready && s->policy.native->reuse_plans ? s->flow_grown : NULL,
        .expected_grown_count =
            s->flow_ready && s->policy.native->reuse_plans ? s->flow_grown_count : 0,
        .minimum = s->font_graph.result && s->policy.native->reuse_plans ? &s->font_graph : NULL};
    litryn_publication_compiled compiled = {0};
    litryn_publication_compile_report c = {0};
    litryn_result r = litryn_publication_compile(s->allocator, &q, &compiled, &c);
    report->page_passes = c.page_passes;
    litryn_publishing_destroy(s->font_graph.result);
    s->font_graph = (litryn_publishing_report){0};
    if (c.stage == LITRYN_PUBLICATION_COMPILE_GRAPH)
    {
        if (c.graph != LITRYN_PUBLISHING_READY)
        {
            locate_at(s, report, c.origin);
            if (c.graph == LITRYN_PUBLISHING_GEOMETRY)
            {
                graph_geometry_diagnostic(report);
            }
            report->publishing_hint = c.hint;
        }
        litryn_publication_compile_report_release(&c);
        return r;
    }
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
        }
        for (size_t i = 0; i < report->semantic_issue_count; ++i)
        {
            report->semantic_issues[i] = issues[i];
        }
    }
    /* Reset per prepare: a removed \\paginate must not leave an earlier outcome behind. */
    s->flow_outcome = c.continuing ? c.flow.outcome : LITRYN_NATIVE_FLOW_READY;
    s->flow_failed = c.continuing ? c.flow.failed : SIZE_MAX;
    if (c.continuing)
    {
        const litryn_native_flow_report *flow = &c.flow;
        report->flow_outcome = flow->outcome;
        report->flow_failed = flow->failed;
        report->flow_speculation = (unsigned)c.speculation;
        report->flow_passes = flow->passes;
        if (flow->outcome == LITRYN_NATIVE_FLOW_SEARCH)
        {
            memcpy(report->search_used, flow->search_used, sizeof(report->search_used));
            report->search_exhausted = flow->search_exhausted;
        }
        if (flow->evaluation_refused)
        {
            report->phase = LITRYN_LIVE_EVALUATION;
            report->document = flow->document;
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
        if (c.sized && places <= s->flow_capacity && flow->grown_count <= s->flow_grown_capacity &&
            litryn_native_page_marks_set(&s->flow_marks, s->allocator, flow->marks.marks,
                                         flow->marks.count) == LITRYN_OK)
        {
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
    report->document = produced.document;
    if (r == LITRYN_OK || produced.document.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        native_report_copy(s, report, r == LITRYN_OK ? &produced.total : &produced.native);
    }
    memcpy(report->search_used, produced.search_used, sizeof(report->search_used));
    report->search_exhausted = produced.search_exhausted;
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
        litryn_native_publication_glyph_runs(p->complete, s->policy.native->glyph_runs);
        r = litryn_native_publication_serialize(p->complete, s->policy.native->update_sections,
                                                s->policy.html_bytes, &s->post, &produced.total,
                                                s->policy.native->serialization);
        native_report_copy(s, report, &produced.total);
        memcpy(report->search_used, produced.search_used, sizeof(report->search_used));
        report->search_exhausted = produced.search_exhausted;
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
                const litryn_live_piece piece = {pieces[k].at, pieces[k].length, pieces[k].bytes};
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
        .projection = s->policy.projection,
        .storage_bytes = s->policy.storage_bytes,
#if LITRYN_NATIVE_RASTER
        .resources = s->resource_count ? s->resources : NULL,
        .resource_count = s->resource_count,
#endif
        .queries_elsewhere = s->policy.native->queries_elsewhere,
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
    if (r == LITRYN_OK)
    {
        r = measure_frontend(s, source, syntax, authored, story, out);
    }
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
    if (d->library[0])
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
    else if ((d->outcome == LITRYN_DOCUMENT_CALL ||
              d->outcome == LITRYN_DOCUMENT_UNKNOWN_COMMAND) &&
             d->route_count)
    {
        locate_at(s, report, d->route[0].whole);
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
    if (!out || !generation || s->candidate.info.publication ||
        (story_id && (!*story_id || strlen(story_id) >= LITRYN_PUBLISHING_ID_BYTES)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s->state.attempts == UINT64_MAX || s->state.publications == UINT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_live_report report = {.flow_failed = SIZE_MAX,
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
            memcpy(report.included, d->path, sizeof(report.included)); /* Both are paths. */
            report.included_line = d->line;
            report.included_column = d->column;
        }
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK)
    {
        r = fonts_select(s, &report);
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
    /* Before trust the page renders with each Lua call a needs-trust stand-in (LANGUAGE_12 §9a);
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
        litryn_publishing_destroy(graph.result);
        litryn_publishing_destroy(s->font_graph.result);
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
                          report.document.composition.origins[LITRYN_COMPOSITION_OBJECTIVE]);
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
    litryn_publishing_destroy(graph.result);
    litryn_publishing_destroy(s->font_graph.result);
    s->font_graph = (litryn_publishing_report){0};
    report.document.result = NULL;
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
    litryn_publishing_destroy(graph.result);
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
                                 litryn_publication_pdfx *pdfx)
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
                                           s->allocator, pdf, page, cap, pdfx, &checked,
                                           output ? &bytes : NULL)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_destroy(graph.result);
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
    litryn_publishing_destroy(graph.result);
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
    return proof_query(s, epoch, revision, publication, out, NULL, false, SIZE_MAX, 0, NULL);
}

litryn_result litryn_live_proof(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                litryn_u64 publication, bool pdf, size_t page, size_t cap,
                                litryn_vector *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_native_preflight report = {0};
    const litryn_result r =
        proof_query(s, epoch, revision, publication, &report, out, pdf, page, cap, NULL);
    litryn_native_preflight_release(&report);
    return r;
}

litryn_result litryn_live_proof_pdfx(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                     litryn_u64 publication, int64_t time,
                                     litryn_publishing_hint *hints, litryn_authored_origin *origins,
                                     size_t reasons, size_t *count,
                                     litryn_publishing_warning *warnings, uint32_t *versions,
                                     size_t warning_room, size_t *warning_count, size_t cap,
                                     litryn_vector *out)
{
    litryn_native_pdfx_problem problems[64];
    litryn_native_pdfx_warning warned[64];
    if (!out || !count || !warning_count || (reasons && (!hints || !origins)) ||
        (warning_room && (!warnings || !versions)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publication_pdfx pdfx = {
        .time = time, .problems = problems, .cap = 64, .warnings = warned, .warning_cap = 64};
    litryn_native_preflight report = {0};
    const litryn_result r =
        proof_query(s, epoch, revision, publication, &report, out, true, SIZE_MAX, cap, &pdfx);
    litryn_native_preflight_release(&report);
    *count = pdfx.count;
    *warning_count = pdfx.warning_count;
    for (size_t i = 0; i < pdfx.count && i < reasons && i < 64; ++i)
    {
        hints[i] = problems[i].hint;
        origins[i] = problems[i].origin;
    }
    for (size_t i = 0; i < pdfx.warning_count && i < warning_room && i < 64; ++i)
    {
        warnings[i] = warned[i].warning;
        versions[i] = warned[i].version;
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

litryn_result litryn_live_compact(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    s->limited = false;
    r = litryn_source_compact(s->source, revision);
    return s->limited ? LITRYN_ERROR_LIMIT : r;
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
    *out = (native_selection){view,      owner,          id.target,
                              selection, first_target,   last_target,
                              logical,   logical_length, anchor.target != focus.target};
    return LITRYN_OK;
}

static size_t selection_paragraph(const native_selection *proof, size_t target)
{
    const litryn_forward_target *t =
        &((const litryn_forward_target *)proof->owner->edits.targets.data)[target];
    if (t->kind == LITRYN_FORWARD_TARGET_BLANKLINE || t->kind == LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        return t->paragraph;
    }
    if (t->kind != LITRYN_FORWARD_TARGET_TEXT || !t->logical_length)
    {
        return SIZE_MAX;
    }
    /* Text targets own one authored Text occurrence. Their paragraph field is
     * deliberately unused; resolve the nonempty logical interval in the real
     * semantic paragraphs, including persistent empty paragraphs at ties. */
    for (size_t i = 0; i < proof->view.paragraph_count; ++i)
    {
        const litryn_text_paragraph p = proof->view.paragraphs[i];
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
    DIFFERENT(LITRYN_COMPOSITION_OBJECTIVE, objective);
    DIFFERENT(LITRYN_COMPOSITION_ALIGNMENT, justify);
    DIFFERENT(LITRYN_COMPOSITION_HYPHENATION, hyphenation);
    for (size_t i = 0; i < 3; ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_WORD_SPACING_MIN + i, word_spacing[i]);
        DIFFERENT(LITRYN_COMPOSITION_GLYPH_SCALING_MIN + i, glyph_scaling[i]);
        DIFFERENT(LITRYN_COMPOSITION_LETTER_SPACING_MIN + i, letter_spacing[i]);
    }
    DIFFERENT(LITRYN_COMPOSITION_PROTRUSION, protrusion);
    for (size_t i = 0; i < sizeof(a->scoring) / sizeof(*a->scoring); ++i)
    {
        DIFFERENT(LITRYN_COMPOSITION_LINE_PENALTY + i, scoring[i]);
    }
#undef DIFFERENT
    return different;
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
     * (ROADMAP D11). */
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
        r = chain && i == first
                ? litryn_composition_resolve_chain(
                      s->allocator, s->source, proof.owner->edits.identity.source_id,
                      document_authored(s), &budget, graph.result, story,
                      c->paragraph_scope && c->paragraph_style[0] ? c->paragraph_style : NULL,
                      c->paragraph_scope ? c->local_composition : litryn_authored_handle_null(),
                      &resolved, &chain->chain)
                : litryn_composition_resolve_scope(
                      s->allocator, s->source, proof.owner->edits.identity.source_id,
                      document_authored(s), &budget, graph.result, story,
                      c->paragraph_scope && c->paragraph_style[0] ? c->paragraph_style : NULL,
                      c->paragraph_scope ? c->local_composition : litryn_authored_handle_null(),
                      &resolved);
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
                memcpy(chain->named, c->paragraph_style, sizeof(chain->named));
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
    litryn_publishing_destroy(graph.result);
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
    *out = (litryn_live_paragraph_chain){0};
    return paragraph_settings(s, id, &ignored, out);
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
    /* An inline object (LANGUAGE_12 §5) is no text: a selection holding one is not copied (its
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

litryn_result litryn_live_config_apply(litryn_live_session *s, litryn_u64 revision,
                                       const litryn_source_edit *edit,
                                       const litryn_live_edit_target *target,
                                       litryn_live_update *out)
{
    return litryn_live_config_apply_edits(s, revision, edit, 1, target, out);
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

/* What \\verbatim leaves unshown in a payload (LANGUAGE_12 §12, "Verbatim"; text layout reads the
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
    if (!at || all[at - 1] != '[')
    {
        return LITRYN_OK;
    }
    --at;
    while (at && all[at - 1] == '=')
    {
        --at;
    }
    if (!at || all[at - 1] != '[' || at - 1 < 9 || memcmp(all + at - 10, "\\verbatim", 9) != 0)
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
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Nothing shown before it in the payload. */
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
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Nothing shown after it in the payload. */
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

/* Typing in a literal group's payload: the bytes are the text, with no escapes and no structure, so
 * the plan is one replacement. If the new payload would hold the group's closer, its delimiters
 * grow to a level it does not hold, in the same transaction. Unrelated bytes stay exact. */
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
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_BACKWARD)
    {
        if (from == body)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            do
            {
                --from;
            } while (from > body && (all[from] & 0xC0) == 0x80);
        }
    }
    else if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_DELETE_FORWARD)
    {
        if (to == body + body_length)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            do
            {
                ++to;
            } while (to < body + body_length && (all[to] & 0xC0) == 0x80);
        }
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
    if (r == LITRYN_OK)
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
    unsigned char *payload = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(s->allocator, new_length + 1, 1, (void **)&payload);
    }
    if (r == LITRYN_OK)
    {
        memcpy(payload, all + body, from - body);
        memcpy(payload + (from - body), text, length);
        memcpy(payload + (from - body) + length, all + to, body + body_length - to);
        /* An edge line ending in the payload would be read as the delimiter's own. */
        const bool first_line = new_length && (payload[0] == '\n' || payload[0] == '\r');
        const bool last_line =
            new_length && (payload[new_length - 1] == '\n' || payload[new_length - 1] == '\r');
        size_t next = level;
        while (literal_closes(payload, new_length, next))
        {
            ++next;
        }
        char opener[72];
        char closer[72];
        if (next >= 64)
        {
            r = LITRYN_ERROR_LIMIT;
        }
        else
        {
            size_t opened = 0;
            opener[opened++] = '[';
            memset(opener + opened, '=', next);
            opened += next;
            opener[opened++] = '[';
            if (first_line && !open_line)
            {
                opener[opened++] = '\n';
            }
            size_t closed = 0;
            if (last_line && !close_line)
            {
                closer[closed++] = '\n';
            }
            closer[closed++] = ']';
            memset(closer + closed, '=', next);
            closed += next;
            closer[closed++] = ']';
            litryn_source_edit edits[3];
            size_t count = 0;
            /* `[=*[` ends at `open`, with `level` equals signs before that bracket. */
            if (next != level || (first_line && !open_line))
            {
                edits[count++] = (litryn_source_edit){.start = open - level - 2,
                                                      .delete_length = level + 2,
                                                      .insert = opener,
                                                      .insert_length = opened};
            }
            edits[count++] = (litryn_source_edit){.start = from,
                                                  .delete_length = to - from,
                                                  .insert = (const char *)text,
                                                  .insert_length = length};
            if (next != level || (last_line && !close_line))
            {
                edits[count++] = (litryn_source_edit){.start = close,
                                                      .delete_length = level + 2,
                                                      .insert = closer,
                                                      .insert_length = closed};
            }
            r = litryn_live_apply(s, id.epoch, id.revision, edits, count, out);
            if (r == LITRYN_OK && out->committed)
            {
                const size_t moved = (next - level) + (first_line && !open_line ? 1u : 0u);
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

/* An edit's Unicode seams as its result shows them (UNICODE_DELETION "Displayed seams"): the kept
 * text before it from its paragraph's start, the typed text, and the kept text after it, each seam
 * a grapheme boundary. A range's ends lie in the paragraphs of its first and last stops' targets;
 * Backspace at a paragraph's start or Delete at its end joins it to the paragraph before or after.
 * Any other edit has no seam to prove here (*valid stays true). */
static litryn_result displayed_seam(const native_selection *proved, litryn_live_edit_action action,
                                    const void *bytes, size_t length, bool *valid)
{
    *valid = true;
    const litryn_evaluated_snapshot *v = &proved->view;
    size_t left_start, left_end, right_start, right_end;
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
    return litryn_editor_delete_validate_text_seam(v->text + left_start, left_end - left_start,
                                                   bytes, length, v->text + right_start,
                                                   right_end - right_start, valid, &measured);
}

litryn_result litryn_live_edit(litryn_live_session *s, litryn_live_edit_target id,
                               litryn_live_edit_action action, const void *bytes, size_t length,
                               litryn_live_update *out, litryn_authored_edit_measurement *work)
{
    if (!s || !out || !work || !s->policy.editable || !s->policy.native || !s->state.derived ||
        (!bytes && length) || action < LITRYN_LIVE_EDIT_REPLACE_RANGE ||
        action > LITRYN_LIVE_EDIT_DELETE_FORWARD ||
        (action &&
         (length || (action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && id.anchor != id.focus))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->refusal = LITRYN_LIVE_EDIT_REFUSAL_NONE;
    native_selection proved;
    litryn_result r = native_selection_get(s, id, &proved);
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
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && id.anchor != id.focus &&
        (!logical_length || !selection.length ||
         ((const litryn_forward_target *)targets->targets.data)[proved.target].kind !=
             LITRYN_FORWARD_TARGET_TEXT))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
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
        if (!selection.length || !logical_length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r = litryn_forward_range_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                      document_authored(s), first_target, last_target, selection,
                                      (unsigned)action, s->policy.line_ending, bytes, length,
                                      (litryn_forward_limits){10000, 200000, 2000000, 64000000,
                                                              100000, 1000000, 10000, 10000},
                                      &plan, &disposition, &capability, &measured, &unicode);
    }
    else
    {
        r = litryn_forward_target_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                       document_authored(s), proved.target, selection,
                                       (unsigned)action, s->policy.line_ending, bytes, length,
                                       (litryn_forward_limits){10000, 200000, 2000000, 64000000,
                                                               100000, 1000000, 10000, 10000},
                                       &plan, &disposition, &capability, &measured);
        /* Enter over a selection in one Text that its paragraph's whole projection refuses (a
         * \block's body beside a heading, list, table or nested block) is the range planner's,
         * whose projection is windowed: structure a separator parts from it is an opaque
         * neighbour (EDITING_PROFILES "Presentation flow profile"). */
        if (r == LITRYN_OK && action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && selection.length &&
            logical_length && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            plan = NULL;
            litryn_editor_range_measurement unicode;
            r = litryn_forward_range_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                          document_authored(s), first_target, last_target,
                                          selection, (unsigned)action, s->policy.line_ending, bytes,
                                          length,
                                          (litryn_forward_limits){10000, 200000, 2000000, 64000000,
                                                                  100000, 1000000, 10000, 10000},
                                          &plan, &disposition, &capability, &measured, &unicode);
        }
    }
    if (r != LITRYN_OK)
    {
        return s->limited ? LITRYN_ERROR_LIMIT : r;
    }
    if (disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        /* Refused: say so when the range crossed a table cell's edge, or Backspace at a cell's
         * start or Delete at its end would join it to the text beside (the bytes between). */
        size_t from = selection.start, to = selection.start + selection.length;
        const litryn_forward_target *all = targets->targets.data;
        const bool backward = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        const size_t beside = backward ? proved.target - 1 : proved.target + 1;
        litryn_authored_origin text;
        if (!selection.length && (backward || action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
            beside < targets->targets.length &&
            all[beside].authority == all[proved.target].authority &&
            all[beside].kind == LITRYN_FORWARD_TARGET_TEXT &&
            litryn_edit_node_whole(document_authored(s), all[beside].owner, &text) == LITRYN_OK &&
            !text.source_entry)
        {
            from = backward ? text.start + text.length : from;
            to = backward ? to : text.start;
        }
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
    /* A seam the edit would leave inside a grapheme (a combining mark joined to the letter
     * before, two regional indicators made one flag) is refused, the bytes kept. */
    bool seam = true;
    r = displayed_seam(&proved, action, bytes, length, &seam);
    if (r != LITRYN_OK || !seam)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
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
     * second, as Enter does on any empty paragraph. The caret line itself is not one. */
    static const char *const two_paragraphs[] = {"\\blankline{}\n\n\\blankline{}",
                                                 "\\blankline{}\r\n\r\n\\blankline{}",
                                                 "\\blankline{}\r\r\\blankline{}"};
    if (r == LITRYN_OK && edit_count == 1 && action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK &&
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
    if (r == LITRYN_OK)
    {
        r = litryn_live_apply(s, id.epoch, id.revision, edits, edit_count, out);
        if (r == LITRYN_OK && out->committed)
        {
            s->post = post;
        }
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

static litryn_result format_external_style(const litryn_evaluated_snapshot *view,
                                           const litryn_authored_result *authored,
                                           const litryn_forward_target *targets, size_t first,
                                           size_t last, size_t body_start, size_t body_end,
                                           litryn_authored_wrapper_kind kind, bool *external)
{
    const size_t start = targets[first].logical_start;
    const size_t end = targets[last].logical_start + targets[last].logical_length;
    size_t at = 0;
    size_t probes = 0;
    const size_t low = litryn_text_item_search(&view->records, &at, LITRYN_TEXT_ITEM_ENDS_PAST,
                                               start, SIZE_MAX, &probes);
    size_t previous = SIZE_MAX;
    *external = false;
    size_t mapped = 0;
    for (size_t i = low; i < view->item_count; ++i)
    {
        const litryn_text_item item = litryn_evaluated_item_at(view, &at, i);
        if (item.logical_start >= end)
        {
            break;
        }
        for (size_t j = item.first_mapping; j < item.first_mapping + item.mapping_count; ++j)
        {
            size_t context = litryn_text_mapping_at(&view->records, &mapped, j).context;
            if (context == previous)
            {
                continue;
            }
            previous = context;
            /* Each walk is its context chain; a chain longer than the contexts is a cycle. Any
             * selection may be walked (ROADMAP D11). */
            size_t visits = 0;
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
                const bool on = kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                    ? c->values.weight == LITRYN_TYPOGRAPHY_BOLD
                                : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                    ? c->values.style == LITRYN_TYPOGRAPHY_ITALIC
                                    : (c->values.decoration & LITRYN_TYPOGRAPHY_STRIKE) != 0;
                const litryn_typography_provenance property =
                    c->properties[kind == LITRYN_AUTHORED_WRAPPER_STRONG
                                      ? LITRYN_TYPOGRAPHY_FONT_WEIGHT
                                  : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                                      ? LITRYN_TYPOGRAPHY_FONT_STYLE
                                      : LITRYN_TYPOGRAPHY_TEXT_DECORATION];
                if (on)
                {
                    const litryn_typography_contribution fixed =
                        kind == LITRYN_AUTHORED_WRAPPER_STRONG
                            ? LITRYN_TYPOGRAPHY_STRONG_CONTRIBUTION
                        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS
                            ? LITRYN_TYPOGRAPHY_EMPHASIS_CONTRIBUTION
                            : LITRYN_TYPOGRAPHY_STRIKE_CONTRIBUTION;
                    if (property.owner.domain != LITRYN_FLOW_AUTHORED ||
                        property.contribution != fixed)
                    {
                        *external = true;
                        return LITRYN_OK;
                    }
                    litryn_authored_origin origin;
                    litryn_result r = litryn_edit_node_whole(authored, property.supplier, &origin);
                    if (r != LITRYN_OK)
                    {
                        return r;
                    }
                    if (origin.source_entry || origin.start < body_start ||
                        origin.start > body_end || origin.length > body_end - origin.start)
                    {
                        *external = true;
                        return LITRYN_OK;
                    }
                }
                if (c->parent != SIZE_MAX && c->parent >= context)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                context = c->parent;
            }
        }
    }
    return LITRYN_OK;
}

static litryn_result apply_source_plan(litryn_live_session *s, litryn_authored_text_edit_plan *plan,
                                       litryn_live_update *out,
                                       litryn_authored_edit_post_selection *out_post)
{
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    if (count > s->policy.edits || count > SIZE_MAX / sizeof(litryn_source_edit))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector edits = {0};
    litryn_result r = litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                                         _Alignof(litryn_source_edit));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&edits, count);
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
    if (r == LITRYN_OK)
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
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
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
         * have no caret stops. Singleton markers expose just their proved side. */
        if (cell->suppressed || (cell->kind != LITRYN_NATIVE_EDIT_TEXT_CLUSTER &&
                                 (i % 2 != 0) != cell->singleton_right))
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
        if (stop.logical == p->logical_start &&
            (left == SIZE_MAX || source.position < left_position))
        {
            left = i;
            left_position = source.position;
            first = stop.target;
        }
        if (stop.logical == p->logical_start + p->logical_length &&
            (right == SIZE_MAX || source.position > right_position))
        {
            right = i;
            right_position = source.position;
            last = stop.target;
        }
    }
    if (left == SIZE_MAX || right == SIZE_MAX || right_position <= left_position)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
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

static litryn_result paragraph_composition_plan(
    litryn_live_session *s, const litryn_authored_format_range *range, litryn_source_id source_id,
    const litryn_live_composition_change *change, litryn_authored_text_edit_plan **out,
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
        /* `(field:value)` becomes the block's own flat option (amendment 12):
         * `\\block(field:value){`. */
        static const char prefix[] = "\\block";
        memcpy(bytes, prefix, sizeof(prefix) - 1);
        memcpy(bytes + sizeof(prefix) - 1, record, length);
        memcpy(bytes + sizeof(prefix) - 1 + length, "{", 1);
        header.opening = (const unsigned char *)bytes;
        header.opening_length = sizeof(prefix) - 1 + length + 1;
    }
    return litryn_authored_paragraph_header_range_plan(s->allocator, range, &header, out,
                                                       disposition, capability, work);
}

static litryn_result format_selection(litryn_live_session *s, litryn_live_format_selection selected,
                                      litryn_authored_wrapper_kind kind, bool apply,
                                      litryn_authored_edit_wrapper_state state, const char *named,
                                      bool paragraph,
                                      const litryn_live_composition_change *composition,
                                      litryn_live_format_info *out_info,
                                      litryn_live_update *out_update,
                                      litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post || !s->policy.editable || !s->policy.native ||
        !s->state.derived || (paragraph && ((!named && !composition) || !selected.visual)) ||
        kind > LITRYN_AUTHORED_WRAPPER_SUBSCRIPT || kind < LITRYN_AUTHORED_WRAPPER_STRONG ||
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
    bool same_style = false; /* A shared scope's own style: planned, then a no-op. */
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
            const size_t context = proof.view.paragraphs[index].context;
            if (context >= proof.view.context_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t scope_context = proof.view.contexts[context].paragraph_scope;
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
                 * change there refuses. */
                bool shared = false;
                for (size_t i = 0; i < proof.view.paragraph_count && !shared; ++i)
                {
                    const size_t other = proof.view.paragraphs[i].context;
                    if (other >= proof.view.context_count)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    shared =
                        i != index && proof.view.contexts[other].paragraph_scope == scope_context;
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
                    if (!litryn_authored_handle_is_valid(paragraph_style))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
            }
        }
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
            litryn_authored_handle records[LITRYN_PUBLISHING_STYLE_DEPTH];
            size_t count;
            r = graph.outcome == LITRYN_PUBLISHING_READY
                    ? litryn_publishing_named_style(
                          graph.result, s->source, targets->identity.source_id,
                          document_authored(s), named, records, &count, NULL)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_destroy(graph.result);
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
    /* Wrappers and named formats are written in a cell's, an item's or a caption's own text;
     * paragraph styles and composition are not (a cell holds no paragraph box). */
    const litryn_authored_content_scope scope = {.content = authority.content,
                                                 .records = SIZE_MAX,
                                                 .bytes = SIZE_MAX,
                                                 .containers = !paragraph && !composition,
                                                 .realized = litryn_forward_realized(&near)};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plans[2] = {NULL, NULL};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t body_start = 0;
    size_t body_end = 0;
    r = litryn_edit_content_interior(&request, scope, &body_start, &body_end, &work, &capability);
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        r = paragraph ? litryn_authored_paragraph_style_range_create(
                            s->allocator, &request, authority.text[1], scope, paragraph_style,
                            &range, &capability, &work)
                      : litryn_authored_content_format_range_create(s->allocator, &request,
                                                                    authority.text[1], scope,
                                                                    &range, &capability, &work);
        if (r == LITRYN_OK && scope.containers &&
            capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
        {
            /* A caption's text stands in its figure's Paragraph beside the picture, which a whole
             * projection refuses: a window at the selection reads the caption as the text's scope
             * and leaves the picture out, as a deletion's does (authored_profile.c
             * read_profile_shape). Taken only after the whole projection refused. */
            litryn_authored_content_scope windowed = scope;
            windowed.windowed = true;
            windowed.window_start = selection.start;
            windowed.window_end = selection.start + selection.length;
            litryn_authored_edit_measurement again = {0};
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            r = litryn_authored_content_format_range_create(
                s->allocator, &request, authority.text[1], windowed, &range, &capability, &again);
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
    if (!named && !composition && r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_evaluated_snapshot view;
        bool external = false;
        r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
        if (r == LITRYN_OK)
        {
            r = format_external_style(&view, document_authored(s), targets->targets.data, first,
                                      last, body_start, body_end, kind, &external);
        }
        if (external)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
        }
    }
    info.reason = capability;
    litryn_authored_edit_disposition dispositions[2] = {LITRYN_AUTHORED_EDIT_UNSUPPORTED,
                                                        LITRYN_AUTHORED_EDIT_UNSUPPORTED};
    if (r == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        for (unsigned i = (named || composition) ? 1 : 0; r == LITRYN_OK && i < 2; ++i)
        {
            r = composition
                    ? paragraph_composition_plan(s, range, targets->identity.source_id, composition,
                                                 &plans[i], &dispositions[i], &capability, &work)
                : paragraph ? litryn_authored_paragraph_style_range_plan(
                                  s->allocator, range, (const unsigned char *)named, strlen(named),
                                  &plans[i], &dispositions[i], &capability, &work)
                : named     ? litryn_authored_named_style_range_plan(
                                  s->allocator, range, (const unsigned char *)named, strlen(named),
                                  &plans[i], &dispositions[i], &capability, &work)
                            : litryn_authored_format_range_plan(
                                  s->allocator, range, kind, (litryn_authored_edit_wrapper_state)i,
                                  &plans[i], &dispositions[i], &capability, &work);
            if (r == LITRYN_OK && plans[i])
            {
                size_t start;
                size_t length;
                r = litryn_authored_text_edit_plan_footprint(plans[i], &start, &length);
                if (r == LITRYN_OK &&
                    (start < body_start || start > body_end || length > body_end - start))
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
                r = litryn_authored_text_edit_plan_post_selection(plans[state], &restored);
                if (r == LITRYN_OK &&
                    (retained.start < selection.start ||
                     retained.start - selection.start > selection.length ||
                     retained.length > selection.length - (retained.start - selection.start) ||
                     retained.start - selection.start > SIZE_MAX - restored.start))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (r == LITRYN_OK)
                {
                    restored.start += retained.start - selection.start;
                    restored.length = retained.length;
                    restored.start_affinity = retained.start_affinity;
                    restored.end_affinity = retained.end_affinity;
                }
            }
            if (r == LITRYN_OK)
            {
                r = apply_source_plan(s, plans[state], &update, &post);
                if (r == LITRYN_OK && paragraph)
                {
                    post = restored;
                    s->post = restored;
                }
            }
        }
    }
    litryn_authored_format_range_destroy(range);
    litryn_authored_text_edit_plan_destroy(plans[0]);
    litryn_authored_text_edit_plan_destroy(plans[1]);
    if (r == LITRYN_OK)
    {
        *out_info = info;
        *out_update = update;
        *out_post = post;
    }
    return r;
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
    if (!name || !*name || strlen(name) >= LITRYN_PUBLISHING_ID_BYTES)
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
    if (!name || !*name || strlen(name) >= LITRYN_PUBLISHING_ID_BYTES)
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
    return format_selection(s, selected, LITRYN_AUTHORED_WRAPPER_STRONG, true,
                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, NULL, true, &change, info, update,
                            post);
}
