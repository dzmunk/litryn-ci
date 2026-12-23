#include "content_occurrences.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* An occurrence, its numbers from its nodes' base, and one of the scope's own children counted
 * from the children before the base. */
typedef struct occurrence_record
{
    litryn_authored_handle authored;
    litryn_u32 other; /* 1 + the whole record of one not plain; zero for a plain one. */
    size_t parent, context, edge;
} occurrence_record;

/* `head` first; after the records, whole those that are not plain, their numbers from the base. */
typedef struct occurrence_nodes
{
    litryn_text_nodes head;
    const litryn_content_occurrence *others;
    occurrence_record records[];
} occurrence_nodes;

static const occurrence_nodes *nodes_of(const litryn_text_nodes *n)
{
    return (const occurrence_nodes *)(const void *)n;
}

bool litryn_content_occurrence_plain(const litryn_content_occurrence *o)
{
    return o->owner.domain == LITRYN_FLOW_AUTHORED && o->call == SIZE_MAX && !o->invocation &&
           !o->forward && !o->has_reference && !o->note_mark && !o->command;
}

/* Record k of the nodes a chunk holds, standing at `from`. */
static litryn_content_occurrence occurrence_of(const litryn_text_nodes *held, size_t k,
                                               litryn_text_base from)
{
    const occurrence_nodes *n = nodes_of(held);
    const occurrence_record *r = &n->records[k];
    litryn_content_occurrence o = {0};
    if (r->other)
    {
        o = n->others[r->other - 1];
        o.note_mark = o.note_mark ? 1 + litryn_text_number(o.note_mark - 1, from.occurrence) : 0;
    }
    else
    {
        o.owner.domain = LITRYN_FLOW_AUTHORED;
        o.call = o.reference_call = SIZE_MAX;
        o.authored = r->authored;
    }
    o.owner.occurrence = from.occurrence + k;
    o.parent = litryn_text_number(r->parent, from.occurrence);
    o.context = litryn_text_number(r->context, from.context);
    /* Modular: exact either way. */
    o.edge =
        r->edge + (r->parent != SIZE_MAX && r->parent >= LITRYN_TEXT_NUMBER_SCOPE ? from.child : 0);
    return o;
}

litryn_content_occurrence litryn_content_occurrence_at(const litryn_text_sequence *s,
                                                       litryn_text_cursor *c, size_t i)
{
    litryn_text_base from;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, c, i, &from);
    return n ? occurrence_of(n, i - from.occurrence, from)
             : (litryn_content_occurrence){
                   .parent = SIZE_MAX, .call = SIZE_MAX, .authored = litryn_authored_handle_null()};
}

litryn_content_occurrence_node litryn_content_occurrence_node_at(const litryn_text_sequence *s,
                                                                 litryn_text_cursor *c, size_t i)
{
    litryn_text_base from;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, c, i, &from);
    if (!n)
    {
        return (litryn_content_occurrence_node){
            .authored = litryn_authored_handle_null(), .parent = SIZE_MAX, .call = SIZE_MAX};
    }
    const occurrence_record *r = &nodes_of(n)->records[i - from.occurrence];
    const litryn_content_occurrence *other = r->other ? &nodes_of(n)->others[r->other - 1] : NULL;
    return (litryn_content_occurrence_node){
        .authored = r->authored,
        .parent = litryn_text_number(r->parent, from.occurrence),
        .call = other ? other->call : SIZE_MAX,
        .domain = other ? other->owner.domain : LITRYN_FLOW_AUTHORED};
}

size_t litryn_content_occurrence_parent(const litryn_text_sequence *s, litryn_text_cursor *c,
                                        size_t i)
{
    litryn_text_base from;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, c, i, &from);
    return n ? litryn_text_number(nodes_of(n)->records[i - from.occurrence].parent, from.occurrence)
             : SIZE_MAX;
}

static bool same_generator(const litryn_content_occurrence *x, const litryn_content_occurrence *y)
{
    return x->command == y->command && x->generator.lua == y->generator.lua &&
           x->has_reference == y->has_reference && x->reference_call == y->reference_call &&
           (!x->has_reference ||
            (x->reference.identity == y->reference.identity &&
             x->reference.version == y->reference.version &&
             litryn_authored_handle_equal(x->reference.content, y->reference.content)));
}

bool litryn_content_occurrence_same(const litryn_content_occurrence *x,
                                    const litryn_content_occurrence *y)
{
    return x->owner.domain == y->owner.domain && x->owner.occurrence == y->owner.occurrence &&
           x->owner.construction == y->owner.construction && x->parent == y->parent &&
           x->edge == y->edge && x->invocation == y->invocation && x->forward == y->forward &&
           x->call == y->call && same_generator(x, y) &&
           litryn_authored_handle_equal(x->authored, y->authored) && x->context == y->context &&
           x->note_mark == y->note_mark;
}

litryn_result litryn_content_occurrences_init(litryn_content_occurrences *o,
                                              litryn_allocator allocator)
{
    *o = (litryn_content_occurrences){0};
    return litryn_vector_init(&o->records, allocator, sizeof(litryn_content_occurrence),
                              _Alignof(litryn_content_occurrence));
}

void litryn_content_occurrences_destroy(litryn_content_occurrences *o)
{
    litryn_vector_destroy(&o->records);
}

size_t litryn_content_occurrences_count(const litryn_content_occurrences *o)
{
    return o->cut + (o->records.length - o->scope);
}

bool litryn_content_occurrences_uncut(const litryn_content_occurrences *o)
{
    return o->records.length > o->scope;
}

litryn_result litryn_content_occurrences_add(litryn_content_occurrences *o,
                                             const litryn_content_occurrence *made)
{
    return litryn_vector_append(&o->records, made, 1);
}

const litryn_content_occurrence *litryn_content_occurrences_get(const litryn_content_occurrences *o,
                                                                size_t i)
{
    const size_t k = i < o->scope ? i : i - o->cut + o->scope; /* Modular: past them between. */
    return k < o->records.length ? (const litryn_content_occurrence *)o->records.data + k : NULL;
}

/* A block of the `held` nodes' occurrences and those since the cut, from base `from`. */
static litryn_result nodes_make(const litryn_content_occurrences *o, const litryn_text_nodes *held,
                                litryn_allocator allocator, litryn_text_base from,
                                litryn_text_base scope, litryn_text_nodes **out)
{
    const litryn_content_occurrence *made =
        (const litryn_content_occurrence *)o->records.data + o->scope;
    const size_t before = held ? held->count : 0;
    const size_t count = before + (o->records.length - o->scope);
    size_t others = 0;
    for (size_t k = 0; k < count; ++k)
    {
        others += k < before ? nodes_of(held)->records[k].other != 0
                             : !litryn_content_occurrence_plain(&made[k - before]);
    }
    const size_t align = _Alignof(litryn_content_occurrence);
    const size_t most = (SIZE_MAX - sizeof(occurrence_nodes) - align) / 2;
    if (count > most / sizeof(occurrence_record) || others > UINT32_MAX - 1 ||
        others > most / sizeof(litryn_content_occurrence))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t records = sizeof(occurrence_nodes) + count * sizeof(occurrence_record);
    const size_t whole = (records + align - 1) / align * align;
    const size_t bytes = whole + others * sizeof(litryn_content_occurrence);
    occurrence_nodes *n = NULL;
    TRY(litryn_allocate(allocator, bytes, _Alignof(max_align_t), (void **)&n));
    litryn_content_occurrence *other = (void *)((unsigned char *)n + whole);
    *n = (occurrence_nodes){
        .head = {.allocator = allocator, .references = 1, .count = count, .bytes = bytes},
        .others = other};
    bool *bound = &n->head.bound;
    size_t placed = 0;
    for (size_t k = 0; k < count; ++k)
    {
        litryn_content_occurrence x = k < before ? occurrence_of(held, k, from) : made[k - before];
        if (x.parent != SIZE_MAX && x.parent < from.occurrence)
        {
            if (x.parent >= scope.occurrence)
            {
                litryn_deallocate(allocator, n, bytes, _Alignof(max_align_t));
                return LITRYN_ERROR_INVALID_ARGUMENT; /* A child after its parent's cut. */
            }
            x.edge -= from.child; /* Modular: exact either way. */
        }
        x.parent = litryn_text_number_from(x.parent, from.occurrence, scope.occurrence, bound);
        x.context = litryn_text_number_from(x.context, from.context, scope.context, bound);
        const bool plain = litryn_content_occurrence_plain(&x);
        if (!plain)
        {
            x.note_mark = x.note_mark
                              ? 1 + litryn_text_number_from(x.note_mark - 1, from.occurrence,
                                                            scope.occurrence, bound)
                              : 0;
            x.generator.command = NULL;
            other[placed++] = x;
        }
        n->records[k] = (occurrence_record){.authored = x.authored,
                                            .other = plain ? 0 : (litryn_u32)placed,
                                            .parent = x.parent,
                                            .context = x.context,
                                            .edge = x.edge};
    }
    *out = &n->head;
    return LITRYN_OK;
}

litryn_result litryn_content_occurrences_cut(litryn_content_occurrences *o, litryn_text_build *b,
                                             litryn_allocator lasting, size_t contexts,
                                             size_t children)
{
    const bool first = !litryn_text_build_count(b);
    const litryn_text_base made = {
        .occurrence = litryn_content_occurrences_count(o), .context = contexts, .child = children};
    litryn_text_nodes *nodes = NULL;
    if (litryn_content_occurrences_uncut(o))
    {
        if (first && o->scope)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The scope's own numbers are the text's. */
        TRY(nodes_make(o, first ? NULL : b->last.nodes, lasting,
                       first ? (litryn_text_base){0} : b->last.at,
                       first ? (litryn_text_base){0} : litryn_text_build_first(b), &nodes));
    }
    litryn_text_build_cut(b, made, nodes);
    o->scope = first ? o->records.length : o->scope;
    o->records.length = o->scope;
    o->cut = made.occurrence;
    return LITRYN_OK;
}

litryn_result litryn_content_occurrences_taken(litryn_content_occurrences *o,
                                               const litryn_text_build *b)
{
    const litryn_text_nodes *scope = o->scope ? NULL : litryn_text_build_scope(b);
    for (size_t k = 0; scope && k < scope->count; ++k)
    {
        const litryn_content_occurrence x = occurrence_of(scope, k, (litryn_text_base){0});
        TRY(litryn_vector_append(&o->records, &x, 1));
    }
    o->scope = scope ? scope->count : o->scope;
    o->records.length = o->scope;
    o->cut = litryn_text_build_next(b).occurrence;
    return LITRYN_OK;
}
