#include "live_session.h"
#include "authored_plan.h"
#include "authored_update.h"
#include "edit_general.h"
#include "evaluated_html.h"
#include "font_catalogue.h"
#include "forward_range.h"
#include "live_session_internal.h"
#if LITRYN_NATIVE_RASTER
#include "page_geometry.h"
#endif
#ifdef LITRYN_TEXT_OPTIMIZER
#include "authored_lower.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "resource_digest.h"
#endif
#include "native_timing.h"
#include "preview_policy.h"
#include "syntax_evidence.h"
#include "utf8.h"
#include <stdlib.h>
#include <string.h>

/* A declared face's key in a font set: its file's digest, then its declared weight, width, italic
 * and collection index, so a \font that changes a face of the same file makes a new set. */
#define FACE_KEY 48u

/* A provider of declared faces and the face keys it was made from. */
struct font_set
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
};

/* Nothing the last publication composed is of use to the next: an input it reads beside the source
 * changed, or it did not compose. */
static void flow_drop(litryn_live_session *s)
{
    s->flow_valid = false;
    s->flow_ready = false;
    s->first_pages_revision = 0;
}

static void faces_drop(litryn_live_session *);
static bool questions_edit_kept(const litryn_live_session *, const litryn_authored_result *was,
                                const litryn_authored_result *made,
                                const litryn_authored_update_measurement *);
static bool faces_edit_kept(const litryn_live_session *, litryn_u64 revision,
                            const litryn_source_edit *, size_t count);

static void drop_snapshot(snapshot *p);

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

litryn_result litryn_live_graph_build(litryn_live_session *s, litryn_source_id id,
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
    const size_t x = ((const lua_body *)a)->start;
    const size_t y = ((const lua_body *)b)->start;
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
    if (!authored && r == LITRYN_OK)
    {
        const lua_body file = {0, litryn_source_length(source)};
        r = litryn_vector_append(&bodies, &file, 1);
    }
    for (litryn_authored_handle h = litryn_authored_handle_null();
         r == LITRYN_OK && litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        r = litryn_authored_result_node(authored, h, &info);
        lua_body body = {0};
        lua_body declaration = {0};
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
        s->first_pages_revision = 0; /* Values Lua computes are inputs of every page. */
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
    if (litryn_live_graph_build(s, (litryn_source_id){11103}, &graph) == LITRYN_OK &&
        graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK)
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
        flow_drop(s);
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
    const char *main_path = NULL;
    const char *own_path = NULL;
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
    flow_drop(s);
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
    return litryn_live_graph_build(s, id, out);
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
litryn_result litryn_live_story_current(litryn_live_session *s, size_t story)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    if (!litryn_native_publication_story_retained(s->good.complete, story))
    {
        return LITRYN_OK;
    }
    litryn_publishing_report graph = {0};
    litryn_result r = litryn_live_graph_build(s, (litryn_source_id){11103}, &graph);
    r = r == LITRYN_OK && graph.outcome != LITRYN_PUBLISHING_READY ? LITRYN_ERROR_INVALID_ARGUMENT
                                                                   : r;
    if (r == LITRYN_OK)
    {
        r = litryn_native_publication_story_current(s->good.complete, graph.result, story);
    }
    litryn_publishing_report_destroy(&graph);
    return s->limited ? LITRYN_ERROR_LIMIT : r;
#else
    (void)s;
    (void)story;
    return LITRYN_ERROR_INVALID_ARGUMENT;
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
    s->change.stated = false;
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
    /* Emptied whole, then given its fields: a compound literal of the whole session with fields
     * is built in this frame first (docs/VALIDATION.md "Stack"). */
    *s = (litryn_live_session){0};
    s->typed_page = SIZE_MAX;
    s->caller = allocator;
    s->policy = *policy;
    s->state = (litryn_live_state){.epoch = epoch,
                                   .revision = 1,
                                   .source_length = length,
                                   .live_bytes = sizeof(*s),
                                   .peak_bytes = sizeof(*s)};
    s->allocator = (litryn_allocator){.user = s, .allocate = allocate, .deallocate = release};
    litryn_held_text_init(&s->report_names, s->allocator);
    litryn_vector_init(&s->report_diagnostic, s->allocator, 1, 1);
    litryn_vector_init(&s->change_splices, s->allocator, sizeof(litryn_content_splice),
                       _Alignof(litryn_content_splice));
    litryn_vector_init(&s->text_chunks, s->allocator, sizeof(litryn_publishing_text_chunks),
                       _Alignof(litryn_publishing_text_chunks));
    litryn_vector_init(&s->text_staged, s->allocator, sizeof(litryn_publishing_text_chunks),
                       _Alignof(litryn_publishing_text_chunks));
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

/* A selected placement uses this graph's exact native box and map. Other uses
 * of the same file can have different sizes, fitting and enclosing groups. */
bool litryn_live_image_resolution(const litryn_publishing_view *view, size_t index, uint32_t ppi[2])
{
    if (!view || !ppi || index >= view->image_count)
    {
        return false;
    }
    const litryn_publishing_image *image = view->images + index;
    if (image->node >= view->node_count || image->resource >= view->resource_count)
    {
        return false;
    }
    const litryn_publishing_resource *file = view->resources + image->resource;
    litryn_publishing_image_box box;
    if (!file->pixels[0] || !file->pixels[1] ||
        litryn_publishing_image_materialize(image, file, &box) != LITRYN_OK)
    {
        return false;
    }
    litryn_native_image_resolution(&view->nodes[image->node].world, box.image, file->pixels, ppi);
    return true;
}

/* Replacing a project file can change every use without changing a source byte.
 * A list of the current files cannot use placements from an earlier bank. */
static const litryn_native_scene *dependency_scene(const litryn_live_session *s,
                                                   litryn_u64 revision)
{
    if (!s || s->good.info.revision != revision ||
        s->good.bank != litryn_library_bank_generation(s->libraries))
    {
        return NULL;
    }
    return snapshot_scene(&s->good);
}

litryn_result litryn_live_image_placed(const litryn_live_session *s, litryn_u64 revision,
                                       const unsigned char digest[32], size_t *count,
                                       uint32_t *least)
{
    const litryn_native_scene *scene = dependency_scene(s, revision);
    if (!scene || !digest || !count || !least)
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
    const litryn_native_scene *scene = dependency_scene(s, revision);
    if (!scene || !out)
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
    litryn_vector_destroy(&s->change_splices);
    litryn_live_text_chunks_drop(s);
    litryn_held_text_destroy(&s->book_paths);
    litryn_typesetting_harfbuzz_cache_destroy(s->shaping);
    litryn_publishing_report_destroy(&s->font_graph);
    faces_drop(s);
    litryn_vector_destroy(&s->questions.literals);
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
    litryn_publication_first_pages_release(&s->first_pages);
    litryn_effect_cache_destroy(s->effects);
    litryn_text_layout_reuse_destroy(s->reuse);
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

litryn_stage_work *litryn_live_work(const litryn_live_session *s)
{
    return s && s->policy.native ? s->policy.native->work : NULL;
}

litryn_live_derivation litryn_live_derivation_of(const litryn_live_session *s)
{
    const litryn_live_native_policy *policy = s ? s->policy.native : NULL;
    if (!policy)
    {
        return LITRYN_LIVE_DERIVED;
    }
    return policy->paragraph_edits_full || policy->publication_reuse == LITRYN_PUBLICATION_REUSE_OFF
               ? LITRYN_LIVE_WHOLE
           : policy->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY ? LITRYN_LIVE_VERIFIED
                                                                          : LITRYN_LIVE_DERIVED;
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

/* The problems a revision's own text holds: its syntax diagnostics and the issues its lowering
 * located (a heading inside a formatting command, say). */
static litryn_result source_problems(const litryn_syntax_tree *syntax,
                                     const litryn_authored_result *authored, size_t *out)
{
    size_t count = litryn_syntax_tree_diagnostic_count(syntax);
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        const litryn_result r = litryn_authored_result_node(authored, h, &info);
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
litryn_result litryn_live_planned_source_parses(litryn_live_session *s,
                                                const litryn_source_edit *edits, size_t count,
                                                bool *out_parses)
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
        r = litryn_live_planned_source_parses(s, edits, count, &parses);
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

/* Whether text starts inside a node: a formatting command, a script, or a scope (\block, \heading,
 * \link, \list...). */
static litryn_result holds_text(const litryn_authored_result *authored, litryn_authored_handle node,
                                bool *out)
{
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_node(authored, node, &info);
    *out = r == LITRYN_OK && info.kind >= LITRYN_AUTHORED_EMPHASIS &&
           info.kind <= LITRYN_AUTHORED_SUBSCRIPT;
    if (r == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        r = litryn_authored_result_construct(authored, node, &construct);
        *out = r == LITRYN_OK && litryn_authored_core_scope(construct.core_form);
    }
    return r;
}

/* The outermost command starting at `at` in the document, or with `ending` the one ending there,
 * whose text stands inside it (litryn_authored_edit_post_selection.command_end, command_start): its
 * other edge, or `at` with none. */
static litryn_result command_at(const litryn_authored_result *authored, size_t at, bool ending,
                                size_t *out)
{
    *out = at;
    if (ending && !at)
    {
        return LITRYN_OK;
    }
    const size_t within = at - ending; /* A byte of it. */
    litryn_authored_handle node = litryn_authored_result_root(authored);
    while (litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        litryn_authored_handle holder = litryn_authored_handle_null();
        litryn_result r = litryn_authored_result_node(authored, node, &info);
        for (size_t i = 0; r == LITRYN_OK && i < info.child_count + info.entry_count &&
                           !litryn_authored_handle_is_valid(holder);
             ++i)
        {
            litryn_authored_entry entry = {0};
            r = i < info.child_count
                    ? litryn_authored_result_child(authored, node, i, &entry.target)
                    : litryn_authored_result_entry(authored, node, i - info.child_count, &entry);
            litryn_authored_origin whole;
            litryn_authored_source_entry source;
            /* A node without an extent of its own holds nothing written here. */
            if (r != LITRYN_OK || !litryn_authored_handle_is_valid(entry.target) ||
                litryn_edit_node_whole(authored, entry.target, &whole) != LITRYN_OK ||
                litryn_authored_result_source(authored, whole.source_entry, &source) != LITRYN_OK ||
                source.id.value != 11103 || whole.start > within ||
                within - whole.start >= whole.length)
            {
                continue;
            }
            holder = entry.target;
            const size_t end = whole.start + whole.length;
            bool holds = false;
            r = (ending ? end : whole.start) == at ? holds_text(authored, holder, &holds)
                                                   : LITRYN_OK;
            if (r == LITRYN_OK && holds)
            {
                *out = ending ? whole.start : end;
                return LITRYN_OK;
            }
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        node = holder;
    }
    return LITRYN_OK;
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
                                              .restored_start = start,
                                              .restored_length = end - start,
                                              .space_before = space[0],
                                              .space_after = space[1]};
}

litryn_authored_edit_post_selection litryn_live_post(const litryn_live_session *s)
{
    return s->post;
}

void litryn_live_typed_caret(litryn_live_session *s, litryn_u64 revision, size_t at, size_t page)
{
    s->post =
        (litryn_authored_edit_post_selection){.source_id = {11103},
                                              .revision = revision,
                                              .start = at,
                                              .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
    s->typed_page = page;
}

void litryn_live_restored_place(litryn_live_session *s, litryn_authored_edit_post_selection place)
{
    const litryn_authored_edit_post_selection text = s->post;
    place.source_id = text.source_id;
    place.revision = text.revision;
    place.restored_start = text.restored_start;
    place.restored_length = text.restored_length;
    place.space_before = text.space_before;
    place.space_after = text.space_after;
    place.selected = true;
    s->post = place;
}

void litryn_live_command_begin(litryn_live_session *s)
{
    s->before = (litryn_authored_edit_post_selection){0};
}

litryn_authored_edit_post_selection litryn_live_before(const litryn_live_session *s)
{
    return s->before;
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
        r = litryn_live_planned_source_parses(s, edits, count, &parses);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    return hazard || !parses
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : apply(s, epoch, revision, edits, count, files, file_count, replay, out);
}

/* Where the last change of a transaction ends in its new revision. */
static size_t transition_end(const litryn_text_transition *t)
{
    const litryn_text_change *last = &t->changes[t->count - 1];
    return (size_t)((litryn_i64)(last->old_start + last->old_length) + (litryn_i64)t->new_length -
                    (litryn_i64)t->old_length);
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
    /* What is only tried writes nothing (litryn_live_typed_try). */
    if (s->trying || !out || (count && !edits))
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
            flow_drop(s);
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
        if (count)
        {
            s->edit_end = transition_end(&t);
            s->edit_revision = next;
        }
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
                litryn_live_change_follow(s, &t, &work);
                s->change.stated &= !file_count; /* Another file's text is no story's item. */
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
                /* And the font questions' answers when its items hold none of what they read. */
                if (s->questions.held && s->questions.revision == t.old_revision && !file_count &&
                    questions_edit_kept(s, s->authored, authored, &work))
                {
                    s->questions.revision = t.new_revision;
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
                    s->state.authored_compactions += work.storage.renumbered;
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
                                      size_t length, litryn_live_update *out, bool compact_source,
                                      litryn_form_given given, size_t *call_at)
{
    if (call_at)
    {
        *call_at = SIZE_MAX;
    }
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
        r = litryn_live_graph_build(s, (litryn_source_id){11103}, &graph);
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
    /* A new picture on a paginate's page goes into its text, free beside a line, as a shape
     * drawn there does. */
    const size_t page = r == LITRYN_OK && operation == LITRYN_PUBLISHING_IMAGE_CREATE
                            ? litryn_live_free_page(graph.result, image.page_id)
                            : SIZE_MAX;
    litryn_live_free_place place = {0};
    size_t start = SIZE_MAX;
    if (page != SIZE_MAX)
    {
        r = litryn_live_free_anchor(s, revision, graph.result, page, image.lengths, &place);
        image.lengths[0] = place.x;
        image.lengths[1] = place.y;
    }
    char bytes[8192];
    litryn_publishing_image_plan plan;
    if (r == LITRYN_OK)
    {
        r = page != SIZE_MAX
                ? litryn_publishing_free_image(graph.result, s->source, (litryn_source_id){11103},
                                               revision, &image, &place.spot, bytes, sizeof(bytes),
                                               &plan, given, &start)
                : litryn_publishing_image_edit(graph.result, s->source, (litryn_source_id){11103},
                                               revision, operation, &image, bytes, sizeof(bytes),
                                               &plan, compact_source, given);
    }
    litryn_publishing_report_destroy(&graph);
#if LITRYN_NATIVE_RASTER
    /* Only a newly named file needs supplying. A user may already have put a different
     * file at that exact path. Never bind its bytes to this edit or overwrite them. */
    bool supplied = false;
    if (r == LITRYN_OK && plan.acquired[0])
    {
        const litryn_raster_view file = litryn_raster_image_view(resolved);
        litryn_library_asset present;
        if (litryn_library_bank_asset(s->libraries, plan.acquired, &present))
        {
            if (present.refusal || present.length != file.encoded_bytes ||
                memcmp(present.bytes, file.encoded, file.encoded_bytes))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else
        {
            size_t rows = 0;
            const uint32_t *outline = litryn_publication_outline(resolved, &rows);
            r = litryn_library_bank_supply_image(s->libraries, plan.acquired, file.encoded,
                                                 file.encoded_bytes, outline, rows);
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
        litryn_library_bank_remove_asset(s->libraries, plan.acquired);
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
    if (call_at && r == LITRYN_OK)
    {
        *call_at = start;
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
    report->edge_targets = native_report->edge_targets;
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

/* Whether a node sets maths, or may generate it: maths or an equation, or Lua. */
static litryn_result node_maths(const litryn_authored_result *authored, litryn_authored_handle h,
                                litryn_authored_node_info *info, bool *holds)
{
    MATHS_TRY(litryn_authored_result_node(authored, h, info));
    litryn_authored_construct_info construct = {0};
    if (info->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        MATHS_TRY(litryn_authored_result_construct(authored, h, &construct));
    }
    *holds = info->kind == LITRYN_AUTHORED_MATH || info->kind == LITRYN_AUTHORED_LUA ||
             construct.core_form == LITRYN_AUTHORED_CORE_EQUATION;
    /* Lua may generate maths (`doc.math`, `doc.equation`): a \\command body holding it. */
    for (size_t k = 0; !*holds && k < info->origin_count; ++k)
    {
        litryn_authored_origin origin;
        MATHS_TRY(litryn_authored_result_origin(authored, h, k, &origin));
        *holds = origin.role == LITRYN_AUTHORED_ORIGIN_LUA_BODY;
    }
    return LITRYN_OK;
}

/* Whether the document's own text sets maths: some node of it does (node_maths). */
static litryn_result document_maths(const litryn_authored_result *authored, bool *holds)
{
    *holds = false;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         !*holds && litryn_authored_result_next_node(authored, &h);)
    {
        litryn_authored_node_info info;
        MATHS_TRY(node_maths(authored, h, &info, holds));
    }
    return LITRYN_OK;
}

/* Whether a node of the subtree at `root`, by its entries and children, sets maths (node_maths) or
 * is code (litryn_font_catalogue_code: a `\verb` or `\verbatim` with a body; Lua is maths'
 * already). `stack` is a vector of handles to work in. */
static litryn_result subtree_asks(const litryn_authored_result *authored,
                                  litryn_authored_handle root, litryn_vector *stack, bool *holds)
{
    *holds = false;
    stack->length = 0;
    litryn_result r = litryn_vector_append(stack, &root, 1);
    while (r == LITRYN_OK && stack->length && !*holds)
    {
        const litryn_authored_handle h = ((litryn_authored_handle *)stack->data)[--stack->length];
        litryn_authored_node_info info;
        r = node_maths(authored, h, &info, holds);
        if (r == LITRYN_OK && !*holds && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            info.entry_count)
        {
            litryn_authored_construct_info construct;
            r = litryn_authored_result_construct(authored, h, &construct);
            *holds = r == LITRYN_OK && (construct.core_form == LITRYN_AUTHORED_CORE_CODE ||
                                        construct.core_form == LITRYN_AUTHORED_CORE_LISTING);
        }
        for (size_t i = 0; r == LITRYN_OK && !*holds && i < info.entry_count; ++i)
        {
            litryn_authored_entry entry;
            r = litryn_authored_result_entry(authored, h, i, &entry);
            if (r == LITRYN_OK && litryn_authored_handle_is_valid(entry.target))
            {
                r = litryn_vector_append(stack, &entry.target, 1);
            }
        }
        for (size_t i = 0; r == LITRYN_OK && !*holds && i < info.child_count; ++i)
        {
            litryn_authored_handle child;
            r = litryn_authored_result_child(authored, h, i, &child);
            r = r == LITRYN_OK ? litryn_vector_append(stack, &child, 1) : r;
        }
    }
    return r;
}

/* Whether a library the graph uses holds Lua (its setup or a command's body), as the CLI decides:
 * it may generate maths. */
static bool uses_maths(const litryn_publishing_view *graph)
{
    for (size_t i = 0; i < graph->use_count; ++i)
    {
        const litryn_library_view library = litryn_library_module_view(graph->uses[i].module);
        if (litryn_authored_handle_is_valid(library.setup) ||
            litryn_command_manifest_has_lua(library.manifest))
        {
            return true;
        }
    }
    return false;
}

/* Whether the document sets maths: written in it, or possibly generated by Lua. */
static litryn_result holds_maths(const litryn_live_session *s, const litryn_publishing_view *graph,
                                 bool *holds)
{
    MATHS_TRY(document_maths(document_authored(s), holds));
    *holds = *holds || uses_maths(graph);
    return LITRYN_OK;
}

/* The answers questions_held keeps, of this revision: the held ones when they are this revision's
 * and bank's (an edit since kept them: questions_edit_kept), else read from the whole document
 * and held. A book's composed document is read each time; so is every revision under the full
 * control. Under verify a held answer is read again and must equal it. */
static litryn_result questions_current(litryn_live_session *s)
{
    const litryn_u64 revision = litryn_source_revision(s->source);
    const litryn_u64 bank = s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    const bool kept = s->questions.held && s->questions.revision == revision &&
                      s->questions.bank == bank && !s->book.authored &&
                      !s->policy.native->paragraph_edits_full;
    if (kept && s->policy.native->publication_reuse != LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        return LITRYN_OK;
    }
    const litryn_authored_result *authored = document_authored(s);
    litryn_vector literals = {0};
    bool maths = false;
    bool code = false;
    litryn_result r =
        litryn_font_catalogue_literals(s->allocator, authored, s->source, s->libraries, &literals);
    if (r == LITRYN_OK)
    {
        r = document_maths(authored, &maths);
    }
    if (r == LITRYN_OK && s->policy.document.baseline.code_family)
    {
        r = litryn_font_catalogue_code(authored, s->source, s->libraries, &code);
    }
    /* The verify control: a held answer the whole document does not give refuses the selection. */
    if (r == LITRYN_OK && kept &&
        (maths != s->questions.maths || code != s->questions.code ||
         literals.length != s->questions.literals.length ||
         (literals.length && memcmp(literals.data, s->questions.literals.data, literals.length))))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK || kept)
    {
        litryn_vector_destroy(&literals);
        return r;
    }
    litryn_vector_destroy(&s->questions.literals);
    s->questions = (questions_held){.held = !s->book.authored,
                                    .revision = revision,
                                    .bank = bank,
                                    .maths = maths,
                                    .code = code,
                                    .literals = literals};
    return LITRYN_OK;
}

/* Whether an authored update of the held revision leaves the held answers as they are: splices
 * inside a story's text, in the document's own file, where neither the body items they removed (of
 * `was`) nor those they made (of `made`) hold a literal the answers read or set maths. */
static bool questions_edit_kept(const litryn_live_session *s, const litryn_authored_result *was,
                                const litryn_authored_result *made,
                                const litryn_authored_update_measurement *work)
{
    if (!work->body_spliced || work->full_lower_calls || s->book.authored ||
        s->policy.native->paragraph_edits_full)
    {
        return false;
    }
    const litryn_authored_result *results[2] = {was, made};
    litryn_vector stack;
    bool kept = litryn_vector_init(&stack, s->allocator, sizeof(litryn_authored_handle),
                                   _Alignof(litryn_authored_handle)) == LITRYN_OK;
    for (size_t k = 0; kept && k < 2; ++k)
    {
        litryn_authored_handle content;
        litryn_authored_handle story;
        litryn_authored_node_info info;
        litryn_authored_handle body = litryn_authored_handle_null();
        kept = litryn_authored_result_child(results[k], litryn_authored_result_root(results[k]), 0,
                                            &content) == LITRYN_OK &&
               litryn_authored_result_child(results[k], content, work->body_story, &story) ==
                   LITRYN_OK &&
               litryn_authored_result_node(results[k], story, &info) == LITRYN_OK;
        for (size_t i = 0; kept && i < info.entry_count && !litryn_authored_handle_is_valid(body);
             ++i)
        {
            litryn_authored_entry entry;
            kept = litryn_authored_result_entry(results[k], story, i, &entry) == LITRYN_OK;
            body =
                kept && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ? entry.target : body;
        }
        /* Each span's items: numbered in `made` past the growth of the spans before it. */
        size_t grown = 0;
        for (size_t n = 0; kept && n < work->body_span_count; ++n)
        {
            const litryn_authored_body_span *span = &work->body_spans[n];
            const size_t first = span->first + (k ? grown : 0);
            for (size_t i = 0; kept && i < (k ? span->made : span->count); ++i)
            {
                litryn_authored_handle item;
                bool may = false;
                bool maths = false;
                kept =
                    litryn_authored_handle_is_valid(body) &&
                    litryn_authored_result_child(results[k], body, first + i, &item) == LITRYN_OK &&
                    litryn_font_catalogue_literals_may_hold(results[k], &item, 1, &stack, &may) ==
                        LITRYN_OK &&
                    !may && subtree_asks(results[k], item, &stack, &maths) == LITRYN_OK && !maths;
            }
            grown += span->made - span->count;
        }
    }
    litryn_vector_destroy(&stack);
    return kept;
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
                                        graph->font_count ? graph : NULL,
                                        s->policy.document.baseline.code_family, named, &any);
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
    litryn_result r = questions_current(s);
    r = r == LITRYN_OK
            ? litryn_font_catalogue_lists_from(
                  s->allocator, &s->questions.literals, s->policy.document.baseline.font_family,
                  s->policy.document.baseline.font_family_length, &lists)
            : r;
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
        r = r == LITRYN_OK ? questions_current(s) : r;
        if (r == LITRYN_OK)
        {
            litryn_font_catalogue_named_from(&s->questions.literals, s->questions.code,
                                             graph->font_count ? graph : NULL,
                                             s->policy.document.baseline.code_family, named, &any);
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
        r = questions_current(s);
        holds = r == LITRYN_OK && (s->questions.maths || uses_maths(graph));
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
                                 const litryn_publishing_derivation *from,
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
        const litryn_result r = litryn_preview_graph_deriving(
            s->allocator, s->source, (litryn_source_id){11103}, document_authored(s), &at,
            s->libraries, trusted, NULL, from, out);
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
    return litryn_preview_graph_deriving(s->allocator, s->source, (litryn_source_id){11103},
                                         document_authored(s), NULL, s->libraries, trusted, NULL,
                                         from, out);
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
        unsigned char a[FACE_KEY];
        unsigned char b[FACE_KEY];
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
static litryn_result fonts_select(litryn_live_session *s, bool complete, litryn_u64 revision,
                                  litryn_live_report *report)
{
    s->faces_kept = false;
    litryn_publishing_report_destroy(&s->font_graph);
    s->font_graph = (litryn_publishing_report){0};
    litryn_publishing_report graph = {0};
    bool trusted = false;
    const litryn_u64 files = s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    const litryn_document_change change = litryn_live_change_at(s, revision, files);
    const litryn_publishing_derivation from = litryn_live_text_derivation(s, &change);
    litryn_result r = lua_reached_trusted(s, &trusted);
    r = r == LITRYN_OK ? fonts_graph(s, complete, trusted, &from, &graph) : r;
    if (r == LITRYN_OK && s->policy.native->work)
    {
        litryn_publishing_work_add(s->policy.native->work, &graph);
    }
    const litryn_result staged = litryn_live_text_chunks_stage(
        s, r == LITRYN_OK && graph.outcome == LITRYN_PUBLISHING_READY ? graph.result : NULL,
        revision, &report->text_items_made);
    r = r == LITRYN_OK ? staged : r;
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

#ifdef LITRYN_TEXT_OPTIMIZER
/* Makes the store of what its publications leave at the first preparation with plan reuse:
 * cache-off stays the independent cold route. */
static litryn_result session_stories(litryn_live_session *s)
{
    const size_t bytes = s->policy.native->story_retention_bytes;
    return !s->policy.native->reuse_plans || s->stories
               ? LITRYN_OK
               : litryn_story_store_create(s->allocator,
                                           bytes ? bytes : LITRYN_PUBLICATION_STORAGE_BYTES / 4,
                                           &s->stories);
}
#endif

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
    const size_t listed = litryn_semantic_issue_count(semantics);
    for (size_t i = 0; i < met && report->semantic_issue_count < room; ++i)
    {
        const litryn_semantic_issue *issue = &produced->unknown[i];
        bool indexed = false;
        for (size_t k = 0; k < listed && !indexed; ++k)
        {
            const litryn_semantic_issue held = litryn_semantic_issue_at(semantics, k);
            indexed = held.kind == issue->kind &&
                      held.origin.source_entry == issue->origin.source_entry &&
                      held.origin.start == issue->origin.start;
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
            page = p->mark_frame < view.frame_count
                       ? litryn_publishing_frame_at(view.order, p->mark_frame).page
                       : SIZE_MAX;
        }
        for (size_t k = 0; p->marked && p->mark_frame == SIZE_MAX && k < view.page_count; ++k)
        {
            if (litryn_publishing_page_definition_at(view.order, k)->owner == p->mark_owner &&
                litryn_publishing_page_definition_at(view.order, k)->sequence == SIZE_MAX)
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

/* Advance the change base with what the compile's compositions left only once the entire
 * candidate, including its serialized pieces, can be kept. A retry needs the original splices. */
static void keep_change_base(litryn_live_session *s, litryn_u64 revision, litryn_u64 files,
                             litryn_publication_compile_report *c)
{
    s->change = (litryn_document_change){.stated = true, .since = revision, .revision = revision};
    s->change_files = files;
    litryn_vector_clear(&s->change_splices);
    /* The first pass's pages at this revision: the ones it was given, still, or its own. */
    if (c->first_pages.known || !c->first_pages_held)
    {
        litryn_publication_first_pages_release(&s->first_pages);
        s->first_pages = c->first_pages;
        c->first_pages = (litryn_publication_first_pages){0};
    }
    s->first_pages_revision = s->first_pages.known ? revision : 0;
    litryn_story_store_commit(s->stories, revision);
}

static litryn_result prepare_complete(litryn_live_session *s, litryn_document_request request,
                                      snapshot *p, litryn_live_report *report)
{
    const bool reuse = s->policy.native->reuse_plans;
    if (reuse && !s->effects)
    {
        /* Its pixels are the session's memory as the stories' are, under the same bound. */
        const litryn_result created = litryn_effect_cache_create(
            s->allocator, LITRYN_PUBLICATION_STORAGE_BYTES / 4, &s->effects);
        if (created != LITRYN_OK)
        {
            return created;
        }
    }
    /* The edit's end and the caret's ends (a selection's two, a Find hit's included), whose pages
     * are exact as the viewport's are; the pages between a selection's ends are not (PUBLISHING
     * "Pending pages"). */
    size_t sources[3];
    size_t source_count = 0;
    if (s->change.stated && s->change_splices.length && s->change.revision == request.revision)
    {
        sources[source_count++] = litryn_live_change_end(s);
    }
    else if (s->edit_revision == request.revision)
    {
        sources[source_count++] = s->edit_end;
    }
    if (s->post.revision == request.revision &&
        s->post.source_id.value == request.document.source_id.value)
    {
        sources[source_count++] = s->post.start;
        sources[source_count++] = s->post.start + s->post.length;
    }
    const litryn_u64 files = s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    const litryn_document_change change = litryn_live_change_at(s, request.revision, files);
    if (s->semantic_numbers && change.stated && change.since == s->text_chunks_revision)
    {
        request.document.semantic_last = s->semantic_numbers;
        request.document.semantic_revision = s->text_chunks_revision;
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
        .stories = reuse ? s->stories : NULL,
        .effects = reuse ? s->effects : NULL,
        .pages = (litryn_publication_reuse)s->policy.native->publication_reuse,
        .exact_pages = s->policy.native->exact_pages,
        .exact_set = s->policy.native->exact_set,
        .exact_from = s->policy.native->exact_from,
        .exact_prefix = s->policy.native->exact_prefix,
        .exact_sources = source_count ? sources : NULL,
        .exact_source_count = source_count,
        .asked_from = s->policy.native->asked_from,
        .asked_end = s->policy.native->asked_end,
        .paragraph_edits_full = s->policy.native->paragraph_edits_full,
        .work = s->policy.native->work,
        .ids = &s->record_ids,
        .authored_lineage = s->authored_lineage,
        .change = change,
        .faces_kept = s->faces_kept,
        .queries_elsewhere = s->policy.native->queries_elsewhere,
        .inspection_part_regions = s->policy.native->capture_limits
                                       ? s->policy.native->capture_limits->inspection.part_regions
                                       : 0,
        .libraries = s->libraries,
        .minimum = s->font_graph.result && reuse && !s->font_counted ? &s->font_graph : NULL,
        .counted = s->font_graph.result && s->font_counted ? &s->font_graph : NULL,
        .first_pages = s->first_pages_revision && s->change.stated &&
                               s->change.since == s->first_pages_revision
                           ? &s->first_pages
                           : NULL};
    expected_fields(s, &q);
    litryn_publication_compiled compiled = {0};
    /* The session holds the compile report (about 30 KB): a frame stays within its budget. */
    litryn_publication_compile_report *c = &s->compile_report;
    *c = (litryn_publication_compile_report){0};
    litryn_result r = litryn_publication_compile(s->allocator, &q, &compiled, c);
    report->page_passes = c->page_passes;
    report->page_pass_searches = c->page_pass_searches;
    report->wrap_passes = c->wrap_passes;
    report->first_pages_held = c->first_pages_held;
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
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH && c->graph == LITRYN_PUBLISHING_DEPENDENCY &&
        c->dependency.asset &&
        litryn_publishing_dependency_hold(&s->composed_text, &c->dependency, &missed) ==
            LITRYN_OK &&
        litryn_vector_append(&s->composed_missing, &missed, 1) == LITRYN_OK)
    {
        s->composed_missing_revision = request.revision;
        s->composed_missing_generation =
            s->libraries ? litryn_library_bank_generation(s->libraries) : 0;
    }
    if (c->stage == LITRYN_PUBLICATION_COMPILE_GRAPH)
    {
        if (c->graph != LITRYN_PUBLISHING_READY)
        {
            locate_at(s, report, c->origin);
            locate_own_library(s, report, &c->dependency);
            if (c->graph == LITRYN_PUBLISHING_GEOMETRY)
            {
                graph_geometry_diagnostic(report);
            }
            report->publishing_hint = c->hint;
        }
        litryn_publication_compile_report_release(c);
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
    s->pictures = c->pictures;
    c->pictures = (litryn_publication_pictures){0};
    s->pictures_revision = compiled.graph && s->pictures.count ? request.revision : 0;
    if (compiled.graph)
    {
        const litryn_semantic_index *semantics = litryn_publication_semantics(&compiled);
        const size_t issues = litryn_semantic_issue_count(semantics);
        report->semantic_issue_count = issues < 8 ? issues : 8;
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
            /* The graph warned of authored figures. A generated one belongs to its call. */
            litryn_semantic_cursor figures =
                litryn_semantic_from(semantics, 0, 1u << LITRYN_SEMANTIC_FIGURE);
            const litryn_semantic_entry *figure;
            while (semantics->pictureless && report->warning_count < 16 &&
                   (figure = litryn_semantic_next(&figures)) != NULL)
            {
                if (figure->generated && figure->pictureless)
                {
                    report->warnings[report->warning_count++] = (litryn_publishing_warning){
                        .kind = LITRYN_PUBLISHING_WARNING_NO_PICTURE,
                        .origin = litryn_semantic_origin(semantics, figure)};
                }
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
            const litryn_text_layout_report *laid = &c->produced.total.layout;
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
            if (laid->unsettled_alignment.length && report->warning_count < 16)
            {
                report->warnings[report->warning_count++] = (litryn_publishing_warning){
                    .kind = LITRYN_PUBLISHING_WARNING_ALIGNMENT_UNSETTLED,
                    .origin = laid->unsettled_alignment};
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
        if (c->wraps_unsettled && c->unsettled.length && report->warning_count < 16)
        {
            report->warnings[report->warning_count++] = (litryn_publishing_warning){
                .kind = LITRYN_PUBLISHING_WARNING_WRAP_UNSETTLED, .origin = c->unsettled};
        }
        for (size_t i = 0; i < report->semantic_issue_count; ++i)
        {
            report->semantic_issues[i] = litryn_semantic_issue_at(semantics, i);
        }
        unindexed_unknown(report, &c->produced, semantics);
        /* A page number read of a page that has none, found once references settled. */
        const size_t room = sizeof(report->semantic_issues) / sizeof(report->semantic_issues[0]);
        for (size_t i = 0;
             i < c->unlabelled_count && i < sizeof(c->unlabelled) / sizeof(c->unlabelled[0]) &&
             report->semantic_issue_count < room;
             ++i)
        {
            report->semantic_issues[report->semantic_issue_count++] = c->unlabelled[i];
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
    s->flow_outcome = c->continuing ? c->flow.outcome : LITRYN_NATIVE_FLOW_READY;
    s->flow_failed = c->continuing ? c->flow.failed : SIZE_MAX;
    /* Sized also when only the places of an artwork's text in text, or of objects in text with a
     * wrap, were settled. */
    if (c->continuing || c->sized)
    {
        const litryn_native_flow_report *flow = &c->flow;
        report->flow_outcome = flow->outcome;
        report->flow_failed = flow->failed;
        report->flow_speculation = (unsigned)c->speculation;
        report->flow_speculation_stops = c->speculation_stops;
        report->flow_speculation_failure = c->speculation_failure;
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
        if (c->sized && places > s->flow_capacity)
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
        if (c->sized && flow->grown_count > s->flow_grown_capacity)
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
        if (c->sized && flow->place_count > s->flow_place_capacity)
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
        if (c->sized && flow->anchor_wrap_count > s->flow_wrap_capacity)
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
        if (c->sized && places <= s->flow_capacity && flow->grown_count <= s->flow_grown_capacity &&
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
            s->flow_calls = c->semantic_calls != 0;
        }
        else if (c->sized)
        {
            flow_drop(s);
        }
    }
    else
    {
        flow_drop(s);
    }
    if (c->stage < LITRYN_PUBLICATION_COMPILE_PRODUCE)
    {
        litryn_publication_compile_report_release(c);
        return r;
    }
    litryn_native_publication_report *produced = &c->produced;
    report->stories_evaluated = produced->stories_captured;
    report->stories_retained = produced->stories_retained;
    report->phase = LITRYN_LIVE_EVALUATION;
    const litryn_result held = report_document(s, report, &produced->document);
    r = held != LITRYN_OK ? held : r; /* Its loss is the preparation's failure. */
    if (r == LITRYN_OK || produced->document.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        native_report_copy(s, report, r == LITRYN_OK ? &produced->total : &produced->native);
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
        litryn_native_publication_keep_retained(p->complete, s->policy.native->keep_retained);
        if ((s->post.kind == LITRYN_AUTHORED_EDIT_POST_RESTORED || s->post.selected) &&
            document_authored(s))
        {
            r = command_at(document_authored(s),
                           s->post.restored_start + s->post.restored_length + s->post.space_after,
                           false, &s->post.command_end);
            if (r == LITRYN_OK)
            {
                r = command_at(document_authored(s), s->post.restored_start - s->post.space_before,
                               true, &s->post.command_start);
            }
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_native_publication_serialize(
            p->complete, s->policy.native->update_sections, &change, s->policy.html_bytes, &s->post,
            s->typed_page, &produced->total, s->policy.native->serialization);
        native_report_copy(s, report, &produced->total);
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
        const litryn_section_piece *pieces = NULL;
        size_t piece_count = 0;
        litryn_vector_destroy(&p->pieces);
        p->info.owner = s;
        if (r == LITRYN_OK && s->policy.native->update_sections)
        {
            r = litryn_native_publication_sections(p->complete, &p->info.html, &p->info.segments,
                                                   &p->info.segment_count,
                                                   &p->info.sections_length);
            p->info.html_length = LITRYN_SECTIONS_HEADER;
        }
        else if (r == LITRYN_OK)
        {
            r = litryn_native_publication_html(p->complete, &p->info.html, &p->info.html_length);
            r = r == LITRYN_OK ? litryn_native_publication_pieces(
                                     p->complete, &pieces, &piece_count, &p->info.sections_length)
                               : r;
        }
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
    }
    if (r == LITRYN_OK)
    {
        keep_change_base(s, request.revision, files, c);
        /* Only a publication that is really kept may answer for this revision. */
        litryn_document_semantics_release(s->composed);
        s->composed = litryn_document_semantics_retain(
            litryn_native_publication_semantics_shared(p->complete));
        s->composed_revision = report->revision;
    }
    litryn_publication_compile_report_release(c);
    litryn_publication_compiled_destroy(&compiled);
    return r;
}

static litryn_result prepare_candidate(litryn_live_session *s, litryn_document_request request,
                                       snapshot *p, litryn_live_report *report)
{
    if (!s->policy.editable)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = session_stories(s);
    r = r == LITRYN_OK ? prepare_complete(s, request, p, report) : r;
    if (r != LITRYN_OK)
    {
        litryn_story_store_abandon(s->stories);
    }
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
    s->compile_report = (litryn_publication_compile_report){0};
    litryn_result r = litryn_publication_compile(s->allocator, &q, &compiled, &s->compile_report);
    litryn_publication_compile_report_release(&s->compile_report);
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
    snapshot *p = &s->preparing;
    *p = (snapshot){0};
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
        r = fonts_select(s, !story_id, revision, &report);
    }
    litryn_publishing_report graph = {0};
    size_t story = SIZE_MAX;
    if (r == LITRYN_OK && story_id)
    {
        /* A focused story uses the occurrences of the publication it is read beside;
         * a complete publication resolves its own graph in the shared route. */
        r = litryn_live_graph_build(s, (litryn_source_id){11103}, &graph);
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
    p->bank = s->book_generation;
    if (r == LITRYN_OK && !story_id)
    {
#ifdef LITRYN_TEXT_OPTIMIZER
        r = prepare_candidate(s, request, p, &report);
        locate_document_refusal(s, &report);
        locate_library_refusal(s, &report);
#else
        r = LITRYN_ERROR_INVALID_ARGUMENT;
#endif
        litryn_live_text_chunks_settle(s, r == LITRYN_OK);
        if (r == LITRYN_OK)
        {
            drop_snapshot(&s->candidate);
            s->candidate = *p;
            s->candidate.needs_trust = request.untrusted;
            *p = (snapshot){0};
            report.phase = LITRYN_LIVE_READY;
        }
        litryn_publishing_report_destroy(&graph);
        litryn_publishing_report_destroy(&s->font_graph);
        s->font_graph = (litryn_publishing_report){0};
        drop_snapshot(p);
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
            native.reuse = NULL;
#ifdef LITRYN_TEXT_OPTIMIZER
            /* Set out from what the last focused story's layout left, whose place it takes only
             * once the story is ready. */
            r = session_stories(s);
            if (r == LITRYN_OK && native.reuse_plans)
            {
                r = litryn_story_store_story_plans(
                    s->stories, s->reuse_fonts == native.fonts ? s->reuse : NULL, &native.reuse);
            }
#endif
            if (r == LITRYN_OK)
            {
                r = litryn_native_presentation_create(
                    s->allocator, document, s->source, s->policy.editable ? s->syntax : NULL,
                    s->policy.editable ? document_authored(s) : NULL, report.publication, &native,
                    s->policy.projection, s->policy.html_bytes, &s->post, &p->native,
                    &native_report);
                native_report.edge_targets = p->native.interaction.edge_targets;
            }
            native_report_copy(s, &report, &native_report);
            if (native_report.layout.unavailable_policy)
            {
                locate_at(s, &report,
                          report.document.composition.origins[LITRYN_COMPOSITION_HYPHENATION]);
            }
            if (r == LITRYN_OK)
            {
                const litryn_evaluated_view *view = litryn_render_frame_semantics(p->native.frame);
                litryn_evaluated_snapshot data;
                r = litryn_evaluated_get(view, &data);
                report.projection = data.work;
                p->info = (litryn_live_snapshot){.epoch = epoch,
                                                 .generation = generation,
                                                 .revision = revision,
                                                 .attempt = report.attempt,
                                                 .publication = report.publication,
                                                 .view = view,
                                                 .source = p->native.source->bytes,
                                                 .html = p->native.html.data,
                                                 .source_length = p->native.source->length,
                                                 .html_length = p->native.html.length};
                p->info.interaction = p->native.interaction.geometry;
                p->info.inspection = p->native.inspection;
            }
#ifdef LITRYN_TEXT_OPTIMIZER
            litryn_text_layout_reuse_destroy(r == LITRYN_OK ? s->reuse : native.reuse);
            s->reuse_fonts = r == LITRYN_OK ? native.fonts : s->reuse_fonts;
            s->reuse = r == LITRYN_OK ? native.reuse : s->reuse;
#endif
        }
        if (r == LITRYN_OK)
        {
            drop_snapshot(&s->candidate);
            s->candidate = *p;
            s->candidate.needs_trust = request.untrusted;
            *p = (snapshot){0};
            report.phase = LITRYN_LIVE_READY;
        }
    }
    litryn_live_text_chunks_settle(s, r == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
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
    drop_snapshot(p);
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
    s->good.info.segments = NULL;
    s->good.info.segment_count = 0;
#ifdef LITRYN_TEXT_OPTIMIZER
    if (!s->policy.native || !s->policy.native->keep_retained)
    {
        litryn_native_publication_release_units(s->good.complete);
    }
#endif
}

static litryn_result unit_bytes(snapshot *p, const litryn_section_unit *unit)
{
#ifdef LITRYN_TEXT_OPTIMIZER
    return p->complete && p->info.segment_count
               ? litryn_native_publication_unit_bytes(p->complete, unit)
               : LITRYN_ERROR_INVALID_ARGUMENT;
#else
    (void)p;
    (void)unit;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

litryn_result litryn_live_unit_bytes(litryn_live_session *s, const litryn_section_unit *unit)
{
    return s ? unit_bytes(&s->good, unit) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_snapshot_unit_bytes(const litryn_live_snapshot *snap,
                                              const litryn_section_unit *unit)
{
    litryn_live_session *s = snap ? snap->owner : NULL;
    /* By its publication's id, which no later publication of the session takes again. */
    snapshot *p = !s || !snap->segments || !snap->publication          ? NULL
                  : snap->publication == s->good.info.publication      ? &s->good
                  : snap->publication == s->candidate.info.publication ? &s->candidate
                                                                       : NULL;
    return p ? unit_bytes(p, unit) : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_live_restore_units(litryn_live_session *s)
{
    if (!s)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#ifdef LITRYN_TEXT_OPTIMIZER
    if (s->good.complete && s->good.info.segment_count)
    {
        return litryn_native_publication_restore_units(s->good.complete);
    }
#endif
    return LITRYN_OK;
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
        r = litryn_live_graph_build(s, entry.id, &graph);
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

/* The scene queries and outputs read: the adopted complete `publication` of this revision, its
 * trust settled. Each rebuilds the graph from the current frontend, never from a stale copy. */
static litryn_result output_scene(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                  litryn_u64 publication, const litryn_native_scene **out)
{
    litryn_result r = association(s, epoch, revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    if (!scene || !publication || s->good.info.epoch != epoch ||
        s->good.info.revision != revision || s->good.info.publication != publication ||
        !s->state.derived || s->good.needs_trust)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool untrusted = false;
    r = needs_trust(s, &untrusted);
    if (r != LITRYN_OK || untrusted)
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = scene;
    return LITRYN_OK;
}

static litryn_result proof_query(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                 litryn_u64 publication, litryn_native_preflight *report,
                                 litryn_vector *output, bool pdf, size_t page, size_t cap,
                                 litryn_publication_output *form, bool problems)
{
    const litryn_native_scene *scene = NULL;
    litryn_result r = output_scene(s, epoch, revision, publication, &scene);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (!report || (output && (!cap || (pdf && page != SIZE_MAX))))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->limited = false;
    litryn_authored_source_entry entry;
    litryn_publishing_report graph = {0};
    litryn_native_preflight checked = {0};
    litryn_vector bytes = {0};
    r = litryn_authored_result_source(document_authored(s), 0, &entry);
    if (r == LITRYN_OK)
    {
        r = litryn_live_graph_build(s, entry.id, &graph);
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
        r = litryn_live_graph_build(s, entry.id, &graph);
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

litryn_result litryn_live_reflowable(litryn_live_session *s, litryn_u64 epoch, litryn_u64 revision,
                                     litryn_u64 publication, bool epub, int64_t time,
                                     const char *title, size_t cap, bool problems,
                                     size_t *pictures_as_text, litryn_vector *out)
{
    const litryn_native_scene *scene = NULL;
    litryn_result r = output_scene(s, epoch, revision, publication, &scene);
    if (r != LITRYN_OK || !title || !cap || !pictures_as_text || !out)
    {
        return r != LITRYN_OK ? r : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->limited = false;
    litryn_authored_source_entry entry;
    litryn_publishing_report graph = {0};
    litryn_native_preflight checked = {0};
    litryn_native_html html = {0};
    litryn_vector bytes = {0};
    r = litryn_authored_result_source(document_authored(s), 0, &entry);
    r = r == LITRYN_OK ? litryn_live_graph_build(s, entry.id, &graph) : r;
    if (r == LITRYN_OK)
    {
        r = graph.outcome == LITRYN_PUBLISHING_READY
                ? litryn_publication_reflowable(scene, s->source, document_authored(s),
                                                graph.result, s->allocator, problems, title, cap,
                                                &checked, &html)
                : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report_destroy(&graph);
    litryn_native_preflight_release(&checked);
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, s->allocator, 1, 1) : r;
    if (r == LITRYN_OK)
    {
        r = epub ? litryn_native_html_epub(&html, time, cap, &bytes)
                 : litryn_native_html_zip(&html, cap, &bytes);
    }
    const size_t as_text = html.pictures_as_text;
    litryn_native_html_release(&html);
    r = r == LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&bytes);
        return r;
    }
    *pictures_as_text = as_text;
    *out = bytes;
    return LITRYN_OK;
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

static size_t target_paragraph(const litryn_evaluated_snapshot *view,
                               const litryn_forward_targets *targets, size_t target);

size_t litryn_live_selection_paragraph(const native_selection *proof, size_t target)
{
    return target_paragraph(&proof->view, &proof->owner->edits, target);
}

/* The paragraph of a target's text, SIZE_MAX for none. */
static size_t target_paragraph(const litryn_evaluated_snapshot *view,
                               const litryn_forward_targets *targets, size_t target)
{
    if (target >= litryn_forward_target_count(targets))
    {
        return SIZE_MAX;
    }
    const litryn_forward_target held = litryn_forward_target_at(targets, NULL, target);
    const litryn_forward_target *t = &held;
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
    const size_t i = litryn_text_paragraph_holding(&view->records, t->logical_start, false);
    if (i == SIZE_MAX)
    {
        return SIZE_MAX;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&view->records, i);
    return t->logical_length <= p.logical_length - (t->logical_start - p.logical_start) ? i
                                                                                        : SIZE_MAX;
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
static bool generated_scope(const litryn_typography_context *c, size_t at)
{
    return at && c && c->identity.domain == LITRYN_FLOW_GENERATED &&
           c->paragraph_composition.present;
}

/* The scope enclosing the scope `at`: its parent's, zero for none. */
static size_t scope_round(const litryn_evaluated_snapshot *v, size_t at)
{
    return litryn_evaluated_scope(
        v, litryn_typography_parent(v->contexts, litryn_evaluated_context(v, at), at));
}

/* The paragraph scopes enclosing `context`'s own, the outermost first (LANGUAGE §6 step 4),
 * each its style and own options as typography read them; *out is allocated when *count is
 * nonzero. A scope a script made has its style and its resolved composition (generated_scope) in
 * place of own options. */
static litryn_result enclosing_layers(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                      size_t context, litryn_composition_layer **out, size_t *count)
{
    *out = NULL;
    *count = 0;
    const size_t own = litryn_evaluated_scope(v, context);
    size_t n = 0;
    for (size_t at = own; at && at < v->context_count;)
    {
        const size_t next = scope_round(v, at);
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
    for (size_t at = own; i; at = scope_round(v, at))
    {
        if (at == own)
        {
            continue;
        }
        const litryn_typography_context *c = litryn_evaluated_context(v, at);
        const bool made = generated_scope(c, at);
        layers[--i] = (litryn_composition_layer){
            .style = c->paragraph_style[0] ? c->paragraph_style : NULL,
            .local = made ? litryn_authored_handle_null() : c->local_composition,
            .generated = made ? &c->paragraph_composition : NULL};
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
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t first = litryn_live_selection_paragraph(&proof, proof.first_target);
    const size_t last = litryn_live_selection_paragraph(&proof, proof.last_target);
    if (first > last || last >= proof.view.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_report graph = {0};
    r = litryn_live_graph_build(s, proof.owner->edits.identity.source_id, &graph);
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
        const size_t context = litryn_text_paragraph_get(&proof.view.records, i).context;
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
        const litryn_typography_context *c = litryn_evaluated_context(&proof.view, context);
        const size_t scope = litryn_typography_scope(proof.view.contexts, c, context);
        const litryn_typography_context *scoped = litryn_evaluated_context(&proof.view, scope);
        litryn_flow_budget budget = {.max_visits = 100000, .max_bytes = 1000000};
        litryn_composition_resolution resolved;
        litryn_composition_layer *layers = NULL;
        size_t layer_count = 0;
        r = enclosing_layers(s->allocator, &proof.view, context, &layers, &layer_count);
        /* Text in a scope a script made has no own options: the script's composition is. */
        const litryn_composition_spec *made =
            generated_scope(scoped, scope) ? &scoped->paragraph_composition : NULL;
        const char *own_style = scope && c->paragraph_style[0] ? c->paragraph_style : NULL;
        const litryn_authored_handle own_local =
            scope && !made ? c->local_composition : litryn_authored_handle_null();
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
            chain->heading_level = litryn_text_paragraph_of(&proof.view.records, i)->heading_level;
            if (scope)
            {
                chain->named = c->paragraph_style;
            }
        }
        size_t style = 0;
        for (size_t j = 0; scope && j < view.style_count; ++j)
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
litryn_result litryn_live_written_scope(litryn_live_session *s,
                                        const litryn_evaluated_snapshot *view, size_t *scope)
{
    if (!*scope || *scope >= view->context_count)
    {
        return LITRYN_OK;
    }
    const litryn_typography_context *c = litryn_evaluated_context(view, *scope);
    if (c->identity.domain != LITRYN_FLOW_AUTHORED || !litryn_authored_handle_is_valid(c->owner))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info node;
    const litryn_result r = litryn_authored_result_node(document_authored(s), c->owner, &node);
    const size_t parent = litryn_typography_parent(view->contexts, c, *scope);
    if (r == LITRYN_OK && node.kind == LITRYN_AUTHORED_PARAGRAPH && parent < view->context_count)
    {
        *scope = litryn_evaluated_scope(view, parent);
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
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    const size_t index = litryn_live_selection_paragraph(&proof, proof.first_target);
    if (index != litryn_live_selection_paragraph(&proof, proof.last_target))
    {
        return LITRYN_OK;
    }
    const size_t count = proof.view.context_count;
    const size_t context = index < proof.view.paragraph_count
                               ? litryn_text_paragraph_get(&proof.view.records, index).context
                               : SIZE_MAX;
    if (context >= count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Each scope's parent's scope encloses it, nearer the root (enclosing_layers). */
    size_t next = 0;
    for (size_t at = litryn_evaluated_scope(&proof.view, context), depth = 0; r == LITRYN_OK && at;
         at = next, ++depth)
    {
        const litryn_typography_context *c = litryn_evaluated_context(&proof.view, at);
        next = c && litryn_typography_parent(proof.view.contexts, c, at) < count
                   ? scope_round(&proof.view, at)
                   : SIZE_MAX;
        if (next && next >= at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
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
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* The nearest scope is the paragraph's own unless it holds another paragraph; a bare
         * cell's scope is its row's (format_selection). */
        bool shared = depth != 0 || construct.core_form == LITRYN_AUTHORED_CORE_ROW;
        litryn_text_cursor placed = {0};
        litryn_typography_cursor held = {0};
        for (size_t i = 0; r == LITRYN_OK && !shared && i < proof.view.paragraph_count; ++i)
        {
            const litryn_text_paragraph other =
                litryn_text_paragraph_at(&proof.view.records, &placed, i);
            const litryn_typography_context *of =
                litryn_typography_context_in(proof.view.contexts, &held, other.context);
            shared = i != index && !other.record->list_marker && of &&
                     litryn_typography_scope(proof.view.contexts, of, other.context) == at;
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
    litryn_result r = litryn_live_selection_get(s, id, &proof);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *source = proof.owner->edits.identity.source_id;
    const size_t index = litryn_live_selection_paragraph(&proof, proof.first_target);
    if (index != litryn_live_selection_paragraph(&proof, proof.last_target) ||
        index >= proof.view.paragraph_count)
    {
        return LITRYN_OK;
    }
    const size_t count = proof.view.context_count;
    /* Each context's parent stands nearer the root; the root is its own parent. */
    for (size_t at = litryn_text_paragraph_get(&proof.view.records, index).context, steps = 0;
         at < count && steps < count;
         at = litryn_typography_parent(proof.view.contexts,
                                       litryn_evaluated_context(&proof.view, at), at),
                ++steps)
    {
        const litryn_typography_context *c = litryn_evaluated_context(&proof.view, at);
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
        if (litryn_typography_parent(proof.view.contexts, c, at) == at)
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
           form == LITRYN_AUTHORED_CORE_TABLE || litryn_authored_core_note(form) ||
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
            r = litryn_live_story_current(s, component.story);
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
    const litryn_authored_origin origin = litryn_evaluated_component_origin(&view, id.target);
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
    return litryn_live_reveal_at(s, selected, out_source, out_target, NULL);
}

litryn_result litryn_live_reveal_at(litryn_live_session *s, litryn_live_format_selection selected,
                                    litryn_authored_edit_selection *out_source,
                                    litryn_live_edit_target *out_target, size_t *pending_page)
{
    if (pending_page)
    {
        *pending_page = SIZE_MAX;
    }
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
        bool known = true;
        size_t pending[2] = {SIZE_MAX, SIZE_MAX};
        for (size_t side = 0; side < 2 && known; ++side)
        {
            size_t walked = 0;
            size_t searched = 0;
            r = litryn_live_stop_by_source(s, positions[side], affinities[side], &stops[side],
                                           &pending[side], &matches[side], &known, &walked,
                                           &searched);
            if (s->policy.native->work)
            {
                s->policy.native->work->stage[LITRYN_STAGE_REVEAL].walked += walked;
                s->policy.native->work->stage[LITRYN_STAGE_REVEAL].compared += searched;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        if (known && (pending[0] != SIZE_MAX || pending[1] != SIZE_MAX))
        {
            /* A place on a page left pending holds no stop yet: its page is asked for. */
            if (pending_page)
            {
                *pending_page = pending[0] != SIZE_MAX ? pending[0] : pending[1];
            }
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!known || s->policy.native->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY)
        {
            /* The control, and under verify the oracle: every stop of the publication read. */
            size_t walked[2] = {0, 0};
            size_t walked_stops[2] = {0, 0};
            r = litryn_live_stops_by_walk(s, scene, interaction, &geometry, positions, affinities,
                                          walked, walked_stops);
            if (s->policy.native->work)
            {
                s->policy.native->work->stage[LITRYN_STAGE_REVEAL].walked += geometry.count * 2;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (known)
            {
                if (walked[0] != matches[0] || walked[1] != matches[1] ||
                    (walked[0] == 1 && walked_stops[0] != stops[0]) ||
                    (walked[1] == 1 && walked_stops[1] != stops[1]))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            memcpy(matches, walked, sizeof(matches));
            memcpy(stops, walked_stops, sizeof(stops));
        }
        if (matches[0] != 1 || matches[1] != 1)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_native_edit_cell first;
        litryn_native_edit_reader cells = {.index = interaction};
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
    r = litryn_live_selection_get(s, target, &proof);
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
        litryn_result r = litryn_live_selection_get(s, *target, &proof);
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
        const litryn_forward_target held =
            litryn_forward_target_at(&proof.owner->edits, NULL, proof.first_target);
        const litryn_forward_target *t = &held;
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

litryn_result litryn_live_blank_source(const litryn_live_session *s, size_t at, size_t end,
                                       bool *out)
{
    *out = true;
    for (; *out && at < end; ++at)
    {
        unsigned char byte;
        const litryn_result r = litryn_source_copy(s->source, s->state.revision, at, 1, &byte);
        if (r != LITRYN_OK)
        {
            return r;
        }
        *out = byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n';
    }
    return LITRYN_OK;
}

/* Deleting the last text of a story or a note leaves it empty, but for the free anchors it begins
 * with. The planner's persistent marker keeps a paragraph in other Content; `content` has its own
 * caret line, so it would only persist a caret-only marker. Comments or other authored bytes in it
 * keep the marker. */
static litryn_result empty_story_edit(litryn_live_session *s, const litryn_forward_targets *targets,
                                      litryn_authored_handle content, litryn_source_edit *edit,
                                      litryn_authored_edit_post_selection *post)
{
    /* `\\blankline`, its name ended or not. */
    static const char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const size_t bare = sizeof("\\blankline") - 1;
    if (!targets->story_authored || !edit->delete_length ||
        (edit->insert_length != bare && edit->insert_length != sizeof(marker) - 1) ||
        memcmp(edit->insert, marker, edit->insert_length))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole;
    litryn_result r = litryn_edit_node_whole(document_authored(s), content, &whole);
    if (r == LITRYN_OK && whole.source_entry != 0)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT; /* Another file of the book's story. */
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (whole.length < 2 || edit->start <= whole.start ||
        edit->start + edit->delete_length >= whole.start + whole.length)
    {
        return LITRYN_OK;
    }
    const litryn_authored_text_edit_request request = {.source = s->source,
                                                       .syntax = s->syntax,
                                                       .result = document_authored(s),
                                                       .source_id = targets->identity.source_id,
                                                       .expected_revision = s->state.revision};
    litryn_authored_edit_measurement work = {0};
    const size_t body = whole.start + 1;
    const size_t end = whole.start + whole.length - 1;
    const size_t after = edit->start + edit->delete_length;
    size_t first = body;
    bool before = false;
    bool behind = false;
    r = litryn_authored_free_run(&request, content, edit->start, &first, &work);
    r = r == LITRYN_OK ? litryn_live_blank_source(s, first, edit->start, &before) : r;
    r = r == LITRYN_OK && before ? litryn_live_blank_source(s, after, end, &behind) : r;
    if (r != LITRYN_OK || !behind)
    {
        return r;
    }
    /* Beside the anchors only the text goes, with what stood between it and the last one. */
    *edit = (litryn_source_edit){.start = first,
                                 .delete_length = (first == body ? end : after) - first};
    post->start = first;
    post->length = 0;
    post->start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    return LITRYN_OK;
}

/* What \\verbatim leaves unshown in a payload (LANGUAGE §12, "Verbatim"; text layout reads the
 * same rule in text_itemize.c): the `shared` indentation every line holding more than spaces and
 * tabs begins with, the first such line starting at `first`, and from `tail` (else `n`) a last line
 * of only spaces and tabs, the closer's own, with the line ending before it. */
static void verbatim_unshown(const unsigned char *p, size_t n, size_t *shared, size_t *first,
                             size_t *tail)
{
    size_t common = SIZE_MAX;
    size_t line = 0;
    size_t lead = 0;
    size_t matched = 0;
    size_t line_break = n;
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
 * holding less, or joined to one by a deletion. Bytes outside \\verbatim, or a payload with nothing
 * unshown, are left to the plain literal plan. */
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
    size_t shared;
    size_t first;
    size_t tail;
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
        size_t hidden;
        size_t own;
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
    /* Text typed on a line shorter than the shared indentation (one of only spaces and tabs), or
     * what a deletion joins to one, starts it with the whole indentation, replacing what it held
     * before the caret. */
    size_t hidden;
    const size_t line = verbatim_line(p, n, shared, caret, &hidden);
    const size_t past = *to - body;
    const bool lead =
        hidden < shared &&
        (typed_length ? typed[0] != '\n' : past < n && p[past] != '\n' && p[past] != '\r');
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
                                  const void *bytes, size_t length, const litryn_vector *free,
                                  litryn_live_update *out, bool *taken);

static litryn_result landing_kept(litryn_live_session *s, litryn_live_edit_target id,
                                  const native_selection *proved, const litryn_source_edit *edits,
                                  size_t count, litryn_authored_edit_post_selection *post);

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
    const litryn_forward_target held =
        litryn_forward_target_at(&proved->owner->edits, NULL, proved->target);
    const litryn_forward_target *target = &held;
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
    else if (r == LITRYN_OK &&
             ((action == LITRYN_LIVE_EDIT_DELETE_BACKWARD && from == body) ||
              (action == LITRYN_LIVE_EDIT_DELETE_FORWARD && to == body + body_length)))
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
    bool gone = false;
    const bool breaks =
        action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && to > from && new_length == length;
    if (r == LITRYN_OK && *handled && (!new_length || breaks))
    {
        /* A payload left empty goes with its command, where the general edit takes it; Enter over
         * all of a \\verb's breaks the paragraph there. */
        native_selection emptied = *proved;
        emptied.source.start = from;
        emptied.source.length = to - from;
        r = general_edit(s, id, breaks ? action : LITRYN_LIVE_EDIT_REPLACE_RANGE, &emptied, "", 0,
                         NULL, out, &gone);
    }
    unsigned char *payload = NULL;
    if (r == LITRYN_OK && *handled && !gone)
    {
        r = litryn_allocate(s->allocator, new_length + 1, 1, (void **)&payload);
    }
    if (r == LITRYN_OK && *handled && !gone)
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
        while (!balanced && litryn_literal_closes(payload, new_length, next))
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
            litryn_authored_edit_post_selection post = {
                .source_id = {11103},
                .start = from + (opened - delimiter) + length,
                .start_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                .kind = LITRYN_AUTHORED_EDIT_POST_TEXT};
            if (r == LITRYN_OK)
            {
                r = litryn_live_typed_apply(s, id, proved, text, length, edits, count, &post, out);
            }
            if (joined_closer)
            {
                litryn_deallocate(s->allocator, joined_closer, length + closed, 1);
            }
            if (r == LITRYN_OK && out->committed)
            {
                post.revision = out->revision;
                s->post = post;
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

bool litryn_live_edit_selected(const litryn_live_session *s, litryn_live_edit_target *page,
                               size_t *start, size_t *length)
{
    if (!s || !page || !start || !length || !s->selected_length)
    {
        return false;
    }
    *page = s->selected.epoch ? s->selected : (litryn_live_edit_target){0};
    *start = s->selected_start;
    *length = s->selected_length;
    return true;
}

bool litryn_live_taken(litryn_live_session *s, litryn_u64 revision, size_t at, size_t length,
                       size_t *start, size_t *end)
{
    if (!s || !start || !end)
    {
        return false;
    }
    const bool taken = s->selected_length && !s->selected.epoch &&
                       s->selected.revision == revision && s->state.revision == revision &&
                       s->selected.publication == s->good.info.publication &&
                       s->selected_start == at && s->selected_length == length;
    *start = taken ? s->taken_start : *start;
    *end = taken ? s->taken_end : *end;
    return taken;
}

litryn_live_key_run litryn_live_repeated(const litryn_live_session *s)
{
    return s->run;
}

void litryn_live_key_options(litryn_live_session *s, bool taking, unsigned repeats)
{
    if (s)
    {
        s->taking = taking;
        s->repeats = repeats;
    }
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
    size_t left_start;
    size_t left_end;
    size_t right_start;
    size_t right_end;
    size_t right_paragraph;
    if (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && proved->logical_length)
    {
        size_t p = litryn_live_selection_paragraph(proved, proved->first_target);
        size_t q = litryn_live_selection_paragraph(proved, proved->last_target);
        if (p == SIZE_MAX)
        {
            p = litryn_text_paragraph_holding(&v->records, proved->logical, false);
        }
        if (q == SIZE_MAX)
        {
            q = litryn_text_paragraph_holding(&v->records, proved->logical + proved->logical_length,
                                              true);
        }
        if (p == SIZE_MAX || q == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        left_start = litryn_text_paragraph_get(&v->records, p).logical_start;
        left_end = proved->logical;
        right_start = proved->logical + proved->logical_length;
        const litryn_text_paragraph last = litryn_text_paragraph_get(&v->records, q);
        right_end = last.logical_start + last.logical_length;
        right_paragraph = q;
    }
    else if ((action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ||
              action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
             !proved->logical_length)
    {
        const size_t p = litryn_live_selection_paragraph(proved, proved->target);
        if (p == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        const litryn_text_paragraph at_at = litryn_text_paragraph_get(&v->records, p);
        const litryn_text_paragraph *at = &at_at;
        const bool backward = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD;
        if (backward ? proved->logical != at->logical_start || !p
                     : proved->logical != at->logical_start + at->logical_length ||
                           p + 1 == v->paragraph_count)
        {
            return LITRYN_OK;
        }
        const litryn_text_paragraph beside =
            litryn_text_paragraph_get(&v->records, backward ? p - 1 : p + 1);
        const litryn_text_paragraph *left = backward ? &beside : at;
        const litryn_text_paragraph *right = backward ? at : &beside;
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
    litryn_text_cursor before = {0};
    litryn_text_cursor after = {0};
    const unsigned char *left_text =
        litryn_text_bytes_at(&v->records, &before, left_start, left_end - left_start);
    const unsigned char *right_text =
        litryn_text_bytes_at(&v->records, &after, right_start, right_end - right_start);
    if (!left_text || !right_text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_editor_delete_pass_measurement measured;
    bool valid = true;
    size_t joining = 0;
    litryn_result r = litryn_editor_delete_validate_text_seam(
        left_text, left_end - left_start, bytes, length, right_text, right_end - right_start,
        &valid, &joining, &measured);
    const litryn_text_paragraph q_at = litryn_text_paragraph_get(&v->records, right_paragraph);
    const litryn_text_paragraph *q = &q_at;
    const size_t n = v->identity.source_length;
    size_t first = 0;
    size_t last = 0;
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
        const litryn_forward_target held = litryn_forward_target_at(targets, NULL, local[i]);
        const litryn_forward_target *t = &held;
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
        if (r != LITRYN_OK)
        {
            return r;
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
    r = litryn_live_selection_get(s, moved, &again);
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
        case LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROBLEM:
            return LITRYN_LIVE_EDIT_REFUSAL_PROBLEM;
        default:
            return LITRYN_LIVE_EDIT_REFUSAL_NONE;
    }
}

/* Reading order of two stops of one story: by logical position, story-wide; at one position a
 * text's end comes before the next one's start, and the lines of empty paragraphs, which hold no
 * text between them, come in order. Negative when A comes first. */
static int stop_order(const litryn_native_edit_stop *a, const litryn_native_edit_stop *b)
{
    if (a->logical != b->logical)
    {
        return a->logical < b->logical ? -1 : 1;
    }
    if (a->after != b->after)
    {
        return a->after ? -1 : 1;
    }
    return a->page != b->page   ? (a->page < b->page ? -1 : 1)
           : a->line != b->line ? (a->line < b->line ? -1 : 1)
                                : 0;
}

/* A caret's stop among its story's, in the scene's view or the one story's. */
typedef struct story_stops
{
    const litryn_native_scene *scene;
    const litryn_native_edit *index;
    litryn_native_edit_view view;
    size_t story;
    litryn_native_edit_stop caret;
} story_stops;

static litryn_result stops_at(litryn_live_session *s, litryn_live_edit_target id, story_stops *out)
{
    native_selection proved;
    *out = (story_stops){.scene = snapshot_scene(&s->good)};
    litryn_result r = litryn_live_selection_get(s, id, &proved);
    if (r == LITRYN_OK)
    {
        out->index = proved.owner->interaction.geometry;
    }
    if (r == LITRYN_OK && out->scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(out->scene, &current);
        out->index = current.interaction;
    }
    r = r == LITRYN_OK ? litryn_native_edit_get(out->index, &out->view) : r;
    r = r == LITRYN_OK
            ? litryn_native_edit_stop_get(out->index, out->view.identity, id.anchor, &out->caret)
            : r;
    if (r == LITRYN_OK && out->scene)
    {
        litryn_native_scene_ref ref;
        r = litryn_native_scene_target(out->scene, out->view.identity, out->caret.target, &ref);
        out->story = ref.story;
    }
    return r;
}

/* The story's next stop in document order from `from` on `side` (1 after it, -1 before). */
static bool stop_beside(const story_stops *in, const litryn_native_edit_stop *from, int side,
                        litryn_native_edit_stop *out)
{
    bool found = false;
    for (size_t i = 0; i < in->view.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        litryn_native_scene_ref ref;
        if (litryn_native_edit_stop_get(in->index, in->view.identity, i, &stop) != LITRYN_OK ||
            stop_order(&stop, from) * side <= 0 || (found && stop_order(&stop, out) * side >= 0) ||
            (in->scene && (litryn_native_scene_target(in->scene, in->view.identity, stop.target,
                                                      &ref) != LITRYN_OK ||
                           ref.story != in->story)))
        {
            continue;
        }
        found = true;
        *out = stop;
    }
    return found;
}

/* A repeated key can use a preceding stop only in the same current story. */
bool litryn_live_previous_stop(litryn_live_session *s, litryn_live_edit_target *id,
                               native_selection *selection)
{
    story_stops stops;
    litryn_native_edit_stop previous;
    if (stops_at(s, *id, &stops) != LITRYN_OK || !stop_beside(&stops, &stops.caret, -1, &previous))
    {
        return false;
    }
    id->target = previous.target;
    id->anchor = id->focus = previous.id;
    return litryn_live_selection_get(s, *id, selection) == LITRYN_OK;
}

/* Widens a join's reach on each side to the outermost line ending of the blank bytes there: an
 * object's edge stop stands inside the blank line beside it, and the join takes all of it. Spaces
 * and tabs at either text's edge stay (EDITING "Joins"). */
static litryn_result ends_reach(litryn_live_session *s, size_t *start, size_t *end)
{
    const size_t length = litryn_source_length(s->source);
    unsigned char b = 0;
    for (int side = 0; side < 2; ++side)
    {
        const bool forward = side == 1;
        for (size_t at = forward ? *end : *start; forward ? at < length : at > 0;)
        {
            const litryn_result r =
                litryn_source_copy(s->source, s->state.revision, forward ? at : at - 1, 1, &b);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (b != ' ' && b != '\t' && b != '\n' && b != '\r')
            {
                break;
            }
            at = forward ? at + 1 : at - 1;
            if (b == '\n' || b == '\r')
            {
                *(forward ? end : start) = at;
            }
        }
    }
    return LITRYN_OK;
}

/* A join's reach between two paragraphs holding only blank bytes with a line ending among them,
 * widened to all of them (ends_reach); any other is left as it is. */
static litryn_result separator_reach(litryn_live_session *s, size_t *start, size_t *end)
{
    unsigned char b = 0;
    bool ended = false;
    for (size_t i = *start; i < *end; ++i)
    {
        const litryn_result r = litryn_source_copy(s->source, s->state.revision, i, 1, &b);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (b != ' ' && b != '\t' && b != '\n' && b != '\r')
        {
            return LITRYN_OK;
        }
        ended = ended || b == '\n' || b == '\r';
    }
    return ended ? ends_reach(s, start, end) : LITRYN_OK;
}

/* Backspace or Delete at a caret whose text has no stop beside it (beside an inline object, a
 * field, a note's mark, a paragraph's edge): the range from the caret to the nearest stop before
 * it (after it) in its story's reading order whose range holds source bytes, in whatever text or
 * object that stands. *found is false where there is none. */
static litryn_result adjacent_target(litryn_live_session *s, litryn_live_edit_target id,
                                     bool forward, litryn_live_edit_target *out,
                                     native_selection *ranged, bool *found, bool *widened)
{
    *found = false;
    *widened = false;
    story_stops stops;
    litryn_result r = stops_at(s, id, &stops);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const int side = forward ? 1 : -1;
    litryn_native_edit_stop floor = stops.caret;
    litryn_native_edit_stop here = floor;
    /* Stops at the caret's own position (an object's edge beside it) span no bytes: past them. */
    for (int tries = 0; r == LITRYN_OK && tries < 4; ++tries)
    {
        litryn_native_edit_stop chosen;
        if (!stop_beside(&stops, &floor, side, &chosen))
        {
            return LITRYN_OK;
        }
        *out = id;
        out->anchor = here.id;
        out->target = here.target;
        out->focus = chosen.id;
        r = litryn_live_selection_get(s, *out, ranged);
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
            else if (chosen.target != here.target)
            {
                size_t start = ranged->source.start;
                size_t end = start + ranged->source.length;
                r = separator_reach(s, &start, &end);
                *widened = start != ranged->source.start || end - start != ranged->source.length;
                ranged->source.start = start;
                ranged->source.length = end - start;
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

/* A planned deletion of all the text a paragraph shows, its place left with no line for the caret
 * (text straight after a heading or an object with no blank line between): the last edit writes
 * the empty paragraph there, `\\blankline`, the caret on it. Where the deletion left a body empty,
 * that body is the line (EDITING "Empty blocks"). */
static litryn_result empty_line_left(litryn_live_session *s, const native_selection *proved,
                                     litryn_source_edit *edits, size_t *edit_count,
                                     litryn_authored_edit_post_selection *post)
{
    const size_t count = *edit_count;
    static const char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const litryn_forward_targets *targets = &proved->owner->edits;
    size_t hint = 0;
    const size_t first = proved->first_target;
    const size_t last = proved->last_target;
    const size_t paragraph = target_paragraph(&proved->view, targets, first);
    if (post->kind != LITRYN_AUTHORED_EDIT_POST_TEXT || post->length || paragraph == SIZE_MAX ||
        !proved->logical_length || target_paragraph(&proved->view, targets, last) != paragraph ||
        proved->logical > litryn_forward_target_at(targets, &hint, first).logical_start ||
        proved->logical + proved->logical_length <
            litryn_forward_target_at(targets, &hint, last).logical_start +
                litryn_forward_target_at(targets, &hint, last).logical_length)
    {
        return LITRYN_OK;
    }
    /* A space kept where the text stood, between it and what no longer shows, goes too. */
    static const char space[] = "\\space" LITRYN_EDIT_NAME_END;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t n = edits[i].insert_length;
        if (n && ((n != sizeof(space) - 1 && n != sizeof("\\space") - 1) ||
                  memcmp(edits[i].insert, space, n) != 0))
        {
            return LITRYN_OK;
        }
    }
    /* No other text or object of the paragraph on either side. */
    size_t beside = first;
    while (beside && !litryn_forward_target_at(targets, &hint, beside - 1).logical_length)
    {
        --beside;
    }
    if (beside && target_paragraph(&proved->view, targets, beside - 1) == paragraph)
    {
        return LITRYN_OK;
    }
    beside = last + 1;
    while (beside < litryn_forward_target_count(targets) &&
           !litryn_forward_target_at(targets, &hint, beside).logical_length)
    {
        ++beside;
    }
    if (beside < litryn_forward_target_count(targets) &&
        target_paragraph(&proved->view, targets, beside) == paragraph)
    {
        return LITRYN_OK;
    }
    /* Nor text written with no caret of its own, a problem's bytes. */
    const litryn_text_paragraph shown_at =
        litryn_text_paragraph_get(&proved->view.records, paragraph);
    const litryn_text_paragraph *shown = &shown_at;
    litryn_text_cursor chunk = {0};
    for (size_t i = shown->first_mapping; i < shown->first_mapping + shown->mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&proved->view.records, &chunk, i);
        if (m.role == LITRYN_TEXT_ITEM_TEXT && m.logical_length && m.origin.length &&
            (m.logical_start < proved->logical ||
             m.logical_start + m.logical_length > proved->logical + proved->logical_length))
        {
            return LITRYN_OK;
        }
    }
    const size_t from = edits[0].start;
    litryn_source_edit *end = &edits[count - 1];
    bool among = false;
    litryn_result r = litryn_general_edit_among(s->source, s->state.revision, s->syntax, from,
                                                end->start + end->delete_length, &among);
    if (r != LITRYN_OK || !among)
    {
        return r;
    }
    const size_t after = end->start + end->delete_length;
    const size_t rest = s->state.source_length - after;
    unsigned char next[2] = {0};
    r = litryn_source_copy(s->source, s->state.revision, after, rest < 2 ? rest : 2, next);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The spaces and line endings before the text stay. */
    size_t kept = 0;
    for (size_t i = 0; i == kept && i < count; ++i)
    {
        for (char blank; edits[i].delete_length; ++edits[i].start, --edits[i].delete_length)
        {
            r = litryn_source_copy(s->source, s->state.revision, edits[i].start, 1, &blank);
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (blank != ' ' && blank != '\t' && blank != '\n' && blank != '\r')
            {
                break;
            }
        }
        kept += !edits[i].delete_length && i + 1 < count;
    }
    for (size_t i = kept; i < count; ++i)
    {
        edits[i - kept] = edits[i];
        edits[i - kept].insert_length = 0;
    }
    *edit_count = count - kept;
    end = &edits[*edit_count - 1];
    end->insert = marker;
    end->insert_length = litryn_edit_name_needs_end(rest ? next[0] : -1, rest > 1 ? next[1] : -1)
                             ? sizeof(marker) - 1
                             : sizeof("\\blankline") - 1;
    size_t at = end->start;
    for (size_t i = 0; i + 1 < *edit_count; ++i)
    {
        at -= edits[i].delete_length;
    }
    post->start = at;
    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    return LITRYN_OK;
}

litryn_result litryn_live_edit_range(litryn_live_session *s, const native_selection *proved,
                                     size_t *from, size_t *to, bool *own)
{
    const litryn_forward_targets *targets = &proved->owner->edits;
    size_t hint = 0;
    *own = false;
    const size_t ends[2] = {proved->first_target, proved->last_target};
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_origin text;
        if (ends[i] >= litryn_forward_target_count(targets))
        {
            return LITRYN_OK;
        }
        const litryn_forward_target edge = litryn_forward_target_at(targets, &hint, ends[i]);
        if ((edge.kind != LITRYN_FORWARD_TARGET_TEXT && edge.kind != LITRYN_FORWARD_TARGET_OBJECT &&
             (edge.kind != LITRYN_FORWARD_TARGET_BLANKLINE ||
              proved->first_target == proved->last_target)) ||
            litryn_edit_node_whole(document_authored(s), edge.owner, &text) != LITRYN_OK ||
            text.source_entry)
        {
            return LITRYN_OK;
        }
        /* A range ending at displayed maths' end stop, past the one line ending its line ends
         * with, ends at the maths: its paragraph stays, as after any other object. So does a
         * caret there. */
        const size_t end = text.start + text.length;
        /* An empty line the range ends at goes with the paragraph break before it, as the start of
         * any paragraph joins; the plan writes one again where no text is left. */
        *to = i && edge.kind == LITRYN_FORWARD_TARGET_BLANKLINE ? end : *to;
        unsigned char ending[2] = {0, 0};
        if (i && edge.kind == LITRYN_FORWARD_TARGET_OBJECT && *to > end && *to - end <= 2 &&
            litryn_source_copy(s->source, s->state.revision, end, *to - end, ending) == LITRYN_OK &&
            (*to - end == 1 ? ending[0] == '\n' || ending[0] == '\r'
                            : ending[0] == '\r' && ending[1] == '\n'))
        {
            *from = *from == *to ? end : *from;
            *to = end;
        }
    }
    *own = true;
    return LITRYN_OK;
}

/* The bytes between the caret and the text beside it that Backspace (`backward`) or Delete at its
 * own text's edge joins to: *from and *to, *found false where none stands there. */
static litryn_result joined_texts(litryn_live_session *s, const native_selection *proved,
                                  bool backward, size_t *from, size_t *to, bool *found)
{
    *found = false;
    *from = *to = proved->source.start;
    const litryn_forward_targets *targets = &proved->owner->edits;
    size_t hint = 0;
    const size_t authority = litryn_forward_target_at(targets, &hint, proved->target).authority;
    size_t beside = proved->target;
    litryn_forward_target next;
    /* Past texts showing nothing (the line ending between two blocks). */
    do
    {
        if (backward ? !beside : beside + 1 >= litryn_forward_target_count(targets))
        {
            return LITRYN_OK;
        }
        beside = backward ? beside - 1 : beside + 1;
        next = litryn_forward_target_at(targets, &hint, beside);
    } while (next.kind == LITRYN_FORWARD_TARGET_TEXT && !next.logical_length &&
             next.authority == authority);
    litryn_authored_origin text;
    if (next.authority != authority || next.kind != LITRYN_FORWARD_TARGET_TEXT ||
        litryn_edit_node_whole(document_authored(s), next.owner, &text) != LITRYN_OK ||
        text.source_entry)
    {
        return LITRYN_OK;
    }
    *from = backward ? text.start + text.length : *from;
    *to = backward ? *to : text.start;
    *found = true;
    return LITRYN_OK;
}

/* The general edit (EDITING "The general edit"): a typed edit over a selection, or Backspace or
 * Delete joining a text to the one beside it, that the specialised planners do not take, made by
 * rewriting the affected paragraphs' source and committed when their paragraph-scoped check adds
 * no problem, as one transaction. `free` (litryn_live_free_within; NULL for none) are the objects
 * standing free in the selection that a join keeps. *taken is false when the source holds no form
 * it rewrites (the caller's refusal stands); a check that fails is an internal error, never a named
 * refusal. */
static litryn_result general_edit(litryn_live_session *s, litryn_live_edit_target id,
                                  litryn_live_edit_action action, const native_selection *proved,
                                  const void *bytes, size_t length, const litryn_vector *free,
                                  litryn_live_update *out, bool *taken)
{
    *taken = false;
    size_t from = proved->source.start;
    size_t to = from + proved->source.length;
    const bool deletion =
        action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
    if (deletion && from == to)
    {
        bool found = false;
        litryn_result r =
            joined_texts(s, proved, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, &from, &to, &found);
        /* A call between that is a thing of its own (a figure, a table, a spread, an anchored
         * object, a block) is never taken away by the join: the key holds. */
        bool held = false;
        r = r == LITRYN_OK && from < to
                ? litryn_general_edit_held_call(s->source, s->state.revision, s->syntax, from, to,
                                                NULL, &held)
                : r;
        if (r != LITRYN_OK || !found || held)
        {
            return r;
        }
    }
    else if (deletion || (from == to && action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !length))
    {
        return LITRYN_OK;
    }
    /* Typed text is well-formed UTF-8 without CR or NUL, as every planner's: typing never makes
     * bytes no UTF-8 holds (EDITING "Bytes are authority"). */
    for (size_t at = 0; action == LITRYN_LIVE_EDIT_REPLACE_RANGE && at < length;)
    {
        const unsigned char *typed = bytes;
        const size_t scalar = litryn_utf8_scalar_at(typed + at, length - at);
        if (!scalar || typed[at] == '\r' || !typed[at])
        {
            return LITRYN_OK;
        }
        at += scalar;
    }
    bool own = false;
    litryn_result r = litryn_live_edit_range(s, proved, &from, &to, &own);
    if (r != LITRYN_OK || !own)
    {
        return r;
    }
    if (from > to || (from == to && deletion))
    {
        return LITRYN_OK;
    }
    /* A grapheme the seam joins takes the caret after it (EDITING "Displayed seams"). */
    size_t joined[2];
    r = displayed_seam(proved, action, bytes, length, joined);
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
    const bool split = action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    litryn_vector round = {0};
    if (split && from == to && !free)
    {
        r = litryn_live_free_round(s, proved->owner->edits.identity.source_id, from, &round);
        free = &round;
    }
    r = r == LITRYN_OK ? litryn_general_edit_plan(
                             s->allocator, s->source, s->state.revision, s->syntax, from, to,
                             action == LITRYN_LIVE_EDIT_REPLACE_RANGE ? bytes : NULL,
                             action == LITRYN_LIVE_EDIT_REPLACE_RANGE ? length : 0,
                             split ? LITRYN_GENERAL_EDIT_SPLIT : LITRYN_GENERAL_EDIT_REPLACE, free,
                             s->policy.line_ending, &g)
                       : r;
    litryn_vector_destroy(&round);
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
        litryn_authored_edit_post_selection post = litryn_general_edit_post(g);
        litryn_source_edit *written = NULL;
        r = litryn_allocate(s->allocator, count * sizeof(*written), _Alignof(litryn_source_edit),
                            (void **)&written);
        if (r == LITRYN_OK)
        {
            memcpy(written, edits, count * sizeof(*written));
            size_t writes = count;
            r = action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !length
                    ? empty_line_left(s, proved, written, &writes, &post)
                    : LITRYN_OK;
            r = r == LITRYN_OK && action == LITRYN_LIVE_EDIT_REPLACE_RANGE && !length
                    ? landing_kept(s, id, proved, written, writes, &post)
                    : r;
            r = r == LITRYN_OK
                    ? litryn_live_typed_apply(s, id, proved, bytes,
                                              action == LITRYN_LIVE_EDIT_REPLACE_RANGE ? length : 0,
                                              written, writes, &post, out)
                    : r;
            litryn_deallocate(s->allocator, written, count * sizeof(*written),
                              _Alignof(litryn_source_edit));
        }
        if (r == LITRYN_OK && out->committed)
        {
            s->post = post;
            after_join(joined, edits, count, &s->post);
        }
    }
    litryn_general_edit_destroy(g);
    return r;
}

/* *found, whether the current publication lists an object in text (litryn_live_text_object_at)
 * whose call is written in [at, at + length). */
static litryn_result written_object(litryn_live_session *s, const litryn_native_presentation *owner,
                                    size_t at, size_t length, bool *found)
{
    *found = false;
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    const litryn_native_presentation *child = NULL;
    for (size_t story = 0; scene && litryn_native_scene_child(scene, story, &child) == LITRYN_OK;
         ++story)
    {
        if (child != owner)
        {
            continue;
        }
        for (litryn_live_object_cursor cursor = {0};; ++cursor.index)
        {
            litryn_live_text_object o;
            const litryn_result r =
                litryn_live_text_object_next(s, s->state.revision, story, &cursor, &o);
            if (r == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                break;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (o.at == at && o.length == length)
            {
                if (*found)
                {
                    /* One range cannot choose between two painted instances. */
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                *found = true;
            }
        }
    }
    return LITRYN_OK;
}

/* Backspace or Delete at a caret beside displayed maths or an object standing apart on lines of
 * its own, a line ending between: the first key selects it, committing nothing, and the next takes
 * the selection (EDITING "The general edit"). *taken is false where none stands or where the page
 * cannot show it selected. */
static litryn_result select_apart(litryn_live_session *s, litryn_live_edit_target id, bool backward,
                                  const native_selection *proved, litryn_live_update *out,
                                  bool *taken)
{
    *taken = false;
    size_t start = 0;
    size_t end = 0;
    size_t call_end = 0;
    bool found = false;
    litryn_result r = litryn_general_edit_call_apart(s->source, s->state.revision, s->syntax,
                                                     proved->source.start, !backward, &start, &end,
                                                     &call_end, &found);
    size_t free = 0;
    r = r == LITRYN_OK && found ? litryn_live_free_count(s, proved, start, end, &free) : r;
    if (r != LITRYN_OK || !found || free)
    {
        return r;
    }
    /* Only where the page shows it selected; elsewhere the key goes on as it would. */
    litryn_authored_edit_selection shown;
    litryn_live_edit_target page;
    r = litryn_live_reveal(s,
                           (litryn_live_format_selection){
                               .target = {.epoch = id.epoch, .revision = id.revision},
                               .source = {start, end - start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}},
                           &shown, &page);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* A picture or generated list may have no text stops of its own. The object its
         * call writes is chosen instead, by its bytes, and the next key deletes it as that
         * object (litryn_live_taken). */
        r = written_object(s, proved->owner, start, call_end - start, &found);
        if (r != LITRYN_OK || !found)
        {
            return r;
        }
        page = (litryn_live_edit_target){.revision = id.revision, .publication = id.publication};
        shown = (litryn_authored_edit_selection){.start = start, .length = call_end - start};
    }
    else if (r != LITRYN_OK)
    {
        return r;
    }
    s->selected = page;
    s->selected_start = shown.start;
    s->selected_length = shown.length;
    s->taken_start = backward ? start : proved->source.start;
    s->taken_end = backward ? proved->source.start : call_end;
    *out = (litryn_live_update){.revision = id.revision};
    *taken = true;
    return LITRYN_OK;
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
    size_t hint = 0;
    if (backward ? !proved->target : proved->target + 1 >= litryn_forward_target_count(targets))
    {
        return LITRYN_OK;
    }
    const size_t beside = backward ? proved->target - 1 : proved->target + 1;
    const litryn_forward_target other = litryn_forward_target_at(targets, &hint, beside);
    litryn_authored_origin text;
    if (other.authority != litryn_forward_target_at(targets, &hint, proved->target).authority ||
        (other.kind != LITRYN_FORWARD_TARGET_TEXT && other.kind != LITRYN_FORWARD_TARGET_OBJECT) ||
        litryn_edit_node_whole(document_authored(s), other.owner, &text) != LITRYN_OK ||
        text.source_entry)
    {
        return LITRYN_OK;
    }
    const size_t caret = proved->source.start;
    /* The bytes between the caret and the text or object beside, that object's own too. */
    const bool object = other.kind == LITRYN_FORWARD_TARGET_OBJECT;
    const size_t from = backward ? (object ? text.start : text.start + text.length) : caret;
    const size_t to = backward ? caret : (object ? text.start + text.length : text.start);
    if (from >= to || (backward ? text.start + text.length > caret : text.start < caret))
    {
        return LITRYN_OK;
    }
    size_t start = 0;
    size_t end = 0;
    bool found = false;
    litryn_result r = litryn_general_edit_lone_call(s->source, s->state.revision, s->syntax, from,
                                                    to, &start, &end, &found);
    size_t free = 0;
    r = r == LITRYN_OK && found ? litryn_live_free_count(s, proved, start, end, &free) : r;
    if (r != LITRYN_OK || !found || free)
    {
        return r;
    }
    native_selection range = *proved;
    range.source.start = backward ? start : caret;
    range.source.length = backward ? caret - start : end - caret;
    return general_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, &range, "", 0, NULL, out, taken);
}

/* The caret `id` moved over the objects standing free in its line right beside it on the key's
 * side, which take no room there, to the end or the start of the text beyond them, at the byte *at:
 * *moved, false where none stands beside it. */
static litryn_result past_free(litryn_live_session *s, litryn_live_edit_target *id, bool forward,
                               const native_selection *proved, size_t *at, bool *moved)
{
    *moved = false;
    *at = proved->source.start;
    if (!litryn_live_object_beside(proved, forward))
    {
        return LITRYN_OK;
    }
    story_stops stops;
    litryn_native_edit_stop floor;
    litryn_native_edit_stop chosen;
    litryn_result r = stops_at(s, *id, &stops);
    litryn_live_edit_target here = *id;
    for (floor = stops.caret;
         r == LITRYN_OK && stop_beside(&stops, &floor, forward ? 1 : -1, &chosen); floor = chosen)
    {
        native_selection ranged;
        litryn_live_edit_target range = here;
        range.focus = chosen.id;
        bool passes = false;
        r = litryn_live_selection_get(s, range, &ranged);
        if (r == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            r = LITRYN_OK; /* A stop no range reaches from there: the next. */
            continue;
        }
        r = r == LITRYN_OK && ranged.source.length ? litryn_live_free_alone(s, &ranged, &passes)
                                                   : r;
        /* The text's own end stop beyond the object stands at its edge, no bytes between. */
        if (r != LITRYN_OK || (ranged.source.length && !passes))
        {
            break;
        }
        *moved = *moved || passes;
        *at = !ranged.source.length ? *at
              : forward             ? ranged.source.start + ranged.source.length
                                    : ranged.source.start;
        here.target = chosen.target;
        here.anchor = here.focus = chosen.id;
    }
    *id = *moved ? here : *id;
    return r;
}

/* Enter at its paragraph's end where objects standing free follow the caret in its line: they stay
 * with the text, the new paragraph after them. *taken is false where none follows, or text does. */
static litryn_result enter_past_free(litryn_live_session *s, litryn_live_edit_target id,
                                     const native_selection *proved, litryn_live_update *out,
                                     bool *taken)
{
    *taken = false;
    litryn_live_edit_target beyond = id;
    size_t at = 0;
    bool follow = false;
    litryn_result r = past_free(s, &beyond, true, proved, &at, &follow);
    r = r == LITRYN_OK && follow ? litryn_general_edit_ends_paragraph(s->source, s->state.revision,
                                                                      s->syntax, at, &follow)
                                 : r;
    if (r != LITRYN_OK || !follow)
    {
        return r;
    }
    litryn_vector free = {0};
    r = litryn_live_free_within(s, proved->owner->edits.identity.source_id, proved->source.start,
                                at, &free);
    r = r == LITRYN_OK ? general_edit(s, id, LITRYN_LIVE_EDIT_PARAGRAPH_BREAK, proved, "", 0, &free,
                                      out, taken)
                       : r;
    litryn_vector_destroy(&free);
    return r;
}

/* Backspace or Delete at its text's edge where objects standing free lie between it and the text it
 * joins: they take no room, so the two join as without them, and they stay between the two, on the
 * joined line (EDITING "Objects standing free"). *taken is false where none lie there, and, unless
 * `items`, for Backspace at an item's start, which the item leaves its list by. */
static litryn_result join_past_free(litryn_live_session *s, litryn_live_edit_target id,
                                    bool backward, bool items, const native_selection *proved,
                                    litryn_live_update *out, bool *taken)
{
    *taken = false;
    litryn_authored_origin text;
    const litryn_forward_target own =
        litryn_forward_target_at(&proved->owner->edits, NULL, proved->target);
    if (own.kind != LITRYN_FORWARD_TARGET_TEXT ||
        litryn_edit_node_whole(document_authored(s), own.owner, &text) != LITRYN_OK ||
        text.source_entry)
    {
        return LITRYN_OK;
    }
    const size_t caret = proved->source.start;
    size_t from = 0;
    size_t to = 0;
    bool edge = false;
    bool found = false;
    litryn_result r = litryn_live_blank_source(s, backward ? text.start : caret,
                                               backward ? caret : text.start + text.length, &edge);
    r = r == LITRYN_OK && edge ? joined_texts(s, proved, backward, &from, &to, &found) : r;
    if (r != LITRYN_OK || !found || from >= to)
    {
        return r;
    }
    litryn_vector free = {0};
    r = litryn_live_free_within(s, proved->owner->edits.identity.source_id, from, to, &free);
    bool leaves = false;
    if (r == LITRYN_OK && free.length && backward && !items)
    {
        r = litryn_general_edit_starts_item(s->source, s->state.revision, s->syntax, caret, &free,
                                            &leaves);
    }
    if (r == LITRYN_OK && free.length && !leaves)
    {
        litryn_authored_handle root;
        bool holds = false;
        r = litryn_authored_result_root_content(document_authored(s), &root);
        r = r == LITRYN_OK
                ? litryn_authored_cell_boundary(document_authored(s), root, from, to, &holds)
                : r;
        r = r == LITRYN_OK && !holds
                ? litryn_general_edit_held_call(s->source, s->state.revision, s->syntax, from, to,
                                                &free, &holds)
                : r;
        r = r == LITRYN_OK && !holds ? ends_reach(s, &from, &to) : r;
        for (bool blank = !holds; r == LITRYN_OK && blank && to < s->state.source_length;
             to += blank)
        {
            r = litryn_live_blank_source(s, to, to + 1, &blank);
        }
        if (r == LITRYN_OK && !holds)
        {
            native_selection range = *proved;
            range.source.start = from;
            range.source.length = to - from;
            r = general_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, &range, "", 0, &free, out,
                             taken);
        }
        if (r == LITRYN_OK && !*taken)
        {
            *out = (litryn_live_update){.revision = id.revision};
            *taken = true;
        }
    }
    litryn_vector_destroy(&free);
    return r;
}

/* A stop beside a caret, as the caret an edit leaves there: `taken` where a deletion took its
 * place, which is then the deletion's start; `paragraph` its story's (SIZE_MAX for a gap's). */
typedef struct stop_landing
{
    litryn_authored_edit_post_selection post;
    size_t paragraph;
    bool found, object, taken;
} stop_landing;

/* The stop beside the caret `id` on `side` (-1 before, 1 after) after `edits`: found is false where
 * its story has none. */
static litryn_result landing_at(litryn_live_session *s, litryn_live_edit_target id, int side,
                                const litryn_source_edit *edits, size_t count, stop_landing *out)
{
    *out = (stop_landing){.found = false};
    story_stops stops;
    litryn_native_edit_stop beside;
    litryn_result r = stops_at(s, id, &stops);
    if (r != LITRYN_OK || !stop_beside(&stops, &stops.caret, side, &beside))
    {
        return r;
    }
    id.target = beside.target;
    id.anchor = id.focus = beside.id;
    native_selection landing;
    r = litryn_live_selection_get(s, id, &landing);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_forward_target kept =
        litryn_forward_target_at(&landing.owner->edits, NULL, landing.target);
    const size_t position = landing.source.start;
    size_t start = position;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t end = edits[i].start + edits[i].delete_length;
        if (edits[i].start < position && position < end)
        {
            out->taken = true;
            start -= position - edits[i].start;
        }
        else if (end <= position && (edits[i].start < position || side > 0))
        {
            start = start - edits[i].delete_length + edits[i].insert_length;
        }
    }
    out->found = true;
    out->object = kept.kind == LITRYN_FORWARD_TARGET_OBJECT;
    out->paragraph = litryn_live_selection_paragraph(&landing, landing.target);
    out->post = (litryn_authored_edit_post_selection){
        .source_id = landing.view.identity.source_id,
        .revision = id.revision + 1,
        .start = start,
        .start_affinity = landing.source.start_affinity,
        .end_affinity = landing.source.end_affinity,
        .kind = kept.kind == LITRYN_FORWARD_TARGET_BLANKLINE ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                : kept.kind == LITRYN_FORWARD_TARGET_GAP ||
                        kept.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
                    ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                    : LITRYN_AUTHORED_EDIT_POST_TEXT};
    return LITRYN_OK;
}

/* The caret after `edit`, a deletion taking a paragraph or a block whole, at the stop beside the
 * caret `id` on `side` (-1 before, 1 after): *found is false where its story has none. */
static litryn_result landing_beside(litryn_live_session *s, litryn_live_edit_target id, int side,
                                    const litryn_source_edit *edit,
                                    litryn_authored_edit_post_selection *post, bool *found)
{
    stop_landing beside;
    const litryn_result r = landing_at(s, id, side, edit, 1, &beside);
    *found = r == LITRYN_OK && beside.found;
    *post = *found ? beside.post : *post;
    /* An object's stop past the line ending its line ends with, which the deletion took (displayed
     * maths before a body's end), is at the object's end, where the deletion starts. */
    return r == LITRYN_OK && beside.taken && (!beside.object || side > 0)
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : r;
}

/* The caret after the deletion of the selection `id` by `edits`, whose plan puts it at a place of
 * the source: where the texts it is of are all deleted and nothing beside them reaches that place
 * (a formula, an object or a field with others between, a format's closer), it goes to the stop
 * beside the selection in its own paragraph, the one before it first. */
static litryn_result landing_kept(litryn_live_session *s, litryn_live_edit_target id,
                                  const native_selection *proved, const litryn_source_edit *edits,
                                  size_t count, litryn_authored_edit_post_selection *post)
{
    const litryn_forward_targets *const targets = &proved->owner->edits;
    const litryn_forward_target first =
        litryn_forward_target_at(targets, NULL, proved->first_target);
    const litryn_forward_target last = litryn_forward_target_at(targets, NULL, proved->last_target);
    size_t written = edits[count - 1].start; /* The edits' end. */
    for (size_t i = 0; i < count; ++i)
    {
        written += edits[i].insert_length;
        written -= i + 1 < count ? edits[i].delete_length : 0;
    }
    if (id.anchor == id.focus || post->length || post->kind != LITRYN_AUTHORED_EDIT_POST_TEXT ||
        post->start > written || /* Past a comment's lines, at the text after them. */
        proved->logical > first.logical_start ||
        proved->logical + proved->logical_length < last.logical_start + last.logical_length)
    {
        return LITRYN_OK;
    }
    story_stops stops;
    litryn_native_edit_stop ends[2];
    litryn_result r = stops_at(s, id, &stops);
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        r = litryn_native_edit_stop_get(stops.index, stops.view.identity, i ? id.focus : id.anchor,
                                        &ends[i]);
    }
    const size_t paragraphs[2] = {litryn_live_selection_paragraph(proved, proved->first_target),
                                  litryn_live_selection_paragraph(proved, proved->last_target)};
    const size_t forward = r == LITRYN_OK && stop_order(&ends[0], &ends[1]) < 0 ? 0u : 1u;
    stop_landing beside[2] = {{.found = false}, {.found = false}};
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        const litryn_native_edit_stop *const end = &ends[i ? 1 - forward : forward];
        id.target = end->target;
        id.anchor = id.focus = end->id;
        r = landing_at(s, id, i ? 1 : -1, edits, count, &beside[i]);
        beside[i].found =
            beside[i].found && paragraphs[i] != SIZE_MAX && beside[i].paragraph == paragraphs[i];
    }
    const bool reached = (beside[0].found && beside[0].post.start == post->start) ||
                         (beside[1].found && beside[1].post.start == post->start);
    if (r == LITRYN_OK && !reached && (beside[0].found || beside[1].found))
    {
        *post = beside[beside[0].found ? 0 : 1].post;
    }
    if (r == LITRYN_OK && beside[0].found && !beside[1].found)
    {
        /* An object left alone in its paragraph ends past the line ending after it. */
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    return r;
}

/* Backspace or Delete in an empty heading, `\\block` or `\\quote`: the empty paragraph goes, as in
 * Word, the caret at the end of the text before it or the start of the text after it. *taken is
 * false for any other empty body; at its story's first (last) place the key does nothing. */
static litryn_result empty_block_delete(litryn_live_session *s, litryn_live_edit_target id,
                                        bool backward, const native_selection *proved,
                                        litryn_live_update *out, bool *taken)
{
    *taken = false;
    const litryn_forward_targets *targets = &proved->owner->edits;
    if (litryn_forward_target_at(targets, NULL, proved->target).kind !=
        LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        return LITRYN_OK;
    }
    litryn_general_empty_block block;
    litryn_result r = litryn_general_edit_empty_block(s->source, s->state.revision, s->syntax,
                                                      proved->source.start, &block);
    if (r != LITRYN_OK || !block.paragraph)
    {
        return r;
    }
    *taken = true;
    *out = (litryn_live_update){.revision = id.revision};
    static const char *const blank_lines[] = {"\n\n", "\r\n\r\n", "\r\r"};
    const char *line = blank_lines[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
    const litryn_source_edit edit = {.start = block.start,
                                     .delete_length = block.end - block.start,
                                     .insert = line,
                                     .insert_length = block.separate ? strlen(line) : 0};
    litryn_authored_edit_post_selection post;
    bool found = false;
    r = landing_beside(s, id, backward ? -1 : 1, &edit, &post, &found);
    if (r != LITRYN_OK || !found)
    {
        return r;
    }
    r = litryn_live_apply(s, id.epoch, id.revision, &edit, 1, out);
    if (r == LITRYN_OK && out->committed)
    {
        s->post = post;
    }
    return r;
}

/* The selection `id`, proved as `proved`, made a caret at its later end in Source; *found false
 * where neither of its stops stands there. */
static litryn_result selection_end(litryn_live_session *s, litryn_live_edit_target *id,
                                   native_selection *proved, bool *found)
{
    const size_t end = proved->source.start + proved->source.length;
    const size_t ends[2] = {id->focus, id->anchor};
    *found = false;
    story_stops stops;
    litryn_result r = stops_at(s, *id, &stops);
    for (size_t i = 0; r == LITRYN_OK && i < 2 && !*found; ++i)
    {
        /* A caret is its stop's own text's (a range's end past a mark stands in the next one). */
        litryn_live_edit_target caret = *id;
        litryn_native_edit_stop stop;
        native_selection at;
        r = litryn_native_edit_stop_get(stops.index, stops.view.identity, ends[i], &stop);
        caret.anchor = caret.focus = ends[i];
        caret.target = stop.target;
        r = r == LITRYN_OK ? litryn_live_selection_get(s, caret, &at) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (at.source.start == end)
        {
            *found = true;
            *id = caret;
            *proved = at;
        }
    }
    return r;
}

/* Applies `edits` with the deletion `first`, which ends at or before them, as one edit, `post`
 * moved by it. */
static litryn_result apply_emptied(litryn_live_session *s, litryn_live_edit_target id,
                                   const litryn_source_edit *first, const litryn_source_edit *edits,
                                   size_t count, litryn_authored_edit_post_selection *post,
                                   litryn_live_update *out)
{
    if (count >= s->policy.edits || count > SIZE_MAX / sizeof(*edits) - 1 ||
        edits[0].start < first->start + first->delete_length || post->start < first->delete_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t size = (count + 1) * sizeof(*edits);
    litryn_source_edit *all = NULL;
    litryn_result r =
        litryn_allocate(s->allocator, size, _Alignof(litryn_source_edit), (void **)&all);
    if (r != LITRYN_OK)
    {
        return r;
    }
    all[0] = *first;
    memcpy(all + 1, edits, count * sizeof(*edits));
    r = litryn_live_apply(s, id.epoch, id.revision, all, count + 1, out);
    litryn_deallocate(s->allocator, all, size, _Alignof(litryn_source_edit));
    post->start -= first->delete_length;
    return r;
}

/* The range of Backspace or Delete, from its caret to the stop beside it in its text: the host
 * sends it with a key pressed, not with one held or pressed before the page has caught up. At a
 * text's edge, and before objects standing free alone, which a key passes (EDITING "Objects
 * standing free"), `id` is the caret. */
static litryn_result key_range(litryn_live_session *s, litryn_live_edit_target *id, bool forward,
                               native_selection *proved)
{
    litryn_live_edit_target caret = *id;
    caret.focus = id->anchor;
    litryn_result r = LITRYN_OK;
    if (id->anchor == id->focus)
    {
        story_stops stops;
        litryn_native_edit_hit beside = {0};
        r = stops_at(s, *id, &stops);
        r = r == LITRYN_OK ? litryn_native_edit_adjacent(stops.index, stops.view.identity,
                                                         id->anchor, forward, &beside)
                           : r;
        if (r != LITRYN_OK || beside.outcome != LITRYN_NATIVE_EDIT_CARET)
        {
            return r;
        }
        id->focus = beside.stop.id;
        r = litryn_live_selection_get(s, *id, proved);
    }
    bool passes = false;
    r = r == LITRYN_OK ? litryn_live_free_alone(s, proved, &passes) : r;
    if (r == LITRYN_OK && passes)
    {
        *id = caret;
        r = litryn_live_selection_get(s, caret, proved);
    }
    return r;
}

static litryn_result edit_at(litryn_live_session *s, litryn_live_edit_target id,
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
    /* The call the last key selected, which this key takes over exactly that selection. */
    const size_t selected_start = s->selected_start;
    const size_t selected_length = s->selected_length;
    const unsigned repeats = s->repeats;
    s->repeats = 0;
    const bool taking = s->taking;
    s->taking = false;
    const bool keep = s->keep_style;
    s->keep_style = false;
    native_selection proved;
    litryn_result r = litryn_live_selection_get(s, id, &proved);
    const bool key =
        action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD;
    r = r == LITRYN_OK && key && !taking
            ? key_range(s, &id, action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &proved)
            : r;
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (key && id.anchor != id.focus)
    {
        /* A stop stands only at a grapheme boundary (a grapheme's pieces are joined cells), so the
         * key deletes whole graphemes as its range's deletion (EDITING "Unicode boundaries"). */
        action = LITRYN_LIVE_EDIT_REPLACE_RANGE;
        bytes = "";
    }
    if (taking)
    {
        const litryn_live_edit_target chosen = s->selected;
        if (!selected_length || id.anchor == id.focus || action != LITRYN_LIVE_EDIT_REPLACE_RANGE ||
            length || id.epoch != chosen.epoch || id.generation != chosen.generation ||
            id.revision != chosen.revision || id.attempt != chosen.attempt ||
            id.publication != chosen.publication || id.evaluation != chosen.evaluation ||
            id.resources != chosen.resources || id.target != chosen.target ||
            id.anchor != chosen.anchor || id.focus != chosen.focus ||
            proved.source.start != selected_start || proved.source.length != selected_length)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        /* The key after one that selected a call standing apart takes it, as a key beside it
         * took it before (call_beside): with the spacing up to the caret's text, which moves to
         * its place (EDITING "The general edit"). */
        native_selection range = proved;
        range.source.start = s->taken_start;
        range.source.length = s->taken_end - s->taken_start;
        range.logical_length = 0;
        bool taken = false;
        r = general_edit(s, id, action, &range, "", 0, NULL, out, &taken);
        if (r != LITRYN_OK || !taken)
        {
            return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        }
        s->selected_length = 0;
        ++s->state.edit_operations;
        *work = (litryn_authored_edit_measurement){0};
        return LITRYN_OK;
    }
    s->selected_length = 0;
    r = edit_representatives(s, &id, &action, &bytes, &length, &proved);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        /* Enter in a table's cell writes a line break, `\newline`, as one typed there: a bare
         * cell holds no blank line, and a cell's paragraphs are written in Source (LANGUAGE
         * "Tables"). An Enter from a cell's text to another's stays a range's, and refuses.
         * The body of a command that `takes: inline` holds no second paragraph either. */
        litryn_authored_handle root;
        bool same = false;
        r = litryn_authored_result_root_content(document_authored(s), &root);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_same_cell(document_authored(s), root, proved.source.start,
                                          proved.source.start + proved.source.length, &same);
        }
        r = r == LITRYN_OK && !same ? litryn_live_inline_body(s, proved.source.start, &same) : r;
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
    if ((action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
        id.anchor == id.focus)
    {
        bool emptied = false;
        r = empty_block_delete(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, &proved, out,
                               &emptied);
        if (r != LITRYN_OK || emptied)
        {
            if (r == LITRYN_OK)
            {
                ++s->state.edit_operations;
                *work = (litryn_authored_edit_measurement){0};
            }
            return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
        }
        bool moved = false;
        size_t beyond = 0;
        r = past_free(s, &id, action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &proved, &beyond, &moved);
        if (r != LITRYN_OK || moved)
        {
            return r == LITRYN_OK ? edit_at(s, id, action, bytes, length, out, work) : r;
        }
        bool joined = false;
        r = join_past_free(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, false, &proved, out,
                           &joined);
        if (r != LITRYN_OK || joined)
        {
            if (r == LITRYN_OK)
            {
                ++s->state.edit_operations;
                *work = (litryn_authored_edit_measurement){0};
            }
            return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
        }
        bool selected = false;
        r = select_apart(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, &proved, out,
                         &selected);
        if (r != LITRYN_OK || selected)
        {
            *work = (litryn_authored_edit_measurement){0};
            return r;
        }
    }
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && !proved.source.length)
    {
        bool broken = false;
        r = enter_past_free(s, id, &proved, out, &broken);
        if (r != LITRYN_OK || broken)
        {
            if (r == LITRYN_OK)
            {
                ++s->state.edit_operations;
                *work = (litryn_authored_edit_measurement){0};
            }
            return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
        }
    }
    /* Enter over all the text of a heading, a caption or an item: the text goes, and Enter is the
     * one at its end (EDITING "Enter in a heading or a list item"). */
    litryn_general_enter_over over = {0};
    size_t refused_start = proved.source.start;
    size_t refused_length = proved.source.length;
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        r = litryn_general_edit_enter_over(s->source, s->state.revision, s->syntax,
                                           proved.source.start,
                                           proved.source.start + proved.source.length, &over);
        if (r == LITRYN_OK && over.whole)
        {
            r = selection_end(s, &id, &proved, &over.whole);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    const litryn_source_edit emptied = {.start = over.start,
                                        .delete_length = over.whole ? over.end - over.start : 0};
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
        return edit_at(s, caret, action, bytes, length, out, work);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement measured;
    s->limited = false;
    /* The plan rechecks the publication's current targets. Its syntax
     * and source can span the whole document even for a one-key edit.
     * Apply the same allowances as capture to both planners. */
    const litryn_forward_limits limits = litryn_native_capture_default_limits().targets;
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
                return edit_at(s, caret, action, bytes, length, out, work);
            }
            *out = (litryn_live_update){.revision = id.revision};
            ++s->state.edit_operations;
            *work = (litryn_authored_edit_measurement){0};
            return LITRYN_OK;
        }
        if (logical_length)
        {
            r = litryn_forward_range_plan(
                s->allocator, targets, semantic, s->source, s->syntax, document_authored(s),
                first_target, last_target, selection, (unsigned)action, s->policy.line_ending,
                bytes, length, limits, &plan, &disposition, &capability, &measured, &unicode);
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
        r = litryn_forward_target_plan(s->allocator, targets, semantic, s->source, s->syntax,
                                       document_authored(s), proved.target, selection,
                                       (unsigned)action, s->policy.line_ending, bytes, length,
                                       limits, &plan, &disposition, &capability, &measured);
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
            r = litryn_forward_range_plan(
                s->allocator, targets, semantic, s->source, s->syntax, document_authored(s),
                first_target, last_target, selection, (unsigned)action, s->policy.line_ending,
                bytes, length, limits, &plan, &disposition, &capability, &measured, &unicode);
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
            r = join_past_free(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, true, &proved,
                               out, &taken);
            r = r == LITRYN_OK && !taken
                    ? call_beside(s, id, action == LITRYN_LIVE_EDIT_DELETE_BACKWARD, &proved, out,
                                  &taken)
                    : r;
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
             * whole, and a paragraph's edge joins; a table cell's edge holds, and so does a call
             * holding text of its own between (a spread, a figure, a table), never taken away. */
            litryn_live_edit_target reach;
            native_selection ranged;
            bool widened = false;
            r = adjacent_target(s, id, action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &reach, &ranged,
                                &taken, &widened);
            litryn_authored_handle root;
            bool crosses = false;
            if (r == LITRYN_OK && taken)
            {
                const size_t start = ranged.source.start;
                const size_t end = start + ranged.source.length;
                r = litryn_authored_result_root_content(document_authored(s), &root);
                r = r == LITRYN_OK ? litryn_authored_cell_boundary(document_authored(s), root,
                                                                   start, end, &crosses)
                                   : r;
                r = r == LITRYN_OK && !crosses
                        ? litryn_general_edit_held_call(s->source, s->state.revision, s->syntax,
                                                        start, end, NULL, &crosses)
                        : r;
                /* An object standing free in it is no text of the key's to take. */
                size_t free = 0;
                r = r == LITRYN_OK && !crosses
                        ? litryn_live_free_count(s, &ranged, start, end, &free)
                        : r;
                crosses = crosses || free;
            }
            if (r != LITRYN_OK)
            {
                return r;
            }
            if (taken && !crosses && widened)
            {
                /* The whole blank line between the paragraphs, which no stop bounds: the general
                 * edit's, as a range. */
                taken = false;
                r = general_edit(s, id, LITRYN_LIVE_EDIT_REPLACE_RANGE, &ranged, "", 0, NULL, out,
                                 &taken);
                if (r != LITRYN_OK || taken)
                {
                    if (r == LITRYN_OK)
                    {
                        ++s->state.edit_operations;
                        *work = (litryn_authored_edit_measurement){0};
                    }
                    return r != LITRYN_OK && s->limited ? LITRYN_ERROR_LIMIT : r;
                }
            }
            if (taken && !crosses)
            {
                return edit_at(s, reach, LITRYN_LIVE_EDIT_REPLACE_RANGE, "", 0, out, work);
            }
            taken = false;
        }
        r = over.whole ? LITRYN_OK
                       : general_edit(s, id, action, &proved, bytes, length, NULL, out, &taken);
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
        const size_t from = selection.start;
        const size_t to = selection.start + selection.length;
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
            s->refusal =
                over.caption ? LITRYN_LIVE_EDIT_REFUSAL_CAPTION : capability_refusal(capability);
            s->refusal_start = refused_start;
            s->refusal_length = refused_length;
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_cursor chunk = {0};
    const unsigned char *shown = litryn_text_bytes_at(&view.records, &chunk, logical, length);
    /* Visible no-op preserves intentional source spelling, including escapes
     * and collapsed spaces. Permission and payload were validated above. */
    if ((!proved.cross_target && action == LITRYN_LIVE_EDIT_REPLACE_RANGE &&
         length == logical_length && (!length || (shown && !memcmp(bytes, shown, length)))) ||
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
    size_t edit_count = litryn_authored_text_edit_plan_edit_count(plan);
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
    if (r == LITRYN_OK && !length && action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        r = landing_kept(s, id, &proved, edits, edit_count, &post);
    }
    if (r == LITRYN_OK && edit_count == 1)
    {
        const litryn_forward_target held = litryn_forward_target_at(targets, NULL, proved.target);
        const litryn_forward_target *edited = &held;
        r = empty_story_edit(s, targets, edited->scoped ? edited->scope : targets->story_content,
                             edits, &post);
    }
    if (r == LITRYN_OK && !length && action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        native_selection taken = proved;
        bool whole = selection.length != 0;
        litryn_authored_origin text;
        const litryn_forward_target held = litryn_forward_target_at(targets, NULL, proved.target);
        const litryn_forward_target *t = &held;
        if (!whole && t->kind == LITRYN_FORWARD_TARGET_TEXT &&
            litryn_edit_node_whole(document_authored(s), t->owner, &text) == LITRYN_OK &&
            edits[0].start <= text.start &&
            edits[edit_count - 1].start + edits[edit_count - 1].delete_length >=
                text.start + text.length)
        {
            /* A key that took its Text's last character: the range it deleted. */
            litryn_live_edit_target reach;
            bool widened = false;
            r = adjacent_target(s, id, action == LITRYN_LIVE_EDIT_DELETE_FORWARD, &reach, &taken,
                                &whole, &widened);
        }
        if (r == LITRYN_OK && whole)
        {
            r = empty_line_left(s, &taken, edits, &edit_count, &post);
        }
    }
    if (r == LITRYN_OK && edit_count == 1 && !edits[0].insert_length && id.anchor == id.focus &&
        (action == LITRYN_LIVE_EDIT_DELETE_BACKWARD || action == LITRYN_LIVE_EDIT_DELETE_FORWARD) &&
        litryn_forward_target_at(targets, NULL, proved.target).kind ==
            LITRYN_FORWARD_TARGET_BLANKLINE)
    {
        /* An empty paragraph goes: the caret to the stop the key goes towards, else the one on the
         * other side, whatever stands between (a break, a table, a figure). */
        const int side = action == LITRYN_LIVE_EDIT_DELETE_BACKWARD ? -1 : 1;
        litryn_authored_edit_post_selection beside;
        bool found = false;
        r = landing_beside(s, id, side, edits, &beside, &found);
        if (r == LITRYN_OK && !found)
        {
            r = landing_beside(s, id, -side, edits, &beside, &found);
        }
        post = found ? beside : post;
    }
    litryn_live_key_storage storage;
    if (r == LITRYN_OK && edit_count == 1 && action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK)
    {
        r = litryn_live_story_break(s, &proved, selection.start, edits, &post, &storage);
    }
    if (r == LITRYN_OK && repeats && repeats <= LITRYN_LIVE_MAX_REPEATS && edit_count == 1 &&
        !emptied.delete_length && id.anchor == id.focus && !taking)
    {
        litryn_live_extend_key(s, id, &proved, action, repeats, edits, &post, &storage);
    }
    /* Typing at once where a deletion took formatting away writes it again around the text; a
     * deletion that takes it away keeps it for that (EDITING "Inside fixed formatting"). */
    unsigned char *styled = NULL;
    size_t styled_size = 0;
    const bool typed_kept = r == LITRYN_OK && edit_count == 1 &&
                            action == LITRYN_LIVE_EDIT_REPLACE_RANGE && length && !selection.length;
    if (typed_kept)
    {
        r = litryn_live_kept_write(s, keep, id.revision, edits, &post, &styled, &styled_size);
    }
    /* Written at an empty text's caret, not beside the command it is the text of (Enter in an empty
     * heading). */
    unsigned char *first = NULL;
    size_t first_size = 0;
    if (r == LITRYN_OK && edit_count == 1 && edits->start == selection.start &&
        litryn_forward_target_at(&proved.owner->edits, NULL, proved.target).kind ==
            LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        const size_t written = edits->insert_length;
        size_t lead;
        r = litryn_live_first_text(s, true, edits, &post, &first, &first_size, &lead);
        if (first && (s->kept_written[0] || s->kept_written[1]))
        {
            s->kept_written[0] += lead;
            s->kept_written[1] += first_size - lead - written;
        }
    }
    const bool deleting =
        r == LITRYN_OK && edit_count == 1 && !length && action != LITRYN_LIVE_EDIT_PARAGRAPH_BREAK;
    if (deleting)
    {
        r = litryn_live_kept_record(s, selection, edits);
    }
    if (r == LITRYN_OK)
    {
        r = emptied.delete_length ? apply_emptied(s, id, &emptied, edits, edit_count, &post, out)
                                  : litryn_live_typed_apply(s, id, &proved, bytes, length, edits,
                                                            edit_count, &post, out);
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
    if (first)
    {
        litryn_deallocate(s->allocator, first, first_size, 1);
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

/* Whether the target's caret stands on its line after something there, not at the line's start: a
 * Delete that leaves the next line's text at the caret then keeps it on this line (EDITING
 * "Keyboard navigation"). */
static bool caret_upstream(litryn_live_session *s, litryn_live_edit_target id)
{
    native_selection proved;
    litryn_native_scene_view current;
    if (litryn_live_selection_get(s, id, &proved) != LITRYN_OK)
    {
        return false;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    if (scene && litryn_native_scene_get(scene, &current) != LITRYN_OK)
    {
        return false;
    }
    const litryn_native_edit *geometry =
        scene ? current.interaction : proved.owner->interaction.geometry;
    litryn_native_edit_cell own;
    if (litryn_native_edit_read_cell(geometry, id.anchor / 2, &own) != LITRYN_OK)
    {
        return false;
    }
    if (id.anchor % 2)
    {
        return true;
    }
    /* The cells of a line stand together, in order: the one before, past those showing nothing. */
    litryn_native_edit_cell before;
    for (size_t cell = id.anchor / 2; cell-- > 0;)
    {
        if (litryn_native_edit_read_cell(geometry, cell, &before) != LITRYN_OK ||
            before.line != own.line)
        {
            break;
        }
        if (!before.suppressed)
        {
            return true;
        }
    }
    return false;
}

litryn_result litryn_live_edit(litryn_live_session *s, litryn_live_edit_target id,
                               litryn_live_edit_action action, const void *bytes, size_t length,
                               litryn_live_update *out, litryn_authored_edit_measurement *work)
{
    const bool upstream =
        s && out && action == LITRYN_LIVE_EDIT_DELETE_FORWARD && caret_upstream(s, id);
    /* Only a successful selection replaces the saved target and spans. A refused edit may
     * have cleared the length, which alone marks whether there is a saved selection. */
    const size_t selected = s ? s->selected_length : 0;
    if (s)
    {
        s->run = (litryn_live_key_run){0};
    }
    const litryn_result r = edit_at(s, id, action, bytes, length, out, work);
    if (s && r != LITRYN_OK)
    {
        s->selected_length = selected;
        s->repeats = 0;
        s->run = (litryn_live_key_run){0};
        s->taking = false;
    }
    litryn_live_typing_formats(s, false, NULL, 0, false);
    if (r == LITRYN_OK && upstream && out->committed && !s->post.length)
    {
        s->post.upstream = true;
    }
    const bool broke = action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK ||
                       (action == LITRYN_LIVE_EDIT_REPLACE_RANGE && length &&
                        ((const char *)bytes)[length - 1] == '\n');
    if (r == LITRYN_OK && broke && out->committed && !s->post.length &&
        s->post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT)
    {
        /* Past a line break the caret stands before the text it moved down, whose call may start
         * after the one that ends with the break. */
        s->post.start_affinity = s->post.end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    return r;
}
