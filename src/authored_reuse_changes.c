#include "authored_reuse_changes.h"
#include "authored_reads.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_value.h"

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

/* The children of a node compared as a list: a body's items, or those it holds itself. */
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
     * node, `whole`, behind which `behind` others wait. A reading asked each node itself: never. */
    bool called;
    size_t behind;
    two_spans whole;
    /* Which children of the list compared it is. */
    size_t first[2], count[2];
    size_t outer;  /* The enclosing item_change, one-based. */
    bool required; /* A reader was given this handle. */
    bool inside;   /* Of the same children as the one before it in `met` (read_apart). */
} pending;

/* A change of a list's children as it is found. */
typedef struct child_change
{
    size_t first, was, made;
    two_spans bytes;
    bool before, after; /* As litryn_authored_child_change's. */
} child_change;

/* One change inside a body whose reader updates its items. The parent is the one-based
 * index of the change in the enclosing body, zero outside such a body. */
typedef struct item_change
{
    child_change change;
    size_t parent;
    bool touched;
} item_change;

/* Optional observer of the same walk used to find the changed children of one text. */
typedef struct reading
{
    const litryn_source *source;
    const litryn_authored_reads *asked;
    litryn_authored_followed *out;
    litryn_vector items; /* item_change */
    reuse_saying sides;  /* Both results, for where a node of either stands. */
    litryn_vector below; /* reuse_ref: the replaced nodes still to look at, the next one last. */
} reading;

typedef struct comparison
{
    const litryn_authored_reuse_result *in[2];
    litryn_vector waiting;   /* pending: the next one last. */
    litryn_vector met;       /* pending: what of one node's children may differ, in order. */
    litryn_vector touched;   /* two_spans: what differs, in order and apart. */
    litryn_vector round;     /* litryn_authored_body: the text asked for, and those round it. */
    litryn_vector levels[2]; /* apart_level: those round the one a side of meet_apart is in. */
    bool differs;            /* Whether anything does since this was cleared, */
    two_spans within;        /* and all of it between which bytes. */
    size_t visited;
    reading *reading;
    litryn_authored_handle owner; /* Of the child lists being compared. */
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

/* The items `p` is in, of the followed bodies round it, changed at `bytes`. */
static void items_touch(reading *w, const pending *p, two_spans bytes)
{
    for (size_t i = p->outer; i;)
    {
        item_change *item = (item_change *)w->items.data + i - 1;
        item->change.bytes = item->touched ? joined(item->change.bytes, bytes) : bytes;
        item->touched = true;
        i = item->parent;
    }
}

static litryn_result differ(comparison *c, const pending *p, two_spans bytes)
{
    if (c->reading)
    {
        reading *w = c->reading;
        w->out->stands =
            w->out->stands && !litryn_authored_reads_meet(w->asked, bytes.start[0], bytes.end[0]);
        items_touch(w, p, bytes);
        if (bytes.start[0] == bytes.end[0] && bytes.start[1] == bytes.end[1])
        {
            return LITRYN_OK; /* Nothing stood between two nodes both sides have, nor does now. */
        }
    }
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
        reuse_group_place place;
        const litryn_result status = litryn_reuse_query_group_base(in, group, &place);
        s->group[side] = status == LITRYN_OK ? group : 0;
        if (status != LITRYN_OK)
        {
            return status;
        }
        s->base[side] = place.base;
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

/* Whether a node takes in bytes round what it says: a construct the lines of its own it stands on,
 * a paragraph its last line's end. */
static bool takes_round(const reuse_node *node)
{
    return node->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
           node->kind == LITRYN_AUTHORED_PARAGRAPH;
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

/* The same of an origin that either may have none of. */
static bool given_stands(const litryn_edit_index *e, const standing n[2], size_t a, size_t b)
{
    const bool none = a == LITRYN_AUTHORED_INDEX_NONE;
    return none == (b == LITRYN_AUTHORED_INDEX_NONE) && (none || origin_stands(e, n, a, b));
}

/* Whether what a node says of itself is the same but for its bytes: the rest it reads from them. */
static bool records_equal(const litryn_edit_index *e, const standing n[2])
{
    const reuse_node *a = n[0].node;
    const reuse_node *b = n[1].node;
    /* An issue in a node it holds that one says. */
    const litryn_u32 given = LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES;
    bool same = ((a->flags ^ b->flags) & ~given) == 0 && a->issues.count == b->issues.count &&
                a->origins.count == b->origins.count;
    for (size_t i = 0; same && i < a->origins.count; ++i)
    {
        const reuse_origin *x = page_origins(n[0].view->page) + a->origins.start + i;
        const reuse_origin *y = page_origins(n[1].view->page) + b->origins.start + i;
        same = takes_round(a) && x->role == LITRYN_AUTHORED_ORIGIN_WHOLE
                   ? x->role == y->role && x->occurrence == y->occurrence /* said_bytes. */
                   : origin_stands(e, n, a->origins.start + i, b->origins.start + i);
    }
    for (size_t i = 0; same && i < a->issues.count; ++i)
    {
        const reuse_issue *x = page_issues(n[0].view->page) + a->issues.start + i;
        const reuse_issue *y = page_issues(n[1].view->page) + b->issues.start + i;
        same = x->domain == y->domain && x->code == y->code &&
               given_stands(e, n, x->origin, y->origin);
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
                   given_stands(e, n, f->secondary_origin, g->secondary_origin);
        }
    }
    return same;
}

/* Whether a node's children are compared as a list, apart from what it says: a Content node's, and
 * a paragraph's or a mark's where a body holds them on either side. */
static bool lists_children(const standing n[2])
{
    return n[0].node->kind == LITRYN_AUTHORED_CONTENT ||
           n[0].node->children.start == REUSE_BODY_CHILDREN ||
           n[1].node->children.start == REUSE_BODY_CHILDREN;
}

/* The nodes one whose children are no list holds: its children, then its entries. */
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

/* The last child of a node that has any. */
static litryn_result last_child(const litryn_authored_reuse_result *in, const standing *n,
                                reuse_ref *out)
{
    const reuse_node *node = n->node;
    if (node->children.start != REUSE_BODY_CHILDREN)
    {
        *out = page_children(n->view->page)[node->children.start + node->children.count - 1];
        return LITRYN_OK;
    }
    const reuse_rope *items = body_items(in, (litryn_u32)node->children.count);
    reuse_rope_item item = {0};
    const litryn_result status =
        litryn_reuse_sequence_get(items, items->item_count - 1, &item, NULL);
    *out = item.child;
    return status;
}

/* The bytes a node says, of those it stands over (node_bytes), and how many it takes in before and
 * behind them (takes_round). */
static litryn_result said_bytes(reuse_saying *s, int side, const standing *n, size_t said[2],
                                size_t round[2])
{
    size_t whole[2];
    size_t call;
    node_bytes(n, &whole[0], &whole[1], &call);
    said[0] = whole[0];
    said[1] = whole[1];
    if (n->node->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        said[0] = n->base + page_origins(n->view->page)[n->node->origins.start].relative_start;
        said[1] = call;
    }
    else if (takes_round(n->node) && litryn_reuse_query_child_count(s->in[side], n->node) != 0)
    {
        reuse_ref ref;
        standing last;
        size_t start;
        litryn_result status = last_child(s->in[side], n, &ref);
        status = status == LITRYN_OK ? stand(s, side, ref, &last) : status;
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&last, &start, &said[1], &call);
    }
    round[0] = said[0] - whole[0];
    round[1] = whole[1] - said[1];
    return LITRYN_OK;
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

/* Whether a change lies in what a mark is called by, before its text. */
static bool call_changed(const litryn_edit_index *e, const standing *n)
{
    const reuse_origin *origins = page_origins(n->view->page) + n->node->origins.start;
    const size_t start = n->base + origins[0].relative_start;
    size_t text = start;
    for (size_t i = 0; litryn_authored_is_mark(n->node->kind) && i < n->node->origins.count; ++i)
    {
        text = origins[i].role == LITRYN_AUTHORED_ORIGIN_BODY ? n->base + origins[i].relative_start
                                                              : text;
    }
    size_t k = first_change(e, start);
    while (k < e->count && e->range[k].end <= start)
    {
        ++k;
    }
    return k < e->count && e->range[k].start < text;
}

litryn_result litryn_reuse_changes_same(reuse_saying *s, reuse_ref removed, reuse_ref made,
                                        bool *same)
{
    const reuse_ref ref[2] = {removed, made};
    const litryn_edit_index *e = &s->changes;
    standing n[2];
    size_t said[2][2];
    size_t round[2][2];
    *same = false;
    for (int side = 0; side < 2; ++side)
    {
        litryn_result status = stand(s, side, ref[side], &n[side]);
        if (status == LITRYN_OK)
        {
            status = said_bytes(s, side, &n[side], said[side], round[side]);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    /* Which bytes it takes in round what it says is not what it says, but how many: a line end that
     * follows it now for one that did. */
    if (n[0].node->kind != n[1].node->kind || round[0][0] != round[1][0] ||
        round[0][1] != round[1][1] || !place_stands(e, said[0][0], said[1][0]) ||
        !place_stands(e, said[0][1], said[1][1]) || !records_equal(e, n))
    {
        return LITRYN_OK;
    }
    if (lists_children(n))
    {
        *same = !call_changed(e, &n[0]);
        return LITRYN_OK;
    }
    const litryn_result stood = held_stand(s, n, same);
    if (stood != LITRYN_OK)
    {
        return stood;
    }
    for (size_t k = first_change(e, said[0][0]);
         *same && k < e->count && e->range[k].start <= said[0][1]; ++k)
    {
        const litryn_edit_range *c = &e->range[k];
        const size_t at = c->start + e->moved[k];
        const bool beside = (c->end <= said[0][0] && at + c->length <= said[1][0]) ||
                            (c->start >= said[0][1] && at >= said[1][1]);
        const litryn_result status = beside ? LITRYN_OK : holds_change(s, n, k, same);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_reuse_changes_side(reuse_saying *s, reuse_ref removed, reuse_ref made,
                                        int *side)
{
    const reuse_ref ref[2] = {removed, made};
    size_t start[2];
    for (int k = 0; k < 2; ++k)
    {
        standing n;
        size_t end;
        size_t call;
        const litryn_result status = stand(s, k, ref[k], &n);
        if (status != LITRYN_OK)
        {
            return status;
        }
        node_bytes(&n, &start[k], &end, &call);
    }
    const litryn_edit_index *e = &s->changes;
    const size_t k = first_change(e, start[0]);
    size_t first = start[0] + litryn_edit_index_moved(e, k);
    size_t last = first;
    if (k < e->count && e->range[k].start <= start[0])
    {
        const litryn_edit_range *c = &e->range[k];
        if (c->start < start[0] && start[0] < c->end)
        {
            *side = 1;
            return LITRYN_OK;
        }
        const size_t ends = c->start + e->moved[k] + c->length;
        first = c->start == start[0] ? first : ends;
        last = c->end == start[0] ? ends : first;
    }
    *side = start[1] == first || start[1] == last ? 0 : start[1] > last ? 1 : -1;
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
        if (body == NULL)
        {
            /* The document's stand in the edited file, itself in the main one of a book. */
            out->opened = out->from = 0;
            out->close = out->to = c->in[s]->source.length;
            return LITRYN_OK;
        }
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

/* Whether a reading passed this child over. */
static bool passed_over(const void *asked, litryn_authored_handle child)
{
    return (litryn_authored_reads_asked(asked, child.index) & LITRYN_ASKED_PASSED) != 0;
}

/* What a text holds may differ: if the reading asked which call is all of it, the answer has to be
 * the same call, or none again. */
static litryn_result read_only_call(comparison *c, litryn_u32 index)
{
    reading *w = c->reading;
    const litryn_u32 asked = litryn_authored_reads_asked(w->asked, index);
    if (!(asked & LITRYN_ASKED_ONLY) || !w->out->stands)
    {
        return LITRYN_OK;
    }
    ++c->visited;
    litryn_authored_handle call;
    const litryn_result r = litryn_authored_only_call(w->source, c->in[1]->source.id, w->out->now,
                                                      (litryn_authored_handle){.index = index},
                                                      passed_over, w->asked, &call);
    const bool one = r == LITRYN_OK && litryn_authored_handle_is_valid(call);
    w->out->stands =
        r == LITRYN_OK && one == ((asked & LITRYN_ASKED_IS_ONLY) != 0) &&
        (!one || (litryn_authored_reads_asked(w->asked, call.index) & LITRYN_ASKED_IS_ONLY));
    return r;
}

/* What holds node `h` below `owner` in `of`, paragraphs aside; null where neither does. */
static litryn_result holder_of(const litryn_authored_result *of, litryn_authored_handle owner,
                               litryn_authored_handle h, litryn_authored_handle *out)
{
    litryn_authored_origin at;
    litryn_authored_handle up = owner;
    litryn_result r = litryn_authored_result_whole(of, h, &at);
    *out = owner;
    while (r == LITRYN_OK && litryn_authored_handle_is_valid(up))
    {
        litryn_authored_node_info n;
        litryn_authored_part next;
        r = litryn_authored_result_node(of, up, &n);
        if (r != LITRYN_OK || (litryn_authored_part_at(of, up, &n, at, &next) != SIZE_MAX &&
                               litryn_authored_handle_equal(next.node, h)))
        {
            return r;
        }
        up = next.node;
        const bool more = litryn_authored_handle_is_valid(up);
        r = more ? litryn_authored_result_node(of, up, &n) : r;
        *out = more && n.kind == LITRYN_AUTHORED_PARAGRAPH ? *out : up;
    }
    return r;
}

/* A node that stands among others now: if the reading asked what holds it, that has to be the same
 * node. */
static litryn_result read_holder(comparison *c, litryn_u32 index)
{
    reading *w = c->reading;
    if (!(litryn_authored_reads_asked(w->asked, index) & LITRYN_ASKED_HELD) || !w->out->stands)
    {
        return LITRYN_OK;
    }
    ++c->visited;
    const litryn_authored_handle h = {.index = index};
    litryn_authored_handle was;
    litryn_authored_handle now;
    litryn_result r = holder_of(w->out->was, c->owner, h, &was);
    r = r == LITRYN_OK ? holder_of(w->out->now, c->owner, h, &now) : r;
    w->out->stands = r == LITRYN_OK && litryn_authored_handle_is_valid(was) &&
                     litryn_authored_handle_equal(was, now);
    return r;
}

/* Nodes with a common handle. Their origins remain available to the reader where a
 * position alone would be ambiguous. A changed node can still answer metadata questions
 * and tell whether its text is blank, but cannot supply an old value or entry. */
static litryn_result read_node(comparison *c, litryn_u32 index, const standing n[2])
{
    const reading *w = c->reading;
    litryn_authored_followed *out = w->out;
    const litryn_u32 asked = litryn_authored_reads_asked(w->asked, index);
    if (!asked || !out->stands)
    {
        return LITRYN_OK;
    }
    const reuse_node *a = n[0].node;
    const reuse_node *b = n[1].node;
    const size_t before = litryn_reuse_query_child_count(c->in[0], a);
    const size_t after = litryn_reuse_query_child_count(c->in[1], b);
    const bool made = a->made != b->made;
    if ((made && (asked & (LITRYN_ASKED_SAYS | LITRYN_ASKED_ENTRIES | LITRYN_ASKED_ITEMS))) ||
        (made && asked >= LITRYN_ASKED_CHILD) ||
        ((asked & LITRYN_ASKED_COUNT) && before != after) ||
        ((asked & LITRYN_ASKED_HOLDS) && !before != !after) ||
        ((asked & LITRYN_ASKED_NODE) &&
         (a->kind != b->kind || a->flags != b->flags || a->entries.count != b->entries.count ||
          a->references.count != b->references.count || a->origins.count != b->origins.count ||
          a->issues.count != b->issues.count)))
    {
        out->stands = false;
        return LITRYN_OK;
    }
    const litryn_authored_handle h = {.index = index};
    litryn_result r = LITRYN_OK;
    if (made && (asked & LITRYN_ASKED_BLANK))
    {
        bool blank = false;
        r = litryn_authored_blank_text(w->source, c->in[1]->source.id, out->now, h, &blank);
        out->stands = r == LITRYN_OK && blank == ((asked & LITRYN_ASKED_IS_BLANK) != 0);
    }
    r = r == LITRYN_OK && made ? read_only_call(c, index) : r;
    for (size_t i = 0;
         r == LITRYN_OK && out->stands && (asked & LITRYN_ASKED_NODE) && i < a->origins.count; ++i)
    {
        litryn_followed_origin pair = {.node = h};
        r = litryn_authored_result_origin(out->was, h, i, &pair.was);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_origin(out->now, h, i, &pair.now);
        }
        if (r == LITRYN_OK)
        {
            out->stands = pair.was.role == pair.now.role &&
                          pair.was.occurrence == pair.now.occurrence &&
                          pair.was.source_entry == pair.now.source_entry;
            r = litryn_vector_append(&out->around, &pair, 1);
        }
    }
    return r;
}

/* Bytes [start, end) of the side before stand between nodes and are as many now, though they may
 * hold another comment: none of them may have been read. */
static void read_gap(comparison *c, size_t start, size_t end)
{
    reading *w = c->reading;
    w->out->stands =
        w->out->stands && (start == end || !litryn_authored_reads_meet(w->asked, start, end));
}

/* Whether what a node of one handle holds is compared where one side has `a` and the other `b`:
 * they are one node or, in a reading, a Content node made again, by a closer it had not, whose
 * children may be those there were. */
static bool compared_within(const comparison *c, const reuse_node *a, const reuse_node *b)
{
    return a->made == b->made ||
           (c->reading && a->kind == LITRYN_AUTHORED_CONTENT && b->kind == LITRYN_AUTHORED_CONTENT);
}

/* A replaced node of the side before. */
typedef struct replaced
{
    standing n[2];
    litryn_u32 index;
    reuse_ref now; /* The node of its handle, 0 where that is gone, */
    bool both;     /* and whether what the two hold is compared (compared_within). */
} replaced;

static litryn_result replaced_node(comparison *c, reuse_ref ref, replaced *out)
{
    reading *w = c->reading;
    *out = (replaced){0};
    ++c->visited;
    litryn_result r = stand(&w->sides, 0, ref, &out->n[0]);
    if (r == LITRYN_OK)
    {
        out->index = out->n[0].view->reverse_nodes[ref_slot(ref)];
        out->now = pv_get(&c->in[1]->forward_nodes, out->index);
        r = out->now != 0 ? stand(&w->sides, 1, out->now, &out->n[1]) : LITRYN_OK;
        out->both =
            r == LITRYN_OK && out->now != 0 && compared_within(c, out->n[0].node, out->n[1].node);
    }
    return r;
}

/* What the reading asked of a node replaced: one made again under its handle may still answer
 * (read_node), and one that is gone, or stands where it is not looked for, no longer does, unless
 * it was only looked through. */
static litryn_result read_replaced(comparison *c, const replaced *old)
{
    reading *w = c->reading;
    if (old->now != 0 && !old->both)
    {
        const litryn_result r = read_node(c, old->index, old->n);
        return r == LITRYN_OK ? read_holder(c, old->index) : r;
    }
    w->out->stands = w->out->stands && !(litryn_authored_reads_asked(w->asked, old->index) &
                                         ~(litryn_u32)LITRYN_ASKED_HELD);
    return LITRYN_OK;
}

/* `found` with the replaced nodes `below` in it, the next one last, as `met`. A node both sides
 * have, saying what it said, waits to be compared wherever it stands now, a text made again too,
 * and only what lies between two of those differs. What the reading asked of the others is looked
 * at (read_replaced), and what else the two have is still found, for a text's items are compared
 * one by one. */
static litryn_result read_apart(comparison *c, const pending *found)
{
    reading *w = c->reading;
    pending part = *found;
    litryn_result r = LITRYN_OK;
    while (r == LITRYN_OK && w->below.length != 0)
    {
        const reuse_ref ref = ((const reuse_ref *)w->below.data)[--w->below.length];
        replaced old;
        two_spans own = {0};
        size_t call;
        r = replaced_node(c, ref, &old);
        if (r != LITRYN_OK)
        {
            break;
        }
        const standing *n = old.n;
        for (int s = 0; old.both && s < 2; ++s)
        {
            node_bytes(&n[s], &own.start[s], &own.end[s], &call);
        }
        if (old.both && own.start[0] >= part.bytes.start[0] && own.start[1] >= part.bytes.start[1])
        {
            const two_spans left = part.bytes;
            part.bytes.end[0] = own.start[0];
            part.bytes.end[1] = own.start[1];
            r = litryn_vector_append(&c->met, &part, 1);
            pending node = *found;
            node.differs = node.required = false;
            node.inside = part.inside = true;
            node.ref[0] = ref;
            node.ref[1] = old.now;
            node.base[0] = n[0].base;
            node.base[1] = n[1].base;
            r = r == LITRYN_OK ? litryn_vector_append(&c->met, &node, 1) : r;
            r = r == LITRYN_OK ? read_holder(c, old.index) : r;
            part.bytes = left;
            for (int s = 0; s < 2; ++s)
            {
                part.bytes.start[s] = own.end[s];
                part.bytes.end[s] = own.end[s] > left.end[s] ? own.end[s] : left.end[s];
            }
            continue;
        }
        r = read_replaced(c, &old);
        r = r == LITRYN_OK ? litryn_reuse_query_push_inner(c->in[0], n[0].view, n[0].node,
                                                           &(litryn_vector){0}, &w->below)
                           : r;
    }
    return r == LITRYN_OK ? litryn_vector_append(&c->met, &part, 1) : r;
}

/* The replaced children of `found` in their list: a reader of its first k children needs the same
 * handles in that prefix. */
static litryn_result read_stretch(comparison *c, const child_list lists[2], const pending *found)
{
    reading *w = c->reading;
    const size_t prefix =
        litryn_authored_reads_asked(w->asked, c->owner.index) / LITRYN_ASKED_CHILD;
    const reuse_book *book =
        c->owner.index == c->in[0]->content.index ? viewed_book(c->in[0]) : NULL;
    const size_t place =
        book == NULL ? found->first[0] : litryn_reuse_query_view_place(book, found->first[0]);
    const bool told = prefix == UINT32_MAX / LITRYN_ASKED_CHILD || place < prefix;
    w->out->stands = w->out->stands && (!told || found->count[0] == found->count[1]);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && told && w->out->stands && i < found->count[0]; ++i)
    {
        litryn_authored_handle handle[2] = {{0}, {0}};
        for (int s = 0; r == LITRYN_OK && s < 2; ++s)
        {
            child_place child;
            r = list_child(c, s, &lists[s], found->first[s] + i, &child);
            r = r == LITRYN_OK ? litryn_reuse_query_ref_to_public(c->in[s], child.ref, &handle[s])
                               : r;
        }
        w->out->stands = r == LITRYN_OK && litryn_authored_handle_equal(handle[0], handle[1]);
    }
    return r;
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

static litryn_result strand_begin(strand *t, const reuse_rope *items)
{
    t->count = t->slot = t->index = t->width = 0;
    t->leaf = NULL;
    if (items != NULL)
    {
        if (items->height >= REUSE_ROPE_CURSOR_CAPACITY - 1)
        {
            return LITRYN_ERROR_LIMIT;
        }
        t->pending[t->count++] = items;
    }
    return LITRYN_OK;
}

static bool strand_ended(const strand *t)
{
    return t->leaf == NULL && t->count == 0;
}

static const reuse_rope *strand_next(const strand *t)
{
    return t->leaf != NULL ? t->leaf : t->pending[t->count - 1];
}

/* The item that comes next. */
static const reuse_rope_item *strand_item(const strand *t)
{
    const reuse_rope *next = strand_next(t);
    while (!next->leaf)
    {
        next = next->left;
    }
    return &next->items[t->leaf != NULL ? t->slot : 0];
}

/* The bytes before the child that comes next: of the list's first, those that open it too, and
 * of one no longer the first, or first now, not the same though they are as many. */
static size_t strand_gap(const strand *t)
{
    return strand_item(t)->gap_before;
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

/* The children of one node still to come: those of a sequence from byte `start` on, or children
 * [next, end) of a list. */
typedef struct apart_level
{
    strand in;
    size_t start;
    child_list list;
    size_t next, end;
} apart_level;

/* One side of a stretch of replaced nodes, as what they hold is walked: the innermost node gone
 * into, those round it waiting in comparison.levels, and the child that comes next. */
typedef struct apart
{
    apart_level at;
    child_place child;
    /* Since the last child both sides have: whether something only this side has was passed,
     * whether a node gone into began, and how many ended. */
    bool differs, begins;
    size_t left;
} apart;

static bool apart_ended(const apart *a)
{
    return strand_ended(&a->at.in) && a->at.next == a->at.end;
}

/* Out of what holds nothing more, up to what does; with nothing left the side has ended. */
static void apart_leave(comparison *c, int s, apart *a)
{
    litryn_vector *round = &c->levels[s];
    while (apart_ended(a) && round->length != 0)
    {
        a->at = ((const apart_level *)round->data)[--round->length];
        ++a->left;
    }
}

/* The child that comes next, of a side that has not ended. */
static litryn_result apart_next(comparison *c, int s, apart *a)
{
    const apart_level *at = &a->at;
    if (strand_ended(&at->in))
    {
        return list_child(c, s, &at->list, at->next, &a->child);
    }
    const reuse_rope_item *item = strand_item(&at->in);
    const size_t start = at->start + at->in.width + item->gap_before;
    a->child = (child_place){item->child, start, start, start + item->extent};
    return LITRYN_OK;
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

/* Whether what a replaced node holds is looked at, one that the other side has not: a paragraph's
 * children, a mark's, or those of a construct's body, as *inner. A reading, which asked each node
 * itself, looks into long paragraphs alone. */
static litryn_result apart_holds(comparison *c, int s, const standing *node, child_list *inner,
                                 bool *holds)
{
    const reuse_node *n = node->node;
    standing in = *node;
    *holds = c->reading
                 ? n->kind == LITRYN_AUTHORED_PARAGRAPH && n->children.start == REUSE_BODY_CHILDREN
                 : n->kind == LITRYN_AUTHORED_PARAGRAPH || litryn_authored_is_mark(n->kind);
    for (size_t i = held_count(n); !c->reading && !*holds && i-- > n->children.count;)
    {
        const reuse_entry *entry;
        const reuse_ref content = held_node(node, i, &entry);
        if (!is_called_with(c, n, entry))
        {
            const litryn_result status = find_node(c, s, content, node->base, &in);
            if (status != LITRYN_OK)
            {
                return status;
            }
            *holds = true;
        }
    }
    return *holds ? list_children(c, s, &in, inner) : LITRYN_OK;
}

/* Past the child that comes next, which the other side has not, and into what it holds. */
static litryn_result apart_step(comparison *c, int s, apart *a)
{
    const reuse_ref ref = a->child.ref;
    standing node;
    child_list inner;
    bool holds = false;
    if (strand_ended(&a->at.in))
    {
        ++a->at.next;
    }
    else
    {
        strand_step(&a->at.in);
    }
    a->differs = true;
    litryn_result status = find_node(c, s, ref, a->child.base, &node);
    status = status == LITRYN_OK ? apart_holds(c, s, &node, &inner, &holds) : status;
    if (status == LITRYN_OK && holds)
    {
        a->begins = true;
        status = litryn_vector_append(&c->levels[s], &a->at, 1);
        a->at = (apart_level){.start = inner.start};
        if (inner.items != NULL)
        {
            status = status == LITRYN_OK ? strand_begin(&a->at.in, inner.items) : status;
        }
        else
        {
            a->at.list = inner;
            a->at.end = inner.count;
        }
    }
    if (status == LITRYN_OK && c->reading && s == 0)
    {
        replaced old;
        if (!holds)
        {
            return litryn_vector_append(&c->reading->below, &ref, 1);
        }
        status = replaced_node(c, ref, &old);
        status = status == LITRYN_OK ? read_replaced(c, &old) : status;
    }
    return status;
}

/* Whether the two children that come next are one node, which both sides then pass; else which side
 * passes its: one that the other side has not, or has in another node than these. */
static litryn_result apart_meet(comparison *c, const apart side[2], bool *one, bool pass[2])
{
    const reuse_ref ref[2] = {side[0].child.ref, side[1].child.ref};
    reuse_ref other[2];
    *one = ref[0] == ref[1];
    pass[0] = pass[1] = *one;
    for (int s = 0; !*one && s < 2; ++s)
    {
        const litryn_result status = counterpart(c, s, ref[s], &other[s]);
        if (status != LITRYN_OK)
        {
            return status;
        }
        pass[s] = other[s] == REUSE_REF_NONE;
    }
    if (*one || pass[0] || pass[1])
    {
        return LITRYN_OK;
    }
    *one = pass[0] = pass[1] = other[0] == ref[1];
    if (!*one)
    {
        /* What both sides have stands in one order, so the first one's place now tells. */
        reuse_saying sides = {.in = {c->in[0], c->in[1]}};
        standing n;
        const litryn_result status = stand(&sides, 1, other[0], &n);
        if (status != LITRYN_OK)
        {
            return status;
        }
        size_t start;
        size_t end;
        size_t call;
        node_bytes(&n, &start, &end, &call);
        pass[0] = start <= side[1].child.start;
        pass[1] = !pass[0];
    }
    return LITRYN_OK;
}

/* `part` is one range that differs, for a reading with the replaced nodes `below` in it, the last
 * one last. */
static litryn_result apart_differs(comparison *c, pending *part)
{
    litryn_result status = LITRYN_OK;
    if (c->reading)
    {
        litryn_vector *below = &c->reading->below;
        reuse_ref *refs = below->data;
        for (size_t i = 0; i < below->length / 2; ++i)
        {
            const reuse_ref ref = refs[i];
            refs[i] = refs[below->length - 1 - i];
            refs[below->length - 1 - i] = ref;
        }
        status = read_apart(c, part);
    }
    else
    {
        status = litryn_vector_append(&c->met, part, 1);
    }
    part->inside = true;
    return status;
}

/* The child that comes next on each side is one node: what lies between it and the one before it,
 * `part`, differs where something only one side has stood there, where a node gone into began or
 * where more of them ended than on the other side.
 * That then differs up to a byte of this child, which no reading needs, for it looks at the node
 * itself. The child is compared where it was made again. */
static litryn_result apart_one(comparison *c, const apart side[2], pending *part)
{
    const bool begins = !c->reading && (side[0].begins || side[1].begins);
    bool differs = side[0].differs || side[1].differs || side[0].left != side[1].left;
    litryn_result status = LITRYN_OK;
    pending node = *part;
    node.differs = false;
    for (int s = 0; s < 2; ++s)
    {
        node.ref[s] = side[s].child.ref;
        node.base[s] = side[s].child.base;
        part->bytes.end[s] = side[s].child.start + begins;
    }
    differs = differs || part->bytes.end[0] - part->bytes.start[0] !=
                             part->bytes.end[1] - part->bytes.start[1];
    if (differs)
    {
        status = apart_differs(c, part);
    }
    else if (c->reading)
    {
        read_gap(c, part->bytes.start[0], part->bytes.end[0]);
    }
    if (status == LITRYN_OK && node.ref[0] != node.ref[1])
    {
        node.inside = part->inside;
        status = litryn_vector_append(&c->met, &node, 1);
        part->inside = true;
    }
    return status;
}

/* What is left of the side before once the other has ended, for a reading to look at. */
static litryn_result apart_rest(comparison *c, apart *a)
{
    litryn_result status = LITRYN_OK;
    for (apart_leave(c, 0, a); status == LITRYN_OK && !apart_ended(a); apart_leave(c, 0, a))
    {
        if (!strand_ended(&a->at.in) && a->at.in.leaf == NULL)
        {
            strand_open(&a->at.in);
            continue;
        }
        status = apart_next(c, 0, a);
        status = status == LITRYN_OK ? apart_step(c, 0, a) : status;
    }
    return status;
}

/* `found` with what its nodes hold, however deep, as `met`: a child in one of them that the other
 * side has in one too is one both have, however those were parted, joined or given another name,
 * and only what lies between two of those differs, with where a node begins that only one side
 * has. */
static litryn_result meet_apart(comparison *c, const child_list lists[2], const pending *found)
{
    apart side[2];
    pending part = *found;
    if (c->reading)
    {
        c->reading->below.length = 0;
    }
    for (int s = 0; s < 2; ++s)
    {
        c->levels[s].length = 0;
        side[s] = (apart){.at = {.list = lists[s],
                                 .next = found->first[s],
                                 .end = found->first[s] + found->count[s]}};
    }
    while (true)
    {
        apart_leave(c, 0, &side[0]);
        apart_leave(c, 1, &side[1]);
        if (apart_ended(&side[0]) || apart_ended(&side[1]))
        {
            break;
        }
        ++c->visited;
        strand *x = &side[0].at.in;
        strand *y = &side[1].at.in;
        const bool within[2] = {!strand_ended(x) && x->leaf == NULL,
                                !strand_ended(y) && y->leaf == NULL};
        const bool tree = within[0] && within[1] && strand_next(x) == strand_next(y);
        if (!tree && within[0] && (!within[1] || strand_next(x)->height >= strand_next(y)->height))
        {
            strand_open(x);
            continue;
        }
        if (!tree && within[1])
        {
            strand_open(y);
            continue;
        }
        bool one = tree;
        bool pass[2] = {tree, tree};
        litryn_result status = apart_next(c, 0, &side[0]);
        status = status == LITRYN_OK ? apart_next(c, 1, &side[1]) : status;
        status = status == LITRYN_OK && !tree ? apart_meet(c, side, &one, pass) : status;
        status = status == LITRYN_OK && one ? apart_one(c, side, &part) : status;
        for (int s = 0; status == LITRYN_OK && s < 2; ++s)
        {
            apart *a = &side[s];
            if (!one)
            {
                status = pass[s] ? apart_step(c, s, a) : LITRYN_OK;
                continue;
            }
            if (tree)
            {
                strand_pass(&a->at.in);
            }
            else if (strand_ended(&a->at.in))
            {
                ++a->at.next;
            }
            else
            {
                strand_step(&a->at.in);
            }
            a->differs = a->begins = false;
            a->left = 0;
            part.bytes.start[s] = tree ? a->at.start + a->at.in.width : a->child.end;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    bool differs = side[0].left != side[1].left;
    for (int s = 0; s < 2; ++s)
    {
        differs = differs || side[s].differs || !apart_ended(&side[s]);
        /* The last child may take in the line's end that `found` leaves out. */
        part.bytes.end[s] =
            found->bytes.end[s] > part.bytes.start[s] ? found->bytes.end[s] : part.bytes.start[s];
    }
    const litryn_result status = c->reading ? apart_rest(c, &side[0]) : LITRYN_OK;
    if (status != LITRYN_OK)
    {
        return status;
    }
    differs = differs ||
              part.bytes.end[0] - part.bytes.start[0] != part.bytes.end[1] - part.bytes.start[1];
    if (!differs && c->reading)
    {
        read_gap(c, part.bytes.start[0], part.bytes.end[0]);
    }
    return differs ? apart_differs(c, &part) : LITRYN_OK;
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
        if (c->reading)
        {
            read_gap(c, from[0], to[0]);
        }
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
    if (c->reading)
    {
        read_gap(c, from[0], from[0] + head);
        read_gap(c, to[0] - tail, to[0]);
        const litryn_result status = read_stretch(c, lists, &found);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return meet_apart(c, lists, &found);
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

static litryn_u64 strand_key(const strand *t)
{
    return t->leaf != NULL ? t->leaf->items[t->slot].order_key : strand_next(t)->first_key;
}

/* The stretches of two sequences between what they share, a subtree or an item at its key. */
static litryn_result meet_items(comparison *c, const child_list lists[2])
{
    strand side[2];
    stretch open = {.from = {lists[0].from, lists[1].from}};
    for (int s = 0; s < 2; ++s)
    {
        const litryn_result status = strand_begin(&side[s], lists[s].items);
        if (status != LITRYN_OK)
        {
            return status;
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

/* Whether a list's children are held as a sequence (litryn_authored_reuse_sequence). */
static bool in_sequence(const child_list *l)
{
    return l->holder.node->children.start == REUSE_BODY_CHILDREN;
}

/* What of a node's children may differ, as `met`. */
static litryn_result meet_children(comparison *c, const child_list lists[2])
{
    c->met.length = 0;
    if (in_sequence(&lists[0]) && in_sequence(&lists[1]))
    {
        return meet_items(c, lists);
    }
    const stretch all = {.end = {lists[0].count, lists[1].count},
                         .from = {lists[0].from, lists[1].from},
                         .to = {lists[0].to, lists[1].to}};
    return meet_stretch(c, lists, &all);
}

/* Whether node `ref` of each side is one node. */
static bool same_node(const comparison *c, const standing n[2], const reuse_ref ref[2])
{
    return n[0].view->reverse_nodes[ref_slot(ref[0])] ==
               n[1].view->reverse_nodes[ref_slot(ref[1])] &&
           compared_within(c, n[0].node, n[1].node);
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

/* Give each candidate change of a followed body's children a slot, and of those of each Content
 * node both sides have inside one. Only changes the walk reaches and marks are stated. */
static litryn_result read_items(comparison *c, size_t parent)
{
    reading *w = c->reading;
    const bool followed =
        parent || (litryn_authored_reads_asked(w->asked, c->owner.index) & LITRYN_ASKED_ITEMS);
    litryn_followed_body body = {.content = c->owner, .first = w->items.length};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; followed && r == LITRYN_OK && i < c->met.length; ++i)
    {
        pending *p = (pending *)c->met.data + i;
        const item_change item = {
            .parent = parent,
            .change = {.first = p->first[0], .was = p->count[0], .made = p->count[1]}};
        r = p->inside ? LITRYN_OK : litryn_vector_append(&w->items, &item, 1);
        p->outer = w->items.length;
    }
    body.count = w->items.length - body.first;
    return r == LITRYN_OK && followed ? litryn_vector_append(&w->out->bodies, &body, 1) : r;
}

/* What of one node may differ waits to be compared, in order, as part of `p`. */
static litryn_result wait_met(comparison *c, const pending *p)
{
    litryn_result status = LITRYN_OK;
    for (size_t i = c->met.length; status == LITRYN_OK && i-- > 0;)
    {
        pending inner = ((const pending *)c->met.data)[i];
        inner.outer = inner.outer ? inner.outer : p->outer;
        inner.called = p->called;
        inner.behind = p->behind;
        inner.whole = p->whole;
        status = litryn_vector_append(&c->waiting, &inner, 1);
    }
    return status;
}

/* One node whose children are a list as each side has it: what of them may differ waits to be
 * compared, and its delimiters round them. */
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
    if (status == LITRYN_OK && c->reading)
    {
        status = c->met.length ? read_only_call(c, c->owner.index) : LITRYN_OK;
        if (status == LITRYN_OK && n[0].node->kind == LITRYN_AUTHORED_CONTENT)
        {
            status = read_items(c, p->outer);
            if (status == LITRYN_OK && in_sequence(&lists[0]) != in_sequence(&lists[1]))
            {
                /* A reader took what it is in by its children on one side alone, though none
                 * differ. */
                const two_spans at = {.start = {lists[0].from, lists[1].from},
                                      .end = {lists[0].from, lists[1].from}};
                items_touch(c->reading, p, at);
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = wait_delimiter(c, p,
                                (two_spans){.start = {lists[0].to, lists[1].to},
                                            .end = {lists[0].close, lists[1].close}});
    }
    if (status == LITRYN_OK)
    {
        status = wait_met(c, p);
    }
    return status == LITRYN_OK
               ? wait_delimiter(c, p,
                                (two_spans){.start = {lists[0].opened, lists[1].opened},
                                            .end = {lists[0].from, lists[1].from}})
               : status;
}

/* Another node on each side, for a reading. */
static litryn_result compare_other(comparison *c, const pending *p, const standing n[2],
                                   two_spans whole)
{
    reading *w = c->reading;
    const bool handle = n[0].view->reverse_nodes[ref_slot(p->ref[0])] ==
                        n[1].view->reverse_nodes[ref_slot(p->ref[1])];
    pending found = *p;
    found.differs = true;
    found.inside = false;
    found.bytes = whole;
    w->out->stands = w->out->stands && (handle || !p->required);
    c->owner = litryn_authored_handle_null(); /* What held a node in here is not known. */
    w->below.length = 0;
    c->met.length = 0;
    litryn_result status = litryn_vector_append(&w->below, &p->ref[0], 1);
    status = status == LITRYN_OK ? read_apart(c, &found) : status;
    return status == LITRYN_OK ? wait_met(c, p) : status;
}

/* One node as each side has it: another node, all of it, or else what it holds waits to be
 * compared. Where that is no list both hold as many, one for one, for a node made with others is
 * another. */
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
    if (!same_node(c, n, p->ref))
    {
        return c->reading ? compare_other(c, p, n, whole) : differ(c, p, whole);
    }
    litryn_u32 asked = 0;
    if (c->reading)
    {
        c->owner.index = n[0].view->reverse_nodes[ref_slot(p->ref[0])];
        asked = litryn_authored_reads_asked(c->reading->asked, c->owner.index);
        const litryn_result checked =
            c->reading->out->stands ? read_node(c, c->owner.index, n) : LITRYN_OK;
        if (checked != LITRYN_OK)
        {
            return checked;
        }
    }
    if (lists_children(n))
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
        inner.required = entry[0] != NULL
                             ? (asked & LITRYN_ASKED_ENTRIES) != 0
                             : i < asked / LITRYN_ASKED_CHILD ||
                                   asked / LITRYN_ASKED_CHILD == UINT32_MAX / LITRYN_ASKED_CHILD;
        if (!c->reading && !p->called && entry[0] != NULL && is_called_with(c, n[0].node, entry[0]))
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

static void join_changes(child_change *to, const child_change *next)
{
    to->was += next->was;
    to->made += next->made;
    to->bytes = joined(to->bytes, next->bytes);
    to->after = false; /* It stands between the two now, if one did. */
}

/* Whether two results of a domain hold the same other files in one order: a file keeps its body for
 * as long as it stays one of the book's. */
static bool same_files(const litryn_authored_reuse_result *a, const litryn_authored_reuse_result *b)
{
    const reuse_book *const x = viewed_book(a);
    const reuse_book *const y = viewed_book(b);
    if (x == NULL || y == NULL)
    {
        return x == y;
    }
    bool same = x->file_count == y->file_count && x->main_entry == y->main_entry &&
                x->detached == y->detached;
    for (size_t i = 0; same && i < x->file_count; ++i)
    {
        same = x->files[i].body == y->files[i].body;
    }
    return same;
}

/* Changes from `first` on of the edited file's root children, in `changes`, as those of the views
 * `in`, where the other files' stand among them. False where some of those stand elsewhere now. */
static bool place_in_views(const litryn_authored_reuse_result *const in[2], litryn_vector *changes,
                           size_t first)
{
    const reuse_book *const book[2] = {viewed_book(in[0]), viewed_book(in[1])};
    if (book[0] == NULL)
    {
        return true;
    }
    litryn_authored_child_change *change = changes->data;
    size_t own = 0;  /* What the changes so far make of the edited file's children, modular, */
    size_t view = 0; /* and of the view's. */
    bool stands = true;
    for (size_t i = first; stands && i < changes->length; ++i)
    {
        size_t start[2];
        size_t count[2] = {change[i].was, change[i].made};
        for (int s = 0; s < 2; ++s)
        {
            const size_t at = change[i].first + (s == 0 ? 0 : own);
            start[s] = litryn_reuse_query_view_place(book[s], at);
            count[s] = count[s] == 0 ? 0
                                     : litryn_reuse_query_view_place(book[s], at + count[s] - 1) +
                                           1 - start[s];
        }
        own += change[i].made - change[i].was;
        stands = start[1] == start[0] + view;
        change[i].first = start[0];
        change[i].was = count[0];
        change[i].made = count[1];
        view += count[1] - count[0];
    }
    return stands && book[1]->children == book[0]->children + view;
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
            at.after = after;
            at.before = !after;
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
                                                         at->bytes.end[1] - at->bytes.start[1],
                                                     .before = at->before,
                                                     .after = at->after};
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
            reuse_group_place place = {0};
            status = litryn_reuse_query_group_base(c->in[s], group, &place);
            base = place.base;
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
    *one = same_node(c, n, ref);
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
 * node or it is another file's. */
static litryn_result find_round(const litryn_authored_result *was, litryn_authored_handle text,
                                litryn_vector *round)
{
    litryn_authored_body body = {.content = text};
    litryn_authored_origin first;
    if (!litryn_authored_handle_is_valid(text) ||
        litryn_authored_result_origin(was, text, 0, &first) != LITRYN_OK || first.source_entry != 0)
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
                                   bool root, litryn_authored_changes *out)
{
    litryn_result status = state_children(found, count, &out->children);
    const bool placed = !root || status != LITRYN_OK || place_in_views(c->in, &out->children, 0);
    for (size_t i = 0; status == LITRYN_OK && i < c->touched.length; ++i)
    {
        const two_spans *t = (const two_spans *)c->touched.data + i;
        const litryn_edit_range range = {
            .start = t->start[0], .end = t->end[0], .length = t->end[1] - t->start[1]};
        status = litryn_vector_append(&out->touched, &range, 1);
    }
    out->stated = status == LITRYN_OK && placed;
    if (!out->stated)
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
        was->reuse->numbering != now->reuse->numbering || !same_files(was->reuse, now->reuse))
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
    INIT_COMPARISON(&c.levels[0], apart_level);
    INIT_COMPARISON(&c.levels[1], apart_level);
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
        c.differs = p->inside && c.differs;
        status = compare(&c, p);
        const bool whole = i + 1 == asked.length || !p[1].inside;
        if (status == LITRYN_OK && c.differs && whole)
        {
            const child_change change = {
                .first = p->first[0], .was = p->count[0], .made = p->count[1], .bytes = c.within};
            status = litryn_vector_append(&found, &change, 1);
        }
    }
    if (status == LITRYN_OK)
    {
        status = state_changes(&c, &found, lists[0].count,
                               litryn_authored_handle_equal(was_content, was->reuse->content), out);
    }
    out->visited = c.visited;
    litryn_vector_destroy(&found);
    litryn_vector_destroy(&asked);
    litryn_vector_destroy(&c.levels[1]);
    litryn_vector_destroy(&c.levels[0]);
    litryn_vector_destroy(&c.round);
    litryn_vector_destroy(&c.touched);
    litryn_vector_destroy(&c.met);
    litryn_vector_destroy(&c.waiting);
    return status;
}

/* A document node is made with each result. Its configuration and references are not
 * inherited from the preceding root. Compare the public handles of their targets. */
static litryn_result read_document(comparison *c)
{
    litryn_authored_followed *out = c->reading->out;
    const litryn_authored_handle root = c->in[0]->root;
    if (!litryn_authored_handle_equal(root, c->in[1]->root) ||
        !litryn_authored_handle_equal(c->in[0]->content, c->in[1]->content))
    {
        out->stands = false;
        return LITRYN_OK;
    }
    standing n[2];
    litryn_result r = find_node(c, 0, c->in[0]->root_ref, 0, &n[0]);
    if (r == LITRYN_OK)
    {
        r = find_node(c, 1, c->in[1]->root_ref, 0, &n[1]);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const reuse_node *a = n[0].node;
    const reuse_node *b = n[1].node;
    out->stands =
        a->payload.configuration.declaration_count == b->payload.configuration.declaration_count &&
        a->payload.configuration.structurally_valid ==
            b->payload.configuration.structurally_valid &&
        a->references.count == b->references.count && !a->issues.count && !b->issues.count;
    for (size_t i = 0; r == LITRYN_OK && out->stands && i < a->references.count; ++i)
    {
        litryn_authored_reference x;
        litryn_authored_reference y;
        r = litryn_authored_result_reference(out->was, root, i, &x);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_reference(out->now, root, i, &y);
        }
        out->stands =
            r == LITRYN_OK && x.kind == y.kind && litryn_authored_handle_equal(x.target, y.target);
    }
    if (r == LITRYN_OK && out->stands)
    {
        r = read_node(c, root.index, n);
    }
    if (r == LITRYN_OK)
    {
        /* The changes of every text are collected whatever answer has changed: one that a
         * declaration or a page in a text gave asks for the declarations to be read again, not
         * for what the texts hold. */
        const pending p = {.ref = {c->in[0]->content_ref, c->in[1]->content_ref}};
        r = compare(c, &p);
        out->items = r == LITRYN_OK;
    }
    return r;
}

/* Put each changed body beside the changes to its own children. */
static litryn_result finish_reading(comparison *c)
{
    const reading *w = c->reading;
    litryn_authored_followed *out = w->out;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < c->touched.length; ++i)
    {
        const two_spans *t = (const two_spans *)c->touched.data + i;
        r = litryn_edit_map_state(&out->changes, LITRYN_EDIT_SOURCE, t->start[0], t->end[0],
                                  t->end[1] - t->start[1]);
    }
    litryn_edit_map_settle(&out->changes);
    const litryn_edit_index index = litryn_edit_map_index(&out->changes, LITRYN_EDIT_SOURCE);
    if (r != LITRYN_OK || !(out->changes.known & (1u << LITRYN_EDIT_SOURCE)) ||
        c->in[0]->source.length + litryn_edit_index_moved(&index, index.count) !=
            c->in[1]->source.length)
    {
        out->items = out->stands = false;
        return r;
    }
    litryn_vector found;
    r = litryn_vector_init(&found, c->waiting.allocator, sizeof(child_change),
                           alignof(child_change));
    const item_change *items = w->items.data;
    litryn_followed_body *bodies = out->bodies.data;
    for (size_t i = 0; r == LITRYN_OK && i < out->bodies.length; ++i)
    {
        litryn_followed_body body = bodies[i];
        found.length = 0;
        for (size_t k = 0; r == LITRYN_OK && k < body.count; ++k)
        {
            const item_change *item = items + body.first + k;
            if (item->touched)
            {
                r = litryn_vector_append(&found, &item->change, 1);
            }
        }
        body.first = out->children.length;
        if (r == LITRYN_OK && found.length)
        {
            reuse_view *view;
            reuse_node *node;
            r = litryn_reuse_query_public_to_node_ref(c->in[0], body.content, NULL, &view, &node);
            if (r == LITRYN_OK)
            {
                r = state_children(&found, litryn_reuse_query_child_count(c->in[0], node),
                                   &out->children);
            }
            if (r == LITRYN_OK && litryn_authored_handle_equal(body.content, c->in[0]->content) &&
                !place_in_views(c->in, &out->children, body.first))
            {
                out->items = out->stands = false;
            }
        }
        body.count = out->children.length - body.first;
        bodies[i] = body;
    }
    litryn_vector_destroy(&found);
    return r;
}

litryn_result litryn_authored_reads_follow(const litryn_authored_result *was,
                                           const litryn_authored_result *now,
                                           const litryn_source *source,
                                           litryn_authored_followed *out)
{
    if (!out || !now || !source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_followed){.was = was, .now = now};
    if (!was || !was->reads || !was->reuse || !now->reuse ||
        was->reuse->domain != now->reuse->domain ||
        was->reuse->numbering != now->reuse->numbering || !same_files(was->reuse, now->reuse))
    {
        return LITRYN_OK;
    }
    if (litryn_source_revision(source) != now->reuse->source.revision ||
        litryn_source_length(source) != now->reuse->source.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reading w = {.source = source,
                 .asked = was->reads,
                 .out = out,
                 .sides = {.in = {was->reuse, now->reuse}}};
    comparison c = {.in = {was->reuse, now->reuse}, .reading = &w};
    const litryn_allocator a = now->allocator;
    litryn_edit_map_init(&out->changes, a);
    litryn_result r = LITRYN_OK;
#define START(v, type) \
    if (r == LITRYN_OK) \
    r = litryn_vector_init(&(v), a, sizeof(type), alignof(type))
    START(out->around, litryn_followed_origin);
    START(out->bodies, litryn_followed_body);
    START(out->children, litryn_authored_child_change);
    START(w.items, item_change);
    START(w.below, reuse_ref);
    START(c.waiting, pending);
    START(c.met, pending);
    START(c.touched, two_spans);
    START(c.levels[0], apart_level);
    START(c.levels[1], apart_level);
#undef START
    out->stands = !litryn_authored_reads_whole(w.asked);
    if (r == LITRYN_OK && out->stands)
    {
        r = read_document(&c);
    }
    if (r == LITRYN_OK && out->items)
    {
        r = finish_reading(&c);
    }
    out->visited = c.visited;
    out->stated = r == LITRYN_OK;
    out->stands = out->stands && out->stated;
    out->items = out->items && out->stated;
    litryn_vector_destroy(&c.levels[1]);
    litryn_vector_destroy(&c.levels[0]);
    litryn_vector_destroy(&c.touched);
    litryn_vector_destroy(&c.met);
    litryn_vector_destroy(&c.waiting);
    litryn_vector_destroy(&w.below);
    litryn_vector_destroy(&w.items);
    return r;
}
