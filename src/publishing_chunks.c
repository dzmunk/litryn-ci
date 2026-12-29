/* The graph's text chunks (PUBLISHING "The graph's text chunks"): each root child's text as a
 * driver sequence of its items, each chunk listing the nodes of its item the graph's walks read,
 * so that a walk reads just the items holding something for it and an edit makes again just the
 * items it replaced. */
#include "authored_children.h"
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

/* Names and warnings read records, symbols, Lua and problems. A call
 * contributes its own site for a picture, an unresolved name or a break.
 * The other site and style readers use only its arguments. A Content body
 * is not an argument to those readers: visit its descendants independently.
 * Semantic reading and page placement have their own counts below.
 *
 * With a stack, enqueue the children here so each entry is opened once: the
 * last first, so the walk meets what is written in its order, options before
 * a body. Outside the items skip the children already covered by a text
 * sequence. The full verification walk visits each node by handle without a
 * stack. */
static litryn_result graph_node(collector *c, pending_node at, const litryn_authored_node_info *n,
                                litryn_vector *stack, bool covered, bool *read, bool *semantic)
{
    const bool invocation = n->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    *read = n->kind == LITRYN_AUTHORED_SYMBOL || n->kind == LITRYN_AUTHORED_RECORD ||
            n->kind == LITRYN_AUTHORED_LUA || n->kind == LITRYN_AUTHORED_MISSING || n->flags ||
            n->issue_count;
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
            *semantic = litryn_semantic_reads_invocation(call.core_form);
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

static litryn_result item_facts(collector *c, litryn_authored_handle item, litryn_driver_build *b)
{
    const litryn_semantic_reader from = {
        .source = c->model->source, .id = c->model->id, .authored = c->authored};
    const litryn_semantic_facts *facts = NULL;
    TRY(litryn_semantic_facts_make(c->model->allocator, &from, item, &facts));
    const litryn_result r = litryn_driver_build_record(b, facts);
    litryn_semantic_facts_drop(facts);
    return r;
}

/* Item `item`'s chunk appended to `b`: its counts and, as further identities, the nodes in it a
 * walk of every node reads, in the order the walk meets them. `stack` is scratch. */
static litryn_result item_chunk(collector *c, litryn_authored_handle item, litryn_driver_build *b,
                                litryn_vector *stack, litryn_vector *found)
{
    size_t count[LITRYN_DRIVER_SPACES] = {0};
    stack->length = 0;
    found->length = 0;
    const pending_node first = {.node = item, .depth = 1};
    TRY(litryn_vector_append(stack, &first, 1));
    while (stack->length)
    {
        const pending_node at = ((const pending_node *)stack->data)[--stack->length];
        litryn_authored_node_info n;
        TRY(node(c, at.node, &n));
        bool read = false;
        bool semantic = false;
        TRY(graph_node(c, at, &n, stack, false, &read, &semantic));
        if (read)
        {
            ++count[LITRYN_PUBLISH_TEXT_NODES];
            /* Its own node is its identity: the count tells it is read. */
            const litryn_u64 identity = (litryn_u64)at.node.index + 1;
            if (!litryn_authored_handle_equal(at.node, item))
            {
                TRY(litryn_vector_append(found, &identity, 1));
            }
        }
        const bool format = n.kind == LITRYN_AUTHORED_EMPHASIS ||
                            n.kind == LITRYN_AUTHORED_STRONG || n.kind == LITRYN_AUTHORED_STRIKE ||
                            n.kind == LITRYN_AUTHORED_UNDERLINE;
        if (semantic || (format && !n.child_count && !n.issue_count) || at.depth >= READ_DEPTH)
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
            TRY(litryn_publish_simple_name(c, at.node, &command, &simple));
            count[LITRYN_PUBLISH_TEXT_PAGES] +=
                simple && (!strcmp(command, "page") || !strcmp(command, "spread"));
        }
    }
    count[LITRYN_PUBLISH_TEXT_PARTS] = count[LITRYN_PUBLISH_TEXT_READ] != 0;
    TRY(litryn_driver_build_chunk(b, (litryn_u64)item.index + 1, count, NULL));
    litryn_u64 flags = 0;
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
    return count[LITRYN_PUBLISH_TEXT_READ] ? item_facts(c, item, b) : LITRYN_OK;
}

/* Scratch for making chunks. */
typedef struct scratch
{
    litryn_vector stack, found;
} scratch;

static litryn_result scratch_init(scratch *s, litryn_allocator a)
{
    *s = (scratch){0};
    TRY(litryn_vector_init(&s->stack, a, sizeof(pending_node), _Alignof(pending_node)));
    return litryn_vector_init(&s->found, a, sizeof(litryn_u64), _Alignof(litryn_u64));
}

static void scratch_destroy(scratch *s)
{
    litryn_vector_destroy(&s->stack);
    litryn_vector_destroy(&s->found);
}

/* Every item of `body` as a chunk, made from the nodes now. */
static litryn_result whole(collector *c, litryn_authored_handle body, scratch *s,
                           litryn_driver_sequence **out)
{
    litryn_authored_node_info n;
    TRY(node(c, body, &n));
    litryn_driver_build b;
    TRY(litryn_driver_build_init_records(&b, c->model->allocator, 0, NULL, &facts_records, NULL));
    litryn_authored_child_reader children = {0};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < n.child_count; ++i)
    {
        litryn_authored_handle item;
        r = litryn_authored_read_child(c->authored, body, i, &children, &item);
        r = r == LITRYN_OK ? item_chunk(c, item, &b, &s->stack, &s->found) : r;
    }
    r = r == LITRYN_OK ? litryn_driver_build_commit(&b, out) : r;
    litryn_driver_build_destroy(&b);
    return r;
}

/* The driver's stage for one text: the last chunks [at, end) made again from the items now in
 * their place. Items before the edited ones keep their places; those after it move by what the
 * edit added. */
typedef struct text_stage
{
    collector *c;
    litryn_authored_handle body;
    size_t items; /* The text's items now. */
    const litryn_authored_child_change *splices;
    size_t count, next, had, shift;
    scratch *s;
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
    *made = false;
    /* The driver delivers the named runs in order. An insertion
     * names the following item, or the preceding one at the end.
     * Each range includes every splice it touches in full. */
    const size_t first = at + t->shift;
    while (t->next < t->count)
    {
        const litryn_authored_child_change *e = &t->splices[t->next];
        if (e->first >= *end && *end < t->had)
        {
            break;
        }
        if (e->first < at || e->first + e->was > *end)
        {
            return LITRYN_OK;
        }
        t->shift += e->made - e->was;
        ++t->next;
    }
    const size_t last = *end + t->shift;
    if (last > t->items || first > last)
    {
        return LITRYN_OK;
    }
    litryn_authored_child_reader children = {0};
    for (size_t i = first; i < last; ++i)
    {
        litryn_authored_handle item;
        TRY(litryn_authored_read_child(t->c->authored, t->body, i, &children, &item));
        TRY(item_chunk(t->c, item, build, &t->s->stack, &t->s->found));
    }
    *made = true;
    return LITRYN_OK;
}

/* Changes are local to the body they describe. A second composition and an
 * untouched body have no replacements. */
static const litryn_authored_child_change *changed_items(const graph_basis *d,
                                                         litryn_authored_handle body, size_t *count)
{
    const litryn_followed_body *rows = d->reading.bodies.data;
    *count = 0;
    for (size_t i = 0; i < d->reading.bodies.length; ++i)
    {
        if (litryn_authored_handle_equal(body, rows[i].content))
        {
            *count = rows[i].count;
            return (const litryn_authored_child_change *)d->reading.children.data + rows[i].first;
        }
    }
    return NULL;
}

/* `last`, made from the text as the edits found it, walked to the text now: NULL in *out where the
 * driver cannot (the text then made whole). The change names the replaced items' chunks, by their
 * identities. */
static litryn_result derived(collector *c, litryn_authored_handle body,
                             const litryn_driver_sequence *last, scratch *s,
                             litryn_driver_sequence **out, size_t *made)
{
    *out = NULL;
    const graph_basis *d = c->derive;
    litryn_authored_node_info n;
    TRY(node(c, body, &n));
    const size_t had = litryn_driver_sequence_count(last);
    size_t count;
    const litryn_authored_child_change *changes = changed_items(d, body, &count);
    if (count && !had)
    {
        return LITRYN_OK;
    }
    size_t old = 0;
    size_t now = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_authored_child_change *e = &changes[k];
        if (e->first < old || e->first > had || e->was > had - e->first ||
            e->first - old > n.child_count - now ||
            e->made > n.child_count - now - (e->first - old))
        {
            return LITRYN_OK;
        }
        now += e->first - old + e->made;
        old = e->first + e->was;
    }
    if (had - old != n.child_count - now)
    {
        return LITRYN_OK;
    }
    litryn_vector named;
    TRY(litryn_vector_init(&named, c->model->allocator, sizeof(litryn_u64), _Alignof(litryn_u64)));
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; k < count && r == LITRYN_OK; ++k)
    {
        const litryn_authored_child_change *e = &changes[k];
        const size_t first = e->first == had ? had - 1 : e->first;
        const size_t end = first + (e->was ? e->was : 1);
        for (size_t i = first; r == LITRYN_OK && i < end; ++i)
        {
            litryn_driver_chunk chunk;
            r = litryn_driver_sequence_chunk(last, i, &chunk);
            if (r == LITRYN_OK)
            {
                r = litryn_vector_append(&named, &chunk.identity, 1);
            }
        }
    }
    text_stage stage = {.c = c,
                        .body = body,
                        .items = n.child_count,
                        .splices = changes,
                        .count = count,
                        .had = had,
                        .s = s};
    const litryn_driver_stage driver = {.user = &stage, .read = text_read, .make = text_make};
    const litryn_driver_change change = {.identities = named.data, .count = named.length};
    litryn_driver_report report = {0};
    litryn_driver_sequence *walked = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_driver_walk(c->model->allocator, last, &change, &driver, &report, &walked);
    }
    litryn_vector_destroy(&named);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (walked && (stage.next != count || litryn_driver_sequence_count(walked) != n.child_count))
    {
        litryn_driver_sequence_drop(walked);
        walked = NULL;
    }
    *out = walked;
    *made = report.made;
    return LITRYN_OK;
}

/* Root child `child`'s text: its Content argument, null for none. */
static litryn_result text_of(collector *c, litryn_authored_handle child,
                             litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info n;
    TRY(node(c, child, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, child, i, &e));
        if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = e.target;
        }
    }
    return LITRYN_OK;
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
    size_t shift = 0; /* Of the items after a splice, modulo SIZE_MAX + 1. */
    size_t count;
    const litryn_authored_child_change *changes = changed_items(d, body, &count);
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_authored_child_change *e = changes + k;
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
        size_t count;
        const litryn_authored_child_change *change = changed_items(d, was->body, &count);
        size_t shift = 0;
        for (size_t i = 0; *same && i < count; ++i)
        {
            const litryn_authored_child_change *e = change + i;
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
        TRY(graph_node(c, at, &n, &s->stack, text != NULL, &read, NULL));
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
        TRY(graph_node(c, (pending_node){.node = h}, &n, NULL, false, &read, NULL));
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
                r = derived(c, body, d->texts[k].items, &s, &t.items, &t.made);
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
