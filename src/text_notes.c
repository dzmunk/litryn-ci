#include "text_notes.h"

#define TRY(call) \
    do \
    { \
        const litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A place by how far it is past the one before it, the first past the text's start. */
typedef struct note_entry
{
    size_t paragraphs, bytes;
    bool body;
} note_entry;

enum
{
    SUM_PARAGRAPHS,
    SUM_BYTES,
    SUM_MARKS,
    SUM_BODIES
};

static litryn_block_metric measure(const void *entry)
{
    const note_entry *e = entry;
    return (litryn_block_metric){.sum = {[SUM_PARAGRAPHS] = e->paragraphs,
                                         [SUM_BYTES] = e->bytes,
                                         [SUM_MARKS] = !e->body,
                                         [SUM_BODIES] = e->body},
                                 .minimum = UINT64_MAX};
}

static litryn_text_note_place stands(const litryn_blocks_place *p)
{
    const note_entry *e = (const note_entry *)p->run + (p->index - p->first);
    return (litryn_text_note_place){.paragraph = p->prefix[SUM_PARAGRAPHS] + e->paragraphs,
                                    .byte = p->prefix[SUM_BYTES] + e->bytes};
}

static litryn_text_note_place nth(const litryn_text_notes *n, size_t kind, size_t k,
                                  litryn_blocks_place *near)
{
    litryn_blocks_place_near(&n->places, kind, k, near);
    return stands(near);
}

static litryn_result begin(litryn_text_notes *n, litryn_allocator allocator)
{
    return n->places.entry_size
               ? LITRYN_OK
               : litryn_blocks_init(&n->places, allocator, sizeof(note_entry), measure);
}

litryn_result litryn_text_notes_add(litryn_text_notes *n, litryn_allocator allocator, bool body,
                                    litryn_text_note_place at)
{
    TRY(begin(n, allocator));
    const size_t *last = n->places.total;
    const size_t count = n->places.count;
    const note_entry *before = count ? litryn_blocks_made(&n->places, count - 1) : NULL;
    if (at.paragraph < last[SUM_PARAGRAPHS] || at.byte < last[SUM_BYTES] ||
        (before && (body ? at.paragraph == last[SUM_PARAGRAPHS]
                         : !before->body && at.byte == last[SUM_BYTES])))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const note_entry e = {.paragraphs = at.paragraph - last[SUM_PARAGRAPHS],
                          .bytes = at.byte - last[SUM_BYTES],
                          .body = body};
    return litryn_blocks_append(&n->places, &e);
}

/* The first place whose sum of a metric is `unit` at least, or the count. */
static size_t first_with(const litryn_text_notes *n, size_t metric, size_t unit)
{
    return !unit                            ? 0
           : unit > n->places.total[metric] ? n->places.count
                                            : litryn_blocks_find(&n->places, metric, unit - 1);
}

/* The first place at `at` or after it, or the count: neither its paragraph is before that one's nor
 * its byte before that one. */
static size_t first_from(const litryn_text_notes *n, litryn_text_note_place at)
{
    const size_t k = first_with(n, SUM_PARAGRAPHS, at.paragraph);
    const size_t j = first_with(n, SUM_BYTES, at.byte);
    return k > j ? k : j;
}

litryn_result litryn_text_notes_take(litryn_text_notes *n, litryn_allocator allocator,
                                     const litryn_text_notes *from, litryn_text_note_place first,
                                     litryn_text_note_place end, litryn_text_note_place now)
{
    size_t k = first_from(from, first);
    const size_t past = first_from(from, end);
    if (k >= past)
    {
        return LITRYN_OK;
    }
    TRY(begin(n, allocator));
    litryn_blocks_place p;
    litryn_blocks_place_at(&from->places, k, &p);
    const note_entry *e = (const note_entry *)p.run + (p.index - p.first);
    /* Modular: exact either way. */
    litryn_text_note_place at = stands(&p);
    at.paragraph += now.paragraph - first.paragraph;
    at.byte += now.byte - first.byte;
    const size_t *last = n->places.total;
    if (at.paragraph - last[SUM_PARAGRAPHS] != e->paragraphs ||
        at.byte - last[SUM_BYTES] != e->bytes)
    {
        TRY(litryn_text_notes_add(n, allocator, e->body, at));
        ++k;
    }
    return k == past ? LITRYN_OK
           : litryn_blocks_can_share(&n->places, &from->places)
               ? litryn_blocks_share(&n->places, &from->places, k, past - k)
               : litryn_blocks_copy(&n->places, &from->places, k, past - k);
}

litryn_result litryn_text_notes_finish(litryn_text_notes *n)
{
    return litryn_blocks_finish(&n->places);
}

litryn_result litryn_text_notes_share(litryn_text_notes *n, const litryn_text_notes *of)
{
    *n = (litryn_text_notes){0};
    return of->places.entry_size ? litryn_blocks_init_shared(&n->places, &of->places) : LITRYN_OK;
}

void litryn_text_notes_destroy(litryn_text_notes *n)
{
    litryn_blocks_destroy(&n->places);
    *n = (litryn_text_notes){0};
}

bool litryn_text_notes_equal(const litryn_text_notes *a, const litryn_text_notes *b)
{
    const size_t count = a->places.count;
    bool same = count == b->places.count;
    for (size_t k = 0; same && k < count; ++k)
    {
        const note_entry *p = litryn_blocks_get(&a->places, k);
        const note_entry *q = litryn_blocks_get(&b->places, k);
        same = p->paragraphs == q->paragraphs && p->bytes == q->bytes && p->body == q->body;
    }
    return same;
}

size_t litryn_text_notes_bytes(const litryn_text_notes *n)
{
    return n->places.count * sizeof(note_entry);
}

size_t litryn_text_notes_count(const litryn_text_notes *n)
{
    return n->places.total[SUM_MARKS];
}

bool litryn_text_notes_paired(const litryn_text_notes *n)
{
    const size_t marks = n->places.total[SUM_MARKS];
    if (!marks || n->places.total[SUM_BODIES] != marks)
    {
        return n->places.total[SUM_BODIES] == marks;
    }
    litryn_blocks_place first;
    litryn_blocks_place_of(&n->places, SUM_BODIES, 0, &first);
    return first.prefix[SUM_MARKS] == marks;
}

litryn_text_note_place litryn_text_notes_mark(const litryn_text_notes *n, size_t k)
{
    litryn_blocks_place at = {0};
    return nth(n, SUM_MARKS, k, &at);
}

litryn_text_note_place litryn_text_notes_body(const litryn_text_notes *n, size_t k)
{
    litryn_blocks_place at = {0};
    return nth(n, SUM_BODIES, k, &at);
}

/* How many of a kind stand less than `at` into the text, in a sum's units. */
static size_t before(const litryn_text_notes *n, size_t metric, size_t at, size_t kind,
                     litryn_blocks_place *near)
{
    if (!at || at > n->places.total[metric])
    {
        return at ? n->places.total[kind] : 0;
    }
    litryn_blocks_place_near(&n->places, metric, at - 1, near);
    return near->prefix[kind];
}

size_t litryn_text_notes_before(const litryn_text_notes *n, size_t byte, litryn_blocks_place *near)
{
    return before(n, SUM_BYTES, byte, SUM_MARKS, near);
}

size_t litryn_text_notes_of(const litryn_text_notes *n, size_t paragraph, litryn_blocks_place *near)
{
    return before(n, SUM_PARAGRAPHS, paragraph + 1, SUM_BODIES, near);
}

bool litryn_text_notes_begins(const litryn_text_notes *n, size_t paragraph,
                              litryn_blocks_place *near)
{
    const size_t k = litryn_text_notes_of(n, paragraph, near);
    return k && nth(n, SUM_BODIES, k - 1, near).paragraph == paragraph;
}

size_t litryn_text_notes_alike(const litryn_text_notes *a, size_t j, const litryn_text_notes *b,
                               size_t k, size_t most)
{
    const litryn_blocks *p = &a->places;
    const litryn_blocks *q = &b->places;
    size_t x = litryn_blocks_find(p, SUM_BODIES, j) + 1;
    size_t y = litryn_blocks_find(q, SUM_BODIES, k) + 1;
    size_t n = 0;
    while (n < most && (x < p->count || y < q->count))
    {
        const size_t shared = x < p->count && y < q->count ? litryn_blocks_together(p, x, q, y) : 0;
        if (shared)
        {
            size_t from[LITRYN_BLOCK_METRICS];
            size_t to[LITRYN_BLOCK_METRICS];
            litryn_blocks_prefix(p, x, from);
            litryn_blocks_prefix(p, x + shared, to);
            n += to[SUM_PARAGRAPHS] - from[SUM_PARAGRAPHS];
            x += shared;
            y += shared;
            continue;
        }
        const note_entry *e = x < p->count ? litryn_blocks_get(p, x++) : NULL;
        const note_entry *f = y < q->count ? litryn_blocks_get(q, y++) : NULL;
        const size_t next = e ? e->paragraphs : SIZE_MAX;
        const size_t other = f ? f->paragraphs : SIZE_MAX;
        const size_t nearer = next < other ? next : other;
        if (next != other)
        {
            return nearer < most - n ? n + nearer : most;
        }
        n += nearer;
    }
    return most;
}
