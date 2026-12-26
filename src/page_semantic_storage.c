#include "page_semantic_storage.h"
#include <string.h>

/* The page holds each contiguous slice once, starting with its first line. */
static bool starts_slice(const page_piece *p, size_t i)
{
    return !i || p[i - 1].block != p[i].block || p[i - 1].offset + p[i - 1].length != p[i].offset;
}

bool litryn_page_pieces_equal(const page_piece *p, const unsigned char *scratch,
                              const page_chunk *other)
{
    const page_piece *q = chunk_pieces(other);
    for (size_t i = 0; i < other->lines; ++i)
    {
        /* Only an unfinished signature may refer to the scratch buffer. */
        const unsigned char *data = p[i].block ? p[i].block->data : scratch;
        if (!data)
        {
            return false;
        }
        const unsigned char *a = data + p[i].offset;
        const unsigned char *b = q[i].block->data + q[i].offset;
        if (p[i].length != q[i].length || (a != b && memcmp(a, b, p[i].length)))
        {
            return false;
        }
    }
    return true;
}

bool litryn_page_signatures_equal(const page_chunk *x, const page_chunk *y)
{
    return x == y || (x && y && x->lines == y->lines && x->length == y->length &&
                      !memcmp(chunk_bytes(x), chunk_bytes(y), x->length) &&
                      litryn_page_pieces_equal(chunk_pieces(x), NULL, y));
}

void litryn_page_chunk_release(const page_chunk *c)
{
    if (c)
    {
        /* Only the count changes after a chunk is built. */
        page_chunk *m = (page_chunk *)(void *)c;
        if (!--m->references)
        {
            const page_piece *p = chunk_pieces(m);
            /* Walk backwards so the preceding slice is still alive. */
            for (size_t i = m->lines; i-- > 0;)
            {
                if (starts_slice(p, i) && !--p[i].block->references)
                {
                    item_block *block = p[i].block;
                    litryn_deallocate(block->allocator, block, block->size, _Alignof(item_block));
                }
            }
            litryn_deallocate(m->allocator, m, m->size, _Alignof(page_chunk));
        }
    }
}

/* A page's chunk with one reference: bytes `head` then `tail`, its items part [0, items_end); its
 * pieces, one per line, with the capture's numbers made relative to its runs `made` and its bases
 * `bases`, or with no runs given already relative. */
litryn_result litryn_page_chunk_make(page_storage *storage, const unsigned char *head,
                                     size_t head_length, const unsigned char *tail,
                                     size_t tail_length, size_t items_end, const page_piece *pieces,
                                     size_t lines, size_t runs,
                                     const unsigned set[LITRYN_PAGE_FLOWS], const page_run *made,
                                     const litryn_page_semantic_bases *bases,
                                     const page_chunk **out)
{
    const litryn_allocator a = storage->allocator;
    if (storage->items.length > SIZE_MAX - sizeof(item_block) ||
        head_length > SIZE_MAX - PAGE_HEAD || tail_length > SIZE_MAX - PAGE_HEAD - head_length ||
        lines > (SIZE_MAX - PAGE_HEAD - head_length - tail_length) / sizeof(page_piece))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t length = head_length + tail_length;
    const size_t size = PAGE_HEAD + lines * sizeof(page_piece) + length;
    page_chunk *c = NULL;
    const litryn_result allocated = litryn_allocate(a, size, _Alignof(page_chunk), (void **)&c);
    if (allocated != LITRYN_OK)
    {
        return allocated;
    }
    *c = (page_chunk){.allocator = a,
                      .references = 1,
                      .size = size,
                      .length = length,
                      .items_end = items_end,
                      .lines = lines,
                      .runs = runs};
    memcpy(c->set, set, sizeof(c->set));
    item_block *fresh = NULL;
    if (storage->items.length)
    {
        const size_t total = sizeof(item_block) + storage->items.length;
        const litryn_result r = litryn_allocate(a, total, _Alignof(item_block), (void **)&fresh);
        if (r != LITRYN_OK)
        {
            litryn_deallocate(a, c, size, _Alignof(page_chunk));
            return r;
        }
        *fresh = (item_block){.allocator = a, .size = total};
        memcpy(fresh->data, storage->items.data, storage->items.length);
    }
    page_piece *p = chunk_pieces(c);
    for (size_t k = 0; k < lines; ++k)
    {
        p[k] = pieces[k];
        if (!p[k].block)
        {
            if (!fresh)
            {
                /* A new line always signs at least the item terminator. */
                c->lines = k;
                litryn_page_chunk_release(c);
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            p[k].block = fresh;
        }
        if (starts_slice(p, k))
        {
            ++p[k].block->references;
            storage->work->copied += p[k].block != fresh;
        }
        if (made)
        {
            const size_t first = made[p[k].run].lo;
            const litryn_page_semantic_base *base = &bases->flow[made[p[k].run].flow];
            p[k].lo -= first;
            p[k].hi -= first;
            p[k].line_lo -= first;
            p[k].line_hi -= first;
            p[k].origin -= base->logical;
            p[k].base.logical = 0;
            p[k].base.component =
                (p[k].set & SET_COMPONENT) ? p[k].base.component - base->component : 0;
            p[k].base.target = (p[k].set & SET_TARGET) ? p[k].base.target - base->target : 0;
            p[k].base.authority =
                (p[k].set & SET_AUTHORITY) ? p[k].base.authority - base->authority : 0;
            p[k].base.source = (p[k].set & SET_SOURCE) ? p[k].base.source - base->source : 0;
        }
    }
    unsigned char *bytes = (unsigned char *)(p + lines);
    if (head_length)
    {
        memcpy(bytes, head, head_length);
    }
    if (tail_length)
    {
        memcpy(bytes + head_length, tail, tail_length);
    }
    *out = c;
    return LITRYN_OK;
}
