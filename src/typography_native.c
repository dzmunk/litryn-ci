/* Native boxes: a box's options read into its paint, lines, edges and parts, paragraph boxes
 * compared and moved, and the gradients, tables and boxes a built typography holds. */
#include "library.h"
#include "litryn/vector.h"
#include "typography_build.h"
#include "typography_internal.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A box's record (`corner:`, `inset:`, `stroke:` by edge) written as the name of a `\\let` record
 * (LANGUAGE §3, any record may be named): that record's expression, read exactly as if written
 * in place, so what it holds is located where the `\\let` writes it. Anything else, a library's
 * record among it (its reader's own bytes are in the library), is `h` as written. */
litryn_result litryn_typography_named_box_record(builder *b, litryn_authored_handle h,
                                                 litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    const char *spelled = "";
    bool fits = false;
    if (n.kind != LITRYN_AUTHORED_SYMBOL || !b->request->publishing)
    {
        return LITRYN_OK;
    }
    TRY(litryn_typography_held_one(b, h, &spelled, &fits));
    litryn_publishing_view view;
    if (!fits || litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                           view.value_count + view.field_count));
    const litryn_publishing_value *v =
        litryn_typography_graph_value(&view, spelled, strlen(spelled));
    if (v && v->kind == LITRYN_PUBLISHING_VALUE_RECORD &&
        litryn_authored_handle_is_valid(v->expression))
    {
        *out = v->expression;
    }
    return LITRYN_OK;
}

/* A record of named parts, each a length, merging by part with what `out` holds: `inset` (top,
 * right, bottom, left) and `corner` (top-left, top-right, bottom-right, bottom-left); one length is
 * every part. An unknown or repeated part is located at its binding. */
litryn_result litryn_typography_box_parts(builder *b, litryn_authored_handle h,
                                          const char *const parts[4], litryn_quantity_length out[4])
{
    TRY(litryn_typography_named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(litryn_typography_box_length(b, h, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    unsigned written = 0;
    for (size_t i = 0; i < n.entry_count && !litryn_typography_box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(litryn_typography_name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(parts[k], key)))
        {
            ++k;
        }
        if (k == 4 || (written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        written |= 1u << k;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        TRY(litryn_typography_box_length(b, value.target, false, &out[k]));
    }
    return LITRYN_OK;
}

/* The default line's paint, black, of a line record writing none (LANGUAGE §5). */
static void default_paint(bool *stroked, litryn_publishing_graphic *g)
{
    *stroked = true;
    litryn_color_builtin("black", NULL, &g->stroke_ink);
}

/* One line of the box: a paint, a line's name or a line record of a box's parts, merging by part
 * with the default line (1pt, black, solid, butt, mitred, centred) into `g`'s stroke, its line and
 * gradient in `parts`. */
litryn_result litryn_typography_box_line(builder *b, litryn_authored_handle h,
                                         litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts)
{
    litryn_publishing_names scope;
    const litryn_quantity_names *names =
        litryn_publishing_names_init(&scope, b->request->publishing, b->request->source,
                                     b->request->source_id, b->request->authored);
    litryn_line_evaluation e;
    TRY(litryn_line_evaluate(b->result->allocator, b->request->source, b->request->source_id,
                             b->request->authored, h, BOX_LINE, names ? &scope.lines : NULL, names,
                             b->budget, &b->result->store->records->stop_lists, &parts->line.line,
                             &e));
    if (e.outcome != LITRYN_LINE_EVALUATED && e.outcome != LITRYN_LINE_NOT_LINE)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.at,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (e.named && (parts->line.line.written & ~(unsigned)BOX_LINE))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    litryn_authored_handle paint = e.outcome == LITRYN_LINE_NOT_LINE ? h : e.values[0];
    bool stroked = false;
    if (e.outcome == LITRYN_LINE_EVALUATED && e.named &&
        (parts->line.line.written & LITRYN_LINE_PAINT))
    {
        stroked = parts->line.line.painted;
        for (size_t i = 0; i < 3; ++i)
        {
            g->stroke_rgb[i] = (parts->line.line.rgb >> (16 - 8 * i)) & 0xffu;
        }
        g->stroke_ink = parts->line.line.ink;
        parts->gradients.stroke = parts->line.line.gradient;
    }
    if (parts->line.line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = parts->line.line.width;
    }
    if (e.outcome == LITRYN_LINE_EVALUATED && !(parts->line.line.written & LITRYN_LINE_PAINT))
    {
        default_paint(&stroked, g);
    }
    if (litryn_authored_handle_is_valid(paint))
    {
        TRY(litryn_typography_box_paint(b, paint, &stroked, g->stroke_rgb, &g->stroke_ink,
                                        &parts->gradients.stroke));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke:` as a record of the box's edges (top, right, bottom, left), each a line: a record whose
 * first part names an edge. Mixing edges with anything else, or an edge written twice, is located
 * at the first entry that departs. *edged false: no edge record. */
static litryn_result box_edges(builder *b, litryn_authored_handle h, litryn_paragraph_box *box,
                               bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    TRY(litryn_typography_named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count && !litryn_typography_box_refused(b); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (litryn_publishing_omits(b->request->publishing, e.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(litryn_authored_result_node(b->request->authored, e.target, &binding));
        char key[16] = {0};
        bool fits = false;
        if (binding.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(litryn_typography_name(b, e.target, key, sizeof(key), &fits));
        }
        size_t k = 0;
        while (k < 4 && (!fits || strcmp(edges[k], key)))
        {
            ++k;
        }
        if (i == 0 && k == 4)
        {
            return LITRYN_OK; /* A line record, or no stroke at all: its reader decides. */
        }
        if (k == 4 || (box->edges.written & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        litryn_publishing_graphic one = {
            .id = "",
            .page_id = "",
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        litryn_publishing_parts parts = {0};
        TRY(litryn_typography_box_line(b, value.target, &one, &parts));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = parts.line.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.gradient = parts.gradients.stroke;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    *edged = !litryn_typography_box_refused(b);
    return LITRYN_OK;
}

/* The graph's value or record field named `name` (`length` bytes), or NULL (LANGUAGE §12). */
const litryn_publishing_value *litryn_typography_graph_value(const litryn_publishing_view *view,
                                                             const char *name, size_t length)
{
    for (size_t i = 0; i < view->value_count + view->field_count; ++i)
    {
        const litryn_publishing_value *v =
            i < view->value_count ? &view->values[i] : &view->fields[i - view->value_count];
        if (strlen(v->id) == length && !memcmp(v->id, name, length))
        {
            return v;
        }
    }
    return NULL;
}

static litryn_result native_paint(builder *b, const native_option *o, const char *key,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient);
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged);

/* Property k of a box as its owner reads it: a library's style's value in the library's own view
 * (its source, authored result and graph, so its own names), the request swapped while it is read
 * (box_enter) and restored after (box_leave), which locates a refusal at the document's node
 * naming the style, since the value's bytes are the library's. */
typedef struct box_scope
{
    const litryn_typography_request *saved;
    litryn_typography_request swapped;
    const litryn_publishing *library; /* Null for the document's own value. */
    litryn_authored_handle at;
} box_scope;

static void box_enter(builder *b, const litryn_typography_box_layer *layer, box_scope *scope)
{
    scope->saved = b->request;
    scope->library = NULL;
    if (!layer->library)
    {
        return;
    }
    const litryn_library_view view = litryn_library_module_view(layer->module);
    scope->swapped = *b->request;
    scope->swapped.source = view.source;
    scope->swapped.source_id = view.source_id;
    scope->swapped.authored = view.authored;
    scope->swapped.publishing = view.graph;
    scope->library = view.graph;
    scope->at = layer->at;
    b->request = &scope->swapped;
}

/* The shape's value of box property k, the top of what its box merges. */
static litryn_typography_box_layer box_top(const shape *s, unsigned k)
{
    return (litryn_typography_box_layer){.value = s->box[k],
                                         .at = s->box_at[k],
                                         .module = s->box_module[k],
                                         .library = (s->box_library & (1u << k)) != 0,
                                         .next = s->under[k]};
}

/* The values under the shape's of box property k, farthest first, into the builder's box_order:
 * their rows in box_layers, `*count` of them. */
static litryn_result box_under(builder *b, const shape *s, unsigned k, size_t *count)
{
    litryn_vector_clear(&b->box_order);
    const litryn_typography_box_layer *rows = b->box_layers.data;
    for (size_t row = s->under[k]; row; row = rows[row - 1].next)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_vector_append(&b->box_order, &row, 1));
    }
    *count = b->box_order.length;
    return LITRYN_OK;
}

/* A spot ink read in the library's graph is the document's ink of the same name, which its \use
 * brought in. */
static litryn_result box_spot(builder *b, const box_scope *scope, litryn_ink *ink)
{
    litryn_publishing_view library;
    litryn_publishing_view document;
    if (ink->space != LITRYN_INK_SPOT)
    {
        return LITRYN_OK;
    }
    if (litryn_publishing_get(scope->library, &library) != LITRYN_OK ||
        litryn_publishing_get(b->request->publishing, &document) != LITRYN_OK ||
        ink->spot >= library.spot_count)
    {
        return structure_error(b, scope->at);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, document.spot_count));
    for (size_t i = 0; i < document.spot_count; ++i)
    {
        if (!strcmp(document.spots[i].name, library.spots[ink->spot].name))
        {
            ink->spot = (litryn_u32)i;
            return LITRYN_OK;
        }
    }
    return structure_error(b, scope->at);
}

/* A gradient read in the library's names, held in the store's lists, each spot stop's ink the
 * document's (box_spot). */
static litryn_result box_gradient_spots(builder *b, const box_scope *scope, litryn_gradient *g)
{
    if (!g->count)
    {
        return LITRYN_OK;
    }
    litryn_vector stops;
    TRY(litryn_typography_copy_stops(b, &b->result->store->records->stop_lists, g, &stops));
    litryn_gradient_stop *stop = stops.data;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < stops.length && !litryn_typography_box_refused(b);
         ++i)
    {
        status = box_spot(b, scope, &stop[i].ink);
    }
    return litryn_typography_hold_stops(b, &stops, g, status);
}

/* Restores the document's request after property `k`'s `read`; a library's paint (`fill` its fill,
 * `stroke` its stroke, edges and lines) printing as the document's inks. */
static litryn_result box_leave(builder *b, box_scope *scope, unsigned k, litryn_paragraph_box *out,
                               litryn_result read)
{
    b->request = scope->saved;
    if (read != LITRYN_OK || !scope->library)
    {
        return read;
    }
    if (litryn_typography_box_refused(b))
    {
        b->resolution.subject = scope->at;
        return LITRYN_OK;
    }
    litryn_publishing_graphic *g = &out->paint;
    litryn_publishing_parts *parts = &out->parts;
    if (k == LITRYN_PUBLISHING_BOX_FILL)
    {
        TRY(box_spot(b, scope, &g->ink));
        TRY(box_gradient_spots(b, scope, &parts->gradients.fill));
    }
    else if (k == LITRYN_PUBLISHING_BOX_STROKE)
    {
        TRY(box_spot(b, scope, &g->stroke_ink));
        TRY(box_gradient_spots(b, scope, &parts->gradients.stroke));
        TRY(box_spot(b, scope, &parts->line.line.ink));
        TRY(box_gradient_spots(b, scope, &parts->line.line.gradient));
        for (size_t e = 0; out->edged && e < 4; ++e)
        {
            TRY(box_spot(b, scope, &out->edges.edge[e].line.ink));
            TRY(box_gradient_spots(b, scope, &out->edges.edge[e].line.gradient));
        }
    }
    return LITRYN_OK;
}

static litryn_result box_width(builder *b, litryn_authored_handle h, litryn_paragraph_box *out);

/* Edge k's line where a built-in look draws one: `width` in inches, black, the default line. */
static void look_edge(litryn_paragraph_box *box, unsigned k, litryn_quantity_rational width)
{
    litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
    edge->line.painted = true;
    litryn_color_builtin("black", &edge->line.rgb, &edge->line.ink);
    edge->line.width = (litryn_quantity_length){.absolute = width, .em = {0, 1, false}};
    box->edges.written |= (unsigned char)(1u << k);
    box->paint.paints |= LITRYN_PUBLISHING_STROKED;
    box->edged = true;
}

/* The edges a built-in look draws that nothing written names: all of them without a stroke, those
 * an edge record leaves out. A line for the whole box names every edge. */
static void look_edges(litryn_paragraph_box *box, litryn_typography_box_look look, bool written)
{
    const bool table = look == LITRYN_TYPOGRAPHY_BOX_TABLE;
    if ((!table && look != LITRYN_TYPOGRAPHY_BOX_HEADER) || (written && !box->edged))
    {
        return;
    }
    for (unsigned k = table ? 0 : 2; k < 4; k += 2)
    {
        if (!(box->edges.written & (1u << k)))
        {
            look_edge(box, k, (litryn_quantity_rational){1, table ? 72 : 144, false});
        }
    }
}

/* A box with nothing written: no paint, the default line's width, no edges, no inset. */
static void box_blank(litryn_paragraph_box *box)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    *box = (litryn_paragraph_box){
        .paint = {.id = "",
                  .page_id = "",
                  .page = SIZE_MAX,
                  .sequence = SIZE_MAX,
                  .shape = SIZE_MAX,
                  .kind = LITRYN_PUBLISHING_RECTANGLE,
                  .lengths = {zero,
                              zero,
                              zero,
                              zero,
                              {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}},
        .parts = {.corner = {.corner = {.radius = {zero, zero, zero, zero}}}},
        .inset = {zero, zero, zero, zero},
        .width = zero};
}

/* One value of `stroke:` as read into `box`, a layer of the stroke's merge. */
static void stroke_layer(const litryn_paragraph_box *box, litryn_publishing_stroke_layer *out)
{
    *out = (litryn_publishing_stroke_layer){.edged = box->edged, .edges = box->edges};
    if (box->edged)
    {
        return;
    }
    litryn_line_value *line = &out->line.line;
    *line = box->parts.line.line;
    line->painted = (box->paint.paints & LITRYN_PUBLISHING_STROKED) != 0;
    line->rgb = (litryn_u32)(box->paint.stroke_rgb[0] << 16 | box->paint.stroke_rgb[1] << 8 |
                             box->paint.stroke_rgb[2]);
    line->ink = box->paint.stroke_ink;
    line->gradient = box->parts.gradients.stroke;
    line->width = box->paint.lengths[4];
}

/* Value `layer` of `stroke:` (the element's own native option when `own`), read alone into a
 * blank box, a library's printing as the document's inks. */
static litryn_result stroke_read(builder *b, const litryn_typography_box_layer *layer,
                                 const native_box *own, litryn_paragraph_box *box)
{
    box_blank(box);
    if (own)
    {
        const char *key = own->keys[LITRYN_PUBLISHING_BOX_STROKE];
        TRY(native_edges(b, own->option, key, box, &box->edged));
        if (!box->edged && !litryn_typography_box_refused(b))
        {
            TRY(litryn_typography_native_line(b, own->option, key, &box->paint, &box->parts));
        }
        return LITRYN_OK;
    }
    box_scope scope;
    box_enter(b, layer, &scope);
    litryn_result read = box_edges(b, layer->value, box, &box->edged);
    if (read == LITRYN_OK && !box->edged && !litryn_typography_box_refused(b))
    {
        read = litryn_typography_box_line(b, layer->value, &box->paint, &box->parts);
    }
    return box_leave(b, &scope, LITRYN_PUBLISHING_BOX_STROKE, box, read);
}

/* `stroke:` of the shape's box: each value from the farthest style's to the element's own, written
 * out and merged by name with the one under it (LANGUAGE "Records and lines"), into `out`. */
static litryn_result box_stroke(builder *b, const shape *s, const native_box *own,
                                litryn_paragraph_box *out)
{
    const unsigned bit = 1u << LITRYN_PUBLISHING_BOX_STROKE;
    size_t count = 0;
    if (s->box_set & bit)
    {
        TRY(box_under(b, s, LITRYN_PUBLISHING_BOX_STROKE, &count));
    }
    const bool mine = own && (own->set & bit);
    const size_t layers = count + ((s->box_set & bit) != 0) + mine;
    litryn_publishing_stroke_layer merged = {0};
    for (size_t i = 0; i < layers && !litryn_typography_box_refused(b); ++i)
    {
        litryn_typography_box_layer layer;
        if (i < count)
        {
            const size_t row = ((const size_t *)b->box_order.data)[count - 1 - i];
            layer = ((const litryn_typography_box_layer *)b->box_layers.data)[row - 1];
        }
        else
        {
            layer = box_top(s, LITRYN_PUBLISHING_BOX_STROKE);
        }
        litryn_paragraph_box box;
        TRY(stroke_read(b, &layer, mine && i + 1 == layers ? own : NULL, &box));
        litryn_publishing_stroke_layer read;
        stroke_layer(&box, &read);
        if (i == 0)
        {
            merged = read; /* The farthest, over the default line. */
        }
        else
        {
            litryn_publishing_stroke_over(&merged, &read);
        }
    }
    if (litryn_typography_box_refused(b))
    {
        return LITRYN_OK;
    }
    out->edged = merged.edged;
    if (merged.edged)
    {
        out->edges = merged.edges;
        for (size_t k = 0; k < 4; ++k)
        {
            const bool drawn =
                (merged.edges.written & (1u << k)) && merged.edges.edge[k].line.painted;
            out->paint.paints |= drawn ? LITRYN_PUBLISHING_STROKED : 0u;
        }
        return LITRYN_OK;
    }
    const litryn_line_value *line = &merged.line.line;
    out->parts.line.line = *line;
    for (size_t i = 0; i < 3; ++i)
    {
        out->paint.stroke_rgb[i] = (line->rgb >> (16 - 8 * i)) & 0xffu;
    }
    out->paint.stroke_ink = line->ink;
    out->parts.gradients.stroke = line->gradient;
    out->paint.lengths[4] = line->width;
    out->paint.paints |= line->painted ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `corner:` or `inset:` of the shape's box, by part (`parts`): each value from the farthest
 * style's to the element's own merging by name with the ones under it, into `into`. */
static litryn_result box_sides(builder *b, const shape *s, const native_box *own, unsigned k,
                               const char *const parts[4], litryn_quantity_length into[4],
                               litryn_paragraph_box *out)
{
    size_t count = 0;
    if (s->box_set & (1u << k))
    {
        TRY(box_under(b, s, k, &count));
    }
    for (size_t i = 0; i <= count && (s->box_set & (1u << k)); ++i)
    {
        const litryn_typography_box_layer layer =
            i < count
                ? ((const litryn_typography_box_layer *)
                       b->box_layers.data)[((const size_t *)b->box_order.data)[count - 1 - i] - 1]
                : box_top(s, k);
        box_scope scope;
        box_enter(b, &layer, &scope);
        const litryn_result read = litryn_typography_box_parts(b, layer.value, parts, into);
        TRY(box_leave(b, &scope, k, out, read));
        if (litryn_typography_box_refused(b))
        {
            return LITRYN_OK;
        }
    }
    if (own && (own->set & (1u << k)))
    {
        TRY(litryn_typography_native_parts(b, own->option, own->keys[k], parts, into));
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_box_read(builder *b, const shape *s, const native_box *own,
                                         litryn_typography_box_look look,
                                         const litryn_quantity_length inset[4],
                                         litryn_paragraph_box *out)
{
    static const char *const corners[4] = {"top-left", "top-right", "bottom-right", "bottom-left"};
    static const char *const sides[4] = {"top", "right", "bottom", "left"};
    box_blank(out);
    if (inset)
    {
        memcpy(out->inset, inset, sizeof(out->inset));
    }
    const litryn_authored_handle *v = s->box;
    const unsigned mine = own ? own->set : 0;
    const unsigned set = s->box_set | mine;
    if (set & (1u << LITRYN_PUBLISHING_BOX_FILL))
    {
        bool painted;
        if (mine & (1u << LITRYN_PUBLISHING_BOX_FILL))
        {
            TRY(native_paint(b, own->option, own->keys[LITRYN_PUBLISHING_BOX_FILL], &painted,
                             out->paint.rgb, &out->paint.ink, &out->parts.gradients.fill));
        }
        else
        {
            box_scope scope;
            const litryn_typography_box_layer top = box_top(s, LITRYN_PUBLISHING_BOX_FILL);
            box_enter(b, &top, &scope);
            const litryn_result read = litryn_typography_box_paint(
                b, v[LITRYN_PUBLISHING_BOX_FILL], &painted, out->paint.rgb, &out->paint.ink,
                &out->parts.gradients.fill);
            TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_FILL, out, read));
        }
        out->paint.paints |= painted ? LITRYN_PUBLISHING_FILLED : 0u;
    }
    if (!litryn_typography_box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_STROKE)))
    {
        TRY(box_stroke(b, s, own, out));
    }
    if (!litryn_typography_box_refused(b))
    {
        look_edges(out, look, (set & (1u << LITRYN_PUBLISHING_BOX_STROKE)) != 0);
    }
    if (!litryn_typography_box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_CORNER)))
    {
        out->parts.corner.corner.form = 1;
        TRY(box_sides(b, s, own, LITRYN_PUBLISHING_BOX_CORNER, corners,
                      out->parts.corner.corner.radius, out));
    }
    for (unsigned k = 0; look == LITRYN_TYPOGRAPHY_BOX_PARAGRAPH && k < 4; ++k)
    {
        /* A paragraph's box stands 4pt off its text where it paints: at every edge of a fill, at
         * each edge a stroke draws (LANGUAGE "Built-in looks"). */
        const bool drawn = out->edged
                               ? (out->edges.written & (1u << k)) && out->edges.edge[k].line.painted
                               : (out->paint.paints & LITRYN_PUBLISHING_STROKED) != 0;
        if (drawn || (out->paint.paints & LITRYN_PUBLISHING_FILLED))
        {
            out->inset[k].absolute = (litryn_quantity_rational){1, 18, false};
        }
    }
    if (!litryn_typography_box_refused(b) && (set & (1u << LITRYN_PUBLISHING_BOX_INSET)))
    {
        TRY(box_sides(b, s, own, LITRYN_PUBLISHING_BOX_INSET, sides, out->inset, out));
    }
    if (!litryn_typography_box_refused(b) && (s->box_set & (1u << LITRYN_PUBLISHING_BOX_WIDTH)))
    {
        box_scope scope;
        const litryn_typography_box_layer top = box_top(s, LITRYN_PUBLISHING_BOX_WIDTH);
        box_enter(b, &top, &scope);
        const litryn_result read = box_width(b, v[LITRYN_PUBLISHING_BOX_WIDTH], out);
        TRY(box_leave(b, &scope, LITRYN_PUBLISHING_BOX_WIDTH, out, read));
    }
    return LITRYN_OK;
}

/* `box-width`: `column`, `text` or a length, or a shared value's name holding one. */
static litryn_result box_width(builder *b, litryn_authored_handle h, litryn_paragraph_box *out)
{
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    char word[8] = {0};
    bool fits = false;
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_typography_name(b, h, word, sizeof(word), &fits));
    }
    if (fits && (!strcmp(word, "text") || !strcmp(word, "column")))
    {
        out->width_kind = !strcmp(word, "text") ? 1 : 0;
    }
    else
    {
        /* A length, or a shared value's name holding one; any other word is out of range. */
        litryn_quantity_evaluation e;
        TRY(litryn_typography_evaluate_named(b, h, &e));
        if (n.kind == LITRYN_AUTHORED_SYMBOL && e.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, h,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->width_kind = 2;
        TRY(litryn_typography_box_length(b, h, true, &out->width));
    }
    return LITRYN_OK;
}

/* A footnote area's box (LANGUAGE "Notes"): the rule its text owner's `footnote-rule:` draws
 * along its top, `length` long from the area's start (the column's measure with `column`), `gap`
 * above the first note; none with `footnote-rule: none`. */
void litryn_typography_note_rule(const litryn_publishing_note_area *area, litryn_paragraph_box *box)
{
    if (area->unruled)
    {
        return;
    }
    litryn_publishing_stroke_edge *top = &box->edges.edge[0];
    top->line.written = LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH;
    top->line.painted = true;
    top->line.rgb = area->rgb;
    top->line.ink = area->ink;
    top->line.width = area->width;
    box->edged = true;
    box->edges.written = 1u;
    box->paint.paints |= LITRYN_PUBLISHING_STROKED;
    box->width_kind = area->column ? 0 : 2;
    box->width = area->column ? box->width : area->length;
    box->inset[0] = area->gap;
}

bool litryn_typography_native_find(const native_option *o, const char *key,
                                   litryn_content_setting *out)
{
    return litryn_content_setting_find(o->value, o->node, key, out);
}

/* How many settings sit below `key` (`key.…`), and whether `key` itself is one. */
litryn_result litryn_typography_native_below(builder *b, const native_option *o, const char *key,
                                             size_t *below, bool *whole)
{
    litryn_content_node info;
    TRY(litryn_content_inspect(o->value, o->node, &info));
    const size_t length = strlen(key);
    *below = 0;
    *whole = false;
    for (size_t i = 0; i < info.setting_count; ++i)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_content_setting s;
        TRY(litryn_content_setting_at(o->value, o->node, i, &s));
        if (!strncmp(s.key, key, length))
        {
            *whole |= s.key[length] == 0;
            *below += s.key[length] == '.';
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_native_refuse(builder *b, litryn_typography_outcome outcome)
{
    return refuse(b, outcome, litryn_authored_handle_null(), LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
}

bool litryn_typography_native_word(const litryn_content_setting *s, const char *word)
{
    return s->kind == LITRYN_CONTENT_SETTING_SYMBOL && s->text_length == strlen(word) &&
           !memcmp(s->text, word, s->text_length);
}

/* The word a setting names among `words` (NULL-terminated): its index; another word, or no
 * word, is out of range. */
litryn_result litryn_typography_native_choice(builder *b, const litryn_content_setting *s,
                                              const char *const *words, unsigned char *out)
{
    for (unsigned char k = 0; words[k]; ++k)
    {
        if (litryn_typography_native_word(s, words[k]))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    return litryn_typography_native_refuse(b, s->kind == LITRYN_CONTENT_SETTING_SYMBOL
                                                  ? LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE
                                                  : LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
}

/* A length as litryn_typography_box_length reads one: absolute, zero or more (positive when
 * `positive`). */
litryn_result litryn_typography_native_length(builder *b, const litryn_content_setting *s,
                                              bool positive, litryn_quantity_length *out)
{
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_LENGTH)
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    const litryn_quantity_length l = s->quantity.as.length;
    if (l.absolute.negative || l.em.numerator || (positive && !l.absolute.numerator))
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = l;
    return LITRYN_OK;
}

/* A whole number from 0 to `limit`, as litryn_typography_table_integer reads one. */
litryn_result litryn_typography_native_integer(builder *b, const litryn_content_setting *s,
                                               unsigned limit, unsigned *out)
{
    const litryn_quantity_rational r = s->quantity.as.scalar;
    if (s->kind != LITRYN_CONTENT_SETTING_QUANTITY || s->quantity.kind != LITRYN_QUANTITY_SCALAR ||
        r.negative || r.denominator != 1 || r.numerator > limit)
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *out = (unsigned)r.numerator;
    return LITRYN_OK;
}

/* A paint, as litryn_typography_box_paint reads one: an `(r:, g:, b:)` colour, or by name `none`
 * (*painted false), a built-in colour, or the document's `\\let` colour or gradient of that name.
 */
static litryn_result native_paint(builder *b, const native_option *o, const char *key,
                                  bool *painted, unsigned rgb[3], litryn_ink *ink,
                                  litryn_gradient *gradient)
{
    litryn_content_setting s;
    if (litryn_typography_native_find(o, key, &s) && s.kind == LITRYN_CONTENT_SETTING_COLOR)
    {
        /* As a source record reads: its channels the preview, printed as RGB. */
        *painted = true;
        for (size_t i = 0; i < 3; ++i)
        {
            rgb[i] = (s.color >> (16 - 8 * i)) & 0xffu;
        }
        *ink = (litryn_ink){0};
        return LITRYN_OK;
    }
    if (!litryn_typography_native_find(o, key, &s) || s.kind != LITRYN_CONTENT_SETTING_SYMBOL)
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
    }
    *painted = !litryn_typography_native_word(&s, "none");
    if (!*painted)
    {
        return LITRYN_OK;
    }
    const char *name = "";
    TRY(litryn_held_text_hold(&b->names, s.text, s.text_length, &name));
    litryn_u32 color = 0;
    litryn_ink printed = {0};
    litryn_publishing_view paper_view;
    if (!strcmp(name, "paper") && b->request->publishing &&
        litryn_publishing_get(b->request->publishing, &paper_view) == LITRYN_OK &&
        paper_view.paper_set)
    {
        /* The document's paper colour (LANGUAGE §5), printed as no ink. */
        (void)litryn_color_builtin(name, &color, &printed);
        color = paper_view.paper_rgb;
    }
    else if (!litryn_color_builtin(name, &color, &printed))
    {
        litryn_publishing_view view;
        if (!b->request->publishing ||
            litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                               view.value_count + view.field_count));
        const litryn_publishing_value *v = litryn_typography_graph_value(&view, name, strlen(name));
        if (!v)
        {
            if (!litryn_color_release(name, &color, &printed))
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
        }
        else if (v->kind == LITRYN_PUBLISHING_VALUE_GRADIENT)
        {
            /* The graph's gradient, held in the store's lists. */
            *gradient = v->gradient;
            TRY(litryn_stop_table_translate_gradient(&b->result->store->records->stop_lists,
                                                     view.stops, gradient->stops,
                                                     &gradient->stops));
            litryn_typography_first_stop(view.stops, &v->gradient, &color, &printed);
        }
        else if (v->kind == LITRYN_PUBLISHING_VALUE_COLOR)
        {
            color = v->rgb;
            printed = v->ink;
        }
        else
        {
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR);
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (color >> (16 - 8 * i)) & 0xffu;
    }
    *ink = printed;
    return LITRYN_OK;
}

/* A line's dash at `key.dash.1`, `key.dash.2`… up to the first missing, at most `below` of them,
 * or one length at `key.dash`, each counted in *read, held in the store's lists. */
static litryn_result native_dash(builder *b, const native_option *o, const char *key, size_t below,
                                 size_t *read, litryn_line_value *line)
{
    litryn_vector dash;
    TRY(litryn_vector_init(&dash, b->result->allocator, sizeof(litryn_quantity_length),
                           _Alignof(litryn_quantity_length)));
    litryn_result status = LITRYN_OK;
    char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 32];
    litryn_content_setting s;
    for (size_t k = 0; status == LITRYN_OK && k < below; ++k)
    {
        (void)snprintf(path, sizeof(path), "%s.dash.%zu", key, k + 1);
        if (!litryn_typography_native_find(o, path, &s))
        {
            (void)snprintf(path, sizeof(path), "%s.dash", key);
            if (k || !litryn_typography_native_find(o, path, &s))
            {
                break;
            }
        }
        litryn_quantity_length length;
        status = litryn_typography_native_length(b, &s, true, &length);
        status = status == LITRYN_OK ? litryn_vector_append(&dash, &length, 1) : status;
    }
    if (status == LITRYN_OK && dash.length)
    {
        status = litryn_stop_table_intern_dash(&b->result->store->records->stop_lists, dash.data,
                                               dash.length, &line->dash);
    }
    if (status == LITRYN_OK && dash.length)
    {
        *read += dash.length;
        line->dash_count = dash.length;
        line->written |= LITRYN_LINE_DASH;
    }
    litryn_vector_destroy(&dash);
    return status;
}

/* One line, as litryn_typography_box_line reads one: `none`, a paint's name, a `\\let` line's name
 * standing for the whole line, or a line record's parts at `key.paint`, `key.width`, `key.dash.1`…,
 * `key.cap`, `key.join` and `key.align`, merging by part with the default line in `g` and `parts`.
 */
litryn_result litryn_typography_native_line(builder *b, const native_option *o, const char *key,
                                            litryn_publishing_graphic *g,
                                            litryn_publishing_parts *parts)
{
    size_t below = 0;
    bool whole = false;
    TRY(litryn_typography_native_below(b, o, key, &below, &whole));
    if (whole == (below != 0))
    {
        /* A line is its name or its parts, never both. */
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    parts->line.line = (litryn_line_value){0};
    char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
    bool paint = false, stroked = false;
    litryn_content_setting s;
    if (whole)
    {
        TRY(litryn_typography_native_find(o, key, &s) ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_publishing_view view;
        const litryn_publishing_value *v = NULL;
        if (s.kind == LITRYN_CONTENT_SETTING_SYMBOL && b->request->publishing &&
            litryn_publishing_get(b->request->publishing, &view) == LITRYN_OK)
        {
            TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS,
                                   view.value_count + view.field_count));
            v = litryn_typography_graph_value(&view, (const char *)s.text, s.text_length);
            v = v && v->kind == LITRYN_PUBLISHING_VALUE_LINE ? v : NULL;
        }
        if (v)
        {
            parts->line.line = v->line;
            if (parts->line.line.written & ~(unsigned)BOX_LINE)
            {
                return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
            }
            if (parts->line.line.written & LITRYN_LINE_PAINT)
            {
                stroked = parts->line.line.painted;
                for (size_t i = 0; i < 3; ++i)
                {
                    g->stroke_rgb[i] = (parts->line.line.rgb >> (16 - 8 * i)) & 0xffu;
                }
                g->stroke_ink = parts->line.line.ink;
                parts->gradients.stroke = parts->line.line.gradient;
            }
        }
        else
        {
            paint = true;
            (void)snprintf(path, sizeof(path), "%s", key);
        }
    }
    else
    {
        static const char *const caps[] = {"butt", "round", "square", NULL};
        static const char *const joins[] = {"miter", "round", "bevel", NULL};
        static const char *const aligns[] = {"center", "inside", "outside", NULL};
        static const char *const words[] = {"cap", "join", "position"};
        unsigned char *into[] = {&parts->line.line.cap, &parts->line.line.join,
                                 &parts->line.line.align};
        const char *const *choices[] = {caps, joins, aligns};
        static const unsigned bits[] = {LITRYN_LINE_CAP, LITRYN_LINE_JOIN, LITRYN_LINE_ALIGN};
        size_t read = 0;
        (void)snprintf(path, sizeof(path), "%s.paint", key);
        paint = litryn_typography_native_find(o, path, &s);
        read += paint;
        (void)snprintf(path, sizeof(path), "%s.width", key);
        if (litryn_typography_native_find(o, path, &s))
        {
            ++read;
            TRY(litryn_typography_native_length(b, &s, true, &parts->line.line.width));
            parts->line.line.written |= LITRYN_LINE_WIDTH;
        }
        for (size_t k = 0; k < 3; ++k)
        {
            (void)snprintf(path, sizeof(path), "%s.%s", key, words[k]);
            if (litryn_typography_native_find(o, path, &s))
            {
                ++read;
                TRY(litryn_typography_native_choice(b, &s, choices[k], into[k]));
                parts->line.line.written |= bits[k];
            }
        }
        TRY(native_dash(b, o, key, below, &read, &parts->line.line));
        if (read != below)
        {
            /* A part no line has, or a dash past a gap. */
            return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
        }
        if (paint)
        {
            parts->line.line.written |= LITRYN_LINE_PAINT;
            (void)snprintf(path, sizeof(path), "%s.paint", key);
        }
    }
    if (parts->line.line.written & LITRYN_LINE_WIDTH)
    {
        g->lengths[4] = parts->line.line.width;
    }
    if (!paint && !(parts->line.line.written & LITRYN_LINE_PAINT))
    {
        default_paint(&stroked, g);
    }
    if (paint)
    {
        TRY(native_paint(b, o, path, &stroked, g->stroke_rgb, &g->stroke_ink,
                         &parts->gradients.stroke));
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* `stroke` as a record of the box's edges, each a line at `key.top`… (box_edges). *edged false:
 * no edge is written; edges mixed with a line's parts are refused. */
static litryn_result native_edges(builder *b, const native_option *o, const char *key,
                                  litryn_paragraph_box *box, bool *edged)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *edged = false;
    size_t below = 0, counted = 0;
    bool whole = false;
    TRY(litryn_typography_native_below(b, o, key, &below, &whole));
    for (size_t k = 0; k < 4; ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, edges[k]);
        size_t inner = 0;
        bool edge_whole = false;
        TRY(litryn_typography_native_below(b, o, path, &inner, &edge_whole));
        if (!inner && !edge_whole)
        {
            continue;
        }
        counted += inner + edge_whole;
        litryn_publishing_graphic one = {
            .id = "",
            .page_id = "",
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        litryn_publishing_parts parts = {0};
        TRY(litryn_typography_native_line(b, o, path, &one, &parts));
        litryn_publishing_stroke_edge *edge = &box->edges.edge[k];
        edge->line = parts.line.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        edge->line.gradient = parts.gradients.stroke;
        edge->line.width = one.lengths[4];
        box->edges.written |= (unsigned char)(1u << k);
        box->paint.paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    if (counted && (whole || counted != below))
    {
        return litryn_typography_native_refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE);
    }
    *edged = counted != 0 && !litryn_typography_box_refused(b);
    return LITRYN_OK;
}

/* Named parts each a length, merging with what `out` holds, or one length for every part
 * (litryn_typography_box_parts). */
litryn_result litryn_typography_native_parts(builder *b, const native_option *o, const char *key,
                                             const char *const parts[4],
                                             litryn_quantity_length out[4])
{
    litryn_content_setting s;
    if (litryn_typography_native_find(o, key, &s))
    {
        TRY(litryn_typography_native_length(b, &s, false, &out[0]));
        out[1] = out[2] = out[3] = out[0];
        return LITRYN_OK;
    }
    for (size_t k = 0; k < 4 && !litryn_typography_box_refused(b); ++k)
    {
        char path[LITRYN_CONTENT_SETTING_KEY_BYTES + 16];
        (void)snprintf(path, sizeof(path), "%s.%s", key, parts[k]);
        if (litryn_typography_native_find(o, path, &s))
        {
            TRY(litryn_typography_native_length(b, &s, false, &out[k]));
        }
    }
    return LITRYN_OK;
}

static bool same_length(litryn_quantity_length a, litryn_quantity_length b)
{
    return a.absolute.numerator == b.absolute.numerator &&
           a.absolute.denominator == b.absolute.denominator &&
           a.absolute.negative == b.absolute.negative && a.em.numerator == b.em.numerator &&
           a.em.denominator == b.em.denominator && a.em.negative == b.em.negative;
}

/* Two lines that paint alike: paint, width, dash, cap, join and alignment. */
static bool same_line(const litryn_line_value *a, unsigned rgb_a, const litryn_line_value *b,
                      unsigned rgb_b, litryn_quantity_length width_a,
                      litryn_quantity_length width_b)
{
    if (rgb_a != rgb_b || !same_length(width_a, width_b) || a->cap != b->cap ||
        a->join != b->join || a->align != b->align || a->dash_count != b->dash_count ||
        a->dash != b->dash)
    {
        return false;
    }
    return true;
}

litryn_result litryn_paragraph_box_translate(litryn_paragraph_box *box, litryn_stop_table *into,
                                             const litryn_stop_table *from)
{
    litryn_line_value *lines[5] = {&box->parts.line.line};
    for (size_t k = 0; k < 4; ++k)
    {
        lines[k + 1] = &box->edges.edge[k].line;
    }
    litryn_gradient *gradients[7] = {&box->parts.gradients.fill, &box->parts.gradients.stroke};
    for (size_t k = 0; k < 5; ++k)
    {
        gradients[k + 2] = &lines[k]->gradient;
    }
    /* Every list read before any handle changes, so a failure leaves the box as it was. */
    size_t dash[5], stops[7];
    litryn_result status = LITRYN_OK;
    for (size_t k = 0; status == LITRYN_OK && k < 5; ++k)
    {
        status = litryn_stop_table_translate_dash(into, from, lines[k]->dash, &dash[k]);
    }
    for (size_t k = 0; status == LITRYN_OK && k < 7; ++k)
    {
        status = litryn_stop_table_translate_gradient(into, from, gradients[k]->stops, &stops[k]);
    }
    for (size_t k = 0; status == LITRYN_OK && k < 5; ++k)
    {
        lines[k]->dash = dash[k];
    }
    for (size_t k = 0; status == LITRYN_OK && k < 7; ++k)
    {
        gradients[k]->stops = stops[k];
    }
    return status;
}

bool litryn_paragraph_box_equal(const litryn_paragraph_box *a, const litryn_paragraph_box *b)
{
    const litryn_publishing_graphic *p = &a->paint, *q = &b->paint;
    if (p->paints != q->paints || a->edged != b->edged || a->width_kind != b->width_kind ||
        (a->width_kind == 2 && !same_length(a->width, b->width)))
    {
        return false;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if (!same_length(a->inset[k], b->inset[k]) ||
            !same_length(a->parts.corner.corner.radius[k], b->parts.corner.corner.radius[k]))
        {
            return false;
        }
    }
    if (p->paints & LITRYN_PUBLISHING_FILLED)
    {
        if (memcmp(p->rgb, q->rgb, sizeof(p->rgb)) ||
            !litryn_gradient_equal(&a->parts.gradients.fill, &b->parts.gradients.fill))
        {
            return false;
        }
    }
    if (a->edged)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            const litryn_line_value *l = &a->edges.edge[k].line, *m = &b->edges.edge[k].line;
            const bool on = (a->edges.written >> k & 1u) && l->painted;
            if (on != ((b->edges.written >> k & 1u) && m->painted) ||
                (on && (!same_line(l, l->rgb, m, m->rgb, l->width, m->width) ||
                        !litryn_gradient_equal(&l->gradient, &m->gradient))))
            {
                return false;
            }
        }
        return true;
    }
    if (!(p->paints & LITRYN_PUBLISHING_STROKED))
    {
        return true;
    }
    const unsigned rgb_p = p->stroke_rgb[0] << 16 | p->stroke_rgb[1] << 8 | p->stroke_rgb[2];
    const unsigned rgb_q = q->stroke_rgb[0] << 16 | q->stroke_rgb[1] << 8 | q->stroke_rgb[2];
    return litryn_gradient_equal(&a->parts.gradients.stroke, &b->parts.gradients.stroke) &&
           same_line(&a->parts.line.line, rgb_p, &b->parts.line.line, rgb_q, p->lengths[4],
                     q->lengths[4]);
}

const litryn_gradient *litryn_typography_gradient_at(const litryn_typography_result *result,
                                                     litryn_u32 gradient)
{
    if (!result || !result->store || !gradient || gradient > result->store->gradients.length)
    {
        return NULL;
    }
    return &((const litryn_gradient *)result->store->gradients.data)[gradient - 1];
}

size_t litryn_typography_gradient_count(const litryn_typography_result *result)
{
    return result && result->store ? result->store->gradients.length : 0;
}

const litryn_table *litryn_typography_table_at(const litryn_typography_result *result, size_t table)
{
    if (!result || !result->store || table >= result->store->tables.length)
    {
        return NULL;
    }
    return &((const litryn_table *)result->store->tables.data)[table];
}

const litryn_table_part *litryn_typography_table_part_at(const litryn_typography_result *result,
                                                         size_t part)
{
    if (!result || !result->store || !part || part > result->store->table_parts.length)
    {
        return NULL;
    }
    return &((const litryn_table_part *)result->store->table_parts.data)[part - 1];
}

const litryn_table_width *litryn_typography_table_widths(const litryn_typography_result *result,
                                                         const litryn_table *table)
{
    return table->widths_written
               ? (const litryn_table_width *)result->store->table_widths.data + table->first_width
               : NULL;
}

const litryn_table_cell *litryn_typography_row_cells(const litryn_typography_result *result,
                                                     const litryn_table_part *row)
{
    return (const litryn_table_cell *)result->store->table_cells.data + row->first_cell;
}

litryn_typography_table_place
litryn_typography_context_table(const litryn_typography_result *result,
                                const litryn_typography_context *c)
{
    litryn_typography_table_place place = {0};
    const litryn_table_part *part =
        c && c->table_kind > 1 ? litryn_typography_table_part_at(result, c->table_at) : NULL;
    if (c && c->table_kind == 1)
    {
        place.table = c->table_at;
    }
    else if (part)
    {
        place.table = part->table + 1;
        place.row = c->table_kind == 2 ? c->table_at : part->row + 1;
        place.cell = c->table_kind == 3 ? c->table_at : 0;
        place.ordinal = c->table_ordinal;
    }
    return place;
}

const litryn_typography_context *
litryn_typography_body_context(const litryn_typography_result *result, size_t first)
{
    size_t at = first;
    const litryn_typography_context *context = litryn_typography_context_at(result, at);
    while (context && at && context->parent && context->parent < at)
    {
        at = context->parent;
        context = litryn_typography_context_at(result, at);
    }
    return context;
}

/* The \\title or \\author scope a paragraph in context `at` stands in, NULL for none. */
static const litryn_typography_context *title_scope(const litryn_typography_result *result,
                                                    size_t at)
{
    const litryn_typography_context *c = litryn_typography_context_at(result, at);
    c = c && c->paragraph_scope ? litryn_typography_context_at(result, c->paragraph_scope) : NULL;
    return c && (c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_TITLE ||
                 c->semantic == LITRYN_TYPOGRAPHY_SEMANTIC_AUTHOR)
               ? c
               : NULL;
}

bool litryn_typography_title_end(const litryn_typography_result *result, size_t at, size_t next)
{
    const litryn_typography_context *title = title_scope(result, at);
    return title && title->title_after && !title_scope(result, next);
}

const litryn_paragraph_box *litryn_typography_box_at(const litryn_typography_result *result,
                                                     size_t box)
{
    if (!result || !result->store || !box || box > result->store->boxes.length)
    {
        return NULL;
    }
    return &((const litryn_paragraph_box *)result->store->boxes.data)[box - 1];
}

size_t litryn_typography_box_count(const litryn_typography_result *result)
{
    return result && result->store ? result->store->boxes.length : 0;
}

/* The shape's box property k is what the last style chain set (collect_named_id_as), over what
 * the styles under the nearest set. */
void litryn_typography_chain_box_take(builder *b, unsigned k)
{
    shape *s = b->shape;
    s->box[k] = b->chain_box[k];
    s->box_set |= 1u << k;
    s->box_library = (s->box_library & ~(1u << k)) | (b->chain_box_library & (1u << k));
    s->box_own &= ~(1u << k);
    s->box_module[k] = b->chain_box_module[k];
    s->box_at[k] = b->chain_box_at[k];
    const litryn_typography_box_layer *rows = b->box_layers.data;
    s->under[k] = b->chain_layers[k] ? rows[b->chain_layers[k] - 1].next : 0;
}

void litryn_typography_chain_box_under(builder *b, unsigned k)
{
    shape *s = b->shape;
    if (!(s->box_set & (1u << k)))
    {
        litryn_typography_chain_box_take(b, k);
        return;
    }
    litryn_typography_box_layer *rows = b->box_layers.data;
    size_t *tail = &s->under[k];
    while (*tail)
    {
        tail = &rows[*tail - 1].next;
    }
    *tail = b->chain_layers[k];
}

litryn_result litryn_typography_box_own(builder *b, shape *s, unsigned k,
                                        litryn_authored_handle value)
{
    if (s->box_set & (1u << k))
    {
        const litryn_typography_box_layer layer = {.value = s->box[k],
                                                   .at = s->box_at[k],
                                                   .module = s->box_module[k],
                                                   .library = (s->box_library & (1u << k)) != 0,
                                                   .next = s->under[k]};
        TRY(litryn_vector_append(&b->box_layers, &layer, 1));
        s->under[k] = b->box_layers.length;
    }
    else
    {
        s->under[k] = 0;
    }
    s->box[k] = value;
    s->box_set |= 1u << k;
    s->box_library &= ~(1u << k);
    s->box_own |= 1u << k;
    return LITRYN_OK;
}
