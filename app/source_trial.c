#include "source_trial.h"

#include "authored_update.h"
#include "preview_policy.h"

litryn_result litryn_source_trial_create(const litryn_live_session *live,
                                         litryn_allocator allocator, const void *bytes,
                                         size_t length, litryn_source_trial *out)
{
    *out = (litryn_source_trial){0};
    litryn_result r = litryn_source_create(allocator, bytes, length, &out->source);
    r = r == LITRYN_OK ? litryn_token_stream_create(allocator, &out->tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(allocator, &out->syntax) : r;
    const litryn_u64 revision = r == LITRYN_OK ? litryn_source_revision(out->source) : 0;
    r = r == LITRYN_OK ? litryn_token_stream_lex(out->tokens, out->source, revision) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_parse(out->syntax, out->source, out->tokens, revision)
                       : r;
    if (r != LITRYN_OK || litryn_syntax_tree_diagnostic_count(out->syntax))
    {
        return r;
    }
    const litryn_source_id id = {LITRYN_SOURCE_TRIAL_ID};
    r = litryn_authored_lower_full(allocator, out->source, out->syntax, id, &out->authored);
    /* A book's trial composes with its other files, as the session does (LANGUAGE §7): the graph
     * of a document with \\include reads the composed result. */
    const char *main = NULL;
    const char *own = NULL;
    litryn_live_book_paths(live, &main, &own);
    litryn_publishing_report composed = {.outcome = LITRYN_PUBLISHING_READY};
    r = r == LITRYN_OK ? litryn_library_book_compose(allocator, out->source, out->syntax, id,
                                                     out->authored, litryn_live_libraries(live),
                                                     main, own, &out->book, &composed)
                       : r;
    out->hint = composed.hint;
    const bool whole = r == LITRYN_OK && composed.outcome == LITRYN_PUBLISHING_READY;
    litryn_publishing_report_destroy(&composed);
    if (!whole)
    {
        return r;
    }
    /* The trial's Lua runs only when the grant covers its own Lua bytes. */
    unsigned char lua[32];
    r = litryn_live_lua_digest(allocator, out->source, out->authored, litryn_live_libraries(live),
                               lua, NULL);
    r = r == LITRYN_OK
            ? litryn_preview_graph(allocator, out->source, id, litryn_source_trial_authored(out),
                                   NULL, litryn_live_libraries(live), litryn_live_trusts(live, lua),
                                   &out->graph)
            : r;
    out->ready = r == LITRYN_OK && out->graph.outcome == LITRYN_PUBLISHING_READY;
    out->hint = r == LITRYN_OK ? out->graph.hint : out->hint;
    return r;
}

const litryn_authored_result *litryn_source_trial_authored(const litryn_source_trial *trial)
{
    return trial->book.authored ? trial->book.authored : trial->authored;
}

void litryn_source_trial_destroy(litryn_source_trial *trial)
{
    litryn_publishing_report_destroy(&trial->graph);
    litryn_library_book_destroy(&trial->book);
    litryn_authored_result_destroy(trial->authored);
    litryn_syntax_tree_destroy(trial->syntax);
    litryn_token_stream_destroy(trial->tokens);
    litryn_source_destroy(trial->source);
    *trial = (litryn_source_trial){0};
}
