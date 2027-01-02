/* Objects declared: library frames, object styles, frames, paths, edges, corners, wraps,
 * graphics, library merges, uses and images. */
#include "authored_value.h"
#include "color_value.h"
#include "library.h"
#include "litryn/vector.h"
#include "pdf.h"
#include "presentation_value.h"
#include "publishing_internal.h"
#include <limits.h>
#include <string.h>

/* `over`'s written edges laid on `under`'s. */
static void edges_over(litryn_publishing_edges *under, const litryn_publishing_edges *over)
{
    for (size_t e = 0; e < LITRYN_PUBLISHING_EDGE_COUNT; ++e)
    {
        if ((over->set >> e) & 1u)
        {
            under->v[e] = over->v[e];
        }
    }
    under->set |= over->set;
}

/* An object's `inset:` or `wrap-gap:` over the values its styles give under it
 * (litryn_publish_object_layers, option `at` of `stack`'s): each merged by name with the one under
 * it, the object's (`out`, read) last. */
static litryn_result edges_under(collector *c, const litryn_publish_object_stack *stack, size_t at,
                                 bool inset, litryn_publishing_edges *out)
{
    litryn_vector layers;
    TRY(litryn_vector_init(&layers, c->model->allocator, sizeof(litryn_publish_layer),
                           _Alignof(litryn_publish_layer)));
    litryn_result status =
        litryn_publish_object_layers(c, stack, at, inset ? "inset" : "wrap-gap", &layers);
    litryn_publishing_edges merged = {0};
    const litryn_publish_layer *under = layers.data;
    for (size_t i = 0; status == LITRYN_OK && i < layers.length; ++i)
    {
        litryn_publishing_wrap one = {0};
        if (under[i].library != SIZE_MAX)
        {
            const litryn_publishing_style *style =
                (const litryn_publishing_style *)c->model->styles.data + under[i].library;
            const litryn_publishing_style_object *row =
                (const litryn_publishing_style_object *)c->model->style_objects.data +
                style->object - 1;
            one.gap = inset ? row->inset : row->wrap.gap;
        }
        else if (inset)
        {
            litryn_authored_origin origins[4];
            status = litryn_publish_box_inset(c, under[i].value, &one.gap, origins);
        }
        else
        {
            status =
                litryn_publish_wrap_parts(c, under[i].value, litryn_authored_handle_null(), &one);
        }
        edges_over(&merged, &one.gap);
    }
    if (status == LITRYN_OK && layers.length)
    {
        edges_over(&merged, out);
        *out = merged;
    }
    litryn_vector_destroy(&layers);
    return status;
}

litryn_result litryn_publish_frame_inset(collector *c, litryn_authored_handle written,
                                         size_t library, const litryn_publish_object_stack *stack,
                                         size_t option, litryn_quantity_length insets[4],
                                         litryn_authored_origin values[4],
                                         litryn_authored_origin *whole)
{
    litryn_publishing_edges edges = {0};
    if (library != SIZE_MAX)
    {
        edges =
            ((const litryn_publishing_style_object *)c->model->style_objects.data)[library].inset;
    }
    else if (litryn_authored_handle_is_valid(written))
    {
        litryn_authored_origin origins[4];
        TRY(litryn_publish_box_inset(c, written, &edges, origins));
        TRY(litryn_publish_whole(c, written, whole));
        for (size_t e = 0; e < 4; ++e)
        {
            if ((edges.set >> e) & 1u)
            {
                values[e] = origins[e];
            }
        }
    }
    else
    {
        return LITRYN_OK;
    }
    TRY(edges_under(c, stack, option, true, &edges));
    for (size_t e = 0; e < 4; ++e)
    {
        if ((edges.set >> e) & 1u)
        {
            insets[e] = edges.v[e];
        }
    }
    return LITRYN_OK;
}

/* A library style's gutter and columns (litryn_publish_style_object; objects[0] and [1] as
 * litryn_publish_object_style gives them) over what a frame reads. */
static void library_frame(const collector *c, const size_t objects[2], litryn_publishing_frame *f)
{
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    if (objects[0] != SIZE_MAX)
    {
        f->lengths[LITRYN_PUBLISHING_GUTTER] = rows[objects[0]].gutter;
    }
    if (objects[1] != SIZE_MAX)
    {
        f->columns = rows[objects[1]].columns;
    }
}

/* A path frame's options (LANGUAGE §5): `path-side`, `path-align`, `path-effect`,
 * `path-start` and `path-end`, in that order in v, each binding kept for the inspector. */
litryn_result litryn_publish_path_options(collector *c, litryn_authored_handle h,
                                          const litryn_authored_handle v[5],
                                          litryn_publishing_frame *f)
{
    static const char *const names[5] = {"path-side", "path-align", "path-effect", "path-start",
                                         "path-end"};
    for (size_t k = 0; k < 5; ++k)
    {
        if (litryn_authored_handle_is_valid(v[k]))
        {
            f->path_written = true;
            litryn_authored_origin unused;
            TRY(litryn_publish_field_binding(c, h, names[k], &unused, &f->path_bindings[k]));
        }
    }
    /* Each word's value is its place in its list. */
    static const char *const allowed[3][5] = {{"top", "bottom", NULL, NULL, NULL},
                                              {"baseline", "center", "ascender", "descender", NULL},
                                              {"rainbow", "skew", "ribbon", "stair", "gravity"}};
    for (size_t k = 0; k < 3; ++k)
    {
        if (!litryn_authored_handle_is_valid(v[k]))
        {
            continue;
        }
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, v[k], &spelled));
        litryn_authored_node_info n;
        TRY(node(c, v[k], &n));
        const char *word = "";
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, v[k], &word));
        }
        size_t chosen = 5;
        for (size_t j = 0; j < 5 && chosen == 5; ++j)
        {
            chosen = allowed[k][j] && !strcmp(word, allowed[k][j]) ? j : chosen;
        }
        if (chosen == 5)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_FRAME_ALONG);
        }
        if (k == 0)
        {
            f->path_bottom = chosen == 1;
        }
        else if (k == 1)
        {
            f->path_align = (unsigned char)chosen;
        }
        else
        {
            f->path_effect = (unsigned char)chosen;
        }
    }
    for (size_t k = 0; k < 2; ++k)
    {
        if (!litryn_authored_handle_is_valid(v[3 + k]))
        {
            continue;
        }
        TRY(litryn_publish_whole(c, v[3 + k], &f->path_origins[k]));
        TRY(litryn_publish_length(c, v[3 + k], &f->path_lengths[k]));
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = f->path_lengths[k]};
        if (!litryn_quantity_is_valid(q) || q.as.length.em.numerator ||
            q.as.length.absolute.negative)
        {
            return hinted(c, f->path_origins[k], LITRYN_PUBLISHING_HINT_FRAME_ALONG);
        }
        f->path_set[k] = true;
    }
    return LITRYN_OK;
}

static bool on_page(const collector *c);

/* Whether an option is an object style's property (LANGUAGE §6): the box's but `box-width`,
 * the object class's, and `overprint`, which text and drawn shapes both read. */
bool litryn_publish_object_property(const char *name)
{
    const litryn_property_class k =
        litryn_property_class_of((const unsigned char *)name, strlen(name));
    return (k == LITRYN_PROPERTY_BOX && strcmp(name, "box-width")) || k == LITRYN_PROPERTY_OBJECT ||
           !strcmp(name, "overprint") || !strcmp(name, "label-style");
}

/* Which of fill, stroke and corner (0 to 2) `name` is, or 3 for another property. */
static unsigned paint_slot(const char *name)
{
    return !strcmp(name, "fill")     ? 0u
           : !strcmp(name, "stroke") ? 1u
           : !strcmp(name, "corner") ? 2u
                                     : 3u;
}

static unsigned object_part(const char *name)
{
    unsigned k = 0;
    while (k < LITRYN_PUBLISHING_OBJECT_PARTS && strcmp(object_parts[k], name))
    {
        ++k;
    }
    return k;
}

/* The value the style `at` or a style it builds on gives `name`, nearest first, or null. A
 * library's styles hold no handle into this source: where the nearest that sets `name` is one,
 * *library is its row (fill, stroke and corner, read in the library's names, are its merged
 * `paint_box`, merge_style_paint; its other object properties its merged `object`,
 * merge_style_object), else SIZE_MAX. */
/* The value the style `at` itself gives `name` (not a style it builds on): *out its handle, or
 * *library `at` when it is a library's that sets it (chain_value); else null and SIZE_MAX. */
static litryn_result style_value(collector *c, size_t at, const char *name,
                                 litryn_authored_handle *out, size_t *library)
{
    *out = litryn_authored_handle_null();
    *library = SIZE_MAX;
    TRY(litryn_publish_style_fact(c, at, STYLE_BEYOND_TEXT));
    const litryn_publishing_style *s = (const litryn_publishing_style *)c->model->styles.data + at;
    static const unsigned box[3] = {LITRYN_PUBLISHING_BOX_FILL, LITRYN_PUBLISHING_BOX_STROKE,
                                    LITRYN_PUBLISHING_BOX_CORNER};
    const unsigned slot = paint_slot(name);
    if (s->library && slot < 3 && s->paint_box && (s->library->box_set & (1u << box[slot])))
    {
        *library = at;
        return LITRYN_OK;
    }
    const unsigned part = object_part(name);
    if (s->library && slot == 3 && part < LITRYN_PUBLISHING_OBJECT_PARTS && s->object &&
        (((const litryn_publishing_style_object *)c->model->style_objects.data)[s->object - 1].set &
         (1u << part)))
    {
        *library = at;
        return LITRYN_OK;
    }
    if (s->library || !litryn_authored_handle_is_valid(s->call))
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info call;
    TRY(node(c, s->call, &call));
    for (size_t i = 0; i < call.entry_count; ++i)
    {
        litryn_authored_entry e;
        litryn_authored_node_info target;
        TRY(litryn_authored_result_entry(c->authored, s->call, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, e.target, &target));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *key = "";
        TRY(litryn_publish_option_key(c, e.target, &key));
        if (!strcmp(key, name))
        {
            return litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, out);
        }
    }
    return LITRYN_OK;
}

/* The value the style `at` or a style it builds on gives `name`, nearest first, or null. A
 * library's styles hold no handle into this source: where the nearest that sets `name` is one,
 * *library is its row (fill, stroke and corner, read in the library's names, are its merged
 * `paint_box`, merge_style_paint; its other object properties its merged `object`,
 * merge_style_object), else SIZE_MAX. */
static litryn_result chain_value(collector *c, size_t at, const char *name,
                                 litryn_authored_handle *out, size_t *library)
{
    *out = litryn_authored_handle_null();
    *library = SIZE_MAX;
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t steps = 0; at != SIZE_MAX && steps < c->model->styles.length; ++steps)
    {
        TRY(style_value(c, at, name, out, library));
        if (litryn_authored_handle_is_valid(*out) || *library != SIZE_MAX)
        {
            return LITRYN_OK;
        }
        at = styles[at].base_id[0] ? find(&c->model->styles, styles[at].base_id) : SIZE_MAX;
    }
    return LITRYN_OK;
}

/* Whether the style `from` builds on `to` through `base:`. */
static bool style_derives(collector *c, size_t from, size_t to)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    /* No chain without a cycle is longer than the styles there are. */
    for (size_t steps = 0; from != SIZE_MAX && steps < c->model->styles.length; ++steps)
    {
        from = styles[from].base_id[0] ? find(&c->model->styles, styles[from].base_id) : SIZE_MAX;
        if (from == to)
        {
            return true;
        }
    }
    return false;
}

/* A wrap an object takes from a style (LANGUAGE §6: wrap options are object-style
 * properties): where the object wraps nothing (litryn_publish_wrap_reaches) a styled `wrap` is
 * ignored, as a property an element lacks is, and a styled `wrap-gap` or `wrap-side` applies only
 * beside a `wrap`, its own or its style's; the object's own options are read as written. */
static void styled_wrap(const collector *c, const char *const *names, size_t count,
                        litryn_authored_handle *v, litryn_u64 *styled, size_t *objects)
{
    size_t at[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
    static const char *const wraps[3] = {"wrap", "wrap-gap", "wrap-side"};
    for (size_t k = 0; k < count && k < 64; ++k)
    {
        for (size_t w = 0; w < 3; ++w)
        {
            at[w] = !strcmp(names[k], wraps[w]) ? k : at[w];
        }
    }
    if (at[0] == SIZE_MAX)
    {
        return;
    }
    const litryn_u64 from_style = (*styled >> at[0]) & 1u;
    const bool given = litryn_authored_handle_is_valid(v[at[0]]) || objects[at[0]] != SIZE_MAX;
    const bool dropped = !given || (from_style && !litryn_publish_wrap_reaches(c));
    for (size_t w = 0; dropped && w < 3; ++w)
    {
        if (at[w] != SIZE_MAX && ((*styled >> at[w]) & 1u))
        {
            v[at[w]] = litryn_authored_handle_null();
            objects[at[w]] = SIZE_MAX;
            *styled &= ~((litryn_u64)1 << at[w]);
        }
    }
}

bool litryn_publish_wrap_family(const char *key)
{
    return !strcmp(key, "wrap") || !strcmp(key, "wrap-gap") || !strcmp(key, "wrap-side");
}

/* Whether option `name` is a record of named parts, or a short form of one, that merges by name
 * with a style's (LANGUAGE "Records and lines"); every other option takes the nearest value. */
static bool merges_by_name(const char *name)
{
    return !strcmp(name, "stroke") || !strcmp(name, "corner") || !strcmp(name, "inset") ||
           !strcmp(name, "wrap-gap") || !strcmp(name, "shadow") || !strcmp(name, "glow");
}

/* A wrap option a document style's chain from `at` gives an object that wraps (styled_wrap kept
 * it): the option as written that supplied it is read (style_warnings), as chain_value finds it,
 * and every one under it of an option merging by name. A wrap only an object written in text or a
 * figure takes is read by none, so no use applies it. */
static litryn_result wrap_supplied(collector *c, size_t at, const char *name)
{
    TRY(litryn_publish_style_mark_room(c));
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t steps = 0; at != SIZE_MAX && steps < c->model->styles.length; ++steps)
    {
        const litryn_publishing_style *s = styles + at;
        if (s->library || !litryn_authored_handle_is_valid(s->call))
        {
            return LITRYN_OK;
        }
        litryn_authored_node_info call;
        TRY(node(c, s->call, &call));
        for (size_t i = 0; i < call.entry_count; ++i)
        {
            litryn_authored_entry e;
            litryn_authored_node_info target;
            TRY(litryn_authored_result_entry(c->authored, s->call, i, &e));
            if (omitted(c, e.target))
            {
                continue;
            }
            TRY(node(c, e.target, &target));
            if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || target.kind != LITRYN_AUTHORED_BINDING)
            {
                continue;
            }
            const char *key = "";
            TRY(litryn_publish_option_key(c, e.target, &key));
            if (!strcmp(key, name))
            {
                TRY(litryn_publish_style_fact(c, at, i));
                if (!merges_by_name(name))
                {
                    return LITRYN_OK;
                }
                break;
            }
        }
        at = s->base_id[0] ? find(&c->model->styles, s->base_id) : SIZE_MAX;
    }
    return LITRYN_OK;
}

/* An object's style (LANGUAGE §6): each object-style property among `names` the object does
 * not write takes its own `style:`'s (names[style_slot], through its `base:` chain), else the
 * `for: \\command` styles' (the document's, a later declaration first; one built on another
 * refines it, two unrelated ones setting it are problem 3169). Bit k of *styled says names[k]
 * came from a style: its value is the style's, located there, and no editor writes it in place. */
/* The `for:` style of `command` giving option `name` (LANGUAGE §9): the document's, then a
 * library's below them; the most derived of those that do, two unrelated ones refused at the
 * object. *chosen is its row, else SIZE_MAX; *value and *supplied as chain_value's. */
static litryn_result for_style(collector *c, litryn_authored_handle h, const char *command,
                               const char *name, size_t *chosen, litryn_authored_handle *value,
                               size_t *supplied)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    *chosen = SIZE_MAX;
    *value = litryn_authored_handle_null();
    *supplied = SIZE_MAX;
    for (int pass = 0; pass < 2 && *chosen == SIZE_MAX; ++pass)
    {
        for (size_t i = c->model->styles.length; i-- > 0;)
        {
            if (strcmp(styles[i].for_command, command) || !styles[i].library != !pass)
            {
                continue;
            }
            litryn_authored_handle found;
            size_t from;
            TRY(chain_value(c, i, name, &found, &from));
            if (!litryn_authored_handle_is_valid(found) && from == SIZE_MAX)
            {
                continue;
            }
            if (*chosen == SIZE_MAX || style_derives(c, i, *chosen))
            {
                *chosen = i;
                *value = found;
                *supplied = from;
            }
            else if (!style_derives(c, *chosen, i))
            {
                litryn_authored_origin at;
                TRY(litryn_publish_whole(c, h, &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_STYLES_CONFLICT);
            }
        }
    }
    return LITRYN_OK;
}

/* Every value the style `at` or a style it builds on gives `name`, appended to `out`
 * (litryn_publish_layer) farthest first. */
static litryn_result chain_values(collector *c, size_t at, const char *name, litryn_vector *out)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    const size_t first = out->length;
    for (size_t steps = 0; at != SIZE_MAX && steps < c->model->styles.length; ++steps)
    {
        litryn_publish_layer layer;
        TRY(style_value(c, at, name, &layer.value, &layer.library));
        if (litryn_authored_handle_is_valid(layer.value) || layer.library != SIZE_MAX)
        {
            TRY(litryn_vector_append(out, &layer, 1));
        }
        at = styles[at].base_id[0] ? find(&c->model->styles, styles[at].base_id) : SIZE_MAX;
    }
    litryn_publish_layer *layers = out->data;
    for (size_t i = first, j = out->length; i + 1 < j; ++i, --j)
    {
        const litryn_publish_layer swap = layers[i];
        layers[i] = layers[j - 1];
        layers[j - 1] = swap;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_object_layers(collector *c, const litryn_publish_object_stack *stack,
                                           size_t k, const char *name, litryn_vector *out)
{
    litryn_vector_clear(out);
    if (k >= 64)
    {
        return LITRYN_OK;
    }
    if (stack->chosen[k] != SIZE_MAX)
    {
        TRY(chain_values(c, stack->chosen[k], name, out));
    }
    if (stack->own != SIZE_MAX)
    {
        TRY(chain_values(c, stack->own, name, out));
    }
    if (!((stack->own_written >> k) & 1u) && out->length)
    {
        --out->length; /* The value the object takes. */
    }
    return LITRYN_OK;
}

/* Whether a style gives `command` the property `name`: the object's own, `own` (SIZE_MAX for
 * none), or any `for: \\command` style. */
static litryn_result style_gives(collector *c, size_t own, const char *command, const char *name,
                                 bool *out)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = 0; !*out && i < c->model->styles.length; ++i)
    {
        if (i != own && strcmp(styles[i].for_command, command))
        {
            continue;
        }
        litryn_authored_handle value;
        size_t supplied;
        TRY(chain_value(c, i, name, &value, &supplied));
        *out = litryn_authored_handle_is_valid(value) || supplied != SIZE_MAX;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_object_style(collector *c, litryn_authored_handle h,
                                          const char *command, const char *const *names,
                                          size_t count, size_t style_slot,
                                          litryn_authored_handle *v, litryn_u64 *styled,
                                          size_t library[3], size_t *objects,
                                          litryn_publish_object_stack *stack)
{
    *styled = 0;
    litryn_publish_asks_styles(c);
    if (library)
    {
        library[0] = library[1] = library[2] = 0;
    }
    for (size_t k = 0; k < count; ++k)
    {
        objects[k] = SIZE_MAX;
    }
    size_t own = SIZE_MAX;
    if (style_slot < count && litryn_authored_handle_is_valid(v[style_slot]))
    {
        const char *id = "";
        TRY(litryn_publish_whole(c, v[style_slot], &c->report.origin));
        TRY(litryn_publish_qualified_symbol(c, v[style_slot], &id));
        own = find(&c->model->styles, id);
        if (own == SIZE_MAX)
        {
            return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN);
        }
        /* A style applying nothing to the object is refused at its name (LANGUAGE §6; 3280),
         * in the document's own bytes; what it applies is marked read (style_warnings), and what
         * the object lacks is ignored here. */
        if (!c->generating && !c->module && c->model->id.value != 0x76697375u)
        {
            TRY(litryn_vector_append(&c->model->object_read, &h, 1));
            bool any = false;
            TRY(litryn_publish_style_applies(c, own, 0, NULL, names, count, &any));
            if (!any)
            {
                return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_STYLE_APPLIES_NOTHING);
            }
        }
    }
    const litryn_publishing_style *styles = c->model->styles.data;
    size_t supplier[64];
    size_t under[64];
    if (stack)
    {
        stack->own = own;
        stack->own_written = 0;
        stack->wraps = 0;
    }
    for (size_t k = 0; k < count && k < 64; ++k)
    {
        supplier[k] = under[k] = SIZE_MAX;
        const bool written = litryn_authored_handle_is_valid(v[k]);
        const bool merges = stack && merges_by_name(names[k]);
        if (stack)
        {
            stack->chosen[k] = SIZE_MAX;
            stack->own_written |= (litryn_u64)written << k;
        }
        if ((written && !merges) || !litryn_publish_object_property(names[k]))
        {
            continue;
        }
        litryn_authored_handle found = litryn_authored_handle_null();
        size_t from_library = SIZE_MAX;
        if (own != SIZE_MAX)
        {
            TRY(chain_value(c, own, names[k], &found, &from_library));
        }
        /* The document's `for:` styles, then a library's, below them (LANGUAGE §9): what the
         * object takes when nothing nearer gives it, and what a record merging by name lies
         * over. */
        size_t chosen = SIZE_MAX;
        size_t chosen_library = SIZE_MAX;
        litryn_authored_handle given = litryn_authored_handle_null();
        if (merges || (!litryn_authored_handle_is_valid(found) && from_library == SIZE_MAX))
        {
            TRY(for_style(c, h, command, names[k], &chosen, &given, &chosen_library));
        }
        if (stack)
        {
            stack->chosen[k] = chosen;
        }
        if (merges)
        {
            under[k] = own != SIZE_MAX &&
                               (litryn_authored_handle_is_valid(found) || from_library != SIZE_MAX)
                           ? own
                           : SIZE_MAX;
        }
        if (written)
        {
            continue; /* The object's own, over what its styles give (litryn_publish_object_layers).
                       */
        }
        v[k] = given;
        supplier[k] = chosen;
        if (litryn_authored_handle_is_valid(found) || from_library != SIZE_MAX)
        {
            v[k] = found;
            chosen_library = from_library;
            supplier[k] = own;
        }
        if (chosen_library != SIZE_MAX)
        {
            /* A library style's paint, or its other object property, as its library read it:
             * the caller lays it over (litryn_publish_library_paint, library_frame and the like).
             */
            const unsigned slot = paint_slot(names[k]);
            if (slot < 3 && library)
            {
                library[slot] = styles[chosen_library].paint_box;
            }
            else if (slot == 3)
            {
                objects[k] = styles[chosen_library].object - 1;
            }
            *styled |= (litryn_u64)1 << k;
        }
        if (litryn_authored_handle_is_valid(v[k]))
        {
            *styled |= (litryn_u64)1 << k;
        }
    }
    styled_wrap(c, names, count, v, styled, objects);
    for (size_t k = 0; stack && k < count && k < 64; ++k)
    {
        const unsigned option = !strcmp(names[k], "wrap")       ? LITRYN_PUBLISHING_STYLED_WRAP
                                : !strcmp(names[k], "wrap-gap") ? LITRYN_PUBLISHING_STYLED_WRAP_GAP
                                : !strcmp(names[k], "wrap-side")
                                    ? LITRYN_PUBLISHING_STYLED_WRAP_SIDE
                                    : 0u;
        bool given = (*styled >> k) & 1u;
        if (option && !given && ((stack->own_written >> k) & 1u))
        {
            TRY(style_gives(c, own, command, names[k], &given));
        }
        stack->wraps |= (unsigned char)(given ? option : 0u);
    }
    /* An object drawn in text (drawn_site) or a use written there wraps nothing, whatever its
     * owner. */
    const bool judged = !c->generating && !c->module && !c->drawn_text && !c->use_in_text &&
                        c->model->id.value != 0x76697375u;
    for (size_t k = 0; judged && k < count && k < 64; ++k)
    {
        if (!litryn_publish_wrap_family(names[k]))
        {
            continue;
        }
        if (supplier[k] != SIZE_MAX && ((*styled >> k) & 1u))
        {
            TRY(wrap_supplied(c, supplier[k], names[k]));
        }
        /* A style's record under the object's, or under a nearer style's, merges with it. */
        const bool merged = stack && ((stack->own_written >> k) & 1u || ((*styled >> k) & 1u));
        if (merged && under[k] != SIZE_MAX && under[k] != supplier[k])
        {
            TRY(wrap_supplied(c, under[k], names[k]));
        }
        if (merged && stack->chosen[k] != SIZE_MAX && stack->chosen[k] != supplier[k])
        {
            TRY(wrap_supplied(c, stack->chosen[k], names[k]));
        }
    }
    return LITRYN_OK;
}

/* Clears each origin that lies in a style's declaration: a value an object takes from its style
 * is no option of the object, so an editor adds the object's own rather than rewrite the style. */
static void unstyle(collector *c, litryn_authored_origin *origins, size_t count)
{
    const litryn_publishing_style *styles = c->model->styles.data;
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t s = 0; origins[i].length && s < c->model->styles.length; ++s)
        {
            const litryn_authored_origin d = styles[s].declaration;
            if (!styles[s].library && d.source_entry == origins[i].source_entry &&
                origins[i].start >= d.start && origins[i].start < d.start + d.length)
            {
                origins[i] = (litryn_authored_origin){0};
            }
        }
    }
}

/* Whether any of `count` bindings is written. */
static bool written_any(const litryn_authored_origin *bindings, size_t count)
{
    bool any = false;
    for (size_t k = 0; k < count; ++k)
    {
        any |= bindings[k].length != 0;
    }
    return any;
}

/* Whether a line written `value` with its record's `bindings` writes its paint: a part of its
 * record, or a bare paint. */
static bool writes_paint(litryn_authored_origin value, const litryn_authored_origin *bindings)
{
    return written_any(bindings, LITRYN_LINE_PARTS) ? bindings[0].length != 0 : value.length != 0;
}

/* The parts of `g` its style gives (litryn_publishing_graphic's styled_parts): what `written`, its
 * paint with every origin, writes and `g`, its own after unstyle, does not. */
static unsigned short styled_parts_of(const litryn_publishing *m,
                                      const litryn_publishing_graphic *written,
                                      const litryn_publishing_graphic *g)
{
    const litryn_publishing_part_view had = parts_of(m, written);
    const litryn_publishing_part_view own = parts_of(m, g);
    unsigned bits = 0;
    if (written->color_value.length && !g->color_value.length)
    {
        bits |= LITRYN_PUBLISHING_STYLED_PART_FILL;
    }
    if (written->edges && g->edges)
    {
        const litryn_publishing_stroke_edge *was =
            ((const litryn_publishing_stroke_edges *)m->box_edges.data)[written->edges - 1].edge;
        const litryn_publishing_stroke_edge *is =
            ((const litryn_publishing_stroke_edges *)m->box_edges.data)[g->edges - 1].edge;
        for (unsigned k = 0; k < 4; ++k)
        {
            if (!was[k].binding.length)
            {
                continue;
            }
            const bool whole = !is[k].binding.length;
            if (whole || (writes_paint(was[k].value, was[k].bindings) &&
                          !writes_paint(is[k].value, is[k].bindings)))
            {
                bits |= (unsigned)LITRYN_PUBLISHING_STYLED_PART_EDGE_PAINT << k;
            }
            if (whole || (was[k].bindings[1].length && !is[k].bindings[1].length))
            {
                bits |= (unsigned)LITRYN_PUBLISHING_STYLED_PART_EDGE_WIDTH << k;
            }
        }
    }
    else if (written->stroke_value.length)
    {
        const bool whole = !g->stroke_value.length;
        if (whole || (writes_paint(written->stroke_value, had.line->bindings) &&
                      !writes_paint(g->stroke_value, own.line->bindings)))
        {
            bits |= LITRYN_PUBLISHING_STYLED_PART_PAINT;
        }
        if (whole || (had.line->bindings[1].length && !own.line->bindings[1].length))
        {
            bits |= LITRYN_PUBLISHING_STYLED_PART_WIDTH;
        }
    }
    if (had.corner->value.length)
    {
        /* A corner its own record leaves out, which the style's record or one length gives. */
        const litryn_publishing_corner_part *is = own.corner;
        const bool record = written_any(is->bindings, 4);
        for (unsigned k = 0; k < 4; ++k)
        {
            const litryn_quantity_length r = is->corner.radius[k];
            if (!is->value.length ||
                (record && !is->bindings[k].length &&
                 (had.corner->bindings[k].length || r.absolute.numerator || r.em.numerator)))
            {
                bits |= (unsigned)LITRYN_PUBLISHING_STYLED_PART_CORNER << k;
            }
        }
    }
    return (unsigned short)bits;
}

/* unstyle over every origin a drawn shape's or frame's paint keeps (its parts' rows made), first
 * keeping the paint as written in its style among the styled paints (its edges' and parts' rows
 * copied), and which of its fill, stroke and corner the style gives: an editor's change of one of
 * those is planned over the style's value and written as the object's own option. */
litryn_result litryn_publish_unstyle_graphic(collector *c, litryn_publishing_graphic *g)
{
    litryn_publishing_graphic written = *g;
    if (g->edges)
    {
        const litryn_publishing_stroke_edges row =
            ((const litryn_publishing_stroke_edges *)c->model->box_edges.data)[g->edges - 1];
        TRY(litryn_vector_append(&c->model->box_edges, &row, 1));
        written.edges = c->model->box_edges.length;
    }
    {
        litryn_publishing_parts held;
        litryn_publish_parts_held(c->model, g, &held);
        TRY(litryn_publish_part_rows(c->model, &held, &written));
    }
    TRY(litryn_vector_append(&c->model->styled_paints, &written, 1));
    g->styled = c->model->styled_paints.length;
    /* Its own rows (none shared but the neutral, whose origins are empty). */
    litryn_publishing_line_part *line =
        g->line_part ? (litryn_publishing_line_part *)c->model->line_parts.data + g->line_part - 1
                     : NULL;
    litryn_publishing_corner_part *corner =
        g->corner_part
            ? (litryn_publishing_corner_part *)c->model->corner_parts.data + g->corner_part - 1
            : NULL;
    if (corner)
    {
        unstyle(c, corner->bindings, 4);
        unstyle(c, corner->parts, 4);
    }
    unstyle(c, g->origins + 4, 1);
    unstyle(c, &g->color_value, 1);
    unstyle(c, &g->stroke_value, 1);
    if (line)
    {
        unstyle(c, line->bindings, LITRYN_LINE_PARTS);
        unstyle(c, line->parts, LITRYN_LINE_PARTS);
    }
    const bool corner_written = corner && corner->value.length;
    if (corner)
    {
        unstyle(c, &corner->value, 1);
    }
    unstyle(c, &g->overprint_value, 1);
    unstyle(c, &g->overprint_binding, 1);
    if (g->edges)
    {
        litryn_publishing_stroke_edges *edges =
            (litryn_publishing_stroke_edges *)c->model->box_edges.data + g->edges - 1;
        for (size_t k = 0; k < 4; ++k)
        {
            unstyle(c, &edges->edge[k].value, 1);
            unstyle(c, &edges->edge[k].binding, 1);
            unstyle(c, edges->edge[k].bindings, LITRYN_LINE_PARTS);
            unstyle(c, edges->edge[k].parts, LITRYN_LINE_PARTS);
        }
    }
    g->styled_options |=
        (unsigned char)((written.color_value.length && !g->color_value.length
                             ? LITRYN_PUBLISHING_STYLED_FILL
                             : 0u) |
                        (written.stroke_value.length && !g->stroke_value.length
                             ? LITRYN_PUBLISHING_STYLED_STROKE
                             : 0u) |
                        (corner_written && !corner->value.length ? LITRYN_PUBLISHING_STYLED_CORNER
                                                                 : 0u));
    g->styled_parts = styled_parts_of(
        c->model, (const litryn_publishing_graphic *)c->model->styled_paints.data + g->styled - 1,
        g);
    return LITRYN_OK;
}

/* What a library's style gives a frame or drawn shape (LANGUAGE §6, §9): its fill, stroke or
 * corner as the library read it in its own names (library[k], one more than the merged row in the
 * frame paints, from litryn_publish_object_style), laid over what the object reads; a line's stroke
 * is its `rgb`. Its origins stay empty and its bit in `styled_options` is set, so an editor writes
 * the object's own option. A stroke by edge is a box's only: elsewhere it is refused at the
 * object's `style:`, or the object itself where a `for:` style gives it. */
litryn_result litryn_publish_library_paint(collector *c, litryn_authored_handle h,
                                           const size_t library[3], unsigned accepted, bool box,
                                           litryn_publishing_graphic *g,
                                           litryn_publishing_parts *parts)
{
    const litryn_publishing_graphic *rows = c->model->frame_paints.data;
    if (library[0])
    {
        const litryn_publishing_graphic *from = rows + library[0] - 1;
        g->paints = (unsigned char)((g->paints & ~LITRYN_PUBLISHING_FILLED) |
                                    (from->paints & LITRYN_PUBLISHING_FILLED));
        memcpy(g->rgb, from->rgb, sizeof(g->rgb));
        g->ink = from->ink;
        parts->gradients.fill = parts_of(c->model, from).gradients->fill;
        g->fill_name = 0;
        g->styled_options |= LITRYN_PUBLISHING_STYLED_FILL;
        g->styled_parts |= LITRYN_PUBLISHING_STYLED_PART_FILL;
    }
    if (library[1])
    {
        const litryn_publishing_graphic from = rows[library[1] - 1];
        if (from.edges && (!box || g->kind != LITRYN_PUBLISHING_RECTANGLE))
        {
            litryn_authored_origin at;
            litryn_authored_origin binding;
            TRY(litryn_publish_field_binding(c, h, "style", &at, &binding));
            if (!at.length)
            {
                TRY(litryn_publish_whole(c, h, &at));
            }
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EDGE);
        }
        const bool line = g->kind == LITRYN_PUBLISHING_LINE;
        const litryn_publishing_part_view given = parts_of(c->model, &from);
        g->paints = (unsigned char)((g->paints & ~LITRYN_PUBLISHING_STROKED) |
                                    (from.paints & LITRYN_PUBLISHING_STROKED));
        memcpy(line ? g->rgb : g->stroke_rgb, from.stroke_rgb, sizeof(g->rgb));
        *(line ? &g->ink : &g->stroke_ink) = from.stroke_ink;
        *(line ? &parts->gradients.fill : &parts->gradients.stroke) = given.gradients->stroke;
        parts->line.line = given.line->line;
        litryn_publishing_line_takes(&parts->line.line, accepted);
        g->lengths[4] = from.lengths[4];
        g->edges = from.edges;
        parts->line.named = false;
        g->stroke_name = 0;
        g->styled_options |= LITRYN_PUBLISHING_STYLED_STROKE;
        g->styled_parts |=
            from.edges ? 0x7f8u /* Every edge's paint and width. */
                       : LITRYN_PUBLISHING_STYLED_PART_PAINT | LITRYN_PUBLISHING_STYLED_PART_WIDTH;
    }
    if (library[2])
    {
        parts->corner.corner = parts_of(c->model, rows + library[2] - 1).corner->corner;
        g->styled_options |= LITRYN_PUBLISHING_STYLED_CORNER;
        g->styled_parts |= 0x7800u; /* Every corner. */
    }
    return LITRYN_OK;
}

/* A stroke as read, `g` with `parts` (`line` a line's, whose stroke is its fill's), as one layer of
 * its merge; edges from the graph's row g->edges. */
static void stroke_layer_of(const litryn_publishing *m, const litryn_publishing_graphic *g,
                            const litryn_publishing_parts *parts, bool line,
                            litryn_publishing_stroke_layer *out)
{
    *out = (litryn_publishing_stroke_layer){.edged = g->edges != 0};
    if (g->edges)
    {
        out->edges = ((const litryn_publishing_stroke_edges *)m->box_edges.data)[g->edges - 1];
        return;
    }
    litryn_publishing_stroke_edge *l = &out->line;
    l->line = parts->line.line;
    l->line.painted = (g->paints & LITRYN_PUBLISHING_STROKED) != 0;
    const unsigned *rgb = line ? g->rgb : g->stroke_rgb;
    l->line.rgb = (litryn_u32)(rgb[0] << 16 | rgb[1] << 8 | rgb[2]);
    l->line.ink = line ? g->ink : g->stroke_ink;
    l->line.gradient = line ? parts->gradients.fill : parts->gradients.stroke;
    l->line.width = g->lengths[4];
    memcpy(l->bindings, parts->line.bindings, sizeof(l->bindings));
    memcpy(l->parts, parts->line.parts, sizeof(l->parts));
    l->value = g->stroke_value;
    l->named = parts->line.named;
    l->paint_name = g->stroke_name;
}

/* One value under an object's stroke (litryn_publish_object_layers) as a layer of its merge: a
 * document style's read as the object reads its own, a library style's as its library read it. */
static litryn_result stroke_under(collector *c, const litryn_publish_layer *under,
                                  unsigned accepted, bool line, bool box,
                                  litryn_publishing_stroke_layer *out)
{
    if (under->library != SIZE_MAX)
    {
        const litryn_publishing_style *style =
            (const litryn_publishing_style *)c->model->styles.data + under->library;
        const litryn_publishing_graphic *row =
            (const litryn_publishing_graphic *)c->model->frame_paints.data + style->paint_box - 1;
        const litryn_publishing_part_view view = parts_of(c->model, row);
        const litryn_publishing_parts parts = {
            .gradients = *view.gradients, .line = *view.line, .corner = *view.corner};
        if (row->edges && !box)
        {
            return hinted(c, c->report.origin, LITRYN_PUBLISHING_HINT_EDGE);
        }
        stroke_layer_of(c->model, row, &parts, false, out);
        litryn_publishing_line_takes(&out->line.line, accepted);
        if (line && !row->edges)
        {
            /* A line's stroke is its paint: the library read it as a box's. */
            out->line.line.rgb = (litryn_u32)(row->stroke_rgb[0] << 16 | row->stroke_rgb[1] << 8 |
                                              row->stroke_rgb[2]);
        }
        return LITRYN_OK;
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = {
        .id = "",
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
                     .em = {0, 1, false}}}};
    litryn_publishing_parts parts = {0};
    const size_t rows = c->model->box_edges.length;
    TRY(litryn_publish_shape_paint(c, litryn_authored_handle_null(), under->value, STYLE_LINE, line,
                                   box, &g, &parts));
    stroke_layer_of(c->model, &g, &parts, line, out);
    litryn_publishing_line_takes(&out->line.line, accepted);
    c->model->box_edges.length = rows; /* Its edges are copied into the layer. */
    return LITRYN_OK;
}

/* One value under an object's corner as a corner part: read as the object reads its own, or as a
 * library read it. */
static litryn_result corner_under(collector *c, const litryn_publish_layer *under,
                                  litryn_publishing_corner_part *out)
{
    *out = (litryn_publishing_corner_part){0};
    if (under->library != SIZE_MAX)
    {
        const litryn_publishing_style *style =
            (const litryn_publishing_style *)c->model->styles.data + under->library;
        out->corner =
            parts_of(c->model, (const litryn_publishing_graphic *)c->model->frame_paints.data +
                                   style->paint_box - 1)
                .corner->corner;
        return LITRYN_OK;
    }
    return litryn_publish_corner_field(c, under->value, out);
}

/* `over`'s written corners laid on `under`'s, with their origins. */
static void corner_over(litryn_publishing_corner_part *under,
                        const litryn_publishing_corner_part *over)
{
    for (size_t k = 0; k < 4; ++k)
    {
        if (over->corner.written & (1u << k))
        {
            under->corner.radius[k] = over->corner.radius[k];
            under->bindings[k] = over->bindings[k];
            under->parts[k] = over->parts[k];
        }
    }
    under->corner.written |= over->corner.written;
    under->corner.form = under->corner.written == 15u && over->corner.form == 1 ? 1 : 2;
    under->value = over->value;
}

litryn_result litryn_publish_paint_under(collector *c, const litryn_publish_object_stack *stack,
                                         size_t stroke, size_t corner, unsigned accepted, bool line,
                                         bool box, litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts, bool *merged)
{
    *merged = false;
    litryn_vector layers;
    TRY(litryn_vector_init(&layers, c->model->allocator, sizeof(litryn_publish_layer),
                           _Alignof(litryn_publish_layer)));
    litryn_result status = litryn_publish_object_layers(c, stack, stroke, "stroke", &layers);
    if (status == LITRYN_OK && layers.length)
    {
        /* Each from the farthest, the object's (read in g and parts) last. */
        const litryn_publish_layer *under = layers.data;
        litryn_publishing_stroke_layer acc;
        litryn_publishing_stroke_layer next;
        for (size_t i = 0; status == LITRYN_OK && i < layers.length; ++i)
        {
            status = stroke_under(c, &under[i], accepted, line, box, i ? &next : &acc);
            if (status == LITRYN_OK && i)
            {
                litryn_publishing_stroke_over(&acc, &next);
            }
        }
        if (status == LITRYN_OK)
        {
            stroke_layer_of(c->model, g, parts, line, &next);
            litryn_publishing_stroke_over(&acc, &next);
            g->paints &= (unsigned char)~LITRYN_PUBLISHING_STROKED;
            if (acc.edged)
            {
                for (size_t k = 0; k < 4; ++k)
                {
                    const bool drawn =
                        (acc.edges.written & (1u << k)) && acc.edges.edge[k].line.painted;
                    g->paints |= drawn ? LITRYN_PUBLISHING_STROKED : 0u;
                }
                status = litryn_vector_append(&c->model->box_edges, &acc.edges, 1);
                g->edges = c->model->box_edges.length;
                /* Edges, as an edge record reads: no line for the whole box. */
                parts->line = (litryn_publishing_line_part){0};
                parts->gradients.stroke = (litryn_gradient){0};
                memset(g->stroke_rgb, 0, sizeof(g->stroke_rgb));
                g->stroke_ink = (litryn_ink){0};
                g->stroke_name = 0;
                g->lengths[4] = (litryn_quantity_length){
                    .absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                    .em = {0, 1, false}};
            }
            else
            {
                const litryn_line_value *l = &acc.line.line;
                parts->line.line = *l;
                memcpy(parts->line.bindings, acc.line.bindings, sizeof(acc.line.bindings));
                memcpy(parts->line.parts, acc.line.parts, sizeof(acc.line.parts));
                unsigned *rgb = line ? g->rgb : g->stroke_rgb;
                for (size_t i = 0; i < 3; ++i)
                {
                    rgb[i] = (l->rgb >> (16 - 8 * i)) & 0xffu;
                }
                *(line ? &g->ink : &g->stroke_ink) = l->ink;
                *(line ? &parts->gradients.fill : &parts->gradients.stroke) = l->gradient;
                g->lengths[4] = l->width;
                g->paints |= l->painted ? LITRYN_PUBLISHING_STROKED : 0u;
            }
            *merged = true;
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_publish_object_layers(c, stack, corner, "corner", &layers);
    }
    if (status == LITRYN_OK && layers.length)
    {
        const litryn_publish_layer *under = layers.data;
        litryn_publishing_corner_part acc;
        litryn_publishing_corner_part next;
        for (size_t i = 0; status == LITRYN_OK && i < layers.length; ++i)
        {
            status = corner_under(c, &under[i], i ? &next : &acc);
            if (status == LITRYN_OK && i)
            {
                corner_over(&acc, &next);
            }
        }
        if (status == LITRYN_OK)
        {
            corner_over(&acc, &parts->corner);
            parts->corner = acc;
            *merged = true;
        }
    }
    litryn_vector_destroy(&layers);
    return status;
}

litryn_result litryn_publish_grow_option(collector *c, litryn_authored_handle h,
                                         litryn_authored_handle grow, bool rectangular,
                                         litryn_publishing_frame_fit *out)
{
    out->grow = LITRYN_PUBLISHING_GROW_NONE;
    if (!litryn_authored_handle_is_valid(grow))
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_field_binding(c, h, "grow", &out->grow_value, &out->grow_binding));
    if (!rectangular)
    {
        return hinted(c, out->grow_binding, LITRYN_PUBLISHING_HINT_FRAME_GROW);
    }
    litryn_authored_node_info n;
    TRY(node(c, grow, &n));
    const char *word = "";
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, grow, &word));
    }
    out->grow = !strcmp(word, "down") ? LITRYN_PUBLISHING_GROW_DOWN
                : !strcmp(word, "up") ? LITRYN_PUBLISHING_GROW_UP
                                      : LITRYN_PUBLISHING_GROW_NONE;
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, grow, &spelled));
    return out->grow ? LITRYN_OK : hinted(c, spelled, LITRYN_PUBLISHING_HINT_FRAME_GROW);
}

litryn_publishing_frame litryn_publish_unplaced_frame(const collector *c)
{
    litryn_publishing_frame f = {.own_id = "",
                                 .own_page_id = c->tree_page,
                                 .story_id = "",
                                 .shape_id = "",
                                 .shape = SIZE_MAX,
                                 .own_page = SIZE_MAX,
                                 .story = SIZE_MAX,
                                 .own_next = SIZE_MAX,
                                 .sequence = SIZE_MAX,
                                 .node = c->model->nodes.length,
                                 .own_occurrence = c->tree_number,
                                 .columns = 1};
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        f.lengths[i] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    return f;
}

litryn_publishing_story litryn_publish_frame_story(const litryn_publishing_frame *f,
                                                   litryn_authored_handle body)
{
    return (litryn_publishing_story){.id = "",
                                     .text_style = "",
                                     .style_option = "text-style",
                                     .wrapper_style = "",
                                     .body = body,
                                     .composition = litryn_authored_handle_null(),
                                     .route = litryn_authored_handle_null(),
                                     .first_frame = SIZE_MAX,
                                     .sequence = SIZE_MAX,
                                     .own = true,
                                     .whole = f->own_origin,
                                     .declaration = f->declaration};
}

litryn_result litryn_publish_frame_text(collector *c, litryn_publishing_frame *f,
                                        litryn_publishing_story *s)
{
    const char *parts[] = {"@", f->own_id};
    TRY(litryn_publish_held_join(c->model, parts, 2, &s->id));
    f->story_id = s->id;
    return litryn_vector_append(&c->model->stories, s, 1);
}

litryn_result litryn_publish_label_text(collector *c, litryn_authored_handle h,
                                        const litryn_publish_label *label,
                                        litryn_publishing_story *s)
{
    litryn_authored_node_info n;
    TRY(litryn_publish_kind(c, s->body, LITRYN_AUTHORED_CONTENT, &n));
    TRY(litryn_publish_text_wrapper(c, s));
    TRY(litryn_publish_text_style_option(c, h, "label-style", label->style, s));
    s->text_style = s->text_style[0] ? s->text_style : label->named;
    s->notes = c->model->document_notes;
    return LITRYN_OK;
}

litryn_result litryn_publish_frame(collector *c, litryn_authored_handle h, size_t *style)
{
    /* Its text owner is its own body, or the story naming it in `through:`; link_frames
     * derives the chain. */
    const char *const names[] = {
        "*id",           "x",          "y",        "width",          "height",
        "inset",         "gutter",     "columns",  "body",           "area",
        "layer",         "fill",       "stroke",   "corner",         "column-balance",
        "wrap-ignore",   "shape",      "along",    "path-side",      "path-align",
        "path-effect",   "path-start", "path-end", "vertical-align", "first-baseline",
        "column-rule",   "style",      "grow",     "text-style",     "footnote-rule",
        "footnote-space"};
    litryn_authored_handle v[31];
    const litryn_authored_origin spelled = c->report.origin;
    TRY(litryn_publish_fields(c, h, names, 31, 0, v));
    litryn_u64 styled = 0;
    size_t library[3];
    size_t objects[28];
    litryn_publish_object_stack stack;
    TRY(litryn_publish_object_style(c, h, "frame", names, 28, 26, v, &styled, library, objects,
                                    &stack));
    if (!litryn_authored_handle_is_valid(v[0]) && !litryn_authored_handle_is_valid(v[8]))
    {
        /* Only a story's `through:` list can give it text, and that list names it. */
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_FRAME_OWNER);
    }
    for (size_t k = 28; k < 31 && !litryn_authored_handle_is_valid(v[8]); ++k)
    {
        /* A frame a story runs through sets that story's text: its starting style and its
         * footnote area are the story's (LANGUAGE §4). */
        if (litryn_authored_handle_is_valid(v[k]))
        {
            litryn_authored_origin value;
            litryn_authored_origin binding;
            TRY(litryn_publish_field_binding(c, h, names[k], &value, &binding));
            return hinted(c, binding, LITRYN_PUBLISHING_HINT_THREADED_TEXT_OPTION);
        }
    }
    *style = stack.own;
    TRY(litryn_publish_leaf_effect(c, h));
    const bool along = litryn_authored_handle_is_valid(v[17]);
    litryn_publishing_frame_fit fit = {0};
    TRY(litryn_publish_grow_option(c, h, v[27],
                                   !litryn_authored_handle_is_valid(v[9]) &&
                                       !litryn_authored_handle_is_valid(v[16]) &&
                                       !litryn_authored_handle_is_valid(v[17]),
                                   &fit));
    {
        /* Text on a path (LANGUAGE §5): one line along it, so no box, area or column
         * option; path options only with it. In a page's tree, as a shaped frame. */
        static const unsigned boxed[] = {3, 4, 5, 6, 7, 9, 13, 14, 16, 23, 24};
        for (size_t i = 0; i < 11 + 6; ++i)
        {
            const unsigned k = i < 11 ? boxed[i] : (unsigned)(i - 11 + 17);
            if ((litryn_authored_handle_is_valid(v[k]) || objects[k] != SIZE_MAX) &&
                (i < 11 ? along : !along && k != 17))
            {
                litryn_authored_origin at;
                TRY(litryn_publish_field_binding(c, h, names[k], &at, &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_ALONG);
            }
        }
        if (along && !on_page(c))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_field_binding(c, h, "along", &at, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_ALONG);
        }
    }
    const bool shaped = litryn_authored_handle_is_valid(v[16]) || along;
    if (shaped && !along)
    {
        /* A shaped frame (LANGUAGE §5): its size and corners are its outline's, and balancing
         * searches extents its room depends on. In a page's tree, its groups too. */
        static const unsigned refused[] = {3, 4, 9, 13, 14};
        for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i)
        {
            if (litryn_authored_handle_is_valid(v[refused[i]]))
            {
                litryn_authored_origin at;
                TRY(litryn_publish_field_binding(c, h, names[refused[i]], &at, &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_SHAPE);
            }
        }
        if (!on_page(c))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_field_binding(c, h, "shape", &at, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_SHAPE);
        }
    }
    /* x and y default to 0 (LANGUAGE §12); a rectangle's size is required. */
    for (size_t i = 3; !shaped && i < 5 && !litryn_authored_handle_is_valid(v[9]); ++i)
    {
        if (!litryn_authored_handle_is_valid(v[i]) && i >= 3)
        {
            /* Auto-size (LANGUAGE §5): an omitted height fits the text, and an omitted width the
             * widest line of the frame's own. */
            if (i == 3 && !litryn_authored_handle_is_valid(v[8]))
            {
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_FRAME_GROW);
            }
            fit.wide |= i == 3;
            fit.grow = i == 3 || fit.grow ? fit.grow : LITRYN_PUBLISHING_GROW_DOWN;
        }
        else if (!litryn_authored_handle_is_valid(v[i]))
        {
            return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_OPTION_REQUIRED);
        }
    }
    if (fit.grow && litryn_authored_handle_is_valid(v[4]))
    {
        /* `grow` on a frame with both sizes written. */
        litryn_authored_origin at;
        TRY(litryn_publish_field_binding(c, h, "grow", &at, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_GROW);
    }
    litryn_publishing_frame f = litryn_publish_unplaced_frame(c);
    TRY(litryn_publish_frame_id(c, v[0], &f.own_id));
    f.lengths[LITRYN_PUBLISHING_GUTTER] = litryn_publish_gutter();
    static const unsigned own[] = {LITRYN_PUBLISHING_X, LITRYN_PUBLISHING_Y,
                                   LITRYN_PUBLISHING_WIDTH, LITRYN_PUBLISHING_HEIGHT,
                                   LITRYN_PUBLISHING_GUTTER};
    for (size_t i = 0; i < sizeof(own) / sizeof(*own); ++i)
    {
        const litryn_authored_handle value = v[i < 4 ? 1 + i : 6];
        if (litryn_authored_handle_is_valid(value))
        {
            /* x and y place it anywhere, as every object's do (LANGUAGE §12); its sizes are
             * nonnegative. */
            TRY(i < 2 ? litryn_publish_signed_length(c, value, &f.lengths[own[i]])
                      : litryn_publish_length(c, value, &f.lengths[own[i]]));
            TRY(litryn_publish_whole(c, value, &f.origins[own[i]]));
        }
    }
    TRY(litryn_publish_frame_inset(c, v[5], objects[5], &stack, 5,
                                   f.lengths + LITRYN_PUBLISHING_INSET_TOP,
                                   f.origins + LITRYN_PUBLISHING_INSET_TOP, &f.inset_value));
    if (litryn_authored_handle_is_valid(v[9]))
    {
        TRY(litryn_publish_area_geometry(c, v[9], v + 1, &f.area, f.lengths));
    }
    if (litryn_authored_handle_is_valid(v[7]))
    {
        TRY(litryn_publish_integer(c, v[7], LITRYN_PUBLISHING_COLUMNS_MAX, &f.columns));
        TRY(litryn_publish_whole(c, v[7], &f.columns_origin));
    }
    library_frame(c, objects + 6, &f);
    if (litryn_authored_handle_is_valid(v[26]))
    {
        TRY(litryn_publish_whole(c, v[26], &f.style_value));
    }
    if (litryn_authored_handle_is_valid(v[14]))
    {
        TRY(litryn_publish_flag(c, v[14], &f.column_balance));
        TRY(litryn_publish_field_binding(c, h, "column-balance", &f.balance_origin,
                                         &f.balance_binding));
    }
    if (fit.grow || fit.wide)
    {
        /* Columns side by side and balancing would set the height by a search of their own: not
         * built. Columns and a rule between them share out a width that is written. */
        const bool ruled = fit.wide && litryn_authored_handle_is_valid(v[25]);
        if (f.columns > 1 || f.column_balance || ruled)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_field_binding(c, h,
                                             f.columns > 1      ? "columns"
                                             : f.column_balance ? "column-balance"
                                                                : "column-rule",
                                             &at, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_GROW);
        }
        f.fit = fit;
        TRY(litryn_publish_fit_frame(c, &f));
    }
    if (litryn_authored_handle_is_valid(v[15]))
    {
        TRY(litryn_publish_flag(c, v[15], &f.wrap_ignore));
        TRY(litryn_publish_field_binding(c, h, "wrap-ignore", &f.wrap_ignore_value,
                                         &f.wrap_ignore_binding));
    }
    if (litryn_authored_handle_is_valid(v[23]))
    {
        litryn_authored_origin unused;
        TRY(litryn_publish_field_binding(c, h, "vertical-align", &unused, &f.align_binding));
        TRY(litryn_publish_vertical_align(c, v[23], shaped, &f.vertical_align, &f.align_value));
    }
    if (litryn_authored_handle_is_valid(v[24]))
    {
        /* Its first line's baseline: a word, or an absolute
         * length of zero or more. A shape's search takes a line's height wherever it stands. */
        static const char *const words[] = {"ascent", "cap-height", "x-height", "leading"};
        TRY(litryn_publish_whole(c, v[24], &f.baseline_value));
        litryn_authored_origin unused;
        TRY(litryn_publish_field_binding(c, h, "first-baseline", &unused, &f.baseline_binding));
        litryn_authored_node_info n;
        TRY(node(c, v[24], &n));
        size_t chosen = LITRYN_PUBLISHING_BASELINE_LENGTH;
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            const char *word = "";
            TRY(litryn_publish_name(c, v[24], &word));
            chosen = 5;
            for (size_t j = 0; j < 4 && chosen == 5; ++j)
            {
                chosen = !strcmp(word, words[j]) ? j : chosen;
            }
            /* A shared value's name holding a length. */
            chosen = chosen == 5 && litryn_publish_value_called(c, word, strlen(word)) != SIZE_MAX
                         ? LITRYN_PUBLISHING_BASELINE_LENGTH
                         : chosen;
        }
        if (chosen == LITRYN_PUBLISHING_BASELINE_LENGTH)
        {
            /* A length, or a shared value's name holding one. */
            TRY(litryn_publish_length(c, v[24], &f.first_baseline_length));
            chosen = LITRYN_PUBLISHING_BASELINE_LENGTH;
        }
        if (chosen == 5 || (chosen && shaped))
        {
            return hinted(c, f.baseline_value, LITRYN_PUBLISHING_HINT_FRAME_BASELINE);
        }
        f.first_baseline = (unsigned char)chosen;
    }
    if (shaped)
    {
        /* Its outline, or its path: a geometry call or a declared outline's name, as a clip reads
         * one. Its size is set when the outline resolves (litryn_publish_frame_shapes). */
        const unsigned k = along ? 17u : 16u;
        const litryn_publishing_hint hint =
            along ? LITRYN_PUBLISHING_HINT_FRAME_ALONG : LITRYN_PUBLISHING_HINT_FRAME_SHAPE;
        TRY(litryn_publish_field_binding(c, h, names[k], &f.shape_origin, &f.shape_binding));
        litryn_authored_node_info info;
        TRY(node(c, v[k], &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            info.kind != LITRYN_AUTHORED_SYMBOL)
        {
            return hinted(c, f.shape_origin, hint);
        }
        f.shaped = true;
        f.along = along;
        f.shape = SIZE_MAX;
        TRY(litryn_publish_clip_value(c, v[k], &f.shape, &f.shape_id));
        TRY(litryn_publish_path_options(c, h, v + 18, &f));
    }
    else if (!litryn_publish_geometry(&f))
    {
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    for (size_t k = 0; k < 2 && !shaped; ++k)
    {
        if (litryn_authored_handle_is_valid(v[3 + k]))
        {
            litryn_authored_origin unused;
            TRY(litryn_publish_field_binding(c, h, names[3 + k], &unused, &f.size_bindings[k]));
        }
    }
    bool merged = false;
    TRY(litryn_publish_frame_paint(c, h, v + 11, BOX_LINE, library, &stack, 12, f.node,
                                   &f.paint_box, &merged));
    TRY(litryn_publish_column_rule(c, v[25], f.node, &f.own_rule_box));
    if (litryn_authored_handle_is_valid(v[25]))
    {
        TRY(litryn_publish_whole(c, v[25], &f.rule_value));
    }
    if (styled)
    {
        /* What its style gives is the style's: an editor writes the frame's own option. */
        unstyle(c, f.origins, LITRYN_PUBLISHING_FRAME_LENGTHS);
        unstyle(c, &f.inset_value, 1);
        unstyle(c, &f.columns_origin, 1);
    }
    if (styled || merged)
    {
        if (f.paint_box)
        {
            TRY(litryn_publish_unstyle_graphic(
                c, (litryn_publishing_graphic *)c->model->frame_paints.data + f.paint_box - 1));
        }
    }
    if (shaped && f.paint_box &&
        ((const litryn_publishing_graphic *)c->model->frame_paints.data)[f.paint_box - 1].edges)
    {
        litryn_authored_origin at;
        TRY(litryn_publish_field_binding(c, h, "stroke", &at, &at));
        /* An outline has no edges. */
        return hinted(
            c, at, along ? LITRYN_PUBLISHING_HINT_FRAME_ALONG : LITRYN_PUBLISHING_HINT_FRAME_SHAPE);
    }
    TRY(litryn_publish_declaration_origins(c, h, &f.own_origin, &f.declaration));
    if (litryn_authored_handle_is_valid(v[8]))
    {
        /* Text in one frame is a story of its own routed through it (LANGUAGE §5). */
        litryn_authored_node_info n;
        TRY(litryn_publish_kind(c, v[8], LITRYN_AUTHORED_CONTENT, &n));
        litryn_publishing_story s = litryn_publish_frame_story(&f, v[8]);
        TRY(litryn_publish_text_wrapper(c, &s));
        TRY(litryn_publish_text_style_option(c, h, "text-style", v[28], &s));
        litryn_publishing_note_area notes;
        TRY(litryn_publish_note_area_field(c, v[29], v[30], &notes));
        s.notes = litryn_publish_note_area_of(c->model, &notes);
        TRY(litryn_publish_frame_text(c, &f, &s));
    }
    litryn_publish_area_apart(c, f.area, &f.area_sided, f.lengths);
    return litryn_vector_append(&c->model->frames, &f, 1);
}

/* The commands that draw a shape (LANGUAGE §3): every geometry call, and `\\line`. A declared
 * outline's name drawn as a command is a drawn shape too (litryn_publish_tree_child). */
bool litryn_publish_drawn_name(const char *command)
{
    return litryn_publish_geometry_name(command) || !strcmp(command, "line");
}

/* A path's segments (LANGUAGE §3), which exist only in a `\\path` body. */
static bool segment_name(const char *command)
{
    return !strcmp(command, "move") || !strcmp(command, "to") || !strcmp(command, "close");
}

/* Whether a drawn shape's geometry and paint can be drawn: a box's width and height positive, a
 * line's end not its start, a stroke's width positive. */
litryn_result litryn_publish_graphic_geometry(const litryn_publishing_graphic *g)
{
    const bool line = g->kind == LITRYN_PUBLISHING_LINE;
    const bool path = g->kind == LITRYN_PUBLISHING_PATH;
    if (g->kind > LITRYN_PUBLISHING_PATH || g->paints > 3u ||
        (line && (g->paints & LITRYN_PUBLISHING_FILLED)) ||
        (g->shape != SIZE_MAX && g->kind != LITRYN_PUBLISHING_RECTANGLE) ||
        (path ? !g->segment_count : !line && g->segment_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 3; ++i)
    {
        if (g->rgb[i] > 255 || g->stroke_rgb[i] > 255)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const bool stroked = line || (g->paints & LITRYN_PUBLISHING_STROKED);
    /* A path or a placed shape has only its origin, and a path its stroke's width. */
    const bool placed = g->shape != SIZE_MAX || path;
    for (size_t i = 0; i < 5; ++i)
    {
        if ((placed && (i == 2 || i == 3)) || (i == 4 && !stroked))
        {
            continue;
        }
        const litryn_quantity q = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[i]};
        if (!litryn_quantity_is_valid(q) || q.as.length.em.numerator ||
            (q.as.length.absolute.negative && i >= 2 && (i == 4 || !line)) ||
            (i == 4 && !q.as.length.absolute.numerator))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (placed)
    {
        return LITRYN_OK;
    }
    if (line)
    {
        /* `to:` is in the line's own coordinates (LANGUAGE §12): its end, x, y plus `to`, is
         * exact too, and a line that ends where it starts draws nothing. */
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH,
                                           .as.length = g->lengths[axis]};
            const litryn_quantity run = {.kind = LITRYN_QUANTITY_LENGTH,
                                         .as.length = g->lengths[axis + 2]};
            litryn_quantity end;
            litryn_quantity_outcome result;
            TRY(litryn_quantity_binary(start, run, LITRYN_AUTHORED_OPERATOR_ADD, &result, &end));
            if (result != LITRYN_QUANTITY_EVALUATED)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        return !g->lengths[2].absolute.numerator && !g->lengths[3].absolute.numerator
                   ? LITRYN_ERROR_INVALID_ARGUMENT
                   : LITRYN_OK;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = g->lengths[i]};
        const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                      .as.length = g->lengths[i + 2]};
        litryn_quantity end;
        litryn_quantity_outcome result;
        TRY(litryn_quantity_binary(start, size, LITRYN_AUTHORED_OPERATOR_ADD, &result, &end));
        if (result != LITRYN_QUANTITY_EVALUATED || !size.as.length.absolute.numerator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* Whether a value is `none`, the language's sentinel. */
litryn_result litryn_publish_none_value(collector *c, litryn_authored_handle h, bool *out)
{
    *out = false;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        return LITRYN_OK;
    }
    litryn_u32 sentinel;
    TRY(litryn_authored_result_scalar(c->authored, h, &sentinel));
    *out = sentinel == LITRYN_AUTHORED_SENTINEL_NONE;
    return LITRYN_OK;
}

/* `overprint: none | fill | stroke | both` (LANGUAGE §5): which of a shape's paints print over
 * what is under them; a line has a stroke only, so `fill` is refused on one. */
litryn_result litryn_publish_overprint_field(collector *c, litryn_authored_handle h, bool line,
                                             unsigned char *out)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    bool none = false;
    TRY(litryn_publish_none_value(c, h, &none));
    const char *named = "";
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, h, &named));
    }
    const bool fill = !strcmp(named, "fill");
    const bool stroke = !strcmp(named, "stroke");
    const bool both = !strcmp(named, "both");
    if (n.issue_count || (!none && !fill && !stroke && !both) || (line && fill))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_OVERPRINT);
    }
    *out = (unsigned char)((fill || both ? LITRYN_PUBLISHING_FILLED : 0u) |
                           (stroke || both ? LITRYN_PUBLISHING_STROKED : 0u));
    return LITRYN_OK;
}

/* A paint (LANGUAGE §5): a colour, a tint, a gradient, or `none` (*painted false). A gradient
 * goes to `gradient`, a fill's or a shape's, a frame's or a line's stroke's; with none (an edge, a
 * text line) it refuses. `written`, unless NULL, tells whether it is an sRGB colour written out. */
litryn_result litryn_publish_paint_value(collector *c, litryn_authored_handle h, bool *painted,
                                         unsigned rgb[3], litryn_ink *ink,
                                         litryn_gradient *gradient, bool *written)
{
    bool none;
    TRY(litryn_publish_none_value(c, h, &none));
    *painted = !none;
    if (none)
    {
        return LITRYN_OK;
    }
    litryn_gradient unused = {0};
    litryn_gradient *g = gradient ? gradient : &unused;
    litryn_color_evaluation col = {0};
    TRY(litryn_publish_gradient_field(c, h, g, &col));
    if (col.outcome == LITRYN_COLOR_INVALID || (col.outcome == LITRYN_COLOR_EVALUATED && !gradient))
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, col.outcome == LITRYN_COLOR_INVALID ? col.at : h, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_GRADIENT);
    }
    if (col.outcome != LITRYN_COLOR_EVALUATED)
    {
        TRY(litryn_publish_color_required(c, h, &col));
    }
    for (size_t i = 0; i < 3; ++i)
    {
        rgb[i] = (col.rgb >> (16 - 8 * i)) & 0xffu;
    }
    *ink = col.ink;
    if (written)
    {
        *written = col.literal;
    }
    return LITRYN_OK;
}

/* One coordinate of a path's point, exact, and as the Q31.32 units it paints at: within plus or
 * minus 4096in of the path's origin, the outline bound (LITRYN_PATH_GRID_RANGE). */
static litryn_result path_coordinate(collector *c, litryn_quantity_length value,
                                     litryn_authored_origin at, int64_t *units)
{
    litryn_quantity_length magnitude = value;
    magnitude.absolute.negative = false;
    const litryn_quantity bound = as_length((litryn_quantity_length){
        .absolute = {(litryn_u64)(LITRYN_PATH_GRID_RANGE >> LITRYN_PATH_GRID_SHIFT), 1, false},
        .em = {0, 1, false}});
    bool beyond = false;
    if (litryn_publish_exact_less(bound, as_length(magnitude), &beyond) != LITRYN_OK || beyond ||
        litryn_publish_signed_units(value, units) != LITRYN_OK)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
    }
    return LITRYN_OK;
}

/* A point record or a segment's own x and y, both required, each a signed absolute Length, plus
 * `offset` exactly: a geometry value's x and y, or zero where a drawn path's are placement. */
static litryn_result path_point(collector *c, litryn_authored_origin at,
                                const litryn_authored_handle given[2],
                                const litryn_quantity_length offset[2],
                                litryn_quantity_length out[2], int64_t units[2])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (!litryn_authored_handle_is_valid(given[axis]))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_FORM);
        }
        TRY(litryn_publish_signed_length(c, given[axis], &out[axis]));
        litryn_authored_origin value;
        TRY(litryn_publish_whole(c, given[axis], &value));
        litryn_quantity moved;
        if (litryn_publish_exact_step(as_length(out[axis]), as_length(offset[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &moved) != LITRYN_OK ||
            moved.kind != LITRYN_QUANTITY_LENGTH)
        {
            return hinted(c, value, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
        }
        out[axis] = moved.as.length;
        TRY(path_coordinate(c, out[axis], value, &units[axis]));
    }
    return LITRYN_OK;
}

enum
{
    TO_X,
    TO_Y,
    TO_VIA,
    TO_CONTROLS,
    TO_RADIUS,
    TO_DIRECTION,
    TO_LONG,
    TO_FIELDS
};

static const char *const point_axes[] = {"x", "y"};

/* The control point of the quadratic curve that is at `via` halfway, at t = 1/2, from `start` to
 * `end`: 2 via - (start + end) / 2, computed exactly and materialized once. */
static litryn_result path_through(collector *c, litryn_authored_handle through,
                                  const litryn_quantity_length offset[2],
                                  const litryn_quantity_length start[2],
                                  const litryn_quantity_length end[2], int64_t control[2])
{
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, through, &at));
    litryn_authored_handle w[2];
    TRY(litryn_publish_fields(c, through, point_axes, 2, 0, w));
    litryn_quantity_length via[2];
    TRY(path_point(c, at, w, offset, via, control));
    const litryn_quantity two = {.kind = LITRYN_QUANTITY_SCALAR,
                                 .as.scalar = {.numerator = 2, .denominator = 1}};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity ends;
        litryn_quantity half;
        litryn_quantity twice;
        litryn_quantity exact;
        if (litryn_publish_exact_step(as_length(start[axis]), as_length(end[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &ends) != LITRYN_OK ||
            litryn_publish_exact_step(ends, two, LITRYN_AUTHORED_OPERATOR_DIVIDE, &half) !=
                LITRYN_OK ||
            litryn_publish_exact_step(as_length(via[axis]), two, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &twice) != LITRYN_OK ||
            litryn_publish_exact_step(twice, half, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &exact) !=
                LITRYN_OK ||
            exact.kind != LITRYN_QUANTITY_LENGTH)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
        }
        TRY(path_coordinate(c, exact.as.length, at, &control[axis]));
    }
    return LITRYN_OK;
}

/* A curve's `controls:`, two points as written. */
static litryn_result path_controls(collector *c, litryn_authored_handle written,
                                   const litryn_quantity_length offset[2],
                                   litryn_path_segment *cubic)
{
    litryn_authored_list two;
    TRY(litryn_publish_list(c, written, &two));
    if (two.count != 2)
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, written, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_CURVE);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_handle item;
        litryn_authored_handle w[2];
        TRY(litryn_authored_list_item(c->authored, &two, i, &item));
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, item, &at));
        TRY(litryn_publish_fields(c, item, point_axes, 2, 0, w));
        litryn_quantity_length exact[2];
        int64_t units[2];
        TRY(path_point(c, at, w, offset, exact, units));
        cubic->x[i] = units[0];
        cubic->y[i] = units[1];
    }
    return LITRYN_OK;
}

/* An arc from `from` to `to` by its `radius:`, a length or a record of `x` and `y`, its
 * `direction:` and `long:`. */
static litryn_result path_arc(collector *c, const litryn_authored_handle v[TO_FIELDS],
                              const int64_t from[2], const int64_t to[2],
                              litryn_path_segment out[8], size_t *count)
{
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, v[TO_RADIUS], &at));
    litryn_authored_node_info n;
    TRY(node(c, v[TO_RADIUS], &n));
    litryn_authored_handle w[2] = {v[TO_RADIUS], v[TO_RADIUS]};
    if (n.kind == LITRYN_AUTHORED_RECORD)
    {
        TRY(litryn_publish_fields(c, v[TO_RADIUS], point_axes, 2, 0, w));
    }
    int64_t radius[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (!litryn_authored_handle_is_valid(w[axis]))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_CURVE);
        }
        litryn_quantity_length exact;
        TRY(litryn_publish_signed_length(c, w[axis], &exact));
        litryn_authored_origin value;
        TRY(litryn_publish_whole(c, w[axis], &value));
        TRY(path_coordinate(c, exact, value, &radius[axis]));
        if (radius[axis] <= 0)
        {
            return hinted(c, value, LITRYN_PUBLISHING_HINT_PATH_CURVE);
        }
    }
    bool clockwise = true, longer = false;
    if (litryn_authored_handle_is_valid(v[TO_DIRECTION]))
    {
        TRY(node(c, v[TO_DIRECTION], &n));
        const char *word = "";
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, v[TO_DIRECTION], &word));
        }
        clockwise = !strcmp(word, "clockwise");
        if (!clockwise && strcmp(word, "counterclockwise") != 0)
        {
            TRY(litryn_publish_whole(c, v[TO_DIRECTION], &c->report.origin));
            return inadmissible(c);
        }
    }
    if (litryn_authored_handle_is_valid(v[TO_LONG]))
    {
        TRY(litryn_publish_flag(c, v[TO_LONG], &longer));
    }
    TRY(litryn_path_arc(from, to, radius, clockwise, longer, out, count));
    if (!*count)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_RADIUS);
    }
    for (size_t i = 0; i < *count; ++i)
    {
        for (size_t k = 0; k < 3; ++k)
        {
            const int64_t most = LITRYN_PATH_GRID_RANGE << LITRYN_PATH_GRID_SHIFT;
            if (out[i].x[k] < -most || out[i].x[k] > most || out[i].y[k] < -most ||
                out[i].y[k] > most)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
            }
        }
    }
    return LITRYN_OK;
}

/* A `\\to`'s piece from `start` to `end`, whose units are `to`: straight, or curved in the one way
 * its options say. */
static litryn_result path_piece(collector *c, litryn_authored_handle item,
                                const litryn_authored_handle v[TO_FIELDS],
                                const litryn_quantity_length offset[2],
                                const litryn_quantity_length start[2],
                                const litryn_quantity_length end[2], const int64_t to[2],
                                litryn_path_segment out[8], size_t *count)
{
    size_t way = 0;
    for (size_t i = TO_VIA; i < TO_FIELDS; ++i)
    {
        if (!litryn_authored_handle_is_valid(v[i]))
        {
            continue;
        }
        bool misplaced = way != 0;
        if (i > TO_RADIUS)
        {
            misplaced = way != TO_RADIUS;
            litryn_authored_node_info n;
            TRY(node(c, item, &n));
            for (size_t k = 0; misplaced && k < n.entry_count; ++k)
            {
                /* A radius left out has said what is wrong. */
                litryn_authored_entry e;
                TRY(litryn_authored_result_entry(c->authored, item, k, &e));
                misplaced = !omitted(c, e.target);
            }
        }
        if (misplaced)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, v[i], &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_CURVE);
        }
        way = i <= TO_RADIUS ? i : way;
    }
    if (way == TO_RADIUS)
    {
        int64_t from[2];
        for (size_t axis = 0; axis < 2; ++axis)
        {
            TRY(litryn_publish_signed_units(start[axis], &from[axis]));
        }
        return path_arc(c, v, from, to, out, count);
    }
    *count = 1;
    *out = (litryn_path_segment){.verb = LITRYN_PATH_LINE};
    size_t last = 0;
    if (way == TO_VIA)
    {
        int64_t control[2];
        TRY(path_through(c, v[TO_VIA], offset, start, end, control));
        out->verb = LITRYN_PATH_QUAD;
        out->x[0] = control[0];
        out->y[0] = control[1];
        last = 1;
    }
    else if (way == TO_CONTROLS)
    {
        TRY(path_controls(c, v[TO_CONTROLS], offset, out));
        out->verb = LITRYN_PATH_CUBIC;
        last = 2;
    }
    out->x[last] = to[0];
    out->y[last] = to[1];
    return LITRYN_OK;
}

/* A `\\path` body (LANGUAGE §3, §12): segments only, in the coordinates whose origin is the
 * path's x and y, `offset` when they are a geometry value's own and zero when they place a drawn
 * path. Its segments are [*first, *first + *count) of the path table. `\\move(x:, y:)` starts an
 * outline; the first starts at the origin without one. `\\to(x:, y:)` draws straight to its point,
 * or curved as path_piece reads it.
 * `\\close` closes an outline that draws something; after it only a `\\move` may follow. A `\\move`
 * is followed by a `\\to`, and a path draws at least one. Outlines may stay open: a fill closes
 * them, a stroke does not. */
litryn_result litryn_publish_path_body(collector *c, litryn_authored_handle body,
                                       litryn_authored_origin spelled,
                                       const litryn_quantity_length offset[2], size_t *first,
                                       size_t *count)
{
    litryn_publishing *m = c->model;
    if (!litryn_authored_handle_is_valid(body))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_PATH_FORM);
    }
    /* Where the pen is, exactly, and where its outline started: the origin first. */
    litryn_quantity_length current[2] = {offset[0], offset[1]};
    litryn_quantity_length start[2] = {offset[0], offset[1]};
    litryn_path_segment opening = {.verb = LITRYN_PATH_MOVE};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        int64_t *slot = axis ? opening.y : opening.x;
        TRY(path_coordinate(c, offset[axis], spelled, &slot[0]));
    }
    bool moved = false;  /* The current outline has its MOVE. */
    bool drawn = false;  /* ... and a segment after it. */
    bool closed = false; /* The last segment was \\close. */
    bool any = false;
    litryn_authored_origin last = spelled;
    *first = m->path_segments.length;
    body_parts parts = {.body = body};
    for (;;)
    {
        TRY(litryn_publish_next_part(c, &parts));
        const litryn_authored_handle item = parts.part;
        if (!litryn_authored_handle_is_valid(item))
        {
            break;
        }
        if (omitted(c, item))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info one;
        TRY(node(c, item, &one));
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, item, &at));
        const char *command = "";
        bool simple = false;
        if (one.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_publish_simple_name(c, item, &command, &simple));
        }
        if (!simple || !segment_name(command))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_FORM);
        }
        last = at;
        c->report.origin = at;
        litryn_path_segment made[8] = {{.verb = LITRYN_PATH_CLOSE}};
        size_t made_count = 1;
        bool open_first = false;
        if (!strcmp(command, "close"))
        {
            TRY(litryn_publish_fields(c, item, NULL, 0, 0, NULL));
            if (!drawn)
            {
                return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_FORM);
            }
            current[0] = start[0];
            current[1] = start[1];
            moved = drawn = false;
            closed = true;
        }
        else
        {
            const bool move = !strcmp(command, "move");
            static const char *const names[] = {"x",      "y",         "via", "controls",
                                                "radius", "direction", "long"};
            litryn_authored_handle v[TO_FIELDS];
            TRY(litryn_publish_fields(c, item, names, move ? 2 : TO_FIELDS, 0, v));
            litryn_quantity_length point[2];
            int64_t units[2];
            TRY(path_point(c, at, v, offset, point, units));
            if (move)
            {
                if (moved && !drawn)
                {
                    return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_FORM);
                }
                made[0] = (litryn_path_segment){
                    .verb = LITRYN_PATH_MOVE, .x = {units[0]}, .y = {units[1]}};
                current[0] = start[0] = point[0];
                current[1] = start[1] = point[1];
                moved = true;
                drawn = closed = false;
            }
            else
            {
                if (closed)
                {
                    return hinted(c, at, LITRYN_PUBLISHING_HINT_PATH_FORM);
                }
                if (!moved)
                {
                    /* The first outline starts at the path's origin. */
                    open_first = true;
                    moved = true;
                }
                TRY(path_piece(c, item, v, offset, current, point, units, made, &made_count));
                current[0] = point[0];
                current[1] = point[1];
                drawn = any = true;
            }
        }
        const size_t written = m->path_segments.length - *first;
        if (written + (open_first ? 1u : 0u) + made_count > LITRYN_PUBLISHING_SHAPE_SEGMENTS)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
        }
        if (open_first)
        {
            TRY(litryn_vector_append(&m->path_segments, &opening, 1));
        }
        TRY(litryn_vector_append(&m->path_segments, made, made_count));
    }
    if (moved && !drawn)
    {
        /* A last \\move draws nothing. */
        return short_of_parts(c, &parts, spelled, last, LITRYN_PUBLISHING_HINT_PATH_FORM);
    }
    if (!any)
    {
        return short_of_parts(c, &parts, spelled, spelled, LITRYN_PUBLISHING_HINT_PATH_FORM);
    }
    *count = m->path_segments.length - *first;
    return LITRYN_OK;
}

/* Where a stroke's alignment and arrowheads can be drawn (LANGUAGE §5): `position: inside` or
 * `outside` on an outline whose every part is closed, and `outside` a path's outline only filled
 * (its outside is exact by an even-odd clip where no part of the outline covers another, and a
 * fill covers any part that does); `start` on an open first outline's start and `end` on an open
 * last outline's end. A rectangle, an ellipse and a boolean are closed; a line is open. Answers
 * the part that cannot be drawn, 5 align, 6 start or 7 end, or 0. `outlined`: a path's or a
 * declared outline's own segments decide. */
unsigned litryn_publish_stroke_ends_part(const litryn_publishing *m,
                                         const litryn_publishing_graphic *g,
                                         const litryn_line_value *l, bool outlined)
{
    if (l->align == LITRYN_LINE_ALIGN_CENTER && !l->start && !l->end)
    {
        return 0;
    }
    bool closed = g->kind != LITRYN_PUBLISHING_LINE, first_open = !closed, last_open = !closed;
    bool path_outline = g->kind == LITRYN_PUBLISHING_PATH;
    size_t first = g->segments;
    size_t count = g->segment_count;
    if (g->shape != SIZE_MAX)
    {
        const litryn_publishing_shape *row =
            (const litryn_publishing_shape *)m->shapes.data + g->shape;
        path_outline = row->kind == LITRYN_PUBLISHING_SHAPE_PATH;
        first = row->written;
        count = path_outline ? row->written_count : 0;
    }
    if (outlined && path_outline && count)
    {
        const litryn_path_segment *segments =
            (const litryn_path_segment *)m->path_segments.data + first;
        for (size_t i = 0; i < count; ++i)
        {
            const bool ends = i + 1 == count || segments[i + 1].verb == LITRYN_PATH_MOVE;
            closed = closed && (!ends || segments[i].verb == LITRYN_PATH_CLOSE);
        }
        /* The first outline runs to the segment before the next \\move, the last to the end. */
        size_t end = 0;
        while (end + 1 < count && segments[end + 1].verb != LITRYN_PATH_MOVE)
        {
            ++end;
        }
        first_open = segments[end].verb != LITRYN_PATH_CLOSE;
        last_open = segments[count - 1].verb != LITRYN_PATH_CLOSE;
    }
    if (l->align != LITRYN_LINE_ALIGN_CENTER &&
        (!closed || (l->align == LITRYN_LINE_ALIGN_OUTSIDE && path_outline &&
                     !(g->paints & LITRYN_PUBLISHING_FILLED))))
    {
        return 5;
    }
    return l->start && !first_open ? 6 : l->end && !last_open ? 7 : 0;
}

static litryn_result stroke_ends(collector *c, const litryn_publishing_graphic *g, bool outlined)
{
    const litryn_publishing_line_part *line = parts_of(c->model, g).line;
    const unsigned part = litryn_publish_stroke_ends_part(c->model, g, &line->line, outlined);
    if (!part)
    {
        return LITRYN_OK;
    }
    return hinted(c, line->named ? g->stroke_value : line->parts[part],
                  part == 5 ? LITRYN_PUBLISHING_HINT_LINE_ALIGN : LITRYN_PUBLISHING_HINT_LINE_HEAD);
}

/* A paint written as a bare name, for the editor's choices (litryn_publishing_graphic). */
static litryn_result paint_name(collector *c, litryn_authored_handle h, size_t *out)
{
    *out = 0;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    litryn_authored_name written;
    size_t segments;
    TRY(litryn_authored_result_name(c->authored, h, &written));
    TRY(litryn_authored_result_name_segment_count(c->authored, written, &segments));
    if (segments != 1)
    {
        return LITRYN_OK; /* A library's name: the editor offers the document's own. */
    }
    /* As written: an input's name is no swatch. */
    const char *spelled = "";
    const bool own = c->own_ids;
    c->own_ids = true;
    const litryn_result read = litryn_publish_name(c, h, &spelled);
    c->own_ids = own;
    TRY(read);
    const size_t at = litryn_publish_value_called(c, spelled, strlen(spelled));
    const size_t built_in = litryn_color_release_at(spelled);
    *out = at != SIZE_MAX ? at + LITRYN_COLOR_NAMES + 1 : built_in != SIZE_MAX ? built_in + 1 : 0;
    return LITRYN_OK;
}

/* The edge a binding names (LANGUAGE §12), clockwise from the top, or 4 for none. */
static litryn_result edge_index(collector *c, litryn_authored_handle binding, size_t *out)
{
    static const char *const edges[4] = {"top", "right", "bottom", "left"};
    *out = 4;
    const char *spelled = "";
    bool simple;
    TRY(litryn_publish_simple_name(c, binding, &spelled, &simple));
    for (size_t k = 0; simple && k < 4; ++k)
    {
        *out = strcmp(edges[k], spelled) ? *out : k;
    }
    return LITRYN_OK;
}

/* A record named with \\let where a box's record belongs (LANGUAGE §3, §5): a bare name of a
 * shared value that is a record reads as that record, *out its expression where it is declared;
 * anything else is read as written, *out `h`. */
litryn_result litryn_publish_named_record(collector *c, litryn_authored_handle h,
                                          litryn_authored_handle *out)
{
    *out = h;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    litryn_authored_name written;
    size_t segments;
    TRY(litryn_authored_result_name(c->authored, h, &written));
    TRY(litryn_authored_result_name_segment_count(c->authored, written, &segments));
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    const char *spelled = "";
    TRY(litryn_publish_name(c, h, &spelled));
    const size_t at = litryn_publish_value_called(c, spelled, strlen(spelled));
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind == LITRYN_PUBLISHING_VALUE_RECORD && litryn_authored_handle_is_valid(v->expression))
    {
        *out = v->expression;
    }
    return LITRYN_OK;
}

/* A box's `stroke:` written as a record of its edges (LANGUAGE §5, §12). A record naming no
 * edge is no edge record (*out stays false): a line record, which its reader decides. One naming
 * only edges, each once, is: each edge's value is a line of a box's parts, read as a stroke is,
 * into a row of the box edges `g` points at. A record mixing edges with anything else (a line's
 * part, an unknown name, an entry without one) is problem 3071 where it departs from its first
 * entry's kind: at its first edge when that entry is no edge, else at the first entry that is
 * not one; so is an edge written twice. */
static litryn_result edge_record(collector *c, litryn_authored_handle stroke,
                                 litryn_publishing_graphic *g, bool *out)
{
    *out = false;
    litryn_authored_node_info n;
    TRY(node(c, stroke, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD || !n.entry_count)
    {
        return LITRYN_OK;
    }
    size_t read = 0;
    size_t named = 0;
    litryn_authored_origin first_edge = {0};
    bool first = false; /* Whether the first entry read names an edge. */
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, stroke, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        size_t k = 4;
        if (target.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(edge_index(c, e.target, &k));
        }
        if (k < 4 && !named++)
        {
            TRY(litryn_publish_whole(c, e.target, &first_edge));
            first = !read;
        }
        ++read;
    }
    if (!named)
    {
        return LITRYN_OK;
    }
    if (!first)
    {
        /* A line's record, by its first part, with an edge among its parts. */
        return hinted(c, first_edge, LITRYN_PUBLISHING_HINT_EDGE);
    }
    /* Edges, each a line of a box's parts merged by part with the default line. */
    litryn_publishing_stroke_edges row = {0};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, stroke, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, e.target, &at));
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        size_t k = 4;
        if (target.kind == LITRYN_AUTHORED_BINDING)
        {
            TRY(edge_index(c, e.target, &k));
        }
        if (k == 4 || (row.written & (1u << k)))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EDGE);
        }
        litryn_authored_handle value;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &value));
        litryn_publishing_graphic one = {
            .id = "",
            .page_id = "",
            .shape = SIZE_MAX,
            .kind = LITRYN_PUBLISHING_RECTANGLE,
            .lengths = {[4] = {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                               .em = {0, 1, false}}}};
        litryn_publishing_parts parts = {0};
        TRY(litryn_publish_shape_paint(c, litryn_authored_handle_null(), value, BOX_LINE, false,
                                       false, &one, &parts));
        litryn_publishing_stroke_edge *edge = &row.edge[k];
        edge->line = parts.line.line;
        edge->line.painted = (one.paints & LITRYN_PUBLISHING_STROKED) != 0;
        edge->line.rgb =
            (litryn_u32)(one.stroke_rgb[0] << 16 | one.stroke_rgb[1] << 8 | one.stroke_rgb[2]);
        edge->line.ink = one.stroke_ink;
        /* A gradient edge (LANGUAGE §5) spans the box as its line stroking the whole box
         * would. */
        edge->line.gradient = parts.gradients.stroke;
        edge->line.width = one.lengths[4];
        edge->value = one.stroke_value;
        edge->binding = at;
        memcpy(edge->bindings, parts.line.bindings, sizeof(edge->bindings));
        memcpy(edge->parts, parts.line.parts, sizeof(edge->parts));
        edge->named = parts.line.named;
        edge->paint_name = one.stroke_name;
        row.written |= (unsigned char)(1u << k);
        g->paints |= edge->line.painted ? LITRYN_PUBLISHING_STROKED : 0u;
    }
    TRY(litryn_vector_append(&c->model->box_edges, &row, 1));
    g->edges = c->model->box_edges.length;
    *out = true;
    return LITRYN_OK;
}

/* `over`'s written parts laid on `under`'s, with the origins of the parts it writes: a line that
 * writes no part is a bare paint, `(paint: …)`. */
static void edge_over(litryn_publishing_stroke_edge *under,
                      const litryn_publishing_stroke_edge *over)
{
    litryn_line_value line = over->line;
    line.written = line.written ? line.written : LITRYN_LINE_PAINT;
    for (size_t part = 0; part < LITRYN_LINE_PARTS; ++part)
    {
        if (line.written & (1u << part))
        {
            under->bindings[part] = over->bindings[part];
            under->parts[part] = over->parts[part];
        }
    }
    if (line.written & LITRYN_LINE_PAINT)
    {
        under->paint_name = over->paint_name;
    }
    litryn_line_over(&under->line, &line);
    under->value = over->value;
    under->binding = over->binding;
    under->named = over->named;
}

/* A line for the whole box written out as that line on each of its four edges. */
static void every_edge(litryn_publishing_stroke_layer *layer)
{
    if (layer->edged)
    {
        return;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        layer->edges.edge[k] = layer->line;
    }
    layer->edges.written = 15u;
    layer->edged = true;
}

void litryn_publishing_line_takes(litryn_line_value *line, unsigned accepted)
{
    const unsigned out = line->written & ~accepted;
    line->align = out & LITRYN_LINE_ALIGN ? LITRYN_LINE_ALIGN_CENTER : line->align;
    line->start = out & LITRYN_LINE_START ? LITRYN_LINE_HEAD_NONE : line->start;
    line->end = out & LITRYN_LINE_END ? LITRYN_LINE_HEAD_NONE : line->end;
    line->written &= accepted;
}

void litryn_publishing_stroke_over(litryn_publishing_stroke_layer *under,
                                   const litryn_publishing_stroke_layer *over)
{
    if (!under->edged && !over->edged)
    {
        edge_over(&under->line, &over->line);
        return;
    }
    litryn_publishing_stroke_layer written = *over;
    every_edge(under);
    every_edge(&written);
    for (size_t k = 0; k < 4; ++k)
    {
        if (!(written.edges.written & (1u << k)))
        {
            continue;
        }
        if (under->edges.written & (1u << k))
        {
            edge_over(&under->edges.edge[k], &written.edges.edge[k]);
        }
        else
        {
            under->edges.edge[k] = written.edges.edge[k];
        }
    }
    under->edges.written |= written.edges.written;
}

/* A drawn shape's or a frame's paint (LANGUAGE §5): `fill:` a paint, and `stroke:` a paint, a
 * line's name or a line record of the parts `accepted`, merging by part with the default line:
 * 1pt, black, solid, butt caps, mitred joins, centred, no heads; on a `box`, also a record of its
 * edges. Unwritten, a line's stroke is the default line and any other's is none here (a drawn
 * shape given neither fill nor stroke gains its outline from its builder). */
litryn_result litryn_publish_shape_paint(collector *c, litryn_authored_handle fill,
                                         litryn_authored_handle stroke, unsigned accepted,
                                         bool line, bool box, litryn_publishing_graphic *g,
                                         litryn_publishing_parts *parts)
{
    litryn_publishing_line_part *l = &parts->line;
    litryn_gradient *fill_gradient = &parts->gradients.fill;
    litryn_gradient *stroke_gradient = &parts->gradients.stroke;
    if (litryn_authored_handle_is_valid(fill))
    {
        bool painted;
        TRY(litryn_publish_paint_value(c, fill, &painted, g->rgb, &g->ink, fill_gradient,
                                       &g->rgb_written));
        TRY(litryn_publish_whole(c, fill, &g->color_value));
        TRY(paint_name(c, fill, &g->fill_name));
        g->paints |= painted ? LITRYN_PUBLISHING_FILLED : 0u;
    }
    bool stroked = line;
    bool edges = false;
    if (line)
    {
        /* Black unless written: the built-in black. */
        litryn_color_builtin("black", NULL, &g->ink);
    }
    if (box && litryn_authored_handle_is_valid(stroke))
    {
        /* Its edges, written in place or named with \\let: a name stands for the whole record. */
        litryn_authored_handle record;
        TRY(litryn_publish_named_record(c, stroke, &record));
        TRY(edge_record(c, record, g, &edges));
        l->named = edges && record.index != stroke.index;
    }
    if (edges)
    {
        TRY(litryn_publish_whole(c, stroke, &g->stroke_value));
    }
    else if (litryn_authored_handle_is_valid(stroke))
    {
        litryn_authored_handle paint = stroke;
        TRY(litryn_publish_whole(c, stroke, &g->stroke_value));
        litryn_line_evaluation e;
        TRY(litryn_publish_line_field(c, stroke, accepted, &l->line, &e));
        if (e.outcome == LITRYN_LINE_EVALUATED)
        {
            paint = e.values[0];
            l->named = e.named;
            if (!(l->line.written & LITRYN_LINE_PAINT))
            {
                stroked = true; /* The default line's black. */
                litryn_color_builtin("black", NULL, line ? &g->ink : &g->stroke_ink);
            }
            for (size_t part = 0; !e.named && part < LITRYN_LINE_PARTS; ++part)
            {
                if (litryn_authored_handle_is_valid(e.bindings[part]))
                {
                    TRY(litryn_publish_whole(c, e.bindings[part], &l->bindings[part]));
                    TRY(litryn_publish_whole(c, e.values[part], &l->parts[part]));
                }
            }
            if (e.named && (l->line.written & LITRYN_LINE_PAINT))
            {
                /* A named line's paint, resolved where it is declared. */
                stroked = l->line.painted;
                unsigned *rgb = line ? g->rgb : g->stroke_rgb;
                for (size_t i = 0; i < 3; ++i)
                {
                    rgb[i] = (l->line.rgb >> (16 - 8 * i)) & 0xffu;
                }
                *(line ? &g->ink : &g->stroke_ink) = l->line.ink;
                *(line ? fill_gradient : stroke_gradient) = l->line.gradient;
            }
            if (l->line.written & LITRYN_LINE_WIDTH)
            {
                g->lengths[4] = l->line.width;
                g->origins[4] = l->parts[1];
                if (!e.named)
                {
                    /* Read again as a field, so a width reading a shared value is its binding. */
                    TRY(litryn_publish_length(c, e.values[1], &g->lengths[4]));
                }
            }
        }
        if (litryn_authored_handle_is_valid(paint))
        {
            TRY(litryn_publish_paint_value(
                c, paint, &stroked, line ? g->rgb : g->stroke_rgb, line ? &g->ink : &g->stroke_ink,
                line ? fill_gradient : stroke_gradient, line ? &g->rgb_written : NULL));
            TRY(paint_name(c, paint, &g->stroke_name));
            if (line)
            {
                TRY(litryn_publish_whole(c, paint, &g->color_value));
            }
        }
    }
    g->paints |= stroked ? LITRYN_PUBLISHING_STROKED : 0u;
    return LITRYN_OK;
}

/* One corner's radius: an absolute length, zero or more. */
static litryn_result corner_radius(collector *c, litryn_authored_handle h,
                                   litryn_quantity_length *out)
{
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    c->report.origin = at;
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, h, &q));
    if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
        q.as.length.em.numerator)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_CORNER);
    }
    *out = q.as.length;
    return LITRYN_OK;
}

litryn_result litryn_publish_corner_field(collector *c, litryn_authored_handle h,
                                          litryn_publishing_corner_part *g)
{
    const char *const *parts = corner_names;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_corner corner = {.form = 1, .radius = {zero, zero, zero, zero}};
    litryn_publishing_corner *out = &g->corner;
    TRY(litryn_publish_whole(c, h, &g->value));
    const litryn_authored_handle written = h;
    TRY(litryn_publish_named_record(c, h, &h));
    /* A record named with \\let is the \\let's: no part of it is this object's to edit. */
    const bool named = h.index != written.index;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(corner_radius(c, h, &corner.radius[0]));
        corner.radius[1] = corner.radius[2] = corner.radius[3] = corner.radius[0];
        corner.written = 15u;
        *out = corner;
        return LITRYN_OK;
    }
    corner.form = 2;
    bool seen[4] = {false, false, false, false};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, e.target, &at));
        litryn_authored_node_info target;
        TRY(node(c, e.target, &target));
        if (target.kind != LITRYN_AUTHORED_BINDING)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_CORNER);
        }
        litryn_authored_handle part;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &part));
        const char *spelled = "";
        TRY(litryn_publish_name(c, e.target, &spelled));
        size_t k = 0;
        while (k < 4 && strcmp(parts[k], spelled))
        {
            ++k;
        }
        if (k == 4 || seen[k])
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_CORNER);
        }
        seen[k] = true;
        corner.written |= (unsigned char)(1u << k);
        TRY(corner_radius(c, part, &corner.radius[k]));
        if (!named)
        {
            g->bindings[k] = at;
            TRY(litryn_publish_whole(c, part, &g->parts[k]));
        }
    }
    *out = corner;
    return LITRYN_OK;
}

/* `wrap:`'s kind, a litryn_publishing_wrap kind, refused where written. */
litryn_result litryn_publish_wrap_kind(collector *c, litryn_authored_handle wrap, bool admitted,
                                       unsigned char *out)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, wrap, &spelled));
    litryn_authored_node_info n;
    TRY(node(c, wrap, &n));
    const char *word = "";
    bool none = false;
    TRY(litryn_publish_none_value(c, wrap, &none));
    if (none)
    {
        word = "none";
        n.kind = LITRYN_AUTHORED_SYMBOL;
    }
    else if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, wrap, &word));
    }
    static const char *const kinds[] = {"none", "bounds", "jump", "jump-column", "outline"};
    size_t k = 0;
    while (k < 5 && strcmp(word, kinds[k]))
    {
        ++k;
    }
    if (k == 5)
    {
        /* A geometry is a wrap not set yet; anything else is no wrap. */
        return hinted(c, spelled,
                      n.kind != LITRYN_AUTHORED_SYMBOL ? LITRYN_PUBLISHING_HINT_WRAP_KIND
                                                       : LITRYN_PUBLISHING_HINT_WRAP_FORM);
    }
    if (k && !admitted)
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_WRAP_OBJECT);
    }
    *out = (unsigned char)k;
    return LITRYN_OK;
}

/* `wrap-side:`'s words by litryn_publishing_wrap_side; the editor names them from this table. */
static const char *const wrap_side_names[] = {"both",  "largest", "left",
                                              "right", "inside",  "outside"};

unsigned litryn_publishing_wrap_side_named(const char *word)
{
    unsigned side = 0;
    while (side < LITRYN_PUBLISHING_WRAP_SIDE_COUNT && strcmp(word, wrap_side_names[side]) != 0)
    {
        ++side;
    }
    return side;
}

/* `wrap-gap:` and `wrap-side:` into out, each refused where written. */
litryn_result litryn_publish_wrap_parts(collector *c, litryn_authored_handle gap,
                                        litryn_authored_handle side, litryn_publishing_wrap *out)
{
    litryn_authored_origin spelled;
    litryn_authored_node_info n;
    if (litryn_authored_handle_is_valid(gap))
    {
        litryn_authored_origin origins[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_insets(c, gap, &out->gap, origins, &record));
        for (size_t e = 0; e < 6; ++e)
        {
            if (((out->gap.set >> e) & 1u) &&
                (out->gap.v[e].absolute.negative || out->gap.v[e].em.numerator))
            {
                TRY(litryn_publish_whole(c, gap, &spelled));
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_WRAP_FORM);
            }
        }
    }
    if (litryn_authored_handle_is_valid(side))
    {
        TRY(litryn_publish_whole(c, side, &spelled));
        const char *sided = "";
        TRY(node(c, side, &n));
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, side, &sided));
        }
        const unsigned at = litryn_publishing_wrap_side_named(sided);
        if (at == LITRYN_PUBLISHING_WRAP_SIDE_COUNT)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_WRAP_FORM);
        }
        out->side = (unsigned char)at;
    }
    return LITRYN_OK;
}

static litryn_result wrap_options(collector *c, litryn_authored_handle h,
                                  litryn_authored_handle wrap, litryn_authored_handle gap,
                                  litryn_authored_handle side, bool admitted,
                                  litryn_publishing_wrap *out)
{
    *out = (litryn_publishing_wrap){0};
    if (!litryn_authored_handle_is_valid(wrap))
    {
        if (litryn_authored_handle_is_valid(gap) || litryn_authored_handle_is_valid(side))
        {
            litryn_authored_origin spelled;
            TRY(litryn_publish_whole(c, litryn_authored_handle_is_valid(gap) ? gap : side,
                                     &spelled));
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_WRAP_FORM);
        }
        return LITRYN_OK;
    }
    TRY(litryn_publish_wrap_kind(c, wrap, admitted, &out->kind));
    TRY(litryn_publish_field_binding(c, h, "wrap", &out->value, &out->binding));
    TRY(litryn_publish_field_binding(c, h, "wrap-gap", &out->gap_value, &out->gap_binding));
    TRY(litryn_publish_field_binding(c, h, "wrap-side", &out->side_value, &out->side_binding));
    return litryn_publish_wrap_parts(c, gap, side, out);
}

/* wrap_options with a library style's wrap, gap or side (litryn_publish_style_object; objects[0] to
 * [2], each a row of style_objects or SIZE_MAX, from litryn_publish_object_style, which kept a
 * styled gap or side only beside a wrap) laid over what the object reads. */
litryn_result litryn_publish_styled_wrap_options(
    collector *c, litryn_authored_handle h, litryn_authored_handle wrap, litryn_authored_handle gap,
    litryn_authored_handle side, const size_t objects[3], bool admitted,
    const litryn_publish_object_stack *stack, size_t gap_at, litryn_publishing_wrap *out)
{
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    if (objects[0] == SIZE_MAX)
    {
        TRY(wrap_options(c, h, wrap, gap, side, admitted, out));
    }
    else
    {
        *out = (litryn_publishing_wrap){.kind = rows[objects[0]].wrap.kind};
        if (out->kind && !admitted)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_style_at(c, h, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_WRAP_OBJECT);
        }
        TRY(litryn_publish_field_binding(c, h, "wrap-gap", &out->gap_value, &out->gap_binding));
        TRY(litryn_publish_field_binding(c, h, "wrap-side", &out->side_value, &out->side_binding));
        TRY(litryn_publish_wrap_parts(c, gap, side, out));
    }
    if (objects[1] != SIZE_MAX)
    {
        out->gap = rows[objects[1]].wrap.gap;
    }
    if (objects[2] != SIZE_MAX)
    {
        out->side = rows[objects[2]].wrap.side;
    }
    out->styled = stack ? stack->wraps : 0;
    if (stack && out->kind && (litryn_authored_handle_is_valid(gap) || objects[1] != SIZE_MAX))
    {
        TRY(edges_under(c, stack, gap_at, false, &out->gap));
    }
    return LITRYN_OK;
}

/* A page or one of its groups owns this declaration, rather than an artwork or story. */
static bool on_page(const collector *c)
{
    const litryn_publishing_owner *owners = c->model->owners.data;
    return c->tree_owner < c->model->owners.length &&
           owners[c->tree_owner].kind == LITRYN_PUBLISHING_OWNER_PAGE;
}

/* Whether the object being read stands in a page's tree or an artwork's: what a page's or an
 * artwork's wraps cover, under clipping and masking groups too, its box kept within their clips; in
 * an artwork, on each page a use or a decoration places it (litryn_publishing_wraps). */
bool litryn_publish_wrap_reaches(const collector *c)
{
    if (c->tree_owner >= c->model->owners.length)
    {
        return false;
    }
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)c->model->owners.data + c->tree_owner;
    const bool held = owner->drawn[0] && !owner->called && c->tree_parent != SIZE_MAX;
    return owner->kind == LITRYN_PUBLISHING_OWNER_PAGE ||
           (owner->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !held);
}

/* A line's `from:` or `to:` where it names an object, or a point of one's box, into *out. A record
 * named with \\let is that record: *point is what `to:` then reads, null for an object. */
static litryn_result line_end(collector *c, litryn_authored_handle h,
                              litryn_publishing_line_end *out, litryn_authored_handle *point)
{
    litryn_authored_node_info n;
    TRY(litryn_publish_named_record(c, h, point));
    TRY(node(c, *point, &n));
    if (n.kind != LITRYN_AUTHORED_SYMBOL)
    {
        return LITRYN_OK;
    }
    *point = litryn_authored_handle_null();
    litryn_authored_name name;
    size_t segments = 0;
    TRY(litryn_publish_whole(c, h, &out->value));
    TRY(litryn_authored_result_name(c->authored, h, &name));
    TRY(litryn_authored_result_name_segment_count(c->authored, name, &segments));
    TRY(litryn_publish_held_segments(c, name, 1, &out->object));
    if (segments == 1)
    {
        return LITRYN_OK;
    }
    const char *whole = "";
    TRY(litryn_publish_held_segments(c, name, segments, &whole));
    const char *place = whole + strlen(out->object) + 1;
    const unsigned at = litryn_publish_place_named(place);
    out->point = at < 9 ? (unsigned char)(at + 1) : 0;
    return out->point ? LITRYN_OK : hinted(c, out->value, LITRYN_PUBLISHING_HINT_LINE_OBJECT);
}

litryn_result litryn_publish_line_route(collector *c, litryn_authored_handle route,
                                        litryn_authored_handle turn, bool *elbow,
                                        litryn_quantity_length *turn_at)
{
    if (litryn_authored_handle_is_valid(route))
    {
        litryn_authored_node_info n;
        const char *word = "";
        TRY(node(c, route, &n));
        TRY(n.kind == LITRYN_AUTHORED_SYMBOL ? litryn_publish_name(c, route, &word) : LITRYN_OK);
        *elbow = !strcmp(word, "elbow");
        if (!*elbow && strcmp(word, "straight") != 0)
        {
            TRY(litryn_publish_whole(c, route, &c->report.origin));
            return inadmissible(c);
        }
    }
    if (litryn_authored_handle_is_valid(turn))
    {
        TRY(litryn_publish_whole(c, turn, &c->report.origin));
        TRY(litryn_publish_length(c, turn, turn_at));
        return turn_at->absolute.numerator ? LITRYN_OK : inadmissible(c);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_label_place(collector *c, litryn_authored_handle at,
                                         litryn_authored_handle side,
                                         litryn_publishing_label_place *out)
{
    static const char *const sides[] = {"top", "bottom", "left", "right", "center"};
    if (litryn_authored_handle_is_valid(at))
    {
        litryn_quantity_evaluation q;
        TRY(litryn_publish_whole(c, at, &c->report.origin));
        TRY(litryn_publish_evaluate_field(c, at, &q));
        out->written = true;
        out->shared =
            q.outcome == LITRYN_QUANTITY_EVALUATED && q.value.kind == LITRYN_QUANTITY_RATIO;
        TRY(out->shared ? litryn_publish_ratio_value(c, at, &out->share)
                        : litryn_publish_length(c, at, &out->at));
        if (out->shared && !litryn_publish_rational_within(out->share, 0, 1, 1, 1))
        {
            return inadmissible(c);
        }
    }
    if (litryn_authored_handle_is_valid(side))
    {
        litryn_authored_node_info n;
        const char *word = "";
        TRY(node(c, side, &n));
        TRY(n.kind == LITRYN_AUTHORED_SYMBOL ? litryn_publish_name(c, side, &word) : LITRYN_OK);
        out->side = 0;
        for (unsigned char k = 0; k < 5; ++k)
        {
            out->side = strcmp(word, sides[k]) ? out->side : (unsigned char)(k + 1);
        }
        if (!out->side)
        {
            TRY(litryn_publish_whole(c, side, &c->report.origin));
            return inadmissible(c);
        }
    }
    return LITRYN_OK;
}

/* How a line goes besides where it stands: its own route and first turn, or a library style's
 * (`objects`, as litryn_publish_object_style gives them for the two), and how it turns, its
 * corner's one length. A style's corners of a box are none of a line's. */
static litryn_result line_route(collector *c, litryn_authored_handle route,
                                litryn_authored_handle turn, const size_t objects[2],
                                bool own_corner, const litryn_publishing_corner_part *corner,
                                litryn_publishing_line_ends *out)
{
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    TRY(litryn_publish_line_route(c, route, turn, &out->elbow, &out->turn_at));
    out->elbow = objects[0] != SIZE_MAX ? rows[objects[0]].elbow : out->elbow;
    out->turn_at = objects[1] != SIZE_MAX ? rows[objects[1]].turn_at : out->turn_at;
    out->turned = objects[1] != SIZE_MAX || litryn_authored_handle_is_valid(turn);
    if (corner->corner.form == 1)
    {
        out->corner = corner->corner.radius[0];
    }
    else if (corner->corner.form && own_corner)
    {
        return hinted(c, corner->value, LITRYN_PUBLISHING_HINT_CORNER);
    }
    return LITRYN_OK;
}

/* Where a line's label stands and the style it is set in: its own `label-at`, `label-side` and
 * `label-style`, in that order in `v`, or a library style's (`objects`). */
static litryn_result line_label(collector *c, const litryn_authored_handle v[3],
                                const size_t objects[3], litryn_publishing_label_place *place,
                                litryn_publish_label *label)
{
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    TRY(litryn_publish_label_place(c, v[0], v[1], place));
    if (objects[0] != SIZE_MAX)
    {
        const unsigned char side = place->side;
        *place = rows[objects[0]].label;
        place->side = side;
    }
    place->side = objects[1] != SIZE_MAX ? rows[objects[1]].label.side : place->side;
    label->style = v[2];
    label->named = objects[2] != SIZE_MAX ? rows[objects[2]].label_style : "";
    return LITRYN_OK;
}

litryn_result litryn_publish_graphic(collector *c, litryn_authored_handle h, const char *command,
                                     size_t outline, size_t *style, litryn_publish_label *label)
{
    enum
    {
        X,
        Y,
        WIDTH,
        HEIGHT,
        FILL,
        STROKE,
        AREA,
        TO,
        LAYER,
        BODY,
        CORNER,
        OVERPRINT,
        WRAP,
        WRAP_GAP,
        WRAP_SIDE,
        STYLE,
        FROM,
        ROUTE,
        TURN_AT,
        LABEL_AT,
        LABEL_SIDE,
        LABEL_STYLE,
        SLOTS
    };

    static const char *const all[SLOTS] = {
        "x",     "y",     "width",   "height",    "fill",       "stroke",     "area",      "to",
        "layer", "body",  "corner",  "overprint", "wrap",       "wrap-gap",   "wrap-side", "style",
        "from",  "route", "turn-at", "label-at",  "label-side", "label-style"};
    /* An ellipse's list ends before CORNER and a drawn outline's before BODY. */
    static const unsigned boxed[] = {X,     Y,         WIDTH, HEIGHT,   FILL,      STROKE, AREA,
                                     LAYER, OVERPRINT, WRAP,  WRAP_GAP, WRAP_SIDE, STYLE,  CORNER};
    static const unsigned lined[] = {
        X,     Y,    TO,    STROKE,  LAYER,  OVERPRINT, WRAP,       WRAP_GAP,    WRAP_SIDE,
        STYLE, FROM, ROUTE, TURN_AT, CORNER, LABEL_AT,  LABEL_SIDE, LABEL_STYLE, BODY};
    static const unsigned drawn[] = {X,    Y,        FILL,      STROKE, LAYER, OVERPRINT,
                                     WRAP, WRAP_GAP, WRAP_SIDE, STYLE,  BODY};
    const bool line = !strcmp(command, "line");
    litryn_path_combine_kind combine = LITRYN_PATH_UNION;
    const bool boolean = litryn_publish_boolean_name(command, &combine);
    const bool shaped = boolean || outline != SIZE_MAX;
    const bool path = !strcmp(command, "path");
    const bool ellipse = !strcmp(command, "ellipse");
    const unsigned *slots = line ? lined : shaped || path ? drawn : boxed;
    /* A declared outline's use has no body: its outline is its declaration's. A rectangle and a
     * line take `corner:`. */
    const size_t count = line                  ? sizeof(lined) / sizeof(lined[0])
                         : outline != SIZE_MAX ? sizeof(drawn) / sizeof(drawn[0]) - 1
                         : boolean || path     ? sizeof(drawn) / sizeof(drawn[0])
                         : ellipse             ? sizeof(boxed) / sizeof(boxed[0]) - 1
                                               : sizeof(boxed) / sizeof(boxed[0]);
    const char *names[sizeof(lined) / sizeof(lined[0]) + 4];
    litryn_authored_handle got[sizeof(lined) / sizeof(lined[0]) + 4];
    litryn_authored_handle v[SLOTS];
    for (size_t i = 0; i < count; ++i)
    {
        names[i] = all[slots[i]];
    }
    size_t read = count;
    if (!line)
    {
        /* Its name: first, as a frame's, where the command is the shape's own. */
        names[read++] = outline == SIZE_MAX ? "*id" : "id";
    }
    /* In text, where it stands is typography's (litryn_publish_drawn_pictures). */
    if (c->drawn_text && c->tree_depth == 0)
    {
        names[read++] = "anchor";
        names[read++] = "align";
        names[read++] = "span";
    }
    TRY(litryn_publish_fields(c, h, names, read, 0, got));
    size_t style_slot = 0;
    while (style_slot < count && slots[style_slot] != STYLE)
    {
        ++style_slot;
    }
    litryn_u64 styled = 0;
    size_t library[3];
    size_t objects[sizeof(lined) / sizeof(lined[0]) + 4];
    size_t from[SLOTS];
    litryn_publish_object_stack stack;
    size_t stroke_at = SIZE_MAX;
    size_t corner_at = SIZE_MAX;
    bool covers_fill = false;
    {
        /* A drawn outline is styled as a path is; a boolean by its own name. */
        const char *styled_as = outline != SIZE_MAX ? "path" : command;
        TRY(litryn_publish_object_style(c, h, styled_as, names, count, style_slot, got, &styled,
                                        library, objects, &stack));
        for (size_t k = 0; k < count; ++k)
        {
            /* The shape colour command removes a fill only where that cannot reveal
             * a style. A box part's Clear always restores what was underneath. */
            if (slots[k] == FILL && (stack.own_written & ((litryn_u64)1 << k)))
            {
                TRY(style_gives(c, stack.own, styled_as, "fill", &covers_fill));
            }
            stroke_at = slots[k] == STROKE ? k : stroke_at;
            corner_at = slots[k] == CORNER ? k : corner_at;
        }
    }
    for (size_t i = 0; i < SLOTS; ++i)
    {
        v[i] = litryn_authored_handle_null();
        from[i] = SIZE_MAX;
    }
    for (size_t i = 0; i < count; ++i)
    {
        v[slots[i]] = got[i];
        from[slots[i]] = objects[i];
    }
    if (c->drawn_text && c->tree_depth == 0)
    {
        /* In text its `x` and `y` are typography's nudge, from where its text places the artwork
         * holding it, which draws it at its origin. */
        v[X] = v[Y] = litryn_authored_handle_null();
    }
    const bool area = litryn_authored_handle_is_valid(v[AREA]);
    *style = stack.own;
    TRY(litryn_publish_leaf_effect(c, h));
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = {
        .page_id = "",
        .id = "",
        .page = SIZE_MAX,
        .sequence = SIZE_MAX,
        .shape = SIZE_MAX,
        .node = c->model->nodes.length,
        .occurrence = c->tree_number,
        .kind = line      ? LITRYN_PUBLISHING_LINE
                : path    ? LITRYN_PUBLISHING_PATH
                : ellipse ? LITRYN_PUBLISHING_ELLIPSE
                          : LITRYN_PUBLISHING_RECTANGLE,
        .lengths = {zero,
                    zero,
                    zero,
                    zero,
                    {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                     .em = {0, 1, false}}}};
    g.page_id = c->tree_page;
    TRY(litryn_publish_object_name(c, line ? litryn_authored_handle_null() : got[count], &g.id));
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    /* x and y default to 0 (LANGUAGE §12). A path or an outline needs no
     * option: it draws from (0, 0) unless placed. */
    if (!path && !shaped &&
        (line ? !litryn_authored_handle_is_valid(v[TO])
              : !area && (!litryn_authored_handle_is_valid(v[WIDTH]) ||
                          !litryn_authored_handle_is_valid(v[HEIGHT]))))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GRAPHIC_FORM);
    }
    if (outline != SIZE_MAX)
    {
        g.shape = ((const litryn_publishing_value *)c->model->values.data)[outline].shape;
        TRY(litryn_publish_call_name_origin(c, h, &g.name));
    }
    for (size_t i = 0; i < 4; ++i)
    {
        if (!litryn_authored_handle_is_valid(v[X + i]))
        {
            continue;
        }
        litryn_quantity q;
        TRY(litryn_publish_quantity(c, v[X + i], &q));
        if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.em.numerator ||
            (q.as.length.absolute.negative && i >= 2))
        {
            return litryn_publish_not_length(c, &q);
        }
        g.lengths[i] = q.as.length;
        TRY(litryn_publish_whole(c, v[X + i], &g.origins[i]));
    }
    litryn_publishing_line_ends ends = {.graphic = c->model->graphics.length,
                                        .end = {{.object = ""}, {.object = ""}},
                                        .turn_at = zero,
                                        .corner = zero};
    litryn_authored_handle to = v[TO];
    if (line && litryn_authored_handle_is_valid(v[FROM]))
    {
        litryn_authored_handle other;
        TRY(line_end(c, v[FROM], &ends.end[0], &other));
        const litryn_authored_handle twice = litryn_authored_handle_is_valid(v[X]) ? v[X] : v[Y];
        if (!ends.end[0].object[0] || litryn_authored_handle_is_valid(twice))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, ends.end[0].object[0] ? twice : v[FROM], &at));
            return hinted(c, at,
                          ends.end[0].object[0] ? LITRYN_PUBLISHING_HINT_LINE_ENDS
                                                : LITRYN_PUBLISHING_HINT_LINE_OBJECT);
        }
    }
    if (line)
    {
        TRY(line_end(c, v[TO], &ends.end[1], &to));
    }
    const bool tied = ends.end[0].object[0] || ends.end[1].object[0];
    if (tied)
    {
        g.lengths[2].absolute.numerator = 1; /* Any: its objects say where it goes. */
    }
    if (line && litryn_authored_handle_is_valid(to))
    {
        /* Its end, `to:`, a point in its own coordinates, whose origin is x and y. */
        const char *const point[] = {"x", "y"};
        litryn_authored_handle end[2];
        TRY(litryn_publish_whole(c, v[TO], &c->report.origin));
        TRY(litryn_publish_fields(c, to, point, 2, 2, end));
        for (size_t axis = 0; axis < 2; ++axis)
        {
            litryn_quantity q;
            TRY(litryn_publish_quantity(c, end[axis], &q));
            if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.em.numerator)
            {
                return litryn_publish_not_length(c, &q);
            }
            g.lengths[2 + axis] = q.as.length;
            TRY(litryn_publish_whole(c, end[axis], &g.origins[2 + axis]));
        }
    }
    if (area)
    {
        TRY(litryn_publish_area_geometry(c, v[AREA], v + X, &g.area, g.lengths));
    }

    /* A line's stroke is black unless written; any other shape's is the default line in black
     * unless it has a fill or a stroke (below, once its styles are read). A `\\line` takes no
     * align, and a line, a path and a drawn outline take arrowheads. */
    enum
    {
        HEADS = LITRYN_LINE_START | LITRYN_LINE_END
    };

    const unsigned accepted = line ? (BOX_LINE & ~LITRYN_LINE_ALIGN) | HEADS
                              : path || outline != SIZE_MAX ? BOX_LINE | HEADS
                                                            : BOX_LINE;
    /* A rectangle drawn as itself is a box: its stroke may be written by edge. */
    const bool box = g.kind == LITRYN_PUBLISHING_RECTANGLE && !shaped;
    litryn_publishing_parts parts = {0};
    const bool own_stroke =
        stroke_at == SIZE_MAX || (stack.own_written & ((litryn_u64)1 << stroke_at));
    TRY(litryn_publish_shape_paint(c, v[FILL], v[STROKE], own_stroke ? accepted : STYLE_LINE, line,
                                   box, &g, &parts));
    litryn_publishing_line_takes(&parts.line.line, accepted);
    if (litryn_authored_handle_is_valid(v[OVERPRINT]))
    {
        TRY(litryn_publish_overprint_field(c, v[OVERPRINT], line, &g.overprint));
        TRY(litryn_publish_field_binding(c, h, "overprint", &g.overprint_value,
                                         &g.overprint_binding));
    }
    else if (from[OVERPRINT] != SIZE_MAX)
    {
        /* A library style's, as its library read it: a line has no fill to print over. */
        g.overprint =
            ((const litryn_publishing_style_object *)c->model->style_objects.data)[from[OVERPRINT]]
                .overprint;
        if (line && (g.overprint & LITRYN_PUBLISHING_FILLED))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_style_at(c, h, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_OVERPRINT);
        }
    }
    if (litryn_authored_handle_is_valid(v[CORNER]))
    {
        TRY(litryn_publish_corner_field(c, v[CORNER], &parts.corner));
    }
    TRY(litryn_publish_library_paint(c, h, library, accepted, box, &g, &parts));
    if (covers_fill)
    {
        g.styled_options |= LITRYN_PUBLISHING_COVERED_FILL;
    }
    bool merged = false;
    TRY(litryn_publish_paint_under(c, &stack, stroke_at, corner_at, accepted, line, box, &g, &parts,
                                   &merged));
    if (line)
    {
        TRY(line_route(c, v[ROUTE], v[TURN_AT], from + ROUTE,
                       corner_at < 64 && ((stack.own_written >> corner_at) & 1u), &parts.corner,
                       &ends));
        TRY(style_gives(c, stack.own, command, "route", &ends.routed));
        ends.labelled = litryn_authored_handle_is_valid(v[BODY]);
        TRY(line_label(c, v + LABEL_AT, from + LABEL_AT, &ends.label, label));
        label->body = v[BODY];
    }
    if (tied || ends.elbow || ends.labelled)
    {
        /* Where it goes is found once its objects have their places (litryn_publish_line_ends). */
        TRY(litryn_vector_append(&c->model->line_ends, &ends, 1));
        g.ends = c->model->line_ends.length;
    }
    if (!line && !library[1] && !litryn_authored_handle_is_valid(v[STROKE]) &&
        !(g.paints & LITRYN_PUBLISHING_FILLED) && !parts.gradients.fill.count)
    {
        /* A shape given neither a stroke nor a fill that paints draws the default line as its
         * outline, as a drawing program does. */
        g.paints |= LITRYN_PUBLISHING_STROKED;
        litryn_color_builtin("black", NULL, &g.stroke_ink);
    }
    TRY(litryn_publish_part_rows(c->model, &parts, &g));
    if (styled || merged)
    {
        TRY(litryn_publish_unstyle_graphic(c, &g)); /* An editor writes the shape's own option. */
    }
    /* A rectangle, ellipse, line, path or drawn outline on a page wraps text, in
     * groups too. */
    litryn_publishing_wrap wrap;
    size_t gap_at = SIZE_MAX;
    for (size_t k = 0; k < count; ++k)
    {
        gap_at = slots[k] == WRAP_GAP ? k : gap_at;
    }
    TRY(litryn_publish_styled_wrap_options(c, h, v[WRAP], v[WRAP_GAP], v[WRAP_SIDE], from + WRAP,
                                           !tied && litryn_publish_wrap_reaches(c), &stack, gap_at,
                                           &wrap));
    TRY(litryn_publish_wrap_row(c->model, &wrap, &g.wrap));
    if (path)
    {
        const litryn_quantity_length origin[2] = {zero, zero}; /* Its x and y place it. */
        TRY(litryn_publish_path_body(c, v[BODY], spelled, origin, &g.segments, &g.segment_count));
    }
    if (boolean)
    {
        /* Its own outline, in its own coordinates: x and y place it. */
        litryn_publishing_shape row = {.id = "",
                                       .use_id = "",
                                       .parent = SIZE_MAX,
                                       .use = SIZE_MAX,
                                       .combine = combine,
                                       .lengths = {zero, zero}};
        TRY(litryn_publish_declaration_origins(c, h, &row.whole, &row.declaration));
        TRY(litryn_publish_boolean_row(c, &row, v[BODY], spelled, &g.shape));
        c->report.origin = spelled;
    }
    if (litryn_publish_graphic_geometry(&g) != LITRYN_OK)
    {
        c->report.origin = spelled;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    TRY(stroke_ends(c, &g, path || outline != SIZE_MAX));
    TRY(litryn_publish_declaration_origins(c, h, &g.whole, &g.declaration));
    litryn_publish_area_apart(c, g.area, &g.area_sided, g.lengths);
    return litryn_vector_append(&c->model->graphics, &g, 1);
}

litryn_result litryn_publish_resource_identity(collector *c, litryn_authored_handle h,
                                               unsigned char digest[32])
{
    litryn_authored_node_info info;
    TRY(litryn_publish_kind(c, h, LITRYN_AUTHORED_STRING_LITERAL, &info));
    litryn_vector decoded;
    TRY(litryn_vector_init(&decoded, c->model->allocator, 1, 1));
    bool valid = false;
    size_t copied = 0;
    litryn_result status = litryn_authored_decode_string(
        c->model->source, c->model->id, c->authored, h, &c->budget, &decoded, &copied, &valid);
    status = status == LITRYN_OK && !valid ? malformed_value(c, h) : status;
    if (status == LITRYN_OK)
    {
        if (!valid || decoded.length != 64)
        {
            status = litryn_publish_refuse_at(c, LITRYN_PUBLISHING_UNSUPPORTED, h,
                                              LITRYN_PUBLISHING_HINT_PIN_FORM);
        }
        else
        {
            const unsigned char *bytes = decoded.data;
            for (size_t i = 0; i < 64; ++i)
            {
                const unsigned char ch = bytes[i];
                if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
                {
                    status = litryn_publish_refuse_at(c, LITRYN_PUBLISHING_UNSUPPORTED, h,
                                                      LITRYN_PUBLISHING_HINT_PIN_FORM);
                    break;
                }
                const unsigned digit = ch <= '9' ? (unsigned)(ch - '0') : (unsigned)(ch - 'a') + 10;
                if (i % 2 == 0)
                {
                    digest[i / 2] = (unsigned char)(digit << 4);
                }
                else
                {
                    digest[i / 2] |= (unsigned char)digit;
                }
            }
        }
    }
    litryn_vector_destroy(&decoded);
    return status;
}

static litryn_result dependency_refusal(collector *c, litryn_publishing_dependency_kind kind,
                                        const char *path)
{
    static const litryn_publishing_hint hints[] = {
        [LITRYN_PUBLISHING_DEPENDENCY_PATH] = LITRYN_PUBLISHING_HINT_LIBRARY_PATH,
        [LITRYN_PUBLISHING_DEPENDENCY_MISSING] = LITRYN_PUBLISHING_HINT_FILE_MISSING,
        [LITRYN_PUBLISHING_DEPENDENCY_PIN] = LITRYN_PUBLISHING_HINT_FILE_PIN,
        [LITRYN_PUBLISHING_DEPENDENCY_LIBRARY] = LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED};
    c->report.hint = hints[kind];
    c->report.dependency.kind = kind;
    TRY(held_copy(c->model, path, &c->report.dependency.path));
    return refuse(c, LITRYN_PUBLISHING_DEPENDENCY, c->report.hint);
}

static litryn_result qualified_id(collector *c, const char *library, const char *id,
                                  const char **out)
{
    const char *parts[] = {library, ".", id};
    return litryn_publish_held_join(c->model, parts, 3, out);
}

/* A library's string value held again in this graph's strings. */
static litryn_result merge_string(collector *c, const litryn_publishing_view *library,
                                  litryn_publishing_value *value)
{
    if (value->kind != LITRYN_PUBLISHING_VALUE_STRING)
    {
        return LITRYN_OK;
    }
    const char *text = library->strings + value->string;
    return litryn_publish_string_hold(c->model, text, strlen(text), &value->string);
}

/* A library's gradient, its stops held in this graph's lists. */
static litryn_result merge_gradient(collector *c, const litryn_publishing_view *library,
                                    litryn_gradient *g)
{
    return litryn_publish_held_gradient(&c->model->stop_lists, library->stops, g);
}

/* A library's line, its dash and gradient held in this graph's lists. */
static litryn_result merge_line(collector *c, const litryn_publishing_view *library,
                                litryn_line_value *l)
{
    return litryn_publish_held_line(&c->model->stop_lists, library->stops, l);
}

static litryn_result merge_value_lists(collector *c, const litryn_publishing_view *library,
                                       litryn_publishing_value *v)
{
    TRY(merge_line(c, library, &v->line));
    return merge_gradient(c, library, &v->gradient);
}

/* A library style's box paint (its fill, stroke and corner as the library read them where it
 * declared them, in its own names; style_box) as one of the document's frame paints, handle-free:
 * its stroke's edges a row of the document's, every origin and name empty, so an object it styles
 * plans its own option and no editor reaches the library's bytes.
 * *out is one more than the row, as a style's `paint_box`. */
static litryn_result merge_style_paint(collector *c, const litryn_publishing_view *library,
                                       const litryn_publishing_use *use, size_t from, size_t *out)
{
    *out = 0;
    if (!from)
    {
        return LITRYN_OK;
    }
    if (from > library->frame_paint_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library built here agrees with itself. */
    }
    const litryn_publishing_graphic *row = &library->frame_paints[from - 1];
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = {.id = "",
                                   .page_id = "",
                                   .page = SIZE_MAX,
                                   .sequence = SIZE_MAX,
                                   .shape = SIZE_MAX,
                                   .node = SIZE_MAX,
                                   .kind = LITRYN_PUBLISHING_RECTANGLE,
                                   .paints = row->paints,
                                   .lengths = {zero, zero, zero, zero, row->lengths[4]},
                                   .ink = row->ink,
                                   .stroke_ink = row->stroke_ink,
                                   .whole = use->whole,
                                   .declaration = use->declaration};
    /* Its parts' values, without their origins. */
    const litryn_publishing_part_view given = litryn_publishing_graphic_parts(library, row);
    litryn_publishing_parts parts = {.gradients = *given.gradients};
    parts.line.line = given.line->line;
    parts.corner.corner = given.corner->corner;
    memcpy(g.rgb, row->rgb, sizeof(g.rgb));
    memcpy(g.stroke_rgb, row->stroke_rgb, sizeof(g.stroke_rgb));
    TRY(merge_line(c, library, &parts.line.line));
    TRY(merge_gradient(c, library, &parts.gradients.fill));
    TRY(merge_gradient(c, library, &parts.gradients.stroke));
    if (row->edges)
    {
        if (row->edges > library->box_edge_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A library built here agrees with itself. */
        }
        litryn_publishing_stroke_edges edges = {.written =
                                                    library->box_edges[row->edges - 1].written};
        for (size_t k = 0; k < 4; ++k)
        {
            edges.edge[k].line = library->box_edges[row->edges - 1].edge[k].line;
            TRY(merge_line(c, library, &edges.edge[k].line));
        }
        TRY(litryn_vector_append(&c->model->box_edges, &edges, 1));
        g.edges = c->model->box_edges.length;
    }
    TRY(litryn_publish_part_rows(c->model, &parts, &g));
    TRY(litryn_vector_append(&c->model->frame_paints, &g, 1));
    *out = c->model->frame_paints.length;
    return LITRYN_OK;
}

/* A library style's other object properties (litryn_publish_style_object) as a row of the
 * document's, handle-free: every origin empty. *out is one more than the row, as a style's
 * `object`. */
static litryn_result merge_style_object(collector *c, const litryn_publishing_view *library,
                                        const litryn_publishing_use *use, size_t from, size_t *out)
{
    *out = 0;
    if (!from)
    {
        return LITRYN_OK;
    }
    if (from > library->style_object_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library built here agrees with itself. */
    }
    const litryn_publishing_style_object *row = &library->style_objects[from - 1];
    litryn_publishing_style_object o = {
        .set = row->set,
        .inset = row->inset,
        .gutter = row->gutter,
        .columns = row->columns,
        .overprint = row->overprint,
        .effect = {.clip = SIZE_MAX,
                   .mask = SIZE_MAX,
                   .has_opacity = row->effect.has_opacity,
                   .opacity = row->effect.opacity,
                   .blend = row->effect.blend,
                   .has_feather = row->effect.has_feather,
                   .feather = row->effect.feather,
                   .feather_units = row->effect.feather_units},
        .wrap = {.kind = row->wrap.kind, .side = row->wrap.side, .gap = row->wrap.gap},
        .elbow = row->elbow,
        .turn_at = row->turn_at,
        .label = row->label,
        .label_style = ""};
    if (row->label_style[0])
    {
        TRY(qualified_id(c, use->library, row->label_style, &o.label_style));
    }
    for (size_t k = 0; k < LITRYN_PUBLISHING_SHADES; ++k)
    {
        litryn_publishing_shade *shade = &o.effect.shade[k];
        *shade = row->effect.shade[k];
        shade->paint_at = shade->binding = shade->value = (litryn_authored_origin){0};
        memset(shade->parts, 0, sizeof(shade->parts));
        TRY(merge_gradient(c, library, &shade->gradient));
    }
    TRY(litryn_vector_append(&c->model->style_objects, &o, 1));
    *out = c->model->style_objects.length;
    return LITRYN_OK;
}

/* A library's outline, `house.lens`: one row of the document's holding the geometry the library
 * resolved, its segments copied, of the library row's kind (so a stroke's alignment reads it as the
 * library's own), with nothing left to resolve. Its operands and the outlines it names stay the
 * library's. */
static litryn_result merge_outline(collector *c, const litryn_publishing_view *declared,
                                   const litryn_publishing_use *use,
                                   const litryn_publishing_value *v, size_t *out)
{
    if (v->shape >= declared->shape_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library built here agrees with itself. */
    }
    const litryn_publishing_shape *from = &declared->shapes[v->shape];
    if (from->segments > declared->path_segment_count ||
        from->segment_count > declared->path_segment_count - from->segments)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A library built here agrees with itself. */
    }
    litryn_publishing *m = c->model;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, from->segment_count));
    litryn_publishing_shape row = {.id = "",
                                   .use_id = "",
                                   .kind = from->kind,
                                   .combine = from->combine,
                                   .use = SIZE_MAX,
                                   .parent = SIZE_MAX,
                                   .written = m->path_segments.length,
                                   .written_count = from->segment_count,
                                   .corner = from->corner,
                                   .whole = use->whole,
                                   .declaration = use->declaration,
                                   .imported = true};
    memcpy(row.lengths, from->lengths, sizeof(row.lengths));
    TRY(qualified_id(c, use->library, v->id, &row.id));
    TRY(litryn_vector_append(&m->path_segments, declared->path_segments + from->segments,
                             from->segment_count));
    *out = m->shapes.length;
    return litryn_vector_append(&m->shapes, &row, 1);
}

/* Brings a resolved library's declarations in under its qualifier. Handle-free: values stay
 * in the module, and every origin of a merged declaration is the \use that named it. A value is
 * copied whole, read as the library resolved it in its own names: a colour, a line, a gradient, a
 * string, a record, whose fields the library resolved as values of their own (`card.width`,
 * merged as `house.card.width`), and an outline, its geometry copied (merge_outline). A list is as
 * written in the library's bytes, which no reader here reaches. */
static litryn_result merge_library(collector *c, const litryn_publishing_use *use)
{
    const litryn_library_view library = litryn_library_module_view(use->module);
    litryn_publishing_view declared;
    TRY(litryn_publishing_get(library.graph, &declared));
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS,
                           declared.style_count + declared.value_count + declared.spot_count));
    /* Its spot inks are the document's (LANGUAGE §5), before any the document's own records name:
     * another fallback for one an earlier library has is refused at the \use. */
    for (size_t i = 0; i < declared.spot_count; ++i)
    {
        bool disputed = false;
        TRY(litryn_publish_spot_add(c->model, &declared.spots[i], &disputed));
        if (disputed)
        {
            return hinted(c, use->declaration, LITRYN_PUBLISHING_HINT_LIBRARY_SPOT);
        }
    }
    /* A family name is the same name wherever it is declared. */
    for (size_t i = 0; i < declared.font_count; ++i)
    {
        litryn_publishing_font font = declared.fonts[i];
        TRY(held_name(c->model, font.family, font.family_length, &font.family));
        TRY(held_copy(c->model, font.path, &font.path));
        font.whole = use->whole;
        font.declaration = use->declaration;
        unsigned char pin[32];
        memcpy(pin, font.digest, sizeof(pin));
        font.stand_in = LITRYN_PUBLISHING_HINT_NONE;
        TRY(litryn_publish_font_file(c, &font, pin, use->declaration));
        TRY(litryn_publish_font_row_add(c, &font));
    }
    for (size_t i = 0; i < declared.value_count; ++i)
    {
        litryn_publishing_value value = declared.values[i];
        if (value.kind == LITRYN_PUBLISHING_VALUE_OUTLINE)
        {
            TRY(merge_outline(c, &declared, use, &declared.values[i], &value.shape));
        }
        value.expression = litryn_authored_handle_null();
        value.spelled = (litryn_authored_origin){0};
        value.text[0] = 0;
        value.whole = use->whole;
        value.declaration = use->declaration;
        value.state = VALUE_RESOLVED;
        TRY(merge_value_lists(c, &declared, &value));
        TRY(qualified_id(c, use->library, declared.values[i].id, &value.id));
        TRY(merge_string(c, &declared, &value));
        TRY(litryn_vector_append(&c->model->values, &value, 1));
    }
    for (size_t i = 0; i < declared.style_count; ++i)
    {
        litryn_publishing_style s = {.id = "",
                                     .base_id = "",
                                     .for_kind = "",
                                     .mark_style = "",
                                     .label_style = "",
                                     .base = SIZE_MAX,
                                     .library = &library.styles[i],
                                     .call = litryn_authored_handle_null(),
                                     .properties = litryn_authored_handle_null(),
                                     .composition = litryn_authored_handle_null(),
                                     .paragraph = declared.styles[i].paragraph,
                                     .property_specified = declared.styles[i].property_specified,
                                     .whole = use->whole,
                                     .declaration = use->declaration};
        /* Its tab stops, a list of the library's, become this graph's. */
        TRY(litryn_tab_table_translate(&c->model->tab_lists,
                                       litryn_publishing_tab_lists(library.graph),
                                       s.paragraph.tab_stops, &s.paragraph.tab_stops));
        TRY(qualified_id(c, use->library, declared.styles[i].id, &s.id));
        if (s.paragraph.drop_cap_style)
        {
            TRY(qualified_id(c, use->library, declared.styles[i].paragraph.drop_cap_style,
                             &s.paragraph.drop_cap_style));
        }
        if (s.paragraph.first_line_style)
        {
            TRY(qualified_id(c, use->library, declared.styles[i].paragraph.first_line_style,
                             &s.paragraph.first_line_style));
        }
        /* Its counter properties (LANGUAGE §8): `numbering:` as the library read it, and a
         * note's `mark-style:`, one of the library's styles. */
        s.numbering = declared.styles[i].numbering;
        TRY(held_name(c->model, s.numbering.format, s.numbering.length, &s.numbering.format));
        if (declared.styles[i].mark_style[0])
        {
            TRY(qualified_id(c, use->library, declared.styles[i].mark_style, &s.mark_style));
        }
        if (declared.styles[i].label_style[0])
        {
            TRY(qualified_id(c, use->library, declared.styles[i].label_style, &s.label_style));
        }
        if (declared.styles[i].label_separator)
        {
            TRY(held_copy(c->model, declared.styles[i].label_separator, &s.label_separator));
        }
        /* A library's `for:` styles style the document's elements, below its own. */
        memcpy(s.for_command, declared.styles[i].for_command, sizeof(s.for_command));
        TRY(held_copy(c->model, declared.styles[i].for_kind, &s.for_kind));
        s.for_level = declared.styles[i].for_level;
        s.specificity = declared.styles[i].specificity;
        if (declared.styles[i].base_id[0])
        {
            TRY(qualified_id(c, use->library, declared.styles[i].base_id, &s.base_id));
        }
        /* Its fill, stroke and corner, which an object it styles takes
         * (litryn_publish_object_style). */
        TRY(merge_style_paint(c, &declared, use, declared.styles[i].paint_box, &s.paint_box));
        TRY(merge_style_object(c, &declared, use, declared.styles[i].object, &s.object));
        TRY(litryn_vector_append(&c->model->styles, &s, 1));
    }
    return LITRYN_OK;
}

/* Each used library's record fields, after every value of the document (the view's fields): copied
 * as the library resolved them, under its qualifier, each reading its merged record. */
litryn_result litryn_publish_merge_library_fields(collector *c)
{
    const litryn_publishing_use *uses = c->model->uses.data;
    for (size_t u = 0; u < c->model->uses.length; ++u)
    {
        const litryn_library_view library = litryn_library_module_view(uses[u].module);
        litryn_publishing_view declared;
        TRY(litryn_publishing_get(library.graph, &declared));
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, declared.field_count));
        for (size_t i = 0; i < declared.field_count; ++i)
        {
            if (!declared.fields[i].id[0] || declared.fields[i].record == SIZE_MAX)
            {
                /* A field no value reads as (litryn_publish_record_fields), or a value one of its
                 * artworks' inputs is bound to (hidden_value), which its artwork reads where it
                 * stands. */
                continue;
            }
            litryn_publishing_value value = declared.fields[i];
            value.expression = litryn_authored_handle_null();
            value.whole = uses[u].whole;
            value.declaration = uses[u].declaration;
            TRY(merge_value_lists(c, &declared, &value));
            TRY(merge_string(c, &declared, &value));
            TRY(qualified_id(c, uses[u].library, declared.fields[i].id, &value.id));
            const char *record = "";
            TRY(qualified_id(c, uses[u].library, declared.values[value.record].id, &record));
            value.record = find(&c->model->values, record);
            if (value.record == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Merged with the library's values. */
            }
            TRY(litryn_vector_append(&c->model->values, &value, 1));
            ++c->model->field_count;
        }
    }
    return LITRYN_OK;
}

/* What is wrong in the library at `path`, told at its \\use `at`, for which it stands without it;
 * the \\use of a file that is no library is left out. */
static litryn_result library_problem(collector *c, const litryn_library_view *library,
                                     const char *path, litryn_authored_origin at)
{
    const litryn_library_problem *const found = &library->problem;
    const litryn_publishing_dependency wrong = {.kind = LITRYN_PUBLISHING_DEPENDENCY_LIBRARY,
                                                .path = path,
                                                .start = found->start,
                                                .length = found->length,
                                                .line = found->line,
                                                .column = found->column,
                                                .message = found->message};
    if (!library->graph)
    {
        c->report.dependency = wrong;
        return dependency_refusal(c, LITRYN_PUBLISHING_DEPENDENCY_LIBRARY, path);
    }
    litryn_publishing_problem problem = {.outcome = LITRYN_PUBLISHING_DEPENDENCY,
                                         .hint = LITRYN_PUBLISHING_HINT_LIBRARY_REFUSED,
                                         .origin = at,
                                         .left_out = at};
    litryn_held_text *names = NULL;
    TRY(litryn_held_names_text(&c->model->names, &names));
    TRY(litryn_publish_about(names, &wrong, &problem.about));
    return litryn_publish_stands(c, &problem);
}

litryn_result litryn_publish_use_declaration(collector *c, litryn_authored_handle h)
{
    const char *const names[] = {"*library", "file", "sha256"};
    litryn_authored_handle v[3];
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    const litryn_authored_origin located = c->report.origin;
    TRY(litryn_publish_fields(c, h, names, 3, 2, v));
    litryn_publishing_use use = {.library = "", .path = "", .artworks = UINT32_MAX};
    TRY(litryn_publish_symbol(c, v[0], &use.library));
    {
        litryn_authored_node_info info;
        TRY(litryn_publish_kind(c, v[1], LITRYN_AUTHORED_STRING_LITERAL, &info));
        litryn_vector decoded;
        TRY(litryn_vector_init(&decoded, c->model->allocator, 1, 1));
        bool valid = false;
        size_t copied = 0;
        litryn_result status =
            litryn_authored_decode_string(c->model->source, c->model->id, c->authored, v[1],
                                          &c->budget, &decoded, &copied, &valid);
        const bool admitted =
            status == LITRYN_OK && valid && litryn_library_path_valid(decoded.data, decoded.length);
        if (admitted)
        {
            status = held_name(c->model, decoded.data, decoded.length, &use.path);
        }
        else if (status == LITRYN_OK && !valid)
        {
            status = malformed_value(c, v[1]);
        }
        if (status == LITRYN_OK && !admitted)
        {
            c->report.origin = located;
            status = dependency_refusal(c, LITRYN_PUBLISHING_DEPENDENCY_PATH, "");
        }
        litryn_vector_destroy(&decoded);
        TRY(status);
    }
    unsigned char pin[32] = {0};
    if (litryn_authored_handle_is_valid(v[2]))
    {
        use.pinned = true;
        TRY(litryn_publish_resource_identity(c, v[2], pin));
    }
    const litryn_publishing_use *uses = c->model->uses.data;
    for (size_t i = 0; i < c->model->uses.length; ++i)
    {
        if (!strcmp(uses[i].library, use.library) && !strcmp(uses[i].path, use.path) &&
            uses[i].pinned == use.pinned &&
            (!use.pinned || !memcmp(uses[i].digest, pin, sizeof(pin))))
        {
            return LITRYN_OK; /* Identical \use declarations are one (LANGUAGE §12 "Names"). */
        }
        if (!strcmp(uses[i].library, use.library) || !strcmp(uses[i].path, use.path))
        {
            c->report.origin = located;
            return refuse(c, LITRYN_PUBLISHING_DUPLICATE, LITRYN_PUBLISHING_HINT_USE_TWICE);
        }
    }
    TRY(litryn_publish_declaration_origins(c, h, &use.whole, &use.declaration));
    c->report.origin = located;
    litryn_library_module *module = litryn_library_bank_find(c->model->libraries, use.path);
    if (!module)
    {
        return dependency_refusal(c, LITRYN_PUBLISHING_DEPENDENCY_MISSING, use.path);
    }
    const litryn_library_view library = litryn_library_module_view(module);
    if (use.pinned && memcmp(pin, library.digest, sizeof(pin)))
    {
        return dependency_refusal(c, LITRYN_PUBLISHING_DEPENDENCY_PIN, use.path);
    }
    TRY(library.problem.outcome == LITRYN_LIBRARY_VALID
            ? LITRYN_OK
            : library_problem(c, &library, use.path, located));
    memcpy(use.digest, library.digest, sizeof(use.digest));
    use.module = module;
    TRY(litryn_vector_append(&c->model->uses, &use, 1));
    litryn_library_module_retain(module);
    return merge_library(c, &use);
}

/* A group's clip value other than `bounds` (LANGUAGE §5): a geometry call, an outline in the
 * group's coordinates after fitting, or a declared outline's name, resolved with the other
 * references. A record is no geometry. */
litryn_result litryn_publish_clip_value(collector *c, litryn_authored_handle h, size_t *row,
                                        const char **id)
{
    litryn_authored_node_info info;
    TRY(node(c, h, &info));
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return litryn_publish_outline_row(c, h, SIZE_MAX, NULL, row);
    }
    if (info.kind != LITRYN_AUTHORED_SYMBOL)
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, h, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_FORM);
    }
    return litryn_publish_qualified_symbol(c, h,
                                           id); /* A library's outline by its qualified name. */
}

/* An image's `pdf-page:` (a whole number from 1) and `pdf-box:` (LANGUAGE §5), refused at the
 * option written wrongly; 0 and crop when not written. Whether the file is a PDF is its row's:
 * *spelled is the first one written, where a file that is none refuses them. */
static litryn_result pdf_options(collector *c, litryn_authored_handle h,
                                 litryn_authored_handle page, litryn_authored_handle box,
                                 unsigned *page_out, unsigned *box_out,
                                 litryn_authored_origin *spelled)
{
    *page_out = 0;
    *box_out = LITRYN_PDF_CROP;
    if (litryn_authored_handle_is_valid(page))
    {
        litryn_authored_origin binding;
        litryn_authored_origin written;
        TRY(litryn_publish_field_binding(c, h, "pdf-page", &written, &binding));
        *spelled = binding;
        litryn_quantity q = {0};
        TRY(litryn_publish_quantity(c, page, &q));
        if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
            q.as.scalar.denominator != 1 || !q.as.scalar.numerator ||
            q.as.scalar.numerator > UINT32_MAX)
        {
            return hinted(c, binding, LITRYN_PUBLISHING_HINT_PDF_OPTION);
        }
        *page_out = (unsigned)q.as.scalar.numerator;
    }
    if (litryn_authored_handle_is_valid(box))
    {
        static const char *const boxes[5] = {"crop", "art", "trim", "bleed", "media"};
        litryn_authored_origin binding;
        litryn_authored_origin written;
        TRY(litryn_publish_field_binding(c, h, "pdf-box", &written, &binding));
        *spelled = litryn_authored_handle_is_valid(page) ? *spelled : binding;
        litryn_authored_node_info info;
        TRY(node(c, box, &info));
        const char *spelling = "";
        if (info.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, box, &spelling));
        }
        unsigned k = 0;
        while (k < 5 && strcmp(spelling, boxes[k]))
        {
            ++k;
        }
        if (k == 5)
        {
            return hinted(c, binding, LITRYN_PUBLISHING_HINT_PDF_OPTION);
        }
        *box_out = k;
    }
    return LITRYN_OK;
}

/* Whether an image's `width` in text is a share of the text's measure, a percentage above 0 and at
 * most 100%: it is drawn at its natural size here and scaled where it is placed. */
static litryn_result column_share(collector *c, litryn_authored_handle h, bool *share)
{
    litryn_quantity q = {0};
    TRY(litryn_publish_relative_quantity(c, h, &q));
    *share = q.kind == LITRYN_QUANTITY_RATIO && !q.as.ratio.negative && q.as.ratio.numerator &&
             q.as.ratio.numerator <= q.as.ratio.denominator;
    return LITRYN_OK;
}

litryn_result litryn_publish_image(collector *c, litryn_authored_handle h, size_t *style)
{
    /* An image's subject is its file, so its name is the option `id:`. */
    const char *const *names = image_options;
    litryn_authored_handle v[18];
    const bool in_picture = c->drawn_picture && c->tree_depth == 0;
    const bool page = !in_picture && on_page(c);
    /* In a group drawn whole in text its `alt` is that picture's, which typography reads. */
    TRY(litryn_publish_fields(c, h, names,
                              in_picture                 ? 18
                              : page || c->drawn_picture ? 15
                                                         : 14,
                              0, v));
    if (in_picture)
    {
        v[1] = v[2] = litryn_authored_handle_null();
    }
    if (!litryn_authored_handle_is_valid(v[0]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, h, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_IMAGE_FILE);
    }
    /* Its object style gives it its wrap (a leaf takes no effect, LANGUAGE §5). */
    litryn_u64 styled = 0;
    size_t objects[13];
    litryn_publish_object_stack stack;
    TRY(litryn_publish_object_style(c, h, "image", names, 13, 12, v, &styled, NULL, objects,
                                    &stack));
    *style = stack.own;
    TRY(litryn_publish_leaf_effect(c, h));
    litryn_publishing_image g = {.page_id = "",
                                 .id = "",
                                 .page = SIZE_MAX,
                                 .sequence = SIZE_MAX,
                                 .node = c->model->nodes.length,
                                 .occurrence = c->tree_number};
    g.page_id = c->tree_page;
    TRY(litryn_publish_object_name(c, v[13], &g.id));
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    const litryn_authored_origin reported = c->report.origin;
    unsigned pdf_page;
    unsigned pdf_box;
    litryn_authored_origin pdf_spelled = {0};
    TRY(pdf_options(c, h, v[7], v[8], &pdf_page, &pdf_box, &pdf_spelled));
    TRY(litryn_publish_image_file(c, v[0], v[6], spelled, pdf_page, pdf_box, g.digest,
                                  &g.resource));
    if ((litryn_authored_handle_is_valid(v[7]) || litryn_authored_handle_is_valid(v[8])) &&
        !((const litryn_publishing_resource *)c->model->resources.data)[g.resource].pdf_page)
    {
        /* A page and a box are a PDF's: on a PNG, JPEG or TIFF they are refused where written. */
        return hinted(c, pdf_spelled, LITRYN_PUBLISHING_HINT_PDF_OPTION);
    }
    c->report.origin = reported;
    TRY(litryn_publish_whole(c, v[0], &g.file));
    g.pinned = litryn_authored_handle_is_valid(v[6]);
    TRY(litryn_publish_field_binding(c, h, "sha256", &g.pin, &g.pin_binding));
    if (page && litryn_authored_handle_is_valid(v[14]))
    {
        litryn_authored_node_info info;
        TRY(litryn_publish_kind(c, v[14], LITRYN_AUTHORED_STRING_LITERAL, &info));
        TRY(litryn_publish_field_binding(c, h, "alt", &g.alt_value, &g.alt_binding));
        litryn_vector text = {0};
        TRY(litryn_vector_init(&text, c->model->allocator, 1, 1));
        size_t copied = 0;
        bool valid = false;
        litryn_result r = litryn_authored_decode_string(c->model->source, c->model->id, c->authored,
                                                        v[14], &c->budget, &text, &copied, &valid);
        /* The graph and the image record store a zero-terminated string. Never
         * publish a different description by stopping at an embedded zero. */
        if (r == LITRYN_OK && valid && text.length && memchr(text.data, 0, text.length))
        {
            valid = false;
        }
        if (r == LITRYN_OK && valid)
        {
            r = litryn_publish_string_hold(c->model, text.data, text.length, &g.alt);
        }
        litryn_vector_destroy(&text);
        TRY(r);
        if (!valid)
        {
            TRY(malformed_value(c, v[14]));
            return hinted(c, g.alt_value, LITRYN_PUBLISHING_HINT_IMAGE_ALT);
        }
    }
    static const char *const placed[] = {"x", "y", "width", "height"};
    for (size_t i = 0; i < 4; ++i)
    {
        if (i < 2)
        {
            /* Unstated, x and y are 0 (LANGUAGE §12). */
            g.lengths[i] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        }
        if (!litryn_authored_handle_is_valid(v[1 + i]))
        {
            continue;
        }
        bool share = false;
        TRY(i == 2 && in_picture ? column_share(c, v[1 + i], &share) : LITRYN_OK);
        if (share)
        {
            continue;
        }
        if (i >= 2)
        {
            TRY(litryn_publish_length(c, v[1 + i], &g.lengths[i]));
            if (!g.lengths[i].absolute.numerator)
            {
                return inadmissible(c);
            }
            g.specified |=
                i == 2 ? LITRYN_PUBLISHING_IMAGE_WIDTH_SET : LITRYN_PUBLISHING_IMAGE_HEIGHT_SET;
        }
        else
        {
            TRY(litryn_publish_signed_length(c, v[1 + i], &g.lengths[i]));
        }
        TRY(litryn_publish_field_binding(c, h, placed[i], &g.origins[i], &g.bindings[i]));
    }
    if (g.specified == (LITRYN_PUBLISHING_IMAGE_WIDTH_SET | LITRYN_PUBLISHING_IMAGE_HEIGHT_SET))
    {
        /* One length scales it; a box to fit it to is a group's (LANGUAGE §5). Refused at the
         * one written second. */
        const bool height_last = g.bindings[3].start > g.bindings[2].start;
        return hinted(c, g.bindings[height_last ? 3 : 2], LITRYN_PUBLISHING_HINT_PICTURE_SCALE);
    }
    TRY(litryn_publish_styled_wrap_options(c, h, v[9], v[10], v[11], objects + 9,
                                           litryn_publish_wrap_reaches(c), &stack, 10, &g.wrap));
    c->report.origin = spelled;
    TRY(litryn_publish_declaration_origins(c, h, &g.whole, &g.declaration));
    return litryn_vector_append(&c->model->images, &g, 1);
}

/* The exact bytes of one `name: value` value of a declaration, for rename; "*name" is the
 * subject, written first without its name. */
litryn_result litryn_publish_field_origin(collector *c, litryn_authored_handle h, const char *field,
                                          litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info binding;
        TRY(node(c, e.target, &binding));
        if (field[0] == '*')
        {
            if (i == 0 && binding.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT &&
                binding.entry_count == 1)
            {
                litryn_authored_entry inner;
                TRY(litryn_authored_result_entry(c->authored, e.target, 0, &inner));
                return litryn_publish_whole(c, inner.target, out);
            }
            break;
        }
        if (binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue; /* A subject is no binding. */
        }
        const char *spelling = "";
        TRY(litryn_publish_name(c, e.target, &spelling));
        if (!strcmp(spelling, field))
        {
            litryn_authored_handle value;
            TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &value));
            return litryn_publish_whole(c, value, out);
        }
    }
    *out = (litryn_authored_origin){0};
    return LITRYN_OK;
}

/* An option's value by name, or null; the call's other options were read by its reader. */
litryn_result litryn_publish_field_value(collector *c, litryn_authored_handle h, const char *field,
                                         litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info binding;
        TRY(node(c, e.target, &binding));
        if (binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *spelling = "";
        TRY(litryn_publish_name(c, e.target, &spelling));
        if (!strcmp(spelling, field))
        {
            return litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, out);
        }
    }
    return LITRYN_OK;
}

/* A node's document layer (LANGUAGE §7): its own `layer:`, which only a top-level child of a
 * page or artwork takes, naming a declared layer; a nested node is in its parent's. */
litryn_result litryn_publish_node_layer(collector *c, litryn_authored_handle h, unsigned *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    *out =
        c->tree_parent == SIZE_MAX ? LITRYN_PUBLISHING_LAYER_DEFAULT : nodes[c->tree_parent].layer;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || (c->drawn_text && c->tree_depth == 0))
    {
        return LITRYN_OK; /* In text, an object's `layer:` is refused where typography reads it. */
    }
    if (c->tree_parent != SIZE_MAX && litryn_authored_handle_equal(nodes[c->tree_parent].call, h))
    {
        return LITRYN_OK; /* A line's label, written in the line's own call. */
    }
    litryn_authored_handle value;
    TRY(litryn_publish_field_value(c, h, "layer", &value));
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, value, &spelled));
    const char *named = "";
    litryn_authored_node_info v;
    TRY(node(c, value, &v));
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, value, &named));
    }
    const size_t k = litryn_publish_document_layer(m, named);
    if (k == m->document_layers.length || c->tree_parent != SIZE_MAX)
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_LAYERS);
    }
    *out = (unsigned)k;
    return LITRYN_OK;
}
