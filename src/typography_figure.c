/* Figures and objects: artwork and drawn shapes, a figure's parts, visual and anchoring,
 * captions, and generated figures and objects. */
#include "authored_value.h"
#include "library.h"
#include "litryn/vector.h"
#include "resource_digest.h"
#include "typography_build.h"
#include "typography_internal.h"
#include <stdint.h>
#include <string.h>

static litryn_result positive_length(builder *b, litryn_authored_handle value,
                                     litryn_quantity_length *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.absolute.negative || !q.value.as.length.absolute.numerator ||
        q.value.as.length.em.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = q.value.as.length;
    return LITRYN_OK;
}

/* A bare image's `width`: a positive absolute length, or a percentage above 0 and at most 100% of
 * the measure of its text. */
static litryn_result picture_width(builder *b, litryn_authored_handle value,
                                   litryn_quantity_length *width, litryn_quantity_rational *share)
{
    bool given = false;
    TRY(litryn_typography_share(b, value, &given, share));
    return given ? LITRYN_OK : positive_length(b, value, width);
}

/* An anchored object's `x` or `y` nudge: an absolute length of either sign. */
litryn_result litryn_typography_nudge_length(builder *b, litryn_authored_handle value,
                                             litryn_quantity_length *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_typography_evaluate_named(b, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.em.numerator)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = q.value.as.length;
    return LITRYN_OK;
}

/* A figure's picture names a declared artwork, or a file one of the document's \\image
 * pictures names, which the graph has located. */
/* Whether `id` names a declared artwork. */
static litryn_result artwork_known(builder *b, const char *id, bool *known)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *known = false;
    for (size_t i = 0; i < view.owner_count && !*known; ++i)
    {
        *known = litryn_publishing_artwork_is(&view.owners[i], id);
    }
    return LITRYN_OK;
}

/* Whether a figure's picture names a known artwork or a located file: the shape keeps an
 * artwork's name, held in the builder's names, or a file's SHA-256 of its path. */
static litryn_result figure_target_known(builder *b, const char *id, bool artwork, bool *known,
                                         shape *out)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *known = false;
    for (size_t i = 0; i < view.resource_count && !*known && !artwork; ++i)
    {
        *known = !strcmp(view.resources[i].path, id);
    }
    for (size_t i = 0; i < view.owner_count && !*known && artwork; ++i)
    {
        *known = litryn_publishing_artwork_is(&view.owners[i], id);
    }
    out->object_resource = "";
    memset(out->object_digest, 0, sizeof(out->object_digest));
    if (!*known)
    {
        return LITRYN_OK;
    }
    if (artwork)
    {
        return litryn_held_text_copy(&b->names, id, &out->object_resource);
    }
    return litryn_resource_digest((const unsigned char *)id, strlen(id), out->object_digest);
}

static litryn_result drawn_key(builder *b, litryn_authored_handle node, const char **out);

/* Whether a construct with no core form is a visual command's call the graph draws as an unnamed
 * artwork holding its visual (LANGUAGE §9), found by its spelling's key; placed as a use. */
static litryn_result called_visual(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    bool any = false;
    for (size_t i = 0; i < view.owner_count && !any; ++i)
    {
        any = view.owners[i].called;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    const char *key = "";
    TRY(drawn_key(b, node, &key));
    for (size_t i = 0; key[0] && i < view.owner_count && !*out; ++i)
    {
        *out = view.owners[i].called && litryn_publishing_artwork_is(&view.owners[i], key);
    }
    return LITRYN_OK;
}

/* Whether a construct with no core form is a use of a declared artwork written in text giving it
 * inputs, which the graph draws as an unnamed artwork holding it (LANGUAGE §3, §5), found by
 * its spelling's key: *out is that artwork's owner row + 1, else zero. */
static litryn_result used_artwork(builder *b, litryn_authored_handle node, size_t *out)
{
    *out = 0;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    bool any = false;
    for (size_t i = 0; i < view.owner_count && !any; ++i)
    {
        any = view.owners[i].used;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    const char *key = "";
    TRY(drawn_key(b, node, &key));
    bool found = false;
    for (size_t i = 0; key[0] && i < view.owner_count && !found; ++i)
    {
        found = view.owners[i].used && litryn_publishing_artwork_is(&view.owners[i], key);
    }
    const char *named = "";
    bool fits = false;
    if (found)
    {
        TRY(litryn_typography_declared_name(b, node, &named, &fits));
    }
    for (size_t i = 0; fits && i < view.owner_count && !*out; ++i)
    {
        *out = view.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                       !strcmp(view.owners[i].id, named)
                   ? i + 1
                   : 0;
    }
    return LITRYN_OK;
}

/* Whether a construct with no core form is a use of an \\artwork the graph declares,
 * `\\name` or a library's `\\house.name`, or a visual command's call drawn as one. */
litryn_result litryn_typography_artwork_use(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, node, &construct));
    if (construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.has_name ||
        !b->request->publishing)
    {
        return LITRYN_OK;
    }
    const char *named = "";
    bool fits = false;
    TRY(litryn_typography_declared_name(b, node, &named, &fits));
    if (fits)
    {
        TRY(artwork_known(b, named, out));
    }
    if (!*out)
    {
        TRY(called_visual(b, node, out));
    }
    return LITRYN_OK;
}

/* Whether `node` is a drawn shape (LANGUAGE §3): `\\rectangle`, `\\ellipse`, `\\line`, `\\path`,
 * `\\union`, `\\intersect` or `\\subtract`. Written in text or as a figure's picture, the graph
 * draws it as an unnamed artwork keyed by its spelling (litryn_publishing_drawn_key). */
litryn_result litryn_typography_drawn_shape(builder *b, litryn_authored_handle node, bool *out)
{
    static const char *const shapes[] = {"rectangle", "ellipse",   "line",    "path",
                                         "union",     "intersect", "subtract"};
    *out = false;
    char spelling[16] = {0};
    bool fits = false;
    TRY(litryn_typography_name(b, node, spelling, sizeof(spelling), &fits));
    for (size_t k = 0; fits && k < sizeof(shapes) / sizeof(shapes[0]); ++k)
    {
        *out = *out || !strcmp(spelling, shapes[k]);
    }
    return LITRYN_OK;
}

/* A drawn shape's `area` and `layer`, and with `xy` (a figure's picture) its `x` and `y`, refused
 * at the first written (ANCHOR_SIZE): a page's box and layer are a page object's, and a figure
 * places its picture; in text `x` and `y` nudge it. Its other
 * options are the graph's, which read it as the same shape in an artwork. */
static litryn_result drawn_positions(builder *b, litryn_authored_handle node, bool xy)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            argument.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[8] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
        if (fits && (!strcmp(key, "area") || !strcmp(key, "layer") ||
                     (xy && (!strcmp(key, "x") || !strcmp(key, "y")))))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* An object written in text or as a figure's picture takes the options it takes on a page, with
 * its anchor (LANGUAGE §5 "Anchored objects"). Refused at the first written: a group's or an
 * image's `area` and `layer`, and an artwork use's `layer`, which place a page's objects
 * (ANCHOR_SIZE, as a drawn shape's). `*composed` when a group or an image writes an option that
 * composes it (litryn_publishing_composing_option): the graph draws it whole, as a shape. */
static litryn_result page_object_options(builder *b, litryn_authored_handle node, bool group,
                                         bool image, bool *composed)
{
    *composed = false;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, node, &info));
    for (size_t i = 0; i < info.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, node, i, &entry));
        if (left_out(b, entry.target))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(b->request->authored, entry.target, &argument));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            argument.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        char key[16] = {0};
        bool fits = false;
        TRY(litryn_typography_name(b, entry.target, key, sizeof(key), &fits));
        if (!fits)
        {
            continue;
        }
        if (!strcmp(key, "layer") || ((group || image) && !strcmp(key, "area")))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_SIZE, entry.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        *composed =
            *composed || ((group || image) && litryn_publishing_composing_option(key, group));
    }
    return LITRYN_OK;
}

/* A drawn picture's key, its spelling's (litryn_publishing_drawn_key), held in the builder's
 * names; "" when it is refused. */
static litryn_result drawn_key(builder *b, litryn_authored_handle node, const char **out)
{
    litryn_authored_origin origin;
    *out = "";
    TRY(litryn_typography_whole(b, node, &origin));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_BYTES, origin.length));
    litryn_spelling key;
    litryn_spelling_init(&key, b->result->allocator);
    litryn_result status =
        litryn_publishing_drawn_key(b->result->allocator, b->request->authored, &origin,
                                    b->request->source_id, b->request->source, &key);
    if (status == LITRYN_OK)
    {
        status = litryn_held_text_hold(&b->names, key.bytes, key.length, out);
    }
    litryn_spelling_destroy(&key);
    return status;
}

typedef struct figure_parts
{
    litryn_authored_handle visual, caption;
    bool caption_first;
} figure_parts;

/* A figure's body: at most one picture and one \\caption, in either order, beside what is a
 * problem, whose bytes stand there. Anything else is refused where it stands. */
static litryn_result figure_body(builder *b, litryn_authored_handle body, figure_parts *parts)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        if (left_out(b, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(figure_body(b, child, parts));
            continue;
        }
        bool problem = false;
        TRY(stands_as_bytes(b, child, &problem));
        if (problem)
        {
            continue;
        }
        litryn_authored_construct_info construct = {0};
        /* The picture: a \\group or an \\image, or a use of an artwork written directly. */
        bool use = false;
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
            TRY(litryn_typography_artwork_use(b, child, &use));
        }
        litryn_authored_handle *slot =
            child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION            ? NULL
            : construct.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL || use ? &parts->visual
            : construct.core_form == LITRYN_AUTHORED_CORE_CAPTION              ? &parts->caption
                                                                               : NULL;
        if (!slot || litryn_authored_handle_is_valid(*slot))
        {
            return structure_error(b, child);
        }
        *slot = child;
        parts->caption_first =
            parts->caption_first || !litryn_authored_handle_is_valid(parts->visual);
    }
    return LITRYN_OK;
}

/* An image's file, its subject String, decoded into `out`; false when it cannot be a path. */
static litryn_result figure_file(builder *b, litryn_authored_handle file, const char **out,
                                 bool *fits)
{
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, b->result->allocator, 1, 1));
    bool valid = false;
    size_t read = 0;
    const litryn_result r = litryn_authored_decode_string(b->request->source, b->request->source_id,
                                                          b->request->authored, file, b->budget,
                                                          &decoded, &read, &valid);
    *fits =
        r == LITRYN_OK && valid && (!decoded.length || !memchr(decoded.data, 0, decoded.length));
    /* Held in the builder's names, whole however long; "" decodes to no storage. */
    const litryn_result held =
        *fits ? litryn_held_text_hold(&b->names, decoded.data, decoded.length, out) : r;
    litryn_vector_destroy(&decoded);
    return held;
}

/* Whether the graph draws group or image `node` whole, as an unnamed artwork holding it, found by
 * its spelling's key. */
static litryn_result drawn_whole(builder *b, litryn_authored_handle node, bool *out)
{
    *out = false;
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    bool any = false;
    for (size_t i = 0; i < view.owner_count && !any; ++i)
    {
        any = view.owners[i].drawn[0] != 0;
    }
    const char *key = "";
    if (any)
    {
        TRY(drawn_key(b, node, &key));
    }
    for (size_t i = 0; key[0] && i < view.owner_count && !*out; ++i)
    {
        *out = litryn_publishing_artwork_is(&view.owners[i], key);
    }
    return LITRYN_OK;
}

/* The one picture a group that isn't drawn whole places in its box: a declared artwork by its name,
 * `\\name`, one holding text with its inputs too, or `\\image("file", sha256: "...")`, which the
 * group fits. */
static litryn_result figure_group_picture(builder *b, litryn_authored_handle body,
                                          litryn_authored_handle *use,
                                          litryn_authored_handle *image)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        if (left_out(b, child))
        {
            continue; /* Left out by the graph: as if not written. */
        }
        TRY(litryn_authored_result_node(b->request->authored, child, &child_info));
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (child_info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(figure_group_picture(b, child, use, image));
            continue;
        }
        litryn_authored_construct_info construct = {0};
        char spelling[8] = {0};
        bool fits = false;
        if (child_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(b->request->authored, child, &construct));
            TRY(litryn_typography_name(b, child, spelling, sizeof(spelling), &fits));
        }
        const bool picture = fits && !strcmp(spelling, "image");
        if (child_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
            construct.core_form != LITRYN_AUTHORED_CORE_NONE || !construct.closes ||
            child_info.child_count || child_info.reference_count || own_issue(child_info) ||
            litryn_authored_handle_is_valid(*use) || litryn_authored_handle_is_valid(*image))
        {
            return structure_error(b, child);
        }
        *(picture ? image : use) = child;
    }
    return LITRYN_OK;
}

/* `wrap-gap:` (LANGUAGE "Text wrap"): one length, every edge, or a record of `top`, `right`,
 * `bottom`, `left`, `inside` and `outside`, each absolute and zero or more; an unknown or repeated
 * part at its binding. */
static litryn_result wrap_gap(builder *b, litryn_authored_handle h, litryn_publishing_edges *out)
{
    TRY(litryn_typography_named_box_record(b, h, &h));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(litryn_typography_box_length(b, h, false, &out->v[0]));
        out->v[1] = out->v[2] = out->v[3] = out->v[0];
        out->set = 15u;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED;
         ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(b->request->authored, h, i, &e));
        if (left_out(b, e.target))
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
        const unsigned k = fits ? litryn_publishing_edge_named(key) : LITRYN_PUBLISHING_EDGE_COUNT;
        if (k == LITRYN_PUBLISHING_EDGE_COUNT || (out->set & (1u << k)) || binding.entry_count != 1)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, e.target,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->set |= 1u << k;
        litryn_authored_entry value;
        TRY(litryn_authored_result_entry(b->request->authored, e.target, 0, &value));
        TRY(litryn_typography_box_length(b, value.target, false, &out->v[k]));
    }
    return LITRYN_OK;
}

/* A wrap on an object written in text (LANGUAGE "Text wrap"): `values` its `wrap`, `wrap-gap`
 * and `wrap-side`, read into out->object_wrap. One anchored off its line (`above`, `top`,
 * `bottom`, `outside`, `inside`) takes `wrap: none | bounds | jump | jump-column` with its gap
 * and side, as a page object does; one in its line takes none (refused at its first wrap option),
 * nor does a figure's or table's (`figure`), and `outline` is refused at its value. */
litryn_result litryn_typography_anchored_wrap(builder *b, const litryn_authored_handle values[3],
                                              bool in_line, bool figure, shape *out)
{
    out->object_wrap = (litryn_publishing_wrap){0};
    for (size_t k = 0; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]) && (in_line || figure))
        {
            return refuse(b, figure ? LITRYN_TYPOGRAPHY_FIGURE_WRAP : LITRYN_TYPOGRAPHY_ANCHOR_WRAP,
                          values[k], LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!litryn_authored_handle_is_valid(values[0]))
    {
        /* A gap or a side goes with a wrap. */
        for (size_t k = 1; k < 3; ++k)
        {
            if (litryn_authored_handle_is_valid(values[k]))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[k],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
        }
        return LITRYN_OK;
    }
    litryn_publishing_wrap *w = &out->object_wrap;
    TRY(litryn_typography_whole(b, values[0], &w->value));
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(b->request->authored, values[0], &n));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(b->request->authored, values[0], &sentinel));
        fits = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
        memcpy(word, "none", 5);
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_typography_name(b, values[0], word, sizeof(word), &fits));
    }
    static const char *const kinds[] = {"none", "bounds", "jump", "jump-column", "outline"};
    size_t kind = 0;
    while (fits && kind < 5 && strcmp(word, kinds[kind]))
    {
        ++kind;
    }
    if (!fits || kind == 5)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[0], LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (kind == 4)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_WRAP_OUTLINE, values[0],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    w->kind = (unsigned char)kind;
    if (litryn_authored_handle_is_valid(values[1]))
    {
        TRY(litryn_typography_whole(b, values[1], &w->gap_value));
        TRY(wrap_gap(b, values[1], &w->gap));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE ||
            b->resolution.outcome == LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR)
        {
            b->resolution.outcome = LITRYN_TYPOGRAPHY_WRAP_FORM;
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(litryn_typography_whole(b, values[2], &w->side_value));
        litryn_authored_node_info sn;
        TRY(litryn_authored_result_node(b->request->authored, values[2], &sn));
        fits = false;
        if (sn.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_typography_name(b, values[2], word, sizeof(word), &fits));
        }
        const unsigned side =
            fits ? litryn_publishing_wrap_side_named(word) : LITRYN_PUBLISHING_WRAP_SIDE_COUNT;
        if (side == LITRYN_PUBLISHING_WRAP_SIDE_COUNT)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_WRAP_FORM, values[2],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        w->side = (unsigned char)side;
    }
    return LITRYN_OK;
}

/* A picture's natural size (LANGUAGE §5): an image's from its file, the row the graph located
 * for its path (a PDF's first page and crop box, as a figure paints it); an artwork's from its
 * bounds (litryn_publishing_owner.natural). `*sized` is false when it has none. */
static litryn_result picture_natural(builder *b, const char *picture, bool artwork,
                                     litryn_quantity_length out[2], bool *sized)
{
    litryn_publishing_view view;
    TRY(litryn_publishing_get(b->request->publishing, &view));
    *sized = false;
    for (size_t i = 0; i < view.resource_count && !*sized && !artwork; ++i)
    {
        const litryn_publishing_resource *row = &view.resources[i];
        if (row->pdf_page <= 1 && !row->pdf_box && !strcmp(row->path, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = true;
        }
    }
    for (size_t i = 0; i < view.owner_count && !*sized && artwork; ++i)
    {
        const litryn_publishing_owner *row = &view.owners[i];
        if (litryn_publishing_artwork_is(row, picture))
        {
            out[0] = row->natural[0];
            out[1] = row->natural[1];
            *sized = row->sized;
            if (!row->sized && row->called && row->first < row->end &&
                !view.nodes[row->first].leaves)
            {
                /* A call with no visual yet (untrusted, or its Lua unanswered): its group draws
                 * nothing, in a box of a length's stand-in, an inch square (SCRIPTING "Lua-valued
                 * options"), with warning 4010 at the call. */
                static const litryn_quantity_length inch = {.absolute = {1, 1, false},
                                                            .em = {0, 1, false}};
                out[0] = out[1] = inch;
                *sized = true;
            }
            if (!*sized)
            {
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* An object's `style:` written in text (an image, an artwork's use, a figure) names its object
 * style, whose one object property there, the wrap, wraps nothing: the name is checked where it is
 * written (UNKNOWN_STYLE at it when no style has it) and the wrap ignored, as a property an element
 * lacks is (LANGUAGE §5, §6). A figure's style also gives its counter options, which the
 * semantic index reads. */
static litryn_result object_style_named(builder *b, litryn_authored_handle value)
{
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED ||
        !litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    const char *id = "";
    TRY(litryn_typography_style_reference(b, value, &id));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    if (litryn_publishing_get(b->request->publishing, &view) != LITRYN_OK)
    {
        return structure_error(b, value);
    }
    TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
    size_t at = 0;
    while (at < view.style_count && strcmp(view.styles[at].id, id))
    {
        ++at;
    }
    return at == view.style_count
               ? refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, value, LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
               : LITRYN_OK;
}

/* Of two values written in one option list, the one written second. */
static litryn_result written_later(builder *b, litryn_authored_handle x, litryn_authored_handle y,
                                   litryn_authored_handle *out)
{
    litryn_authored_origin at[2];
    TRY(litryn_authored_result_whole(b->request->authored, x, &at[0]));
    TRY(litryn_authored_result_whole(b->request->authored, y, &at[1]));
    *out = at[1].start > at[0].start ? y : x;
    return LITRYN_OK;
}

/* Alternative text holding bytes that are not text is a value in error (3380). */
static litryn_result alternative_text(builder *b, litryn_authored_handle value)
{
    if (!litryn_authored_handle_is_valid(value) ||
        b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    bool malformed = false;
    litryn_authored_origin run;
    TRY(litryn_authored_string_malformed(b->request->source, b->request->source_id,
                                         b->request->authored, value, &malformed, &run));
    return malformed ? refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT)
                     : LITRYN_OK;
}

/* A figure's picture is a group, whose box is the figure's (LANGUAGE §5):
 * `\\group(width: len, height: len, alt: "...", fit:, content-align:, clip:
 * bounds){\\image("file")}` or `\\group(width: len, height: len, alt: "..."){\\artwork-name}`. The
 * image takes its file, `sha256:` and `alt:` only, the group's own `alt:` first
 * (litryn_semantic_described), and the group fits it as a group fits its children; an
 * artwork is drawn from the box's top left. A group written with neither `width` nor `height`
 * takes its picture's natural size: the image's from its file, the artwork's from its bounds
 * (picture_natural), and then neither fits nor clips. A figure's picture or an anchored visual
 * may also be a bare `\\image("file", width: or height:)`, at its natural size or scaled in
 * proportion, and a figure's a use of an artwork written directly,
 * `\\litryn_typography_name(alt:)`, at its natural size. */
litryn_result litryn_typography_collect_figure_visual(builder *b, litryn_authored_handle visual,
                                                      shape *out, bool anchored)
{
    /* A file's path, or an artwork's name or drawn key, held in the builder's names. */
    const char *picture = "";
    shape own = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                 .body = litryn_authored_handle_null(),
                 .local_composition = litryn_authored_handle_null(),
                 .own_style = litryn_authored_handle_null(),
                 .label_value = litryn_authored_handle_null()};
    TRY(litryn_authored_result_node(b->request->authored, visual, &own.info));
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(b->request->authored, visual, &construct));
    char spelling[16] = {0};
    bool fits = false;
    /* A figure's picture may be a use of an artwork written directly,
     * `\\litryn_typography_name(alt:)`, at its natural size (its figure found it declared). */
    const bool direct = construct.core_form == LITRYN_AUTHORED_CORE_NONE;
    bool drawn = false;
    /* A visual command's call (LANGUAGE §9): its arguments, a body among them, are its Lua's;
     * it takes no option of its own and stands in its line, or is its figure's picture. */
    bool called = false;
    if (!direct)
    {
        TRY(litryn_typography_name(b, visual, spelling, sizeof(spelling), &fits));
        TRY(litryn_typography_drawn_shape(b, visual, &drawn));
    }
    else
    {
        TRY(called_visual(b, visual, &called));
    }
    /* A bare image (LANGUAGE §5), in text or a figure: its file is its subject, and no body. */
    const bool bare = fits && !strcmp(spelling, "image");
    if (!construct.closes || (!called && (own.info.child_count || own.info.reference_count)) ||
        own_issue(own.info) ||
        (!direct && (!fits || (strcmp(spelling, "group") && !bare && !drawn))))
    {
        return structure_error(b, visual);
    }
    /* An anchored group takes its own `anchor` and `align` too (LANGUAGE §5). A bare image's
     * file and pin stand where a group's fit, content-align and clip do; it has none of those
     * (the empty key matches no option). */
    static const char *const group_keys[] = {"width",         "height", "alt", "fit",
                                             "content-align", "clip",   "id",  NULL};
    /* In text each takes `x` and `y` too (13 and 14), its nudge (LANGUAGE §5). */
    static const char *const anchored_keys[] = {
        "width", "height", "alt",  "fit",      "content-align", "clip", "anchor",
        "align", "span",   "wrap", "wrap-gap", "wrap-side",     "",     "x",
        "y",     "id",     NULL};
    /* In text, an image's and a use's `style:` names their object style, whose one object
     * property, the wrap, wraps nothing here: the name is checked and the wrap ignored, as a
     * property an element lacks is (LANGUAGE §5, §6). */
    static const char *const image_keys[] = {
        "width", "height",   "alt",       "file",  "sha256", "",  "anchor", "align", "span",
        "wrap",  "wrap-gap", "wrap-side", "style", "x",      "y", "=id",    NULL};
    /* In a figure, which owns its anchor, align, span and wrap: a bare image's file, pin and
     * one length, and a use's one length and alternative text. */
    static const char *const figure_image_keys[] = {"width",  "height", "alt", "file",
                                                    "sha256", "=id",    NULL};
    /* A use's one length scales its artwork in proportion, as an image's does (LANGUAGE §5
     * "Placed pictures size alike"); the graph draws it so (text_uses), and its natural size is
     * the scaled one. */
    static const char *const use_keys[] = {"width", "height", "alt", "=id", NULL};
    /* In text: its size, its alternative text and where it stands. */
    static const char *const anchored_use_keys[] = {
        "width", "height",   "alt",       "",      "",  "",  "anchor", "align", "span",
        "wrap",  "wrap-gap", "wrap-side", "style", "x", "y", "=id",    NULL};
    /* A drawn shape (LANGUAGE §5), drawn by the graph as an unnamed artwork holding it alone,
     * at its natural size: in text where it stands, and its own drawing options, which the graph
     * reads (its `x` and `y` its nudge, its area and layer refused by drawn_positions); in a
     * figure, its drawing only. */
    static const char *const anchored_drawn_keys[] = {
        "",      "",      "",         "",          "",         "",           "anchor",      "align",
        "span",  "wrap",  "wrap-gap", "wrap-side", "",         "x",          "y",           "area",
        "layer", "width", "height",   "fill",      "stroke",   "corner",     "overprint",   "style",
        "=to",   "id",    "route",    "turn-at",   "label-at", "label-side", "label-style", NULL};
    static const char *const drawn_keys[] = {"",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "x",
                                             "y",
                                             "area",
                                             "layer",
                                             "width",
                                             "height",
                                             "fill",
                                             "stroke",
                                             "corner",
                                             "overprint",
                                             "style",
                                             "=to",
                                             "id",
                                             "route",
                                             "turn-at",
                                             "label-at",
                                             "label-side",
                                             "label-style",
                                             NULL};
    /* A composed group or image (page_object_options) reads what composes it (15 on) with its
     * box, text and place: the graph draws it whole, its fit and clip with it. */
    static const char *const composed_keys[] = {
        "width", "height",  "alt",     "fit",      "content-align", "clip",     "anchor",
        "align", "span",    "wrap",    "wrap-gap", "wrap-side",     "",         "x",
        "y",     "arrange", "columns", "rows",     "gap",           "rotation", "scale",
        "skew",  "origin",  "matrix",  "mask",     "opacity",       "blend",    "shadow",
        "glow",  "feather", "id",      NULL};
    static const char *const figure_composed_keys[] = {
        "width",   "height",  "alt",    "fit",    "content-align",
        "clip",    "",        "",       "",       "",
        "",        "",        "",       "",       "",
        "arrange", "columns", "rows",   "gap",    "rotation",
        "scale",   "skew",    "origin", "matrix", "mask",
        "opacity", "blend",   "shadow", "glow",   "feather",
        "id",      NULL};
    static const char *const composed_image_keys[] = {
        "width", "height",   "alt",     "file",     "sha256",    "",      "anchor",
        "align", "span",     "wrap",    "wrap-gap", "wrap-side", "style", "x",
        "y",     "pdf-page", "pdf-box", "=id",      NULL};
    static const char *const figure_composed_image_keys[] = {
        "width", "height", "alt", "file", "sha256", "",         "",        "",    "",  "",
        "",      "",       "",    "",     "",       "pdf-page", "pdf-box", "=id", NULL};
    litryn_authored_handle values[32];
    for (size_t k = 0; k < 32; ++k)
    {
        values[k] = litryn_authored_handle_null();
    }
    /* Text written for a use's `\\body` is not shown yet: a body after a use, `{}` included, is
     * refused (below). */
    bool held = false;
    for (size_t i = 0; (direct || drawn) && !called && i < own.info.entry_count; ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(b->request->authored, visual, i, &entry));
        held |= entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT;
    }
    const bool ended = direct && held;
    /* A path's and a boolean's segments or shapes are its body, and a line's its label, if any. */
    const bool drawn_body =
        drawn && ((held && !strcmp(spelling, "line")) || !strcmp(spelling, "path") ||
                  !strcmp(spelling, "union") || !strcmp(spelling, "intersect") ||
                  !strcmp(spelling, "subtract"));
    /* A use giving its artwork inputs: the graph reads them (text_uses). */
    size_t used = 0;
    if (direct && !called)
    {
        TRY(used_artwork(b, visual, &used));
    }

    bool composed = false;
    if (!called && !drawn)
    {
        TRY(page_object_options(b, visual, !direct && !bare, bare, &composed));
    }
    if (!called && !drawn && !direct && !composed &&
        b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        TRY(drawn_whole(b, visual, &composed));
    }
    if (!called && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b->inputs_of = used;
        const char *const *const keys =
            direct             ? anchored ? anchored_use_keys : use_keys
            : composed && bare ? anchored ? composed_image_keys : figure_composed_image_keys
            : composed         ? anchored ? composed_keys : figure_composed_keys
            : bare             ? anchored ? image_keys : figure_image_keys
            : drawn            ? anchored ? anchored_drawn_keys : drawn_keys
            : anchored         ? anchored_keys
                               : group_keys;
        const litryn_result read = litryn_typography_native_options(
            b, visual, &own, keys, values, drawn ? drawn_body : (!bare && !direct) || ended);
        b->inputs_of = 0;
        TRY(read);
        for (size_t k = 0; keys[k] && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
        {
            /* Its name, which the graph reads of what it draws itself. */
            if (!strcmp(keys[k] + (keys[k][0] == '='), "id") &&
                litryn_authored_handle_is_valid(values[k]))
            {
                TRY(litryn_typography_value_kind(b, values[k], LITRYN_AUTHORED_SYMBOL));
            }
        }
    }
    TRY(alternative_text(b, values[2]));
    if (drawn && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        /* In text its `x` and `y` nudge it, as any anchored object's; in a figure they are
         * refused, the figure placing its picture. */
        TRY(drawn_positions(b, visual, !anchored));
    }
    if (ended && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return structure_error(b, own.body);
    }
    TRY(object_style_named(b, values[12]));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (anchored)
    {
        /* Unwritten, a visual is `inline` (LANGUAGE §5): set in its line. */
        unsigned char anchor = ANCHOR_INLINE;
        if (litryn_authored_handle_is_valid(values[6]))
        {
            TRY(litryn_typography_anchor_word(
                b, values[6],
                1u << ANCHOR_ABOVE | 1u << ANCHOR_INLINE | 1u << ANCHOR_TOP | 1u << ANCHOR_BOTTOM |
                    1u << ANCHOR_OUTSIDE | 1u << ANCHOR_INSIDE | 1u << ANCHOR_FREE,
                &anchor));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(litryn_typography_edge_site(b, values[6], anchor, out));
        }
        out->inline_object =
            b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && anchor == ANCHOR_INLINE;
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(litryn_typography_anchored_wrap(b, values + 9, out->inline_object, false, out));
        }
        if ((out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE)) &&
            litryn_authored_handle_is_valid(values[7]))
        {
            /* `align` places an object on its own lines within its column; one in a line stands
             * where its text puts it, a margin note one gutter from the text and a free object at
             * its column's left edge. */
            return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, values[7],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED && !out->inline_object &&
            !(out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE))
        {
            /* Across its column (`above`, `top`, `bottom`), as a figure, a table and an equation
             * stand without an `align` (LANGUAGE "Anchored objects"). */
            litryn_typography_place around;
            TRY(litryn_typography_styled_align(b, visual, NULL, "", litryn_authored_handle_null(),
                                               NULL, &around));
            unsigned char align = around.align;
            if (litryn_authored_handle_is_valid(values[7]))
            {
                TRY(litryn_typography_align_value(b, values[7], &align));
            }
            out->object_place |=
                (unsigned short)(align | (unsigned)around.align << LITRYN_TYPOGRAPHY_OBJECT_STYLED);
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(values[8]))
        {
            /* Across columns (LANGUAGE §5): an object on its own lines, not one in its line, a
             * margin note or a free object. */
            if (out->inline_object || (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_BESIDE))
            {
                return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, values[8],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(litryn_typography_span_value(b, values[8], &out->object_span));
        }
        /* Its nudge (LANGUAGE §5): painted from where its anchor places it, unwritten 0. */
        out->object_nudged = false;
        for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
        {
            out->object_nudge[k] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            if (litryn_authored_handle_is_valid(values[13 + k]))
            {
                TRY(litryn_typography_nudge_length(b, values[13 + k], &out->object_nudge[k]));
                out->object_nudged = true;
            }
        }
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    /* Its own options size it (LANGUAGE §5): a rectangle, ellipse or line's box or end, a bare
     * image's or a use's one length, a group's box; a path's points size it, and a call takes no
     * option. */
    const bool own_size = drawn ? !strcmp(spelling, "rectangle") || !strcmp(spelling, "ellipse") ||
                                      !strcmp(spelling, "line")
                                : !called;
    litryn_authored_handle use = direct || drawn ? visual : litryn_authored_handle_null();
    litryn_authored_handle image = bare ? visual : litryn_authored_handle_null();
    if (!bare && !direct && !drawn && !composed)
    {
        TRY(figure_group_picture(b, own.body, &use, &image));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool artwork = litryn_authored_handle_is_valid(use);
    const bool boxed = litryn_authored_handle_is_valid(values[0]);
    if (!artwork && !composed && !litryn_authored_handle_is_valid(image))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, visual,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (!bare && !direct && boxed != litryn_authored_handle_is_valid(values[1]))
    {
        /* A group's box is both lengths or neither (its picture's natural size). */
        return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_HALF_BOX, values[boxed ? 0 : 1],
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if ((bare || direct) && boxed && litryn_authored_handle_is_valid(values[1]))
    {
        /* One length scales a placed picture; the other follows its proportions. Refused at
         * the one written second. */
        litryn_authored_handle second = values[1];
        TRY(written_later(b, values[0], values[1], &second));
        return refuse(b, LITRYN_TYPOGRAPHY_PICTURE_SCALE, second, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    /* A group fits and clips what it holds into its box, so they need one. The graph reads those of
     * a group it draws whole. */
    for (size_t k = 3; !bare && !composed && k < 6; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]) && !boxed)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_OBJECT_BOX, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    litryn_authored_handle named = artwork ? use : visual;
    if (bare || (!artwork && !composed))
    {
        litryn_authored_handle file[3] = {values[3], values[4], values[2]};
        if (!bare)
        {
            static const char *const file_keys[] = {"file", "sha256", "alt", NULL};
            shape inner = {.body_entry = LITRYN_TYPOGRAPHY_NONE,
                           .body = litryn_authored_handle_null(),
                           .local_composition = litryn_authored_handle_null(),
                           .own_style = litryn_authored_handle_null(),
                           .label_value = litryn_authored_handle_null()};
            TRY(litryn_authored_result_node(b->request->authored, image, &inner.info));
            TRY(litryn_typography_native_options(b, image, &inner, file_keys, file, false));
            TRY(alternative_text(b, file[2]));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        if (!litryn_authored_handle_is_valid(file[0]))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, image,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        named = file[0];
        TRY(litryn_typography_value_kind(b, named, LITRYN_AUTHORED_STRING_LITERAL));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(file[1]))
        {
            TRY(litryn_typography_value_kind(b, file[1], LITRYN_AUTHORED_STRING_LITERAL));
        }
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            litryn_authored_handle_is_valid(file[2]))
        {
            TRY(litryn_typography_value_kind(b, file[2], LITRYN_AUTHORED_STRING_LITERAL));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        fits = false;
        if (artwork && !drawn && !called && !used)
        {
            TRY(used_artwork(b, named, &used)); /* A group's, of an artwork holding text. */
        }
        drawn = drawn || called || used;
        if (drawn || composed)
        {
            /* Drawn by the graph (litryn_publish_figure_site), and found by its own spelling. */
            TRY(drawn_key(b, composed ? visual : named, &picture));
            fits = true;
        }
        else if (artwork)
        {
            TRY(litryn_typography_declared_name(b, named, &picture, &fits));
        }
        else
        {
            TRY(figure_file(b, named, &picture, &fits));
        }
        if (!fits)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, named,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_artwork = artwork || composed;
        out->object_sized = own_size;
    }
    for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(!k && bare
                    ? picture_width(b, values[k], &out->object_width, &out->object_share)
                    : positive_length(b, values[k], k ? &out->object_height : &out->object_width));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[2]))
    {
        TRY(litryn_typography_value_kind(b, values[2], LITRYN_AUTHORED_STRING_LITERAL));
    }
    /* Fit, content-align (which needs it) and clip: bounds, as a group's. */
    static const char *const fits_named[] = {"contain", "cover", "stretch"};
    static const char *const positions[9] = {"top-left",    "top",    "top-right",
                                             "left",        "center", "right",
                                             "bottom-left", "bottom", "bottom-right"};
    out->object_fit = LITRYN_PUBLISHING_FIT_NONE;
    out->object_align = 4;
    out->object_clip = false;
    const char *const *choices[3] = {fits_named, positions, NULL};
    const size_t choice_count[3] = {3, 9, 0};
    for (size_t k = 3;
         !bare && !composed && k < 6 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (!litryn_authored_handle_is_valid(values[k]))
        {
            continue;
        }
        const char *chosen;
        TRY(litryn_typography_value_symbol(b, values[k], &chosen));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            break;
        }
        size_t at = SIZE_MAX;
        for (size_t c = 0; k < 5 && c < choice_count[k - 3]; ++c)
        {
            at = !strcmp(chosen, choices[k - 3][c]) ? c : at;
        }
        const bool known =
            k == 5 ? !strcmp(chosen, "bounds")
                   : at != SIZE_MAX && (k == 3 || litryn_authored_handle_is_valid(values[3]));
        if (!known)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, values[k],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (k == 3)
        {
            out->object_fit = (unsigned char)(at + 1);
        }
        else if (k == 4)
        {
            out->object_align = (unsigned char)at;
        }
        else
        {
            out->object_clip = true;
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool artwork_drawn = artwork || composed;
    bool known = false;
    TRY(figure_target_known(b, picture, artwork_drawn, &known, out));
    if (!known || left_out(b, named))
    {
        /* What Lua made is drawn by every graph after it ran; a declared artwork's use is not. */
        return refuse(b,
                      b->generated_picture && (drawn || composed || !artwork)
                          ? LITRYN_TYPOGRAPHY_GENERATED_UNDRAWN
                          : LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE,
                      named, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    if (boxed && !bare && !direct)
    {
        return LITRYN_OK;
    }
    /* Its picture's natural size, or a bare image's scaled by the one length it writes; a sized
     * use's is its scaled artwork's, as the graph draws it. */
    litryn_quantity_length natural[2];
    bool sized = false;
    TRY(picture_natural(b, picture, artwork_drawn, natural, &sized));
    if (!sized)
    {
        return refuse(
            b, drawn || composed ? LITRYN_TYPOGRAPHY_DRAWN_EXTENT : LITRYN_TYPOGRAPHY_OBJECT_EXTENT,
            visual, LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    const litryn_quantity_length written[2] = {out->object_width, out->object_height};
    out->object_width = natural[0];
    out->object_height = natural[1];
    if (bare && !composed)
    {
        const bool high = litryn_authored_handle_is_valid(values[1]);
        if ((boxed && !out->object_share.denominator) || high)
        {
            litryn_publishing_image scaled = {.id = "",
                                              .page_id = "",
                                              .specified =
                                                  boxed ? LITRYN_PUBLISHING_IMAGE_WIDTH_SET
                                                        : LITRYN_PUBLISHING_IMAGE_HEIGHT_SET};
            scaled.lengths[2] = written[0];
            scaled.lengths[3] = written[1];
            litryn_publishing_resource file = {0};
            file.natural[0] = natural[0];
            file.natural[1] = natural[1];
            litryn_quantity_length size[2];
            const litryn_result r = litryn_publishing_image_size(&scaled, &file, size);
            if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_OVERFLOW)
            {
                return refuse(b, LITRYN_TYPOGRAPHY_OVERFLOW, values[boxed ? 0 : 1],
                              LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
            }
            TRY(r);
            out->object_width = size[0];
            out->object_height = size[1];
        }
        /* Its box has its file's proportions exactly: the picture fills it. */
        out->object_fit = LITRYN_PUBLISHING_FIT_STRETCH;
    }
    return LITRYN_OK;
}

/* `contents:` on an element \\contents lists (LANGUAGE §8 "Numbered elements"): a Boolean, which
 * the semantic index reads; anything else is refused at the value. */
litryn_result litryn_typography_listed_value(builder *b, litryn_authored_handle value)
{
    litryn_authored_node_info v;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    if (v.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL || own_issue(v))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    return LITRYN_OK;
}

/* A `span` value (LANGUAGE §4): `none` (0), `all` (LITRYN_PUBLISHING_SPAN_ALL), or 2 or more
 * columns. */
litryn_result litryn_typography_span_value(builder *b, litryn_authored_handle value, unsigned *out)
{
    litryn_authored_node_info v;
    TRY(litryn_authored_result_node(b->request->authored, value, &v));
    char word[WORD_BYTES] = {0};
    bool fits = false;
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_typography_name(b, value, word, sizeof(word), &fits));
    }
    bool none = false;
    TRY(litryn_typography_none_value(b, value, &none));
    if (none || (fits && !strcmp(word, "all")))
    {
        *out = none ? 0 : LITRYN_PUBLISHING_SPAN_ALL;
        return LITRYN_OK;
    }
    unsigned n = 0;
    TRY(litryn_typography_table_integer(b, value, LITRYN_PUBLISHING_COLUMNS_MAX, &n));
    if (n < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, value,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    *out = n;
    return LITRYN_OK;
}

/* \\figure(id, numbering:, start:, anchor:, align:, style:){picture and \\caption}: a story-owned
 * object anchored where it is written (`above`, LANGUAGE §5), with its caption above or below
 * as written; its `style:` names its object style (object_style_named). */
litryn_result litryn_typography_collect_figure(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {
        "id",        "numbering", "start", "anchor", "align", "span",     "wrap",        "wrap-gap",
        "wrap-side", "kind",      "style", "x",      "y",     "contents", "label-style", NULL};
    litryn_authored_handle values[15];
    out->takes_indent_next = true;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[14]))
    {
        const char *unused;
        TRY(litryn_typography_style_reference(b, values[14],
                                              &unused)); /* Its caption's label reads it. */
    }
    TRY(litryn_typography_listed_value(b, values[13]));
    TRY(object_style_named(b, values[10]));
    const char *kind = "";
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[9]))
    {
        /* Its kind (LANGUAGE §8), a name: each counts apart, and `for:` selects by it. */
        TRY(litryn_typography_value_symbol(b, values[9], &kind));
    }
    TRY(litryn_typography_anchored_wrap(b, values + 6, false, true, out));
    for (size_t k = 1; k < 3 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        if (litryn_authored_handle_is_valid(values[k]))
        {
            TRY(litryn_typography_counter_value(b, values[k], k == 2));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[3]))
    {
        unsigned char anchor;
        TRY(litryn_typography_anchor_word(b, values[3],
                                          1u << ANCHOR_ABOVE | 1u << ANCHOR_TOP |
                                              1u << ANCHOR_BOTTOM | 1u << ANCHOR_OUTSIDE |
                                              1u << ANCHOR_INSIDE,
                                          &anchor));
        if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            TRY(litryn_typography_edge_site(b, values[3], anchor, out));
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[4]))
    {
        /* Within its column (LANGUAGE §5). */
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            /* A margin note stands one gutter from the text, not within a column. */
            return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, values[4],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        !(out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        /* Its own comes first, over styles that conflict too. */
        const bool own = litryn_authored_handle_is_valid(values[4]);
        const litryn_typography_resolution before = b->resolution;
        litryn_typography_place styled;
        TRY(litryn_typography_styled_align(b, node, "figure", kind, values[10], NULL, &styled));
        unsigned char align = styled.align;
        if (own)
        {
            b->resolution = before;
            TRY(litryn_typography_align_value(b, values[4], &align));
        }
        /* Beside its edge, if any. */
        out->object_place |=
            (unsigned short)(align | (unsigned)styled.align << LITRYN_TYPOGRAPHY_OBJECT_STYLED);
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[5]))
    {
        /* Across columns (LANGUAGE §5), with its caption; a margin note spans nothing. */
        if (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, values[5],
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(litryn_typography_span_value(b, values[5], &out->object_span));
    }
    if (b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
        litryn_authored_handle_is_valid(values[0]))
    {
        const char *label;
        TRY(litryn_typography_value_symbol(b, values[0], &label));
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (!b->request->publishing)
    {
        return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, node,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    figure_parts parts = {.visual = litryn_authored_handle_null(),
                          .caption = litryn_authored_handle_null()};
    TRY(figure_body(b, out->body, &parts));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->pictureless = !litryn_authored_handle_is_valid(parts.visual);
    if (!out->pictureless)
    {
        TRY(litryn_typography_collect_figure_visual(b, parts.visual, out, false));
    }
    /* Its nudge (LANGUAGE §5), as an anchored visual's: its picture painted from where its
     * anchor places it, unwritten 0. */
    out->object_nudged = false;
    for (size_t k = 0; k < 2 && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED; ++k)
    {
        out->object_nudge[k] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (litryn_authored_handle_is_valid(values[11 + k]))
        {
            TRY(litryn_typography_nudge_length(b, values[11 + k], &out->object_nudge[k]));
            out->object_nudged = true;
        }
    }
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    const bool caption = litryn_authored_handle_is_valid(parts.caption);
    if (caption && (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        /* A caption is text set in a column: one beside a margin note is not set yet. */
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION, parts.caption,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    TRY(litryn_typography_indent_next_of(b, node, "figure", 0, kind, values[10], NULL, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->figure = true;
    out->figure_late = !out->pictureless && caption && parts.caption_first;
    out->figure_keep = !out->pictureless && caption && !parts.caption_first;
    return LITRYN_OK;
}

/* Where a caption's only line sits (LANGUAGE §8): where its figure or table (`owner`, NULL for
 * none) stands, by the `align` written on it, else litryn_typography_styled_align, for what stands
 * round it stands round its caption; 1 + its alignment. */
static litryn_result caption_placement(builder *b, const litryn_semantic_entry *owner,
                                       unsigned char *out)
{
    unsigned char align = 1;
    if (owner && litryn_authored_handle_is_valid(owner->node))
    {
        litryn_authored_handle written = litryn_authored_handle_null();
        TRY(litryn_typography_written_value(b, owner->node, "align", &written));
        if (litryn_authored_handle_is_valid(written))
        {
            TRY(litryn_typography_align_value(b, written, &align));
        }
        else
        {
            const bool table = owner->kind == LITRYN_SEMANTIC_TABLE;
            litryn_authored_handle own = litryn_authored_handle_null();
            TRY(litryn_typography_written_value(b, owner->node, "style", &own));
            litryn_typography_place at;
            TRY(litryn_typography_styled_align(
                b, owner->node, table ? "table" : "figure",
                !table && owner->figure_kind ? owner->figure_kind : "", own, NULL, &at));
            align = at.align;
        }
    }
    *out = (unsigned char)(1u + align);
    return LITRYN_OK;
}

/* A caption's label, and its style (LANGUAGE §8): those of its figure or table `owner`, whose
 * number its text reads; the style as that element's own `label-style:` and `style:` say it where
 * they are written in source. `separator` stands between the label and the caption's text. */
litryn_result litryn_typography_caption_label(builder *b, const litryn_semantic_entry *owner,
                                              const char *separator, shape *out)
{
    out->reads = LITRYN_TYPOGRAPHY_READS_NUMBER;
    out->reference_target = litryn_semantic_element(owner->node, owner->made);
    TRY(litryn_typography_label_text(b, out, owner, separator, ""));
    if (!out->label_length)
    {
        return LITRYN_OK;
    }
    const counted_kind kind =
        owner->kind == LITRYN_SEMANTIC_TABLE
            ? (counted_kind){"table", 0, ""}
            : (counted_kind){"figure", 0, owner->figure_kind ? owner->figure_kind : ""};
    const litryn_authored_handle none = litryn_authored_handle_null();
    if (!litryn_authored_handle_is_valid(owner->node))
    {
        const char *id = "";
        TRY(litryn_typography_counter_style_of(b, none, none, owner->style ? owner->style : "",
                                               kind, true, &id));
        out->label_style = id;
        return LITRYN_OK;
    }
    litryn_authored_handle written = none;
    litryn_authored_handle own = none;
    TRY(litryn_typography_written_value(b, owner->node, "label-style", &written));
    TRY(litryn_typography_written_value(b, owner->node, "style", &own));
    return litryn_typography_label_style(b, owner->node, own, written, kind, out);
}

/* A caption's `label-separator:` (LANGUAGE §8), the text between its label and its text,
 * NUL-terminated into `separator`: its own (`written`), its `style:` chain's (`named`, "" for
 * none, written at `own`), or its `for: \\caption` styles', ". " without one. An own value
 * litryn_counter_separator_valid refuses is the semantic index's problem, and the default stands
 * in. */
litryn_result litryn_typography_caption_separator(builder *b, litryn_authored_handle node,
                                                  litryn_authored_handle written,
                                                  litryn_authored_handle own, const char *named,
                                                  char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1])
{
    memcpy(separator, LITRYN_COUNTER_SEPARATOR_DEFAULT, sizeof(LITRYN_COUNTER_SEPARATOR_DEFAULT));
    if (litryn_authored_handle_is_valid(written))
    {
        litryn_authored_node_info v;
        TRY(litryn_authored_result_node(b->request->authored, written, &v));
        litryn_vector bytes = {0};
        TRY(litryn_vector_init(&bytes, b->result->allocator, 1, 1));
        size_t read = 0;
        bool decoded = false;
        litryn_result r = v.kind == LITRYN_AUTHORED_STRING_LITERAL
                              ? litryn_authored_decode_string(
                                    b->request->source, b->request->source_id, b->request->authored,
                                    written, b->budget, &bytes, &read, &decoded)
                              : LITRYN_OK;
        if (r == LITRYN_OK && decoded && litryn_counter_separator_valid(bytes.data, bytes.length))
        {
            if (bytes.length) /* An empty string holds no bytes to copy. */
            {
                memcpy(separator, bytes.data, bytes.length);
            }
            separator[bytes.length] = 0;
        }
        litryn_vector_destroy(&bytes);
        return r;
    }
    const char *set = NULL;
    TRY(litryn_typography_counter_style_of(b, node, own, named, (counted_kind){"caption", 0, ""},
                                           COUNTER_SEPARATOR, &set));
    const size_t length = set ? strlen(set) : 0;
    if (set && !litryn_counter_separator_valid(set, length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* The graph holds none it refused. */
    }
    if (set)
    {
        memcpy(separator, set, length + 1);
    }
    return LITRYN_OK;
}

/* Whether `caption` is the first part of its figure's or table's `body`, whose admission left only
 * layout whitespace beside its parts. */
static litryn_result leads(builder *b, litryn_authored_handle body, litryn_authored_handle caption,
                           bool *found, bool *first)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(b->request->authored, body, &info));
    for (size_t i = 0; i < info.child_count && !*found; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info c;
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        TRY(litryn_authored_result_child(b->request->authored, body, i, &child));
        TRY(litryn_authored_result_node(b->request->authored, child, &c));
        if (c.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            TRY(leads(b, child, caption, found, first));
        }
        else if (c.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && !left_out(b, child))
        {
            *found = true;
            *first = litryn_authored_handle_equal(child, caption);
        }
    }
    return LITRYN_OK;
}

/* Whether a caption stands above its figure's picture or its table's rows. */
static litryn_result caption_leads(builder *b, const litryn_semantic_entry *owner,
                                   litryn_authored_handle caption, bool *first)
{
    litryn_authored_node_info info = {0};
    if (owner && litryn_authored_handle_is_valid(owner->node))
    {
        TRY(litryn_authored_result_node(b->request->authored, owner->node, &info));
    }
    bool found = false;
    for (size_t i = 0; i < info.entry_count && !found; ++i)
    {
        litryn_authored_entry body;
        TRY(litryn_authored_result_entry(b->request->authored, owner->node, i, &body));
        if (body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(leads(b, body.target, caption, &found, first));
        }
    }
    return LITRYN_OK;
}

/* \\caption{inline}: the figure's paragraph, styled by the declared `caption` style, the figure's
 * label and a separator before its text. */
litryn_result litryn_typography_collect_caption(builder *b, litryn_authored_handle node, shape *out)
{
    static const char *const keys[] = {"style", "label-separator", NULL};
    litryn_authored_handle values[2];
    out->own_classes = OWN_ALL;
    TRY(litryn_typography_native_options(b, node, out, keys, values, true));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->own_style = values[0];
    out->style = out->paragraph = true;
    bool above = false;
    const litryn_semantic_index *index = index_of(b);
    const litryn_semantic_entry *entry = index ? litryn_semantic_find_node(index, node) : NULL;
    if (entry)
    {
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_semantic_entry *owner = litryn_semantic_owner(index, entry);
        const char *named = "";
        if (litryn_authored_handle_is_valid(values[0]))
        {
            TRY(litryn_typography_style_reference(b, values[0], &named));
            if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
            {
                return LITRYN_OK;
            }
        }
        char separator[LITRYN_COUNTER_SEPARATOR_MAX + 1];
        TRY(litryn_typography_caption_separator(b, node, values[1], values[0], named, separator));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(owner ? litryn_typography_caption_label(b, owner, separator, out) : LITRYN_OK);
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(caption_placement(b, owner, &out->lone_placement));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        TRY(caption_leads(b, owner, node, &above));
    }
    TRY(litryn_typography_collect_for(b, "caption", 0, "", node, out->own_style,
                                      &out->paragraph_defaults, &out->paragraph_style, NULL));
    litryn_typography_caption_space(b, b->parent, above ? 0 : 1, &out->paragraph_defaults);
    litryn_typography_space_look(&out->paragraph_defaults, 12, above ? 12 : 6);
    return LITRYN_OK;
}

static litryn_result generated_figure_place(builder *b, const litryn_content_value *value,
                                            litryn_content_handle node, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_content_setting s;
    if (litryn_content_setting_find(value, node, "anchor", &s))
    {
        static const char *const anchors[] = {"above",   "inline", "top", "bottom",
                                              "outside", "inside", "free"};
        unsigned char anchor = 0;
        while (anchor < 7 && (s.text_length != strlen(anchors[anchor]) ||
                              memcmp(s.text, anchors[anchor], s.text_length)))
        {
            ++anchor;
        }
        if (anchor == 7)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (anchor == ANCHOR_INLINE || anchor == ANCHOR_FREE)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(litryn_typography_edge_site(b, none, anchor, out));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
    }
    const bool margin = (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN) != 0;
    if (litryn_content_setting_find(value, node, "align", &s))
    {
        unsigned char align = 0;
        if (margin)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        TRY(litryn_typography_native_align(b, &s, &align));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out->object_place |= align;
    }
    else if (!margin)
    {
        const char *kind = "";
        const char *style = "";
        TRY(litryn_typography_setting_name(b, value, node, "kind", &kind));
        TRY(litryn_typography_setting_name(b, value, node, "style", &style));
        litryn_typography_place at;
        TRY(litryn_typography_styled_align(b, none, "figure", kind, none, style, &at));
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            return LITRYN_OK;
        }
        out->object_place |= at.align;
    }
    if (litryn_content_setting_find(value, node, "span", &s))
    {
        /* `all` or 2 to 16 columns; a margin note spans nothing. */
        const litryn_quantity_rational *n =
            s.kind == LITRYN_CONTENT_SETTING_QUANTITY && s.quantity.kind == LITRYN_QUANTITY_SCALAR
                ? &s.quantity.as.scalar
                : NULL;
        const bool all = s.kind == LITRYN_CONTENT_SETTING_SYMBOL && s.text_length == 3 &&
                         !memcmp(s.text, "all", 3);
        if (margin)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_ALIGN_ANCHOR, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        if (!all && (!n || n->negative || n->denominator != 1 || n->numerator < 2 ||
                     n->numerator > LITRYN_PUBLISHING_COLUMNS_MAX))
        {
            return refuse(b, LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
        out->object_span = all ? LITRYN_PUBLISHING_SPAN_ALL : (unsigned)n->numerator;
    }
    if (litryn_content_setting_find(value, node, "style", &s))
    {
        /* Its object style, named as source names one (object_style_named). */
        litryn_publishing_view view;
        TRY(litryn_publishing_get(b->request->publishing, &view));
        TRY(litryn_flow_charge(b->budget, LITRYN_FLOW_LIMIT_VISITS, view.style_count));
        size_t at = 0;
        while (at < view.style_count && (strlen(view.styles[at].id) != s.text_length ||
                                         memcmp(view.styles[at].id, s.text, s.text_length)))
        {
            ++at;
        }
        if (at == view.style_count)
        {
            return refuse(b, LITRYN_TYPOGRAPHY_UNKNOWN_STYLE, none,
                          LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
        }
    }
    return LITRYN_OK;
}

/* The request a spelling a doc constructor built is read with: under its own Source, where none of
 * the document's problems stand and none can. */
static litryn_typography_request
spelling_request(const builder *b, const litryn_library_fragment *spelling, litryn_source_id id)
{
    litryn_typography_request request = *b->request;
    request.source = spelling->source;
    request.source_id = id;
    request.authored = spelling->authored;
    request.is_problem = NULL;
    return request;
}

/* doc.figure (LANGUAGE §9): its picture is the spelling a doc constructor built, read as
 * `\\figure{picture}` written in source is, by figure_body and
 * litryn_typography_collect_figure_visual under the spelling's own Source, so a generated figure
 * and its source twin are one object by construction; a refusal there stands at the call. Its
 * caption is its Content child, above the picture when written first. */
litryn_result litryn_typography_generated_figure(builder *b, const litryn_content_value *value,
                                                 litryn_content_handle node,
                                                 litryn_content_node info, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    const unsigned char *picture = NULL;
    size_t picture_length = 0;
    bool caption = false, caption_first = false;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_content_handle child;
        litryn_content_node part;
        TRY(litryn_content_child(value, node, i, &child));
        TRY(litryn_content_inspect(value, child, &part));
        if (part.kind == LITRYN_CONTENT_VISUAL)
        {
            litryn_content_handle text;
            TRY(litryn_content_child(value, child, 0, &text));
            TRY(litryn_content_bytes(value, text, &picture, &picture_length));
        }
        else
        {
            caption = true;
            caption_first = picture == NULL;
            b->figure_caption = child;
        }
    }
    TRY(generated_figure_place(b, value, node, out));
    b->figure_caption_placement =
        (unsigned char)(1u + (out->object_place & LITRYN_TYPOGRAPHY_ALIGN_MASK));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    if (caption && (out->object_place & LITRYN_TYPOGRAPHY_OBJECT_MARGIN))
    {
        return refuse(b, LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION, none,
                      LITRYN_TYPOGRAPHY_PROPERTY_COUNT);
    }
    out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_FIGURE;
    TRY(litryn_typography_setting_name(b, value, node, "id", &out->semantic_label));
    const char *kind = "";
    const char *style = "";
    TRY(litryn_typography_setting_name(b, value, node, "kind", &kind));
    TRY(litryn_typography_setting_name(b, value, node, "style", &style));
    TRY(litryn_typography_indent_next_of(b, none, "figure", 0, kind, none, style, out));
    if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
    {
        return LITRYN_OK;
    }
    out->style = out->figure = true;
    if (!picture)
    {
        out->pictureless = true;
        return LITRYN_OK;
    }
    out->figure_late = caption && caption_first;
    out->figure_keep = caption && !caption_first;
    static const char head[] = "\\figure{";
    static const char tail[] = "}";
    if (picture_length > SIZE_MAX - sizeof(head) - sizeof(tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, b->result->allocator, 1, 1));
    litryn_result status = litryn_vector_append(&spelled, head, sizeof(head) - 1);
    if (status == LITRYN_OK && picture_length)
    {
        status = litryn_vector_append(&spelled, picture, picture_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&spelled, tail, sizeof(tail) - 1);
    }
    litryn_library_fragment fragment = {0};
    const litryn_source_id id = {0x66696775u};
    if (status == LITRYN_OK)
    {
        status = litryn_library_fragment_parse(b->result->allocator, spelled.data, spelled.length,
                                               id, &fragment);
    }
    litryn_vector_destroy(&spelled);
    TRY(status);
    /* The `\\figure` the spelling holds, and its body. */
    litryn_authored_handle at = litryn_authored_handle_null();
    litryn_authored_handle body = litryn_authored_handle_null();
    if (fragment.valid)
    {
        status = litryn_authored_result_root_content(fragment.authored, &at);
    }
    litryn_authored_node_info figure = {0};
    for (size_t depth = 0; fragment.valid && status == LITRYN_OK && depth < 3; ++depth)
    {
        status = litryn_authored_result_node(fragment.authored, at, &figure);
        if (status == LITRYN_OK && figure.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            break;
        }
        if (status == LITRYN_OK && figure.child_count)
        {
            status = litryn_authored_result_child(fragment.authored, at, 0, &at);
        }
        figure = (litryn_authored_node_info){0};
    }
    for (size_t i = 0; fragment.valid && status == LITRYN_OK && i < figure.entry_count; ++i)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(fragment.authored, at, i, &entry);
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            body = entry.target;
        }
    }
    const litryn_typography_request swapped = spelling_request(b, &fragment, id);
    const litryn_typography_request *saved = b->request;
    figure_parts parts = {.visual = none, .caption = none};
    if (status == LITRYN_OK && !litryn_authored_handle_is_valid(body))
    {
        status = structure_error(b, none);
    }
    else if (status == LITRYN_OK)
    {
        b->request = &swapped;
        b->generated_picture = true;
        status = figure_body(b, body, &parts);
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED &&
            !litryn_authored_handle_is_valid(parts.visual))
        {
            status = structure_error(b, none);
        }
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            status = litryn_typography_collect_figure_visual(b, parts.visual, out, false);
        }
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            status = litryn_typography_generated_nudge(b, value, node, out);
        }
        /* Its alternative text, which tags read from the figure's context. */
        litryn_authored_handle alt = none;
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            litryn_authored_handle described = none;
            status = litryn_semantic_described(fragment.source, id, fragment.authored, parts.visual,
                                               &described);
            status = status == LITRYN_OK
                         ? litryn_semantic_option_value(fragment.source, id, fragment.authored,
                                                        described, "alt", &alt)
                         : status;
        }
        litryn_vector_clear(&b->figure_alt);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(alt))
        {
            size_t read = 0;
            bool valid = false;
            status = litryn_authored_decode_string(fragment.source, id, fragment.authored, alt,
                                                   b->budget, &b->figure_alt, &read, &valid);
            out->semantic_text = (const unsigned char *)b->figure_alt.data;
            out->semantic_text_length = b->figure_alt.length;
            if (!out->semantic_text)
            {
                static const unsigned char empty[1] = {0};
                out->semantic_text = empty; /* Stated, and empty. */
            }
        }
        b->request = saved;
        b->generated_picture = false;
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            b->resolution.subject = none; /* At the call, not in the spelling. */
        }
    }
    litryn_library_fragment_destroy(&fragment);
    return status;
}

/* A visual Lua set in text (LANGUAGE §5, §9): the spelling a doc constructor built, read as
 * the same visual written in a paragraph is, under its own Source, by
 * litryn_typography_anchored_object, so a generated object and its source twin are one object by
 * construction; a refusal there stands at the call. Its picture is drawn by the graph read after
 * Lua in text ran. */
litryn_result litryn_typography_generated_object(builder *b, const litryn_content_value *value,
                                                 litryn_content_handle node, shape *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_content_handle text;
    const unsigned char *picture = NULL;
    size_t picture_length = 0;
    TRY(litryn_content_child(value, node, 0, &text));
    TRY(litryn_content_bytes(value, text, &picture, &picture_length));
    static const char head[] = "\\paginate{";
    static const char tail[] = "}";
    if (picture_length > SIZE_MAX - sizeof(head) - sizeof(tail))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    litryn_vector spelled;
    TRY(litryn_vector_init(&spelled, b->result->allocator, 1, 1));
    litryn_result status = litryn_vector_append(&spelled, head, sizeof(head) - 1);
    if (status == LITRYN_OK && picture_length)
    {
        status = litryn_vector_append(&spelled, picture, picture_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(&spelled, tail, sizeof(tail) - 1);
    }
    litryn_library_fragment fragment = {0};
    const litryn_source_id id = {0x6f626a74u};
    if (status == LITRYN_OK)
    {
        status = litryn_library_fragment_parse(b->result->allocator, spelled.data, spelled.length,
                                               id, &fragment);
    }
    litryn_vector_destroy(&spelled);
    TRY(status);
    /* The paginate the spelling stands in, its body, and the visual in its one paragraph. */
    litryn_authored_handle at = none;
    litryn_authored_node_info info = {0};
    bool body = false;
    if (fragment.valid)
    {
        status = litryn_authored_result_root_content(fragment.authored, &at);
    }
    for (size_t depth = 0; fragment.valid && status == LITRYN_OK && depth < 6; ++depth)
    {
        status = litryn_authored_result_node(fragment.authored, at, &info);
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && body)
        {
            break;
        }
        litryn_authored_handle next = none;
        for (size_t i = 0;
             status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
             i < info.entry_count;
             ++i)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(fragment.authored, at, i, &entry);
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                next = entry.target;
                body = true;
            }
        }
        if (status == LITRYN_OK && !litryn_authored_handle_is_valid(next) && info.child_count)
        {
            status = litryn_authored_result_child(fragment.authored, at, 0, &next);
        }
        at = next;
        info = (litryn_authored_node_info){0};
        if (!litryn_authored_handle_is_valid(at))
        {
            break;
        }
    }
    if (status == LITRYN_OK && info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        status = structure_error(b, none);
    }
    const litryn_typography_request swapped = spelling_request(b, &fragment, id);
    const litryn_typography_request *saved = b->request;
    if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
    {
        b->request = &swapped;
        b->generated_picture = true;
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(fragment.authored, at, &construct);
        bool placed_use = false;
        if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_NONE)
        {
            status = litryn_typography_artwork_use(b, at, &placed_use);
        }
        if (status == LITRYN_OK)
        {
            status = construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED || placed_use
                         ? litryn_typography_anchored_object(b, at, placed_use, out)
                         : structure_error(b, at);
        }
        /* Its alternative text, which tags read from its context: a Figure when it says what
         * the picture shows, else decoration, as written in text (LANGUAGE §5). */
        litryn_authored_handle alt = none;
        if (status == LITRYN_OK && b->resolution.outcome == LITRYN_TYPOGRAPHY_RESOLVED)
        {
            out->semantic = LITRYN_TYPOGRAPHY_SEMANTIC_OBJECT;
            litryn_authored_handle described = none;
            status =
                litryn_semantic_described(fragment.source, id, fragment.authored, at, &described);
            status = status == LITRYN_OK
                         ? litryn_semantic_option_value(fragment.source, id, fragment.authored,
                                                        described, "alt", &alt)
                         : status;
        }
        litryn_vector_clear(&b->figure_alt);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(alt))
        {
            size_t read = 0;
            bool valid = false;
            status = litryn_authored_decode_string(fragment.source, id, fragment.authored, alt,
                                                   b->budget, &b->figure_alt, &read, &valid);
            out->semantic_text = (const unsigned char *)b->figure_alt.data;
            out->semantic_text_length = b->figure_alt.length;
            if (!out->semantic_text)
            {
                static const unsigned char empty[1] = {0};
                out->semantic_text = empty; /* Stated, and empty. */
            }
        }
        b->request = saved;
        b->generated_picture = false;
        if (b->resolution.outcome != LITRYN_TYPOGRAPHY_RESOLVED)
        {
            b->resolution.subject = none; /* At the call, not in the spelling. */
        }
    }
    litryn_library_fragment_destroy(&fragment);
    return status;
}
