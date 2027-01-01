/* Persistent indexes over the driver's sequence, including order maintenance and the
 * independent flat reconstruction used by verification. */
#include "chunk_driver_internal.h"
#include <stdlib.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Whether two chunks are made from the same nodes and read the same names. */
bool litryn_driver_same_keys(const litryn_driver_records *records, const litryn_driver_chunk *x,
                             const litryn_driver_chunk *y)
{
    if (records && records->key && x->record != y->record)
    {
        litryn_u64 a = 0;
        litryn_u64 b = 0;
        for (size_t i = 0;; ++i)
        {
            const bool indexed = record_key(records, x->record, i, &a);
            if (indexed != record_key(records, y->record, i, &b) || (indexed && a != b))
            {
                return false;
            }
            if (!indexed)
            {
                break;
            }
        }
    }
    if (x->identity != y->identity || x->identity_count != y->identity_count ||
        (x->identity_count > 1 &&
         memcmp(x->identities, y->identities, (x->identity_count - 1) * sizeof(litryn_u64))) ||
        x->read_count != y->read_count)
    {
        return false;
    }
    for (size_t r = 0; r < x->read_count; ++r)
    {
        if (x->reads[r].name != y->reads[r].name)
        {
            return false;
        }
    }
    return true;
}

/* A replacement can change the number of chunks while leaving the index
 * keys on either side unchanged. Those positions can keep their labels
 * regardless of whether the stage can also keep their records. */
static bool keep_label(walk *w, size_t old, size_t made)
{
    const entry *e = litryn_blocks_get(&w->last->chunks, old);
    litryn_driver_chunk was;
    litryn_driver_chunk now;
    litryn_driver_chunk_of(w->last, e, old, &was);
    litryn_driver_made_chunk(&w->build, made, &now);
    if (!litryn_driver_same_keys(w->last->records, &now, &was))
    {
        return false;
    }
    ((pending *)w->build.chunks.data)[made].label = e->label;
    return true;
}

litryn_result litryn_driver_label(walk *w, splice change, size_t waiting, bool keyed)
{
    pending *p = w->build.chunks.data;
    const size_t past = waiting + change.made;
    const litryn_blocks *last = &w->last->chunks;
    if (change.made == change.end - change.at)
    {
        for (size_t i = 0; i < change.made; ++i)
        {
            p[waiting + i].label = label_of(last, change.at + i);
        }
    }
    else
    {
        litryn_u64 left = w->label;
        while (change.at < change.end && change.made && keep_label(w, change.at, waiting))
        {
            left = p[waiting++].label;
            ++change.at;
            ++change.made_at;
            --change.made;
        }
        while (change.at < change.end && change.made &&
               keep_label(w, change.end - 1, waiting + change.made - 1))
        {
            --change.end;
            --change.made;
        }
        if (change.made)
        {
            const litryn_u64 right =
                change.end < last->count ? label_of(last, change.end) : LABEL_END;
            const litryn_u64 step = (right - left) / ((litryn_u64)change.made + 1);
            if (!step)
            {
                TRY(litryn_vector_append(&w->crowded, &change.made_at, 1));
            }
            for (size_t i = 0; i < change.made; ++i)
            {
                p[waiting + i].label = left + (i + 1) * step;
            }
        }
    }
    if (past)
    {
        w->label = p[past - 1].label;
    }
    if (!keyed)
    {
        w->index_same = false;
        TRY(litryn_vector_append(&w->splices, &change, 1));
    }
    return LITRYN_OK;
}

/* Index identities, reads and content independently, each under the chunk's label. */
static litryn_result chunk_ops(const entry *e, litryn_u64 label, bool insert,
                               litryn_vector ops[INDEX_COUNT])
{
    const litryn_key_op own = {.pair = {.key = e->identity, .label = label}, .insert = insert};
    TRY(litryn_vector_append(&ops[NODES], &own, 1));
    const extra *x = e->extra;
    litryn_u64 key = 0;
    for (size_t i = 0; x && record_key(x->owner->records, x->record, i, &key); ++i)
    {
        const litryn_key_op o = {.pair = {.key = key, .label = label}, .insert = insert};
        TRY(litryn_vector_append(&ops[RECORDS], &o, 1));
    }
    for (size_t f = 0; x && f < x->identity_count; ++f)
    {
        const litryn_key_op o = {.pair = {.key = extra_identities(x)[f], .label = label},
                                 .insert = insert};
        TRY(litryn_vector_append(&ops[NODES], &o, 1));
    }
    for (size_t f = 0; x && f < x->read_count; ++f)
    {
        const litryn_key_op o = {.pair = {.key = extra_reads(x)[f].name, .label = label},
                                 .insert = insert};
        TRY(litryn_vector_append(&ops[READS], &o, 1));
    }
    return LITRYN_OK;
}

/* Fold the operations from start by (key, label). Repeated names
 * contribute once. A pair removed and inserted stays in the tree. */
static void sort_ops(litryn_vector *ops, size_t start)
{
    const size_t n = ops->length - start;
    if (n < 2)
    {
        return;
    }
    litryn_key_op *at = (litryn_key_op *)ops->data + start;
    /* Most chunks name one or two keys in an index. */
    if (n <= 8)
    {
        for (size_t i = 1; i < n; ++i)
        {
            const litryn_key_op value = at[i];
            size_t j = i;
            while (j && litryn_key_op_order(&at[j - 1], &value) > 0)
            {
                at[j] = at[j - 1];
                --j;
            }
            at[j] = value;
        }
    }
    else
    {
        qsort(at, n, sizeof(*at), litryn_key_op_order);
    }
    size_t kept = 0;
    for (size_t i = 0; i < n;)
    {
        size_t end = i + 1;
        while (end < n && at[end].pair.key == at[i].pair.key &&
               at[end].pair.label == at[i].pair.label)
        {
            ++end;
        }
        /* For each pair removals precede insertions. */
        if (at[i].insert == at[end - 1].insert)
        {
            at[kept++] = at[i];
        }
        i = end;
    }
    ops->length = start + kept;
}

/* The flat index of the chunks, as insertions in order: every key of each with its label. Refused
 * unless the labels increase with the chunks, each in (0, LABEL_END). */
static litryn_result flat_keys(const litryn_blocks *chunks, litryn_vector ops[INDEX_COUNT])
{
    litryn_blocks_cursor c;
    TRY(litryn_blocks_cursor_begin(chunks, 0, &c));
    litryn_u64 last = 0;
    for (const entry *e = litryn_blocks_cursor_get(&c); e;
         e = litryn_blocks_cursor_next(&c) ? litryn_blocks_cursor_get(&c) : NULL)
    {
        if (e->label <= last || e->label >= LABEL_END)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = e->label;
        TRY(chunk_ops(e, e->label, true, ops));
    }
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        sort_ops(&ops[i], 0);
    }
    return LITRYN_OK;
}

/* The first chunk whose label is `label` or more; the count of chunks for none. */
static size_t label_at_least(const litryn_blocks *chunks, litryn_u64 label)
{
    const void *found = NULL;
    const size_t before = label ? litryn_blocks_find_rising(chunks, label, &found) : SIZE_MAX;
    return before == SIZE_MAX ? 0 : before + 1;
}

/* Order maintenance (Bender, Cole, Demaine, Farach-Colton and Zito, "Two simplified algorithms
 * for maintaining order in a list", 2002). Made chunks that found no label free between their
 * neighbours' hold their left neighbour's label (0 when first): chunk `at` is the first. The
 * smallest aligned range of 2^i labels about that label holding at most (4/3)^i chunks, they
 * included (density at most T^-i with T = 3/2), is labelled again evenly; the whole universe
 * when none does. Each chunk made is so charged at most 2 / (T - 1) = 4 relabellings at each of
 * the 62 levels, at most 248 amortized, while the chunks number at most (4/3)^62 (about 5.5e7).
 * Chunks made at one place again and again (Enter held) relabel on about one walk in ten, about
 * seven chunks for each made: a gap shrinks by a third at most per walk. *out: `chunks` with the
 * range's chunks as new entries, every other shared; the old entries stay as they are for the
 * sequences holding them. The range in [*first, *end). */
static litryn_result relabel(const litryn_blocks *chunks, size_t at, litryn_blocks *out,
                             size_t *first, size_t *end)
{
    const litryn_u64 x = label_of(chunks, at);
    litryn_u64 base = 0;
    litryn_u64 width = LABEL_END;
    *first = 0;
    *end = chunks->count;
    litryn_u64 limit = (litryn_u64)1 << 16; /* (4/3)^i, with 16 bits of fraction. */
    for (unsigned i = 1; i < 62; ++i)
    {
        limit = limit * 4 / 3;
        const litryn_u64 w = (litryn_u64)1 << i;
        const litryn_u64 low = x & ~(w - 1);
        const size_t f = label_at_least(chunks, low);
        const size_t t = label_at_least(chunks, low + w);
        if ((litryn_u64)(t - f) <= limit >> 16 && (litryn_u64)(t - f) < w)
        {
            base = low;
            width = w;
            *first = f;
            *end = t;
            break;
        }
    }
    const size_t n = *end - *first;
    const litryn_u64 step = width / ((litryn_u64)n + 1);
    TRY(litryn_blocks_init_held(out, chunks->allocator, sizeof(entry), chunks->measure,
                                chunks->hold, chunks->let_go));
    litryn_result s = *first ? litryn_blocks_share(out, chunks, 0, *first) : LITRYN_OK;
    litryn_blocks_cursor c;
    s = s == LITRYN_OK && n ? litryn_blocks_cursor_begin(chunks, *first, &c) : s;
    for (size_t j = 0; s == LITRYN_OK && j < n; ++j)
    {
        entry e = *(const entry *)litryn_blocks_cursor_get(&c);
        e.label = base + (j + 1) * step;
        s = litryn_blocks_append(out, &e);
        (void)litryn_blocks_cursor_next(&c);
    }
    s = s == LITRYN_OK && *end < chunks->count
            ? litryn_blocks_share(out, chunks, *end, chunks->count - *end)
            : s;
    s = s == LITRYN_OK ? litryn_blocks_finish(out) : s;
    if (s != LITRYN_OK)
    {
        litryn_blocks_destroy(out);
    }
    return s;
}

static int by_first(const void *a, const void *b)
{
    const size_t *x = a;
    const size_t *y = b;
    return (x[0] > y[0]) - (x[0] < y[0]);
}

/* The relabelled chunks [first, end) of `chunks`, but for the splices' made ones, moved in the
 * index: their keys with the labels `was` gave them out, with their new ones in. */
static litryn_result moved_chunks(const index_from *from, const litryn_blocks *was,
                                  const litryn_blocks *chunks, size_t first, size_t end,
                                  litryn_vector ops[INDEX_COUNT])
{
    size_t p = 0;
    for (size_t j = first; j < end; ++j)
    {
        while (p < from->count && from->splices[p].made_at + from->splices[p].made <= j)
        {
            ++p;
        }
        if (p < from->count && from->splices[p].made_at <= j)
        {
            continue; /* Made: its keys go in with the splice's. */
        }
        const entry *old = litryn_blocks_get(was, j);
        const entry *now = litryn_blocks_get(chunks, j);
        TRY(chunk_ops(old, old->label, false, ops));
        TRY(chunk_ops(now, now->label, true, ops));
    }
    return LITRYN_OK;
}

/* Keep only changed pairs before collecting another position. A
 * long reflow can move the placement of every paragraph while all
 * of their node and content keys remain in the same trees. */
static litryn_result replaced_ops(const entry *old, const entry *now,
                                  litryn_vector ops[INDEX_COUNT])
{
    size_t start[INDEX_COUNT];
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        start[i] = ops[i].length;
    }
    TRY(chunk_ops(old, old->label, false, ops));
    TRY(chunk_ops(now, now->label, true, ops));
    if (old->label == now->label)
    {
        for (size_t i = 0; i < INDEX_COUNT; ++i)
        {
            sort_ops(&ops[i], start[i]);
        }
    }
    return LITRYN_OK;
}

/* The ops moving the last index to the build's chunks: the crowded runs given labels first. */
static litryn_result moved_ops(litryn_driver_build *b, index_from *from,
                               litryn_vector ops[INDEX_COUNT])
{
    litryn_vector ranges;
    TRY(litryn_vector_init(&ranges, from->scratch, 2 * sizeof(size_t), _Alignof(size_t)));
    litryn_blocks was = b->placed;
    bool moved = false;
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < from->crowded_count; ++k)
    {
        const size_t at = from->crowded[k];
        if (label_of(&b->placed, at) > (at ? label_of(&b->placed, at - 1) : 0))
        {
            continue; /* Given room by a range relabelled before. */
        }
        litryn_blocks now;
        size_t range[2];
        s = relabel(&b->placed, at, &now, &range[0], &range[1]);
        if (s == LITRYN_OK)
        {
            if (moved)
            {
                litryn_blocks_destroy(&b->placed);
            }
            b->placed = now;
            moved = true;
            s = litryn_vector_append(&ranges, range, 1);
        }
    }
    for (size_t p = 0; s == LITRYN_OK && p < from->count; ++p)
    {
        const splice *sp = &from->splices[p];
        if (sp->end - sp->at == sp->made)
        {
            for (size_t j = 0; s == LITRYN_OK && j < sp->made; ++j)
            {
                s = replaced_ops(litryn_blocks_get(&from->last->chunks, sp->at + j),
                                 litryn_blocks_get(&b->placed, sp->made_at + j), ops);
            }
            continue;
        }
        for (size_t j = sp->at; s == LITRYN_OK && j < sp->end; ++j)
        {
            const entry *e = litryn_blocks_get(&from->last->chunks, j);
            s = chunk_ops(e, e->label, false, ops);
        }
        for (size_t j = sp->made_at; s == LITRYN_OK && j < sp->made_at + sp->made; ++j)
        {
            const entry *e = litryn_blocks_get(&b->placed, j);
            s = chunk_ops(e, e->label, true, ops);
        }
    }
    /* The ranges relabelled, each chunk once. */
    size_t *r = ranges.data;
    if (s == LITRYN_OK && ranges.length > 1)
    {
        qsort(r, ranges.length, 2 * sizeof(size_t), by_first);
    }
    size_t done = 0;
    for (size_t k = 0; s == LITRYN_OK && k < ranges.length; ++k)
    {
        const size_t first = r[2 * k] > done ? r[2 * k] : done;
        if (first < r[2 * k + 1])
        {
            s = moved_chunks(from, &was, &b->placed, first, r[2 * k + 1], ops);
            from->relabelled += r[2 * k + 1] - first;
            done = r[2 * k + 1];
        }
    }
    if (moved)
    {
        litryn_blocks_destroy(&was);
    }
    litryn_vector_destroy(&ranges);
    if (s == LITRYN_OK)
    {
        for (size_t i = 0; i < INDEX_COUNT; ++i)
        {
            sort_ops(&ops[i], 0);
            from->index_ops += ops[i].length;
        }
    }
    return s;
}

void litryn_driver_index_drop(litryn_allocator a, sequence_index *index)
{
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        litryn_key_tree_drop(a, index->tree[i]);
    }
}

static litryn_result init_ops(litryn_allocator a, litryn_vector ops[INDEX_COUNT])
{
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        TRY(litryn_vector_init(&ops[i], a, sizeof(litryn_key_op), _Alignof(litryn_key_op)));
    }
    return LITRYN_OK;
}

/* The build's index, as from says (NULL for one made from all its chunks). The caller drops
 * all roots, including any already made if a later allocation fails. */
litryn_result litryn_driver_index_make(litryn_driver_build *b, index_from *from,
                                       sequence_index *out)
{
    if (from && from->shared)
    {
        *out = from->last->index;
        for (size_t i = 0; i < INDEX_COUNT; ++i)
        {
            litryn_key_tree_hold(out->tree[i]);
        }
        return LITRYN_OK;
    }
    const litryn_allocator scratch = from ? from->scratch : b->allocator;
    litryn_vector ops[INDEX_COUNT];
    TRY(init_ops(scratch, ops));
    litryn_result s = from ? moved_ops(b, from, ops) : flat_keys(&b->placed, ops);
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        const litryn_key_node *last = from ? from->last->index.tree[i] : NULL;
        if (s == LITRYN_OK)
        {
            s = litryn_key_tree_apply(b->allocator, scratch, last, ops[i].data, ops[i].length,
                                      &out->tree[i]);
        }
        litryn_vector_destroy(&ops[i]);
    }
    return s;
}

/* Whether a tree holds just the pairs of the insertions `ops`, in their order. */
static litryn_result same_pairs(const litryn_key_node *tree, const litryn_vector *ops)
{
    size_t count = 0;
    TRY(litryn_key_tree_check(tree, &count));
    if (count != ops->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_key_op *o = ops->data;
    litryn_key_cursor c;
    litryn_key_cursor_seek(tree, (litryn_key_pair){0}, &c);
    for (size_t i = 0; i < count; ++i, litryn_key_cursor_next(&c))
    {
        const litryn_key_pair *p = litryn_key_cursor_get(&c);
        if (!p || p->key != o[i].pair.key || p->label != o[i].pair.label)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_driver_sequence_check(const litryn_driver_sequence *s)
{
    if (!s)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector ops[INDEX_COUNT];
    TRY(init_ops(s->allocator, ops));
    litryn_result r = flat_keys(&s->chunks, ops);
    for (size_t i = 0; i < INDEX_COUNT; ++i)
    {
        r = r == LITRYN_OK ? same_pairs(s->index.tree[i], &ops[i]) : r;
        litryn_vector_destroy(&ops[i]);
    }
    return r;
}

size_t litryn_driver_sequence_named(const litryn_driver_sequence *s, litryn_u64 identity)
{
    if (!s)
    {
        return SIZE_MAX;
    }
    litryn_key_cursor c;
    litryn_key_cursor_seek(s->index.tree[NODES], (litryn_key_pair){.key = identity}, &c);
    const litryn_key_pair *p = litryn_key_cursor_get(&c);
    /* The least label of the identity's is its first chunk. */
    const entry *e = NULL;
    return p && p->key == identity ? labelled(s, p->label, &e) : SIZE_MAX;
}

size_t litryn_driver_sequence_lookup(const litryn_driver_sequence *s, litryn_u64 key, size_t from,
                                     bool (*accept)(void *user, size_t i, const void *record),
                                     void *user)
{
    if (!s || !accept)
    {
        return SIZE_MAX;
    }
    const litryn_u64 start = from && from < s->chunks.count ? label_of(&s->chunks, from) : 0;
    litryn_key_cursor c;
    litryn_key_cursor_seek(s->index.tree[RECORDS], (litryn_key_pair){.key = key, .label = start},
                           &c);
    for (bool round = false;; litryn_key_cursor_next(&c))
    {
        const litryn_key_pair *p = litryn_key_cursor_get(&c);
        if (!round && start && (!p || p->key != key))
        {
            round = true;
            litryn_key_cursor_seek(s->index.tree[RECORDS], (litryn_key_pair){.key = key}, &c);
            p = litryn_key_cursor_get(&c);
        }
        if (!p || p->key != key || (round && p->label >= start))
        {
            return SIZE_MAX;
        }
        const entry *e = NULL;
        const size_t i = labelled(s, p->label, &e);
        if (e && e->extra && accept(user, i, e->extra->record))
        {
            return i;
        }
    }
}

size_t litryn_driver_sequence_keyed(const litryn_driver_sequence *s, litryn_u64 key, size_t first,
                                    size_t end, size_t *last)
{
    const litryn_blocks *chunks = &s->chunks;
    size_t count = 0;
    litryn_key_pair found = {0};
    if (first < end && first < chunks->count)
    {
        const litryn_key_node *tree = s->index.tree[RECORDS];
        const litryn_key_pair from = {key, first ? label_of(chunks, first) : 0};
        const litryn_key_pair to = {key, end < chunks->count ? label_of(chunks, end) : LABEL_END};
        litryn_key_pair before;
        count = litryn_key_tree_before(tree, to, &found);
        count -= litryn_key_tree_before(tree, from, &before);
    }
    if (last)
    {
        const entry *e;
        *last = count ? labelled(s, found.label, &e) : SIZE_MAX;
    }
    return count;
}

/* The least key at or past `from` in a tree; false for none. */
static bool key_from(const litryn_key_node *tree, litryn_u64 from, litryn_u64 *key)
{
    litryn_key_cursor c;
    litryn_key_cursor_seek(tree, (litryn_key_pair){.key = from}, &c);
    const litryn_key_pair *p = litryn_key_cursor_get(&c);
    *key = p ? p->key : 0;
    return p != NULL;
}

bool litryn_driver_sequence_key_from(const litryn_driver_sequence *s, litryn_u64 from,
                                     litryn_u64 *key)
{
    return key_from(s->index.tree[RECORDS], from, key);
}

static int by_index(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

bool litryn_driver_sequence_name_from(const litryn_driver_sequence *s, litryn_u64 from,
                                      litryn_u64 *name)
{
    return key_from(s->index.tree[READS], from, name);
}

litryn_result litryn_driver_sequence_readers(const litryn_driver_sequence *s, litryn_u64 low,
                                             litryn_u64 high, litryn_vector *chunks)
{
    if (!s || !chunks || chunks->element_size != sizeof(size_t))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (low >= high)
    {
        return LITRYN_OK;
    }
    const size_t first = chunks->length;
    litryn_key_cursor c;
    litryn_key_cursor_seek(s->index.tree[READS], (litryn_key_pair){.key = low}, &c);
    for (const litryn_key_pair *p = litryn_key_cursor_get(&c); p && p->key < high;
         litryn_key_cursor_next(&c), p = litryn_key_cursor_get(&c))
    {
        const entry *e = NULL;
        const size_t chunk = labelled(s, p->label, &e);
        TRY(litryn_vector_append(chunks, &chunk, 1));
    }
    size_t *found = (size_t *)chunks->data + first;
    const size_t n = chunks->length - first;
    if (n > 1)
    {
        qsort(found, n, sizeof(*found), by_index);
    }
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (!kept || found[kept - 1] != found[i])
        {
            found[kept++] = found[i];
        }
    }
    chunks->length = first + kept;
    return LITRYN_OK;
}
