/* The session's graph, which reads its results of Lua-valued calls. */
#include "live_session_internal.h"
#include "preview_policy.h"
#include "resource_digest.h"
#include <string.h>

void litryn_live_results_drop(litryn_live_session *s)
{
    litryn_publishing_lua_values_destroy(s->results);
    s->results = NULL;
}

/* The libraries a graph used, by qualifier, path and bytes: a value kept for `house.round` is
 * the value of the file `house` named when it was run. */
litryn_result litryn_live_uses_digest(litryn_allocator allocator, const litryn_publishing *graph,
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

/* The graph with its Lua-valued calls (litryn_preview_graph_composing), reading the values kept
 * from earlier builds of the same Lua declarations (s->results), a fresh table each time where the
 * policy keeps none. A kept table is checked after the build: when the libraries it used differ
 * from those its values were run with, or the build refused, the graph is built again with a fresh
 * table, so a kept value never decides what a cold build would not. */
litryn_result litryn_live_graph_with_results(litryn_live_session *s, bool trusted,
                                             const litryn_publishing_occurrences *occurrences,
                                             const litryn_publishing_pictures *pictures,
                                             const litryn_publishing_derivation *from,
                                             litryn_publishing_report *out)
{
    if (s->results &&
        (!trusted || s->policy.lua_results_uncached || memcmp(s->results_key, s->lua_declared, 32)))
    {
        litryn_live_results_drop(s);
    }
    for (;;)
    {
        litryn_result r = LITRYN_OK;
        if (trusted && !s->results)
        {
            r = litryn_publishing_lua_values_create(s->allocator, &s->results);
            memcpy(s->results_key, s->lua_declared, 32);
        }
        const size_t kept = litryn_publishing_lua_values_count(s->results);
        litryn_publishing_report report = {0};
        r = r == LITRYN_OK
                ? litryn_preview_graph_composing(s->allocator, s->source, (litryn_source_id){11103},
                                                 document_authored(s), occurrences, s->libraries,
                                                 &s->book, trusted, s->results, pictures, from,
                                                 &report)
                : r;
        s->state.lua_runs += litryn_publishing_lua_values_count(s->results) - kept;
        unsigned char uses[32] = {0};
        if (r == LITRYN_OK && report.result && s->results)
        {
            r = litryn_live_uses_digest(s->allocator, report.result, uses);
        }
        if (r == LITRYN_OK && kept &&
            (!report.result || memcmp(uses, s->results_uses, sizeof(uses))))
        {
            litryn_live_results_drop(s);
            litryn_publishing_report_destroy(&report);
            continue;
        }
        if (r == LITRYN_OK)
        {
            memcpy(s->results_uses, uses, sizeof(uses));
            *out = report;
        }
        else
        {
            litryn_publishing_report_destroy(&report);
        }
        return r;
    }
}

const litryn_publishing *litryn_live_graph(const litryn_live_session *s)
{
    return s && s->graph_revision == s->state.revision ? s->graph : NULL;
}
