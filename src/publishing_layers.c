/* Page-local paint order and its binding to generated body and instance frames. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdlib.h>

/* One resolved page being flattened: `paint` counts its leaves from the back. */
typedef struct flatten
{
    collector *c;
    size_t page, owner;
    bool verify;
    size_t compared, first_layer, layer_count;
    size_t instance, instances; /* This page's parent items. */
    unsigned paint;
    bool non_printing; /* The document layer being flattened is non-printing. */
    /* The layer of an artwork painting on several that this pass paints, else the default
     * marker (litryn_publishing_layer.part). */
    unsigned part;
} flatten;

static litryn_result layer_row(flatten *f, size_t owner, size_t row_node, size_t object,
                               litryn_publishing_layer_kind layer_kind, unsigned depth,
                               unsigned paint)
{
    const litryn_publishing_layer row = {.owner = owner,
                                         .node = row_node,
                                         .object = layer_kind == LITRYN_PUBLISHING_LAYER_REGION ? 0
                                                   : layer_kind == LITRYN_PUBLISHING_LAYER_ITEM
                                                       ? object - f->instance
                                                       : object,
                                         .kind = layer_kind,
                                         .depth = depth,
                                         .paint = paint,
                                         .non_printing = f->non_printing,
                                         .part = f->part};
    if (f->verify)
    {
        const litryn_publishing *m = f->c->model;
        if (f->compared >= f->layer_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_publishing_layer *prior =
            (const litryn_publishing_layer *)m->layers.data + f->first_layer + f->compared++;
        return prior->owner == row.owner && prior->node == row.node &&
                       prior->object == row.object && prior->kind == row.kind &&
                       prior->depth == row.depth && prior->paint == row.paint &&
                       prior->non_printing == row.non_printing && prior->part == row.part
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_flow_charge(&f->c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&f->c->model->layers, &row, 1);
}

/* The text of each use of an artwork holding text written in text whose line stands in `frame` on
 * this page, just after that frame's own row and at its depth: it paints over that frame's text,
 * inside the scopes its parent opens (litryn_publishing_instance.in_text). */
static litryn_result hosted_items(flatten *f, size_t owner, size_t frame, unsigned depth)
{
    litryn_publishing *m = f->c->model;
    const litryn_publishing_instance *rows = m->instances.data;
    for (size_t i = f->instance; i < f->instance + f->instances; ++i)
    {
        if (rows[i].in_text && rows[i].host == frame)
        {
            TRY(layer_row(f, owner, SIZE_MAX, i, LITRYN_PUBLISHING_LAYER_ITEM, depth, f->paint));
            ++f->paint;
        }
    }
    return LITRYN_OK;
}

/* An occurrence's text: its one generated frame, the body text row. */
static litryn_result flatten_text(flatten *f, size_t owner)
{
    litryn_publishing *m = f->c->model;
    const litryn_publishing_page_view page = litryn_publishing_page_at(m, f->page);
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + page.definition->sequence;
    /* The flow's frames are one an occurrence, in order from its first. */
    if (!page.occurrence || page.occurrence > t->occurrences)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t frame = t->first_frame + (page.occurrence - 1);
    TRY(layer_row(f, owner, SIZE_MAX, frame, LITRYN_PUBLISHING_LAYER_REGION, 0, f->paint));
    ++f->paint;
    return hosted_items(f, owner, frame, 0);
}

/* Pre-order is paint order, so one linear pass makes each group contiguous. */
static litryn_result flatten_node(flatten *f, size_t owner, size_t at)
{
    litryn_publishing *m = f->c->model;
    const litryn_publishing_node *row = (const litryn_publishing_node *)m->nodes.data + at;
    switch (row->kind)
    {
        case LITRYN_PUBLISHING_NODE_GROUP:
            return layer_row(f, owner, at, SIZE_MAX, LITRYN_PUBLISHING_LAYER_GROUP, row->depth, 0);
        case LITRYN_PUBLISHING_NODE_TEXT:
            return LITRYN_OK;
        case LITRYN_PUBLISHING_NODE_INSTANCE:
        {
            const litryn_publishing_instance *rows = m->instances.data;
            TRY(layer_row(f, owner, at, row->object, LITRYN_PUBLISHING_LAYER_INSTANCE, row->depth,
                          f->paint));
            ++f->paint;
            const litryn_publishing_node *nodes = m->nodes.data;
            for (size_t i = f->instance; i < f->instance + f->instances; ++i)
            {
                /* In one layer's part, the text of that layer's top-level children only. */
                const size_t text = rows[i].resolved.node;
                const size_t layer =
                    text >= m->nodes.length ? m->default_layer : layer_of(m, nodes[text].layer);
                if (rows[i].placement == row->object &&
                    (f->part == LITRYN_PUBLISHING_LAYER_DEFAULT || layer == f->part))
                {
                    TRY(layer_row(f, owner, SIZE_MAX, i, LITRYN_PUBLISHING_LAYER_ITEM,
                                  row->depth + 1, f->paint));
                    ++f->paint;
                }
            }
            return LITRYN_OK;
        }
        case LITRYN_PUBLISHING_NODE_FRAME:
        {
            TRY(layer_row(f, owner, at, row->object, LITRYN_PUBLISHING_LAYER_FRAME, row->depth,
                          f->paint));
            ++f->paint;
            return hosted_items(f, owner, row->object, row->depth);
        }
        case LITRYN_PUBLISHING_NODE_GRAPHIC:
        {
            litryn_publishing_graphic *rows = m->graphics.data;
            const size_t object = row->object;
            rows[object].paint = f->paint;
            TRY(layer_row(f, owner, at, object, LITRYN_PUBLISHING_LAYER_GRAPHIC, row->depth,
                          f->paint));
            break;
        }
        case LITRYN_PUBLISHING_NODE_IMAGE:
        {
            litryn_publishing_image *rows = m->images.data;
            const size_t object = row->object;
            rows[object].paint = f->paint;
            TRY(layer_row(f, owner, at, object, LITRYN_PUBLISHING_LAYER_IMAGE, row->depth,
                          f->paint));
            break;
        }
    }
    ++f->paint;
    return LITRYN_OK;
}

/* One top-level node's part of a page's paint (litryn_publish_layers): its document layer, the pass
 * that paints it (0 the decorations of the page a page written in a paginate's text takes them
 * from, 1 the page's own decorations, 2 its body or a generated page's text), its owner and the
 * node (SIZE_MAX for the text), and whether it is one layer's part of an artwork painting on
 * several. */
typedef struct paint_part
{
    size_t layer;
    unsigned pass;
    bool split;
    size_t owner, node;
} paint_part;

static int paint_part_order(const void *a, const void *b)
{
    const paint_part *x = a;
    const paint_part *y = b;
    if (x->layer != y->layer)
    {
        return x->layer < y->layer ? -1 : 1;
    }
    if (x->pass != y->pass)
    {
        return x->pass < y->pass ? -1 : 1;
    }
    return x->node < y->node ? -1 : x->node > y->node;
}

/* One owner's top-level nodes for a page, its decorations or the rest, as parts: without
 * document layers one each; with them one in each layer it paints on, a decoration, or a spread's
 * own children, in each its artwork's top-level children are on, any other in its own. */
static litryn_result paint_parts(const litryn_publishing *m, size_t page_index, size_t owner,
                                 bool decorations, unsigned pass, litryn_vector *parts)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_page_view page = litryn_publishing_page_at(m, page_index);
    const litryn_publishing_owner *row = (const litryn_publishing_owner *)m->owners.data + owner;
    const litryn_publishing_placement *placements = m->placements.data;
    const unsigned *listed = m->placement_layers.data;
    for (size_t at = row->first; at < row->end; at = nodes[at].end)
    {
        const litryn_publishing_node *n = nodes + at;
        const bool instance = n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && n->object != SIZE_MAX;
        const bool decoration = instance && !placements[n->object].use && n->depth == 0 &&
                                row->kind != LITRYN_PUBLISHING_OWNER_ARTWORK && !n->id[0];
        if (decoration != decorations ||
            (decoration && (!litryn_publish_decoration_on(n, page.definition, page.occurrence) ||
                            (!pass && n->margin_text))))
        {
            continue;
        }
        paint_part part = {.pass = pass, .owner = owner, .node = at};
        const size_t count = instance ? placements[n->object].layer_count : 0;
        if (!m->document_layers.length || !count)
        {
            part.layer = m->document_layers.length ? layer_of(m, n->layer) : 0;
            TRY(litryn_vector_append(parts, &part, 1));
            continue;
        }
        part.split = count > 1;
        for (size_t k = 0; k < count; ++k)
        {
            part.layer = listed[placements[n->object].first_layer + k];
            TRY(litryn_vector_append(parts, &part, 1));
        }
    }
    return LITRYN_OK;
}

/* A generated page reads the flow's single tree. Decorations depend on
 * the selectors that match, and each placement contributes its own instance
 * rows in order. A use written in the text belongs to this page's body frame. */
static bool same_layers(const litryn_publishing *m, const litryn_publishing_page_view *p,
                        const litryn_publishing_page_view *q)
{
    if (p->definition->owner != q->definition->owner ||
        p->definition->sequence != q->definition->sequence ||
        p->definition->decorated != SIZE_MAX || q->definition->decorated != SIZE_MAX ||
        p->instance_count != q->instance_count)
    {
        return false;
    }
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)m->owners.data + p->definition->owner;
    const litryn_publishing_node *nodes = m->nodes.data;
    for (size_t i = owner->first; i < owner->end; i = nodes[i].end)
    {
        if (litryn_publish_decoration_on(nodes + i, p->definition, p->occurrence) !=
            litryn_publish_decoration_on(nodes + i, q->definition, q->occurrence))
        {
            return false;
        }
    }
    const litryn_publishing_instance *items = m->instances.data;
    const litryn_publishing_sequence *t =
        (const litryn_publishing_sequence *)m->sequences.data + p->definition->sequence;
    for (size_t i = 0; i < p->instance_count; ++i)
    {
        const litryn_publishing_instance *x = items + p->first_instance + i;
        const litryn_publishing_instance *y = items + q->first_instance + i;
        if (x->placement != y->placement || x->resolved.node != y->resolved.node ||
            x->in_text != y->in_text ||
            (x->in_text && (x->host != t->first_frame + (p->occurrence - 1) ||
                            y->host != t->first_frame + (q->occurrence - 1))))
        {
            return false;
        }
    }
    return true;
}

/* Bind a page's rows once, whether newly flattened or shared. */
static void bind_frames(litryn_publishing *m, litryn_publishing_page_view *p)
{
    const litryn_publishing_layer *rows = m->layers.data;
    const litryn_publishing_instance *items = m->instances.data;
    const litryn_publishing_sequence *flows = m->sequences.data;
    litryn_publishing_frame *frames = m->frames.data;
    for (size_t i = 0; i < p->layer_count; ++i)
    {
        const litryn_publishing_layer row =
            litryn_publishing_layer_bind(flows, p, rows[p->first_layer + i]);
        if (row.kind == LITRYN_PUBLISHING_LAYER_REGION)
        {
            p->body_layer = p->first_layer + i + 1;
        }
        else if (row.kind == LITRYN_PUBLISHING_LAYER_FRAME ||
                 row.kind == LITRYN_PUBLISHING_LAYER_ITEM)
        {
            const size_t frame = row.kind == LITRYN_PUBLISHING_LAYER_ITEM
                                     ? items[row.object].frame - m->generated_frame_count
                                     : row.object;
            frames[frame].own_paint = row.paint;
            frames[frame].own_non_printing = row.non_printing;
        }
    }
}

static litryn_result page_layers(collector *c, litryn_vector *parts, size_t p,
                                 litryn_publishing_page_binding *binding, bool repeat)
{
    litryn_publishing *m = c->model;
    const bool *non_printing = m->non_printing.data;
    litryn_publishing_page_view page = litryn_publishing_page_at(m, p);
    flatten f = {.c = c,
                 .page = p,
                 .owner = page.definition->owner,
                 .part = LITRYN_PUBLISHING_LAYER_DEFAULT,
                 .instance = page.first_instance,
                 .instances = page.instance_count};
    bool shared = repeat;
    if (!repeat)
    {
        page.first_layer = m->layers.length;
        if (page.occurrence > 1)
        {
            const size_t prior =
                litryn_publish_occurrence_page(m, page.definition->sequence, page.occurrence - 1);
            const litryn_publishing_page_view previous = litryn_publishing_page_at(m, prior);
            if (same_layers(m, &page, &previous))
            {
                shared = true;
                page.first_layer = previous.first_layer;
                page.layer_count = previous.layer_count;
            }
        }
    }
    f.verify = shared && c->derive && c->derive->verify;
    f.first_layer = page.first_layer;
    f.layer_count = page.layer_count;
    litryn_result r = LITRYN_OK;
    if (!shared || f.verify)
    {
        litryn_vector_clear(parts);
        if (page.definition->decorated != SIZE_MAX)
        {
            r = paint_parts(m, p, page.definition->decorated, true, 0, parts);
        }
        r = r == LITRYN_OK ? paint_parts(m, p, page.definition->owner, true, 1, parts) : r;
        if (r == LITRYN_OK && page.definition->sequence != SIZE_MAX)
        {
            const litryn_publishing_sequence *t =
                (const litryn_publishing_sequence *)m->sequences.data + page.definition->sequence;
            const paint_part text = {.layer =
                                         m->document_layers.length ? layer_of(m, t->text_layer) : 0,
                                     .pass = 2,
                                     .owner = page.definition->owner,
                                     .node = SIZE_MAX};
            r = litryn_vector_append(parts, &text, 1);
        }
        else if (r == LITRYN_OK && page.definition->opening != LITRYN_PUBLISHING_PAGE_BLANK)
        {
            /* The blank page before a spread borrows its first page's owner and paints none of
             * it. */
            r = paint_parts(m, p, page.definition->owner, false, 2, parts);
        }
        if (r == LITRYN_OK && m->document_layers.length && parts->length > 1)
        {
            qsort(parts->data, parts->length, sizeof(paint_part), paint_part_order);
        }
        const paint_part *part = parts->data;
        for (size_t i = 0; r == LITRYN_OK && i < parts->length; ++i)
        {
            f.non_printing = m->document_layers.length && non_printing[part[i].layer];
            if (part[i].node == SIZE_MAX)
            {
                r = flatten_text(&f, part[i].owner);
                continue;
            }
            f.part = part[i].split ? (unsigned)part[i].layer : LITRYN_PUBLISHING_LAYER_DEFAULT;
            const size_t end = ((const litryn_publishing_node *)m->nodes.data)[part[i].node].end;
            for (size_t k = part[i].node; r == LITRYN_OK && k < end; ++k)
            {
                r = flatten_node(&f, part[i].owner, k);
            }
            f.part = LITRYN_PUBLISHING_LAYER_DEFAULT;
        }
    }
    TRY(r);
    if (!shared)
    {
        page.layer_count = m->layers.length - page.first_layer;
    }
    if (f.verify && f.compared != page.layer_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!repeat)
    {
        bind_frames(m, &page);
        binding->first_layer = page.first_layer;
        binding->layer_count = page.layer_count;
        binding->body_layer = page.body_layer;
    }
    return LITRYN_OK;
}

static litryn_result bind_run(collector *c, litryn_vector *parts, litryn_publishing_layer_run *span,
                              size_t period)
{
    litryn_publishing *m = c->model;
    const size_t samples = span->count < period ? span->count : period;
    const size_t check = c->derive && c->derive->verify ? span->count : samples;
    for (size_t n = 0; n < check; ++n)
    {
        litryn_publishing_page_binding *binding = &span->binding[n % samples];
        TRY(page_layers(c, parts, span->first + n, binding, n >= samples));
        if (n < samples)
        {
            const size_t uses = 1 + (span->count - n - 1) / samples;
            if (binding->layer_count > (SIZE_MAX - m->layer_count) / uses)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            m->layer_count += uses * binding->layer_count;
        }
    }
    return LITRYN_OK;
}

/* The first layer run belongs to the page definition. Only a first-page
 * selector or an instance can interrupt its cycle. Append further runs in
 * order so the current and previous bindings are visible to page_layers. */
static litryn_result bind_layers(collector *c, litryn_vector *parts)
{
    litryn_publishing *m = c->model;
    litryn_publishing_page *pages = m->pages.data;
    const litryn_publishing_instance *instances = m->instances.data;
    size_t item = 0;
    for (size_t i = 0; i < m->pages.length; i += pages[i].run.period)
    {
        litryn_publishing_page_run *r = &pages[i].run;
        r->further = m->layer_runs.length;
        for (size_t k = 0; k < r->count;)
        {
            litryn_publishing_layer_run *span = &r->layers;
            if (k)
            {
                const litryn_publishing_layer_run next = {.first = r->first + k,
                                                          .count = r->count - k};
                TRY(litryn_vector_append(&m->layer_runs, &next, 1));
                span = (litryn_publishing_layer_run *)m->layer_runs.data + m->layer_runs.length - 1;
                ++r->further_count;
            }
            const size_t event = item < m->instances.length ? instances[item].page : SIZE_MAX;
            if (event < span->first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            span->count = litryn_publish_page_cycle(m, r, span->first, event);
            const size_t first = item;
            while (item < m->instances.length && instances[item].page == span->first)
            {
                ++item;
            }
            span->binding[0].first_instance = first;
            span->binding[1].first_instance = first;
            span->binding[0].instance_count = item - first;
            TRY(bind_run(c, parts, span, r->period));
            k += span->count;
        }
    }
    return item == m->instances.length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Derive every leaf's paint position from the tree, page by page. Without document layers: its
 * decorations first (on a page written in a paginate's text without its own, the paginate's),
 * then a generated page's text or a page's body in source order. With them, the same, layer by
 * layer from the bottom (LANGUAGE §7): each page's parts sorted by layer, the layers its nodes
 * paint on alone visited, however many the document declares. Nothing else orders paint. */
litryn_result litryn_publish_layers(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_vector parts;
    TRY(litryn_vector_init(&parts, m->allocator, sizeof(paint_part), _Alignof(paint_part)));
    const litryn_result r = bind_layers(c, &parts);
    litryn_vector_destroy(&parts);
    return r;
}
