/* The graph's text chunks (PUBLISHING "The graph's text chunks"): each root child's text as a
 * driver sequence of its items, those of a long block or list in it too, each chunk listing the
 * nodes of its item the graph's walks read, so that a walk reads just the items holding something
 * for it and an edit makes again just the items it replaced. */
#include "authored_children.h"
#include "authored_reuse.h"
#include "chunk_driver.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdlib.h>
#include <string.h>

/* A reading of a text stops this deep in it (LITRYN_SEMANTIC_MAX_DEPTH): an item reaching it is
 * read, whatever it holds. */
#define READ_DEPTH (LITRYN_SEMANTIC_MAX_DEPTH - 1u)

/* A node waiting in a walk of an item, and how deep in the item it stands. */
typedef struct pending_node
{
    litryn_authored_handle node;
    unsigned depth;
} pending_node;

/* Names and warnings read records, symbols, Lua and problems, each where it is and not what holds
 * one. A call contributes its own site for a picture, an unresolved name or a break. The other site
 * and style readers use only its arguments. A Content body is not an argument to those readers:
 * visit its descendants independently. Semantic reading and page placement have their own counts
 * below.
 *
 * With a stack, enqueue the children here so each entry is opened once: the
 * last first, so the walk meets what is written in its order, options before
 * a body. Outside the items skip the children already covered by a text
 * sequence. The full verification walk visits each node by handle without a
 * stack. With `listed` an item is one of a list whose head is another part. */
static litryn_result graph_node(collector *c, pending_node at, const litryn_authored_node_info *n,
                                litryn_vector *stack, bool covered, bool listed, bool *read,
                                bool *semantic)
{
    const bool invocation = n->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    *read = n->kind == LITRYN_AUTHORED_SYMBOL || n->kind == LITRYN_AUTHORED_RECORD ||
            n->kind == LITRYN_AUTHORED_LUA || n->kind == LITRYN_AUTHORED_MISSING ||
            (n->flags & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) || n->issue_count;
    for (size_t i = stack && !covered ? n->child_count : 0; i-- > 0;)
    {
        pending_node child = {.depth = at.depth + 1};
        TRY(litryn_authored_result_child(c->authored, at.node, i, &child.node));
        if (litryn_authored_handle_is_valid(child.node))
        {
            TRY(litryn_vector_append(stack, &child, 1));
        }
    }
    for (size_t i = stack || (invocation && !*read) ? n->entry_count : 0; i-- > 0;)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, at.node, i, &e));
        if (invocation && e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            *read = true;
        }
        if (stack && litryn_authored_handle_is_valid(e.target))
        {
            const pending_node child = {.node = e.target, .depth = at.depth + 1};
            TRY(litryn_vector_append(stack, &child, 1));
        }
    }
    if (invocation && (!*read || semantic))
    {
        litryn_authored_construct_info call;
        TRY(litryn_authored_result_construct(c->authored, at.node, &call));
        if (semantic)
        {
            *semantic = litryn_semantic_reads_invocation(call.core_form) ||
                        (listed && call.core_form == LITRYN_AUTHORED_CORE_ITEM);
        }
        *read = *read || call.core_form == LITRYN_AUTHORED_CORE_NONE ||
                call.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL ||
                call.core_form == LITRYN_AUTHORED_CORE_ANCHORED ||
                call.core_form == LITRYN_AUTHORED_CORE_BREAK;
    }
    return LITRYN_OK;
}

/* A chunk's record is what its item gives the semantic index, for an item that gives it something:
 * read from the item alone, so an edit reads again just the items it replaced. */
static void facts_hold(void *user, const void *record)
{
    (void)user;
    litryn_semantic_facts_hold(record);
}

static void facts_drop(void *user, const void *record)
{
    (void)user;
    litryn_semantic_facts_drop(record);
}

static const litryn_driver_records facts_records = {.hold = facts_hold, .drop = facts_drop};

static litryn_semantic_reader reader(const collector *c)
{
    return (litryn_semantic_reader){
        .source = c->model->source, .id = c->model->id, .authored = c->authored};
}

/* Whether a chunk is all of a block or a list but its children, which other chunks are of. */
static bool is_head(const litryn_semantic_unit *at)
{
    return litryn_authored_handle_is_valid(at->inner);
}

static litryn_result item_facts(collector *c, const litryn_semantic_unit *at,
                                litryn_driver_build *b)
{
    const litryn_semantic_reader from = reader(c);
    const litryn_semantic_facts *facts = NULL;
    TRY(litryn_semantic_facts_make(c->model->allocator, &from, at, &facts));
    const litryn_result r = litryn_driver_build_record(b, facts);
    litryn_semantic_facts_drop(facts);
    return r;
}

/* The text the call `item` holds: its one Content argument, null for none and for more. */
static litryn_result text_of(collector *c, litryn_authored_handle item, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    size_t count = 0;
    litryn_authored_node_info n;
    TRY(node(c, item, &n));
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, item, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = count++ ? litryn_authored_handle_null() : e.target;
        }
    }
    return LITRYN_OK;
}

/* The chunk of what stands `at` appended to `b`: its counts and, as further identities, the nodes
 * in it a walk of every node reads, in the order the walk meets them. `stack` is scratch. */
static litryn_result item_chunk(collector *c, const litryn_semantic_unit *at,
                                litryn_driver_build *b, litryn_vector *stack, litryn_vector *found)
{
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    stack->length = 0;
    found->length = 0;
    const pending_node first = {.node = at->item, .depth = at->depth};
    TRY(litryn_vector_append(stack, &first, 1));
    while (stack->length)
    {
        const pending_node in = ((const pending_node *)stack->data)[--stack->length];
        litryn_authored_node_info n;
        const bool covered = litryn_authored_handle_equal(in.node, at->inner);
        TRY(covered ? itself(c, in.node, &n) : node(c, in.node, &n));
        bool read = false;
        bool semantic = false;
        TRY(graph_node(c, in, &n, stack, covered, at->listed, &read, &semantic));
        if (read)
        {
            ++count[LITRYN_PUBLISH_TEXT_NODES];
            /* Its own node is its identity: the count tells it is read. */
            const litryn_u64 identity = (litryn_u64)in.node.index + 1;
            if (!litryn_authored_handle_equal(in.node, at->item))
            {
                TRY(litryn_vector_append(found, &identity, 1));
            }
        }
        const bool format = n.kind == LITRYN_AUTHORED_EMPHASIS ||
                            n.kind == LITRYN_AUTHORED_STRONG || n.kind == LITRYN_AUTHORED_STRIKE ||
                            n.kind == LITRYN_AUTHORED_UNDERLINE;
        if (semantic || (format && !n.child_count && !n.issue_count) || in.depth >= READ_DEPTH)
        {
            ++count[LITRYN_PUBLISH_TEXT_READ];
        }
        /* Page and spread are graph sites. Names of text-only calls
         * (a footnote without options, for instance) must not enter the
         * graph's name table as a side effect of counting pages. */
        if (read && n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            const char *command = "";
            bool simple = false;
            TRY(litryn_publish_simple_name(c, in.node, &command, &simple));
            count[LITRYN_PUBLISH_TEXT_PAGES] +=
                simple && (!strcmp(command, "page") || !strcmp(command, "spread"));
        }
    }
    count[LITRYN_PUBLISH_TEXT_PARTS] = count[LITRYN_PUBLISH_TEXT_READ] != 0;
    TRY(litryn_driver_build_chunk(b, (litryn_u64)at->item.index + 1, count, NULL));
    litryn_u64 flags = at->depth == 1 ? LITRYN_PUBLISH_TEXT_OWN : 0;
    for (size_t space = 0; space <= LITRYN_PUBLISH_TEXT_PAGES; ++space)
    {
        if (count[space])
        {
            flags |= UINT64_C(1) << space;
        }
    }
    TRY(litryn_driver_build_flags(b, flags));
    const litryn_u64 *ids = found->data;
    for (size_t i = 0; i < found->length; ++i)
    {
        TRY(litryn_driver_build_identity(b, ids[i]));
    }
    return count[LITRYN_PUBLISH_TEXT_READ] ? item_facts(c, at, b) : LITRYN_OK;
}

/* The call `at`'s item could be the head of, at->call: the item, or what stands in a paragraph with
 * nothing beside it but text; null for none. `n` is what it is and `depth` how deep it stands. */
static litryn_result call_of(collector *c, litryn_semantic_unit *at, litryn_authored_node_info *n,
                             unsigned *depth)
{
    TRY(node(c, at->item, n));
    const bool paragraph = n->kind == LITRYN_AUTHORED_PARAGRAPH;
    const size_t count = paragraph ? n->child_count : 0;
    litryn_authored_child_reader children = {0};
    size_t found = !paragraph;
    at->call = at->item;
    *depth = at->depth + paragraph;
    for (size_t i = 0; found < 2 && i < count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_read_child(c->authored, at->item, i, &children, &child));
        TRY(node(c, child, &info));
        if (info.kind != LITRYN_AUTHORED_TEXT)
        {
            ++found;
            at->call = child;
            *n = info;
        }
    }
    at->call = found == 1 ? at->call : litryn_authored_handle_null();
    return LITRYN_OK;
}

/* Whether the children of `at`'s item are chunks of their own, then at->inner what they are in, and
 * how they stand, `inside`. A block's and a list's are where it holds more than an edit makes
 * again for nothing (litryn_authored_reuse_sequence), and a block's where one of them opens so. A
 * `\\title` and an `\\author` are read with all they hold, and so is a list's item. */
static litryn_result open_unit(collector *c, litryn_semantic_unit *at, litryn_semantic_unit *inside)
{
    at->inner = litryn_authored_handle_null();
    if (at->listed)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    unsigned depth;
    TRY(call_of(c, at, &n, &depth));
    if (!litryn_authored_handle_is_valid(at->call) || depth + 2 > LITRYN_SEMANTIC_MAX_DEPTH ||
        n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info call;
    TRY(litryn_authored_result_construct(c->authored, at->call, &call));
    const bool list = call.core_form == LITRYN_AUTHORED_CORE_LIST;
    bool whole = !list && call.core_form != LITRYN_AUTHORED_CORE_BLOCK;
    if (!list && !whole)
    {
        const litryn_semantic_reader from = reader(c);
        TRY(litryn_semantic_reads_byline(&from, at->call, &whole));
    }
    litryn_authored_handle text = litryn_authored_handle_null();
    TRY(whole ? LITRYN_OK : text_of(c, at->call, &text));
    if (!litryn_authored_handle_is_valid(text))
    {
        return LITRYN_OK;
    }
    *inside = (litryn_semantic_unit){
        .inner = litryn_authored_handle_null(), .depth = depth + (list ? 1 : 2), .listed = list};
    TRY(node(c, text, &n));
    bool opens = n.child_count && litryn_authored_reuse_sequence(c->authored, text);
    for (size_t i = 0; !list && !opens && i < n.child_count; ++i)
    {
        litryn_semantic_unit child = *inside;
        litryn_semantic_unit further;
        TRY(litryn_authored_result_child(c->authored, text, i, &child.item));
        TRY(open_unit(c, &child, &further));
        opens = is_head(&child);
    }
    at->inner = opens ? text : at->inner;
    return LITRYN_OK;
}

static litryn_result units_of(collector *c, litryn_authored_handle text, litryn_semantic_unit in,
                              litryn_vector *out);

/* What the chunks of `at`'s item are made from, appended to `out`: it, or its head and what those
 * of its children are. */
static litryn_result unit_chunks(collector *c, litryn_semantic_unit at, litryn_vector *out)
{
    litryn_semantic_unit inside;
    TRY(open_unit(c, &at, &inside));
    TRY(litryn_vector_append(out, &at, 1));
    return is_head(&at) ? units_of(c, at.inner, inside, out) : LITRYN_OK;
}

/* The same of every child of `text`, each standing as `in` says. */
static litryn_result units_of(collector *c, litryn_authored_handle text, litryn_semantic_unit in,
                              litryn_vector *out)
{
    litryn_authored_node_info n;
    TRY(node(c, text, &n));
    litryn_authored_child_reader children = {0};
    for (size_t i = 0; i < n.child_count; ++i)
    {
        TRY(litryn_authored_read_child(c->authored, text, i, &children, &in.item));
        TRY(unit_chunks(c, in, out));
    }
    return LITRYN_OK;
}

/* What the last chunk of `at`'s item is made from. */
static litryn_result last_unit(collector *c, litryn_semantic_unit *at)
{
    litryn_semantic_unit inside;
    TRY(open_unit(c, at, &inside));
    while (is_head(at))
    {
        litryn_authored_node_info n;
        TRY(node(c, at->inner, &n));
        TRY(litryn_authored_result_child(c->authored, at->inner, n.child_count - 1, &inside.item));
        *at = inside;
        TRY(open_unit(c, at, &inside));
    }
    return LITRYN_OK;
}

/* Scratch for making chunks: `units` what they are made from (litryn_semantic_unit), in order. */
typedef struct scratch
{
    litryn_vector stack, found, units;
} scratch;

static litryn_result scratch_init(scratch *s, litryn_allocator a)
{
    *s = (scratch){0};
    TRY(litryn_vector_init(&s->stack, a, sizeof(pending_node), _Alignof(pending_node)));
    TRY(litryn_vector_init(&s->found, a, sizeof(litryn_u64), _Alignof(litryn_u64)));
    return litryn_vector_init(&s->units, a, sizeof(litryn_semantic_unit),
                              _Alignof(litryn_semantic_unit));
}

static void scratch_destroy(scratch *s)
{
    litryn_vector_destroy(&s->stack);
    litryn_vector_destroy(&s->found);
    litryn_vector_destroy(&s->units);
}

/* How the text's own children stand. */
static litryn_semantic_unit own_child(void)
{
    return (litryn_semantic_unit){.inner = litryn_authored_handle_null(), .depth = 1};
}

/* Every item of `body` as a chunk, made from the nodes now. */
static litryn_result whole(collector *c, litryn_authored_handle body, scratch *s,
                           litryn_driver_sequence **out)
{
    s->units.length = 0;
    TRY(units_of(c, body, own_child(), &s->units));
    litryn_driver_build b;
    TRY(litryn_driver_build_init_records(&b, c->model->allocator, 0, NULL, &facts_records, NULL));
    const litryn_semantic_unit *units = s->units.data;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < s->units.length; ++i)
    {
        r = item_chunk(c, units + i, &b, &s->stack, &s->found);
    }
    r = r == LITRYN_OK ? litryn_driver_build_commit(&b, out) : r;
    litryn_driver_build_destroy(&b);
    return r;
}

/* The driver's stage for one text: each of its changes, in order, made from the units that stand
 * there now. */
typedef struct text_stage
{
    collector *c;
    const litryn_driver_sequence *last;
    scratch *s;
    const litryn_vector *bodies; /* litryn_followed_body: the bodies compared, in order. */
    size_t body;                 /* The next of them. */
    size_t change, unit;         /* The first of the text's changes, then the next to make. */
    bool lost;                   /* The changes do not fit the last chunks. */
} text_stage;

static litryn_result text_read(void *user, litryn_u64 name, const unsigned char **value,
                               size_t *length, bool *known)
{
    (void)user;
    (void)name;
    *value = NULL;
    *length = 0;
    *known = false; /* A text chunk reads no name. */
    return LITRYN_OK;
}

static litryn_result text_make(void *user, litryn_driver_build *build, size_t at, size_t *end,
                               unsigned why, const void *prefix, const size_t *bases, bool *made)
{
    (void)why;
    (void)prefix;
    (void)bases;
    text_stage *t = user;
    const litryn_vector *changes = &t->c->builds->text_changes;
    const text_change *e = (const text_change *)changes->data + t->change;
    *made = t->change < changes->length && e->first == at && e->first + e->was == *end;
    const litryn_semantic_unit *units = t->s->units.data;
    for (size_t i = 0; *made && i < e->made; ++i)
    {
        TRY(item_chunk(t->c, units + t->unit++, build, &t->s->stack, &t->s->found));
    }
    t->change += *made;
    return LITRYN_OK;
}

/* A made chunk that says what one it replaced did stands for it: the head of a list keeps its
 * facts, by which the list's items are numbered, whatever is done to those. */
static void text_shape(void *user, const litryn_driver_chunk *chunk, litryn_u64 *shape)
{
    (void)user;
    *shape = chunk->identity;
}

static litryn_result text_equal(void *user, const litryn_driver_chunk *made,
                                const litryn_driver_chunk *candidate, bool *equal)
{
    (void)user;
    *equal = litryn_semantic_facts_equal(made->record, candidate->record);
    return LITRYN_OK;
}

/* The last of the text's changes so far, NULL for none. */
static text_change *last_change(const text_stage *t)
{
    const litryn_vector *changes = &t->c->builds->text_changes;
    return changes->length > t->change ? (text_change *)changes->data + changes->length - 1 : NULL;
}

/* Whether that one ends at chunk `first`: what is made there joins it. */
static bool joins(const text_stage *t, size_t first)
{
    const text_change *last = last_change(t);
    return last && last->first + last->was == first;
}

/* Chunks [first, end) of the last are now made from the units past `had`, one change with the
 * chunks before them where those are made again too. */
static litryn_result replace(text_stage *t, size_t first, size_t end, size_t had)
{
    const text_change change = {
        .first = first, .was = end - first, .made = t->s->units.length - had};
    text_change *last = last_change(t);
    t->lost = t->lost || end < first || (end == first && !joins(t, first)) ||
              (last && last->first + last->was > first);
    if (t->lost)
    {
        return LITRYN_OK;
    }
    if (last && joins(t, first))
    {
        last->was += change.was;
        last->made += change.made;
        return LITRYN_OK;
    }
    return litryn_vector_append(&t->c->builds->text_changes, &change, 1);
}

/* The first of the last chunks of child `child` of `body`; past its last child `end`, where those
 * of `body` do. */
static litryn_result chunk_of(text_stage *t, litryn_authored_handle body, size_t child, size_t end,
                              size_t *out)
{
    const litryn_authored_result *was = t->c->derive->reading.was;
    litryn_authored_node_info n;
    litryn_authored_handle item;
    TRY(litryn_authored_result_node(was, body, &n));
    *out = end;
    if (child < n.child_count)
    {
        TRY(litryn_authored_result_child(was, body, child, &item));
        *out = litryn_driver_sequence_named(t->last, (litryn_u64)item.index + 1);
    }
    t->lost = t->lost || child > n.child_count || *out > end;
    return LITRYN_OK;
}

/* The comparison of `body`, NULL where the two results' were not compared node for node. They are
 * asked for in the order they stand. */
static const litryn_followed_body *compared(text_stage *t, litryn_authored_handle body)
{
    const litryn_followed_body *rows = t->bodies->data;
    for (size_t i = t->body; i < t->bodies->length; ++i)
    {
        if (litryn_authored_handle_equal(body, rows[i].content))
        {
            t->body = i + 1;
            return rows + i;
        }
    }
    return NULL;
}

static litryn_result body_changes(text_stage *t, const litryn_followed_body *of,
                                  litryn_semantic_unit in, size_t end);

/* The chunk, before `end`, of the first of the last children of `body` from `*child` to `past` that
 * is the head of what `inner` holds, and in `*child` the one after it; SIZE_MAX for none. */
static litryn_result head_of(text_stage *t, litryn_authored_handle body,
                             litryn_authored_handle inner, size_t past, size_t end, size_t *child,
                             size_t *head)
{
    *head = SIZE_MAX;
    for (size_t k = *child; *head == SIZE_MAX && k < past; ++k)
    {
        size_t at;
        litryn_driver_chunk chunk;
        TRY(chunk_of(t, body, k, end, &at));
        t->lost = t->lost || at == end;
        if (t->lost)
        {
            return LITRYN_OK;
        }
        TRY(litryn_driver_sequence_chunk(t->last, at, &chunk));
        const litryn_semantic_facts *was = chunk.record;
        if (was && litryn_authored_handle_equal(was->inner, inner))
        {
            *child = k + 1;
            *head = at;
        }
    }
    return LITRYN_OK;
}

/* One change of the children of `body`, whose chunks ended before `end`; the children now begin
 * `at`. Of a head both have where they compare just the head is made again, and what they compare
 * is gone into; of a child that stands as it stood just the chunk beside the change, where that
 * would replace none. */
static litryn_result child_change(text_stage *t, litryn_authored_handle body,
                                  const litryn_authored_child_change *e, size_t at,
                                  litryn_semantic_unit in, size_t end)
{
    collector *c = t->c;
    litryn_vector *units = &t->s->units;
    /* The next of the last children it replaces and that one's chunk, and where those end. */
    size_t child = e->first + e->before;
    const size_t past = e->first + e->was - e->after;
    size_t first;
    size_t last;
    TRY(chunk_of(t, body, child, end, &first));
    TRY(chunk_of(t, body, past, end, &last));
    size_t had = units->length;
    for (size_t i = e->before; !t->lost && i < e->made - e->after; ++i)
    {
        litryn_semantic_unit unit = in;
        litryn_semantic_unit inside;
        TRY(litryn_authored_result_child(c->authored, body, at + i, &unit.item));
        TRY(open_unit(c, &unit, &inside));
        const litryn_followed_body *of = is_head(&unit) ? compared(t, unit.inner) : NULL;
        size_t head = SIZE_MAX;
        TRY(of ? head_of(t, body, unit.inner, past, last, &child, &head) : LITRYN_OK);
        if (head != SIZE_MAX)
        {
            TRY(litryn_vector_append(units, &unit, 1));
            TRY(replace(t, first, head + 1, had));
            TRY(chunk_of(t, body, child, end, &first));
            TRY(body_changes(t, of, inside, first));
            had = units->length;
            continue;
        }
        if (first == last && units->length == had && i != 0 && !joins(t, first))
        {
            litryn_semantic_unit beside = in;
            TRY(litryn_authored_result_child(c->authored, body, at + i - 1, &beside.item));
            TRY(last_unit(c, &beside));
            TRY(litryn_vector_append(units, &beside, 1));
            --first;
        }
        TRY(unit_chunks(c, unit, units));
    }
    if (first == last && units->length != had && !joins(t, first))
    {
        litryn_semantic_unit inside;
        t->lost = t->lost || !e->after;
        TRY(litryn_authored_result_child(c->authored, body, at + e->made - 1, &in.item));
        TRY(open_unit(c, &in, &inside));
        TRY(litryn_vector_append(units, &in, 1));
        ++last;
    }
    return first == last && units->length == had ? LITRYN_OK : replace(t, first, last, had);
}

/* The changes of the compared body `of`. */
static litryn_result body_changes(text_stage *t, const litryn_followed_body *of,
                                  litryn_semantic_unit in, size_t end)
{
    const litryn_authored_child_change *e =
        (const litryn_authored_child_change *)t->c->derive->reading.children.data + of->first;
    size_t shift = 0; /* Of the children after a change, modulo SIZE_MAX + 1. */
    for (size_t k = 0; !t->lost && k < of->count; ++k, ++e)
    {
        TRY(child_change(t, of->content, e, e->first + shift, in, end));
        shift += e->made - e->was;
    }
    return LITRYN_OK;
}

/* `last`, made from the text as the edits found it, walked to the text now: NULL in *out where the
 * driver cannot (the text then made whole). Its changes are appended to builds->text_changes. */
static litryn_result derived(collector *c, litryn_authored_handle body,
                             const litryn_driver_sequence *last, scratch *s,
                             litryn_driver_sequence **out, size_t *made)
{
    *out = NULL;
    litryn_vector *changes = &c->builds->text_changes;
    const size_t begin = changes->length;
    const size_t had = litryn_driver_sequence_count(last);
    text_stage stage = {
        .c = c, .last = last, .s = s, .bodies = &c->derive->reading.bodies, .change = begin};
    s->units.length = 0;
    /* A second composition and an untouched text have no changes. */
    const litryn_followed_body *of = compared(&stage, body);
    TRY(of ? body_changes(&stage, of, own_child(), had) : LITRYN_OK);
    litryn_vector named;
    TRY(litryn_vector_init(&named, c->model->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = LITRYN_OK;
    size_t count = had;
    for (size_t k = begin; r == LITRYN_OK && k < changes->length; ++k)
    {
        const text_change *e = (const text_change *)changes->data + k;
        count += e->made - e->was;
        for (size_t i = 0; r == LITRYN_OK && i < e->was; ++i)
        {
            const size_t at = e->first + i;
            r = litryn_vector_append(&named, &at, 1);
        }
    }
    const litryn_driver_stage driver = {.user = &stage,
                                        .read = text_read,
                                        .make = text_make,
                                        .shape = text_shape,
                                        .equal = text_equal};
    const litryn_driver_change change = {.positions = named.data, .position_count = named.length};
    litryn_driver_report report = {0};
    litryn_driver_sequence *walked = NULL;
    if (r == LITRYN_OK && !stage.lost)
    {
        r = litryn_driver_walk(c->model->allocator, last, &change, &driver, &report, &walked);
    }
    litryn_vector_destroy(&named);
    if (walked && (r != LITRYN_OK || stage.change != changes->length ||
                   litryn_driver_sequence_count(walked) != count))
    {
        litryn_driver_sequence_drop(walked);
        walked = NULL;
    }
    changes->length = walked ? changes->length : begin;
    *out = walked;
    *made = report.made;
    return r;
}

void litryn_publish_text_chunks_destroy(litryn_vector *chunks)
{
    const litryn_publishing_text_chunks *t = chunks->data;
    for (size_t i = 0; i < chunks->length; ++i)
    {
        litryn_driver_sequence_drop(t[i].items);
    }
    litryn_vector_destroy(chunks);
}

const litryn_publishing_text_chunks *litryn_publish_text_chunks_of(const collector *c,
                                                                   litryn_authored_handle body)
{
    const litryn_publishing_text_chunks *t = c->model->text_chunks.data;
    for (size_t i = 0; litryn_authored_handle_is_valid(body) && i < c->model->text_chunks.length;
         ++i)
    {
        if (litryn_authored_handle_equal(t[i].body, body))
        {
            return t + i;
        }
    }
    return NULL;
}

size_t litryn_publish_text_next(const litryn_publishing_text_chunks *t, size_t space, size_t from)
{
    if (space > LITRYN_PUBLISH_TEXT_PAGES)
    {
        return SIZE_MAX;
    }
    const size_t at = litryn_driver_sequence_find_flagged(t->items, from, UINT64_C(1) << space);
    return at < litryn_driver_sequence_count(t->items) ? at : SIZE_MAX;
}

/* The item's primary identity is the current handle plus one. The graph's
 * driver has already preserved these in story order through the splices. */
litryn_result litryn_publish_read_parts(const litryn_publishing_text_chunks *t, size_t from,
                                        size_t end, litryn_vector *parts)
{
    litryn_driver_reader names = {0};
    litryn_driver_reader records = {0};
    for (size_t at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_READ, from); at < end;
         at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_READ, at + 1))
    {
        litryn_u64 name;
        TRY(litryn_driver_identity_at(t->items, &names, at, &name));
        const litryn_semantic_part part = {.facts = litryn_driver_record_at(t->items, &records, at),
                                           .item = {(litryn_u32)(name - 1)}};
        if (!name || name - 1 >= LITRYN_AUTHORED_INDEX_NONE || !part.facts)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(litryn_vector_append(parts, &part, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_part_splices(const collector *c, litryn_authored_handle body,
                                          size_t story, litryn_vector *parts,
                                          litryn_vector *splices)
{
    const graph_basis *d = c->derive;
    const litryn_publishing_text_chunks *t = litryn_publish_text_chunks_of(c, body);
    /* A text without its own chunks can be inside an edited item (a page in
     * a paginate). Outside the stated replacements it stands unchanged.
     * stories_stand checks the body handle, position and numbering scope. */
    if (!t && litryn_authored_handle_is_valid(body) && (!d->reading.stated || d->reading.stands))
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_whole(c->authored, body, &o));
        size_t shift = 0;
        bool touched = false;
        const litryn_edit_index index =
            litryn_edit_map_index(&d->reading.changes, LITRYN_EDIT_SOURCE);
        for (size_t i = 0; !o.source_entry && !touched && i < index.count; ++i)
        {
            const litryn_edit_range *e = &index.range[i];
            const size_t at = e->start + shift;
            touched = at < o.start + o.length && at + e->length > o.start;
            shift += e->length - (e->end - e->start);
        }
        if (!touched)
        {
            return LITRYN_OK;
        }
    }
    const litryn_driver_sequence *last = NULL;
    for (size_t k = 0; t && t->derived && k < d->count && !last; ++k)
    {
        last = litryn_authored_handle_equal(d->texts[k].body, body) ? d->texts[k].items : NULL;
    }
    if (!last)
    {
        const litryn_semantic_splice whole = {.story = story, .whole = true};
        return litryn_vector_append(splices, &whole, 1);
    }
    size_t shift = 0; /* Of the chunks after a change, modulo SIZE_MAX + 1. */
    for (size_t k = 0; k < t->change_count; ++k)
    {
        const text_change *e =
            (const text_change *)c->builds->text_changes.data + t->first_change + k;
        size_t before[LITRYN_DRIVER_SPACES];
        size_t after[LITRYN_DRIVER_SPACES];
        (void)litryn_driver_sequence_bases(last, e->first, before);
        (void)litryn_driver_sequence_bases(last, e->first + e->was, after);
        const size_t had = parts->length;
        const size_t first = e->first + shift;
        TRY(litryn_publish_read_parts(t, first, first + e->made, parts));
        const litryn_semantic_splice splice = {
            .story = story,
            .first = before[LITRYN_PUBLISH_TEXT_PARTS],
            .was = after[LITRYN_PUBLISH_TEXT_PARTS] - before[LITRYN_PUBLISH_TEXT_PARTS],
            .count = parts->length - had,
            .parts = parts->length > had ? (const litryn_semantic_part *)parts->data + had : NULL};
        shift += e->made - e->was;
        if (splice.was || splice.count)
        {
            TRY(litryn_vector_append(splices, &splice, 1));
        }
    }
    return LITRYN_OK;
}

static int by_handle(const void *a, const void *b)
{
    const litryn_u32 x = ((const litryn_authored_handle *)a)->index;
    const litryn_u32 y = ((const litryn_authored_handle *)b)->index;
    return (x > y) - (x < y);
}

/* Appends to the graph's nodes those a text's chunks list. */
static litryn_result text_nodes(collector *c, const litryn_publishing_text_chunks *t, size_t first,
                                size_t end)
{
    litryn_vector *nodes = &c->builds->graph_nodes;
    for (size_t at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_NODES, first); at < end;
         at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_NODES, at + 1))
    {
        litryn_driver_chunk chunk;
        TRY(litryn_driver_sequence_chunk(t->items, at, &chunk));
        const size_t further = chunk.identity_count - 1;
        if (chunk.count[LITRYN_PUBLISH_TEXT_NODES] > further)
        {
            const litryn_authored_handle own = {(litryn_u32)(chunk.identity - 1)};
            TRY(litryn_vector_append(nodes, &own, 1));
        }
        for (size_t i = 0; i < further; ++i)
        {
            const litryn_authored_handle h = {(litryn_u32)(chunk.identities[i] - 1)};
            TRY(litryn_vector_append(nodes, &h, 1));
        }
    }
    return LITRYN_OK;
}

/* A change may alter the list or order of declarations an item contributes
 * to the graph, independently of any value previously read. The semantic
 * facts of its text are handled by the index. */
static size_t pages_between(const litryn_publishing_text_chunks *text, size_t at, size_t count)
{
    size_t before[LITRYN_DRIVER_SPACES];
    size_t after[LITRYN_DRIVER_SPACES];
    (void)litryn_driver_sequence_bases(text->items, at, before);
    (void)litryn_driver_sequence_bases(text->items, at + count, after);
    return after[LITRYN_PUBLISH_TEXT_PAGES] - before[LITRYN_PUBLISH_TEXT_PAGES];
}

litryn_result litryn_publish_nodes_stand(collector *c, bool *same)
{
    const graph_basis *d = c->derive;
    const litryn_publishing_text_chunks *now = c->model->text_chunks.data;
    litryn_vector *nodes = &c->builds->graph_nodes;
    *same = d->count == c->model->text_chunks.length;
    for (size_t t = 0; *same && t < d->count; ++t)
    {
        const litryn_publishing_text_chunks *was = d->texts + t;
        if (was->root_child != now[t].root_child ||
            !litryn_authored_handle_equal(was->body, now[t].body) || !now[t].derived)
        {
            *same = false;
            break;
        }
        size_t shift = 0;
        for (size_t i = 0; *same && i < now[t].change_count; ++i)
        {
            const text_change *e =
                (const text_change *)c->builds->text_changes.data + now[t].first_change + i;
            const size_t first = e->first + shift;
            if (pages_between(was, e->first, e->was) != pages_between(now + t, first, e->made))
            {
                *same = false;
                break;
            }
            nodes->length = 0;
            TRY(text_nodes(c, was, e->first, e->first + e->was));
            const size_t n = nodes->length;
            TRY(text_nodes(c, now + t, first, first + e->made));
            const litryn_authored_handle *h = nodes->data;
            *same = n == nodes->length - n;
            for (size_t k = 0; *same && k < n; ++k)
            {
                *same = litryn_authored_handle_equal(h[k], h[n + k]);
            }
            c->report.work.compared = litryn_stage_sum(c->report.work.compared, n + 1);
            shift += e->made - e->was;
        }
    }
    nodes->length = 0;
    return LITRYN_OK;
}

/* The nodes the walks of every node read (graph_nodes_next), in the order they are written: the
 * whole tree from its root, for the items of each text that has chunks those they list. */
static litryn_result list_nodes(collector *c, scratch *s)
{
    s->stack.length = 0;
    const pending_node root = {.node = litryn_authored_result_root(c->authored)};
    TRY(litryn_vector_append(&s->stack, &root, 1));
    while (s->stack.length)
    {
        const pending_node at = ((const pending_node *)s->stack.data)[--s->stack.length];
        litryn_authored_node_info n;
        const litryn_publishing_text_chunks *text = litryn_publish_text_chunks_of(c, at.node);
        TRY(text ? itself(c, at.node, &n) : node(c, at.node, &n));
        bool read = false;
        TRY(graph_node(c, at, &n, &s->stack, text != NULL, false, &read, NULL));
        if (read)
        {
            TRY(litryn_vector_append(&c->builds->graph_nodes, &at.node, 1));
        }
        TRY(text ? text_nodes(c, text, 0, SIZE_MAX) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Whether the listed nodes, `listed` by handle, are every node a walk of every node reads. */
static litryn_result every_node_listed(collector *c, const litryn_vector *listed)
{
    const litryn_authored_handle *nodes = listed->data;
    size_t at = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(c->authored, &h);)
    {
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        bool read = false;
        TRY(graph_node(c, (pending_node){.node = h}, &n, NULL, false, false, &read, NULL));
        if (read && (at >= listed->length || nodes[at].index != h.index))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at += read;
    }
    return at == listed->length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The oracle: every chunk made whole equals the derived one, and the listed nodes are every node
 * a walk of every node reads. */
static litryn_result verify(collector *c, scratch *s)
{
    const litryn_publishing_text_chunks *t = c->model->text_chunks.data;
    for (size_t k = 0; k < c->model->text_chunks.length; ++k)
    {
        litryn_driver_sequence *made = NULL;
        TRY(whole(c, t[k].body, s, &made));
        bool same = litryn_driver_sequence_equal(made, t[k].items);
        litryn_driver_reader fresh = {0};
        litryn_driver_reader held = {0};
        for (size_t i = 0; same && i < litryn_driver_sequence_count(made); ++i)
        {
            same = litryn_semantic_facts_equal(litryn_driver_record_at(made, &fresh, i),
                                               litryn_driver_record_at(t[k].items, &held, i));
        }
        litryn_driver_sequence_drop(made);
        if (!same)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_vector *nodes = &c->builds->graph_nodes;
    litryn_vector listed;
    TRY(litryn_vector_init(&listed, c->model->allocator, sizeof(litryn_authored_handle),
                           _Alignof(litryn_authored_handle)));
    litryn_result r =
        nodes->length ? litryn_vector_append(&listed, nodes->data, nodes->length) : LITRYN_OK;
    if (r == LITRYN_OK && listed.length > 1)
    {
        qsort(listed.data, listed.length, sizeof(litryn_authored_handle), by_handle);
    }
    r = r == LITRYN_OK ? every_node_listed(c, &listed) : r;
    litryn_vector_destroy(&listed);
    return r;
}

litryn_result litryn_publish_text_chunks(collector *c, bool list)
{
    litryn_publishing *m = c->model;
    const bool held = m->text_chunks.length != 0;
    litryn_authored_handle root;
    TRY(litryn_authored_result_root_content(c->authored, &root));
    litryn_authored_node_info info;
    TRY(node(c, root, &info));
    /* Where the last graph's reading stands, so does every child of the root: the texts are those
     * it had. */
    const graph_basis *had = list ? NULL : c->derive;
    const size_t count = had ? had->count : info.child_count;
    scratch s;
    litryn_result r = scratch_init(&s, m->allocator);
    for (size_t n = 0; r == LITRYN_OK && n < count; ++n)
    {
        const size_t i = had ? had->texts[n].root_child : n;
        litryn_authored_handle child;
        litryn_authored_handle body;
        r = litryn_authored_result_child(c->authored, root, i, &child);
        r = r == LITRYN_OK ? text_of(c, child, &body) : r;
        if (r != LITRYN_OK || !litryn_authored_handle_is_valid(body))
        {
            continue;
        }
        litryn_publishing_text_chunks t = {.root_child = i, .body = body};
        const graph_basis *d = c->derive;
        /* What a chunk is made of is not noted: an edit makes its own chunks again. */
        const bool noting = litryn_authored_reads_pause(c->authored);
        if (held)
        {
            /* The trial already prepared these exact chunks. The new
             * reading must still record which body provided them. */
            litryn_authored_reads_resume(c->authored, noting, body, LITRYN_ASKED_ITEMS);
            continue;
        }
        for (size_t k = 0; d && k < d->count && !t.items && r == LITRYN_OK; ++k)
        {
            if (litryn_authored_handle_equal(d->texts[k].body, body) && d->texts[k].items)
            {
                t.first_change = c->builds->text_changes.length;
                r = derived(c, body, d->texts[k].items, &s, &t.items, &t.made);
                t.change_count = c->builds->text_changes.length - t.first_change;
                t.derived = r == LITRYN_OK && t.items;
            }
        }
        if (r == LITRYN_OK && !t.items)
        {
            r = whole(c, body, &s, &t.items);
            t.made = litryn_driver_sequence_count(t.items);
        }
        litryn_authored_reads_resume(c->authored, noting, body, LITRYN_ASKED_ITEMS);
        if (r == LITRYN_OK)
        {
            c->report.text_items_made = litryn_stage_sum(c->report.text_items_made, t.made);
            r = litryn_vector_append(&m->text_chunks, &t, 1);
            if (r != LITRYN_OK)
            {
                litryn_driver_sequence_drop(t.items);
            }
        }
    }
    const bool check = c->derive && c->derive->verify;
    r = r == LITRYN_OK && (list || check) ? list_nodes(c, &s) : r;
    if (r == LITRYN_OK && check)
    {
        const bool noting = litryn_authored_reads_pause(c->authored);
        r = verify(c, &s);
        litryn_authored_reads_resume(c->authored, noting, root, 0);
    }
    scratch_destroy(&s);
    c->builds->text_read = list && r == LITRYN_OK;
    if (!list)
    {
        c->builds->graph_nodes.length = 0;
    }
    return r;
}
