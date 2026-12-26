#include "authored_reuse_changes.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"

/* What differs between two results of one domain, read from what they share. A page, a sequence
 * and a body are never written again once a result is published, so what both results hold is the
 * same in both; and a node is the one it was where it has the handle it had and says what it said
 * (reuse_node.made), though it may stand elsewhere and hold other children. Only what is not
 * shared is looked into, from a Content node's children inwards: that costs what differs and how
 * deep it lies, not how long the document is. Side 0 is the result before, side 1 the one now. */

/* Bytes of the source of each side. */
typedef struct two_spans
{
    size_t start[2], end[2];
} two_spans;

/* A node of one side and where the item it stands in starts. */
typedef struct standing
{
    reuse_view *view;
    const reuse_node *node;
    size_t base;
} standing;

/* The children of a Content node: a body's items, or those it holds itself. */
typedef struct child_list
{
    const reuse_rope *items;
    standing holder;
    size_t count;
    size_t start;         /* Where a body's items start. */
    size_t from, to;      /* What they lie in: the bytes between its delimiters, */
    size_t opened, close; /* where the one before them starts, and where the one after ends. */
} child_list;

typedef struct child_place
{
    reuse_ref ref;
    size_t base; /* The start of the item it stands in. */
    size_t start, end;
} child_place;

/* Children [first, end) of each list, between bytes [from, to): from the end of the child before
 * them, or what opens the list, to the start of the one after them, or what closes it. */
typedef struct stretch
{
    size_t first[2], end[2];
    size_t from[2], to[2];
} stretch;

/* What may differ: bytes known to, or one node to compare as each side has it. */
typedef struct pending
{
    bool differs;
    two_spans bytes;
    reuse_ref ref[2];
    size_t base[2];
    /* It is in what a node is called with, so that anything that differs in it is all of that
     * node, `whole`, behind which `behind` others wait. */
    bool called;
    size_t behind;
    two_spans whole;
    /* Which children of the list compared it is. */
    size_t first[2], count[2];
} pending;

typedef struct comparison
{
    const litryn_authored_reuse_result *in[2];
    litryn_vector waiting; /* pending: the next one last. */
    litryn_vector met;     /* pending: what of one node's children may differ, in order. */
    litryn_vector touched; /* two_spans: what differs, in order and apart. */
    litryn_vector round;   /* litryn_authored_body: the text asked for, and those round it. */
    bool differs;          /* Whether anything does since this was cleared, */
    two_spans within;      /* and all of it between which bytes. */
    size_t visited;
} comparison;

static two_spans joined(two_spans a, two_spans b)
{
    for (int s = 0; s < 2; ++s)
    {
        a.start[s] = b.start[s] < a.start[s] ? b.start[s] : a.start[s];
        a.end[s] = b.end[s] > a.end[s] ? b.end[s] : a.end[s];
    }
    return a;
}

/* `bytes` differ: one range with each stated that they meet. */
static litryn_result touch(comparison *c, two_spans bytes)
{
    c->within = c->differs ? joined(c->within, bytes) : bytes;
    c->differs = true;
    for (; c->touched.length != 0; --c->touched.length)
    {
        const two_spans met = ((const two_spans *)c->touched.data)[c->touched.length - 1];
        if (met.end[0] < bytes.start[0] && met.end[1] < bytes.start[1])
        {
            break;
        }
        bytes = joined(met, bytes);
    }
    return litryn_vector_append(&c->touched, &bytes, 1);
}

static litryn_result differ(comparison *c, const pending *p, two_spans bytes)
{
    if (p->called)
    {
        c->waiting.length = p->behind;
    }
    return touch(c, p->called ? p->whole : bytes);
}

static litryn_result find_node(comparison *c, int s, reuse_ref ref, size_t base, standing *out)
{
    ++c->visited;
    reuse_node *node;
    const litryn_result status =
        litryn_reuse_query_lookup_node_ref(c->in[s], ref, &out->view, &node);
    out->node = status == LITRYN_OK ? node : NULL;
    out->base = base;
    return status;
}

/* The bytes a node stands over, from the first of its whole origins to the last, and where the
 * first one ends: a construct's call without the line end it takes in where it stands on lines of
 * its own. */
static void node_bytes(const standing *n, size_t *start, size_t *end, size_t *call)
{
    const reuse_origin *origins = page_origins(n->view->page) + n->node->origins.start;
    bool found = false;
    *start = n->base;
    *end = n->base;
    *call = n->base;
    for (size_t i = 0; i < n->node->origins.count; ++i)
    {
        const bool whole = origins[i].role == LITRYN_AUTHORED_ORIGIN_WHOLE;
        const size_t from = n->base + origins[i].relative_start;
        const size_t to = from + origins[i].length;
        if (!whole && i != 0)
        {
            continue;
        }
        *start = found && *start < from ? *start : from;
        *end = found && *end > to ? *end : to;
        *call = found ? *call : to;
        found = found || whole;
    }
}

/* A node of either side of a splice, one made that has no handle yet among them. */
static litryn_result stand(reuse_saying *s, int side, reuse_ref ref, standing *out)
{
    const litryn_authored_reuse_result *in = s->in[side];
    reuse_view *view = catalog_get(in, ref_page(ref));
    if (view == NULL || ref_slot(ref) >= view->page->node_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const reuse_node *node = page_nodes(view->page) + ref_slot(ref);
    if (node->origins.count == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u32 group = page_origins(view->page)[node->origins.start].group;
    if (group == 0 || group != s->group[side])
    {
        litryn_u64 key;
        reuse_rope_item item;
        const litryn_result status =
            litryn_reuse_query_group_base(in, group, &key, &item, &s->base[side]);
        s->group[side] = status == LITRYN_OK ? group : 0;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    *out = (standing){.view = view, .node = node, .base = s->base[side]};
    return LITRYN_OK;
}

/* The first change that ends at byte `at` before the edit or after it. */
static size_t first_change(const litryn_edit_index *e, size_t at)
{
    size_t low = 0;
    size_t high = e->count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (e->range[middle].end < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* Whether the place between two bytes that was `at` may be `now`: of an insertion there it may
 * stand on either side. */
static bool place_stands(const litryn_edit_index *e, size_t at, size_t now)
{
    const size_t k = first_change(e, at);
    const size_t before = at + litryn_edit_index_moved(e, k);
    const litryn_edit_range *c = &e->range[k];
    if (k == e->count || c->start > at)
    {
        return now == before;
    }
    return (c->start == at && now == before) ||
           (c->end == at && now == before + c->length - (c->end - c->start));
}

static bool origin_stands(const litryn_edit_index *e, const standing n[2], size_t a, size_t b)
{
    const reuse_origin *was = page_origins(n[0].view->page) + a;
    const reuse_origin *now = page_origins(n[1].view->page) + b;
    const size_t from[2] = {n[0].base + was->relative_start, n[1].base + now->relative_start};
    return was->role == now->role && was->occurrence == now->occurrence &&
           place_stands(e, from[0], from[1]) &&
           place_stands(e, from[0] + was->length, from[1] + now->length);
}

/* Whether what a node says of itself is the same but for its bytes: the rest it reads from them. */
static bool records_equal(const litryn_edit_index *e, const standing n[2])
{
    const reuse_node *a = n[0].node;
    const reuse_node *b = n[1].node;
    /* An issue in a node it holds that one says. */
    const litryn_u32 given = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
    bool same = ((a->flags ^ b->flags) & ~given) == 0 && a->issues.count == 0 &&
                b->issues.count == 0 && a->origins.count == b->origins.count;
    for (size_t i = 0; same && i < a->origins.count; ++i)
    {
        same = origin_stands(e, n, a->origins.start + i, b->origins.start + i);
    }
    if (same && a->payload_family == LITRYN_AUTHORED_PAYLOAD_CONSTRUCT)
    {
        same = a->payload.construct.core_form == b->payload.construct.core_form;
    }
    if (same && (a->payload_family == LITRYN_AUTHORED_PAYLOAD_TEXT ||
                 a->payload_family == LITRYN_AUTHORED_PAYLOAD_STRING))
    {
        same = a->payload.fragments.fragments_count == b->payload.fragments.fragments_count;
        for (size_t i = 0; same && i < a->payload.fragments.fragments_count; ++i)
        {
            const reuse_fragment *f =
                page_fragments(n[0].view->page) + a->payload.fragments.fragments_start + i;
            const reuse_fragment *g =
                page_fragments(n[1].view->page) + b->payload.fragments.fragments_start + i;
            same = f->kind == g->kind && f->value == g->value &&
                   origin_stands(e, n, f->primary_origin, g->primary_origin) &&
                   (f->secondary_origin == LITRYN_AUTHORED_INDEX_NONE) ==
                       (g->secondary_origin == LITRYN_AUTHORED_INDEX_NONE) &&
                   (f->secondary_origin == LITRYN_AUTHORED_INDEX_NONE ||
                    origin_stands(e, n, f->secondary_origin, g->secondary_origin));
        }
    }
    return same;
}

/* The nodes a node other than a Content node holds: its children, then its entries. */
static size_t held_count(const reuse_node *node)
{
    return node->children.count + node->entries.count;
}

/* The one at `i`, and which entry of the node it is; NULL for a child. */
static reuse_ref held_node(const standing *n, size_t i, const reuse_entry **entry)
{
    const reuse_node *node = n->node;
    *entry = NULL;
    if (i < node->children.count)
    {
        return page_children(n->view->page)[node->children.start + i];
    }
    *entry = page_entries(n->view->page) + node->entries.start + (i - node->children.count);
    return (*entry)->target;
}

/* The bytes the node at `i` stands over on each side (node_bytes). */
static litryn_result held_bytes(reuse_saying *s, const standing n[2], size_t i, two_spans *whole,
                                size_t call[2])
{
    for (int side = 0; side < 2; ++side)
    {
        const reuse_entry *entry;
        standing inner;
        const litryn_result status = stand(s, side, held_node(&n[side], i, &entry), &inner);
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&inner, &whole->start[side], &whole->end[side], &call[side]);
    }
    return LITRYN_OK;
}

/* Whether what both sides hold stands where it stood: a byte beside it that it takes in now, or
 * no longer does, is one the node round it said, or says. */
static litryn_result held_stand(reuse_saying *s, const standing n[2], bool *stood)
{
    *stood = true;
    for (size_t i = 0; *stood && i < held_count(n[0].node); ++i)
    {
        two_spans whole = {0};
        size_t call[2] = {0, 0};
        const litryn_result status = held_bytes(s, n, i, &whole, call);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *stood = place_stands(&s->changes, whole.start[0], whole.start[1]) &&
                 place_stands(&s->changes, whole.end[0], whole.end[1]);
    }
    return LITRYN_OK;
}

/* Whether one node both sides hold has change `k` in it: the bytes it took away and those it
 * made. */
static litryn_result holds_change(reuse_saying *s, const standing n[2], size_t k, bool *held)
{
    const litryn_edit_range *c = &s->changes.range[k];
    const size_t at = c->start + s->changes.moved[k];
    *held = false;
    for (size_t i = 0; !*held && i < held_count(n[0].node); ++i)
    {
        two_spans whole = {0};
        size_t call[2] = {0, 0};
        const litryn_result status = held_bytes(s, n, i, &whole, call);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *held = whole.start[0] <= c->start && c->end <= call[0] && whole.start[1] <= at &&
                at + c->length <= call[1];
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_changes_same(reuse_saying *s, reuse_ref removed, reuse_ref made,
                                        bool *same)
{
    const reuse_ref ref[2] = {removed, made};
    const litryn_edit_index *e = &s->changes;
    standing n[2];
    size_t start[2];
    size_t end[2];
    size_t call;
    *same = false;
    for (int side = 0; side < 2; ++side)
    {
        const litryn_result status = stand(s, side, ref[side], &n[side]);
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&n[side], &start[side], &end[side], &call);
    }
    if (!records_equal(e, n))
    {
        return LITRYN_OK;
    }
    if (n[0].node->kind == LITRYN_AUTHORED_CONTENT)
    {
        *same = true;
        return LITRYN_OK;
    }
    const litryn_result stood = held_stand(s, n, same);
    if (stood != LITRYN_OK)
    {
        return stood;
    }
    for (size_t k = first_change(e, start[0]); *same && k < e->count && e->range[k].start <= end[0];
         ++k)
    {
        const litryn_edit_range *c = &e->range[k];
        const size_t at = c->start + e->moved[k];
        const bool beside = (c->end <= start[0] && at + c->length <= start[1]) ||
                            (c->start >= end[0] && at >= end[1]);
        const litryn_result status = beside ? LITRYN_OK : holds_change(s, n, k, same);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

static litryn_result list_children(const comparison *c, int s, const standing *holder,
                                   child_list *out)
{
    const reuse_node *node = holder->node;
    const reuse_origin *origins = page_origins(holder->view->page) + node->origins.start;
    size_t call;
    *out = (child_list){.holder = *holder, .count = node->children.count};
    node_bytes(holder, &out->opened, &out->close, &call);
    out->from = out->opened;
    out->to = out->close;
    if (node->children.start == REUSE_BODY_CHILDREN)
    {
        const litryn_u32 id = (litryn_u32)node->children.count;
        const reuse_body *body = id == 0 ? NULL : body_get(c->in[s], id);
        if (id != 0 && body == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out->items = body_items(c->in[s], id);
        out->count = out->items == NULL ? 0 : out->items->item_count;
        out->start = body == NULL ? 0 : holder->base + body->start;
    }
    for (size_t i = 0; i < node->origins.count; ++i)
    {
        if (origins[i].role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            out->from = holder->base + origins[i].relative_start;
            out->to = out->from + origins[i].length;
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result list_child(comparison *c, int s, const child_list *l, size_t index,
                                child_place *out)
{
    ++c->visited;
    if (l->items != NULL)
    {
        reuse_rope_item item;
        size_t before = 0;
        const litryn_result status = litryn_reuse_sequence_get(l->items, index, &item, &before);
        if (status == LITRYN_OK)
        {
            const size_t start = l->start + before + item.gap_before;
            *out = (child_place){item.child, start, start, start + item.extent};
        }
        return status;
    }
    const reuse_ref ref =
        page_children(l->holder.view->page)[l->holder.node->children.start + index];
    standing child;
    size_t call;
    const litryn_result status = find_node(c, s, ref, l->holder.base, &child);
    if (status == LITRYN_OK)
    {
        *out = (child_place){.ref = ref, .base = l->holder.base};
        node_bytes(&child, &out->start, &out->end, &call);
    }
    return status;
}

/* The node of the other side that is this one of side `s`: REUSE_REF_NONE for none. */
static litryn_result counterpart(comparison *c, int s, reuse_ref ref, reuse_ref *out)
{
    standing here;
    standing there;
    *out = REUSE_REF_NONE;
    const litryn_result status = find_node(c, s, ref, 0, &here);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const reuse_ref other =
        pv_get(&c->in[!s]->forward_nodes, here.view->reverse_nodes[ref_slot(ref)]);
    if (other != 0 && find_node(c, !s, other, 0, &there) == LITRYN_OK &&
        there.node->made == here.node->made)
    {
        *out = other;
    }
    return LITRYN_OK;
}

/* `count` children of each list from `first`, none of them one of the other's, with the bytes
 * [from, to) round them: what of those differs. A gap of one length on both sides is the same one,
 * whatever comment stands in it, for no node holds what it says. */
static litryn_result meet_replaced(comparison *c, const child_list lists[2], const size_t first[2],
                                   const size_t count[2], const size_t from[2], const size_t to[2])
{
    size_t before[2];
    size_t after[2];
    size_t line_end[2] = {0, 0};
    for (int s = 0; s < 2; ++s)
    {
        child_place one;
        child_place last;
        standing node;
        size_t start;
        size_t end;
        size_t call;
        before[s] = to[s] - from[s];
        after[s] = to[s] - from[s];
        if (count[s] == 0)
        {
            continue;
        }
        litryn_result status = list_child(c, s, &lists[s], first[s], &one);
        if (status == LITRYN_OK)
        {
            status = list_child(c, s, &lists[s], first[s] + count[s] - 1, &last);
        }
        if (status == LITRYN_OK)
        {
            status = find_node(c, s, last.ref, last.base, &node);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&node, &start, &end, &call);
        before[s] = one.start - from[s];
        after[s] = to[s] - last.end;
        line_end[s] = end - call;
    }
    if (count[0] == 0 && count[1] == 0 && before[0] == before[1])
    {
        return LITRYN_OK;
    }
    const size_t head = before[0] == before[1] ? before[0] : 0;
    size_t tail = 0;
    if (after[0] == after[1])
    {
        const bool ends = count[0] != 0 && count[1] != 0 && line_end[0] == line_end[1];
        tail = after[0] + (ends ? line_end[0] : 0);
    }
    /* With no child on a side its two gaps are one. */
    tail = tail > to[0] - from[0] - head || tail > to[1] - from[1] - head ? 0 : tail;
    const pending found = {
        .differs = true,
        .bytes = {.start = {from[0] + head, from[1] + head}, .end = {to[0] - tail, to[1] - tail}},
        .first = {first[0], first[1]},
        .count = {count[0], count[1]}};
    return litryn_vector_append(&c->met, &found, 1);
}

/* The children of a stretch in which the two sides share no sequence: each is one of the other's
 * or none of them. Those both have stand in one order, for a node is made where it stands. */
static litryn_result meet_stretch(comparison *c, const child_list lists[2], const stretch *in)
{
    size_t next[2] = {in->first[0], in->first[1]};
    size_t from[2] = {in->from[0], in->from[1]};
    bool more = true;
    while (more)
    {
        child_place kept[2] = {0};
        reuse_ref other[2] = {REUSE_REF_NONE, REUSE_REF_NONE};
        size_t count[2] = {0, 0};
        for (int s = 0; s < 2; ++s)
        {
            while (next[s] + count[s] < in->end[s])
            {
                litryn_result status = list_child(c, s, &lists[s], next[s] + count[s], &kept[s]);
                if (status == LITRYN_OK)
                {
                    status = counterpart(c, s, kept[s].ref, &other[s]);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (other[s] != REUSE_REF_NONE)
                {
                    break;
                }
                ++count[s];
            }
        }
        more = other[0] != REUSE_REF_NONE && other[0] == kept[1].ref && other[1] == kept[0].ref;
        for (int s = 0; s < 2 && !more; ++s)
        {
            count[s] = in->end[s] - next[s];
        }
        const size_t to[2] = {more ? kept[0].start : in->to[0], more ? kept[1].start : in->to[1]};
        litryn_result status = meet_replaced(c, lists, next, count, from, to);
        if (status == LITRYN_OK && more && kept[0].ref != kept[1].ref)
        {
            const pending found = {.ref = {kept[0].ref, kept[1].ref},
                                   .base = {kept[0].base, kept[1].base},
                                   .first = {next[0] + count[0], next[1] + count[1]},
                                   .count = {1, 1}};
            status = litryn_vector_append(&c->met, &found, 1);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (int s = 0; s < 2; ++s)
        {
            from[s] = kept[s].end;
            next[s] += count[s] + 1;
        }
    }
    return LITRYN_OK;
}

/* A sequence as it is walked beside another: the subtrees still to pass, the next one last, and
 * the leaf open at an item. */
typedef struct strand
{
    const reuse_rope *pending[REUSE_ROPE_CURSOR_CAPACITY];
    size_t count;
    const reuse_rope *leaf;
    size_t slot;
    size_t index, width; /* The items passed and the bytes they take. */
} strand;

static bool strand_ended(const strand *t)
{
    return t->leaf == NULL && t->count == 0;
}

static const reuse_rope *strand_next(const strand *t)
{
    return t->leaf != NULL ? t->leaf : t->pending[t->count - 1];
}

static litryn_u64 strand_key(const strand *t)
{
    return t->leaf != NULL ? t->leaf->items[t->slot].order_key : strand_next(t)->first_key;
}

/* The bytes before the child that comes next: of the list's first, those that open it too, and
 * of one no longer the first, or first now, not the same though they are as many. */
static size_t strand_gap(const strand *t)
{
    const reuse_rope *next = strand_next(t);
    while (!next->leaf)
    {
        next = next->left;
    }
    return next->items[t->leaf != NULL ? t->slot : 0].gap_before;
}

/* Past what comes next whole: a subtree, or what is left of the open leaf. */
static void strand_pass(strand *t)
{
    const reuse_rope *next = strand_next(t);
    const size_t slot = t->leaf != NULL ? t->slot : 0;
    t->index += next->item_count - slot;
    t->width += next->source_width - (slot != 0 ? next->items[slot].before : 0);
    t->count -= t->leaf == NULL;
    t->leaf = NULL;
}

/* Past one item of the open leaf. */
static void strand_step(strand *t)
{
    const reuse_rope_item *item = &t->leaf->items[t->slot];
    ++t->index;
    t->width += item->gap_before + item->extent;
    ++t->slot;
    t->leaf = t->slot < t->leaf->item_count ? t->leaf : NULL;
}

static void strand_open(strand *t)
{
    const reuse_rope *next = t->pending[--t->count];
    if (next->leaf)
    {
        t->leaf = next;
        t->slot = 0;
        return;
    }
    t->pending[t->count++] = next->right;
    t->pending[t->count++] = next->left;
}

/* The stretches of two sequences between what they share, a subtree or an item at its key. */
static litryn_result meet_items(comparison *c, const child_list lists[2])
{
    strand side[2] = {{.count = 0}, {.count = 0}};
    stretch open = {.from = {lists[0].from, lists[1].from}};
    for (int s = 0; s < 2; ++s)
    {
        if (lists[s].items != NULL)
        {
            if (lists[s].items->height >= REUSE_ROPE_CURSOR_CAPACITY - 1)
            {
                return LITRYN_ERROR_LIMIT;
            }
            side[s].pending[side[s].count++] = lists[s].items;
        }
    }
    strand *x = &side[0];
    strand *y = &side[1];
    while (!strand_ended(x) || !strand_ended(y))
    {
        ++c->visited;
        if (strand_ended(x) || strand_ended(y))
        {
            strand_pass(strand_ended(x) ? y : x);
            continue;
        }
        const reuse_rope *a = strand_next(x);
        const reuse_rope *b = strand_next(y);
        const bool leaves = x->leaf != NULL && y->leaf != NULL;
        const bool tree = x->leaf == NULL && y->leaf == NULL && a == b;
        const bool item = leaves && strand_key(x) == strand_key(y) &&
                          a->items[x->slot].child == b->items[y->slot].child &&
                          a->items[x->slot].gap_before == b->items[y->slot].gap_before;
        if (tree || item)
        {
            for (int s = 0; s < 2; ++s)
            {
                open.end[s] = side[s].index;
                open.to[s] = lists[s].start + side[s].width + strand_gap(&side[s]);
            }
            if (open.end[0] != open.first[0] || open.end[1] != open.first[1])
            {
                const litryn_result status = meet_stretch(c, lists, &open);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            for (int s = 0; s < 2; ++s)
            {
                if (tree)
                {
                    strand_pass(&side[s]);
                }
                else
                {
                    strand_step(&side[s]);
                }
                open.first[s] = side[s].index;
                open.from[s] = lists[s].start + side[s].width;
            }
        }
        else if (a->last_key < strand_key(y))
        {
            strand_pass(x);
        }
        else if (b->last_key < strand_key(x))
        {
            strand_pass(y);
        }
        else if (x->leaf == NULL && (y->leaf != NULL || a->height >= b->height))
        {
            strand_open(x);
        }
        else if (y->leaf == NULL)
        {
            strand_open(y);
        }
        else
        {
            const litryn_u64 at[2] = {strand_key(x), strand_key(y)};
            if (at[0] <= at[1])
            {
                strand_step(x);
            }
            if (at[1] <= at[0])
            {
                strand_step(y);
            }
        }
    }
    for (int s = 0; s < 2; ++s)
    {
        open.end[s] = lists[s].count;
        open.to[s] = lists[s].to;
    }
    return meet_stretch(c, lists, &open);
}

/* What of a Content node's children may differ, as `met`. */
static litryn_result meet_children(comparison *c, const child_list lists[2])
{
    c->met.length = 0;
    const bool held[2] = {lists[0].holder.node->children.start == REUSE_BODY_CHILDREN,
                          lists[1].holder.node->children.start == REUSE_BODY_CHILDREN};
    if (held[0] && held[1])
    {
        return meet_items(c, lists);
    }
    const stretch all = {.end = {lists[0].count, lists[1].count},
                         .from = {lists[0].from, lists[1].from},
                         .to = {lists[0].to, lists[1].to}};
    return meet_stretch(c, lists, &all);
}

/* Whether node `ref` of each side is one node. */
static bool same_node(const standing n[2], const reuse_ref ref[2])
{
    return n[0].view->reverse_nodes[ref_slot(ref[0])] ==
               n[1].view->reverse_nodes[ref_slot(ref[1])] &&
           n[0].node->made == n[1].node->made;
}

/* Whether entry `e` of a node is part of what the node is called with, so that what differs in it
 * is all of the node: no body of a construct of the language, or of an element round the text
 * asked for. */
static bool is_called_with(const comparison *c, const reuse_node *node, const reuse_entry *e)
{
    if (e->kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT ||
        node->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return true;
    }
    bool body = node->payload.construct.core_form != LITRYN_AUTHORED_CORE_NONE;
    const reuse_view *view = body ? NULL : catalog_get(c->in[0], ref_page(e->target));
    for (size_t i = 0; !body && view != NULL && i < c->round.length; ++i)
    {
        const litryn_authored_body *round = (const litryn_authored_body *)c->round.data + i;
        body = round->content.index == view->reverse_nodes[ref_slot(e->target)];
    }
    return !body;
}

/* Bytes [from, to) of each side, one of a Content node's delimiters with a line end a literal body
 * leaves out beside it: where they are more or fewer they differ, once all behind them is
 * compared. */
static litryn_result wait_delimiter(comparison *c, const pending *p, two_spans bytes)
{
    pending found = *p;
    found.differs = true;
    found.bytes = bytes;
    return bytes.end[0] - bytes.start[0] == bytes.end[1] - bytes.start[1]
               ? LITRYN_OK
               : litryn_vector_append(&c->waiting, &found, 1);
}

/* One Content node as each side has it: what of its children may differ waits to be compared, and
 * its delimiters round them. */
static litryn_result compare_children(comparison *c, const pending *p, const standing n[2])
{
    child_list lists[2];
    litryn_result status = LITRYN_OK;
    for (int s = 0; status == LITRYN_OK && s < 2; ++s)
    {
        status = list_children(c, s, &n[s], &lists[s]);
    }
    if (status == LITRYN_OK)
    {
        status = meet_children(c, lists);
    }
    if (status == LITRYN_OK)
    {
        status = wait_delimiter(c, p,
                                (two_spans){.start = {lists[0].to, lists[1].to},
                                            .end = {lists[0].close, lists[1].close}});
    }
    for (size_t i = c->met.length; status == LITRYN_OK && i-- > 0;)
    {
        pending inner = ((const pending *)c->met.data)[i];
        inner.called = p->called;
        inner.behind = p->behind;
        inner.whole = p->whole;
        status = litryn_vector_append(&c->waiting, &inner, 1);
    }
    return status == LITRYN_OK
               ? wait_delimiter(c, p,
                                (two_spans){.start = {lists[0].opened, lists[1].opened},
                                            .end = {lists[0].from, lists[1].from}})
               : status;
}

/* One node as each side has it: another node, all of it, or else what it holds waits to be
 * compared. Both hold as many, one for one, for a node made with others is another. */
static litryn_result compare_nodes(comparison *c, const pending *p)
{
    standing n[2];
    two_spans whole;
    for (int s = 0; s < 2; ++s)
    {
        size_t end;
        const litryn_result status = find_node(c, s, p->ref[s], p->base[s], &n[s]);
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&n[s], &whole.start[s], &end, &whole.end[s]);
    }
    if (!same_node(n, p->ref))
    {
        return differ(c, p, whole);
    }
    if (n[0].node->kind == LITRYN_AUTHORED_CONTENT)
    {
        return compare_children(c, p, n);
    }
    const size_t behind = c->waiting.length;
    const size_t held = held_count(n[0].node);
    litryn_result status =
        n[0].node->children.count == n[1].node->children.count && held == held_count(n[1].node)
            ? LITRYN_OK
            : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t i = held; status == LITRYN_OK && i-- > 0;)
    {
        const reuse_entry *entry[2];
        pending inner = *p;
        for (int s = 0; s < 2; ++s)
        {
            inner.ref[s] = held_node(&n[s], i, &entry[s]);
        }
        if (!p->called && entry[0] != NULL && is_called_with(c, n[0].node, entry[0]))
        {
            inner.called = true;
            inner.behind = behind;
            inner.whole = whole;
        }
        status = litryn_vector_append(&c->waiting, &inner, 1);
    }
    return status;
}

/* `p` and all that waits for it. */
static litryn_result compare(comparison *c, const pending *p)
{
    c->waiting.length = 0;
    litryn_result status = litryn_vector_append(&c->waiting, p, 1);
    while (status == LITRYN_OK && c->waiting.length != 0)
    {
        const pending next = ((const pending *)c->waiting.data)[--c->waiting.length];
        status = next.differs ? differ(c, &next, next.bytes) : compare_nodes(c, &next);
    }
    return status;
}

/* A change of a list's children as it is found. */
typedef struct child_change
{
    size_t first, was, made;
    two_spans bytes;
} child_change;

static void join_changes(child_change *to, const child_change *next)
{
    to->was += next->was;
    to->made += next->made;
    to->bytes = joined(to->bytes, next->bytes);
}

/* The changes of a list that had `count` children as its readers take them: one that replaces no
 * child, or makes none, with the change beside it or the child after it, the one before at the
 * end. */
static litryn_result state_children(const litryn_vector *found, size_t count, litryn_vector *out)
{
    const child_change *changes = found->data;
    litryn_vector stated;
    litryn_result status =
        litryn_vector_init(&stated, found->allocator, sizeof(child_change), alignof(child_change));
    for (size_t k = 0; status == LITRYN_OK && k < found->length; ++k)
    {
        child_change at = changes[k];
        while ((at.was == 0 || at.made == 0) && k + 1 < found->length &&
               changes[k + 1].first == at.first + at.was)
        {
            join_changes(&at, &changes[++k]);
        }
        child_change *last =
            stated.length != 0 ? (child_change *)stated.data + stated.length - 1 : NULL;
        const bool one_sided = at.was == 0 || at.made == 0;
        const bool after = at.first + at.was < count;
        if (one_sided && !after && last != NULL && last->first + last->was == at.first)
        {
            join_changes(last, &at);
            continue;
        }
        if (one_sided && (after || at.first != 0))
        {
            at.first -= !after;
            ++at.was;
            ++at.made;
        }
        status = litryn_vector_append(&stated, &at, 1);
    }
    for (size_t k = 0; status == LITRYN_OK && k < stated.length; ++k)
    {
        const child_change *at = (const child_change *)stated.data + k;
        const litryn_authored_child_change change = {.first = at->first,
                                                     .was = at->was,
                                                     .made = at->made,
                                                     .start = at->bytes.start[0],
                                                     .end = at->bytes.end[0],
                                                     .length =
                                                         at->bytes.end[1] - at->bytes.start[1]};
        status = litryn_vector_append(out, &change, 1);
    }
    litryn_vector_destroy(&stated);
    return status;
}

/* The two Content nodes asked for, where they stand. */
static litryn_result find_lists(const comparison *c, const litryn_authored_handle content[2],
                                child_list lists[2], bool *one)
{
    reuse_ref ref[2];
    standing n[2];
    for (int s = 0; s < 2; ++s)
    {
        reuse_node *node;
        size_t base = 0;
        litryn_result status =
            litryn_reuse_query_public_to_node_ref(c->in[s], content[s], &ref[s], &n[s].view, &node);
        if (status == LITRYN_OK &&
            (node->kind != LITRYN_AUTHORED_CONTENT || node->origins.count == 0))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_u32 group =
            status == LITRYN_OK ? page_origins(n[s].view->page)[node->origins.start].group : 0;
        if (group != 0)
        {
            litryn_u64 key;
            reuse_rope_item item;
            status = litryn_reuse_query_group_base(c->in[s], group, &key, &item, &base);
        }
        if (status == LITRYN_OK)
        {
            n[s].node = node;
            n[s].base = base;
            status = list_children(c, s, &n[s], &lists[s]);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    *one = same_node(n, ref);
    return LITRYN_OK;
}

litryn_result litryn_authored_changes_init(litryn_authored_changes *changes,
                                           litryn_allocator allocator)
{
    *changes = (litryn_authored_changes){0};
    litryn_result status =
        litryn_vector_init(&changes->children, allocator, sizeof(litryn_authored_child_change),
                           alignof(litryn_authored_child_change));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&changes->touched, allocator, sizeof(litryn_edit_range),
                                    alignof(litryn_edit_range));
    }
    return status;
}

void litryn_authored_changes_destroy(litryn_authored_changes *changes)
{
    litryn_vector_destroy(&changes->touched);
    litryn_vector_destroy(&changes->children);
}

/* The bodies round Content node `text` and it itself, none where the result before has no such
 * node. */
static litryn_result find_round(const litryn_authored_result *was, litryn_authored_handle text,
                                litryn_vector *round)
{
    litryn_authored_body body = {.content = text};
    litryn_authored_node_info info;
    if (!litryn_authored_handle_is_valid(text) ||
        litryn_authored_result_node(was, text, &info) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    litryn_result status = litryn_reuse_query_bytes(was, text, &body.start, &body.end);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_reuse_content_path(was, body.start, body.end - body.start, round);
    }
    return status == LITRYN_OK ? litryn_vector_append(round, &body, 1) : status;
}

/* The ranges of `c` and the changes of the list asked for, `count` children before, as `out`
 * states them. */
static litryn_result state_changes(const comparison *c, const litryn_vector *found, size_t count,
                                   litryn_authored_changes *out)
{
    litryn_result status = state_children(found, count, &out->children);
    for (size_t i = 0; status == LITRYN_OK && i < c->touched.length; ++i)
    {
        const two_spans *t = (const two_spans *)c->touched.data + i;
        const litryn_edit_range range = {
            .start = t->start[0], .end = t->end[0], .length = t->end[1] - t->start[1]};
        status = litryn_vector_append(&out->touched, &range, 1);
    }
    out->stated = status == LITRYN_OK;
    if (status != LITRYN_OK)
    {
        out->children.length = 0;
        out->touched.length = 0;
    }
    return status;
}

litryn_result
litryn_authored_reuse_changes(const litryn_authored_result *was, litryn_authored_handle was_content,
                              const litryn_authored_result *now, litryn_authored_handle now_content,
                              litryn_authored_handle text, litryn_authored_changes *out)
{
    if (was == NULL || now == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->children.length = 0;
    out->touched.length = 0;
    out->visited = 0;
    out->stated = false;
    if (was->reuse == NULL || now->reuse == NULL || was->reuse->domain != now->reuse->domain ||
        was->reuse->numbering != now->reuse->numbering)
    {
        return LITRYN_OK;
    }
    const litryn_authored_handle content[2] = {was_content, now_content};
    comparison c = {.in = {was->reuse, now->reuse}};
    litryn_vector asked = {0}; /* pending: what of the children asked for may differ. */
    litryn_vector found = {0}; /* child_change */
    child_list lists[2];
    bool one = false;
    litryn_result status =
        litryn_vector_init(&c.waiting, was->allocator, sizeof(pending), alignof(pending));
#define INIT_COMPARISON(field, type) \
    if (status == LITRYN_OK) \
    status = litryn_vector_init(field, was->allocator, sizeof(type), alignof(type))
    INIT_COMPARISON(&c.met, pending);
    INIT_COMPARISON(&asked, pending);
    INIT_COMPARISON(&c.touched, two_spans);
    INIT_COMPARISON(&c.round, litryn_authored_body);
    INIT_COMPARISON(&found, child_change);
#undef INIT_COMPARISON
    if (status == LITRYN_OK)
    {
        status = find_round(was, text, &c.round);
    }
    if (status == LITRYN_OK)
    {
        status = find_lists(&c, content, lists, &one);
    }
    if (status == LITRYN_OK && one)
    {
        status = meet_children(&c, lists);
        const litryn_vector met = c.met;
        c.met = asked;
        asked = met;
    }
    else if (status == LITRYN_OK)
    {
        const pending all = {
            .differs = true,
            .bytes = {.start = {lists[0].from, lists[1].from}, .end = {lists[0].to, lists[1].to}},
            .count = {lists[0].count, lists[1].count}};
        status = litryn_vector_append(&asked, &all, 1);
    }
    for (size_t i = 0; status == LITRYN_OK && i < asked.length; ++i)
    {
        const pending *p = (const pending *)asked.data + i;
        c.differs = false;
        status = compare(&c, p);
        if (status == LITRYN_OK && c.differs)
        {
            const child_change change = {
                .first = p->first[0], .was = p->count[0], .made = p->count[1], .bytes = c.within};
            status = litryn_vector_append(&found, &change, 1);
        }
    }
    if (status == LITRYN_OK)
    {
        status = state_changes(&c, &found, lists[0].count, out);
    }
    out->visited = c.visited;
    litryn_vector_destroy(&found);
    litryn_vector_destroy(&asked);
    litryn_vector_destroy(&c.round);
    litryn_vector_destroy(&c.touched);
    litryn_vector_destroy(&c.met);
    litryn_vector_destroy(&c.waiting);
    return status;
}
