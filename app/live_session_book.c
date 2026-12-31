/* The session's book: its files composed again where one of them changed, and what was made of the
 * composition before let go. */
#include "authored_update.h"
#include "live_session_internal.h"
#include <string.h>

void litryn_live_snapshot_drop(snapshot *p)
{
    litryn_vector_destroy(&p->pieces);
    litryn_native_presentation_destroy(&p->native);
#ifdef LITRYN_TEXT_OPTIMIZER
    litryn_native_publication_destroy(p->complete);
#endif
    *p = (snapshot){0};
}

/* The graph the session holds, let go with what it was made of. */
void litryn_live_graph_drop(litryn_live_session *s)
{
    litryn_publishing_destroy(s->graph);
    s->graph = NULL;
    s->graph_revision = 0;
}

/* The publications of this revision read a result about to go, so no query may reach them again:
 * the next prepare publishes from the new one. */
void litryn_live_snapshots_drop(litryn_live_session *s)
{
    litryn_live_snapshot_drop(&s->candidate);
    litryn_live_snapshot_drop(&s->good);
}

/* The book composed as its files are now, from the one before, `stood` where that one was this
 * revision's. The session's own result is from then on one that carries the book's other files,
 * where they are not the same as before. */
static litryn_result compose_book(litryn_live_session *s, bool stood, bool *other_files)
{
    litryn_library_book last = s->book;
    if (stood && last.authored)
    {
        litryn_live_snapshots_drop(s);
    }
    s->book = (litryn_library_book){0};
    litryn_publishing_report_destroy(&s->book_report);
    s->book_report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
    const litryn_result r = litryn_library_book_compose(
        s->allocator, s->source, s->syntax, (litryn_source_id){11103}, s->authored, s->libraries,
        s->book_main, s->book_main ? s->book_own : NULL, &last, &s->book, &s->book_report);
    *other_files = s->book.own || !s->book.authored != !last.authored;
    if (s->book.own)
    {
        if (stood)
        {
            litryn_live_snapshots_drop(s);
        }
        litryn_authored_sidecar_follow(s->sidecar, s->book.own);
        litryn_authored_result_destroy(s->authored);
        s->authored = s->book.own;
        s->book.own = NULL;
    }
    litryn_library_book_destroy(&last);
    return r;
}

/* Recompose a changed book. The graph may stay for comparison after an edit, while file and bank
 * changes end its use. */
litryn_result litryn_live_recompose(litryn_live_session *s)
{
    const litryn_u64 generation = litryn_library_bank_generation(s->libraries);
    const bool stood = s->book_valid && s->book_revision == s->state.revision;
    if (stood && s->book_generation == generation)
    {
        return LITRYN_OK;
    }
    if (!s->book_valid || s->book_generation != generation || s->book.library)
    {
        litryn_live_graph_drop(s);
    }
    s->book_valid = false;
    if (!s->authored || !s->syntax)
    {
        litryn_library_book_destroy(&s->book);
        litryn_publishing_report_destroy(&s->book_report);
        s->book_report = (litryn_publishing_report){.outcome = LITRYN_PUBLISHING_READY};
        return LITRYN_OK;
    }
    bool other_files = false;
    litryn_result r = compose_book(s, stood, &other_files);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_u64 settled = generation;
    if (s->book.library)
    {
        /* A library session (EDITOR_APP "Library sessions"): its own bytes are the library the
         * book's \use reads, supplied to the bank at its path (identical bytes change nothing). */
        const size_t length = litryn_source_length(s->source);
        unsigned char *bytes = NULL;
        r = length ? litryn_allocate(s->allocator, length, 1, (void **)&bytes) : LITRYN_OK;
        if (r == LITRYN_OK && length)
        {
            r = litryn_source_copy(s->source, litryn_source_revision(s->source), 0, length, bytes);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_library_bank_supply(s->libraries, s->book_own, bytes, length);
        }
        if (bytes)
        {
            litryn_deallocate(s->allocator, bytes, length, 1);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        settled = litryn_library_bank_generation(s->libraries);
        /* New bytes holding artworks, or bytes that held them: the book composed those
         * artworks from the bytes before these, so once more from them (LANGUAGE §7
         * "Project-local libraries"). */
        const litryn_library_module *own = litryn_library_bank_find(s->libraries, s->book_own);
        bool stale =
            settled != generation && own && litryn_library_module_view(own).artwork_count != 0;
        for (size_t i = 0; settled != generation && i < s->book.count; ++i)
        {
            stale = stale || (s->book.files[i].used && !strcmp(s->book.files[i].path, s->book_own));
        }
        if (stale)
        {
            r = compose_book(s, false, &other_files);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        other_files = true; /* What the document reads through its \use is another file now. */
    }
    if (other_files)
    {
        ++s->authored_lineage;
    }
    s->book_valid = true;
    s->book_revision = s->state.revision;
    s->book_generation = settled;
    return LITRYN_OK;
}
