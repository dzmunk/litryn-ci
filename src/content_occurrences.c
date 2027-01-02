#include "content_occurrences.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* What a node is when it is not plain: its numbers among the calls as nodes hold them
 * (litryn_content_called_number). A reference through a call has that call's identity, not told
 * here. */
typedef struct other_node
{
    size_t construction, input;
    litryn_u64 identity, version;
    size_t call, component, forward, reference_call;
    litryn_authored_handle content;
    litryn_semantic_made made;
    unsigned char domain;
    bool invocation, declares, has_reference;
} other_node;

/* What the node at `node` of those held found as it was opened. */
typedef struct node_found
{
    size_t node;
    litryn_content_found found;
} node_found;

/* The others of nodes that have any, hold a call or found something. */
typedef struct node_others
{
    litryn_content_called called; /* First: litryn_content_called. */
    other_node *nodes;
    node_found *found; /* In their order. */
    size_t found_count;
} node_others;

/* The same of one open. */
typedef struct open_found
{
    size_t occurrence, level;
    litryn_content_found found;
} open_found;

/* None in the node of a plain one. */
static const other_node *other_of(const litryn_text_nodes *n, size_t k)
{
    const litryn_u32 other = n->nodes[k].other;
    return other ? ((const node_others *)n->others)->nodes + (other - 1) : NULL;
}

/* What the nodes' k-th found, NULL for nothing. */
static const litryn_content_found *found_of(const litryn_text_nodes *n, size_t k)
{
    const node_others *others = n->others;
    for (size_t i = 0; others && i < others->found_count; ++i)
    {
        if (others->found[i].node == k)
        {
            return &others->found[i].found;
        }
    }
    return NULL;
}

static bool same_name(const char *a, const char *b)
{
    return a == b || (a && b && !strcmp(a, b));
}

static bool listing_same(const litryn_typography_listing *a, const litryn_typography_listing *b)
{
    return a->of == b->of && a->page_numbers == b->page_numbers && a->depth == b->depth &&
           same_name(a->kind, b->kind) && same_name(a->style, b->style) &&
           litryn_authored_handle_equal(a->own_style, b->own_style);
}

/* Whether two found the same, each NULL for nothing. */
static bool found_same(const litryn_content_found *a, const litryn_content_found *b)
{
    return a == b ||
           (a && b && a->place == b->place && a->span == b->span && a->above == b->above &&
            a->least == b->least && listing_same(&a->contents, &b->contents) &&
            litryn_text_object_same(&a->object, &b->object) &&
            litryn_publishing_wrap_same(&a->object.wrap, &b->object.wrap));
}

/* Whether an occurrence is an authored node's alone: no call made it or is made there, and nothing
 * generated or referred to it. */
static bool occurrence_plain(const litryn_content_occurrence *o)
{
    return o->owner.domain == LITRYN_FLOW_AUTHORED && o->call == SIZE_MAX && !o->invocation &&
           !o->forward && !o->has_reference;
}

/* Where a node stands among the calls, `before` of each kind of what is called before its nodes'.
 */
static litryn_content_placement placement_of(const other_node *x,
                                             const size_t before[LITRYN_TEXT_CALLED])
{
    return (litryn_content_placement){
        .component = litryn_content_called_number_at(x->component, before[LITRYN_TEXT_COMPONENTS]),
        .forward = litryn_content_called_number_at(x->forward, before[LITRYN_TEXT_FORWARDS]),
        .reference_call =
            litryn_content_called_number_at(x->reference_call, before[LITRYN_TEXT_CALLS])};
}

/* Node k's parent and context, read at `at`: the cursor's own place, or that of what encloses the
 * text, which nothing is open round. */
static litryn_text_level round_of(litryn_text_cursor *c, const litryn_text_nodes *n, size_t k,
                                  const litryn_text_place *at)
{
    const litryn_text_node *r = &n->nodes[k];
    return (litryn_text_level){.occurrence =
                                   litryn_text_number_outer(r->parent)
                                       ? litryn_text_cursor_outer(c, r->parent).occurrence
                                       : litryn_text_number(r->parent, at->base.occurrence),
                               .context = litryn_text_number_outer(r->context)
                                              ? litryn_text_cursor_outer(c, r->context).context
                                              : litryn_text_number(r->context, at->base.context)};
}

/* Occurrence k of the nodes whose numbers are read at `at` and after `before`, `in` its parent and
 * context. */
static litryn_content_occurrence occurrence_of(const litryn_text_nodes *n, size_t k,
                                               const litryn_text_place *at, litryn_text_level in,
                                               const size_t before[LITRYN_TEXT_CALLED])
{
    const litryn_text_node *r = &n->nodes[k];
    const other_node *x = other_of(n, k);
    litryn_content_occurrence o = {
        .owner = {.domain = LITRYN_FLOW_AUTHORED, .occurrence = at->base.occurrence + k},
        .parent = in.occurrence,
        .level = r->level,
        .call = SIZE_MAX,
        .reference = {.content = litryn_authored_handle_null()},
        .placed = litryn_content_unplaced(),
        .authored = r->authored,
        .made = litryn_semantic_unmade(),
        .context = in.context};
    if (!x)
    {
        return o;
    }
    o.owner.domain = (litryn_flow_domain)x->domain;
    o.owner.construction = x->construction;
    o.invocation = x->invocation;
    o.forward = x->declares;
    o.call = litryn_content_called_number_at(x->call, before[LITRYN_TEXT_CALLS]);
    o.placed = placement_of(x, before);
    o.has_reference = x->has_reference;
    if (x->has_reference)
    {
        const size_t through = o.placed.reference_call;
        o.reference = (litryn_content_reference){
            .input_ordinal = x->input,
            .identity = through == SIZE_MAX ? x->identity : (litryn_u64)through + 1,
            .version = x->version,
            .content = x->content};
    }
    o.made = x->made;
    return o;
}

/* The nodes holding occurrence `i`, whose numbers are read at *at, the cursor brought to them. */
static const litryn_text_nodes *reach(const litryn_text_sequence *s, litryn_content_cursor *c,
                                      size_t i, const litryn_text_place **at)
{
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, &c->chunk, i, at);
    const litryn_text_nodes *was = c->of == s ? c->nodes : NULL;
    const size_t called = n ? (*at)->base.called : 0;
    if (!n || (n == was && called == c->base.called))
    {
        return n;
    }
    if (was && called == c->base.called + 1 && litryn_text_nodes_called(was))
    {
        for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k) /* The next after those. */
        {
            c->before[k] += was->called[k];
        }
    }
    else if (!was || called != c->base.called)
    {
        litryn_text_sequence_called_before(s, called, c->before);
    }
    c->of = s;
    c->nodes = n;
    c->base = (*at)->base;
    return n;
}

litryn_content_occurrence litryn_content_occurrence_at(const litryn_text_sequence *s,
                                                       litryn_content_cursor *c, size_t i)
{
    const litryn_text_place *at = NULL;
    const litryn_text_nodes *n = reach(s, c, i, &at);
    if (!n)
    {
        return (litryn_content_occurrence){.parent = SIZE_MAX,
                                           .call = SIZE_MAX,
                                           .placed = litryn_content_unplaced(),
                                           .authored = litryn_authored_handle_null(),
                                           .made = litryn_semantic_unmade()};
    }
    const size_t k = i - at->base.occurrence;
    return occurrence_of(n, k, at, round_of(&c->chunk, n, k, at), c->before);
}

litryn_content_placement litryn_content_placement_at(const litryn_text_sequence *s,
                                                     litryn_content_cursor *c, size_t i)
{
    const litryn_text_place *at = NULL;
    const litryn_text_nodes *n =
        litryn_text_sequence_called(s, LITRYN_TEXT_CALLS) ? reach(s, c, i, &at) : NULL;
    const other_node *x = n ? other_of(n, i - at->base.occurrence) : NULL;
    return x ? placement_of(x, c->before) : litryn_content_unplaced();
}

litryn_content_occurrence_node litryn_content_occurrence_node_at(const litryn_text_sequence *s,
                                                                 litryn_text_cursor *c, size_t i)
{
    const litryn_text_place *at = NULL;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, c, i, &at);
    if (!n)
    {
        return (litryn_content_occurrence_node){.authored = litryn_authored_handle_null(),
                                                .parent = SIZE_MAX};
    }
    const size_t k = i - at->base.occurrence;
    const other_node *other = other_of(n, k);
    return (litryn_content_occurrence_node){
        .authored = n->nodes[k].authored,
        .parent = round_of(c, n, k, at).occurrence,
        .level = n->nodes[k].level,
        .domain = other ? (litryn_flow_domain)other->domain : LITRYN_FLOW_AUTHORED,
        .called = other && litryn_content_called_number_at(other->call, 0) != SIZE_MAX};
}

size_t litryn_content_occurrence_parent(const litryn_text_sequence *s, litryn_text_cursor *c,
                                        size_t i)
{
    const litryn_text_place *at = NULL;
    const litryn_text_nodes *n = litryn_text_sequence_nodes(s, c, i, &at);
    return n ? round_of(c, n, i - at->base.occurrence, at).occurrence : SIZE_MAX;
}

static bool same_reference(const litryn_content_occurrence *x, const litryn_content_occurrence *y)
{
    return x->has_reference == y->has_reference &&
           (!x->has_reference ||
            (x->reference.input_ordinal == y->reference.input_ordinal &&
             x->reference.identity == y->reference.identity &&
             x->reference.version == y->reference.version &&
             litryn_authored_handle_equal(x->reference.content, y->reference.content)));
}

bool litryn_content_occurrence_same(const litryn_content_occurrence *x,
                                    const litryn_content_occurrence *y)
{
    return x->owner.domain == y->owner.domain && x->owner.occurrence == y->owner.occurrence &&
           x->owner.construction == y->owner.construction && x->parent == y->parent &&
           x->level == y->level && x->invocation == y->invocation && x->forward == y->forward &&
           x->call == y->call && same_reference(x, y) &&
           x->placed.component == y->placed.component && x->placed.forward == y->placed.forward &&
           x->placed.reference_call == y->placed.reference_call &&
           litryn_authored_handle_equal(x->authored, y->authored) && x->context == y->context &&
           litryn_semantic_same_made(x->made, y->made);
}

/* A generated note's mark: its call and that one's placement, which its body belongs to. */
typedef struct note_mark
{
    size_t occurrence, call, component;
} note_mark;

litryn_result litryn_content_occurrences_init(litryn_content_occurrences *o,
                                              litryn_allocator allocator)
{
    *o = (litryn_content_occurrences){0};
    TRY(litryn_vector_init(&o->records, allocator, sizeof(litryn_content_occurrence),
                           _Alignof(litryn_content_occurrence)));
    TRY(litryn_vector_init(&o->open, allocator, sizeof(litryn_content_occurrence),
                           _Alignof(litryn_content_occurrence)));
    TRY(litryn_vector_init(&o->marks, allocator, sizeof(note_mark), _Alignof(note_mark)));
    TRY(litryn_vector_init(&o->found, allocator, sizeof(open_found), _Alignof(open_found)));
    TRY(litryn_content_calls_init(&o->calls, allocator));
    return litryn_vector_init(&o->levels, allocator, sizeof(litryn_text_level),
                              _Alignof(litryn_text_level));
}

void litryn_content_occurrences_destroy(litryn_content_occurrences *o)
{
    litryn_vector_destroy(&o->records);
    litryn_vector_destroy(&o->open);
    litryn_vector_destroy(&o->marks);
    litryn_vector_destroy(&o->found);
    litryn_vector_destroy(&o->levels);
    litryn_content_calls_destroy(&o->calls);
}

size_t litryn_content_occurrences_count(const litryn_content_occurrences *o)
{
    return o->cut + (o->records.length - o->scope);
}

/* The mark at an occurrence, NULL where none is. */
static const note_mark *mark_at(const litryn_content_occurrences *o, size_t occurrence)
{
    const note_mark *marks = o->marks.data;
    size_t lo = 0;
    size_t hi = o->marks.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (marks[mid].occurrence < occurrence)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < o->marks.length && marks[lo].occurrence == occurrence ? &marks[lo] : NULL;
}

litryn_result litryn_content_occurrences_mark(litryn_content_occurrences *o)
{
    if (o->records.length <= o->scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_occurrence *x =
        (const litryn_content_occurrence *)o->records.data + o->records.length - 1;
    const note_mark mark = {.occurrence = litryn_content_occurrences_count(o) - 1,
                            .call = x->call,
                            .component = x->placed.component};
    return x->owner.domain == LITRYN_FLOW_GENERATED ? litryn_vector_append(&o->marks, &mark, 1)
                                                    : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The occurrence the innermost placement open stands at, NULL for none open. */
static const litryn_content_occurrence *placed_in(const litryn_content_occurrences *o)
{
    const litryn_content_component *in = litryn_content_calls_innermost(&o->calls);
    return in ? litryn_content_occurrences_get(o, in->occurrence) : NULL;
}

/* The placements open that what stands at `level` is past end; at none, all. */
static void placements_end(litryn_content_occurrences *o, size_t level)
{
    for (const litryn_content_occurrence *x = placed_in(o); x && x->level >= level;
         x = placed_in(o))
    {
        litryn_content_calls_close(&o->calls);
    }
}

/* The next occurrence, carrying what call `through` was given for one of its inputs: that is what
 * it was given, counted where this is its Content itself; where it declares it, the declaration. */
static litryn_result referred(litryn_content_occurrences *o, litryn_content_occurrence *x,
                              size_t through)
{
    const litryn_content_tally t = litryn_content_calls_of(&o->calls, through);
    const size_t k = x->reference.input_ordinal;
    litryn_content_field *f = t.call && k < t.call->field_count ? &t.fields[k] : NULL;
    if (!f || f->type != LITRYN_COMMAND_CONTENT || f->input.presence != LITRYN_COMMAND_SUPPLIED ||
        x->reference.identity != t.call->identity ||
        x->reference.version != f->input.value.as.content.version ||
        !litryn_authored_handle_equal(x->reference.content, f->input.value.as.content.content))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    f->appearances += x->owner.domain == LITRYN_FLOW_AUTHORED &&
                      litryn_authored_handle_equal(x->authored, x->reference.content);
    if (!x->forward)
    {
        return LITRYN_OK;
    }
    if (x->owner.domain != LITRYN_FLOW_GENERATED || x->placed.component == SIZE_MAX ||
        through != x->call)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_content_calls_forward(
        &o->calls,
        (litryn_content_forwarded){.occurrence = litryn_content_occurrences_count(o),
                                   .component = x->placed.component,
                                   .call = through,
                                   .field = t.first_field + k,
                                   .content = x->reference.content},
        &x->placed.forward);
}

/* The next occurrence placed among the calls: in what the one it stands in is, but a note's body in
 * what its mark is, and with a placement of its own where a call is made. */
static litryn_result place(litryn_content_occurrences *o, litryn_content_occurrence *x,
                           size_t noted)
{
    const litryn_content_occurrence *in =
        x->parent == SIZE_MAX ? NULL : litryn_content_occurrences_get(o, x->parent);
    const litryn_content_tally t = litryn_content_calls_of(&o->calls, x->call);
    const size_t through = x->placed.reference_call;
    if ((x->parent != SIZE_MAX && !in) || (x->call != SIZE_MAX && !t.call))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    placements_end(o, x->level);
    x->placed.component = in ? in->placed.component : SIZE_MAX;
    x->placed.forward = in ? in->placed.forward : SIZE_MAX;
    if (noted != SIZE_MAX)
    {
        const note_mark *mark = mark_at(o, noted);
        if (!mark || mark->call != x->call || x->owner.domain != LITRYN_FLOW_GENERATED ||
            x->invocation)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        x->placed.component = mark->component;
    }
    if (x->invocation)
    {
        if (!t.call || x->owner.domain != LITRYN_FLOW_AUTHORED ||
            !litryn_authored_handle_equal(t.call->invocation, x->authored))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        x->placed.forward = SIZE_MAX; /* A nested callback needs its own declaration. */
        TRY(litryn_content_calls_open(
            &o->calls,
            (litryn_content_component){.call = x->call,
                                       .occurrence = litryn_content_occurrences_count(o),
                                       .parent = x->placed.component},
            &x->placed.component));
    }
    return x->has_reference && through != SIZE_MAX ? referred(o, x, through) : LITRYN_OK;
}

/* What those at `level` or deeper found is told no more: they end. */
static void found_end(litryn_content_occurrences *o, size_t level)
{
    const open_found *found = o->found.data;
    while (o->found.length && found[o->found.length - 1].level >= level)
    {
        --o->found.length;
    }
}

litryn_result litryn_content_occurrences_add(litryn_content_occurrences *o,
                                             const litryn_content_occurrence *made, size_t mark)
{
    litryn_content_occurrence x = *made;
    TRY(place(o, &x, mark));
    found_end(o, x.level);
    return litryn_vector_append(&o->records, &x, 1);
}

litryn_result litryn_content_occurrences_find(litryn_content_occurrences *o,
                                              const litryn_content_found *found)
{
    const litryn_content_occurrence *last =
        (const litryn_content_occurrence *)o->records.data + (o->records.length - 1);
    const open_found own = {.occurrence = litryn_content_occurrences_count(o) - 1,
                            .level = last->level,
                            .found = *found};
    return litryn_vector_append(&o->found, &own, 1);
}

const litryn_content_occurrence *litryn_content_occurrences_get(const litryn_content_occurrences *o,
                                                                size_t i)
{
    if (i < o->scope || i >= o->cut)
    {
        const size_t k = i < o->scope ? i : i - o->cut + o->scope;
        return k < o->records.length ? (const litryn_content_occurrence *)o->records.data + k
                                     : NULL;
    }
    const litryn_text_level *levels = o->levels.data;
    for (size_t k = o->levels.length; k-- > 0;)
    {
        if (levels[k].occurrence == i)
        {
            return (const litryn_content_occurrence *)o->open.data + k;
        }
    }
    return NULL;
}

/* What the open occurrence at `level` found, NULL for nothing. */
static const open_found *found_at(const litryn_content_occurrences *o, size_t level)
{
    const open_found *found = o->found.data;
    for (size_t k = o->found.length; k-- > 0;)
    {
        if (found[k].level == level)
        {
            return &found[k];
        }
    }
    return NULL;
}

const litryn_content_found *litryn_content_occurrences_found(const litryn_content_occurrences *o,
                                                             size_t level,
                                                             const litryn_content_occurrence **of)
{
    const open_found *own = found_at(o, level);
    *of = own ? litryn_content_occurrences_get(o, own->occurrence) : *of;
    return own && *of ? &own->found : NULL;
}

const litryn_content_occurrence *
litryn_content_occurrences_level(const litryn_content_occurrences *o, size_t level)
{
    const litryn_vector *in = level ? &o->open : &o->records;
    const size_t k = level ? level - 1 : 0;
    return k < (level ? in->length : o->scope) ? (const litryn_content_occurrence *)in->data + k
                                               : NULL;
}

/* Whether nothing was touched of what node `x`, open round `inner`, is called with: a construct's
 * bytes before the body `inner` is, all of them where that is none of its. It keeps its handle with
 * other arguments where what it holds is what it held. */
static bool called_same(const litryn_authored_result *authored, const litryn_edit_index *touched,
                        litryn_authored_handle x, const litryn_content_occurrence *inner)
{
    litryn_authored_node_info info;
    litryn_authored_origin whole;
    litryn_authored_origin body;
    if (litryn_authored_result_node(authored, x, &info) != LITRYN_OK)
    {
        return false;
    }
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return true;
    }
    if (litryn_authored_result_whole(authored, x, &whole) != LITRYN_OK)
    {
        return false;
    }
    const size_t end = whole.start + whole.length;
    const bool holds =
        inner && litryn_authored_result_whole(authored, inner->authored, &body) == LITRYN_OK &&
        body.source_entry == whole.source_entry && body.start >= whole.start && body.start <= end;
    return whole.source_entry ||
           !litryn_edit_index_meets(touched, whole.start, holds ? body.start : end);
}

/* The context of the level open `level` deep at place `p`. */
static size_t level_context(const litryn_text_place *p, size_t level)
{
    return litryn_text_place_outer(p, LITRYN_TEXT_NUMBER_LEVEL + level).context;
}

/* Whether each of the `depth` levels open has come as far as at place `p`. Round one that stands in
 * no table none does. */
static bool come_same(const litryn_content_occurrences *o, const litryn_typography_store *store,
                      const litryn_text_place *p, const litryn_typography_store *had, size_t depth)
{
    litryn_typography_cursor now = {0};
    litryn_typography_cursor was = {0};
    bool same = true;
    for (size_t level = depth; same && level; --level)
    {
        const litryn_content_occurrence *open = litryn_content_occurrences_level(o, level);
        const size_t x = open ? open->context : 0;
        const size_t y = level_context(p, level);
        const litryn_typography_context *a =
            open ? litryn_typography_context_in(store, &now, x) : NULL;
        const litryn_typography_context *b = litryn_typography_context_in(had, &was, y);
        same = a && b && a->table_kind == b->table_kind;
        if (same && !a->table_kind)
        {
            break;
        }
        same = same && litryn_typography_come_same(store, &now, x, had, &was, y, p->base.context);
    }
    return same;
}

bool litryn_content_occurrences_open_same(
    const litryn_content_occurrences *o, const litryn_authored_result *authored,
    const litryn_edit_index *touched, const litryn_typography_store *store,
    const litryn_text_sequence *then, const litryn_typography_store *had, size_t at, size_t depth)
{
    litryn_text_cursor cursor = {0};
    litryn_typography_cursor now = {0};
    litryn_typography_cursor was = {0};
    const litryn_text_place *p = litryn_text_place_at(&cursor, then, at);
    bool same = true;
    for (size_t level = 1; same && level <= depth; ++level)
    {
        const litryn_content_occurrence *x = litryn_content_occurrences_level(o, level);
        const open_found *own = found_at(o, level);
        const litryn_text_nodes *nodes;
        litryn_text_place holder;
        const litryn_text_node *y = litryn_text_place_opener(p, level, &nodes, &holder);
        same = x && y &&
               found_same(own ? &own->found : NULL, found_of(nodes, (size_t)(y - nodes->nodes)));
        if (same &&
            (!litryn_authored_handle_equal(x->authored, y->authored) ||
             !called_same(authored, touched, x->authored,
                          level < depth ? litryn_content_occurrences_level(o, level + 1) : NULL)))
        {
            const litryn_typography_context *a =
                litryn_typography_context_in(store, &now, x->context);
            const litryn_typography_context *b =
                litryn_typography_context_in(had, &was, level_context(p, level));
            same = a && b && !a->node_read && litryn_typography_context_gives_same(a, b);
        }
    }
    return same && come_same(o, store, p, had, depth);
}

/* What an occurrence that is not plain is as nodes hold it, `first` of each kind of what is called
 * the first they hold. */
static other_node other_make(const litryn_content_occurrence *x, const size_t *first,
                             litryn_text_numbering *numbers)
{
    const bool through = x->placed.reference_call != SIZE_MAX;
    return (other_node){
        .construction = x->owner.construction,
        .domain = (unsigned char)x->owner.domain,
        .invocation = x->invocation,
        .declares = x->forward,
        .call = litryn_content_called_number(x->call, first[LITRYN_TEXT_CALLS], &numbers->bound),
        .component = litryn_content_called_number(x->placed.component,
                                                  first[LITRYN_TEXT_COMPONENTS], &numbers->bound),
        .forward = litryn_content_called_number(x->placed.forward, first[LITRYN_TEXT_FORWARDS],
                                                &numbers->bound),
        .reference_call = litryn_content_called_number(x->placed.reference_call,
                                                       first[LITRYN_TEXT_CALLS], &numbers->bound),
        .has_reference = x->has_reference,
        .input = x->has_reference ? x->reference.input_ordinal : 0,
        .identity = x->has_reference && !through ? x->reference.identity : 0,
        .version = x->has_reference ? x->reference.version : 0,
        .content = x->has_reference ? x->reference.content : litryn_authored_handle_null(),
        .made = x->made};
}

/* Where nodes hold what they do in their block. */
typedef struct nodes_layout
{
    size_t others, records, found, called, bytes;
} nodes_layout;

/* Of `count` nodes, `others` of them not plain and `found` of which something is told, and `called`
 * bytes of calls. */
static bool layout_of(size_t count, size_t others, size_t found, size_t called, nodes_layout *out)
{
    const size_t align = _Alignof(max_align_t);
    const size_t most = SIZE_MAX / 4;
    if (count > most / sizeof(litryn_text_node) || others > UINT32_MAX - 1 ||
        others > most / sizeof(other_node) || found > most / sizeof(node_found) || called > most)
    {
        return false;
    }
    const size_t nodes = sizeof(litryn_text_nodes) + count * sizeof(litryn_text_node);
    out->others = (nodes + align - 1) / align * align;
    if (!others && !found && !called)
    {
        out->records = out->found = out->called = out->bytes = nodes;
        return true;
    }
    out->records = (out->others + sizeof(node_others) + align - 1) / align * align;
    out->found = (out->records + others * sizeof(other_node) + align - 1) / align * align;
    out->called = (out->found + found * sizeof(node_found) + align - 1) / align * align;
    out->bytes = out->called + called;
    return true;
}

/* A block of the `held` nodes' occurrences and those since the cut with the calls met, `numbers`
 * those of the chunk to hold it. */
static litryn_result nodes_make(litryn_content_occurrences *o, const litryn_text_nodes *held,
                                litryn_allocator allocator, litryn_text_numbering *numbers,
                                litryn_text_nodes **out)
{
    const litryn_content_occurrence *made =
        (const litryn_content_occurrence *)o->records.data + o->scope;
    const size_t before = held ? held->count : 0;
    const size_t count = before + (o->records.length - o->scope);
    size_t others = 0;
    size_t called = 0;
    size_t first[LITRYN_TEXT_CALLED];
    nodes_layout l;
    for (size_t k = 0; k < count; ++k)
    {
        others += k < before ? held->nodes[k].other != 0 : !occurrence_plain(&made[k - before]);
    }
    for (size_t k = 0; k < LITRYN_TEXT_CALLED; ++k)
    {
        first[k] = o->calls.before[k] - (held ? held->called[k] : 0);
    }
    TRY(litryn_content_calls_extent(&o->calls, held, &called));
    const node_others *was = held ? held->others : NULL;
    const open_found *open = o->found.data;
    size_t from = o->found.length; /* Of what those open found, that of those made since the cut. */
    while (from && open[from - 1].occurrence >= o->cut)
    {
        --from;
    }
    const size_t found_before = was ? was->found_count : 0;
    const size_t found = found_before + (o->found.length - from);
    if (!layout_of(count, others, found, called, &l))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_text_nodes *n = NULL;
    TRY(litryn_allocate(allocator, l.bytes, _Alignof(max_align_t), (void **)&n));
    unsigned char *block = (void *)n;
    node_others *held_by = others || found || called ? (void *)(block + l.others) : NULL;
    other_node *other = held_by ? (void *)(block + l.records) : NULL;
    *n = (litryn_text_nodes){.allocator = allocator,
                             .references = 1,
                             .count = count,
                             .bytes = l.bytes,
                             .others = held_by,
                             .level = held ? held->level : UINT32_MAX,
                             .bound = held && held->bound};
    size_t placed = 0;
    for (size_t k = 0; k < before; ++k)
    {
        /* From the same base: as they are. */
        const other_node *is = other_of(held, k);
        n->nodes[k] = held->nodes[k];
        if (is)
        {
            other[placed++] = *is;
        }
    }
    for (size_t k = before; k < count; ++k)
    {
        const litryn_content_occurrence *x = &made[k - before];
        const bool plain = occurrence_plain(x);
        if (!plain)
        {
            other[placed++] = other_make(x, first, numbers);
        }
        n->nodes[k] =
            (litryn_text_node){.authored = x->authored,
                               .other = plain ? 0 : (litryn_u32)placed,
                               .level = x->level,
                               .parent = litryn_text_number_occurrence(numbers, x->parent),
                               .context = litryn_text_number_context(numbers, x->context)};
        n->level = x->level < n->level ? x->level : n->level;
    }
    n->bound = n->bound || numbers->bound;
    if (held_by)
    {
        held_by->nodes = (void *)(block + l.records);
        held_by->found = (void *)(block + l.found);
        held_by->found_count = found;
        for (size_t k = 0; k < found_before; ++k)
        {
            held_by->found[k] = was->found[k];
        }
        for (size_t k = found_before; k < found; ++k)
        {
            const open_found *own = &open[from + (k - found_before)];
            held_by->found[k].node = before + (own->occurrence - o->cut);
            held_by->found[k].found = own->found;
        }
        litryn_content_calls_cut(&o->calls, held, numbers->from.source, o->cut - before,
                                 block + l.called, n, &held_by->called);
    }
    *out = n;
    return LITRYN_OK;
}

/* What stands open after those since the last cut, no more than `depth` levels of it. */
static litryn_result open_now(litryn_content_occurrences *o, size_t depth)
{
    const litryn_content_occurrence *made = o->records.data;
    for (size_t k = o->scope; k < o->records.length; ++k)
    {
        const size_t level = made[k].level;
        const litryn_text_level *levels = o->levels.data;
        if (!level && !o->scope)
        {
            continue; /* The text's own, no scope having been cut. */
        }
        if (!level || level > o->open.length + 1 ||
            (level > 1 ? made[k].parent != levels[level - 2].occurrence
                       : made[k].parent >= (o->scope ? o->scope : 1)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not in what is open. */
        }
        o->open.length = o->levels.length = level - 1;
        const litryn_text_level at = {.occurrence = o->cut + (k - o->scope),
                                      .context = made[k].context};
        TRY(litryn_vector_append(&o->open, &made[k], 1));
        TRY(litryn_vector_append(&o->levels, &at, 1));
    }
    if (depth > o->open.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    o->open.length = o->levels.length = depth;
    return LITRYN_OK;
}

litryn_result litryn_content_occurrences_cut(litryn_content_occurrences *o, litryn_text_build *b,
                                             litryn_allocator lasting, size_t contexts,
                                             size_t depth)
{
    const bool first = !litryn_text_build_count(b);
    const size_t made = litryn_content_occurrences_count(o);
    litryn_text_nodes *nodes = NULL;
    placements_end(o, 0);
    if (o->records.length > o->scope) /* Some were made since the last cut. */
    {
        if (first && (o->scope || o->calls.calls.length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The scope's own numbers are the text's. */
        litryn_text_numbering numbers =
            first ? (litryn_text_numbering){0} : litryn_text_build_numbering(b, b->last.at);
        TRY(nodes_make(o, first ? NULL : b->last.nodes, lasting, &numbers, &nodes));
    }
    const litryn_result opened = first ? LITRYN_OK : open_now(o, depth);
    if (opened != LITRYN_OK)
    {
        litryn_text_nodes_drop(nodes);
        return opened;
    }
    found_end(o, depth + 1); /* Kept all the same: what follows may be edited to stand in less. */
    litryn_text_build_cut(b, made, contexts, nodes, o->levels.data, o->levels.length);
    o->scope = first ? o->records.length : o->scope;
    o->records.length = o->scope;
    o->cut = made;
    return LITRYN_OK;
}

litryn_result litryn_content_occurrences_taken(litryn_content_occurrences *o, litryn_text_build *b,
                                               size_t depth)
{
    static const size_t none[LITRYN_TEXT_CALLED] = {0};
    size_t called[LITRYN_TEXT_CALLED];
    const litryn_text_nodes *scope = o->scope ? NULL : litryn_text_build_scope(b);
    const litryn_text_place end = litryn_text_build_end(b);
    litryn_text_build_called(b, called);
    litryn_content_calls_taken(&o->calls, called);
    o->marks.length = 0;
    for (size_t k = 0; scope && k < scope->count; ++k)
    {
        const litryn_text_place start = {0};
        litryn_text_cursor at = {0};
        const litryn_content_occurrence x =
            occurrence_of(scope, k, &start, round_of(&at, scope, k, &start), none);
        TRY(litryn_vector_append(&o->records, &x, 1));
    }
    o->scope = scope ? scope->count : o->scope;
    o->records.length = o->scope;
    o->cut = end.base.occurrence;
    o->open.length = o->levels.length = o->found.length = 0;
    for (size_t level = 1; level <= depth; ++level)
    {
        const litryn_text_nodes *nodes = NULL;
        litryn_text_cursor at = {0};
        const litryn_text_node *n = litryn_text_place_opener(&end, level, &nodes, &at.at);
        if (!n)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t k = (size_t)(n - nodes->nodes);
        const litryn_content_occurrence x =
            occurrence_of(nodes, k, &at.at, round_of(&at, nodes, k, &at.at), none);
        if (x.call != SIZE_MAX || x.placed.component != SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* None is cut inside a call. */
        }
        const litryn_text_level is = {.occurrence = x.owner.occurrence, .context = x.context};
        TRY(litryn_vector_append(&o->open, &x, 1));
        TRY(litryn_vector_append(&o->levels, &is, 1));
        const litryn_content_found *found = found_of(nodes, k);
        if (found)
        {
            const open_found own = {.occurrence = is.occurrence, .level = level, .found = *found};
            TRY(litryn_vector_append(&o->found, &own, 1));
        }
    }
    litryn_text_build_cut(b, end.base.occurrence, end.base.context, NULL, o->levels.data,
                          o->levels.length);
    return LITRYN_OK;
}
