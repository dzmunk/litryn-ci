#include "text_display_internal.h"
#include <string.h>

/* A page's block's bytes: none for a page not signed. */
static size_t block_size(const litryn_display_signatures *s)
{
    return !s ? 0 : sizeof(*s) + s->count * sizeof(size_t) + s->line_bytes + s->page_bytes;
}

litryn_result litryn_signatures_pack(litryn_allocator a, const size_t *ends, size_t count,
                                     const void *lines, size_t line_bytes, bool complete,
                                     const void *page, size_t page_bytes,
                                     litryn_display_signatures **out)
{
    litryn_display_signatures *s = NULL;
    if (count > (SIZE_MAX - sizeof(*s)) / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t head = sizeof(*s) + count * sizeof(size_t);
    if (line_bytes > SIZE_MAX - head || page_bytes > SIZE_MAX - head - line_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(a, head + line_bytes + page_bytes, _Alignof(litryn_display_signatures),
                        (void **)&s));
    *s = (litryn_display_signatures){a, 1, count, line_bytes, page_bytes, complete};
    if (count)
    {
        memcpy(s->ends, ends, count * sizeof(size_t));
    }
    unsigned char *data = (unsigned char *)(s->ends + count);
    if (line_bytes)
    {
        memcpy(data, lines, line_bytes);
    }
    if (page_bytes)
    {
        memcpy(data + line_bytes, page, page_bytes);
    }
    *out = s;
    return LITRYN_OK;
}

static void signatures_drop(litryn_display_signatures *s)
{
    if (s && !--s->references)
    {
        litryn_deallocate(s->allocator, s, block_size(s), _Alignof(litryn_display_signatures));
    }
}

void litryn_signatures_clear(litryn_allocator a, litryn_display_signatures *const *pages,
                             size_t count)
{
    if (pages)
    {
        for (size_t i = 0; i < count; ++i)
        {
            signatures_drop(pages[i]);
        }
        litryn_deallocate(a, (void *)pages, count * sizeof(*pages),
                          _Alignof(litryn_display_signatures *));
    }
}

litryn_result litryn_signatures_hold(litryn_allocator a, litryn_display_signatures *s,
                                     litryn_display_signatures **out, litryn_stage_count *work)
{
    const litryn_allocator b = s->allocator;
    if (a.user != b.user || a.allocate != b.allocate || a.deallocate != b.deallocate)
    {
        work->copied += s->count + 1;
        return litryn_signatures_pack(a, s->ends, s->count, litryn_signature_lines(s),
                                      s->line_bytes, s->complete, litryn_signature_page(s),
                                      s->page_bytes, out);
    }
    if (s->references == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    ++s->references;
    *out = s;
    ++work->copied;
    return LITRYN_OK;
}

/* The signer may decide pending pages later. Capture its current references and
 * match numbers together, charging every held block at its full allocation; a page left undecided
 * has none. */
litryn_result litryn_signatures_adopt(litryn_allocator a, litryn_allocator records,
                                      litryn_text_display_view *d,
                                      const litryn_text_display_signer *g, size_t limit)
{
    REQUIRE(g->pages == d->page_count && g->signed_pages == d->page_count &&
            g->signed_lines == d->line_count);
    litryn_display_signatures **pages = NULL;
    const size_t per = sizeof(*pages) + (g->comparable ? sizeof(size_t) : 0);
    if (d->storage_bytes > limit || d->page_count > (limit - d->storage_bytes) / per)
    {
        return LITRYN_ERROR_LIMIT;
    }
    d->storage_bytes += d->page_count * per;
    if (g->comparable)
    {
        TRY(litryn_text_display_copy(a, g->matches, d->page_count, sizeof(size_t), _Alignof(size_t),
                                     (const void **)&d->matches));
        d->matched_pages = g->matched;
        d->taken_pages = g->taken;
    }
    TRY(litryn_text_display_copy(a, NULL, d->page_count, sizeof(*pages),
                                 _Alignof(litryn_display_signatures *), (const void **)&pages));
    d->signatures = pages;
    litryn_stage_count_add(&d->counted, &g->counted);
    for (size_t p = 0; p < d->page_count; ++p)
    {
        const size_t bytes = block_size(g->signatures[p]);
        if (bytes > limit - d->storage_bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        d->storage_bytes += bytes;
        REQUIRE(g->signatures[p] || g->deferred[p]);
        TRY(g->signatures[p]
                ? litryn_signatures_hold(records, g->signatures[p], &pages[p], &d->counted)
                : LITRYN_OK);
        d->undecided_pages += g->deferred[p];
    }
    return LITRYN_OK;
}

bool litryn_text_display_same_page_lines(const litryn_text_display_view *a, size_t q,
                                         const litryn_text_display_view *b, size_t p)
{
    if (!a->signatures || !b->signatures || q >= a->page_count || p >= b->page_count ||
        !a->signatures[q] || !b->signatures[p] || !a->signatures[q]->complete ||
        !b->signatures[p]->complete)
    {
        return false;
    }
    const litryn_text_display_page_lines *x = &a->page_lines[q];
    const litryn_text_display_page_lines *y = &b->page_lines[p];
    if (!x->chunk || !y->chunk)
    {
        return false;
    }
    /* Verification builds an independent copy of a held placement and
     * only gives it the old id after comparing all its lines. A matched
     * page already has equal signatures. */
    return (x->chunk == y->chunk && a->signatures[q] == b->signatures[p]) ||
           (b->matches && b->matches[p] == q && x->chunk->id && x->chunk->id == y->chunk->id);
}

/* Line `line`'s signature, empty on a page not signed. */
static const unsigned char *line_at(const litryn_text_display_view *d, size_t line, size_t *length)
{
    const size_t p = litryn_text_display_line_page(d, line);
    const litryn_display_signatures *s = d->signatures[p];
    *length = 0;
    if (!s)
    {
        return NULL;
    }
    const size_t i = line - litryn_text_display_page_at(d, p).first_line;
    const size_t at = i ? s->ends[i - 1] : 0;
    *length = s->ends[i] - at;
    return litryn_signature_lines(s) + at;
}

bool litryn_text_display_same_signature(const litryn_text_display_view *d, size_t li,
                                        const litryn_text_display_view *o, size_t ml)
{
    if (!d->signatures || !o->signatures || li >= d->line_count || ml >= o->line_count)
    {
        return false;
    }
    size_t n;
    size_t m;
    const unsigned char *x = line_at(d, li, &n);
    const unsigned char *y = line_at(o, ml, &m);
    return x && y && n && n == m && !memcmp(x, y, n);
}
