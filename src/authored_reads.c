#include "authored_reads.h"
#include "authored_internal.h"
#include "authored_origin.h"
#include "edit_map.h"
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

struct litryn_authored_reads
{
    litryn_allocator allocator;
    litryn_u32 *asked; /* A word a node: LITRYN_ASKED_ bits. */
    size_t count;
    litryn_vector bytes; /* litryn_edit_range: source bytes read, in no order until it ends, then
                          * apart and in order; `length` is unused. */
    size_t kept;         /* The first of them, those another share knew, are apart and in order. */
    bool noting, all;
    litryn_result status;
};

litryn_result litryn_authored_reads_begin(const litryn_authored_result *result,
                                          litryn_authored_result **out)
{
    if (result == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (!litryn_authored_result_has_locators(result))
    {
        return LITRYN_OK;
    }
    const litryn_allocator a = result->allocator;
    const size_t count = litryn_authored_result_node_count(result);
    litryn_authored_result *noted = NULL;
    litryn_authored_reads *reads = NULL;
    litryn_result r = count <= SIZE_MAX / sizeof(*reads->asked)
                          ? litryn_authored_reuse_share(result, &noted)
                          : LITRYN_ERROR_OVERFLOW;
    r = r == LITRYN_OK
            ? litryn_allocate(a, sizeof(*reads), alignof(litryn_authored_reads), (void **)&reads)
            : r;
    if (r == LITRYN_OK)
    {
        *reads = (litryn_authored_reads){.allocator = a, .noting = true};
        noted->reads = reads; /* It goes with the share. */
        r = litryn_vector_init(&reads->bytes, a, sizeof(litryn_edit_range),
                               alignof(litryn_edit_range));
    }
    if (r == LITRYN_OK && count)
    {
        r = litryn_allocate(a, count * sizeof(*reads->asked), alignof(litryn_u32),
                            (void **)&reads->asked);
    }
    if (r != LITRYN_OK)
    {
        litryn_authored_result_destroy(noted);
        return r;
    }
    if (count)
    {
        memset(reads->asked, 0, count * sizeof(*reads->asked));
    }
    reads->count = count;
    *out = noted;
    return LITRYN_OK;
}

void litryn_authored_reads_destroy(litryn_authored_reads *reads)
{
    if (reads == NULL)
    {
        return;
    }
    const litryn_allocator a = reads->allocator;
    litryn_deallocate(a, reads->asked, reads->count * sizeof(*reads->asked), alignof(litryn_u32));
    litryn_vector_destroy(&reads->bytes);
    litryn_deallocate(a, reads, sizeof(*reads), alignof(litryn_authored_reads));
}

static int by_start(const void *a, const void *b)
{
    const litryn_edit_range *const x = a;
    const litryn_edit_range *const y = b;
    return (x->start > y->start) - (x->start < y->start);
}

/* `range` in order, those that meet or touch as one: how many they are. */
static size_t ranges_join(litryn_edit_range *range, size_t count)
{
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (n && range[i].start <= range[n - 1].end)
        {
            range[n - 1].end = range[i].end > range[n - 1].end ? range[i].end : range[n - 1].end;
        }
        else
        {
            range[n++] = range[i];
        }
    }
    return n;
}

litryn_result litryn_authored_reads_end(litryn_authored_result *noted)
{
    litryn_authored_reads *const reads = noted->reads;
    reads->noting = false;
    litryn_edit_range *range = reads->bytes.data;
    const size_t kept = reads->kept;
    const size_t count = reads->bytes.length;
    if (count > kept + 1)
    {
        qsort(range + kept, count - kept, sizeof(*range), by_start);
    }
    if (kept && count > kept)
    {
        /* Those kept are in order already. */
        litryn_vector both;
        litryn_result r =
            litryn_vector_init(&both, reads->allocator, sizeof(*range), alignof(litryn_edit_range));
        r = r == LITRYN_OK ? litryn_vector_reserve(&both, count) : r;
        if (r != LITRYN_OK)
        {
            litryn_vector_destroy(&both);
            return r;
        }
        litryn_edit_range *to = both.data;
        for (size_t i = 0, k = kept; both.length < count;)
        {
            to[both.length++] = k == count || (i < kept && range[i].start <= range[k].start)
                                    ? range[i++]
                                    : range[k++];
        }
        litryn_vector_destroy(&reads->bytes);
        reads->bytes = both;
        range = to;
    }
    reads->bytes.length = ranges_join(range, count);
    return reads->status;
}

static bool keeps_note(const litryn_authored_reads *reads)
{
    return reads != NULL && reads->noting;
}

void litryn_authored_reads_note(litryn_authored_reads *reads, litryn_authored_handle node,
                                litryn_u32 what)
{
    if (keeps_note(reads) && node.index < reads->count)
    {
        /* Asked again, as where a note was kept from an earlier reading, its answer is the last. */
        const litryn_u32 answers = (what & LITRYN_ASKED_BLANK ? LITRYN_ASKED_IS_BLANK : 0) |
                                   (what & LITRYN_ASKED_ONLY ? LITRYN_ASKED_IS_ONLY : 0);
        reads->asked[node.index] = (reads->asked[node.index] & ~answers) | what;
    }
}

void litryn_authored_reads_note_child(litryn_authored_reads *reads, litryn_authored_handle owner,
                                      size_t index)
{
    if (keeps_note(reads) && owner.index < reads->count)
    {
        litryn_u32 *const asked = &reads->asked[owner.index];
        const litryn_u32 most = UINT32_MAX / LITRYN_ASKED_CHILD; /* Which stands for all. */
        const litryn_u32 told = index < most ? (litryn_u32)index + 1 : most;
        if (*asked / LITRYN_ASKED_CHILD < told)
        {
            *asked = *asked % LITRYN_ASKED_CHILD + told * LITRYN_ASKED_CHILD;
        }
    }
}

void litryn_authored_reads_note_bytes(const litryn_authored_result *result,
                                      const litryn_authored_origin *bytes)
{
    litryn_authored_reads *const reads = result->reads;
    if (!keeps_note(reads) || bytes->source_entry || !bytes->length || reads->status != LITRYN_OK)
    {
        return;
    }
    const size_t end = bytes->start + bytes->length;
    litryn_edit_range *const last =
        reads->bytes.length ? (litryn_edit_range *)reads->bytes.data + reads->bytes.length - 1
                            : NULL;
    if (last && bytes->start >= last->start && bytes->start <= last->end)
    {
        last->end = end > last->end ? end : last->end;
        return;
    }
    const litryn_edit_range range = {.start = bytes->start, .end = end};
    reads->status = litryn_vector_append(&reads->bytes, &range, 1);
}

void litryn_authored_reads_note_all(litryn_authored_reads *reads)
{
    if (keeps_note(reads))
    {
        reads->all = true;
    }
}

litryn_result litryn_authored_result_itself(const litryn_authored_result *result,
                                            litryn_authored_handle node,
                                            litryn_authored_node_info *out)
{
    const bool noting = litryn_authored_reads_pause(result);
    const litryn_result r = litryn_authored_result_node(result, node, out);
    if (r == LITRYN_OK)
    {
        out->child_count = out->child_count != 0;
    }
    litryn_authored_reads_resume(result, noting, node,
                                 r == LITRYN_OK ? LITRYN_ASKED_NODE | LITRYN_ASKED_HOLDS : 0);
    return r;
}

litryn_result litryn_authored_result_next_child(const litryn_authored_result *result,
                                                litryn_authored_handle owner, size_t index,
                                                litryn_authored_handle *out)
{
    const bool noting = litryn_authored_reads_pause(result);
    litryn_authored_node_info n;
    const litryn_result r = litryn_authored_result_node(result, owner, &n);
    const bool past = r == LITRYN_OK && index >= n.child_count;
    litryn_authored_reads_resume(result, noting, owner, past ? LITRYN_ASKED_COUNT : 0);
    if (r == LITRYN_OK && !past)
    {
        return litryn_authored_result_child(result, owner, index, out);
    }
    if (past)
    {
        *out = litryn_authored_handle_null();
    }
    return r;
}

bool litryn_authored_reads_pause(const litryn_authored_result *result)
{
    const bool noting = result != NULL && keeps_note(result->reads);
    if (noting)
    {
        result->reads->noting = false;
    }
    return noting;
}

void litryn_authored_reads_resume(const litryn_authored_result *result, bool noting,
                                  litryn_authored_handle node, litryn_u32 what)
{
    if (noting)
    {
        result->reads->noting = true;
        litryn_authored_reads_note(result->reads, node, what);
    }
}

litryn_u32 litryn_authored_reads_asked(const litryn_authored_reads *reads, litryn_u32 index)
{
    return index < reads->count ? reads->asked[index] : 0;
}

litryn_u32 litryn_authored_result_asked(const litryn_authored_result *result,
                                        litryn_authored_handle node)
{
    return result && result->reads && !litryn_authored_reads_whole(result->reads)
               ? litryn_authored_reads_asked(result->reads, node.index)
               : UINT32_MAX;
}

bool litryn_authored_reads_whole(const litryn_authored_reads *reads)
{
    return reads->all || reads->noting || reads->status != LITRYN_OK;
}

/* The first of the ranges read, once they are apart and in order, that ends past `at`. */
static size_t range_past(const litryn_authored_reads *reads, size_t at)
{
    const litryn_edit_range *ranges = reads->bytes.data;
    size_t lo = 0;
    size_t hi = reads->bytes.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (ranges[mid].end <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* What of the bytes [start, end) is still there, where it stands now, each piece between two
 * changes on its own. */
static litryn_result range_pieces(litryn_vector *out, const litryn_edit_index *index, size_t start,
                                  size_t end)
{
    size_t k = litryn_edit_index_begun(index, start);
    if (k && start < index->range[k - 1].end)
    {
        start = index->range[k - 1].end;
    }
    while (start < end)
    {
        const size_t stop =
            k < index->count && index->range[k].start < end ? index->range[k].start : end;
        const size_t by = litryn_edit_index_moved(index, k);
        if (start < stop)
        {
            const litryn_edit_range piece = {.start = start + by, .end = stop + by};
            TRY(litryn_vector_append(out, &piece, 1));
        }
        if (stop == end)
        {
            break;
        }
        start = index->range[k++].end;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_reads_keep(litryn_authored_result *noted,
                                         const litryn_authored_result *was,
                                         const litryn_authored_followed *followed)
{
    litryn_authored_reads *reads = noted ? noted->reads : NULL;
    const litryn_authored_reads *from = was ? was->reads : NULL;
    if (!reads || !from || reads->bytes.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t count = from->count < reads->count ? from->count : reads->count;
    if (count)
    {
        memcpy(reads->asked, from->asked, count * sizeof(*reads->asked));
    }
    reads->all = from->all;
    const litryn_edit_range *ranges = from->bytes.data;
    const litryn_edit_index index =
        followed ? litryn_edit_map_index(&followed->changes, LITRYN_EDIT_SOURCE)
                 : (litryn_edit_index){0};
    const size_t stand = index.count ? range_past(from, index.range[0].start) : from->bytes.length;
    TRY(litryn_vector_append(&reads->bytes, ranges, stand));
    for (size_t i = stand; i < from->bytes.length; ++i)
    {
        TRY(range_pieces(&reads->bytes, &index, ranges[i].start, ranges[i].end));
    }
    reads->kept = reads->bytes.length;
    return LITRYN_OK;
}

bool litryn_authored_reads_meet(const litryn_authored_reads *reads, size_t start, size_t end)
{
    const size_t i = range_past(reads, start);
    return i < reads->bytes.length && ((const litryn_edit_range *)reads->bytes.data)[i].start < end;
}

void litryn_authored_followed_destroy(litryn_authored_followed *out)
{
    litryn_vector_destroy(&out->children);
    litryn_vector_destroy(&out->bodies);
    litryn_vector_destroy(&out->around);
    litryn_edit_map_destroy(&out->changes);
    *out = (litryn_authored_followed){0};
}

/* At an insertion a start follows the inserted text, an end stays before it. At a replacement
 * either endpoint can coincide with either boundary. Inside it neither has a position. */
static bool endpoint(const litryn_edit_index *index, size_t at, bool end, size_t *out,
                     bool *insertion)
{
    const size_t k = litryn_edit_index_begun(index, at);
    if (k)
    {
        const litryn_edit_range *r = index->range + k - 1;
        *insertion |= at == r->start && at == r->end;
        if (at == r->start && (end || at < r->end))
        {
            *out = at + index->moved[k - 1];
            return true;
        }
        if (at < r->end)
        {
            return false;
        }
    }
    *out = at + litryn_edit_index_moved(index, k);
    return true;
}

bool litryn_authored_followed_before(const litryn_authored_followed *followed, size_t end)
{
    const litryn_edit_index index = litryn_edit_map_index(&followed->changes, LITRYN_EDIT_SOURCE);
    return !index.count || end < index.range[0].start;
}

bool litryn_authored_followed_origin(const litryn_authored_followed *followed,
                                     litryn_authored_origin *origin)
{
    if (!followed->stands)
    {
        return false;
    }
    if (!litryn_authored_origin_local(*origin))
    {
        return true;
    }
    if (origin->length > SIZE_MAX - origin->start)
    {
        return false;
    }
    if (litryn_authored_followed_before(followed, origin->start + origin->length))
    {
        return true;
    }
    const litryn_edit_index index = litryn_edit_map_index(&followed->changes, LITRYN_EDIT_SOURCE);
    litryn_authored_origin moved = *origin;
    size_t to;
    bool insertion = false;
    const bool placed = endpoint(&index, origin->start, false, &moved.start, &insertion) &&
                        endpoint(&index, origin->start + origin->length, true, &to, &insertion) &&
                        moved.start <= to;
    if (placed)
    {
        moved.length = to - moved.start;
        if (!insertion)
        {
            *origin = moved;
            return true;
        }
    }
    /* An origin round the edit may identify an endpoint within a replacement. At an
     * insertion it may disagree with an adjacent child's formerly identical origin.
     * The child can be untouched, so its ordinary move is also a possible answer. */
    const litryn_followed_origin *rows = followed->around.data;
    const litryn_authored_origin *match = placed ? &moved : NULL;
    for (size_t i = 0; i < followed->around.length; ++i)
    {
        if (litryn_authored_origin_same(*origin, rows[i].was))
        {
            if (match && !litryn_authored_origin_same(*match, rows[i].now))
            {
                return false;
            }
            match = &rows[i].now;
        }
    }
    if (match)
    {
        *origin = *match;
    }
    return match != NULL;
}

litryn_result litryn_authored_reads_transfer(litryn_authored_result *was,
                                             const litryn_authored_result *now,
                                             const litryn_authored_followed *followed,
                                             litryn_authored_result **out)
{
    if (!was || !was->reads || !now || !followed || !followed->stands || was != followed->was ||
        now != followed->now || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_result *next = NULL;
    const litryn_result r = litryn_authored_reuse_share(now, &next);
    if (r != LITRYN_OK)
    {
        return r;
    }
    /* The comparison excluded edits to the recorded bytes. Each entire interval shifts
     * by one amount. No new node was read, so its slot needs no allocation. */
    const litryn_edit_index index = litryn_edit_map_index(&followed->changes, LITRYN_EDIT_SOURCE);
    litryn_edit_range *range = was->reads->bytes.data;
    const size_t count = index.count ? was->reads->bytes.length : 0;
    for (size_t i = count ? range_past(was->reads, index.range[0].start) : 0; i < count; ++i)
    {
        const size_t k = litryn_edit_index_begun(&index, range[i].start);
        const size_t by = litryn_edit_index_moved(&index, k);
        range[i].start += by;
        range[i].end += by;
    }
    next->reads = was->reads;
    was->reads = NULL;
    *out = next;
    return LITRYN_OK;
}
