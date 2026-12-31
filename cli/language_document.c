#include "language_document.h"
#include "planned_revision.h"

/* Lets go of all but the text. */
static void forget(litryn_language_document *d)
{
    litryn_line_index_destroy(&d->lines);
    litryn_authored_sidecar_destroy(d->sidecar);
    litryn_authored_result_destroy(d->authored);
    litryn_syntax_tree_destroy(d->syntax);
    litryn_token_stream_destroy(d->tokens);
    d->sidecar = NULL;
    d->authored = NULL;
    d->syntax = NULL;
    d->tokens = NULL;
}

/* Reads the text whole. */
static litryn_result read_whole(litryn_language_document *d)
{
    forget(d);
    const litryn_u64 revision = litryn_source_revision(d->source);
    litryn_result r = litryn_line_index_create(d->allocator, d->source, &d->lines);
    r = r == LITRYN_OK ? litryn_token_stream_create(d->allocator, &d->tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(d->allocator, &d->syntax) : r;
    r = r == LITRYN_OK ? litryn_token_stream_lex(d->tokens, d->source, revision) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_parse(d->syntax, d->source, d->tokens, revision) : r;
    r = r == LITRYN_OK ? litryn_authored_update_initialize(d->allocator, d->source, d->syntax,
                                                           LITRYN_LANGUAGE_SOURCE, &d->authored,
                                                           &d->sidecar, NULL)
                       : r;
    if (r != LITRYN_OK)
    {
        forget(d);
    }
    return r;
}

/* Reads what the last edit touched. */
static litryn_result read_edited(litryn_language_document *d)
{
    const litryn_revision now = {
        d->source, LITRYN_LANGUAGE_SOURCE, d->tokens, d->syntax, d->authored, d->sidecar};
    litryn_authored_result *authored = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement work = {0};
    litryn_result r = litryn_line_index_update(&d->lines, d->source, &d->edited);
    r = r == LITRYN_OK
            ? litryn_revision_update(&now, &d->edited, &authored, &sidecar, &work, &d->reread)
            : r;
    if (r == LITRYN_OK)
    {
        litryn_authored_sidecar_destroy(d->sidecar);
        litryn_authored_result_destroy(d->authored);
        d->authored = authored;
        d->sidecar = sidecar;
    }
    return r;
}

litryn_result litryn_language_document_open(litryn_allocator allocator, const void *bytes,
                                            size_t length, litryn_language_document *out)
{
    litryn_language_document d = {.allocator = allocator};
    litryn_result r = litryn_vector_init(&d.changes, allocator, sizeof(litryn_text_change),
                                         _Alignof(litryn_text_change));
    r = r == LITRYN_OK ? litryn_vector_init(&d.reread, allocator, sizeof(litryn_edit_range),
                                            _Alignof(litryn_edit_range))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(&d.reread, 1) : r; /* For all of it. */
    r = r == LITRYN_OK ? litryn_source_create(allocator, bytes, length, &d.source) : r;
    r = r == LITRYN_OK ? read_whole(&d) : r;
    if (r != LITRYN_OK)
    {
        litryn_language_document_close(&d);
        return r;
    }
    *out = d;
    return LITRYN_OK;
}

void litryn_language_document_close(litryn_language_document *d)
{
    forget(d);
    litryn_vector_destroy(&d->changes);
    litryn_vector_destroy(&d->reread);
    litryn_source_destroy(d->source);
    *d = (litryn_language_document){0};
}

litryn_result litryn_language_document_edit(litryn_language_document *d,
                                            const litryn_source_edit *edits, size_t count,
                                            bool *made)
{
    *made = false;
    litryn_vector_clear(&d->changes);
    litryn_result r = litryn_vector_reserve(&d->changes, count);
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_text_change change = {edits[i].start, edits[i].delete_length,
                                           edits[i].insert_length};
        r = litryn_vector_push(&d->changes, &change, sizeof(change));
    }
    const litryn_u64 revision = litryn_source_revision(d->source);
    const size_t length = litryn_source_length(d->source);
    r = r == LITRYN_OK ? litryn_source_apply(d->source, revision, edits, count) : r;
    if (r != LITRYN_OK || litryn_source_revision(d->source) == revision)
    {
        return r;
    }
    *made = true;
    d->edited = (litryn_text_transition){revision,        litryn_source_revision(d->source),
                                         length,          litryn_source_length(d->source),
                                         d->changes.data, count};
    r = d->syntax ? read_edited(d) : LITRYN_ERROR_REVISION_MISMATCH;
    if (r == LITRYN_OK)
    {
        return r;
    }
    const litryn_edit_range whole = {0, length, litryn_source_length(d->source)};
    litryn_vector_clear(&d->reread);
    (void)litryn_vector_push(&d->reread, &whole, sizeof(whole)); /* There is room for one. */
    return read_whole(d);
}

void litryn_language_document_carry(litryn_language_document *d, litryn_authored_result *own)
{
    litryn_authored_sidecar_follow(d->sidecar, own);
    litryn_authored_result_destroy(d->authored);
    d->authored = own;
    ++d->carried;
}
