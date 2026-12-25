/* The session stages text and numbering chunks together (PUBLISHING "The graph's text chunks").
 * Only a successful publication replaces the inputs to the next graph. */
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
    litryn_driver_sequence_drop(s->page_chunks);
    litryn_driver_sequence_drop(s->page_staged);
    s->page_chunks = s->page_staged = NULL;
    litryn_semantic_numbers_drop(s->semantic_numbers);
    litryn_semantic_numbers_drop(s->semantic_staged);
    s->semantic_numbers = s->semantic_staged = NULL;
    s->text_chunks_revision = 0;
    s->text_staged_set = false;
}

litryn_result litryn_live_text_chunks_stage(litryn_live_session *s, const litryn_publishing *graph,
                                            litryn_u64 revision, size_t *made)
{
    chunks_release(s, &s->text_staged);
    litryn_driver_sequence_drop(s->page_staged);
    s->page_staged = NULL;
    litryn_semantic_numbers_drop(s->semantic_staged);
    s->semantic_staged = NULL;
    s->text_staged_set = true;
    s->text_staged_revision = 0;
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
    if (r == LITRYN_OK)
    {
        s->page_staged = litryn_publishing_page_chunks_of(graph);
        litryn_driver_sequence_hold(s->page_staged);
        s->semantic_staged = litryn_publishing_semantics(graph)->numbers;
        litryn_semantic_numbers_hold(s->semantic_staged);
        s->text_staged_revision = revision;
    }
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
        litryn_driver_sequence_drop(s->page_chunks);
        s->page_chunks = s->page_staged;
        s->page_staged = NULL;
        litryn_semantic_numbers_drop(s->semantic_numbers);
        s->semantic_numbers = s->semantic_staged;
        s->semantic_staged = NULL;
        s->text_chunks_revision = s->text_staged_revision;
    }
    chunks_release(s, &s->text_staged);
    litryn_driver_sequence_drop(s->page_staged);
    s->page_staged = NULL;
    litryn_semantic_numbers_drop(s->semantic_staged);
    s->semantic_staged = NULL;
    s->text_staged_set = false;
}

litryn_publishing_derivation litryn_live_text_derivation(const litryn_live_session *s,
                                                         const litryn_document_change *change)
{
    const litryn_live_native_policy *policy = s->policy.native;
    const bool verify = policy->publication_reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    if (!s->text_chunks_revision || s->book.authored || !change->stated ||
        change->since != s->text_chunks_revision || policy->paragraph_edits_full ||
        policy->publication_reuse == LITRYN_PUBLICATION_REUSE_OFF)
    {
        return (litryn_publishing_derivation){.verify = verify};
    }
    return (litryn_publishing_derivation){.pages = s->page_chunks,
                                          .semantics = s->semantic_numbers,
                                          .last = s->text_chunks.data,
                                          .last_count = s->text_chunks.length,
                                          .root_child = change->root_child,
                                          .splices = change->splices,
                                          .splice_count = change->splice_count,
                                          .verify = verify};
}
