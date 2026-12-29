#include "authored_reuse_changes.h"
#include "authored_reuse_import.h"
#include "authored_reuse_query.h"
#include "authored_reuse_sequence.h"
#include "authored_reuse_store.h"

#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Splice coordinator. Each entry validates its actual source/transition/
 * donor association, owns one staging result, and publishes exactly once.
 * Helpers may partially mutate staging on failure; the common cleanup consumes
 * it. Original snapshots and the independent flat oracle remain untouched. */

/* What a domain had counted when an operation began. */
typedef struct operation_start
{
    size_t allocations, live, reclaimed, retains, releases;
} operation_start;

static operation_start operation_begin(reuse_domain *domain)
{
    domain->operation_active = true;
    domain->operation_peak_live = domain->live_bytes;
    return (operation_start){.allocations = domain->allocation_calls,
                             .live = domain->live_bytes,
                             .reclaimed = domain->pages_reclaimed,
                             .retains = domain->retain_calls,
                             .releases = domain->ownership_release_calls};
}

static void operation_end(reuse_domain *domain, operation_start from,
                          litryn_authored_reuse_measurement *m)
{
    m->allocations = domain->allocation_calls - from.allocations;
    m->allocated_bytes = domain->live_bytes;
    m->peak_temporary_bytes =
        domain->operation_peak_live > from.live ? domain->operation_peak_live - from.live : 0;
    m->pages_reclaimed = domain->pages_reclaimed - from.reclaimed;
    m->retains = domain->retain_calls - from.retains;
    m->releases = domain->ownership_release_calls - from.releases;
    domain->operation_active = false;
}

static void measure_result(const litryn_authored_reuse_result *reuse,
                           litryn_authored_reuse_measurement *m)
{
    m->source_bytes = reuse->source.length;
    m->live_nodes = reuse->node_count - reuse->node_holes;
    m->live_names = reuse->name_count;
    m->semantic_pages_live = reuse->live_pages;
    m->semantic_page_slots_live = reuse->node_count - reuse->node_holes;
    m->semantic_page_slots_unused =
        reuse->catalog_node_capacity - (reuse->node_count - reuse->node_holes);
}

/* The document and its Content for the source and items a staged result has: a page the import
 * then owns with the others. */
static litryn_result make_header(litryn_authored_reuse_result *reuse, reuse_import *import,
                                 litryn_authored_reuse_measurement *m)
{
    reuse_page *header = NULL;
    litryn_result status = litryn_reuse_import_create_header_page(
        import, reuse, &header, &reuse->content_ref, &reuse->root_ref, m);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_vector_append(&import->pages, &header, 1);
    if (status != LITRYN_OK)
    {
        litryn_reuse_store_page_release(header);
    }
    return status;
}

/* The maps of a first result before they are built: each a list by node, name, group or body. */
typedef struct first_maps
{
    litryn_vector nodes, names, locators, parents, bodies; /* litryn_u64 */
} first_maps;

static litryn_result append_zeros(litryn_vector *values, size_t count)
{
    const litryn_result status = litryn_vector_reserve_exact(values, count);
    if (status == LITRYN_OK && count != 0)
    {
        memset(values->data, 0, count * values->element_size);
        values->length = count;
    }
    return status;
}

static litryn_result first_maps_init(first_maps *maps, const reuse_domain *domain, size_t nodes)
{
    litryn_vector *all[5] = {&maps->nodes, &maps->names, &maps->locators, &maps->parents,
                             &maps->bodies};
    const size_t counts[5] = {nodes, 0, domain->next_group_id, domain->next_group_id,
                              domain->next_body_id};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < 5; ++i)
    {
        status =
            litryn_vector_init(all[i], domain->allocator, sizeof(litryn_u64), alignof(litryn_u64));
        status = status == LITRYN_OK ? append_zeros(all[i], counts[i]) : status;
    }
    return status;
}

static void first_maps_destroy(first_maps *maps)
{
    litryn_vector_destroy(&maps->bodies);
    litryn_vector_destroy(&maps->parents);
    litryn_vector_destroy(&maps->locators);
    litryn_vector_destroy(&maps->names);
    litryn_vector_destroy(&maps->nodes);
}

static litryn_result place_items(first_maps *maps, const reuse_rope *items, litryn_u32 body)
{
    reuse_rope_cursor cursor;
    reuse_rope_item item;
    const litryn_result status = litryn_reuse_sequence_cursor_init(items, 0, &cursor);
    while (status == LITRYN_OK && litryn_reuse_sequence_cursor_next(&cursor, &item) == LITRYN_OK)
    {
        ((litryn_u64 *)maps->locators.data)[item.group] = item.order_key;
        ((litryn_u64 *)maps->parents.data)[item.group] = body;
    }
    return status;
}

/* What an import of a whole document stores as a first result: every node keeps the handle it has
 * in `flat`. */
static litryn_result build_first(reuse_import *import, const litryn_authored_result *flat,
                                 const reuse_root_shape *shape, size_t root_items,
                                 litryn_authored_reuse_result *reuse,
                                 litryn_authored_reuse_measurement *m)
{
    reuse_domain *domain = import->domain;
    first_maps maps = {0};
    litryn_vector items = {0};
    size_t from = 0;
    litryn_result status = first_maps_init(&maps, domain, litryn_authored_result_node_count(flat));
    litryn_u64 *nodes = maps.nodes.data;
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&items, domain->allocator, sizeof(reuse_rope_item),
                                    alignof(reuse_rope_item));
    }
    if (status == LITRYN_OK && root_items >= UINT64_MAX / domain->order_stride)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; status == LITRYN_OK && i < root_items; ++i)
    {
        reuse_rope_item item;
        status = litryn_reuse_import_rope_item(import, i, from, &item);
        if (status == LITRYN_OK)
        {
            item.order_key = (litryn_u64)(i + 1) * domain->order_stride;
            from += item.gap_before + item.extent;
            status = litryn_vector_append(&items, &item, 1);
        }
    }
    if (status == LITRYN_OK)
    {
        status = from > reuse->source.length ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
        reuse->tail_gap = reuse->source.length - from;
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_sequence_build(domain, items.data, items.length, &reuse->root_children, m);
    }
    if (status == LITRYN_OK)
    {
        status = place_items(&maps, reuse->root_children, 0);
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->bodies.length; ++i)
    {
        const reuse_import_body *body = (const reuse_import_body *)import->bodies.data + i;
        ((litryn_u64 *)maps.bodies.data)[body->id] = (litryn_u64)(uintptr_t)body->body;
        status = place_items(&maps, body->body->items, body->id);
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->nodes.length; ++i)
    {
        const reuse_ref name = import_name(import, i);
        nodes[import_node(import, i)->handle.index] = import_ref(import, i);
        status = name == REUSE_REF_NONE ? LITRYN_OK : litryn_vector_append(&maps.names, &name, 1);
    }
    if (status == LITRYN_OK)
    {
        status = make_header(reuse, import, m);
    }
    if (status == LITRYN_OK)
    {
        nodes[shape->content.index] = reuse->content_ref;
        nodes[shape->document.index] = reuse->root_ref;
        reuse->content = shape->content;
        reuse->root = shape->document;
        reuse->node_count = maps.nodes.length;
        reuse->name_count = maps.names.length;
        reuse->issue_count = litryn_authored_result_issue_total(flat);
        reuse->live_pages = import->pages.length;
    }
    for (size_t i = 0; status == LITRYN_OK && i < import->pages.length; ++i)
    {
        const reuse_page *page = ((reuse_page *const *)import->pages.data)[i];
        reuse->catalog_node_capacity += page->node_count;
        reuse->catalog_name_capacity += page->name_count;
    }
    for (size_t i = 0; status == LITRYN_OK && i < maps.nodes.length; ++i)
    {
        status = nodes[i] == 0 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_build_catalog(domain, import->pages.data, import->pages.length,
                                                  nodes, maps.nodes.length, maps.names.data,
                                                  maps.names.length, &reuse->catalog, m);
    }

    const struct
    {
        const litryn_vector *values;
        reuse_pv_kind kind;
        reuse_pv *map;
    } built[5] = {{&maps.nodes, REUSE_PV_VALUES, &reuse->forward_nodes},
                  {&maps.names, REUSE_PV_VALUES, &reuse->forward_names},
                  {&maps.locators, REUSE_PV_VALUES, &reuse->locators},
                  {&maps.parents, REUSE_PV_VALUES, &reuse->parents},
                  {&maps.bodies, REUSE_PV_BODIES, &reuse->bodies}};

    for (size_t i = 0; status == LITRYN_OK && i < 5; ++i)
    {
        status = litryn_reuse_store_pv_build(domain, built[i].values->data, built[i].values->length,
                                             built[i].kind, built[i].map);
    }
    litryn_vector_destroy(&items);
    first_maps_destroy(&maps);
    return status;
}

litryn_result litryn_authored_reuse_initialize(const litryn_authored_result *flat,
                                               litryn_authored_result **out_result,
                                               litryn_authored_reuse_measurement *measurement)
{
    litryn_authored_reuse_measurement unasked;
    litryn_authored_reuse_measurement *m = measurement != NULL ? measurement : &unasked;
    reuse_domain *domain = NULL;
    if (flat == NULL || out_result == NULL || flat->backend != LITRYN_AUTHORED_BACKEND_FLAT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Validate the canonical input before starting owned staging. */
    litryn_result status = litryn_authored_result_check(flat);
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_domain_create(flat->allocator, &domain);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *m = (litryn_authored_reuse_measurement){0};
    const operation_start start = operation_begin(domain);
    reuse_import import = {0};
    reuse_root_shape shape = {0};
    litryn_authored_node_info info;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    litryn_u32 source = 0;
    status = litryn_reuse_import_init(&import, domain, NULL);
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_root_shape(flat, &shape);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_import_source(&import, (reuse_import_source){.result = flat}, &source);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(flat, shape.content, &info);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_lowered(&import, source, shape.content, 0, info.child_count);
    }
    const size_t root_items = import.items.length;
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_finish(&import, m);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_result_allocate(domain, &result, &reuse);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_source(flat, 0, &reuse->source);
    }
    if (status == LITRYN_OK)
    {
        status = build_first(&import, flat, &shape, root_items, reuse, m);
    }
    /* Checked whole before publication. */
    if (status == LITRYN_OK)
    {
        result->root = reuse->root;
        status = litryn_authored_reuse_result_check(result);
    }
    if (status == LITRYN_OK)
    {
        measure_result(reuse, m);
        *out_result = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    litryn_reuse_import_destroy(&import);
    operation_end(domain, start, m);
    litryn_reuse_store_domain_release(domain);
    return status;
}

/* A span as it is replaced: its changes lie in the last source's bytes [low, high], from the end
 * of the child before it to the start of the one after it, and its made children in the bytes
 * those became. */
typedef struct splice_span
{
    size_t first, count, made_first, made;
    size_t low, high;
    size_t before, growth; /* What the spans before it, and it, grow the source by, modular. */
    bool next;             /* A child stands after it. */
    litryn_u32 source;     /* Its lowering in the import, and that one's Content node. */
    litryn_authored_handle content;
    size_t items; /* Where the children are a body's: its first made one in the import. */
} splice_span;

/* An item the edit lies in: item `index` of `body` at byte `base`, made again as item `again` of
 * the import. */
typedef struct splice_level
{
    litryn_u32 body;
    size_t index, base, again;
    reuse_rope_item item;
} splice_level;

/* One splice as it is staged. */
typedef struct reuse_splice
{
    const litryn_authored_result *last;
    const litryn_authored_reuse_result *old;
    const litryn_authored_reuse_edit *edit;
    litryn_authored_reuse_measurement *m;
    size_t children; /* The Content node's, before the edit. */
    litryn_u32 body; /* What holds them; the document's own is body 0. */
    bool held;       /* In that body, spliced there; else in the node, made again with them. */
    bool dropped;    /* That body is left with no item: the node holds none itself. */
    reuse_opening opening;
    litryn_vector spans;  /* splice_span */
    litryn_vector opened; /* reuse_opened_span */
    litryn_vector levels; /* splice_level, from the innermost out. */
    reuse_import import;
    litryn_vector removed; /* reuse_ref: the replaced children's nodes, then those made again. */
    litryn_vector starts;  /* size_t: where in `removed` each replaced child's begin, and end. */
    litryn_vector names;   /* reuse_ref: the names of `removed`. */
    litryn_vector bodies;  /* litryn_u32: the bodies in the replaced children. */
    litryn_vector pairs;   /* reuse_handle_pair: nodes that keep a handle, and names. */
    litryn_vector name_pairs;
    litryn_vector added;
    litryn_vector added_names;
    litryn_edit_map changes; /* The transition, in source bytes. */
    reuse_saying saying;
    bool paired;
} reuse_splice;

static litryn_result splice_init(reuse_splice *s, const litryn_authored_result *last,
                                 const litryn_authored_reuse_edit *edit,
                                 litryn_authored_reuse_measurement *m)
{
    const litryn_allocator allocator = last->reuse->domain->allocator;
    *s = (reuse_splice){.last = last, .old = last->reuse, .edit = edit, .m = m};
    litryn_result status = litryn_reuse_import_init(&s->import, last->reuse->domain, last);
#define INIT_SPLICE(field, type) \
    if (status == LITRYN_OK) \
    status = litryn_vector_init(&s->field, allocator, sizeof(type), alignof(type))
    INIT_SPLICE(spans, splice_span);
    INIT_SPLICE(opened, reuse_opened_span);
    INIT_SPLICE(levels, splice_level);
    INIT_SPLICE(removed, reuse_ref);
    INIT_SPLICE(starts, size_t);
    INIT_SPLICE(names, reuse_ref);
    INIT_SPLICE(bodies, litryn_u32);
    INIT_SPLICE(pairs, reuse_handle_pair);
    INIT_SPLICE(name_pairs, reuse_handle_pair);
    INIT_SPLICE(added, reuse_ref);
    INIT_SPLICE(added_names, reuse_ref);
#undef INIT_SPLICE
    litryn_edit_map_init(&s->changes, allocator);
    for (size_t i = 0; status == LITRYN_OK && i < edit->transition->count; ++i)
    {
        const litryn_text_change *c = &edit->transition->changes[i];
        status = litryn_edit_map_state(&s->changes, LITRYN_EDIT_SOURCE, c->old_start,
                                       c->old_start + c->old_length, c->new_length);
    }
    s->saying.in[0] = s->old;
    s->saying.changes = litryn_edit_map_index(&s->changes, LITRYN_EDIT_SOURCE);
    return status;
}

static void splice_destroy(reuse_splice *s)
{
    litryn_edit_map_destroy(&s->changes);
    litryn_vector_destroy(&s->added_names);
    litryn_vector_destroy(&s->added);
    litryn_vector_destroy(&s->name_pairs);
    litryn_vector_destroy(&s->pairs);
    litryn_vector_destroy(&s->bodies);
    litryn_vector_destroy(&s->names);
    litryn_vector_destroy(&s->starts);
    litryn_vector_destroy(&s->removed);
    litryn_vector_destroy(&s->levels);
    litryn_vector_destroy(&s->opened);
    litryn_vector_destroy(&s->spans);
    litryn_reuse_import_destroy(&s->import);
}

/* A lowering of the source the edit made, whose Content children take a span's place. */
static litryn_result check_lowering(const litryn_authored_result *lowering,
                                    const litryn_authored_reuse_edit *edit)
{
    litryn_authored_source_entry source;
    if (lowering == NULL || lowering->backend != LITRYN_AUTHORED_BACKEND_FLAT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result status = litryn_authored_result_check(lowering);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_authored_result_source(lowering, 0, &source) == LITRYN_OK &&
                   litryn_source_id_equal(source.id, edit->source_id) &&
                   source.length == edit->transition->new_length &&
                   source.revision == edit->transition->new_revision
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Span `k` of the edit: its children among the Content node's, whose bytes between the delimiters
 * are [first_byte, end_byte), with the changes from `change` on its own, and its made children
 * inside its bytes. */
static litryn_result place_span(reuse_splice *s, size_t k, size_t first_byte, size_t end_byte,
                                size_t change)
{
    const litryn_authored_reuse_span *asked = &s->edit->spans[k];
    const litryn_text_transition *transition = s->edit->transition;
    const splice_span *previous = k == 0 ? NULL : (const splice_span *)s->spans.data + k - 1;
    splice_span span = {.first = asked->first,
                        .count = asked->count,
                        .made_first = asked->made_first,
                        .made = asked->made,
                        .low = first_byte,
                        .high = end_byte,
                        .before = previous == NULL ? 0 : previous->before + previous->growth};
    if (asked->first > s->children || asked->count > s->children - asked->first ||
        (previous != NULL && asked->first < previous->first + previous->count) ||
        asked->change_count == 0 || asked->change_first != change ||
        asked->change_count > transition->count - change)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    span.next = asked->first + asked->count < s->children;
    litryn_authored_child_span child;
    litryn_result status = check_lowering(asked->replacement, s->edit);
    if (status == LITRYN_OK && span.first != 0)
    {
        status =
            litryn_authored_reuse_child_span(s->last, s->edit->content, span.first - 1, &child);
        span.low = child.end;
    }
    if (status == LITRYN_OK && span.next)
    {
        status = litryn_authored_reuse_child_span(s->last, s->edit->content,
                                                  span.first + span.count, &child);
        span.high = child.start;
    }
    for (size_t i = 0; status == LITRYN_OK && i < asked->change_count; ++i)
    {
        const litryn_text_change c = transition->changes[change + i];
        status = c.old_start < span.low || c.old_start > span.high ||
                         c.old_length > span.high - c.old_start
                     ? LITRYN_ERROR_INVALID_ARGUMENT
                     : LITRYN_OK;
        span.growth += c.new_length - c.old_length;
    }
    litryn_authored_node_info info;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_root_content(asked->replacement, &span.content);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(asked->replacement, span.content, &info);
    }
    if (status == LITRYN_OK &&
        (span.made_first > info.child_count || span.made > info.child_count - span.made_first))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t from = span.low + span.before;
    for (size_t i = 0; status == LITRYN_OK && i < span.made; ++i)
    {
        status = litryn_authored_reuse_child_span(asked->replacement, span.content,
                                                  span.made_first + i, &child);
        if (status == LITRYN_OK &&
            (child.start < from || child.end > span.high + span.before + span.growth))
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        from = child.end;
    }
    /* What it takes over, by Content node and in order. */
    for (size_t i = 1; status == LITRYN_OK && i < asked->taken_count; ++i)
    {
        const litryn_authored_taken *t = &asked->taken[i];
        status = t[-1].content.index < t->content.index ||
                         (t[-1].content.index == t->content.index && t[-1].at <= t->at)
                     ? LITRYN_OK
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        const reuse_import_source source = {
            .result = asked->replacement, .taken = asked->taken, .taken_count = asked->taken_count};
        status = litryn_reuse_import_source(&s->import, source, &span.source);
    }
    return status == LITRYN_OK ? litryn_vector_append(&s->spans, &span, 1) : status;
}

/* The Content node, what holds its children, and each span among them. */
static litryn_result place_spans(reuse_splice *s)
{
    const litryn_authored_reuse_edit *edit = s->edit;
    const bool own = litryn_authored_handle_equal(edit->content, s->old->content);
    litryn_authored_node_info info;
    litryn_authored_range between = {.start = 0, .count = s->old->source.length};
    litryn_result status = litryn_authored_result_node(s->last, edit->content, &info);
    if (status == LITRYN_OK && info.kind != LITRYN_AUTHORED_CONTENT)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_import_source(&s->import, (reuse_import_source){.result = s->last},
                                            &s->opening.source);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_query_bytes(s->last, edit->content, &s->opening.start, &s->opening.end);
    }
    if (status == LITRYN_OK && !own)
    {
        status = litryn_reuse_query_between(s->last, edit->content, &between);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_body(s->old, edit->content, &s->body);
    }
    s->children = status == LITRYN_OK ? info.child_count : 0;
    size_t change = 0;
    size_t replaced = 0;
    size_t made = 0;
    for (size_t k = 0; status == LITRYN_OK && k < edit->span_count; ++k)
    {
        status = place_span(s, k, between.start, between.start + between.count, change);
        if (status == LITRYN_OK)
        {
            const splice_span *span = (const splice_span *)s->spans.data + k;
            change += edit->spans[k].change_count;
            replaced += span->count;
            made += span->made;
            s->opening.growth = span->before + span->growth;
        }
    }
    if (status == LITRYN_OK && change != edit->transition->count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s->dropped = s->body != 0 && made == 0 && replaced == s->children;
    s->held = own || (s->body != 0 && !s->dropped);
    return status;
}

/* The items the Content node stands in, from its own out to the document's. */
static litryn_result read_levels(reuse_splice *s)
{
    const litryn_authored_reuse_result *old = s->old;
    reuse_view *view;
    reuse_node *node;
    litryn_result status =
        litryn_reuse_query_public_to_node_ref(old, s->edit->content, NULL, &view, &node);
    if (status == LITRYN_OK && node->origins.count == 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u32 group =
        status == LITRYN_OK ? page_origins(view->page)[node->origins.start].group : 0;
    while (status == LITRYN_OK && group != 0)
    {
        splice_level level = {.body = (litryn_u32)pv_get(&old->parents, group)};
        const reuse_rope *items = body_items(old, level.body);
        litryn_u64 key;
        size_t before;
        /* Refuses a body inside itself: no walk outwards then ends. */
        status = litryn_reuse_query_group_base(old, group, &key, &level.item, &level.base);
        if (status == LITRYN_OK)
        {
            ++s->m->validation_summaries_visited;
            status = !litryn_reuse_sequence_local_summary_valid(items)
                         ? LITRYN_ERROR_INVALID_ARGUMENT
                         : litryn_reuse_sequence_find_key(items, key, &level.item, &before,
                                                          &level.index);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&s->levels, &level, 1);
            group = level.body == 0 ? 0 : body_get(old, level.body)->group;
        }
    }
    return status;
}

/* The made items take the groups of those they replace, one for one, so that an item made again
 * and again names no more groups than there are items. */
static litryn_result take_groups(reuse_splice *s, const splice_span *span)
{
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < span->count && i < span->made; ++i)
    {
        reuse_rope_item was;
        status =
            litryn_reuse_sequence_get(body_items(s->old, s->body), span->first + i, &was, NULL);
        if (status == LITRYN_OK)
        {
            ((reuse_import_item *)s->import.items.data)[span->items + i].group = was.group;
        }
    }
    return status;
}

/* What the items of the body the edit lies in give its node: those beside the spans as they were,
 * and the made ones. */
static litryn_u32 given_above(const reuse_splice *s)
{
    const reuse_rope *items = body_items(s->old, s->body);
    const splice_span *spans = s->spans.data;
    litryn_u32 above = 0;
    size_t from = 0;
    for (size_t k = 0; k < s->spans.length; ++k)
    {
        above |= litryn_reuse_sequence_above(items, from, spans[k].first);
        from = spans[k].first + spans[k].count;
        for (size_t i = spans[k].items; i < spans[k].items + spans[k].made; ++i)
        {
            const size_t node = import_item(&s->import, i)->node;
            above |= litryn_authored_flags_above(import_node(&s->import, node)->flags, false);
        }
    }
    return above | litryn_reuse_sequence_above(items, from, SIZE_MAX);
}

/* Everything the edit stores, read and written as pages: the made children, and round them each
 * item of `levels` again, whose nodes round the edit say what stands in them now. */
static litryn_result read_made(reuse_splice *s)
{
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < s->spans.length; ++k)
    {
        splice_span *span = (splice_span *)s->spans.data + k;
        const reuse_opened_span opened = {.first = span->first,
                                          .count = span->count,
                                          .made_first = span->made_first,
                                          .made = span->made,
                                          .before = span->before,
                                          .source = span->source,
                                          .content = span->content};
        span->items = s->import.items.length;
        status = s->held ? litryn_reuse_import_lowered(&s->import, span->source, span->content,
                                                       span->made_first, span->made)
                         : litryn_vector_append(&s->opened, &opened, 1);
        if (status == LITRYN_OK && s->held)
        {
            status = take_groups(s, span);
        }
    }
    s->opening.content = s->edit->content;
    s->opening.spans = s->opened.data;
    s->opening.span_count = s->opened.length;
    litryn_u32 held = status == LITRYN_OK && s->held ? given_above(s) : 0;
    for (size_t i = 0; status == LITRYN_OK && i < s->levels.length; ++i)
    {
        splice_level *level = (splice_level *)s->levels.data + i;
        const reuse_rope *items = body_items(s->old, level->body);
        litryn_authored_handle root;
        status = litryn_reuse_query_ref_to_public(s->old, level->item.child, &root);
        level->again = s->import.items.length;
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_import_again(&s->import, &s->opening, root, level->item.group,
                                               level->base, level->item.extent);
        }
        if (status == LITRYN_OK)
        {
            held = litryn_reuse_import_state(&s->import, held) |
                   litryn_reuse_sequence_above(items, 0, level->index) |
                   litryn_reuse_sequence_above(items, level->index + 1, SIZE_MAX);
        }
    }
    return status == LITRYN_OK ? litryn_reuse_import_finish(&s->import, s->m) : status;
}

/* What the edit takes away: the nodes of the replaced children, in document order, but for those
 * the made ones take over, then those made again round them, each of which keeps its handle and its
 * name's. */
static litryn_result read_removed(reuse_splice *s)
{
    const litryn_vector *taken = &s->import.taken;
    size_t from_removed = 0;
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < s->spans.length; ++k)
    {
        const splice_span *span = (const splice_span *)s->spans.data + k;
        for (size_t i = 0; status == LITRYN_OK && i < span->count; ++i)
        {
            litryn_authored_handle child;
            reuse_ref ref = REUSE_REF_NONE;
            reuse_view *view;
            reuse_node *node;
            status =
                litryn_authored_result_child(s->last, s->edit->content, span->first + i, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_query_public_to_node_ref(s->old, child, &ref, &view, &node);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&s->starts, &s->removed.length, 1);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_reuse_query_collect_subtree(s->old, ref, taken, &s->removed,
                                                            &s->names, &s->bodies);
            }
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&s->starts, &s->removed.length, 1);
    }
    for (size_t i = 0; i < s->bodies.length; ++i)
    {
        size_t count;
        (void)litryn_reuse_query_taken(taken, ((const litryn_u32 *)s->bodies.data)[i], &count);
        from_removed += count;
    }
    if (status == LITRYN_OK && from_removed != taken->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Of what stays where it is. */
    }
    for (size_t i = 0; status == LITRYN_OK && i < s->import.nodes.length; ++i)
    {
        const reuse_import_node *n = import_node(&s->import, i);
        reuse_handle_pair pair = {.made = import_ref(&s->import, i), .handle = n->handle.index};
        reuse_ref ref;
        reuse_view *view;
        reuse_node *node;
        if (!n->kept)
        {
            continue;
        }
        status = litryn_reuse_query_public_to_node_ref(s->old, n->handle, &ref, &view, &node);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&s->removed, &ref, 1);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&s->pairs, &pair, 1);
        }
        const reuse_ref name =
            status == LITRYN_OK ? litryn_reuse_query_name(view, node) : REUSE_REF_NONE;
        if (name != REUSE_REF_NONE)
        {
            pair = (reuse_handle_pair){.made = import_name(&s->import, i),
                                       .handle = view->reverse_names[ref_slot(name)]};
            status = litryn_vector_append(&s->names, &name, 1);
            status = status == LITRYN_OK ? litryn_vector_append(&s->name_pairs, &pair, 1) : status;
        }
    }
    return status;
}

/* The items of spans [first, last], no child between them, replaced in the body that holds them:
 * each gap is from the item made before it. */
static litryn_result splice_items(const reuse_splice *s, const splice_span *first,
                                  const splice_span *last, litryn_authored_reuse_result *reuse)
{
    /* The body's items start where the Content node does, the document's own at byte 0. */
    size_t from = first->first == 0 ? s->opening.start : first->low + first->before;
    litryn_vector items;
    litryn_result status = litryn_vector_init(&items, reuse->domain->allocator,
                                              sizeof(reuse_rope_item), alignof(reuse_rope_item));
    for (size_t i = first->items; status == LITRYN_OK && i < last->items + last->made; ++i)
    {
        reuse_rope_item item;
        status = litryn_reuse_import_rope_item(&s->import, i, from, &item);
        if (status == LITRYN_OK)
        {
            from += item.gap_before + item.extent;
            status = litryn_vector_append(&items, &item, 1);
        }
    }
    const size_t next_gap = last->high + last->before + last->growth - from;
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_splice(reuse, s->body, first->first,
                                           last->first + last->count - first->first, items.data,
                                           items.length, last->next ? &next_gap : NULL, s->m);
    }
    litryn_vector_destroy(&items);
    return status;
}

/* The staged result with everything stored: the made children in their body, from the last spans,
 * so that each finds its place as it was, and each item round them in the place it had. */
static litryn_result stage(reuse_splice *s, litryn_authored_reuse_result *reuse)
{
    litryn_result status = litryn_reuse_import_store(&s->import, reuse, s->m);
    for (size_t past = s->spans.length; status == LITRYN_OK && s->held && past != 0;)
    {
        const splice_span *spans = s->spans.data;
        size_t k = past - 1;
        while (k != 0 && spans[k - 1].first + spans[k - 1].count == spans[k].first)
        {
            --k;
        }
        status = splice_items(s, &spans[k], &spans[past - 1], reuse);
        past = k;
    }
    if (status == LITRYN_OK && s->dropped)
    {
        status = litryn_vector_append(&s->bodies, &s->body, 1);
    }
    for (size_t i = 0; status == LITRYN_OK && i < s->bodies.length; ++i)
    {
        const litryn_u32 body = ((const litryn_u32 *)s->bodies.data)[i];
        size_t count;
        const reuse_taken *taken = litryn_reuse_query_taken(&s->import.taken, body, &count);
        bool stays = false;
        for (size_t k = 0; k < count; ++k)
        {
            stays = stays || taken[k].stays;
        }
        status = stays ? LITRYN_OK : litryn_reuse_store_body_drop(reuse, body, s->m);
    }
    for (size_t i = 0; status == LITRYN_OK && i < s->levels.length; ++i)
    {
        const splice_level *level = (const splice_level *)s->levels.data + i;
        reuse_rope_item item;
        status = litryn_reuse_import_rope_item(&s->import, level->again,
                                               level->base - level->item.gap_before, &item);
        if (status == LITRYN_OK)
        {
            status = litryn_reuse_store_splice(reuse, level->body, level->index, 1, &item, 1, NULL,
                                               s->m);
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* What follows the document's last item stays as it was unless that one is replaced. */
    const splice_span *last = (const splice_span *)s->spans.data + s->spans.length - 1;
    const size_t width = reuse->root_children == NULL ? 0 : reuse->root_children->source_width;
    const size_t tail = s->edit->transition->new_length - width;
    if (width > s->edit->transition->new_length ||
        ((s->levels.length != 0 || last->next) && tail != reuse->tail_gap))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    reuse->tail_gap = tail;
    reuse->source.revision = s->edit->transition->new_revision;
    reuse->source.length = s->edit->transition->new_length;
    status = make_header(reuse, &s->import, s->m);
    return status == LITRYN_OK
               ? litryn_reuse_store_catalog_add_page(
                     reuse, ((reuse_page **)s->import.pages.data)[s->import.pages.length - 1], s->m)
               : status;
}

litryn_result litryn_authored_reuse_share(const litryn_authored_result *result,
                                          litryn_authored_result **out_result)
{
    litryn_authored_reuse_result *reuse = NULL;
    if (result == NULL || result->reuse == NULL || out_result == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_result *shared = NULL;
    const litryn_result status = litryn_reuse_store_clone(result, &shared, &reuse);
    if (status == LITRYN_OK)
    {
        shared->root = result->root;
        *out_result = shared;
    }
    return status;
}

/* A made node in its page, though not yet given a handle; NULL for none. */
static reuse_node *made_node(const litryn_authored_reuse_result *reuse, reuse_ref ref,
                             reuse_view **out_view)
{
    reuse_view *view = catalog_get(reuse, ref_page(ref));
    *out_view = view;
    return view != NULL && ref_slot(ref) < view->page->node_count
               ? &page_nodes(view->page)[ref_slot(ref)]
               : NULL;
}

static bool holds_lua_body(const reuse_view *view, const reuse_node *node)
{
    const reuse_origin *origins = page_origins(view->page) + node->origins.start;
    bool holds = false;
    for (size_t i = 0; !holds && i < node->origins.count; ++i)
    {
        holds = origins[i].role == LITRYN_AUTHORED_ORIGIN_LUA_BODY;
    }
    return holds;
}

/* Node `at` of the import and a removed one of one kind, with as many children, those taken over
 * at the place they had in it, and the same entries. */
static bool same_shape(const reuse_splice *s, const litryn_authored_reuse_result *reuse, size_t at,
                       reuse_ref was)
{
    reuse_view *made_view;
    reuse_view *old_view;
    reuse_node *b;
    const reuse_node *a = made_node(reuse, import_ref(&s->import, at), &made_view);
    size_t runs;
    const reuse_import_run *run = litryn_reuse_import_runs(&s->import, at, &runs);
    size_t taken = 0;
    if (a == NULL || litryn_reuse_query_lookup_node_ref(s->old, was, &old_view, &b) != LITRYN_OK ||
        a->kind != b->kind || a->entries.count != b->entries.count)
    {
        return false;
    }
    bool same = runs == 0 || b->children.start == REUSE_BODY_CHILDREN;
    for (size_t i = 0; same && i < runs; ++i)
    {
        same = run[i].body == b->children.count && run[i].first == run[i].at + taken;
        taken += run[i].count;
    }
    same = same && import_node(&s->import, at)->children + taken ==
                       litryn_reuse_query_child_count(s->old, b);
    for (size_t i = 0; same && i < a->entries.count; ++i)
    {
        same = page_entries(made_view->page)[a->entries.start + i].kind ==
               page_entries(old_view->page)[b->entries.start + i].kind;
    }
    return same;
}

/* Node `at` of the import takes the handle of the removed one it stands for, and where it says
 * the `same` as that one it is that one. */
static litryn_result pair_node(reuse_splice *s, const litryn_authored_reuse_result *reuse,
                               size_t at, reuse_ref was, bool same)
{
    const reuse_ref made = import_ref(&s->import, at);
    litryn_authored_handle handle;
    reuse_view *view;
    reuse_node *node;
    litryn_result status = litryn_reuse_query_ref_to_public(s->old, was, &handle);
    if (status == LITRYN_OK)
    {
        const reuse_handle_pair pair = {.made = made, .handle = handle.index};
        status = litryn_vector_append(&s->pairs, &pair, 1);
    }
    if (status == LITRYN_OK && same)
    {
        status = litryn_reuse_query_lookup_node_ref(s->old, was, &view, &node);
        if (status == LITRYN_OK)
        {
            made_node(reuse, made, &view)->made = node->made;
        }
    }
    return status;
}

/* The made nodes [at, end) of the import and the removed ones [was, was_end), each a subtree in
 * document order. Where every two are of one shape they are one tree (*paired), and each made node
 * stands for the removed one at its place. */
static litryn_result pair_child(reuse_splice *s, const litryn_authored_reuse_result *reuse,
                                size_t at, size_t end, size_t was, size_t was_end, bool *paired)
{
    const reuse_ref *removed = s->removed.data;
    bool shape = end - at == was_end - was;
    for (size_t i = 0; shape && i < end - at; ++i)
    {
        shape = same_shape(s, reuse, at + i, removed[was + i]);
    }
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; shape && status == LITRYN_OK && i < end - at; ++i)
    {
        bool same = false;
        status = litryn_reuse_changes_same(&s->saying, removed[was + i],
                                           import_ref(&s->import, at + i), &same);
        status = status == LITRYN_OK ? pair_node(s, reuse, at + i, removed[was + i], same) : status;
    }
    *paired = shape;
    return status;
}

/* The made nodes [at, end) of the import and the removed ones [was, was_end), in document order, of
 * children that do not stand one for one: a made node that says what a removed one said where the
 * edit left it is that one, whatever holds it now, so a call keeps its handle when the paragraph
 * round it is split or joined. Both are passed once, but for removed nodes that begin at one byte,
 * each in the one before it. */
static litryn_result pair_apart(reuse_splice *s, const litryn_authored_reuse_result *reuse,
                                size_t at, size_t end, size_t was, size_t was_end)
{
    const reuse_ref *removed = s->removed.data;
    litryn_result status = LITRYN_OK;
    for (; status == LITRYN_OK && at < end; ++at)
    {
        const reuse_ref made = import_ref(&s->import, at);
        bool same = false;
        int side = 0;
        for (size_t k = was; !same && side >= 0 && k < was_end; ++k)
        {
            status = litryn_reuse_changes_side(&s->saying, removed[k], made, &side);
            if (status == LITRYN_OK && side == 0 && same_shape(s, reuse, at, removed[k]))
            {
                status = litryn_reuse_changes_same(&s->saying, removed[k], made, &same);
            }
            if (status == LITRYN_OK && same)
            {
                status = pair_node(s, reuse, at, removed[k], true);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            was = same || (side > 0 && k == was) ? k + 1 : was;
        }
    }
    return status;
}

/* The handles of the made children's nodes: in a span that made as many as it replaced, a child in
 * the shape of the one at its place stands for it, and what is between two such children is paired
 * by what it says. */
static litryn_result pair_children(reuse_splice *s, const litryn_authored_reuse_result *reuse)
{
    const size_t *starts = s->starts.data;
    size_t at = 0;
    litryn_result status = LITRYN_OK;
    s->paired = true;
    for (size_t k = 0; status == LITRYN_OK && k < s->spans.length; ++k)
    {
        const splice_span *span = (const splice_span *)s->spans.data + k;
        const bool each = span->made == span->count;
        size_t from = at; /* Behind the last child that stands for one. */
        size_t was = starts[0];
        s->paired = s->paired && each;
        for (size_t i = 0; status == LITRYN_OK && i < span->made; ++i)
        {
            while (import_node(&s->import, at)->kept)
            {
                ++at;
            }
            from = i == 0 ? at : from;
            const size_t end = import_node(&s->import, at)->end;
            bool paired = false;
            if (each)
            {
                status = pair_child(s, reuse, at, end, starts[i], starts[i + 1], &paired);
            }
            if (status == LITRYN_OK && paired)
            {
                status = pair_apart(s, reuse, from, at, was, starts[i]);
                from = end;
                was = starts[i + 1];
            }
            s->paired = s->paired && paired;
            at = end;
        }
        status =
            status == LITRYN_OK ? pair_apart(s, reuse, from, at, was, starts[span->count]) : status;
        starts += span->count;
    }
    return status;
}

/* Lua bodies among the nodes replaced and made: what is made again round them holds its own. */
static litryn_result count_lua_bodies(reuse_splice *s, const litryn_authored_reuse_result *reuse)
{
    const size_t replaced = ((const size_t *)s->starts.data)[s->starts.length - 1];
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < replaced; ++i)
    {
        reuse_view *view;
        reuse_node *node;
        status = litryn_reuse_query_lookup_node_ref(s->old, ((const reuse_ref *)s->removed.data)[i],
                                                    &view, &node);
        s->m->lua_bodies_replaced += status == LITRYN_OK && holds_lua_body(view, node);
    }
    for (size_t i = 0; status == LITRYN_OK && i < s->import.nodes.length; ++i)
    {
        reuse_view *view;
        const reuse_node *node = made_node(reuse, import_ref(&s->import, i), &view);
        status = node == NULL ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
        s->m->lua_bodies_replaced +=
            node != NULL && !import_node(&s->import, i)->kept && holds_lua_body(view, node);
    }
    return status;
}

/* The issues located in `count` nodes, some of them made and not yet given handles. */
static litryn_result count_issues(const litryn_authored_reuse_result *reuse, const reuse_ref *nodes,
                                  size_t count, size_t *out)
{
    *out = 0;
    for (size_t i = 0; i < count; ++i)
    {
        reuse_view *view;
        const reuse_node *node = made_node(reuse, nodes[i], &view);
        if (node == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out += node->issues.count;
    }
    return LITRYN_OK;
}

/* The result's issues: those of the nodes taken away go, those of the nodes made come. */
static litryn_result state_issues(const reuse_splice *s, litryn_authored_reuse_result *reuse)
{
    size_t removed;
    size_t added = 0;
    litryn_result status = count_issues(s->old, s->removed.data, s->removed.length, &removed);
    if (status == LITRYN_OK)
    {
        status = count_issues(reuse, s->added.data, s->added.length, &added);
    }
    if (status == LITRYN_OK && removed > reuse->issue_count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        reuse->issue_count += added - removed;
    }
    return status;
}

/* Handles for everything made, once, after all of it is stored. */
static litryn_result hand_handles(reuse_splice *s, litryn_authored_reuse_result *reuse)
{
    const litryn_authored_reuse_result *old = s->old;
    s->saying.in[1] = reuse;
    litryn_result status = pair_children(s, reuse);
    for (size_t i = 0; status == LITRYN_OK && i < s->import.nodes.length; ++i)
    {
        const reuse_ref ref = import_ref(&s->import, i);
        const reuse_ref name = import_name(&s->import, i);
        status = litryn_vector_append(&s->added, &ref, 1);
        if (status == LITRYN_OK && name != REUSE_REF_NONE)
        {
            status = litryn_vector_append(&s->added_names, &name, 1);
        }
    }
    const reuse_ref shell[2] = {reuse->content_ref, reuse->root_ref};
    const reuse_ref shell_was[2] = {old->content_ref, old->root_ref};
    const reuse_handle_pair shell_pairs[2] = {
        {.made = reuse->content_ref, .handle = old->content.index},
        {.made = reuse->root_ref, .handle = old->root.index}};
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&s->added, shell, 2);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&s->removed, shell_was, 2);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&s->pairs, shell_pairs, 2);
    }
    if (status == LITRYN_OK)
    {
        status = state_issues(s, reuse);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_remap_names(reuse, s->names.data, s->names.length,
                                                s->added_names.data, s->added_names.length,
                                                s->name_pairs.data, s->name_pairs.length, s->m);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_reuse_store_remap_nodes(reuse, s->removed.data, s->removed.length, s->added.data,
                                           s->added.length, s->pairs.data, s->pairs.length, s->m);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_query_ref_to_public(reuse, reuse->content_ref, &reuse->content);
    }
    return status == LITRYN_OK
               ? litryn_reuse_query_ref_to_public(reuse, reuse->root_ref, &reuse->root)
               : status;
}

litryn_result litryn_authored_reuse_splice(const litryn_authored_result *old_result,
                                           const litryn_authored_reuse_edit *edit,
                                           litryn_authored_result **out_result,
                                           litryn_authored_reuse_measurement *measurement)
{
    litryn_authored_reuse_measurement unasked;
    litryn_authored_reuse_measurement *m = measurement != NULL ? measurement : &unasked;
    /* Association before any staged ownership. */
    if (old_result == NULL || old_result->backend != LITRYN_AUTHORED_BACKEND_REUSE_PROOF ||
        old_result->reuse == NULL || edit == NULL || out_result == NULL ||
        edit->transition == NULL || edit->new_source == NULL || edit->spans == NULL ||
        edit->span_count == 0 || !litryn_source_id_is_valid(edit->source_id) ||
        !litryn_source_id_equal(edit->source_id, old_result->reuse->source.id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_reuse_result *old = old_result->reuse;
    const litryn_text_transition *transition = edit->transition;
    if (transition->old_revision != old->source.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_text_transition_validate(transition) != LITRYN_OK ||
        transition->old_length != old->source.length ||
        litryn_source_revision(edit->new_source) != transition->new_revision ||
        litryn_source_length(edit->new_source) != transition->new_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *m = (litryn_authored_reuse_measurement){0};
    const operation_start start = operation_begin(old->domain);
    reuse_splice s;
    litryn_authored_result *result = NULL;
    litryn_authored_reuse_result *reuse = NULL;
    litryn_result status = splice_init(&s, old_result, edit, m);
    if (status == LITRYN_OK)
    {
        ++m->validation_summaries_visited;
        status = litryn_reuse_sequence_local_summary_valid(old->root_children)
                     ? place_spans(&s)
                     : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        status = read_levels(&s);
    }
    if (status == LITRYN_OK)
    {
        status = read_made(&s);
    }
    if (status == LITRYN_OK)
    {
        status = read_removed(&s);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_reuse_store_clone(old_result, &result, &reuse);
    }
    if (status == LITRYN_OK)
    {
        status = stage(&s, reuse);
    }
    if (status == LITRYN_OK)
    {
        status = count_lua_bodies(&s, reuse);
    }
    if (status == LITRYN_OK)
    {
        status = hand_handles(&s, reuse);
    }
    if (status == LITRYN_OK)
    {
        measure_result(reuse, m);
        m->paired = s.paired;
        m->semantic_pages_shared = old->live_pages >= m->catalog_entries_removed
                                       ? old->live_pages - m->catalog_entries_removed
                                       : 0;
        m->validation_records_visited = s.removed.length + s.added.length;
        m->validation_relations_visited = s.starts.length + s.levels.length;
        metric_add(&m->validation_summaries_visited, m->sequence_nodes_created);
        metric_add(&m->validation_summaries_visited, m->mapping_path_nodes_created);
        m->validation_boundaries_visited = 2 * s.spans.length;
        /* The sole external publication; all preceding roots were only staging. */
        result->root = reuse->root;
        *out_result = result;
        result = NULL;
    }
    litryn_authored_result_destroy(result);
    splice_destroy(&s);
    operation_end(old->domain, start, m);
    return status;
}
