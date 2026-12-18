/* The graph's text chunks a session holds (PUBLISHING "The graph's text chunks"): staged with
 * the preparing publication and held once it is made, and what the authored updates since them
 * replaced, from which the next graph derives its own. */
#include "chunk_driver.h"
#include "live_session_internal.h"

/* Lets go of the chunks a vector of them holds, and of its storage. */
static void chunks_release(litryn_live_session *s, litryn_vector *v)
{
    const litryn_publishing_text_chunks *t = v->data;
    for (size_t i = 0; i < v->length; ++i)
    {
        litryn_driver_sequence_drop(t[i].items);
    }
    litryn_vector_destroy(v);
    litryn_vector_init(v, s->allocator, sizeof(litryn_publishing_text_chunks),
                       _Alignof(litryn_publishing_text_chunks));
}

void litryn_live_text_chunks_drop(litryn_live_session *s)
{
    chunks_release(s, &s->text_chunks);
    chunks_release(s, &s->text_staged);
    s->text_chunks_revision = 0;
    s->text_staged_set = false;
    s->text_splice.valid = false;
}

litryn_result litryn_live_text_chunks_stage(litryn_live_session *s, const litryn_publishing *graph,
                                            litryn_u64 revision, size_t nodes, size_t *made)
{
    chunks_release(s, &s->text_staged);
    s->text_staged_set = true;
    s->text_staged_revision = 0;
    s->text_staged_nodes = nodes;
    size_t count = 0;
    const litryn_publishing_text_chunks *t =
        graph ? litryn_publishing_text_chunks_of(graph, &count) : NULL;
    *made = 0;
    for (size_t i = 0; i < count; ++i)
    {
        *made += t[i].made;
    }
    if (!graph || s->book.authored)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_vector_reserve_exact(&s->text_staged, count);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        litryn_driver_sequence_hold(t[i].items);
        (void)litryn_vector_append(&s->text_staged, &t[i], 1); /* Reserved: it cannot fail. */
    }
    s->text_staged_revision = r == LITRYN_OK ? revision : 0;
    return r;
}

void litryn_live_text_chunks_settle(litryn_live_session *s, bool made)
{
    if (made && s->text_staged_set)
    {
        chunks_release(s, &s->text_chunks);
        const litryn_vector staged = s->text_chunks;
        s->text_chunks = s->text_staged;
        s->text_staged = staged;
        s->text_chunks_revision = s->text_staged_revision;
        s->text_splice = (litryn_live_text_splice){.valid = s->text_chunks_revision != 0,
                                                   .revision = s->text_chunks_revision,
                                                   .floor = s->text_staged_nodes,
                                                   .nodes = s->text_staged_nodes};
    }
    chunks_release(s, &s->text_staged);
    s->text_staged_set = false;
}

void litryn_live_text_splice_follow(litryn_live_session *s, const litryn_authored_result *now,
                                    const litryn_text_transition *t,
                                    const litryn_authored_update_measurement *work, bool alone)
{
    litryn_live_text_splice *g = &s->text_splice;
    const bool splice = work->body_spliced && !work->full_lower_calls && t->count && alone;
    if (!g->valid || g->revision != t->old_revision || !splice ||
        (g->edited && g->story != work->body_story))
    {
        g->valid = false;
        return;
    }
    if (!g->edited)
    {
        *g = (litryn_live_text_splice){.valid = true,
                                       .edited = true,
                                       .story = work->body_story,
                                       .first = work->body_first,
                                       .was = work->body_count,
                                       .count = work->body_made,
                                       .floor = g->floor,
                                       .nodes = g->nodes};
    }
    else
    {
        /* One range holding both: the items before it kept, those after it moved. */
        const size_t first = g->first < work->body_first ? g->first : work->body_first;
        const size_t end = g->first + g->count > work->body_first + work->body_count
                               ? g->first + g->count
                               : work->body_first + work->body_count;
        g->was = end - first - g->count + g->was;
        g->count = end - first - work->body_count + work->body_made;
        g->first = first;
    }
    const size_t nodes = litryn_authored_result_node_count(now);
    g->floor = nodes < g->floor ? nodes : g->floor;
    g->revision = t->new_revision;
}

litryn_publishing_derivation litryn_live_text_derivation(const litryn_live_session *s,
                                                         litryn_u64 revision)
{
    const litryn_live_native_policy *policy = s->policy.native;
    const litryn_live_text_splice *g = &s->text_splice;
    const bool verify = policy->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    if (!s->text_chunks_revision || s->book.authored || !g->valid || g->revision != revision ||
        policy->paragraph_edits_full || policy->publication_reuse == LITRYN_PUBLICATION_REUSE_OFF)
    {
        return (litryn_publishing_derivation){.verify = verify};
    }
    return (litryn_publishing_derivation){.last = s->text_chunks.data,
                                          .last_count = s->text_chunks.length,
                                          .edited = g->edited,
                                          .root_child = g->story,
                                          .item = g->first,
                                          .was = g->was,
                                          .count = g->count,
                                          .moved_from = g->floor,
                                          .moved_to = g->nodes,
                                          .verify = verify};
}
