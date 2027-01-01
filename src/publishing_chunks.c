/* The graph's text chunks (PUBLISHING "The graph's text chunks"): each root child's text as a
 * driver sequence, a chunk for each of its items and, where a body in one holds much, for each of
 * that body's children and each stretch of the item round it (litryn_semantic_stretch). A chunk
 * lists the nodes of what it is of that the graph's walks read, so that a walk reads just the
 * chunks holding something for it, and an edit makes again just those it changed. */
#include "authored_reuse.h"
#include "chunk_driver.h"
#include "command_names.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include "record_room.h"
#include <stdlib.h>
#include <string.h>

/* A reading of a text stops this deep in it (LITRYN_SEMANTIC_MAX_DEPTH): an item reaching it is
 * read, whatever it holds. */
#define READ_DEPTH (LITRYN_SEMANTIC_MAX_DEPTH - 1u)

/* A node waiting in a walk of an item, and how deep in the text it stands. */
typedef struct pending_node
{
    litryn_authored_handle node;
    unsigned depth;
} pending_node;

/* The flag of a chunk that has something counted in `space`. */
static litryn_u64 counted_in(size_t space)
{
    return UINT64_C(1) << space;
}

/* What a chunk with these flags holds that the host is asked for (LITRYN_PUBLISHING_HOLDS_). */
static unsigned holds_of(litryn_u64 flags)
{
    return (unsigned)(flags >> LITRYN_PUBLISH_TEXT_HOLDS);
}

/* What the graph reads a node for: the walks of every node, a semantic reading, and what it holds
 * itself that the host is asked for (LITRYN_PUBLISHING_HOLDS_). */
typedef struct node_use
{
    bool read, site, semantic; /* `site`: read as a call of its form (form_read). */
    unsigned holds;
} node_use;

/* Whether the walks read a call of form `form` whatever is written in it. */
static bool form_read(litryn_authored_core_form form)
{
    return form == LITRYN_AUTHORED_CORE_NONE || form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL ||
           form == LITRYN_AUTHORED_CORE_ANCHORED || form == LITRYN_AUTHORED_CORE_BREAK;
}

/* Whether the symbol `h` may name something the graph of `of` declares: a value or a style, or what
 * is in a record or a library, which only a name in parts does. */
static litryn_result symbol_names(collector *c, collector *of, litryn_authored_handle h, bool *out)
{
    litryn_authored_name name;
    size_t segments;
    litryn_authored_origin word;
    *out = true;
    TRY(litryn_authored_result_name(c->authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(c->authored, name, &segments));
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_name_segment(c->authored, name, 0, &word));
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, c->model->allocator);
    char *bytes = NULL;
    litryn_result r = litryn_spelling_extend(&spelled, word.length, &bytes);
    r = r == LITRYN_OK ? litryn_authored_result_copy_origin(c->authored, &word, c->model->id,
                                                            c->model->source, bytes)
                       : r;
    *out = r != LITRYN_OK ||
           (litryn_held_names_find(&of->model->names, spelled.bytes) &&
            (litryn_publish_cfind(of, &of->model->values, spelled.bytes) != SIZE_MAX ||
             litryn_publish_cfind(of, &of->model->styles, spelled.bytes) != SIZE_MAX));
    litryn_spelling_destroy(&spelled);
    return r;
}

/* Whether a walk reads a call of form `form` for its argument `argument`; with `of`, whether it
 * then finds something, which a symbol that names nothing its graph declares does not give it. */
static litryn_result argument_read(collector *c, litryn_authored_core_form form,
                                   litryn_authored_handle argument, collector *of, bool *out)
{
    litryn_authored_node_info n;
    litryn_authored_node_info value = {0};
    litryn_authored_entry e = {0};
    *out = false;
    TRY(litryn_authored_result_itself(c->authored, argument, &n));
    TRY(n.entry_count ? litryn_authored_result_entry(c->authored, argument, 0, &e) : LITRYN_OK);
    if (n.entry_count == 1 && litryn_authored_handle_is_valid(e.target))
    {
        TRY(litryn_authored_result_itself(c->authored, e.target, &value));
        *out = value.kind == LITRYN_AUTHORED_SYMBOL;
        TRY(*out && of ? symbol_names(c, of, e.target, out) : LITRYN_OK);
    }
    return *out ? LITRYN_OK : litryn_publish_element_option(c, form, argument, out);
}

/* Names and warnings read records, symbols, Lua and problems, each where it is and not what holds
 * one. A call contributes its own site for a picture, an unresolved name or a break. The other site
 * and style readers use it only for an argument that is a symbol, which may name a value or a
 * style, or an option of its paragraphs or their box (argument_read): a call with none is read by
 * no walk, and one put in, taken out or given another value leaves the graph as it is. A Content
 * body is not an argument to those readers: visit its descendants independently.
 *
 * With a stack, enqueue the children here so each entry is opened once: the
 * last first, so the walk meets what is written in its order, options before
 * a body. Outside the items skip the children already covered by a text
 * sequence. The full verification walk visits each node by handle without a
 * stack. */
static litryn_result graph_node(collector *c, pending_node at, const litryn_authored_node_info *n,
                                litryn_vector *stack, bool covered, node_use *out)
{
    const bool invocation = n->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    bool read = n->kind == LITRYN_AUTHORED_SYMBOL || n->kind == LITRYN_AUTHORED_RECORD ||
                n->kind == LITRYN_AUTHORED_LUA || n->kind == LITRYN_AUTHORED_MISSING ||
                (n->flags & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) || n->issue_count;
    for (size_t i = stack && !covered ? n->child_count : 0; i-- > 0;)
    {
        pending_node child = {.depth = litryn_semantic_child_depth(n->kind, at.depth)};
        TRY(litryn_authored_result_child(c->authored, at.node, i, &child.node));
        if (litryn_authored_handle_is_valid(child.node))
        {
            TRY(litryn_vector_append(stack, &child, 1));
        }
    }
    litryn_authored_construct_info call = {0};
    TRY(invocation ? litryn_authored_result_construct(c->authored, at.node, &call) : LITRYN_OK);
    read = read || (invocation && form_read(call.core_form));
    for (size_t i = stack || (invocation && !read) ? n->entry_count : 0; i-- > 0;)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, at.node, i, &e));
        if (!read && invocation && e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT &&
            litryn_authored_handle_is_valid(e.target))
        {
            TRY(argument_read(c, call.core_form, e.target, NULL, &read));
        }
        if (stack && litryn_authored_handle_is_valid(e.target))
        {
            const pending_node child = {.node = e.target, .depth = at.depth + 1};
            TRY(litryn_vector_append(stack, &child, 1));
        }
    }
    *out = (node_use){.read = read,
                      .site = invocation && form_read(call.core_form),
                      .semantic = invocation && litryn_semantic_reads_invocation(call.core_form)};
    return litryn_publish_node_holds(c, at.node, n, call.core_form, &out->holds);
}

/* A chunk's record, for one with something in it: what it gives the semantic index, where it gives
 * that something or stands at a body whose children have chunks, and what its options ask the host
 * for. Read from its item alone, so an edit reads again just the items it replaced. Immutable. */
typedef struct text_record
{
    litryn_allocator allocator;
    size_t holders, bytes;
    const litryn_semantic_facts *facts; /* Held; NULL for none. */
    asked_values asked;
} text_record;

static void record_hold(void *user, const void *record)
{
    (void)user;
    ++((text_record *)record)->holders;
}

static void record_drop(void *user, const void *record)
{
    (void)user;
    text_record *r = (text_record *)record;
    if (r && !--r->holders)
    {
        litryn_semantic_facts_drop(r->facts);
        litryn_deallocate(r->allocator, r, r->bytes, _Alignof(max_align_t));
    }
}

static const litryn_driver_records text_records = {.hold = record_hold, .drop = record_drop};

/* What chunk `i` of a text gives the semantic index; NULL for nothing. */
static const litryn_semantic_facts *facts_at(const litryn_driver_sequence *s,
                                             litryn_driver_reader *reader, size_t i)
{
    const text_record *r = litryn_driver_record_at(s, reader, i);
    return r ? r->facts : NULL;
}

/* Those, held once, in *out; NULL there for neither. */
static litryn_result record_make(litryn_allocator a, const litryn_semantic_facts *facts,
                                 const asked_list *asks, const text_record **out)
{
    const asked_values from = litryn_publish_asked_of(asks);
    *out = NULL;
    if (!facts && !from.count)
    {
        return LITRYN_OK;
    }
    size_t total = sizeof(text_record);
    bool fits = true;
    void *memory = NULL;
    const size_t values =
        litryn_record_room(&total, from.count, sizeof(asked_value), _Alignof(asked_value), &fits);
    const size_t names =
        litryn_record_room(&total, from.name_count, sizeof(litryn_publishing_family_name),
                           _Alignof(litryn_publishing_family_name), &fits);
    const size_t bytes = litryn_record_room(&total, from.length, 1, 1, &fits);
    TRY(fits ? LITRYN_OK : LITRYN_ERROR_OVERFLOW);
    TRY(litryn_allocate(a, total, _Alignof(max_align_t), &memory));
    unsigned char *const base = memory;
    text_record *r = memory;
    *r = (text_record){.allocator = a, .holders = 1, .bytes = total, .facts = facts};
    if (from.count)
    {
        memcpy(base + values, from.values, from.count * sizeof(asked_value));
        memcpy(base + bytes, from.bytes, from.length);
        r->asked = from;
        r->asked.values = (const asked_value *)(const void *)(base + values);
        r->asked.names = (const litryn_publishing_family_name *)(const void *)(base + names);
        r->asked.bytes = (const char *)base + bytes;
    }
    if (from.name_count)
    {
        memcpy(base + names, from.names, from.name_count * sizeof(litryn_publishing_family_name));
    }
    if (facts)
    {
        litryn_semantic_facts_hold(facts);
    }
    *out = r;
    return LITRYN_OK;
}

/* The identity of the chunk an item begins with, its own node's, and of one that begins behind a
 * body in it, that body's, which no node has. */
static litryn_u64 begins_at(litryn_authored_handle item)
{
    return (litryn_u64)item.index + 1;
}

static litryn_u64 begins_behind(litryn_authored_handle body)
{
    return UINT64_C(1) << 40 | ((litryn_u64)body.index + 1);
}

/* A chunk made, not yet in a sequence: its further identities are maker.ids [first, first +
 * further). */
typedef struct made_chunk
{
    litryn_u64 identity, flags;
    size_t count[LITRYN_DRIVER_SPACES];
    size_t first, further;
    const text_record *record; /* Held; NULL for none. */
} made_chunk;

/* The changes of a text as they are met in its order: the last graph's chunks before `at` are
 * dealt with, those since the last ones that stay, `was` of them, replaced by the made ones from
 * `had` on. */
typedef struct text_edit
{
    const litryn_driver_sequence *last;
    litryn_vector *changes; /* text_change: those done. */
    size_t body;            /* The next of the bodies compared (litryn_authored_followed.bodies). */
    size_t at, was, had;
    size_t limit; /* Where the last chunks end that the children being made replace. */
    bool lost;    /* The changes do not fit the last chunks. */
} text_edit;

/* What chunks are made with. The stack and the facts are those of every item being made, one in
 * another. */
typedef struct maker
{
    collector *c;
    litryn_vector stack; /* pending_node */
    litryn_vector facts; /* const litryn_semantic_facts *, held. */
    litryn_vector made;  /* made_chunk */
    litryn_vector ids;   /* litryn_u64 */
    asked_list asked;    /* What the options read so far of the chunk being made ask for. */
    text_edit *edit;     /* NULL where every chunk of a text is made. */
} maker;

static litryn_result maker_init(maker *m, collector *c)
{
    const litryn_allocator a = c->model->allocator;
    *m = (maker){.c = c};
    TRY(litryn_vector_init(&m->stack, a, sizeof(pending_node), _Alignof(pending_node)));
    TRY(litryn_vector_init(&m->facts, a, sizeof(const litryn_semantic_facts *),
                           _Alignof(const litryn_semantic_facts *)));
    TRY(litryn_vector_init(&m->made, a, sizeof(made_chunk), _Alignof(made_chunk)));
    TRY(litryn_publish_asked_init(&m->asked, a));
    return litryn_vector_init(&m->ids, a, sizeof(litryn_u64), _Alignof(litryn_u64));
}

/* None is being made any more, and none is made. */
static void maker_clear(maker *m)
{
    const made_chunk *made = m->made.data;
    for (size_t i = 0; i < m->made.length; ++i)
    {
        record_drop(NULL, made[i].record);
    }
    litryn_semantic_facts_drop_all(&m->facts);
    m->stack.length = m->made.length = m->ids.length = 0;
    m->asked.values.length = m->asked.names.length = m->asked.bytes.length = 0;
}

static void maker_destroy(maker *m)
{
    maker_clear(m);
    litryn_vector_destroy(&m->stack);
    litryn_vector_destroy(&m->facts);
    litryn_vector_destroy(&m->made);
    litryn_vector_destroy(&m->ids);
    litryn_publish_asked_destroy(&m->asked);
}

static litryn_result chunk_add(maker *m, made_chunk made, const text_record *record)
{
    for (size_t space = 0; space < LITRYN_PUBLISH_TEXT_SPACES; ++space)
    {
        made.flags |= made.count[space] ? counted_in(space) : 0;
    }
    made.further = m->ids.length - made.first;
    made.record = record;
    TRY(litryn_vector_append(&m->made, &made, 1));
    if (record)
    {
        record_hold(NULL, record);
    }
    return LITRYN_OK;
}

/* The chunk all of whose nodes have been read, with `facts` and what its options ask for. */
static litryn_result chunk_done(maker *m, made_chunk made, const litryn_semantic_facts *facts)
{
    const text_record *record;
    made.flags |= m->asked.values.length ? LITRYN_PUBLISH_TEXT_ASKS : 0;
    TRY(record_make(m->c->model->allocator, facts, &m->asked, &record));
    m->asked.values.length = m->asked.names.length = m->asked.bytes.length = 0;
    const litryn_result r = chunk_add(m, made, record);
    record_drop(NULL, record);
    return r;
}

static litryn_semantic_reader reader(const collector *c)
{
    return (litryn_semantic_reader){
        .source = c->model->source, .id = c->model->id, .authored = c->authored};
}

/* Whether an index reads any of an item in stretches: a stretch says what it holds, and what is
 * round the children of a body it reads. It then reads them all. */
static bool facts_read(const litryn_semantic_facts *const *facts, size_t count)
{
    bool read = false;
    for (size_t i = 0; i < count && !read; ++i)
    {
        const litryn_semantic_facts *f = facts[i];
        const litryn_semantic_mark *n = &f->all;
        read = n->entries || n->issues || n->references || n->empty_bodies || n->bylines ||
               n->calls || f->note_count || f->deep || f->refers ||
               (litryn_authored_handle_is_valid(f->of.inner) && !f->of.within.unread);
    }
    return read;
}

/* What node `in` counts and holds in the chunk being made, and its identity there where a walk of
 * every node reads it. */
static litryn_result node_count(maker *m, pending_node in, const litryn_authored_node_info *n,
                                bool ends, made_chunk *made, bool *semantic)
{
    collector *c = m->c;
    node_use use;
    TRY(graph_node(c, in, n, &m->stack, ends, &use));
    TRY(n->kind == LITRYN_AUTHORED_BINDING ? litryn_publish_asks(c, in.node, n, &m->asked)
                                           : LITRYN_OK);
    made->flags |= (litryn_u64)use.holds << LITRYN_PUBLISH_TEXT_HOLDS;
    if (use.read)
    {
        ++made->count[LITRYN_PUBLISH_TEXT_NODES];
        /* Its own node is its identity: the count tells it is read. */
        const litryn_u64 identity = begins_at(in.node);
        TRY(identity == made->identity ? LITRYN_OK : litryn_vector_append(&m->ids, &identity, 1));
    }
    const bool format = n->kind == LITRYN_AUTHORED_EMPHASIS || n->kind == LITRYN_AUTHORED_STRONG ||
                        n->kind == LITRYN_AUTHORED_STRIKE || n->kind == LITRYN_AUTHORED_UNDERLINE;
    *semantic = *semantic || use.semantic || (format && !n->child_count && !n->issue_count) ||
                in.depth >= READ_DEPTH;
    /* Page and spread are graph sites. Names of text-only calls
     * (a footnote without options, for instance) must not enter the
     * graph's name table as a side effect of counting pages. */
    bool outside = false;
    if (use.site)
    {
        const char *command = "";
        bool simple = false;
        TRY(litryn_publish_simple_name(c, in.node, &command, &simple));
        const litryn_built_in_command *of =
            simple ? litryn_command_find((const unsigned char *)command, strlen(command)) : NULL;
        const unsigned stands = of ? of->stands : LITRYN_STANDS_NOWHERE;
        outside = stands & ((unsigned)LITRYN_HOLDS_ROOT | LITRYN_STANDS_FRAME);
        made->count[LITRYN_PUBLISH_TEXT_PAGES] +=
            (stands & (LITRYN_STANDS_PAGE | LITRYN_STANDS_SPREAD)) != 0;
    }
    for (size_t i = 0; !outside && i < n->issue_count; ++i)
    {
        litryn_authored_issue issue;
        TRY(litryn_authored_result_issue(c->authored, in.node, i, &issue));
        outside = issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING &&
                  issue.code == LITRYN_AUTHORED_LOWERING_PLACE;
    }
    made->flags |= outside ? LITRYN_PUBLISH_TEXT_OUTSIDE : 0;
    return LITRYN_OK;
}

static litryn_result body_chunks(maker *m, const litryn_semantic_stretch *of);

/* The chunks of one item, or child of a body, appended to m->made: one, or where a body in it is
 * read by its children (litryn_semantic_facts_make says which) one up to that, those of the
 * children, and one from there on. Its text is read where it holds something an index reads. */
static litryn_result unit_chunks(maker *m, const litryn_semantic_unit *unit)
{
    collector *c = m->c;
    const litryn_semantic_reader from = reader(c);
    const size_t stack = m->stack.length;
    const size_t had = m->facts.length;
    size_t stretches = 0; /* None: not read yet. */
    size_t k = 0;
    bool parts = false;
    bool semantic = false;
    made_chunk made = {.identity = begins_at(unit->item),
                       .first = m->ids.length,
                       .flags = unit->at.depth == 1 ? LITRYN_PUBLISH_TEXT_OWN : 0};
    const pending_node first = {.node = unit->item, .depth = unit->at.depth};
    TRY(litryn_vector_append(&m->stack, &first, 1));
    while (m->stack.length > stack)
    {
        const pending_node in = ((const pending_node *)m->stack.data)[--m->stack.length];
        litryn_authored_node_info n;
        TRY(node(c, in.node, &n));
        if (!stretches && n.kind == LITRYN_AUTHORED_CONTENT &&
            litryn_authored_reuse_sequence(c->authored, in.node))
        {
            TRY(litryn_semantic_facts_make(c->model->allocator, &from, unit, true, &m->facts));
            stretches = m->facts.length - had;
            parts =
                stretches > 1 &&
                facts_read((const litryn_semantic_facts *const *)m->facts.data + had, stretches);
        }
        const litryn_semantic_facts *now =
            stretches ? ((const litryn_semantic_facts *const *)m->facts.data)[had + k] : NULL;
        const bool ends = now && litryn_authored_handle_equal(in.node, now->of.inner);
        TRY(node_count(m, in, &n, ends, &made, &semantic));
        if (ends)
        {
            made.count[LITRYN_PUBLISH_TEXT_PARTS] = parts;
            TRY(chunk_done(m, made, now));
            TRY(body_chunks(m, &now->of));
            made = (made_chunk){.identity = begins_behind(in.node), .first = m->ids.length};
            ++k;
        }
    }
    if (stretches && k + 1 != stretches)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The two walks met other bodies. */
    }
    if (stretches < 2)
    {
        parts = semantic && !unit->at.unread;
        TRY(parts && !stretches
                ? litryn_semantic_facts_make(c->model->allocator, &from, unit, false, &m->facts)
                : LITRYN_OK);
    }
    made.count[LITRYN_PUBLISH_TEXT_PARTS] = parts;
    const litryn_semantic_facts *const *facts = m->facts.data;
    TRY(chunk_done(m, made, parts || stretches > 1 ? facts[had + k] : NULL));
    while (m->facts.length > had)
    {
        litryn_semantic_facts_drop(facts[--m->facts.length]);
    }
    return LITRYN_OK;
}

/* The chunks of every child of `body`, which stand in it as `in` says. */
static litryn_result children_chunks(maker *m, litryn_authored_handle body,
                                     const litryn_semantic_standing *in)
{
    litryn_authored_node_info n;
    TRY(node(m->c, body, &n));
    litryn_semantic_unit unit = {.at = *in};
    for (size_t i = 0; i < n.child_count; ++i)
    {
        TRY(litryn_authored_result_child(m->c->authored, body, i, &unit.item));
        TRY(unit_chunks(m, &unit));
    }
    return LITRYN_OK;
}

/* Chunk `i` of the last graph stands, in the place of itself. */
static litryn_result chunk_restate(maker *m, size_t i)
{
    litryn_driver_chunk was;
    TRY(litryn_driver_sequence_chunk(m->edit->last, i, &was));
    made_chunk made = {.identity = was.identity, .flags = was.flags, .first = m->ids.length};
    memcpy(made.count, was.count, sizeof(made.count));
    TRY(was.identity_count > 1
            ? litryn_vector_append(&m->ids, was.identities, was.identity_count - 1)
            : LITRYN_OK);
    return chunk_add(m, made, was.record);
}

/* The last chunks up to `end` go: what was made since the last that stayed is in their place. */
static void replace_to(maker *m, size_t end)
{
    text_edit *t = m->edit;
    t->lost = t->lost || end < t->at;
    t->was += t->lost ? 0 : end - t->at;
    t->at = t->lost ? t->at : end;
}

/* The change so far is done. */
static litryn_result change_done(maker *m)
{
    text_edit *t = m->edit;
    const text_change change = {
        .first = t->at - t->was, .was = t->was, .made = m->made.length - t->had};
    TRY(change.was || change.made ? litryn_vector_append(t->changes, &change, 1) : LITRYN_OK);
    t->was = 0;
    t->had = m->made.length;
    return LITRYN_OK;
}

/* The last chunks up to `end` stay. The driver puts chunks in the place of others: where what was
 * made replaces none, the first of those that stay is stated with it. */
static litryn_result keep_to(maker *m, size_t end)
{
    text_edit *t = m->edit;
    t->lost = t->lost || end < t->at;
    if (!t->lost && end > t->at && !t->was && m->made.length > t->had)
    {
        TRY(chunk_restate(m, t->at));
        replace_to(m, t->at + 1);
    }
    if (!t->lost && end > t->at)
    {
        TRY(change_done(m));
        t->at = end;
    }
    return LITRYN_OK;
}

/* All the last chunks are dealt with. What was made behind them is stated with the last of them. */
static litryn_result changes_end(maker *m)
{
    text_edit *t = m->edit;
    t->lost = t->lost || t->at != litryn_driver_sequence_count(t->last) || !t->at;
    if (!t->lost && !t->was && m->made.length > t->had)
    {
        TRY(chunk_restate(m, t->at - 1));
        made_chunk *all = m->made.data;
        const made_chunk stated = all[m->made.length - 1];
        memmove(all + t->had + 1, all + t->had, (m->made.length - 1 - t->had) * sizeof(*all));
        all[t->had] = stated;
        ++t->was;
    }
    return t->lost ? LITRYN_OK : change_done(m);
}

/* The first of the last chunks of child `child` of `body`; past its last child `end`, where those
 * of `body` do. */
static litryn_result chunk_of(maker *m, litryn_authored_handle body, size_t child, size_t end,
                              size_t *out)
{
    const litryn_authored_result *was = m->c->derive->reading.was;
    litryn_authored_node_info n;
    litryn_authored_handle item;
    TRY(litryn_authored_result_node(was, body, &n));
    *out = end;
    if (child < n.child_count)
    {
        TRY(litryn_authored_result_child(was, body, child, &item));
        *out = litryn_driver_sequence_named(m->edit->last, begins_at(item));
    }
    m->edit->lost = m->edit->lost || child > n.child_count || *out > end;
    return LITRYN_OK;
}

/* The comparison of `body`, NULL where the two results' were not compared node for node. They are
 * asked for in the order they stand. */
static const litryn_followed_body *compared(maker *m, litryn_authored_handle body)
{
    const litryn_vector *bodies = &m->c->derive->reading.bodies;
    const litryn_followed_body *rows = bodies->data;
    for (size_t i = m->edit->body; i < bodies->length; ++i)
    {
        if (litryn_authored_handle_equal(body, rows[i].content))
        {
            m->edit->body = i + 1;
            return rows + i;
        }
    }
    return NULL;
}

/* The changes of the compared body `of`, whose children stand in it as `in` says and whose last
 * chunks ended before `end`. */
static litryn_result body_changes(maker *m, const litryn_followed_body *of,
                                  const litryn_semantic_standing *in, size_t end)
{
    text_edit *t = m->edit;
    const litryn_authored_child_change *e =
        (const litryn_authored_child_change *)m->c->derive->reading.children.data + of->first;
    const size_t limit = t->limit;
    size_t shift = 0; /* Of the children after a change, modulo SIZE_MAX + 1. */
    for (size_t k = 0; !t->lost && k < of->count; ++k, ++e)
    {
        size_t first;
        TRY(chunk_of(m, of->content, e->first + e->before, end, &first));
        TRY(chunk_of(m, of->content, e->first + e->was - e->after, end, &t->limit));
        TRY(keep_to(m, first));
        litryn_semantic_unit unit = {.at = *in};
        for (size_t i = e->before; !t->lost && i < e->made - e->after; ++i)
        {
            TRY(litryn_authored_result_child(m->c->authored, of->content, e->first + shift + i,
                                             &unit.item));
            TRY(unit_chunks(m, &unit));
        }
        replace_to(m, t->limit);
        shift += e->made - e->was;
    }
    t->limit = limit;
    return keep_to(m, end);
}

/* Whether the last chunks of the children of the body `of` ends at can stay, but for what an edit
 * changed: they are among those being replaced, and stood as they stand now. They are [*first,
 * *end). */
static litryn_result children_stand(maker *m, const litryn_semantic_stretch *of, size_t *first,
                                    size_t *end, bool *stand)
{
    const text_edit *t = m->edit;
    const litryn_authored_result *was = m->c->derive->reading.was;
    litryn_authored_node_info n;
    litryn_authored_handle child;
    *stand = false;
    *end = litryn_driver_sequence_named(t->last, begins_behind(of->inner));
    if (*end >= t->limit)
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_node(was, of->inner, &n));
    TRY(n.child_count ? litryn_authored_result_child(was, of->inner, 0, &child) : LITRYN_OK);
    *first = n.child_count ? litryn_driver_sequence_named(t->last, begins_at(child)) : SIZE_MAX;
    if (*first > *end || *first <= t->at)
    {
        return LITRYN_OK;
    }
    litryn_driver_reader records = {0};
    const litryn_semantic_facts *before = facts_at(t->last, &records, *first - 1);
    *stand = before && litryn_authored_handle_equal(before->of.inner, of->inner) &&
             litryn_semantic_same_standing(&before->of.within, &of->within);
    return LITRYN_OK;
}

/* The chunks of the children of the body stretch `of` ends at: those an edit did not change stay
 * where they can. */
static litryn_result body_chunks(maker *m, const litryn_semantic_stretch *of)
{
    const litryn_followed_body *changed = m->edit ? compared(m, of->inner) : NULL;
    size_t first = 0;
    size_t end = 0;
    bool stand = false;
    TRY(changed ? children_stand(m, of, &first, &end, &stand) : LITRYN_OK);
    if (!stand)
    {
        return children_chunks(m, of->inner, &of->within);
    }
    replace_to(m, first);
    return body_changes(m, changed, &of->within, end);
}

/* A made chunk into a sequence being staged. */
static litryn_result chunk_place(const maker *m, const made_chunk *made, litryn_driver_build *b)
{
    const litryn_u64 *ids = (const litryn_u64 *)m->ids.data + made->first;
    TRY(litryn_driver_build_chunk(b, made->identity, made->count, NULL));
    TRY(litryn_driver_build_flags(b, made->flags));
    for (size_t i = 0; i < made->further; ++i)
    {
        TRY(litryn_driver_build_identity(b, ids[i]));
    }
    return made->record ? litryn_driver_build_record(b, made->record) : LITRYN_OK;
}

/* Every chunk of `body`, made from the nodes now. */
static litryn_result whole(maker *m, litryn_authored_handle body, litryn_driver_sequence **out)
{
    collector *c = m->c;
    litryn_authored_node_info n;
    TRY(node(c, body, &n));
    litryn_driver_build b;
    TRY(litryn_driver_build_init_records(&b, c->model->allocator, 0, NULL, &text_records, NULL));
    litryn_semantic_unit unit = {.at = litryn_semantic_own_standing()};
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < n.child_count; ++i)
    {
        maker_clear(m);
        r = litryn_authored_result_child(c->authored, body, i, &unit.item);
        r = r == LITRYN_OK ? unit_chunks(m, &unit) : r;
        for (size_t k = 0; r == LITRYN_OK && k < m->made.length; ++k)
        {
            r = chunk_place(m, (const made_chunk *)m->made.data + k, &b);
        }
    }
    maker_clear(m);
    r = r == LITRYN_OK ? litryn_driver_build_commit(&b, out) : r;
    litryn_driver_build_destroy(&b);
    return r;
}

/* The driver's stage for one text: each of its changes, in order, its chunks made before. */
typedef struct text_stage
{
    const maker *m;
    const litryn_vector *changes; /* text_change */
    size_t change, made;          /* The next change, and the next chunk made. */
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
    const text_change *e = (const text_change *)t->changes->data + t->change;
    *made = t->change < t->changes->length && e->first == at && e->first + e->was == *end;
    for (size_t i = 0; *made && i < e->made; ++i)
    {
        TRY(chunk_place(t->m, (const made_chunk *)t->m->made.data + t->made++, build));
    }
    t->change += *made;
    return LITRYN_OK;
}

/* `last`, made from the text as the edits found it, walked to the text now: NULL in *out where the
 * driver cannot (the text then made whole). Its changes are appended to builds->text_changes. */
static litryn_result derived(maker *m, litryn_authored_handle body,
                             const litryn_driver_sequence *last, litryn_driver_sequence **out,
                             size_t *made)
{
    collector *c = m->c;
    litryn_vector *changes = &c->builds->text_changes;
    const size_t begin = changes->length;
    const size_t had = litryn_driver_sequence_count(last);
    const litryn_semantic_standing own = litryn_semantic_own_standing();
    text_edit edit = {.last = last, .changes = changes, .limit = had};
    *out = NULL;
    maker_clear(m);
    m->edit = &edit;
    /* A second composition and an untouched text have no changes. */
    const litryn_followed_body *of = compared(m, body);
    litryn_result r = of ? body_changes(m, of, &own, had) : LITRYN_OK;
    r = r == LITRYN_OK && of ? changes_end(m) : r;
    m->edit = NULL;
    litryn_vector named;
    const litryn_result begun =
        litryn_vector_init(&named, c->model->allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? begun : r;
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
    text_stage stage = {.m = m, .changes = changes, .change = begin};
    const litryn_driver_stage driver = {.user = &stage, .read = text_read, .make = text_make};
    const litryn_driver_change change = {.positions = named.data, .position_count = named.length};
    litryn_driver_report report = {0};
    litryn_driver_sequence *walked = NULL;
    if (r == LITRYN_OK && !edit.lost)
    {
        r = litryn_driver_walk(c->model->allocator, last, &change, &driver, &report, &walked);
    }
    litryn_vector_destroy(&named);
    maker_clear(m);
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
    if (space >= LITRYN_PUBLISH_TEXT_SPACES)
    {
        return SIZE_MAX;
    }
    const size_t at = litryn_driver_sequence_find_flagged(t->items, from, counted_in(space));
    return at < litryn_driver_sequence_count(t->items) ? at : SIZE_MAX;
}

litryn_authored_handle litryn_publish_text_child(const litryn_publishing_text_chunks *t,
                                                 litryn_u64 flag, size_t *from)
{
    const size_t at = litryn_driver_sequence_find_flagged(t->items, *from, flag);
    litryn_driver_chunk chunk;
    if (at >= litryn_driver_sequence_count(t->items) ||
        litryn_driver_sequence_chunk(
            t->items,
            litryn_driver_sequence_find_previous_flagged(t->items, at + 1, LITRYN_PUBLISH_TEXT_OWN),
            &chunk) != LITRYN_OK)
    {
        return litryn_authored_handle_null();
    }
    *from = litryn_driver_sequence_find_flagged(t->items, at + 1, LITRYN_PUBLISH_TEXT_OWN);
    return (litryn_authored_handle){(litryn_u32)(chunk.identity - 1)};
}

litryn_result litryn_publish_read_parts(const litryn_publishing_text_chunks *t, size_t from,
                                        size_t end, litryn_vector *parts)
{
    litryn_driver_reader records = {0};
    for (size_t at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_PARTS, from); at < end;
         at = litryn_publish_text_next(t, LITRYN_PUBLISH_TEXT_PARTS, at + 1))
    {
        const litryn_semantic_facts *facts = facts_at(t->items, &records, at);
        TRY(facts ? litryn_vector_append(parts, &facts, 1) : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return LITRYN_OK;
}

const asked_values *litryn_publish_text_asks(const litryn_publishing_text_chunks *t, size_t *at)
{
    litryn_driver_reader reader = {0};
    *at = litryn_driver_sequence_find_flagged(t->items, *at, LITRYN_PUBLISH_TEXT_ASKS);
    const text_record *r = *at < litryn_driver_sequence_count(t->items)
                               ? litryn_driver_record_at(t->items, &reader, *at)
                               : NULL;
    return r ? &r->asked : NULL;
}

litryn_result litryn_publish_text_stands(const collector *c, litryn_authored_handle body,
                                         size_t place, size_t *from)
{
    const graph_basis *d = c->derive;
    *from = SIZE_MAX;
    if (!d || !d->semantics || !(d->same || d->reading.items) ||
        !litryn_authored_handle_is_valid(body))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_whole(c->authored, body, &o));
    size_t shift = 0;
    bool touched = false;
    const litryn_edit_index index = litryn_edit_map_index(&d->reading.changes, LITRYN_EDIT_SOURCE);
    for (size_t i = 0; !o.source_entry && !touched && i < index.count; ++i)
    {
        const litryn_edit_range *e = &index.range[i];
        const size_t at = e->start + shift;
        touched = at < o.start + o.length && at + e->length > o.start;
        shift += e->length - (e->end - e->start);
    }
    *from = touched ? SIZE_MAX : litryn_semantic_numbers_story(d->semantics, place, body);
    return LITRYN_OK;
}

litryn_result litryn_publish_part_splices(const collector *c, litryn_authored_handle body,
                                          size_t story, litryn_vector *parts,
                                          litryn_vector *splices)
{
    const graph_basis *d = c->derive;
    const litryn_publishing_text_chunks *t = litryn_publish_text_chunks_of(c, body);
    if (!t)
    {
        size_t from = SIZE_MAX;
        TRY(litryn_publish_text_stands(c, body, story, &from));
        if (from != SIZE_MAX)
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
            .parts = parts->length > had ? (const litryn_semantic_facts *const *)parts->data + had
                                         : NULL};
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

/* Whether chunks [first, end) of `was` ask the host for what [now_first, now_end) of `now` do. */
static bool asks_stand(const litryn_publishing_text_chunks *was, size_t first, size_t end,
                       const litryn_publishing_text_chunks *now, size_t now_first, size_t now_end)
{
    for (;; ++first, ++now_first)
    {
        const asked_values *a = litryn_publish_text_asks(was, &first);
        const asked_values *b = litryn_publish_text_asks(now, &now_first);
        a = first < end ? a : NULL;
        b = now_first < now_end ? b : NULL;
        if (!a || !b || !litryn_publish_asked_equal(a, b))
        {
            return !a && !b;
        }
    }
}

/* Whether a walk finds something in the listed node `h`: in every one but a symbol that names
 * nothing the graph of `of` declares, and a call read for such symbols alone. */
static litryn_result node_gives(collector *c, collector *of, litryn_authored_handle h, bool *out)
{
    litryn_authored_node_info n;
    litryn_authored_construct_info call;
    *out = true;
    TRY(litryn_authored_result_itself(c->authored, h, &n));
    const bool invocation = n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    if ((!invocation && n.kind != LITRYN_AUTHORED_SYMBOL) ||
        (n.flags & ~LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) || n.issue_count)
    {
        return LITRYN_OK;
    }
    if (!invocation)
    {
        return symbol_names(c, of, h, out);
    }
    TRY(litryn_authored_result_construct(c->authored, h, &call));
    *out = form_read(call.core_form);
    for (size_t i = 0; !*out && i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        TRY(e.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT && litryn_authored_handle_is_valid(e.target)
                ? argument_read(c, call.core_form, e.target, of, out)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_giving_nodes(collector *c)
{
    size_t walk = 0;
    c->giving_nodes.length = 0;
    for (litryn_authored_handle h; graph_nodes_next(c, &walk, &h);)
    {
        /* Not noted: what stands there may become another that gives nothing. */
        const bool noting = litryn_authored_reads_pause(c->authored);
        bool gives;
        const litryn_result r = node_gives(c, c, h, &gives);
        litryn_authored_reads_resume(c->authored, noting, h, 0);
        TRY(r);
        TRY(gives ? litryn_vector_append(&c->giving_nodes, &h, 1) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Of the listed nodes from `first` on, those that `last`'s graph was read from, and with `now`
 * those it would be. */
static litryn_result nodes_giving(collector *c, collector *last, size_t first, bool now)
{
    litryn_vector *nodes = &c->builds->graph_nodes;
    litryn_authored_handle *h = nodes->data;
    size_t kept = first;
    for (size_t i = first; i < nodes->length; ++i)
    {
        bool gives = litryn_authored_result_asked(last->model->read, h[i]) != 0;
        TRY(!gives && now ? node_gives(c, last, h[i], &gives) : LITRYN_OK);
        h[kept] = h[i];
        kept += gives;
    }
    nodes->length = kept;
    return LITRYN_OK;
}

litryn_result litryn_publish_nodes_stand(collector *c, collector *last, bool *same)
{
    const graph_basis *d = c->derive;
    const litryn_publishing_text_chunks *now = c->model->text_chunks.data;
    litryn_vector *nodes = &c->builds->graph_nodes;
    *same = d->count == c->model->text_chunks.length;
    c->builds->asked_changed = false;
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
            c->builds->asked_changed =
                c->builds->asked_changed ||
                !asks_stand(was, e->first, e->first + e->was, now + t, first, first + e->made);
            nodes->length = 0;
            TRY(text_nodes(c, was, e->first, e->first + e->was));
            TRY(nodes_giving(c, last, 0, false));
            const size_t n = nodes->length;
            TRY(text_nodes(c, now + t, first, first + e->made));
            TRY(nodes_giving(c, last, n, true));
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

unsigned litryn_publish_holds(const litryn_publishing *m)
{
    const litryn_publishing_text_chunks *t = m->text_chunks.data;
    unsigned holds = m->holds_outside;
    for (size_t i = 0; i < m->text_chunks.length; ++i)
    {
        holds |= holds_of(litryn_driver_sequence_flags(t[i].items));
    }
    return holds;
}

/* The nodes the walks of every node read (graph_nodes_next), in the order they are written: the
 * whole tree from its root, for the items of each text that has chunks those they list. What the
 * others hold and ask for is noted with them. */
static litryn_result list_nodes(maker *m)
{
    collector *c = m->c;
    m->stack.length = 0;
    c->builds->holds_outside = 0;
    asked_list *asked = &c->builds->asked_outside;
    asked->values.length = asked->names.length = asked->bytes.length = 0;
    size_t texts = 0; /* Those before what is met. */
    const pending_node root = {.node = litryn_authored_result_root(c->authored)};
    TRY(litryn_vector_append(&m->stack, &root, 1));
    while (m->stack.length)
    {
        const pending_node at = ((const pending_node *)m->stack.data)[--m->stack.length];
        litryn_authored_node_info n;
        const litryn_publishing_text_chunks *text = litryn_publish_text_chunks_of(c, at.node);
        TRY(text ? itself(c, at.node, &n) : node(c, at.node, &n));
        node_use use;
        TRY(graph_node(c, at, &n, &m->stack, text != NULL, &use));
        c->builds->holds_outside |= use.holds;
        const size_t had = asked->values.length;
        TRY(n.kind == LITRYN_AUTHORED_BINDING ? litryn_publish_asks(c, at.node, &n, asked)
                                              : LITRYN_OK);
        for (size_t i = had; i < asked->values.length; ++i)
        {
            ((asked_value *)asked->values.data)[i].texts = texts;
        }
        texts += text != NULL;
        if (use.read)
        {
            TRY(litryn_vector_append(&c->builds->graph_nodes, &at.node, 1));
        }
        TRY(text ? text_nodes(c, text, 0, SIZE_MAX) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Whether the listed nodes, `listed` by handle, are every node a walk of every node reads, and
 * `holds` what all nodes hold. */
static litryn_result every_node_listed(collector *c, const litryn_vector *listed, unsigned holds)
{
    const litryn_authored_handle *nodes = listed->data;
    size_t at = 0;
    unsigned held = 0;
    for (litryn_authored_handle h = litryn_authored_handle_null();
         litryn_authored_result_next_node(c->authored, &h);)
    {
        litryn_authored_node_info n;
        TRY(node(c, h, &n));
        node_use use;
        TRY(graph_node(c, (pending_node){.node = h}, &n, NULL, false, &use));
        if (use.read && (at >= listed->length || nodes[at].index != h.index))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        at += use.read;
        held |= use.holds;
    }
    return at == listed->length && held == holds ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool record_equal(const text_record *a, const text_record *b)
{
    return a && b ? litryn_semantic_facts_equal(a->facts, b->facts) &&
                        litryn_publish_asked_equal(&a->asked, &b->asked)
                  : a == b;
}

/* The oracle: every chunk made whole equals the derived one, the listed nodes are every node a
 * walk of every node reads, and what the chunks and the nodes outside them hold is what all do. */
static litryn_result verify(maker *m)
{
    collector *c = m->c;
    const litryn_publishing_text_chunks *t = c->model->text_chunks.data;
    for (size_t k = 0; k < c->model->text_chunks.length; ++k)
    {
        litryn_driver_sequence *made = NULL;
        TRY(whole(m, t[k].body, &made));
        bool same = litryn_driver_sequence_equal(made, t[k].items);
        litryn_driver_reader fresh = {0};
        litryn_driver_reader held = {0};
        for (size_t i = 0; same && i < litryn_driver_sequence_count(made); ++i)
        {
            same = record_equal(litryn_driver_record_at(made, &fresh, i),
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
    r = r == LITRYN_OK ? every_node_listed(
                             c, &listed, c->builds->holds_outside | litryn_publish_holds(c->model))
                       : r;
    litryn_vector_destroy(&listed);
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
    maker making;
    litryn_result r = maker_init(&making, c);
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
                r = derived(&making, body, d->texts[k].items, &t.items, &t.made);
                t.change_count = c->builds->text_changes.length - t.first_change;
                t.derived = r == LITRYN_OK && t.items;
            }
        }
        if (r == LITRYN_OK && !t.items)
        {
            r = whole(&making, body, &t.items);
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
    r = r == LITRYN_OK && (list || check) ? list_nodes(&making) : r;
    if (r == LITRYN_OK && check)
    {
        const bool noting = litryn_authored_reads_pause(c->authored);
        r = verify(&making);
        litryn_authored_reads_resume(c->authored, noting, root, 0);
    }
    maker_destroy(&making);
    c->builds->text_read = list && r == LITRYN_OK;
    if (!list)
    {
        c->builds->graph_nodes.length = 0;
    }
    return r;
}
