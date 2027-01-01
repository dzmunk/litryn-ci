#include "syntax_internal.h"
#include <assert.h>
#include <string.h>

static litryn_block_metric measure_syntax(const void *entry)
{
    const litryn_syntax_record *r = entry;
    litryn_block_metric m = {
        .sum = {0, 0, 0, 0},
        .minimum = SIZE_MAX,
    };
    if (r->type == LITRYN_SYNTAX_RECORD_NODE)
    {
        m.sum[0] = r->as.node.owns_bytes ? r->as.node.length : 0;
        m.sum[1] = 1;
        m.sum[3] = r->as.node.children;
        m.minimum = r->as.node.depth;
        if (r->as.node.metadata)
        {
            m.flags = litryn_syntax_metadata_flag(r->as.node.depth);
        }
    }
    else if (r->type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
    {
        m.sum[2] = 1;
    }
    return m;
}

litryn_result litryn_syntax_storage_init(litryn_syntax_tree *t, litryn_allocator a)
{
    litryn_result result;
    *t = (litryn_syntax_tree){0};
    t->allocator = a;
    t->root = LITRYN_SYNTAX_NONE;
    result = litryn_blocks_init(&t->records, a, sizeof(litryn_syntax_record), measure_syntax);
    if (result == LITRYN_OK)
    {
        result = litryn_tokens_init(&t->ledger, a);
    }
    return result;
}

void litryn_syntax_storage_destroy(litryn_syntax_tree *t)
{
    litryn_blocks_destroy(&t->records);
    litryn_blocks_destroy(&t->ledger);
}

static litryn_result litryn_syntax_table_init(litryn_syntax_table *table,
                                              litryn_allocator allocator, size_t entry_size)
{
    *table = (litryn_syntax_table){.allocator = allocator, .entry_size = entry_size};
    return litryn_vector_init(&table->blocks, allocator, sizeof(unsigned char *),
                              _Alignof(unsigned char *));
}

static void litryn_syntax_table_destroy(litryn_syntax_table *table)
{
    unsigned char **blocks = table->blocks.data;
    for (size_t i = 0; i < table->blocks.length; ++i)
    {
        litryn_deallocate(table->allocator, blocks[i],
                          LITRYN_SYNTAX_TABLE_BLOCK * table->entry_size, _Alignof(max_align_t));
    }
    litryn_vector_destroy(&table->blocks);
    table->length = 0;
}

litryn_result litryn_syntax_table_append(litryn_syntax_table *table, const void *entry)
{
    const size_t block = table->length >> LITRYN_SYNTAX_TABLE_SHIFT;
    if (table->length == SIZE_MAX || table->entry_size > SIZE_MAX / LITRYN_SYNTAX_TABLE_BLOCK)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (block == table->blocks.length)
    {
        /* A block kept from before a roll back is filled again; else a new one. */
        void *memory = NULL;
        litryn_result result =
            litryn_allocate(table->allocator, LITRYN_SYNTAX_TABLE_BLOCK * table->entry_size,
                            _Alignof(max_align_t), &memory);
        if (result != LITRYN_OK)
        {
            return result;
        }
        result = litryn_vector_append(&table->blocks, &memory, 1);
        if (result != LITRYN_OK)
        {
            litryn_deallocate(table->allocator, memory,
                              LITRYN_SYNTAX_TABLE_BLOCK * table->entry_size, _Alignof(max_align_t));
            return result;
        }
    }
    memcpy(litryn_syntax_table_at(table, table->length), entry, table->entry_size);
    ++table->length;
    return LITRYN_OK;
}

litryn_result litryn_syntax_builder_init(litryn_syntax_builder *b, litryn_allocator a)
{
    litryn_result r;
    *b = (litryn_syntax_builder){0};
    b->allocator = a;
    b->root = LITRYN_SYNTAX_NONE;
    r = litryn_syntax_table_init(&b->nodes, a, sizeof(litryn_syntax_node_record));
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_table_init(&b->diagnostics, a, sizeof(litryn_syntax_diagnostic));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_syntax_table_init(&b->checkpoints, a, sizeof(litryn_syntax_checkpoint));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&b->lookahead, a, sizeof(litryn_syntax_lookahead),
                               _Alignof(litryn_syntax_lookahead));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&b->runs, a, sizeof(litryn_syntax_run), _Alignof(litryn_syntax_run));
    }
    return r;
}

void litryn_syntax_builder_destroy(litryn_syntax_builder *b)
{
    litryn_syntax_table_destroy(&b->nodes);
    litryn_syntax_table_destroy(&b->diagnostics);
    litryn_syntax_table_destroy(&b->checkpoints);
    litryn_vector_destroy(&b->lookahead);
    litryn_vector_destroy(&b->runs);
}

/* What the freeze keeps of each node while it walks the subtree twice: its first diagnostic
 * (diagnostics of one node are linked through `links`), and the records and nodes its subtree
 * writes. */
typedef struct freeze_node
{
    size_t diagnostic, entries, nodes;
} freeze_node;

/* The node after `id` in preorder within `root`'s subtree, its depth moved to match; NONE at the
 * end. `close` is called on each node whose subtree ends on the way. */
static size_t preorder_next(const litryn_syntax_builder *b, size_t root, size_t id, size_t *depth,
                            void (*close)(void *, size_t), void *user)
{
    const litryn_syntax_node_record *n = litryn_syntax_table_at(&b->nodes, id);
    if (!n->kept && n->first_child != LITRYN_SYNTAX_NONE)
    {
        ++*depth;
        return n->first_child;
    }
    for (;;)
    {
        n = litryn_syntax_table_at(&b->nodes, id);
        if (close)
        {
            close(user, id);
        }
        if (id == root)
        {
            return LITRYN_SYNTAX_NONE;
        }
        if (n->next_sibling != LITRYN_SYNTAX_NONE)
        {
            return n->next_sibling;
        }
        id = n->parent;
        --*depth;
    }
}

/* The first walk's tally: each node's records and nodes from where its subtree starts. */
typedef struct freeze_tally
{
    freeze_node *nodes;
    size_t entries, count;
} freeze_tally;

static void tally_close(void *user, size_t id)
{
    freeze_tally *t = user;
    t->nodes[id].entries = t->entries - t->nodes[id].entries;
    t->nodes[id].nodes = t->count - t->nodes[id].nodes;
}

/* The run of the last tree that kept node `n` stands for, written from entry `at` on. */
static litryn_syntax_run kept_run(const litryn_syntax_tree *last,
                                  const litryn_syntax_node_record *n, size_t at)
{
    const size_t body = litryn_syntax_parent_entry(last, n->first_child);
    size_t outside[LITRYN_BLOCK_METRICS];
    size_t before[LITRYN_BLOCK_METRICS];
    size_t past[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&last->records, body, outside);
    litryn_blocks_prefix(&last->records, n->first_child, before);
    litryn_blocks_prefix(&last->records, n->last_child, past);
    return (litryn_syntax_run){.old_first = n->first_child,
                               .old_end = n->last_child,
                               .new_first = at,
                               .nodes = past[1] - before[1],
                               .old_start = before[0],
                               .new_start = n->info.start,
                               .length = n->info.length,
                               .old_body = body,
                               .body_start = outside[0]};
}

/* The last tree's records [first, end), children that stood at one depth, at `depth` now: their
 * blocks shared where that is the same. */
static litryn_result keep_records(litryn_blocks *out, const litryn_syntax_tree *last, size_t first,
                                  size_t end, size_t depth)
{
    const size_t was = litryn_syntax_record_at(last, first)->as.node.depth;
    litryn_result result = LITRYN_OK;
    if (was == depth)
    {
        return litryn_blocks_share(out, &last->records, first, end - first);
    }
    for (size_t at = first; result == LITRYN_OK && at < end; ++at)
    {
        litryn_syntax_record r = *litryn_syntax_record_at(last, at);
        if (r.type == LITRYN_SYNTAX_RECORD_NODE)
        {
            r.as.node.depth = r.as.node.depth - was + depth;
        }
        result = litryn_blocks_append(out, &r);
    }
    return result;
}

/* Writes `root`'s subtree in preorder straight into `out`: each node's record, then its
 * checkpoint and its diagnostics. A first walk counts each subtree's records and nodes, so every
 * record is complete when it is appended; the builder's nodes' `serial` is each one's record,
 * counted from the first this freeze writes. */
litryn_result litryn_syntax_freeze(litryn_blocks *out, litryn_syntax_builder *b, size_t root,
                                   size_t depth)
{
    litryn_vector frame = {0};
    litryn_vector links = {0};
    const size_t node_count = b->nodes.length;
    const size_t diagnostic_count = b->diagnostics.length;
    litryn_result result =
        litryn_vector_init(&frame, b->allocator, sizeof(freeze_node), _Alignof(freeze_node));
    if (result == LITRYN_OK)
    {
        result = litryn_vector_init(&links, b->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_reserve_exact(&frame, node_count);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_vector_reserve_exact(&links, diagnostic_count);
    }
    if (result != LITRYN_OK)
    {
        goto done;
    }
    frame.length = node_count;
    links.length = diagnostic_count;
    freeze_node *nodes = frame.data;
    size_t *next = links.data;
    for (size_t i = 0; i < node_count; ++i)
    {
        nodes[i].diagnostic = LITRYN_SYNTAX_NONE;
    }
    for (size_t i = diagnostic_count; i != 0; --i)
    {
        const size_t owner =
            ((const litryn_syntax_diagnostic *)litryn_syntax_table_at(&b->diagnostics, i - 1))
                ->node;
        next[i - 1] = nodes[owner].diagnostic;
        nodes[owner].diagnostic = i - 1;
    }
    /* First walk: how many records and nodes each subtree writes. */
    freeze_tally tally = {.nodes = nodes};
    for (size_t id = root, at = depth; id != LITRYN_SYNTAX_NONE && result == LITRYN_OK;
         id = preorder_next(b, root, id, &at, tally_close, &tally))
    {
        const litryn_syntax_node_record *n = litryn_syntax_table_at(&b->nodes, id);
        nodes[id].entries = tally.entries;
        nodes[id].nodes = tally.count;
        if (n->kept)
        {
            const litryn_syntax_run run = kept_run(b->last, n, tally.entries);
            result = litryn_vector_append(&b->runs, &run, 1);
            tally.entries += run.old_end - run.old_first;
            tally.count += run.nodes;
            continue;
        }
        ++tally.count;
        tally.entries += n->checkpoint != LITRYN_SYNTAX_NONE ? 2u : 1u;
        for (size_t i = nodes[id].diagnostic; i != LITRYN_SYNTAX_NONE; i = next[i])
        {
            ++tally.entries;
        }
    }
    /* Second walk: each record complete, appended in order. */
    size_t written = 0;
    for (size_t id = root, at = depth; id != LITRYN_SYNTAX_NONE && result == LITRYN_OK;
         id = preorder_next(b, root, id, &at, NULL, NULL))
    {
        litryn_syntax_node_record *n = litryn_syntax_table_at(&b->nodes, id);
        litryn_syntax_record r = {0};
        size_t own = n->checkpoint != LITRYN_SYNTAX_NONE ? 1u : 0u;
        if (n->kept)
        {
            written += n->last_child - n->first_child;
            result = keep_records(out, b->last, n->first_child, n->last_child, at);
            continue;
        }
        for (size_t i = nodes[id].diagnostic; i != LITRYN_SYNTAX_NONE; i = next[i])
        {
            ++own;
        }
        r.type = LITRYN_SYNTAX_RECORD_NODE;
        r.as.node.length = n->info.length;
        r.as.node.entries = nodes[id].entries;
        r.as.node.nodes = nodes[id].nodes;
        r.as.node.children = n->info.child_count;
        r.as.node.metadata = own;
        r.as.node.depth = at;
        r.as.node.kind = n->info.kind;
        r.as.node.flags = n->info.flags;
        if (litryn_syntax_is_body(n->info.kind))
        {
            r.as.node.closing_indent = n->closing_indent;
            r.as.node.closing_wrong = n->closing_wrong;
        }
        else
        {
            r.as.node.expected = n->info.expected;
        }
        r.as.node.expected_byte = n->info.expected_byte;
        r.as.node.last_child = n->next_sibling == LITRYN_SYNTAX_NONE;
        r.as.node.owns_bytes = n->info.child_count == 0 && n->info.length != 0;
        n->serial = written++;
        result = litryn_blocks_append(out, &r);
        if (result == LITRYN_OK && n->checkpoint != LITRYN_SYNTAX_NONE)
        {
            r = (litryn_syntax_record){0};
            r.type = LITRYN_SYNTAX_RECORD_CHECKPOINT;
            r.as.checkpoint = *(const litryn_syntax_checkpoint *)litryn_syntax_table_at(
                &b->checkpoints, n->checkpoint);
            result = litryn_blocks_append(out, &r);
            ++written;
        }
        for (size_t i = nodes[id].diagnostic; i != LITRYN_SYNTAX_NONE && result == LITRYN_OK;
             i = next[i])
        {
            const litryn_syntax_diagnostic *d = litryn_syntax_table_at(&b->diagnostics, i);
            r = (litryn_syntax_record){0};
            r.type = LITRYN_SYNTAX_RECORD_DIAGNOSTIC;
            r.as.diagnostic.code = d->code;
            r.as.diagnostic.offset = d->start - n->info.start;
            r.as.diagnostic.length = d->length;
            result = litryn_blocks_append(out, &r);
            ++written;
        }
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_finish(out);
    }
done:
    litryn_vector_destroy(&frame);
    litryn_vector_destroy(&links);
    return result;
}

litryn_result litryn_syntax_tree_create(litryn_allocator a, litryn_syntax_tree **out)
{
    void *memory = NULL;
    litryn_syntax_tree *t;
    litryn_result result;
    if (out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    result = litryn_allocate(a, sizeof(*t), _Alignof(litryn_syntax_tree), &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    t = memory;
    result = litryn_syntax_storage_init(t, a);
    if (result != LITRYN_OK)
    {
        litryn_syntax_tree_destroy(t);
        return result;
    }
    *out = t;
    return LITRYN_OK;
}

void litryn_syntax_tree_destroy(litryn_syntax_tree *t)
{
    if (t != NULL)
    {
        const litryn_allocator a = t->allocator;
        litryn_syntax_storage_destroy(t);
        litryn_deallocate(a, t, sizeof(*t), _Alignof(litryn_syntax_tree));
    }
}

litryn_result litryn_syntax_tree_hold(litryn_syntax_tree *tree, litryn_syntax_tree **out)
{
    litryn_syntax_tree *held = NULL;
    litryn_blocks records = {0};
    litryn_blocks ledger = {0};
    litryn_result result = litryn_syntax_tree_create(tree->allocator, &held);
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_init_shared(&records, &tree->records);
    }
    if (result == LITRYN_OK)
    {
        result = litryn_blocks_init_shared(&ledger, &tree->ledger);
    }
    if (result != LITRYN_OK)
    {
        litryn_blocks_destroy(&records);
        litryn_blocks_destroy(&ledger);
        litryn_syntax_tree_destroy(held);
        return result;
    }
    litryn_syntax_tree_exchange(tree, held);
    litryn_syntax_storage_destroy(tree);
    *tree = *held;
    tree->records = records;
    tree->ledger = ledger;
    *out = held;
    return LITRYN_OK;
}

void litryn_syntax_tree_exchange(litryn_syntax_tree *a, litryn_syntax_tree *b)
{
    const litryn_syntax_tree was = *a;
    *a = *b;
    *b = was;
}

litryn_u64 litryn_syntax_tree_source_revision(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->source_revision;
}

size_t litryn_syntax_tree_source_length(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->source_length;
}

size_t litryn_syntax_tree_node_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->records.total[1];
}

size_t litryn_syntax_tree_root(const litryn_syntax_tree *t)
{
    return t == NULL ? LITRYN_SYNTAX_NONE : t->root;
}

size_t litryn_syntax_tree_ledger_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->ledger.count;
}

size_t litryn_syntax_tree_diagnostic_count(const litryn_syntax_tree *t)
{
    return t == NULL ? 0 : t->records.total[2];
}

size_t litryn_syntax_entry(const litryn_syntax_tree *t, size_t id)
{
    return litryn_blocks_find(&t->records, 1, id);
}

const litryn_syntax_record *litryn_syntax_record_at(const litryn_syntax_tree *t, size_t e)
{
    return litryn_blocks_get(&t->records, e);
}

const litryn_syntax_checkpoint *litryn_syntax_checkpoint_at(const litryn_syntax_tree *t, size_t e)
{
    const litryn_syntax_record *r = litryn_syntax_record_at(t, e);
    if (r->as.node.metadata != 0)
    {
        r = litryn_syntax_record_at(t, e + 1);
        if (r->type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
        {
            return &r->as.checkpoint;
        }
    }
    return NULL;
}

size_t litryn_syntax_parent_entry(const litryn_syntax_tree *t, size_t entry)
{
    const size_t depth = litryn_syntax_record_at(t, entry)->as.node.depth;
    if (depth == 0)
    {
        return LITRYN_SYNTAX_NONE;
    }
    return litryn_blocks_find_previous_minimum(&t->records, entry, depth);
}

static size_t entry_node(const litryn_syntax_tree *t, size_t e)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&t->records, e, prefix);
    return prefix[1];
}

/* The node and its byte position, from the same descent to its record. */
static const litryn_syntax_record *node_at(const litryn_syntax_tree *t, size_t id, size_t *start)
{
    litryn_blocks_place p;
    litryn_blocks_place_of(&t->records, 1, id, &p);
    *start = p.prefix[0];
    return (const litryn_syntax_record *)p.run + (p.index - p.first);
}

static size_t sibling_of(const litryn_syntax_record *r, size_t id)
{
    return r->as.node.last_child ? LITRYN_SYNTAX_NONE : id + r->as.node.nodes;
}

/* What a node's record says of it, begun at byte `start`. */
static litryn_syntax_node_info record_info(const litryn_syntax_tree *t,
                                           const litryn_syntax_record *r, size_t start, bool slices)
{
    litryn_syntax_node_info info = {0};
    info.kind = r->as.node.kind;
    info.flags = r->as.node.flags;
    info.start = start;
    info.length = r->as.node.length;
    info.child_count = r->as.node.children;
    info.expected =
        litryn_syntax_is_body(r->as.node.kind) ? LITRYN_SYNTAX_EXPECT_NOTHING : r->as.node.expected;
    info.expected_byte = r->as.node.expected_byte;
    if (!slices || !r->as.node.owns_bytes)
    {
        return info;
    }
    if (info.length == 1)
    {
        info.slice_count = 1;
    }
    else
    {
        const size_t first = litryn_blocks_find(&t->ledger, 0, info.start);
        const size_t last = litryn_blocks_find(&t->ledger, 0, info.start + info.length - 1);
        info.slice_count = last - first + 1;
    }
    return info;
}

litryn_result litryn_syntax_read_node(const litryn_syntax_tree *t, size_t id,
                                      litryn_syntax_node_info *out, size_t *next, bool slices)
{
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t start;
    const litryn_syntax_record *r = node_at(t, id, &start);
    *out = record_info(t, r, start, slices);
    if (next)
    {
        *next = sibling_of(r, id);
    }
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_node(const litryn_syntax_tree *t, size_t id,
                                      litryn_syntax_node_info *out)
{
    return litryn_syntax_read_node(t, id, out, NULL, true);
}

litryn_result litryn_syntax_walk_begin(const litryn_syntax_tree *t, size_t id,
                                       litryn_syntax_walk *out)
{
    if (t == NULL || out == NULL || id > t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_syntax_walk){.tree = t, .id = id, .ended = id == t->records.total[1]};
    if (out->ended)
    {
        return LITRYN_OK;
    }
    litryn_blocks_place p;
    litryn_blocks_place_of(&t->records, 1, id, &p);
    out->start = p.prefix[0];
    return litryn_blocks_cursor_begin(&t->records, p.index, &out->records);
}

bool litryn_syntax_walk_next(litryn_syntax_walk *w, litryn_syntax_node_info *out,
                             size_t *first_child, size_t *next_sibling)
{
    const litryn_syntax_record *r = NULL;
    while (!w->ended && (r = litryn_blocks_cursor_get(&w->records)) != NULL &&
           r->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        w->ended = !litryn_blocks_cursor_next(&w->records); /* A diagnostic or checkpoint. */
    }
    if (w->ended || r == NULL)
    {
        w->ended = true;
        return false;
    }
    *out = record_info(w->tree, r, w->start, true);
    w->start += r->as.node.owns_bytes ? r->as.node.length : 0;
    *first_child = litryn_syntax_first_of(w->id, r->as.node.children);
    *next_sibling = sibling_of(r, w->id);
    ++w->id;
    w->ended = !litryn_blocks_cursor_next(&w->records);
    return true;
}

litryn_result litryn_syntax_tree_first_child(const litryn_syntax_tree *t, size_t id, size_t *out)
{
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r = litryn_syntax_record_at(t, litryn_syntax_entry(t, id));
    *out = litryn_syntax_first_of(id, r->as.node.children);
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_next_sibling(const litryn_syntax_tree *t, size_t id, size_t *out)
{
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || id >= t->records.total[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    r = litryn_syntax_record_at(t, litryn_syntax_entry(t, id));
    *out = sibling_of(r, id);
    return LITRYN_OK;
}

/* The last node before entry `before` at most `depth` deep: the child, that deep, of the node one
 * less deep that holds the entry before `before`, or that node where no child of its stands
 * there. */
static size_t node_before(const litryn_syntax_tree *t, size_t before, size_t depth)
{
    return litryn_blocks_find_previous_minimum(&t->records, before, (uint64_t)depth + 1);
}

size_t litryn_syntax_child_reaching(const litryn_syntax_tree *t, size_t id, size_t at)
{
    if (t == NULL || id >= t->records.total[1])
    {
        return LITRYN_SYNTAX_NONE;
    }
    size_t start;
    const litryn_syntax_record *r = node_at(t, id, &start);
    if (r->as.node.children == 0 || (at > start && at - start > r->as.node.length))
    {
        return LITRYN_SYNTAX_NONE;
    }
    if (at <= start)
    {
        return id + 1;
    }
    /* The one holding the byte before `at`: those before it end sooner. */
    const size_t leaf = litryn_blocks_find(&t->records, 0, at - 1);
    return entry_node(t, node_before(t, leaf + 1, r->as.node.depth + 1));
}

size_t litryn_syntax_last_child(const litryn_syntax_tree *t, size_t id)
{
    if (t == NULL || id >= t->records.total[1])
    {
        return LITRYN_SYNTAX_NONE;
    }
    const size_t e = litryn_syntax_entry(t, id);
    const litryn_syntax_record *r = litryn_syntax_record_at(t, e);
    return r->as.node.children == 0
               ? LITRYN_SYNTAX_NONE
               : entry_node(t, node_before(t, e + r->as.node.entries, r->as.node.depth + 1));
}

size_t litryn_syntax_previous_sibling(const litryn_syntax_tree *t, size_t id)
{
    if (t == NULL || id >= t->records.total[1])
    {
        return LITRYN_SYNTAX_NONE;
    }
    const size_t e = litryn_syntax_entry(t, id);
    const size_t depth = litryn_syntax_record_at(t, e)->as.node.depth;
    if (depth == 0)
    {
        return LITRYN_SYNTAX_NONE;
    }
    const size_t before = node_before(t, e, depth);
    return litryn_syntax_record_at(t, before)->as.node.depth == depth ? entry_node(t, before)
                                                                      : LITRYN_SYNTAX_NONE;
}

bool litryn_syntax_literal_lines(const litryn_syntax_tree *t, size_t id, size_t *start, size_t *end)
{
    litryn_syntax_node_info info;
    litryn_syntax_node_info opener;
    litryn_syntax_node_info closer;
    const size_t last = litryn_syntax_last_child(t, id);
    if (litryn_syntax_tree_node(t, id, &info) != LITRYN_OK || info.kind != LITRYN_SYNTAX_LITERAL ||
        litryn_syntax_tree_node(t, litryn_syntax_first_of(id, info.child_count), &opener) !=
            LITRYN_OK ||
        litryn_syntax_tree_node(t, last, &closer) != LITRYN_OK)
    {
        return false;
    }
    *start = opener.start + opener.length;
    *end = closer.start;
    if (*start < *end &&
        litryn_syntax_tree_node(t, litryn_syntax_child_reaching(t, id, *start + 1), &info) ==
            LITRYN_OK &&
        info.kind == LITRYN_SYNTAX_TRIVIA)
    {
        *start += info.length;
    }
    if (*start < *end &&
        litryn_syntax_tree_node(t, litryn_syntax_previous_sibling(t, last), &info) == LITRYN_OK &&
        info.kind == LITRYN_SYNTAX_TRIVIA)
    {
        *end = info.start;
    }
    return true;
}

litryn_result litryn_syntax_tree_slice(const litryn_syntax_tree *t, size_t id, size_t index,
                                       litryn_syntax_slice *out)
{
    litryn_syntax_node_info n;
    litryn_syntax_slice slice;
    litryn_token token;
    size_t end;
    if (out == NULL || litryn_syntax_tree_node(t, id, &n) != LITRYN_OK || index >= n.slice_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    slice.token_index = litryn_blocks_find(&t->ledger, 0, n.start) + index;
    token = litryn_tokens_get(&t->ledger, slice.token_index);
    slice.start = token.start > n.start ? token.start : n.start;
    end = token.start + token.length < n.start + n.length ? token.start + token.length
                                                          : n.start + n.length;
    slice.length = end - slice.start;
    *out = slice;
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_ledger_token(const litryn_syntax_tree *t, size_t index,
                                              litryn_token *out)
{
    if (t == NULL || out == NULL || index >= t->ledger.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = litryn_tokens_get(&t->ledger, index);
    return LITRYN_OK;
}

litryn_result litryn_syntax_tree_diagnostic(const litryn_syntax_tree *t, size_t index,
                                            litryn_syntax_diagnostic *out)
{
    size_t e;
    size_t owner;
    size_t prefix[LITRYN_BLOCK_METRICS];
    const litryn_syntax_record *r;
    if (t == NULL || out == NULL || index >= t->records.total[2])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    e = litryn_blocks_find(&t->records, 2, index);
    owner = e;
    r = litryn_syntax_record_at(t, e);
    while (litryn_syntax_record_at(t, owner)->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        --owner;
    }
    litryn_blocks_prefix(&t->records, owner, prefix);
    *out = (litryn_syntax_diagnostic){
        .code = r->as.diagnostic.code,
        .start = prefix[0] + r->as.diagnostic.offset,
        .length = r->as.diagnostic.length,
        .node = prefix[1],
    };
    return LITRYN_OK;
}

size_t litryn_syntax_diagnosed(const litryn_syntax_tree *t, litryn_syntax_diagnostic_code code,
                               size_t start)
{
    if (t == NULL || start > t->records.total[0])
    {
        return LITRYN_SYNTAX_NONE;
    }
    /* They follow their nodes, of which none begins after what it tells: past the leaf that holds
     * `start` and what follows it, there is none. */
    size_t past = litryn_blocks_find(&t->records, 0, start);
    past += past < t->records.count;
    while (past < t->records.count &&
           litryn_syntax_record_at(t, past)->type != LITRYN_SYNTAX_RECORD_NODE)
    {
        ++past;
    }
    size_t prefix[LITRYN_BLOCK_METRICS] = {[2] = t->records.total[2]};
    if (past < t->records.count)
    {
        litryn_blocks_prefix(&t->records, past, prefix);
    }
    for (size_t index = prefix[2]; index; --index)
    {
        litryn_syntax_diagnostic found;
        if (litryn_syntax_tree_diagnostic(t, index - 1, &found) == LITRYN_OK &&
            found.code == code && found.start == start)
        {
            return found.node;
        }
    }
    return LITRYN_SYNTAX_NONE;
}

const char *litryn_syntax_kind_name(litryn_syntax_kind value)
{
    switch (value)
    {
        case LITRYN_SYNTAX_SOURCE:
            return "SOURCE";
        case LITRYN_SYNTAX_CONTENT:
            return "CONTENT";
        case LITRYN_SYNTAX_RAW_CONTENT:
            return "RAW_CONTENT";
        case LITRYN_SYNTAX_BLANK_LINE:
            return "BLANK_LINE";
        case LITRYN_SYNTAX_PARAGRAPH:
            return "PARAGRAPH";
        case LITRYN_SYNTAX_SOFT_NEWLINE:
            return "SOFT_NEWLINE";
        case LITRYN_SYNTAX_PROSE_ESCAPE:
            return "PROSE_ESCAPE";
        case LITRYN_SYNTAX_EMPHASIS:
            return "EMPHASIS";
        case LITRYN_SYNTAX_STRONG:
            return "STRONG";
        case LITRYN_SYNTAX_STRIKE:
            return "STRIKE";
        case LITRYN_SYNTAX_UNDERLINE:
            return "UNDERLINE";
        case LITRYN_SYNTAX_STANDALONE_CONSTRUCT:
            return "STANDALONE_CONSTRUCT";
        case LITRYN_SYNTAX_CONSTRUCT:
            return "CONSTRUCT";
        case LITRYN_SYNTAX_NAME:
            return "NAME";
        case LITRYN_SYNTAX_QUALIFIED_NAME:
            return "QUALIFIED_NAME";
        case LITRYN_SYNTAX_ARGUMENTS:
            return "ARGUMENTS";
        case LITRYN_SYNTAX_POSITIONAL_ARGUMENT:
            return "POSITIONAL_ARGUMENT";
        case LITRYN_SYNTAX_BINDING:
            return "BINDING";
        case LITRYN_SYNTAX_STRING:
            return "STRING";
        case LITRYN_SYNTAX_INTEGER:
            return "INTEGER";
        case LITRYN_SYNTAX_DECIMAL:
            return "DECIMAL";
        case LITRYN_SYNTAX_QUANTITY:
            return "QUANTITY";
        case LITRYN_SYNTAX_PERCENTAGE:
            return "PERCENTAGE";
        case LITRYN_SYNTAX_BOOLEAN:
            return "BOOLEAN";
        case LITRYN_SYNTAX_NONE_VALUE:
            return "NONE_VALUE";
        case LITRYN_SYNTAX_COLOR:
            return "COLOR";
        case LITRYN_SYNTAX_SYMBOL:
            return "SYMBOL";
        case LITRYN_SYNTAX_SEQUENCE:
            return "SEQUENCE";
        case LITRYN_SYNTAX_RECORD:
            return "RECORD";
        case LITRYN_SYNTAX_GROUP:
            return "GROUP";
        case LITRYN_SYNTAX_UNARY:
            return "UNARY";
        case LITRYN_SYNTAX_BINARY:
            return "BINARY";
        case LITRYN_SYNTAX_TOKEN:
            return "TOKEN";
        case LITRYN_SYNTAX_OPERATOR:
            return "OPERATOR";
        case LITRYN_SYNTAX_TRIVIA:
            return "TRIVIA";
        case LITRYN_SYNTAX_COMMENT:
            return "COMMENT";
        case LITRYN_SYNTAX_MISSING:
            return "MISSING";
        case LITRYN_SYNTAX_LUA:
            return "LUA";
        case LITRYN_SYNTAX_LUA_BODY:
            return "LUA_BODY";
        case LITRYN_SYNTAX_NEWLINE:
        case LITRYN_SYNTAX_SPACE:
            return "SPACE";
        case LITRYN_SYNTAX_LUA_PAYLOAD:
            return "LUA_PAYLOAD";
        case LITRYN_SYNTAX_LITERAL:
            return "LITERAL";
        case LITRYN_SYNTAX_LITERAL_PAYLOAD:
            return "LITERAL_PAYLOAD";
        case LITRYN_SYNTAX_MATH:
            return "MATH";
        case LITRYN_SYNTAX_MATH_PAYLOAD:
            return "MATH_PAYLOAD";
        case LITRYN_SYNTAX_SUPERSCRIPT:
            return "SUPERSCRIPT";
        case LITRYN_SYNTAX_SUBSCRIPT:
            return "SUBSCRIPT";
        case LITRYN_SYNTAX_CELL_SEPARATOR:
            return "CELL_SEPARATOR";
        case LITRYN_SYNTAX_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN_SYNTAX_CODE";
    }
}

const char *litryn_syntax_diagnostic_name(litryn_syntax_diagnostic_code value)
{
    switch (value)
    {
        case LITRYN_SYNTAX_DIAG_QUANTITY_OPERAND:
            return "QUANTITY_OPERAND";
        case LITRYN_SYNTAX_DIAG_LUA_HEADER:
            return "LUA_HEADER";
        case LITRYN_SYNTAX_DIAG_CONTENT_COUNT:
            return "CONTENT_COUNT";
        case LITRYN_SYNTAX_DIAG_UNTERMINATED_LITERAL:
            return "UNTERMINATED_LITERAL";
        case LITRYN_SYNTAX_DIAG_UNTERMINATED_MATH:
            return "UNTERMINATED_MATH";
        case LITRYN_SYNTAX_DIAG_SPACE_KIND:
            return "SPACE_KIND";
        case LITRYN_SYNTAX_DIAG_CONTENT_VALUE:
            return "CONTENT_VALUE";
        case LITRYN_SYNTAX_DIAG_BARE_GROUP:
            return "BARE_GROUP";
        case LITRYN_SYNTAX_DIAG_OPERATOR_SPACING:
            return "OPERATOR_SPACING";
        case LITRYN_SYNTAX_DIAG_COLOR_DIGITS:
            return "COLOR_DIGITS";
        case LITRYN_SYNTAX_DIAG_LUA_STRING:
            return "LUA_STRING";
        case LITRYN_SYNTAX_DIAG_MISSING:
            return "MISSING";
        case LITRYN_SYNTAX_DIAG_UNEXPECTED:
            return "UNEXPECTED";
        case LITRYN_SYNTAX_DIAG_AGGREGATE:
            return "AGGREGATE";
        case LITRYN_SYNTAX_DIAG_STRING_ESCAPE:
            return "STRING_ESCAPE";
        case LITRYN_SYNTAX_DIAG_STRING_BYTE:
            return "STRING_BYTE";
        case LITRYN_SYNTAX_DIAG_NESTING:
            return "NESTING";
        case LITRYN_SYNTAX_DIAG_PROSE_ESCAPE:
            return "PROSE_ESCAPE";
        default:
            return "UNKNOWN_SYNTAX_CODE";
    }
}
