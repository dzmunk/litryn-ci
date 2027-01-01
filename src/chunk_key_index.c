#include "chunk_key_index.h"
#include <stdint.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

#define FANOUT LITRYN_KEY_FANOUT
/* A node other than a root with fewer entries after an edit is merged with a neighbour. */
#define FEWEST (FANOUT / 4u)
#define ALIGN _Alignof(max_align_t)

/* A leaf holds its pairs in `low`; an inner node holds its children, `low[i]` the least pair
 * under child i. `bytes`: what the subtree's nodes hold; `pairs`: how many pairs it has. */
struct litryn_key_node
{
    size_t references, bytes, pairs;
    unsigned height, count; /* Height 0: a leaf. */
    litryn_key_pair low[FANOUT];
    const litryn_key_node *child[]; /* An inner node's FANOUT. */
};

/* A leaf's pair, or a child with its least pair, which the item holds a reference to. */
typedef struct item
{
    litryn_key_pair low;
    const litryn_key_node *child;
} item;

static int order(litryn_key_pair a, litryn_key_pair b)
{
    return a.key != b.key ? (a.key > b.key) - (a.key < b.key)
                          : (a.label > b.label) - (a.label < b.label);
}

int litryn_key_op_order(const void *a, const void *b)
{
    const litryn_key_op *x = a;
    const litryn_key_op *y = b;
    const int c = order(x->pair, y->pair);
    return c ? c : (int)x->insert - (int)y->insert;
}

static size_t node_size(unsigned height)
{
    return sizeof(litryn_key_node) + (height ? FANOUT * sizeof(const litryn_key_node *) : 0);
}

void litryn_key_tree_hold(const litryn_key_node *tree)
{
    if (tree)
    {
        ++((litryn_key_node *)(void *)tree)->references;
    }
}

void litryn_key_tree_drop(litryn_allocator allocator, const litryn_key_node *tree)
{
    litryn_key_node *n = (litryn_key_node *)(void *)tree;
    if (!n || --n->references)
    {
        return;
    }
    for (unsigned i = 0; n->height && i < n->count; ++i)
    {
        litryn_key_tree_drop(allocator, n->child[i]);
    }
    litryn_deallocate(allocator, n, node_size(n->height), ALIGN);
}

size_t litryn_key_tree_bytes(const litryn_key_node *tree)
{
    return tree ? tree->bytes : 0;
}

static void drop_items(litryn_allocator allocator, litryn_vector *items)
{
    const item *it = items->data;
    for (size_t i = 0; i < items->length; ++i)
    {
        litryn_key_tree_drop(allocator, it[i].child);
    }
    items->length = 0;
}

/* Items [0, count) as nodes of `height`, as even as they can be, appended to `out` as items: the
 * items' references the nodes' now. A failure appends nothing, the items keeping theirs. */
static litryn_result cut(litryn_allocator allocator, unsigned height, const item *items,
                         size_t count, litryn_vector *out)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    const size_t pieces = (count + FANOUT - 1) / FANOUT;
    const size_t first = out->length;
    if (pieces > SIZE_MAX - first)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(out, first + pieces));
    item *made = (item *)out->data + first;
    for (size_t k = 0; k < pieces; ++k)
    {
        litryn_key_node *q = NULL;
        const litryn_result s = litryn_allocate(allocator, node_size(height), ALIGN, (void **)&q);
        if (s != LITRYN_OK)
        {
            for (size_t j = 0; j < k; ++j)
            {
                litryn_deallocate(allocator, (void *)made[j].child, node_size(height), ALIGN);
            }
            return s;
        }
        made[k].child = q;
    }
    size_t at = 0;
    for (size_t k = 0; k < pieces; ++k)
    {
        litryn_key_node *q = (litryn_key_node *)(void *)made[k].child;
        const size_t n = count / pieces + (k < count % pieces);
        q->references = 1;
        q->bytes = node_size(height);
        q->pairs = height ? 0 : n;
        q->height = height;
        q->count = (unsigned)n;
        for (size_t i = 0; i < n; ++i, ++at)
        {
            q->low[i] = items[at].low;
            if (height)
            {
                q->child[i] = items[at].child;
                q->bytes += items[at].child->bytes;
                q->pairs += items[at].child->pairs;
            }
        }
        made[k].low = q->low[0];
    }
    out->length = first + pieces;
    return LITRYN_OK;
}

/* A leaf's pairs (none for NULL) with the ops applied, as leaves appended to `out`; `merged`
 * holds the pairs meanwhile. */
static litryn_result apply_leaf(litryn_allocator allocator, const litryn_key_node *n,
                                const litryn_key_op *ops, size_t m, litryn_vector *merged,
                                litryn_vector *out)
{
    const size_t count = n ? n->count : 0;
    if (m > SIZE_MAX / 2 - count)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(merged, count + m));
    item *it = merged->data;
    size_t i = 0;
    size_t j = 0;
    size_t k = 0;
    while (i < count || j < m)
    {
        const int c = i == count ? 1 : j == m ? -1 : order(n->low[i], ops[j].pair);
        if (c < 0)
        {
            it[k++] = (item){.low = n->low[i++]};
        }
        else if (c > 0 && ops[j].insert)
        {
            it[k++] = (item){.low = ops[j++].pair};
        }
        else if (c == 0 && !ops[j].insert)
        {
            ++i;
            ++j;
        }
        else
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A pair removed it lacks, or put in again. */
        }
    }
    return cut(allocator, 0, it, k, out);
}

/* Children of `height` (items) none with fewer than FEWEST entries while more than one is left:
 * one with fewer is cut again with a neighbour, once their own children are mended the same way,
 * as the only one a node was left with may have as few. A failure leaves them as they were. */
static litryn_result mend(litryn_allocator allocator, litryn_allocator scratch, unsigned height,
                          litryn_vector *kids)
{
    litryn_vector both;
    litryn_vector cuts;
    TRY(litryn_vector_init(&both, scratch, sizeof(item), _Alignof(item)));
    TRY(litryn_vector_init(&cuts, scratch, sizeof(item), _Alignof(item)));
    litryn_result s = LITRYN_OK;
    size_t j = 0;
    while (s == LITRYN_OK && kids->length > 1 && j < kids->length)
    {
        item *k = kids->data;
        if (k[j].child->count >= FEWEST)
        {
            ++j;
            continue;
        }
        const size_t at = j + 1 < kids->length ? j : j - 1;
        const litryn_key_node *pair[2] = {k[at].child, k[at + 1].child};
        both.length = 0;
        cuts.length = 0;
        s = litryn_vector_reserve(&both, (size_t)pair[0]->count + pair[1]->count);
        for (int h = 0; s == LITRYN_OK && h < 2; ++h)
        {
            for (unsigned i = 0; i < pair[h]->count; ++i)
            {
                const litryn_key_node *c = height ? pair[h]->child[i] : NULL;
                litryn_key_tree_hold(c);
                ((item *)both.data)[both.length++] = (item){.low = pair[h]->low[i], .child = c};
            }
        }
        s = s == LITRYN_OK && height ? mend(allocator, scratch, height - 1, &both) : s;
        s = s == LITRYN_OK ? cut(allocator, height, both.data, both.length, &cuts) : s;
        if (s != LITRYN_OK)
        {
            drop_items(allocator, &both);
            break;
        }
        litryn_key_tree_drop(allocator, pair[0]);
        litryn_key_tree_drop(allocator, pair[1]);
        const item *c = cuts.data;
        k[at] = c[0];
        if (cuts.length == 2)
        {
            k[at + 1] = c[1];
        }
        else
        {
            memmove(k + at + 1, k + at + 2, (kids->length - at - 2) * sizeof(item));
            --kids->length;
        }
        j = at;
    }
    litryn_vector_destroy(&both);
    litryn_vector_destroy(&cuts);
    return s;
}

/* Node `n` with the ops (all of those under it) applied, as nodes of its height appended to `out`
 * as items. A failure appends nothing. */
static litryn_result apply(litryn_allocator allocator, litryn_allocator scratch,
                           const litryn_key_node *n, const litryn_key_op *ops, size_t m,
                           litryn_vector *out)
{
    litryn_vector kids;
    TRY(litryn_vector_init(&kids, scratch, sizeof(item), _Alignof(item)));
    litryn_result s = LITRYN_OK;
    if (!n->height)
    {
        s = apply_leaf(allocator, n, ops, m, &kids, out);
        litryn_vector_destroy(&kids);
        return s;
    }
    size_t o = 0;
    for (unsigned c = 0; s == LITRYN_OK && c < n->count; ++c)
    {
        size_t e = m;
        if (c + 1 < n->count)
        {
            for (e = o; e < m && order(ops[e].pair, n->low[c + 1]) < 0; ++e)
            {
            }
        }
        if (e == o)
        {
            const item kept = {.low = n->low[c], .child = n->child[c]};
            s = litryn_vector_append(&kids, &kept, 1);
            if (s == LITRYN_OK)
            {
                litryn_key_tree_hold(kept.child);
            }
        }
        else
        {
            s = apply(allocator, scratch, n->child[c], ops + o, e - o, &kids);
        }
        o = e;
    }
    s = s == LITRYN_OK ? mend(allocator, scratch, n->height - 1, &kids) : s;
    s = s == LITRYN_OK ? cut(allocator, n->height, kids.data, kids.length, out) : s;
    if (s != LITRYN_OK)
    {
        drop_items(allocator, &kids);
    }
    litryn_vector_destroy(&kids);
    return s;
}

/* The nodes of `height` in `level` under one root: parents cut over them until one is left, and
 * a root of one child replaced by it. */
static litryn_result grow(litryn_allocator allocator, litryn_allocator scratch, unsigned height,
                          litryn_vector *level, const litryn_key_node **out)
{
    litryn_vector up;
    TRY(litryn_vector_init(&up, scratch, sizeof(item), _Alignof(item)));
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && level->length > 1)
    {
        up.length = 0;
        s = cut(allocator, height + 1, level->data, level->length, &up);
        if (s == LITRYN_OK)
        {
            ++height;
            const litryn_vector swap = *level;
            *level = up;
            up = swap;
            up.length = 0; /* Their references are the parents' now. */
        }
    }
    litryn_vector_destroy(&up);
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_key_node *root = level->length ? ((const item *)level->data)[0].child : NULL;
    level->length = 0;
    while (root && root->height && root->count == 1)
    {
        const litryn_key_node *only = root->child[0];
        litryn_key_tree_hold(only);
        litryn_key_tree_drop(allocator, root);
        root = only;
    }
    *out = root;
    return LITRYN_OK;
}

litryn_result litryn_key_tree_apply(litryn_allocator allocator, litryn_allocator scratch,
                                    const litryn_key_node *tree, const litryn_key_op *ops,
                                    size_t count, const litryn_key_node **out)
{
    if (!out || (count && !ops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!count)
    {
        litryn_key_tree_hold(tree);
        *out = tree;
        return LITRYN_OK;
    }
    litryn_vector level;
    litryn_vector merged;
    TRY(litryn_vector_init(&level, scratch, sizeof(item), _Alignof(item)));
    TRY(litryn_vector_init(&merged, scratch, sizeof(item), _Alignof(item)));
    litryn_result s = tree ? apply(allocator, scratch, tree, ops, count, &level)
                           : apply_leaf(allocator, NULL, ops, count, &merged, &level);
    s = s == LITRYN_OK ? grow(allocator, scratch, tree ? tree->height : 0, &level, out) : s;
    if (s != LITRYN_OK)
    {
        drop_items(allocator, &level);
    }
    litryn_vector_destroy(&level);
    litryn_vector_destroy(&merged);
    return s;
}

/* The subtree's pairs counted into *count, each after *last (when `any`), its fill, its least pairs
 * and how many it has as stated; its bytes in *bytes. */
static litryn_result check(const litryn_key_node *n, unsigned height, bool root,
                           litryn_key_pair *last, bool *any, size_t *count, size_t *bytes)
{
    if (n->height != height || !n->count || n->count > FANOUT || (!root && n->count < FEWEST) ||
        !n->references)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t held = node_size(height);
    const size_t before = *count;
    for (unsigned i = 0; i < n->count; ++i)
    {
        if (!height)
        {
            if (*any && order(*last, n->low[i]) >= 0)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *last = n->low[i];
            *any = true;
            ++*count;
            continue;
        }
        const litryn_key_node *c = n->child[i];
        if (!c || order(c->low[0], n->low[i]) != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t under = 0;
        TRY(check(c, height - 1, false, last, any, count, &under));
        held += under;
    }
    if (held != n->bytes || *count - before != n->pairs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = held;
    return LITRYN_OK;
}

litryn_result litryn_key_tree_check(const litryn_key_node *tree, size_t *count)
{
    if (!count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    if (!tree)
    {
        return LITRYN_OK;
    }
    if (tree->height >= LITRYN_KEY_DEPTH || (tree->height && tree->count < 2))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_key_pair last = {0};
    bool any = false;
    size_t bytes = 0;
    return check(tree, tree->height, true, &last, &any, count, &bytes);
}

/* The first entry of `n` whose pair is not less than `at`. */
static unsigned first_not_less(const litryn_key_node *n, litryn_key_pair at)
{
    unsigned lo = 0;
    unsigned hi = n->count;
    while (lo < hi)
    {
        const unsigned mid = lo + (hi - lo) / 2;
        if (order(n->low[mid], at) < 0)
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

size_t litryn_key_tree_before(const litryn_key_node *tree, litryn_key_pair at,
                              litryn_key_pair *last)
{
    size_t before = 0;
    for (const litryn_key_node *n = tree; n;)
    {
        const unsigned i = first_not_less(n, at);
        if (!i)
        {
            break; /* A root's least pair: below it one less leads on. */
        }
        if (!n->height)
        {
            *last = n->low[i - 1];
            return before + i;
        }
        for (unsigned k = 0; k + 1 < i; ++k)
        {
            before += n->child[k]->pairs;
        }
        n = n->child[i - 1];
    }
    return before;
}

void litryn_key_cursor_seek(const litryn_key_node *tree, litryn_key_pair at, litryn_key_cursor *c)
{
    c->depth = 0;
    if (!tree || tree->height >= LITRYN_KEY_DEPTH)
    {
        return;
    }
    const litryn_key_node *n = tree;
    for (size_t d = 0;; ++d)
    {
        c->path[d] = n;
        const unsigned i = first_not_less(n, at);
        if (!n->height)
        {
            c->depth = d + 1;
            c->at[d] = i;
            if (i == n->count)
            {
                /* Past this leaf: on at the next one's first pair. */
                c->at[d] = i - 1;
                litryn_key_cursor_next(c);
            }
            return;
        }
        /* The last child whose least pair is less than `at`: the first not less is in it, or
         * first in the next. */
        c->at[d] = i ? i - 1 : 0;
        n = n->child[c->at[d]];
    }
}

const litryn_key_pair *litryn_key_cursor_get(const litryn_key_cursor *c)
{
    return c->depth ? &c->path[c->depth - 1]->low[c->at[c->depth - 1]] : NULL;
}

void litryn_key_cursor_next(litryn_key_cursor *c)
{
    size_t d = c->depth;
    while (d && ++c->at[d - 1] == c->path[d - 1]->count)
    {
        --d;
    }
    if (!d)
    {
        c->depth = 0;
        return;
    }
    for (; d < c->depth; ++d)
    {
        c->path[d] = c->path[d - 1]->child[c->at[d - 1]];
        c->at[d] = 0;
    }
}
