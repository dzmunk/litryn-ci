/* The page tree: effects, groups, uses and visuals, generated rows, decorations and lookups by
 * id. */
#include "color_value.h"
#include "command_value.h"
#include "library.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include "publishing_internal.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const litryn_publishing_wrap no_wrap;

const litryn_publishing_effect *litryn_publish_effect_of(const litryn_publishing *m,
                                                         const litryn_publishing_node *n)
{
    return n->effect ? (const litryn_publishing_effect *)m->effects.data + n->effect - 1
                     : &neutral_effect;
}

static const litryn_publishing_wrap *wrap_row(const litryn_publishing_wrap *rows, size_t count,
                                              size_t row)
{
    return row && row <= count ? rows + row - 1 : &no_wrap;
}

const litryn_publishing_wrap *litryn_publish_wrap_of(const litryn_publishing *m,
                                                     const litryn_publishing_node *n)
{
    if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE && n->object < m->images.length)
    {
        return &((const litryn_publishing_image *)m->images.data)[n->object].wrap;
    }
    const bool shape = n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && n->object < m->graphics.length;
    return wrap_row(m->wraps.data, m->wraps.length,
                    shape ? ((const litryn_publishing_graphic *)m->graphics.data)[n->object].wrap
                          : n->wrap);
}

const litryn_publishing_effect *litryn_publishing_node_effect(const litryn_publishing_view *v,
                                                              const litryn_publishing_node *n)
{
    return n->effect && n->effect <= v->effect_count ? v->effects + n->effect - 1 : &neutral_effect;
}

const litryn_quantity_rational *
litryn_publishing_node_scale(const litryn_publishing_placement *placements,
                             const litryn_publishing_node *n, const litryn_publishing_effect *e)
{
    const litryn_publishing_placement *use =
        n->kind == LITRYN_PUBLISHING_NODE_INSTANCE ? placements + n->object : NULL;
    return use && use->scaled ? use->scale : e->scale;
}

unsigned litryn_publishing_node_layer(const litryn_publishing_view *v,
                                      const litryn_publishing_node *n)
{
    const litryn_publishing_placement *use =
        n->kind == LITRYN_PUBLISHING_NODE_INSTANCE ? v->placements + n->object : NULL;
    return use && use->layer_count ? v->placement_layers[use->first_layer] : n->layer;
}

const litryn_publishing_wrap *litryn_publishing_node_wrap(const litryn_publishing_view *v,
                                                          const litryn_publishing_node *n)
{
    if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE && n->object < v->image_count)
    {
        return &v->images[n->object].wrap;
    }
    const bool shape = n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && n->object < v->graphic_count;
    return wrap_row(v->wraps, v->wrap_count, shape ? v->graphics[n->object].wrap : n->wrap);
}

const litryn_publishing_wrap *litryn_publishing_shape_wrap(const litryn_publishing_view *v,
                                                           const litryn_publishing_graphic *g)
{
    return wrap_row(v->wraps, v->wrap_count, g->wrap);
}

litryn_result litryn_publishing_graphic_segments(const litryn_publishing_view *v,
                                                 const litryn_publishing_graphic *g, bool *along,
                                                 size_t *first, size_t *count)
{
    const bool own = g->kind == LITRYN_PUBLISHING_PATH || g->segment_count;
    *along = own || g->shape != SIZE_MAX;
    if (!own && *along && g->shape >= v->shape_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_shape *shape = own || !*along ? NULL : &v->shapes[g->shape];
    *first = shape ? shape->segments : g->segments;
    *count = shape ? shape->segment_count : g->segment_count;
    return LITRYN_OK;
}

litryn_publishing_part_view litryn_publishing_graphic_parts(const litryn_publishing_view *v,
                                                            const litryn_publishing_graphic *g)
{
    return (litryn_publishing_part_view){
        .gradients = g->gradients && g->gradients <= v->gradient_count
                         ? v->gradients + g->gradients - 1
                         : &no_gradients,
        .line = g->line_part && g->line_part <= v->line_part_count
                    ? v->line_parts + g->line_part - 1
                    : &no_line_part,
        .corner = g->corner_part && g->corner_part <= v->corner_part_count
                      ? v->corner_parts + g->corner_part - 1
                      : &no_corner_part};
}

/* A text wrap's row: a new one when anything was written, else zero (none). */
litryn_result litryn_publish_wrap_row(litryn_publishing *m, const litryn_publishing_wrap *w,
                                      size_t *row)
{
    *row = 0;
    if (litryn_publishing_wrap_same(w, &no_wrap))
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&m->wraps, w, 1));
    *row = m->wraps.length;
    return LITRYN_OK;
}

/* Node `at`'s own effect, to change: NULL while it shares the neutral one, which a writer leaves
 * as it is only when it writes what that holds. */
litryn_publishing_effect *litryn_publish_effect_mut(litryn_publishing *m, size_t at)
{
    const size_t row = ((const litryn_publishing_node *)m->nodes.data)[at].effect;
    return row ? (litryn_publishing_effect *)m->effects.data + row - 1 : NULL;
}

/* Node `at`'s own effect, which a writer after collection needs: every node that can be changed
 * then (an arranged child, a node with a transform, fit, mask, clip, area or shade) got its row
 * when its options were read, so rows never move once the tree is built. */
litryn_result litryn_publish_effect_own(litryn_publishing *m, size_t at,
                                        litryn_publishing_effect **out)
{
    *out = litryn_publish_effect_mut(m, at);
    return *out ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Node `at`'s effect as its options give it, before its map is derived: a row of its own unless
 * it is exactly the unset one. */
static litryn_result effect_store(litryn_publishing *m, size_t at,
                                  const litryn_publishing_effect *e)
{
    litryn_publishing_node *n = (litryn_publishing_node *)m->nodes.data + at;
    /* Compared whole, its names as the unset ones' when it names nothing. Padding never written
     * can only make an unset effect differ, and then it keeps a row holding what the neutral
     * effect does wherever it is read: its map is derived to the identity, and its content-align
     * and gap are read only where it fits or arranges, which an unset one does not. Output, the
     * reply, reuse and the counted work read its values, never whether it has a row. */
    litryn_publishing_effect bare = *e;
    bare.clip_id = bare.clip_id[0] ? bare.clip_id : unset_effect.clip_id;
    bare.mask_id = bare.mask_id[0] ? bare.mask_id : unset_effect.mask_id;
    /* NOLINTBEGIN(bugprone-suspicious-memory-comparison): see above. */
    const bool unset = !n->effect && (!memcmp(&bare, &unset_effect, sizeof(bare)) ||
                                      !memcmp(&bare, &unset_group_effect, sizeof(bare)));
    /* NOLINTEND(bugprone-suspicious-memory-comparison) */
    if (unset)
    {
        return LITRYN_OK;
    }
    if (!n->effect)
    {
        TRY(litryn_vector_append(&m->effects, e, 1));
        n->effect = m->effects.length;
        return LITRYN_OK;
    }
    ((litryn_publishing_effect *)m->effects.data)[n->effect - 1] = *e;
    return LITRYN_OK;
}

/* Node `at`'s text wrap: a row of its own when anything was written. */
litryn_result litryn_publish_wrap_store(litryn_publishing *m, size_t at,
                                        const litryn_publishing_wrap *w)
{
    litryn_publishing_node *n = (litryn_publishing_node *)m->nodes.data + at;
    if (!n->wrap && litryn_publishing_wrap_same(w, &no_wrap))
    {
        return LITRYN_OK;
    }
    if (!n->wrap)
    {
        TRY(litryn_vector_append(&m->wraps, w, 1));
        n->wrap = m->wraps.length;
        return LITRYN_OK;
    }
    ((litryn_publishing_wrap *)m->wraps.data)[n->wrap - 1] = *w;
    return LITRYN_OK;
}

/* One leaf or group row of the body being collected, appended before its children. It is named
 * `id`, written as option `named` of its call, "*id" where a name is its subject. */
static litryn_result tree_node(collector *c, litryn_authored_handle h,
                               litryn_publishing_node_kind node_kind, size_t object, const char *id,
                               const char *named, size_t *out)
{
    litryn_publishing *m = c->model;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    litryn_publishing_node row = {.id = "",
                                  .kind = node_kind,
                                  .owner = c->tree_owner,
                                  .parent = c->tree_parent,
                                  .depth = c->tree_depth,
                                  .object = object,
                                  .call = h,
                                  .leaves = object != SIZE_MAX,
                                  .on = LITRYN_PUBLISHING_PAGES_ALL,
                                  .world = litryn_affine_identity(),
                                  .content = litryn_affine_identity()};
    row.end = m->nodes.length + 1;
    TRY(held_copy(m, id, &row.id));
    TRY(litryn_publish_node_layer(c, h, &row.layer));
    TRY(litryn_publish_declaration_origins(c, h, &row.whole, &row.declaration));
    if (id[0])
    {
        TRY(litryn_publish_field_origin(c, h, named, &row.id_origin));
    }
    /* A child of an arranging group is moved by it (group_arrange): its own effect from the
     * start. */
    if (row.parent != SIZE_MAX &&
        litryn_publish_effect_of(m, (const litryn_publishing_node *)m->nodes.data + row.parent)
            ->arrange)
    {
        TRY(litryn_vector_append(&m->effects, &unset_effect, 1));
        row.effect = m->effects.length;
    }
    *out = m->nodes.length;
    return litryn_vector_append(&m->nodes, &row, 1);
}

/* Only the style named by this call, never one selected through a for: rule. */
static litryn_result tree_own_style(collector *c, litryn_authored_handle h, size_t at, size_t style)
{
    if (style != SIZE_MAX)
    {
        litryn_publishing_node *row = (litryn_publishing_node *)c->model->nodes.data + at;
        row->own_style = style + 1;
        TRY(litryn_publish_field_binding(c, h, "style", &row->style_value, &row->style_binding));
    }
    return LITRYN_OK;
}

static litryn_result tree_children(collector *c, litryn_authored_handle body);

/* A group's shadow and glow defaults (LANGUAGE §5), for `LITRYN_PUBLISHING_SHADOW` or `_GLOW`.
 */
static litryn_publishing_shade litryn_publishing_shade_default(unsigned which)
{
    /* shadow (paint: black, offset: (x: 1mm, y: 1mm), blur: 1mm, opacity: 75%), glow (paint:
     * white, blur: 2mm, opacity: 75%): millimetres are 5/127 inch. */
    const bool glow = which == LITRYN_PUBLISHING_GLOW;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length mm = {.absolute = {5, 127, false}, .em = {0, 1, false}};
    litryn_publishing_shade d = {
        .offset = {glow ? zero : mm, glow ? zero : mm}, .blur = mm, .opacity = {3, 4, false}};
    /* The built-in black's and white's inks, as `paint: black` and `paint: white` give them. */
    d.ink = (litryn_ink){
        .space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLACK, .value = {0, 0, 0, LITRYN_INK_ONE}};
    if (glow)
    {
        d.blur.absolute.numerator = 10;
        d.rgb[0] = d.rgb[1] = d.rgb[2] = 255;
        d.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .flags = LITRYN_INK_BLANK};
    }
    return d;
}

bool litryn_publishing_effect_shaded(const litryn_publishing_effect *e)
{
    return e->shade[LITRYN_PUBLISHING_SHADOW].present || e->shade[LITRYN_PUBLISHING_GLOW].present ||
           e->has_feather;
}

bool litryn_publishing_effect_is_translation(const litryn_publishing_effect *e)
{
    /* A box alone changes nothing; fitting scales the children. */
    return !e->has_rotate && !e->has_scale && !e->has_skew && !e->has_matrix &&
           e->fit == LITRYN_PUBLISHING_FIT_NONE && e->clip == SIZE_MAX && !e->clip_id[0] &&
           e->mask == SIZE_MAX && !e->mask_id[0] && !e->has_opacity &&
           e->blend == LITRYN_PUBLISHING_BLEND_NORMAL && !litryn_publishing_effect_shaded(e);
}

/* A blend mode's source name, or NULL past the last. */
const char *litryn_publish_litryn_publishing_blend_name(unsigned blend)
{
    static const char *const names[LITRYN_PUBLISHING_BLEND_COUNT] = {
        "normal",      "multiply",   "screen",     "overlay",    "darken",     "lighten",
        "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion",
        "hue",         "saturation", "color",      "luminosity"};
    return blend < LITRYN_PUBLISHING_BLEND_COUNT ? names[blend] : NULL;
}

bool litryn_publishing_effect_is_neutral(const litryn_publishing_effect *e)
{
    /* An arranged group moves its children, and an arranged child is moved. */
    return litryn_publishing_effect_is_translation(e) && !e->has_translate && !e->has_origin &&
           !e->arrange && !e->arranged;
}

static litryn_result point_record(collector *c, litryn_authored_handle h,
                                  litryn_quantity_length out[2], litryn_authored_origin *origins)
{
    const char *const axes[] = {"x", "y"};
    litryn_authored_handle values[2];
    litryn_authored_node_info record;
    TRY(node(c, h, &record));
    if (record.kind != LITRYN_AUTHORED_RECORD)
    {
        TRY(litryn_publish_whole(c, h, &c->report.origin));
        return inadmissible(c);
    }
    TRY(litryn_publish_fields(c, h, axes, 2, 0, values));
    for (size_t i = 0; i < 2; ++i)
    {
        out[i] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(litryn_publish_signed_length(c, values[i], &out[i]));
            if (origins)
            {
                TRY(litryn_publish_whole(c, values[i], &origins[i]));
            }
        }
    }
    return LITRYN_OK;
}

/* A group's own transform and effects (LANGUAGE §5): v holds x, rotation, scale, origin, clip,
 * mask, opacity and matrix, in that order, and skew 22nd (tree_group's names); y comes apart. */
static litryn_result group_effect(collector *c, litryn_authored_handle h,
                                  const litryn_authored_handle *v, litryn_authored_handle y,
                                  litryn_publishing_effect *e)
{
    litryn_authored_origin unused;
    const litryn_authored_handle position[2] = {v[0], y};
    static const char *const coordinate[2] = {"x", "y"};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (litryn_authored_handle_is_valid(position[axis]))
        {
            /* `x` and `y` move the group in its parent; an absent one is zero. */
            e->has_translate = true;
            TRY(litryn_publish_signed_length(c, position[axis], &e->translate[axis]));
            TRY(litryn_publish_whole(c, position[axis], &e->translate_origins[axis]));
            TRY(litryn_publish_field_binding(c, h, coordinate[axis], &unused,
                                             axis ? &e->y_binding : &e->x_binding));
        }
        else if (!e->area)
        {
            e->translate[axis] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        }
    }
    if (litryn_authored_handle_is_valid(v[1]))
    {
        litryn_quantity q = {0};
        TRY(litryn_publish_quantity(c, v[1], &q));
        if (q.kind != LITRYN_QUANTITY_ANGLE)
        {
            return inadmissible(c);
        }
        litryn_quantity_rational magnitude = q.as.angle;
        magnitude.negative = false;
        if (!litryn_publish_rational_within(magnitude, 0, 1, 360, 1))
        {
            return inadmissible(c);
        }
        /* `rotation` turns counter-clockwise (LANGUAGE §12, as InDesign); the row keeps the
         * clockwise turn of the y-down page. */
        e->has_rotate = true;
        e->rotate = q.as.angle;
        e->rotate.negative = !e->rotate.negative && e->rotate.numerator != 0;
        TRY(litryn_publish_field_binding(c, h, "rotation", &unused, &e->rotate_binding));
    }
    if (litryn_authored_handle_is_valid(v[2]))
    {
        litryn_authored_node_info info;
        TRY(node(c, v[2], &info));
        if (info.kind == LITRYN_AUTHORED_RECORD)
        {
            const char *const axes[] = {"x", "y"};
            litryn_authored_handle values[2];
            TRY(litryn_publish_fields(c, v[2], axes, 2, 2, values));
            TRY(litryn_publish_ratio_value(c, values[0], &e->scale[0]));
            TRY(litryn_publish_ratio_value(c, values[1], &e->scale[1]));
        }
        else
        {
            TRY(litryn_publish_ratio_value(c, v[2], &e->scale[0]));
            e->scale[1] = e->scale[0];
        }
        /* The magnitude is bounded and a negative one reflects; zero is singular, so it refuses. */
        for (size_t axis = 0; axis < 2; ++axis)
        {
            litryn_quantity_rational magnitude = e->scale[axis];
            magnitude.negative = false;
            if (!litryn_publish_rational_within(magnitude, 1, 100, 100, 1))
            {
                return inadmissible(c);
            }
        }
        e->has_scale = true;
        TRY(litryn_publish_field_binding(c, h, "scale", &unused, &e->scale_binding));
    }
    if (litryn_authored_handle_is_valid(v[21]))
    {
        /* `skew:` an Angle, x's alone, or a record of x's and y's Angles (LANGUAGE §5 and §12,
         * "Values"), each below 90deg in magnitude; a plain number is the wrong kind. */
        litryn_authored_node_info info;
        TRY(node(c, v[21], &info));
        litryn_authored_handle angles[2] = {v[21], litryn_authored_handle_null()};
        if (info.kind == LITRYN_AUTHORED_RECORD)
        {
            const char *const axes[] = {"x", "y"};
            TRY(litryn_publish_fields(c, v[21], axes, 2, 2, angles));
        }
        for (size_t axis = 0; axis < 2; ++axis)
        {
            e->skew[axis] = (litryn_quantity_rational){0, 1, false};
            if (!litryn_authored_handle_is_valid(angles[axis]))
            {
                continue;
            }
            litryn_quantity q = {0};
            TRY(litryn_publish_quantity(c, angles[axis], &q));
            if (q.kind != LITRYN_QUANTITY_ANGLE)
            {
                return inadmissible(c);
            }
            litryn_quantity_rational magnitude = q.as.angle;
            magnitude.negative = false;
            if (!litryn_publish_rational_within(magnitude, 0, 1, 90, 1) ||
                (magnitude.numerator == 90 * magnitude.denominator))
            {
                return inadmissible(c);
            }
            e->skew[axis] = q.as.angle;
        }
        e->has_skew = true;
        TRY(litryn_publish_field_binding(c, h, "skew", &unused, &e->skew_binding));
    }
    if (litryn_authored_handle_is_valid(v[3]))
    {
        e->has_origin = true;
        TRY(point_record(c, v[3], e->origin, NULL));
        TRY(litryn_publish_field_binding(c, h, "origin", &unused, &e->origin_binding));
    }
    if (litryn_authored_handle_is_valid(v[7]))
    {
        /* One whole map instead of the named operations, never alongside them: the map is the
         * problem (3415), left out, the named ones kept. */
        if (e->has_translate || e->has_rotate || e->has_scale || e->has_skew || e->has_origin)
        {
            litryn_authored_origin value;
            litryn_authored_origin binding;
            TRY(litryn_publish_field_binding(c, h, "matrix", &value, &binding));
            return hinted(c, binding, LITRYN_PUBLISHING_HINT_TRANSFORM_TWICE);
        }
        /* `matrix: [a, b, c, d, e, f]` in the y-down convention of PDF and SVG: any other form
         * is its problem (3424), at the value. */
        litryn_authored_node_info list;
        TRY(node(c, v[7], &list));
        litryn_authored_origin written;
        if (list.kind != LITRYN_AUTHORED_SEQUENCE && !list.flags && !list.issue_count &&
            litryn_publish_whole(c, v[7], &written) == LITRYN_OK)
        {
            c->report.origin = written;
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_MATRIX_FORM);
        }
        TRY(litryn_publish_kind(c, v[7], LITRYN_AUTHORED_SEQUENCE, &list));
        if (list.entry_count != 6)
        {
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_MATRIX_FORM);
        }
        litryn_authored_handle values[6];
        for (size_t i = 0; i < 6; ++i)
        {
            litryn_authored_entry entry;
            TRY(litryn_authored_result_entry(c->authored, v[7], i, &entry));
            values[i] = entry.target;
        }
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_quantity q = {0};
            TRY(litryn_publish_quantity(c, values[i], &q));
            if (q.kind != LITRYN_QUANTITY_SCALAR)
            {
                return inadmissible(c);
            }
            litryn_quantity_rational magnitude = q.as.scalar;
            magnitude.negative = false;
            if (!litryn_publish_rational_within(magnitude, 0, 1, 10000, 1))
            {
                return inadmissible(c);
            }
            e->linear[i] = q.as.scalar;
        }
        TRY(litryn_publish_signed_length(c, values[4], &e->offset[0]));
        TRY(litryn_publish_signed_length(c, values[5], &e->offset[1]));
        e->has_matrix = true;
        TRY(litryn_publish_field_binding(c, h, "matrix", &unused, &e->matrix_binding));
    }
    if (litryn_authored_handle_is_valid(v[4]))
    {
        litryn_authored_node_info info;
        TRY(node(c, v[4], &info));
        const char *named = "";
        if (info.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_qualified_symbol(c, v[4],
                                                &named)); /* `house.lens`, a library's, as well. */
        }
        if (!strcmp(named, "bounds"))
        {
            /* The group's box (LANGUAGE §5), in its coordinates after fitting. */
            TRY(litryn_publish_field_binding(c, h, "clip", &e->clip_origin, &e->clip_binding));
            if (!e->has_box)
            {
                return hinted(c, e->clip_origin, LITRYN_PUBLISHING_HINT_GROUP_BOX);
            }
            litryn_publishing_shape box = {.id = "",
                                           .use_id = "",
                                           .kind = LITRYN_PUBLISHING_SHAPE_RECTANGLE,
                                           .parent = SIZE_MAX,
                                           .use = SIZE_MAX,
                                           .whole = e->clip_origin,
                                           .declaration = e->clip_origin};
            box.lengths[0] = box.lengths[1] =
                (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
            box.lengths[2] = e->box[0];
            box.lengths[3] = e->box[1];
            e->clip = c->model->shapes.length;
            e->clip_bounds = true;
            TRY(litryn_vector_append(&c->model->shapes, &box, 1));
        }
        else if (!strcmp(named, "outline"))
        {
            /* Its children's combined outline (LANGUAGE §5), made once their maps are known
             * (litryn_publish_group_outline): a path row with no segments until then. */
            TRY(litryn_publish_field_binding(c, h, "clip", &e->clip_origin, &e->clip_binding));
            const litryn_publishing_shape row = {.id = "",
                                                 .use_id = "",
                                                 .kind = LITRYN_PUBLISHING_SHAPE_PATH,
                                                 .parent = SIZE_MAX,
                                                 .use = SIZE_MAX,
                                                 .whole = e->clip_origin,
                                                 .declaration = e->clip_origin};
            e->clip = c->model->shapes.length;
            e->clip_outline = true;
            TRY(litryn_vector_append(&c->model->shapes, &row, 1));
        }
        else
        {
            TRY(litryn_publish_clip_value(c, v[4], &e->clip, &e->clip_id));
            TRY(litryn_publish_field_binding(c, h, "clip", &e->clip_origin, &e->clip_binding));
        }
    }
    if (litryn_authored_handle_is_valid(v[5]))
    {
        litryn_authored_node_info info;
        TRY(node(c, v[5], &info));
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            /* An inline mask is a `\\group{…}` (LANGUAGE §7): its body is its own artwork,
             * read after the tree it sits in, so the nodes of one body stay contiguous. */
            const char *called = "";
            TRY(litryn_publish_name(c, v[5], &called));
            if (strcmp(called, "group") != 0 || info.entry_count != 1)
            {
                return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
            }
            TRY(litryn_publish_declaration_body(c, v[5], &e->mask_body));
            if (!litryn_authored_handle_is_valid(e->mask_body))
            {
                return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
            }
            e->mask_inline = true;
        }
        else
        {
            TRY(litryn_publish_symbol(c, v[5], &e->mask_id));
        }
        TRY(litryn_publish_field_binding(c, h, "mask", &e->mask_origin, &e->mask_binding));
    }
    if (litryn_authored_handle_is_valid(v[6]))
    {
        TRY(litryn_publish_ratio_value(c, v[6], &e->opacity));
        if (!litryn_publish_rational_within(e->opacity, 0, 1, 1, 1))
        {
            return inadmissible(c);
        }
        e->has_opacity = true;
        TRY(litryn_publish_field_binding(c, h, "opacity", &unused, &e->opacity_binding));
    }
    return LITRYN_OK;
}

/* A leaf's effect: neutral. A leaf places and paints; its transform, clip, mask and opacity are a
 * group's (LANGUAGE §5), so it reads none of them. */
litryn_result litryn_publish_leaf_effect(collector *c, litryn_authored_handle h)
{
    /* Every option group_effect reads (tree_group's names, `skew` the 22nd), none of them given. */
    litryn_authored_handle spread[22];
    for (size_t k = 0; k < sizeof(spread) / sizeof(spread[0]); ++k)
    {
        spread[k] = litryn_authored_handle_null();
    }
    c->leaf_effect = (litryn_publishing_effect){
        .clip = SIZE_MAX, .clip_id = "", .mask = SIZE_MAX, .mask_id = ""};
    return group_effect(c, h, spread, litryn_authored_handle_null(), &c->leaf_effect);
}

/* How a group arranges its children (LANGUAGE §5): v holds arrange, columns, rows and gap.
 * `arrange: row` and `column` take neither count; a grid takes one. */
static litryn_result group_arrange_options(collector *c, litryn_authored_handle h,
                                           const litryn_authored_handle *v,
                                           litryn_publishing_effect *e)
{
    e->gap = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    if (litryn_authored_handle_is_valid(v[0]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_field_binding(c, h, "arrange", &spelled, &e->arrange_binding));
        const char *written = "";
        litryn_authored_node_info info;
        TRY(node(c, v[0], &info));
        if (info.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, v[0], &written));
        }
        /* `none`, the default written, leaves each child at its own x and y. */
        bool none = false;
        TRY(litryn_publish_none_value(c, v[0], &none));
        e->arrange = !strcmp(written, "row")      ? LITRYN_PUBLISHING_ARRANGE_ROW
                     : !strcmp(written, "column") ? LITRYN_PUBLISHING_ARRANGE_COLUMN
                     : !strcmp(written, "grid")   ? LITRYN_PUBLISHING_ARRANGE_GRID
                                                  : LITRYN_PUBLISHING_ARRANGE_NONE;
        if (!e->arrange && !none)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_ARRANGE);
        }
    }
    static const char *const counts[2] = {"columns", "rows"};
    for (size_t k = 0; k < 2; ++k)
    {
        if (!litryn_authored_handle_is_valid(v[1 + k]))
        {
            continue;
        }
        litryn_authored_origin spelled;
        TRY(litryn_publish_field_binding(c, h, counts[k], &spelled,
                                         k ? &e->rows_binding : &e->columns_binding));
        litryn_quantity q = {0};
        TRY(litryn_publish_quantity(c, v[1 + k], &q));
        if (e->arrange != LITRYN_PUBLISHING_ARRANGE_GRID || e->arrange_count ||
            q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative ||
            q.as.scalar.denominator != 1 || !q.as.scalar.numerator || q.as.scalar.numerator > 65535)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_ARRANGE);
        }
        e->arrange_count = (unsigned)q.as.scalar.numerator;
        e->arrange_rows = k == 1;
    }
    if (e->arrange == LITRYN_PUBLISHING_ARRANGE_GRID && !e->arrange_count)
    {
        return hinted(c, e->arrange_binding, LITRYN_PUBLISHING_HINT_GROUP_ARRANGE);
    }
    if (litryn_authored_handle_is_valid(v[3]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_field_binding(c, h, "gap", &spelled, &e->gap_binding));
        if (!e->arrange)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_ARRANGE);
        }
        TRY(litryn_publish_length(c, v[3], &e->gap));
    }
    return LITRYN_OK;
}

/* A group's box and how its children fit it (LANGUAGE §5): v holds width, height, fit and
 * content-align. Read before its clip, which `bounds` takes from the box. */
static litryn_result group_box(collector *c, litryn_authored_handle h,
                               const litryn_authored_handle *v, litryn_publishing_effect *e)
{
    litryn_authored_origin unused;
    e->content_align = 4; /* center */
    const bool sized[2] = {litryn_authored_handle_is_valid(v[0]),
                           litryn_authored_handle_is_valid(v[1])};
    if (sized[0] != sized[1])
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, h, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_BOX);
    }
    static const char *const sides[2] = {"width", "height"};
    for (size_t axis = 0; sized[0] && axis < 2; ++axis)
    {
        TRY(litryn_publish_length(c, v[axis], &e->box[axis]));
        if (!e->box[axis].absolute.numerator)
        {
            TRY(litryn_publish_whole(c, v[axis], &c->report.origin));
            return inadmissible(c);
        }
        TRY(litryn_publish_field_binding(c, h, sides[axis], &unused,
                                         axis ? &e->height_binding : &e->width_binding));
    }
    e->has_box = sized[0] || e->area;
    if (litryn_authored_handle_is_valid(v[2]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_field_binding(c, h, "fit", &spelled, &e->fit_binding));
        const char *fit = "";
        litryn_authored_node_info info;
        TRY(node(c, v[2], &info));
        if (info.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, v[2], &fit));
        }
        e->fit = !strcmp(fit, "contain")   ? LITRYN_PUBLISHING_FIT_CONTAIN
                 : !strcmp(fit, "cover")   ? LITRYN_PUBLISHING_FIT_COVER
                 : !strcmp(fit, "stretch") ? LITRYN_PUBLISHING_FIT_STRETCH
                                           : LITRYN_PUBLISHING_FIT_NONE;
        if (e->fit == LITRYN_PUBLISHING_FIT_NONE || !e->has_box)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_BOX);
        }
    }
    if (litryn_authored_handle_is_valid(v[3]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_field_binding(c, h, "content-align", &spelled,
                                         &e->content_align_binding));
        const char *position = "";
        litryn_authored_node_info info;
        TRY(node(c, v[3], &info));
        if (info.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, v[3], &position));
        }
        e->content_align = litryn_publish_place_named(position);
        /* Fitting and arranging place content; without either it places nothing. */
        if (e->content_align == 9 || (e->fit == LITRYN_PUBLISHING_FIT_NONE && !e->arrange))
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_BOX);
        }
    }
    return LITRYN_OK;
}

/* `blend:` (LANGUAGE §5): one of the blend modes' names. */
static litryn_result group_blend(collector *c, litryn_authored_handle h,
                                 litryn_authored_handle value, litryn_publishing_effect *e)
{
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin spelled;
    TRY(litryn_publish_field_binding(c, h, "blend", &spelled, &e->blend_binding));
    const char *written = "";
    litryn_authored_node_info info;
    TRY(node(c, value, &info));
    if (info.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, value, &written));
    }
    for (unsigned k = 0; k < LITRYN_PUBLISHING_BLEND_COUNT; ++k)
    {
        if (!strcmp(written, litryn_publish_litryn_publishing_blend_name(k)))
        {
            e->blend = k;
            return LITRYN_OK;
        }
    }
    return hinted(c, spelled, LITRYN_PUBLISHING_HINT_BLEND);
}

/* `shadow:` or `glow:` (LANGUAGE §5): a paint, or a record of parts merged over the defaults, or
 * over the shade already present, a style's under it (LANGUAGE "Records and lines"). Each part is
 * located where it is refused. */
static litryn_result group_shade(collector *c, litryn_authored_handle h,
                                 litryn_authored_handle value, unsigned which,
                                 litryn_publishing_effect *e)
{
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    const bool glow = which == LITRYN_PUBLISHING_GLOW;
    litryn_publishing_shade *s = &e->shade[which];
    if (!s->present)
    {
        *s = litryn_publishing_shade_default(which);
    }
    s->present = true;
    TRY(litryn_publish_field_binding(c, h, glow ? "glow" : "shadow", &s->value, &s->binding));
    static const char *const parts[4] = {"paint", "offset", "blur", "opacity"};
    litryn_authored_handle given[4];
    for (size_t k = 0; k < 4; ++k)
    {
        given[k] = litryn_authored_handle_null();
    }
    /* A record whose first field is a part; any other value is its paint. */
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    TRY(litryn_publish_whole(c, value, &c->report.origin));
    for (size_t i = 0; n.kind == LITRYN_AUTHORED_RECORD && !n.issue_count && i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info b;
        TRY(litryn_authored_result_entry(c->authored, value, i, &entry));
        TRY(node(c, entry.target, &b));
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, entry.target, &at));
        const char *key = "";
        if (b.kind == LITRYN_AUTHORED_BINDING && !b.issue_count)
        {
            TRY(litryn_publish_name(c, entry.target, &key));
        }
        size_t k = 0;
        while (k < 4 && strcmp(key, parts[k]))
        {
            ++k;
        }
        if (k == 4 && !i)
        {
            break; /* A colour record, (r:, g:, b:) and the like. */
        }
        s->record = true;
        if (k == 4 || (glow && k == 1) || litryn_authored_handle_is_valid(given[k]))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_FORM);
        }
        TRY(litryn_publish_binding_value(c, entry, LITRYN_AUTHORED_ENTRY_FIELD, &given[k]));
        s->parts[k] = at;
    }
    if (!s->record)
    {
        given[0] = value;
    }
    litryn_authored_origin at;
    if (litryn_authored_handle_is_valid(given[0]))
    {
        /* RGB and grey: the paint is exactly its sRGB preview. */
        TRY(litryn_publish_whole(c, given[0], &at));
        litryn_gradient gradient = {0};
        litryn_color_evaluation col = {0};
        TRY(litryn_publish_gradient_field(c, given[0], &gradient, &col));
        if (col.outcome == LITRYN_COLOR_EVALUATED)
        {
            /* A gradient spans the effect's pixels' box, filled through a mask of them
             * (slot_inked in native_scene.c), so it is `device` whatever its space; a hard shade,
             * which has no pixels, takes a colour (checked once the blur is known). Its first
             * stop previews it. */
            s->gradient = gradient;
            s->device = true;
            s->paint_at = at;
            s->ink = col.ink;
        }
        else
        {
            col = (litryn_color_evaluation){0};
            s->gradient = (litryn_gradient){0}; /* A colour over a gradient under it. */
            litryn_authored_node_info shape;
            TRY(node(c, given[0], &shape));
            if (shape.kind == LITRYN_AUTHORED_RECORD)
            {
                /* A record that is neither parts nor a colour: say what a shadow is. */
                TRY(litryn_publish_color_field(c, given[0], &col));
                if (col.outcome != LITRYN_COLOR_EVALUATED)
                {
                    return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_FORM);
                }
            }
            TRY(litryn_publish_color_required(c, given[0], &col));
            /* A blurred image is sRGB: an RGB or grey colour, or the built-in black, white or
             * paper, is exactly its preview; any other ink (`device`) paints hard copies, or a
             * rectangle through a mask of the blurred pixels. */
            s->ink = col.ink;
            s->device = col.ink.space != LITRYN_INK_RGB && col.ink.space != LITRYN_INK_GRAY &&
                        !(col.ink.flags & (LITRYN_INK_BLACK | LITRYN_INK_BLANK));
            s->paint_at = at;
        }
        for (size_t i = 0; i < 3; ++i)
        {
            s->rgb[i] = (col.rgb >> (16 - 8 * i)) & 0xffu;
        }
    }
    if (litryn_authored_handle_is_valid(given[1]))
    {
        TRY(litryn_publish_whole(c, given[1], &at));
        litryn_authored_node_info point;
        TRY(node(c, given[1], &point));
        if (point.kind != LITRYN_AUTHORED_RECORD)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_FORM);
        }
        TRY(point_record(c, given[1], s->offset, NULL));
    }
    if (litryn_authored_handle_is_valid(given[2]))
    {
        TRY(litryn_publish_whole(c, given[2], &at));
        litryn_quantity_evaluation q;
        TRY(litryn_publish_evaluate_field(c, given[2], &q));
        if (q.outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return litryn_publish_named_refusal(c, &q);
        }
        /* Zero is a hard shade, drawn as vector (shade_vector in native_scene.c). */
        if (q.contextual_units || q.value.kind != LITRYN_QUANTITY_LENGTH ||
            q.value.as.length.em.numerator || q.value.as.length.absolute.negative)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_BLUR);
        }
        TRY(litryn_publish_value_bound(c, &q));
        s->blur = q.value.as.length;
    }
    if (litryn_authored_handle_is_valid(given[3]))
    {
        TRY(litryn_publish_whole(c, given[3], &at));
        TRY(litryn_publish_ratio_value(c, given[3], &s->opacity));
        if (!litryn_publish_rational_within(s->opacity, 0, 1, 1, 1))
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_FORM);
        }
    }
    /* Materialized once; a positive blur that rounds to nothing is neither a blur nor hard. */
    c->report.origin = s->binding;
    if (litryn_publish_signed_units(s->offset[0], &s->offset_units[0]) != LITRYN_OK ||
        litryn_publish_signed_units(s->offset[1], &s->offset_units[1]) != LITRYN_OK)
    {
        return hinted(c, s->binding, LITRYN_PUBLISHING_HINT_EFFECT_FORM);
    }
    s->hard = !s->blur.absolute.numerator;
    if (litryn_publish_signed_units(s->blur, &s->blur_units) != LITRYN_OK ||
        (s->blur_units <= 0 && !s->hard))
    {
        return hinted(c, s->binding, LITRYN_PUBLISHING_HINT_EFFECT_BLUR);
    }
    if (s->gradient.count && s->hard)
    {
        return hinted(c, s->paint_at, LITRYN_PUBLISHING_HINT_EFFECT_PAINT);
    }
    return litryn_publish_fixed_ratio(s->opacity, &s->opacity_fixed);
}

/* What a group's styles give its shadow or glow (`which`, option `at` of `stack`'s) under the value
 * it takes (litryn_publish_object_layers): each merged by name over the one under it, a library's
 * whole as its library read it. */
static litryn_result group_shade_under(collector *c, litryn_authored_handle h,
                                       const litryn_publish_object_stack *stack, size_t at,
                                       const char *name, unsigned which,
                                       litryn_publishing_effect *e)
{
    litryn_vector layers;
    TRY(litryn_vector_init(&layers, c->model->allocator, sizeof(litryn_publish_layer),
                           _Alignof(litryn_publish_layer)));
    litryn_result status = litryn_publish_object_layers(c, stack, at, name, &layers);
    const litryn_publish_layer *under = layers.data;
    for (size_t i = 0; status == LITRYN_OK && i < layers.length; ++i)
    {
        if (under[i].library != SIZE_MAX)
        {
            const litryn_publishing_style *style =
                (const litryn_publishing_style *)c->model->styles.data + under[i].library;
            e->shade[which] = ((const litryn_publishing_style_object *)
                                   c->model->style_objects.data)[style->object - 1]
                                  .effect.shade[which];
        }
        else
        {
            status = group_shade(c, h, under[i].value, which, e);
        }
    }
    litryn_vector_destroy(&layers);
    return status;
}

/* `feather:` (LANGUAGE §5): a positive length, materialized once. */
static litryn_result group_feather(collector *c, litryn_authored_handle h,
                                   litryn_authored_handle value, litryn_publishing_effect *e)
{
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin at;
    TRY(litryn_publish_field_binding(c, h, "feather", &at, &e->feather_binding));
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, value, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return litryn_publish_named_refusal(c, &q);
    }
    if (q.contextual_units || q.value.kind != LITRYN_QUANTITY_LENGTH ||
        q.value.as.length.em.numerator || q.value.as.length.absolute.negative ||
        !q.value.as.length.absolute.numerator)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_BLUR);
    }
    TRY(litryn_publish_value_bound(c, &q));
    e->feather = q.value.as.length;
    e->has_feather = true;
    if (litryn_publish_signed_units(e->feather, &e->feather_units) != LITRYN_OK ||
        e->feather_units <= 0)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_EFFECT_BLUR);
    }
    return LITRYN_OK;
}

/* A library's style's object properties besides its paint (litryn_publishing_style_object): each
 * read where the library declares it, as the object taking it reads its own, so a refusal is
 * located in the library's bytes. Its `inset` is a frame's and a paragraph box's alike. Its
 * `overprint` is also a text property, read for a drawn shape here; the wrap's side towards or
 * away from the spine is checked where it is used. */
litryn_result
litryn_publish_style_object(collector *c, litryn_authored_handle h,
                            const litryn_authored_handle object[LITRYN_STYLE_OBJECT_OPTIONS],
                            litryn_authored_handle overprint, litryn_authored_handle inset,
                            litryn_publishing_style *s)
{
    /* In the object class's order: columns, gutter, opacity, blend, shadow, glow, feather, wrap,
     * wrap-gap, wrap-side, route, turn-at, label-at, label-side. */
    static const unsigned parts[LITRYN_STYLE_OBJECT_OPTIONS] = {
        LITRYN_PUBLISHING_OBJECT_COLUMNS,  LITRYN_PUBLISHING_OBJECT_GUTTER,
        LITRYN_PUBLISHING_OBJECT_OPACITY,  LITRYN_PUBLISHING_OBJECT_BLEND,
        LITRYN_PUBLISHING_OBJECT_SHADOW,   LITRYN_PUBLISHING_OBJECT_GLOW,
        LITRYN_PUBLISHING_OBJECT_FEATHER,  LITRYN_PUBLISHING_OBJECT_WRAP,
        LITRYN_PUBLISHING_OBJECT_WRAP_GAP, LITRYN_PUBLISHING_OBJECT_WRAP_SIDE,
        LITRYN_PUBLISHING_OBJECT_ROUTE,    LITRYN_PUBLISHING_OBJECT_TURN_AT,
        LITRYN_PUBLISHING_OBJECT_LABEL_AT, LITRYN_PUBLISHING_OBJECT_LABEL_SIDE};
    litryn_publishing_style_object row = {
        .label_style = s->label_style,
        .effect = {.clip = SIZE_MAX, .clip_id = "", .mask = SIZE_MAX, .mask_id = ""}};
    for (size_t k = 0; k < LITRYN_STYLE_OBJECT_OPTIONS; ++k)
    {
        row.set |= litryn_authored_handle_is_valid(object[k]) ? 1u << parts[k] : 0u;
    }
    row.set |= s->label_style[0] ? 1u << LITRYN_PUBLISHING_OBJECT_LABEL_STYLE : 0u;
    if (litryn_authored_handle_is_valid(inset))
    {
        row.set |= 1u << LITRYN_PUBLISHING_OBJECT_INSET;
        litryn_authored_origin origins[4];
        TRY(litryn_publish_box_inset(c, inset, &row.inset, origins));
    }
    if (litryn_authored_handle_is_valid(object[0]))
    {
        TRY(litryn_publish_integer(c, object[0], LITRYN_PUBLISHING_COLUMNS_MAX, &row.columns));
    }
    if (litryn_authored_handle_is_valid(object[1]))
    {
        TRY(litryn_publish_length(c, object[1], &row.gutter));
    }
    if (litryn_authored_handle_is_valid(overprint))
    {
        row.set |= 1u << LITRYN_PUBLISHING_OBJECT_OVERPRINT;
        TRY(litryn_publish_overprint_field(c, overprint, false, &row.overprint));
    }
    if (litryn_authored_handle_is_valid(object[2]))
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, object[2], &at));
        TRY(litryn_publish_ratio_value(c, object[2], &row.effect.opacity));
        if (!litryn_publish_rational_within(row.effect.opacity, 0, 1, 1, 1))
        {
            c->report.origin = at;
            return inadmissible(c);
        }
        row.effect.has_opacity = true;
    }
    TRY(group_blend(c, h, object[3], &row.effect));
    TRY(group_shade(c, h, object[4], LITRYN_PUBLISHING_SHADOW, &row.effect));
    TRY(group_shade(c, h, object[5], LITRYN_PUBLISHING_GLOW, &row.effect));
    TRY(group_feather(c, h, object[6], &row.effect));
    if (litryn_authored_handle_is_valid(object[7]))
    {
        TRY(litryn_publish_wrap_kind(c, object[7], true, &row.wrap.kind));
    }
    TRY(litryn_publish_wrap_parts(c, object[8], object[9], &row.wrap));
    TRY(litryn_publish_line_route(c, object[10], object[11], &row.elbow, &row.turn_at));
    TRY(litryn_publish_label_place(c, object[12], object[13], &row.label));
    if (!row.set)
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_append(&c->model->style_objects, &row, 1));
    s->object = c->model->style_objects.length;
    return LITRYN_OK;
}

/* `area:` on a group (LANGUAGE §5): its box and place are that box of its page, so `fit` and
 * `clip: bounds` work in it; its own x, y, width or height beside it refuse. In an artwork the
 * box is resolved once its decorations are known (litryn_publish_group_areas). */
static litryn_result group_area(collector *c, litryn_authored_handle area,
                                const litryn_authored_handle placed[4], litryn_publishing_effect *e)
{
    litryn_quantity_length rect[4];
    if (c->tree_depth)
    {
        /* Inside another group its box would be in that group's coordinates, not its page's. */
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, area, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
    }
    TRY(litryn_publish_area_geometry(c, area, placed, &e->area, rect));
    e->area_waits = !c->box.valid;
    TRY(litryn_publish_whole(c, area, &e->area_origin));
    /* A group has one transform, made before page order gives its page a side: its box may not
     * depend on the side. */
    if (litryn_publish_area_sided(c, e->area))
    {
        return hinted(c, e->area_origin, LITRYN_PUBLISHING_HINT_AREA);
    }
    e->has_box = e->has_translate = true;
    e->translate[0] = rect[0];
    e->translate[1] = rect[1];
    e->box[0] = rect[2];
    e->box[1] = rect[3];
    return LITRYN_OK;
}

/* A library style's opacity, blend, shadow, glow and feather (litryn_publish_style_object, as its
 * library read them) over what a group reads; objects as litryn_publish_object_style gives them for
 * tree_group's names. */
static void library_effect(const collector *c, const size_t *objects, litryn_publishing_effect *e)
{
    const litryn_publishing_style_object *rows = c->model->style_objects.data;
    if (objects[6] != SIZE_MAX)
    {
        e->has_opacity = true;
        e->opacity = rows[objects[6]].effect.opacity;
    }
    if (objects[14] != SIZE_MAX)
    {
        e->blend = rows[objects[14]].effect.blend;
    }
    for (size_t k = 0; k < LITRYN_PUBLISHING_SHADES; ++k)
    {
        if (objects[18 + k] != SIZE_MAX)
        {
            e->shade[k] = rows[objects[18 + k]].effect.shade[k];
        }
    }
    if (objects[20] != SIZE_MAX)
    {
        e->has_feather = true;
        e->feather = rows[objects[20]].effect.feather;
        e->feather_units = rows[objects[20]].effect.feather_units;
    }
}

static litryn_result tree_group(collector *c, litryn_authored_handle h)
{
    const char *const names[] = {
        "x",      "rotation", "scale",    "origin",    "clip",   "mask", "opacity",
        "matrix", "layer",    "y",        "width",     "height", "fit",  "content-align",
        "blend",  "wrap",     "wrap-gap", "wrap-side", "shadow", "glow", "feather",
        "skew",   "style",    "arrange",  "columns",   "rows",   "gap",  "area",
        "*id",    "anchor",   "align",    "span",      "alt"};
    litryn_authored_handle v[33];
    const bool placed = c->drawn_picture && c->tree_depth == 0;
    TRY(litryn_publish_fields(c, h, names, placed ? 33 : 29, 0, v));
    if (placed)
    {
        v[0] = v[9] = litryn_authored_handle_null();
    }
    /* Its effects' bindings are read from its own options: what its style gives has none. */
    litryn_u64 styled = 0;
    size_t objects[27];
    litryn_publish_object_stack stack;
    TRY(litryn_publish_object_style(c, h, "group", names, 27, 22, v, &styled, NULL, objects,
                                    &stack));
    /* A group on a page wraps what its children show. */
    litryn_publishing_wrap wrapped;
    TRY(litryn_publish_styled_wrap_options(c, h, v[15], v[16], v[17], objects + 15,
                                           litryn_publish_wrap_reaches(c), &stack, 16, &wrapped));
    litryn_authored_handle body;
    TRY(litryn_publish_declaration_body(c, h, &body));
    if (!litryn_authored_handle_is_valid(body))
    {
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
    }
    if (c->tree_depth + 1 >= LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, h, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_GROUP_DEPTH);
    }
    litryn_publishing_effect effect = {
        .clip = SIZE_MAX, .clip_id = "", .mask = SIZE_MAX, .mask_id = ""};
    if (litryn_authored_handle_is_valid(v[27]))
    {
        TRY(group_area(c, v[27], (const litryn_authored_handle[4]){v[0], v[9], v[10], v[11]},
                       &effect));
    }
    TRY(group_arrange_options(c, h, v + 23, &effect));
    TRY(group_box(c, h, v + 10, &effect));
    TRY(group_effect(c, h, v, v[9], &effect));
    TRY(group_blend(c, h, v[14], &effect));
    for (unsigned k = 0; k < LITRYN_PUBLISHING_SHADES; ++k)
    {
        TRY(group_shade_under(c, h, &stack, 18 + k, names[18 + k], k, &effect));
        TRY(group_shade(c, h, v[18 + k], k, &effect));
    }
    TRY(group_feather(c, h, v[20], &effect));
    library_effect(c, objects, &effect);
    const char *name = "";
    TRY(litryn_publish_object_name(c, v[28], &name));
    size_t at;
    TRY(tree_node(c, h, LITRYN_PUBLISHING_NODE_GROUP, SIZE_MAX, name, "*id", &at));
    TRY(tree_own_style(c, h, at, stack.own));
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, body, &spelled));
    litryn_publishing_node *row = (litryn_publishing_node *)c->model->nodes.data + at;
    row->body = spelled;
    TRY(effect_store(c->model, at, &effect));
    TRY(litryn_publish_wrap_store(c->model, at, &wrapped));
    const size_t parent = c->tree_parent;
    c->tree_parent = at;
    ++c->tree_depth;
    TRY(tree_children(c, body));
    --c->tree_depth;
    c->tree_parent = parent;
    litryn_publishing_node *nodes = c->model->nodes.data;
    nodes[at].end = c->model->nodes.length;
    for (size_t i = at + 1; i < nodes[at].end; ++i)
    {
        /* Direct children only: a child group already totalled its own subtree. */
        if (nodes[i].parent == at)
        {
            nodes[at].leaves += nodes[i].leaves;
        }
    }
    return LITRYN_OK;
}

static litryn_result tree_children(collector *c, litryn_authored_handle body);

static litryn_publishing_story repeated_story(const litryn_publishing *m)
{
    return (litryn_publishing_story){.id = "",
                                     .text_style = "",
                                     .style_option = "text-style",
                                     .wrapper_style = "",
                                     .composition = litryn_authored_handle_null(),
                                     .route = litryn_authored_handle_null(),
                                     .sequence = SIZE_MAX,
                                     .first_frame = SIZE_MAX,
                                     .repeated = true,
                                     .notes = m->document_notes};
}

/* Resolving the same frame with different artwork inputs changes geometry.
 * Its text belongs to the source call in the declared tree. */
static litryn_result frame_in_declaration(const collector *c, litryn_authored_handle h,
                                          size_t *story)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_owner *owners = m->owners.data;
    const artwork_instance *scope =
        (const artwork_instance *)c->model->artwork_instances.data + c->scope;
    const litryn_publishing_owner *owner = owners + scope->artwork;
    const litryn_publishing_node *nodes = m->nodes.data;
    const size_t offset = m->nodes.length - owners[c->tree_owner].first;
    size_t i = offset < owner->end - owner->first ? owner->first + offset : owner->first;
    if (i >= owner->end || nodes[i].kind != LITRYN_PUBLISHING_NODE_TEXT ||
        !litryn_authored_handle_equal(nodes[i].call, h))
    {
        /* A refusal can have left out an earlier sibling. A line's label follows its line. */
        i = owner->first;
        while (i < owner->end && (nodes[i].kind != LITRYN_PUBLISHING_NODE_TEXT ||
                                  !litryn_authored_handle_equal(nodes[i].call, h)))
        {
            ++i;
        }
    }
    if (i >= owner->end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *story = ((const litryn_publishing_furniture *)m->furniture.data)[nodes[i].object].story;
    return LITRYN_OK;
}

/* A text frame `item` of an artwork's tree, whose own text is `text`, written by the call `h`. */
static litryn_result artwork_frame(collector *c, litryn_authored_handle h,
                                   litryn_publishing_story text, litryn_publishing_furniture item)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)m->owners.data + c->tree_owner;
    const bool copy = owner->instance;
    if (copy)
    {
        TRY(frame_in_declaration(c, h, &item.story));
    }
    else
    {
        item.story = m->stories.length;
        if (owner->drawn[0] && !owner->id[0])
        {
            /* A group drawn in text: an id no source can spell tells its text from another's. */
            const char *id = "";
            TRY(litryn_publish_held_numbered(m, "@drawing", ++c->drawings, &id));
            ((litryn_publishing_owner *)m->owners.data)[c->tree_owner].id = c->tree_page = id;
        }
        const char *parts[] = {"/", c->tree_page, "/", item.id};
        TRY(litryn_publish_held_join(m, parts, 4, &text.id));
    }
    TRY(tree_node(c, h, LITRYN_PUBLISHING_NODE_TEXT, m->furniture.length, item.id, "*id",
                  &item.node));
    if (!copy)
    {
        const litryn_publishing_node *frame =
            (const litryn_publishing_node *)m->nodes.data + item.node;
        text.whole = frame->whole;
        text.declaration = frame->declaration;
        TRY(litryn_vector_append(&m->stories, &text, 1));
    }
    return litryn_vector_append(&m->furniture, &item, 1);
}

static litryn_result artwork_text(collector *c, litryn_authored_handle h)
{
    litryn_publishing *m = c->model;
    const bool copy = ((const litryn_publishing_owner *)m->owners.data)[c->tree_owner].instance;
    litryn_publishing_story text = repeated_story(m);
    litryn_publishing_furniture item;
    TRY(litryn_publish_furniture_record(c, h, copy ? NULL : &text, &item));
    return artwork_frame(c, h, text, item);
}

/* The label of the line that `h` writes, the node before it and its one child (LANGUAGE "Labels on
 * lines"): a frame as large as its text, whose place is found with its line's
 * (litryn_publish_line_ends). */
static litryn_result line_label(collector *c, litryn_authored_handle h,
                                const litryn_publish_label *label)
{
    litryn_publishing *m = c->model;
    const size_t at = m->nodes.length;
    const size_t parent = c->tree_parent;
    c->tree_parent = at - 1;
    ++c->tree_depth;
    litryn_publishing_frame f = litryn_publish_unplaced_frame(c);
    f.fit = (litryn_publishing_frame_fit){
        .wide = true, .spaced = true, .grow = LITRYN_PUBLISHING_GROW_DOWN};
    TRY(litryn_publish_fit_frame(c, &f));
    TRY(litryn_publish_declaration_origins(c, h, &f.own_origin, &f.declaration));
    if (c->tree_kind == LITRYN_PUBLISHING_OWNER_ARTWORK)
    {
        litryn_publishing_story text = repeated_story(m);
        text.body = label->body;
        TRY(litryn_publish_label_text(c, h, label, &text));
        litryn_publishing_furniture item = {
            .id = "", .outline = {.shape = SIZE_MAX, .shape_id = ""}, .fit = f.fit};
        memcpy(item.lengths, f.lengths + LITRYN_PUBLISHING_X, sizeof(item.lengths));
        memcpy(item.insets, f.lengths + LITRYN_PUBLISHING_INSET_TOP, sizeof(item.insets));
        TRY(litryn_publish_frame_id(c, litryn_authored_handle_null(), &item.id));
        TRY(artwork_frame(c, h, text, item));
    }
    else
    {
        TRY(litryn_publish_frame_id(c, litryn_authored_handle_null(), &f.own_id));
        litryn_publishing_story text = litryn_publish_frame_story(&f, label->body);
        TRY(litryn_publish_label_text(c, h, label, &text));
        TRY(litryn_publish_frame_text(c, &f, &text));
        size_t node;
        TRY(tree_node(c, h, LITRYN_PUBLISHING_NODE_FRAME, m->frames.length, f.own_id, "*id",
                      &node));
        TRY(litryn_vector_append(&m->frames, &f, 1));
    }
    --c->tree_depth;
    c->tree_parent = parent;
    litryn_publishing_node *const nodes = m->nodes.data;
    nodes[at].label = true;
    nodes[at - 1].end = at + 1;
    nodes[at - 1].leaves += nodes[at].leaves;
    return LITRYN_OK;
}

/* A use can supply Content at the written story's \\body. Keep the
 * argument's source range for the same nesting check as the story. */
static litryn_result add_placement(collector *c, const litryn_publishing_placement *row)
{
    if (!c->generating && litryn_authored_handle_is_valid(row->body))
    {
        litryn_authored_origin body;
        TRY(litryn_publish_whole(c, row->body, &body));
        TRY(litryn_vector_append(&c->use_bodies, &body, 1));
    }
    return litryn_vector_append(&c->model->placements, row, 1);
}

/* A use of a declared artwork, `\\litryn_publish_name(x: ..., y: ...){body}` (LANGUAGE §3): it
 * places the whole artwork at x and y, and its body is the text its `\\body` frames show. The
 * artwork it names is found when the graph links, and no such artwork refuses at the name.
 */
static litryn_result tree_use(collector *c, litryn_authored_handle h, const char *artwork,
                              litryn_authored_origin spelled)
{
    litryn_publishing *m = c->model;
    /* Its size is read with its inputs, once its artwork is known (litryn_publish_use_inputs). */
    const char *const names[] = {"x",         "y",     "body",  "layer",  "wrap", "wrap-gap",
                                 "wrap-side", "style", "width", "height", "id"};
    litryn_authored_handle v[11];
    for (size_t i = 0; i < 11; ++i)
    {
        v[i] = litryn_authored_handle_null();
    }
    const litryn_publishing_report before = c->report;
    const litryn_result read = litryn_publish_fields(c, h, names, 11, 0, v);
    if (read != LITRYN_OK &&
        (read != LITRYN_ERROR_INVALID_ARGUMENT || c->report.outcome == before.outcome))
    {
        return read;
    }
    litryn_publishing_placement row = {.artwork_id = "",
                                       .artwork = SIZE_MAX,
                                       .node = m->nodes.length,
                                       .use = true,
                                       .artwork_origin = spelled};
    row.body = litryn_authored_handle_null();
    row.call = h;
    if (!c->generating && !c->drawn_text)
    {
        /* Read by a tree: not a use in text (litryn_publish_text_uses). */
        TRY(litryn_vector_append(&c->model->tree_calls, &h, 1));
    }
    if (read != LITRYN_OK)
    {
        row.refused = true;
        row.refused_outcome = c->report.outcome;
        row.refused_hint = c->report.hint;
        row.refused_origin = c->report.origin;
        c->report = before;
        for (size_t i = 0; i < 11; ++i)
        {
            v[i] = litryn_authored_handle_null();
        }
        /* Its other options are its artwork's inputs, read once that is known; where it stands
         * is needed now, for the transforms of everything under it, and its wrap with it. */
        litryn_authored_node_info call;
        TRY(node(c, h, &call));
        for (size_t i = 0; i < call.entry_count; ++i)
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
            const char *key = "";
            const litryn_result named = litryn_publish_name(c, e.target, &key);
            if (named == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                c->report = before;
                continue;
            }
            TRY(named);
            for (size_t k = 0; k < 11; ++k)
            {
                if ((k < 2 || k >= 4) && !strcmp(key, names[k]))
                {
                    TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &v[k]));
                }
            }
        }
    }
    if (c->drawn_text && c->tree_depth == 0)
    {
        /* In text (litryn_publish_text_uses) its `x` and `y` are typography's nudge and its wrap
         * typography's, from where its text places the artwork holding it, which draws it at its
         * origin; a layer is no option of a use there (typography refuses it). */
        for (size_t i = 0; i < 7; ++i)
        {
            v[i] = i == 2 ? v[i] : litryn_authored_handle_null();
        }
    }
    TRY(held_copy(c->model, artwork, &row.artwork_id));
    litryn_publishing_effect effect = {
        .clip = SIZE_MAX, .clip_id = "", .mask = SIZE_MAX, .mask_id = ""};
    for (size_t i = 0; i < 2; ++i)
    {
        row.at[i] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (litryn_authored_handle_is_valid(v[i]))
        {
            TRY(litryn_publish_signed_length(c, v[i], &row.at[i]));
            TRY(litryn_publish_whole(c, v[i], &row.at_origins[i]));
            effect.has_translate = true;
        }
    }
    effect.translate[0] = row.at[0];
    effect.translate[1] = row.at[1];
    if (litryn_authored_handle_is_valid(v[8]) || litryn_authored_handle_is_valid(v[9]))
    {
        /* Scaled once its artwork's natural size is known (use_scale): a row of its own now. */
        effect.has_scale = true;
        effect.scale[0] = effect.scale[1] = (litryn_quantity_rational){1, 1, false};
    }
    if (litryn_authored_handle_is_valid(v[2]))
    {
        litryn_authored_node_info n;
        TRY(litryn_publish_kind(c, v[2], LITRYN_AUTHORED_CONTENT, &n));
        row.body = v[2];
    }
    else
    {
        TRY(litryn_publish_declaration_body(c, h, &row.body));
    }
    /* A use on a page wraps what its artwork shows there. Like its
     * other options, a wrap written wrongly refuses only once its artwork is known: a name no
     * artwork has stays an unknown name. */
    litryn_publishing_wrap wrapped;
    size_t style = SIZE_MAX;
    {
        /* Its object style gives it its wrap (an instance has no effect of its own); a style
         * naming none refuses once its artwork is known, as its wrap does. */
        const litryn_publishing_report held = c->report;
        litryn_u64 styled = 0;
        size_t objects[8];
        litryn_publish_object_stack stack;
        litryn_result read_wrap = litryn_publish_object_style(c, h, artwork, names, 8, 7, v,
                                                              &styled, NULL, objects, &stack);
        if (read_wrap == LITRYN_OK)
        {
            read_wrap = litryn_publish_styled_wrap_options(c, h, v[4], v[5], v[6], objects + 4,
                                                           litryn_publish_wrap_reaches(c), &stack,
                                                           5, &wrapped);
        }
        if (read_wrap == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome != held.outcome)
        {
            if (!row.refused)
            {
                row.refused = true;
                row.refused_outcome = c->report.outcome;
                row.refused_hint = c->report.hint;
                row.refused_origin = c->report.origin;
            }
            c->report = held;
            wrapped = (litryn_publishing_wrap){0};
        }
        else
        {
            TRY(read_wrap);
            style = stack.own;
        }
    }
    const char *name = "";
    TRY(litryn_publish_object_name(c, v[10], &name));
    size_t at;
    const litryn_result placed =
        tree_node(c, h, LITRYN_PUBLISHING_NODE_INSTANCE, m->placements.length, name, "id", &at);
    TRY(placed);
    TRY(tree_own_style(c, h, at, style));
    TRY(effect_store(m, at, &effect));
    TRY(litryn_publish_wrap_store(m, at, &wrapped));
    return add_placement(c, &row);
}

/* The `\\let` value row of a declared outline by its name, or SIZE_MAX. */
size_t litryn_publish_outline_value(const litryn_publishing *m, const char *name)
{
    const size_t at = find(&m->values, name);
    return at != SIZE_MAX && ((const litryn_publishing_value *)m->values.data)[at].kind ==
                                 LITRYN_PUBLISHING_VALUE_OUTLINE
               ? at
               : SIZE_MAX;
}

/* Every origin of a row drawn from a Lua visual is its call's: `whole` and `declaration` the
 * call, the rest empty at its start, so nothing names, locates or edits a byte of the spelling. */
static void generated_origin(litryn_authored_origin *o, litryn_authored_origin call)
{
    *o = (litryn_authored_origin){.source_entry = call.source_entry,
                                  .start = call.start,
                                  .role = o->role,
                                  .occurrence = call.occurrence};
}

#define GENERATED_ORIGINS(array, call) \
    for (size_t k_ = 0; k_ < sizeof(array) / sizeof((array)[0]); ++k_) \
    generated_origin(&(array)[k_], call)

static void generated_wrap(litryn_publishing_wrap *w, litryn_authored_origin call)
{
    generated_origin(&w->value, call);
    generated_origin(&w->binding, call);
    generated_origin(&w->gap_value, call);
    generated_origin(&w->gap_binding, call);
    generated_origin(&w->side_value, call);
    generated_origin(&w->side_binding, call);
}

static void generated_effect(litryn_publishing_effect *e, litryn_authored_origin call)
{
    litryn_authored_origin *const all[] = {
        &e->x_binding,       &e->y_binding,       &e->rotate_binding, &e->scale_binding,
        &e->skew_binding,    &e->origin_binding,  &e->matrix_binding, &e->clip_origin,
        &e->clip_binding,    &e->mask_origin,     &e->mask_binding,   &e->opacity_binding,
        &e->width_binding,   &e->height_binding,  &e->fit_binding,    &e->content_align_binding,
        &e->blend_binding,   &e->feather_binding, &e->area_origin,    &e->arrange_binding,
        &e->columns_binding, &e->rows_binding,    &e->gap_binding};
    for (size_t k = 0; k < sizeof(all) / sizeof(*all); ++k)
    {
        generated_origin(all[k], call);
    }
    GENERATED_ORIGINS(e->translate_origins, call);
    for (size_t k = 0; k < LITRYN_PUBLISHING_SHADES; ++k)
    {
        litryn_publishing_shade *s = e->shade + k;
        generated_origin(&s->paint_at, call);
        generated_origin(&s->binding, call);
        generated_origin(&s->value, call);
        GENERATED_ORIGINS(s->parts, call);
    }
}

generated_marks litryn_publish_generated_mark(const litryn_publishing *m)
{
    return (generated_marks){m->nodes.length,     m->graphics.length,       m->images.length,
                             m->shapes.length,    m->value_bindings.length, m->warnings.length,
                             m->placements.length};
}

/* What a Lua visual's spelling added: located at its call, read-only; it reads no shared value
 * the editor could relate to a field of the document, so its bindings go. */
litryn_result litryn_publish_generated_rows(collector *c, generated_marks from,
                                            litryn_authored_origin call)
{
    litryn_publishing *m = c->model;
    litryn_publishing_node *nodes = m->nodes.data;
    for (size_t i = from.nodes; i < m->nodes.length; ++i)
    {
        nodes[i].generated = true;
        nodes[i].whole = nodes[i].declaration = call;
        generated_origin(&nodes[i].id_origin, call);
        generated_origin(&nodes[i].body, call);
        nodes[i].own_style = 0;
        generated_origin(&nodes[i].style_binding, call);
        generated_origin(&nodes[i].style_value, call);
        if (nodes[i].effect)
        {
            generated_effect((litryn_publishing_effect *)m->effects.data + nodes[i].effect - 1,
                             call);
        }
        /* Its wrap's origins too, written or not: a row of its own (few nodes are generated). */
        if (!nodes[i].wrap)
        {
            TRY(litryn_vector_append(&m->wraps, &no_wrap, 1));
            nodes[i].wrap = m->wraps.length;
        }
        generated_wrap((litryn_publishing_wrap *)m->wraps.data + nodes[i].wrap - 1, call);
    }
    litryn_publishing_graphic *graphics = m->graphics.data;
    for (size_t i = from.graphics; i < m->graphics.length; ++i)
    {
        litryn_publishing_graphic *g = graphics + i;
        g->whole = g->declaration = call;
        generated_origin(&g->overprint_value, call);
        generated_origin(&g->overprint_binding, call);
        generated_origin(&g->name, call);
        generated_origin(&g->color_value, call);
        generated_origin(&g->stroke_value, call);
        GENERATED_ORIGINS(g->origins, call);
        /* Its stroke's and corner's origins too, written or not: rows of their own, as its
         * wrap's. */
        if (!g->line_part)
        {
            TRY(litryn_publish_part_row(&m->line_parts, &no_line_part, &no_line_part,
                                        sizeof(no_line_part), true, &g->line_part));
        }
        if (!g->corner_part)
        {
            TRY(litryn_publish_part_row(&m->corner_parts, &no_corner_part, &no_corner_part,
                                        sizeof(no_corner_part), true, &g->corner_part));
        }
        litryn_publishing_line_part *line =
            (litryn_publishing_line_part *)m->line_parts.data + g->line_part - 1;
        litryn_publishing_corner_part *corner =
            (litryn_publishing_corner_part *)m->corner_parts.data + g->corner_part - 1;
        GENERATED_ORIGINS(line->bindings, call);
        GENERATED_ORIGINS(line->parts, call);
        generated_origin(&corner->value, call);
        GENERATED_ORIGINS(corner->bindings, call);
        GENERATED_ORIGINS(corner->parts, call);
        if (!g->wrap) /* Its wrap's origins too, written or not, as a node's. */
        {
            TRY(litryn_vector_append(&m->wraps, &no_wrap, 1));
            g->wrap = m->wraps.length;
        }
        generated_wrap((litryn_publishing_wrap *)m->wraps.data + g->wrap - 1, call);
    }
    litryn_publishing_image *images = m->images.data;
    for (size_t i = from.images; i < m->images.length; ++i)
    {
        litryn_publishing_image *g = images + i;
        g->whole = g->declaration = call;
        generated_origin(&g->file, call);
        generated_origin(&g->pin, call);
        generated_origin(&g->pin_binding, call);
        GENERATED_ORIGINS(g->origins, call);
        GENERATED_ORIGINS(g->bindings, call);
        generated_wrap(&g->wrap, call);
    }
    litryn_publishing_shape *shapes = m->shapes.data;
    for (size_t i = from.shapes; i < m->shapes.length; ++i)
    {
        shapes[i].whole = shapes[i].declaration = call;
        generated_origin(&shapes[i].id_origin, call);
        generated_origin(&shapes[i].use_origin, call);
        GENERATED_ORIGINS(shapes[i].origins, call);
    }
    /* A use's: its artwork named, where it stands read; its call is the spelling's, which
     * litryn_publish_generated_use_inputs reads again for its inputs once its artwork is known. */
    litryn_publishing_placement *placements = m->placements.data;
    for (size_t i = from.placements; i < m->placements.length; ++i)
    {
        litryn_publishing_placement *p = placements + i;
        p->artwork_origin = p->refused_origin = call;
        p->options = (litryn_authored_origin){0}; /* No option list the editor may write. */
        GENERATED_ORIGINS(p->at_origins, call);
        p->call = p->body = litryn_authored_handle_null();
    }
    m->value_bindings.length = from.value_bindings;
    litryn_publishing_warning *warnings = m->warnings.data;
    for (size_t i = from.warnings; i < m->warnings.length; ++i)
    {
        warnings[i].origin = call;
    }
    return LITRYN_OK;
}

/* Whether `name` is a `returns: visual` command's, the document's or a library's by its qualified
 * name (`\\house.bar`), with its manifest entry. */
litryn_result litryn_publish_visual_entry(collector *c, const char *name,
                                          litryn_command_manifest_entry *entry, bool *visual)
{
    size_t use;
    *visual = litryn_publishing_command_named(c->model, NULL, name, entry, &use) &&
              entry->returns == LITRYN_COMMAND_RETURNS_VISUAL;
    return LITRYN_OK;
}

/* A call of a `\\command` returning a visual, among a body's children (LANGUAGE §9): drawn as
 * a group holding the visual its Lua returned, whose spelling is read here as source is, by the
 * same readers; the group and all it holds are the call's, read-only (`generated`). Without the
 * visual yet, the call is a miss and the group stands empty, as a Lua value's stand-in does.
 * `*drawn` is false for a name no such command has. */
static litryn_result tree_visual(collector *c, litryn_authored_handle h, const char *name,
                                 litryn_authored_origin here, bool *drawn)
{
    *drawn = false;
    litryn_publishing *m = c->model;
    if (c->generating)
    {
        return LITRYN_OK;
    }
    litryn_command_manifest_entry entry;
    TRY(litryn_publish_visual_entry(c, name, &entry, drawn));
    if (!*drawn)
    {
        return LITRYN_OK;
    }
    /* Read by a tree: not a picture in text (litryn_publish_drawn_pictures). */
    TRY(litryn_vector_append(&c->model->tree_calls, &h, 1));
    if (!entry.has_body)
    {
        return hinted(c, here, LITRYN_PUBLISHING_HINT_COMMAND_KIND);
    }
    litryn_command_value_report report;
    const litryn_quantity_names names = {c, litryn_publish_argument_name,
                                         litryn_publish_argument_call};
    ++c->calls_open;
    const litryn_result evaluated = litryn_publish_call_value(
        c->model, m->source, m->id, c->authored, h, &names, &c->budget, true, &report);
    --c->calls_open;
    TRY(evaluated);
    if (report.outcome == LITRYN_COMMAND_VALUE_LUA_INPUT)
    {
        return hinted(c, here, LITRYN_PUBLISHING_HINT_LUA_ARGUMENT);
    }
    if (report.outcome != LITRYN_COMMAND_VALUE_LUA || !report.visual)
    {
        litryn_command_binding_destroy(report.bound);
        return litryn_publish_call_refused(c, &report, here);
    }
    if (!c->lua && c->module && c->tree_kind == LITRYN_PUBLISHING_OWNER_ARTWORK)
    {
        /* A library's artwork: the document using it runs the call, as its own (LANGUAGE §7). */
        litryn_command_binding_destroy(report.bound);
        const generated_marks from = litryn_publish_generated_mark(m);
        size_t at;
        TRY(tree_node(c, h, LITRYN_PUBLISHING_NODE_GROUP, SIZE_MAX, "", "", &at));
        return litryn_publish_generated_rows(c, from, here);
    }
    if (!c->lua)
    {
        litryn_command_binding_destroy(report.bound);
        return hinted(c, here,
                      c->module ? LITRYN_PUBLISHING_HINT_LUA_LIBRARY
                                : LITRYN_PUBLISHING_HINT_LUA_TRUST);
    }
    size_t found;
    TRY(litryn_publish_lua_lookup(c, h, here, report.bound,
                                  (litryn_publishing_lua_miss){.visual = true}, &found));
    const lua_entry *e = (const lua_entry *)c->lua->entries.data + found;
    const generated_marks from = litryn_publish_generated_mark(m);
    size_t at;
    TRY(tree_node(c, h, LITRYN_PUBLISHING_NODE_GROUP, SIZE_MAX, "", "", &at));
    if (e->answer == LUA_PENDING)
    {
        if (!c->lua_missed)
        {
            c->lua_missed = true;
            c->lua_miss = here;
        }
        if (c->lua->stand_ins)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_NEEDS_TRUST, here));
        }
        return litryn_publish_generated_rows(c, from, here);
    }
    litryn_library_fragment fragment;
    TRY(litryn_library_fragment_parse(m->allocator,
                                      (const unsigned char *)c->lua->texts.data + e->text,
                                      e->text_length, (litryn_source_id){0x76697375u}, &fragment));
    litryn_authored_handle root = litryn_authored_handle_null();
    litryn_result read = fragment.valid
                             ? litryn_authored_result_root_content(fragment.authored, &root)
                             : LITRYN_ERROR_INVALID_ARGUMENT;
    /* Read as source is, under the spelling's own Source; every row it adds is then the call's. */
    const litryn_authored_result *authored = c->authored;
    const litryn_source *source = m->source;
    const litryn_authored_result *association = m->authored;
    const litryn_source_id id = m->id;
    const litryn_u64 revision = m->revision;
    const size_t parent = c->tree_parent;
    if (read == LITRYN_OK)
    {
        c->authored = m->authored = fragment.authored;
        m->source = fragment.source;
        m->id = (litryn_source_id){0x76697375u};
        m->revision = litryn_source_revision(fragment.source);
        c->generating = true;
        c->tree_parent = at;
        ++c->tree_depth;
        read = tree_children(c, root);
        --c->tree_depth;
        c->generating = false;
        c->tree_parent = parent;
        c->authored = authored;
        m->authored = association;
        m->source = source;
        m->id = id;
        m->revision = revision;
    }
    if (read == LITRYN_OK && from.placements < m->placements.length)
    {
        /* Its uses' inputs are read once their artworks are known, in this spelling. */
        read = litryn_vector_reserve(
            &c->generated_uses, c->generated_uses.length + m->placements.length - from.placements);
        if (read == LITRYN_OK)
        {
            read = litryn_vector_append(&c->fragments, &fragment, 1);
        }
        if (read == LITRYN_OK)
        {
            const litryn_publishing_placement *rows = m->placements.data;
            for (size_t p = from.placements; p < m->placements.length; ++p)
            {
                const generated_use use = {p, c->fragments.length - 1, rows[p].call,
                                           (litryn_source_id){0x76697375u}};
                (void)litryn_vector_append(&c->generated_uses, &use, 1); /* Reserved. */
            }
            fragment = (litryn_library_fragment){0};
        }
    }
    litryn_library_fragment_destroy(&fragment);
    if (read == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* Refused where the visual is drawn: at the call, with the reader's reason. */
        c->report.origin = here;
        if (c->report.outcome == LITRYN_PUBLISHING_READY)
        {
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_LUA_FAILED);
        }
        return read;
    }
    TRY(read);
    litryn_publishing_node *nodes = m->nodes.data;
    nodes[at].end = m->nodes.length;
    for (size_t i = at + 1; i < nodes[at].end; ++i)
    {
        if (nodes[i].parent == at)
        {
            nodes[at].leaves += nodes[i].leaves;
        }
    }
    return litryn_publish_generated_rows(c, from, here);
}

litryn_result litryn_publish_tree_child(collector *c, litryn_authored_handle h)
{
    litryn_publishing *m = c->model;
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    litryn_authored_node_info info;
    TRY(node(c, h, &info));
    const char *command = "";
    bool simple = false;
    bool qualified = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        if (simple && !built_in_command(command))
        {
            /* In a library's artwork, `\\dot` is the library's `\\house.dot`. */
            TRY(litryn_publish_library_declared(c, h, &command));
            simple = !strchr(command, '.');
            qualified = !simple;
        }
        if (!simple && !qualified)
        {
            /* A library's outline is drawn by its qualified name, `\\house.lens(x: 5mm)`; a
             * library's visual command by its own, `\\house.bar(w: 5mm)`; a library's artwork is
             * placed by its own, `\\house.header(x: 1in)`. */
            TRY(litryn_publish_qualified_call(c, h, &command, &qualified));
        }
    }
    if (!simple && !qualified)
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_TREE_CHILD);
    }
    c->report.origin = spelled;
    if (c->skip_pages && c->tree_depth == 0 && !strcmp(command, "page"))
    {
        return LITRYN_OK; /* A spread's page: read as a page of its own. */
    }
    if (!strcmp(command, "frame") && c->tree_kind == LITRYN_PUBLISHING_OWNER_ARTWORK)
    {
        return artwork_text(c, h);
    }
    if (!strcmp(command, "group"))
    {
        return tree_group(c, h);
    }
    const litryn_built_in_command *built_in =
        simple ? litryn_command_find((const unsigned char *)command, strlen(command)) : NULL;
    if (built_in && !((unsigned)built_in->stands & (unsigned)LITRYN_HOLDS_OBJECTS))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_COMMAND_PLACE); /* In what Lua made. */
    }
    const bool is_frame = !strcmp(command, "frame");
    /* A declared outline written as a command draws it (LANGUAGE §3). */
    litryn_publish_asks_value(c, command, strlen(command));
    const size_t outline =
        litryn_publish_drawn_name(command) ? SIZE_MAX : litryn_publish_outline_value(m, command);
    const bool is_graphic = litryn_publish_drawn_name(command) || outline != SIZE_MAX;
    if (!is_frame && !is_graphic && strcmp(command, "image"))
    {
        bool drawn = false;
        TRY(tree_visual(c, h, command, spelled, &drawn));
        if (drawn)
        {
            return LITRYN_OK;
        }
        return tree_use(c, h, command, spelled);
    }
    litryn_vector *rows = is_frame ? &m->frames : is_graphic ? &m->graphics : &m->images;
    const size_t row = rows->length;
    size_t style = SIZE_MAX;
    litryn_publish_label label = {.body = litryn_authored_handle_null()};
    TRY(is_frame     ? litryn_publish_frame(c, h, &style)
        : is_graphic ? litryn_publish_graphic(c, h, command, outline, &style, &label)
                     : litryn_publish_image(c, h, &style));
    const char *id = row_id(rows, row);
    size_t at;
    const litryn_publishing_effect effect = c->leaf_effect;
    TRY(tree_node(c, h,
                  is_frame     ? LITRYN_PUBLISHING_NODE_FRAME
                  : is_graphic ? LITRYN_PUBLISHING_NODE_GRAPHIC
                               : LITRYN_PUBLISHING_NODE_IMAGE,
                  row, id, is_frame || (is_graphic && outline == SIZE_MAX) ? "*id" : "id", &at));
    TRY(tree_own_style(c, h, at, style));
    TRY(effect_store(m, at, &effect));
    return litryn_authored_handle_is_valid(label.body) ? line_label(c, h, &label) : LITRYN_OK;
}

/* Where left-out `h` stood in the tree being collected, when that is a declared page's. */
static litryn_result left_out_stood(collector *c, litryn_authored_handle h)
{
    if (c->tree_kind != LITRYN_PUBLISHING_OWNER_PAGE)
    {
        return LITRYN_OK;
    }
    const left_out_place place = {h, c->tree_owner, c->tree_parent};
    return litryn_vector_append(&c->left_out_places, &place, 1);
}

/* Child `h` of a tree's body, or where it stood. */
static litryn_result tree_child(collector *c, litryn_authored_handle h, size_t i)
{
    (void)i;
    return omitted(c, h) ? left_out_stood(c, h) : litryn_publish_tree_child(c, h);
}

static litryn_result tree_children(collector *c, litryn_authored_handle body)
{
    if (!litryn_authored_handle_is_valid(body))
    {
        return LITRYN_OK;
    }
    body_parts parts = {.body = body};
    TRY(litryn_publish_next_part(c, &parts));
    while (litryn_authored_handle_is_valid(parts.part))
    {
        TRY(litryn_publish_node_unit(c, tree_child, parts.part, parts.child));
        TRY(litryn_publish_next_part(c, &parts));
    }
    return LITRYN_OK;
}

/* Entry `h` of a decorations list, its artwork on the owner's pages `on`: a use of it with no
 * source call of its own, an instance node with no id whose origin is the name in the list, so no
 * planner targets it. */
static litryn_result decoration(collector *c, litryn_authored_handle h, size_t on)
{
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    litryn_publishing *m = c->model;
    litryn_publishing_placement row = {
        .artwork_id = "", .artwork = SIZE_MAX, .node = m->nodes.length};
    row.body = row.call = litryn_authored_handle_null();
    /* An entry is the artwork's name, or a call of it giving inputs and a body:
     * `[\\header(tone: 1in){Results}]` (LANGUAGE §7). */
    litryn_authored_node_info entry;
    TRY(node(c, h, &entry));
    if (entry.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        bool simple = false, qualified = false;
        TRY(litryn_publish_simple_name(c, h, &row.artwork_id, &simple));
        TRY(litryn_publish_whole(c, h, &row.artwork_origin));
        if (!simple)
        {
            /* A library's artwork, `[\\house.folio{Field Notes}]`. */
            TRY(litryn_publish_qualified_call(c, h, &row.artwork_id, &qualified));
        }
        if (!simple && !qualified)
        {
            return hinted(c, row.artwork_origin, LITRYN_PUBLISHING_HINT_DECORATION_KEY);
        }
        row.call = h;
        TRY(litryn_vector_append(&c->model->tree_calls, &h, 1)); /* Not in text. */
        TRY(litryn_publish_declaration_body(c, h, &row.body));
        litryn_authored_origin spelled;
        TRY(litryn_publish_declaration_origins(c, h, &row.options, &spelled));
    }
    else
    {
        TRY(litryn_publish_qualified_symbol(c, h, &row.artwork_id)); /* `house.folio` too. */
        TRY(litryn_publish_whole(c, h, &row.artwork_origin));
    }
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
    const litryn_publishing_node shown = {.id = "",
                                          .kind = LITRYN_PUBLISHING_NODE_INSTANCE,
                                          .owner = c->tree_owner,
                                          .parent = SIZE_MAX,
                                          .depth = 0,
                                          .object = m->placements.length,
                                          .leaves = 1,
                                          .on = (litryn_publishing_pages_on)on,
                                          .world = litryn_affine_identity(),
                                          .content = litryn_affine_identity(),
                                          .end = m->nodes.length + 1,
                                          .whole = row.artwork_origin,
                                          .declaration = row.artwork_origin};
    TRY(litryn_vector_append(&m->nodes, &shown, 1));
    return add_placement(c, &row);
}

static litryn_result decoration_list(collector *c, litryn_authored_handle list,
                                     litryn_publishing_pages_on on)
{
    bool none;
    TRY(litryn_publish_none_value(c, list, &none));
    if (none)
    {
        return LITRYN_OK;
    }
    litryn_authored_list items;
    TRY(litryn_publish_list(c, list, &items));
    for (size_t i = 0; i < items.count; ++i)
    {
        litryn_authored_handle h;
        TRY(litryn_authored_list_item(c->authored, &items, i, &h));
        TRY(litryn_publish_node_unit(c, decoration, h, on));
    }
    return LITRYN_OK;
}

/* `decorations:` (LANGUAGE §7): whole artworks painted on the owner's pages before its own
 * content, in list order, or `none`. A list is every page; a record names pages by key: `first`
 * (where a flow or a `break-before` starts a page), `left` and `right` (with a binding) and `rest`.
 */
enum decoration_key
{
    KEY_FIRST,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_REST,
    KEY_COUNT
};

/* Read one `decorations:` value, or with `text` one `header:` or `footer:`, into its keys: any
 * value but a record sets every key, a record the keys it names. `own` says it is written on this
 * owner, where an unknown or inapplicable key refuses; an inherited one that does not apply
 * (`first` on a designed page) is simply not used. */
static litryn_result decoration_keys(collector *c, litryn_authored_handle value, bool own,
                                     bool text, litryn_authored_handle keys[KEY_COUNT])
{
    static const char *const names[KEY_COUNT] = {"first", "left", "right", "rest"};
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        for (size_t k = 0; k < KEY_COUNT; ++k)
        {
            keys[k] = value;
        }
        return LITRYN_OK;
    }
    const bool flow = c->tree_kind == LITRYN_PUBLISHING_OWNER_FLOW;
    bool seen[KEY_COUNT] = {false};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_handle held;
        TRY(litryn_authored_result_entry(c->authored, value, i, &entry));
        if (omitted(c, entry.target))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(litryn_publish_binding_value(c, entry, LITRYN_AUTHORED_ENTRY_FIELD, &held));
        const char *key = "";
        TRY(litryn_publish_name(c, entry.target, &key));
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, entry.target, &spelled));
        size_t k = 0;
        while (k < KEY_COUNT && strcmp(key, names[k]))
        {
            ++k;
        }
        const bool sided = k == KEY_LEFT || k == KEY_RIGHT;
        if (k == KEY_FIRST && !flow && own)
        {
            return hinted(c, spelled,
                          text ? LITRYN_PUBLISHING_HINT_MARGIN_TEXT
                               : LITRYN_PUBLISHING_HINT_DECORATION_FIRST);
        }
        if (k == KEY_COUNT || seen[k] || (sided && !c->model->binding))
        {
            return hinted(c, spelled,
                          text ? LITRYN_PUBLISHING_HINT_MARGIN_TEXT
                               : LITRYN_PUBLISHING_HINT_DECORATION_KEY);
        }
        seen[k] = true;
        keys[k] = held;
    }
    return LITRYN_OK;
}

/* One slot of a written header or footer: none, text in braces (the origin between them), or
 * another value. */
static litryn_result margin_slot(collector *c, litryn_authored_handle value, bool footer,
                                 unsigned char *kind, litryn_authored_origin *text,
                                 const char **spelled)
{
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    litryn_authored_origin whole;
    TRY(litryn_publish_whole(c, value, &whole));
    *kind = n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL ? LITRYN_PUBLISHING_MARGIN_NONE
            : n.kind == LITRYN_AUTHORED_CONTENT_VALUE && whole.length >= 2
                ? LITRYN_PUBLISHING_MARGIN_TEXT
                : LITRYN_PUBLISHING_MARGIN_OTHER;
    *spelled = "";
    if (*kind != LITRYN_PUBLISHING_MARGIN_TEXT)
    {
        return LITRYN_OK;
    }
    /* The declaration belongs to the graph even when every page overrides it.
     * Its placement sorts after the uses of the same value. */
    const margin_text_use declaration = {
        .value = value, .written = whole, .placement = SIZE_MAX, .footer = footer};
    TRY(litryn_vector_append(&c->model->margin_text_uses, &declaration, 1));
    *text = whole;
    ++text->start;
    text->length -= 2;
    litryn_publishing *m = c->model;
    if (text->length == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t size = text->length + 1;
    char *bytes = NULL;
    TRY(litryn_allocate(m->allocator, size, 1, (void **)&bytes));
    litryn_result r =
        litryn_authored_result_copy_origin(c->authored, text, m->id, m->source, bytes);
    bytes[text->length] = 0;
    if (r == LITRYN_OK && strlen(bytes) != text->length)
    {
        *kind = LITRYN_PUBLISHING_MARGIN_OTHER;
        *text = (litryn_authored_origin){0};
    }
    else if (r == LITRYN_OK)
    {
        const char *parts[] = {bytes};
        r = litryn_publish_held_join(m, parts, 1, spelled);
    }
    litryn_deallocate(m->allocator, bytes, size, 1);
    return r;
}

litryn_result litryn_publish_margin_written(collector *c, litryn_authored_handle value, bool footer,
                                            litryn_publishing_margin_written *out)
{
    *out = (litryn_publishing_margin_written){.spelled = {"", "", "", "", ""}};
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_whole(c, value, &out->value));
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    if (n.kind != LITRYN_AUTHORED_RECORD)
    {
        return margin_slot(c, value, footer, &out->kinds[0], &out->texts[0], &out->spelled[0]);
    }
    static const char *const names[KEY_COUNT] = {"first", "left", "right", "rest"};
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        litryn_authored_handle held;
        TRY(litryn_authored_result_entry(c->authored, value, i, &entry));
        if (omitted(c, entry.target))
        {
            continue;
        }
        TRY(litryn_publish_binding_value(c, entry, LITRYN_AUTHORED_ENTRY_FIELD, &held));
        const char *key = "";
        TRY(litryn_publish_name(c, entry.target, &key));
        for (size_t k = 0; k < KEY_COUNT; ++k)
        {
            if (!strcmp(key, names[k]) && !out->kinds[k + 1])
            {
                TRY(margin_slot(c, held, footer, &out->kinds[k + 1], &out->texts[k + 1],
                                &out->spelled[k + 1]));
            }
        }
    }
    return LITRYN_OK;
}

/* The pages each key's value is for, one level over another (LANGUAGE §4 rule 6, §7): a record
 * merges the keys it names and any other value replaces every key. For each page the most
 * specific key wins: `first` where a flow or a `break-before` starts a page, then `left` or
 * `right` by side, then `rest`. A value held by several keys is for all their pages: `on` is zero
 * at the others. `own` says the last level is written on this owner. */
static litryn_result keyed_pages(collector *c, const litryn_authored_handle *levels, size_t count,
                                 bool own, bool text, litryn_authored_handle keys[KEY_COUNT],
                                 unsigned on[KEY_COUNT], unsigned char from[KEY_COUNT])
{
    for (size_t k = 0; k < KEY_COUNT; ++k)
    {
        keys[k] = litryn_authored_handle_null();
        on[k] = 0;
        from[k] = 0;
    }
    for (size_t level = 0; level < count; ++level)
    {
        if (!litryn_authored_handle_is_valid(levels[level]))
        {
            continue;
        }
        litryn_authored_handle before[KEY_COUNT];
        memcpy(before, keys, sizeof(before));
        TRY(decoration_keys(c, levels[level], own && level + 1 == count, text, keys));
        /* Where each key's value is written: its level, and the value whole or its key. */
        litryn_authored_node_info n;
        TRY(node(c, levels[level], &n));
        for (size_t k = 0; k < KEY_COUNT; ++k)
        {
            from[k] = litryn_authored_handle_equal(before[k], keys[k])
                          ? from[k]
                          : (unsigned char)(1u + level * LITRYN_PUBLISHING_MARGIN_SLOTS +
                                            (n.kind == LITRYN_AUTHORED_RECORD ? 1u + k : 0u));
        }
    }
    /* Each key, most specific first, takes the page classes no earlier key took. */
    static const unsigned classes[KEY_COUNT] = {
        LITRYN_PUBLISHING_PAGES_FIRST, LITRYN_PUBLISHING_PAGES_LEFT, LITRYN_PUBLISHING_PAGES_RIGHT,
        LITRYN_PUBLISHING_PAGES_ALL};
    unsigned taken = 0;
    for (size_t k = 0; k < KEY_COUNT; ++k)
    {
        if (!litryn_authored_handle_is_valid(keys[k]))
        {
            continue;
        }
        size_t held = 0;
        while (!litryn_authored_handle_equal(keys[held], keys[k]))
        {
            ++held;
        }
        on[held] |= classes[k] & ~taken;
        taken |= classes[k];
    }
    return LITRYN_OK;
}

/* An owner's decorations: its own `decorations:` over the inherited one, each list painted once,
 * on all its pages (keyed_pages). */
static litryn_result decorate(collector *c, litryn_authored_handle own,
                              litryn_authored_handle inherited)
{
    const litryn_authored_handle levels[] = {inherited, own};
    litryn_authored_handle keys[KEY_COUNT];
    unsigned on[KEY_COUNT];
    unsigned char from[KEY_COUNT];
    TRY(keyed_pages(c, levels, 2, !c->borrowed_decorations, false, keys, on, from));
    for (size_t k = 0; k < KEY_COUNT; ++k)
    {
        if (on[k])
        {
            TRY(decoration_list(c, keys[k], on[k]));
        }
    }
    return LITRYN_OK;
}

/* An owner's headers, or its footers, after its decorations (LANGUAGE §7 "Headers and footers"):
 * a decoration each, of an unnamed artwork holding its text that litryn_publish_margin_texts
 * draws once every owner is read. `none` shows none. */
static litryn_result margin_text(collector *c, const litryn_authored_handle *levels, bool footer)
{
    litryn_publishing *m = c->model;
    litryn_authored_handle keys[KEY_COUNT];
    unsigned on[KEY_COUNT];
    unsigned char from[KEY_COUNT];
    TRY(keyed_pages(c, levels, LITRYN_MARGIN_TEXT_LEVELS, true, true, keys, on, from));
    /* Which level and slot each class of the owner's pages shows, `none` among them, each key
     * taking the classes no more specific key took (keyed_pages). */
    static const unsigned classes[KEY_COUNT] = {
        LITRYN_PUBLISHING_PAGES_FIRST, LITRYN_PUBLISHING_PAGES_LEFT, LITRYN_PUBLISHING_PAGES_RIGHT,
        LITRYN_PUBLISHING_PAGES_ALL};
    unsigned char *classed =
        ((litryn_publishing_owner *)m->owners.data)[c->tree_owner].margin_shown[footer];
    unsigned taken = 0;
    for (size_t k = 0; k < KEY_COUNT; ++k)
    {
        for (unsigned bit = 0; from[k] && bit < 6; ++bit)
        {
            classed[bit] = (classes[k] & ~taken) >> bit & 1u ? from[k] : classed[bit];
        }
        taken |= from[k] ? classes[k] : 0u;
    }
    for (size_t k = 0; k < KEY_COUNT; ++k)
    {
        if (!on[k])
        {
            continue;
        }
        litryn_authored_node_info value;
        litryn_authored_origin spelled;
        TRY(node(c, keys[k], &value));
        TRY(litryn_publish_whole(c, keys[k], &spelled));
        if (value.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
        {
            continue; /* none. */
        }
        if (value.kind != LITRYN_AUTHORED_CONTENT_VALUE)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_MARGIN_TEXT);
        }
        const margin_text_use use = {.value = keys[k],
                                     .written = spelled,
                                     .placement = m->placements.length,
                                     .footer = footer};
        TRY(litryn_vector_append(&c->model->margin_text_uses, &use, 1));
        litryn_publishing_placement row = {.artwork_id = "",
                                           .artwork = SIZE_MAX,
                                           .node = m->nodes.length,
                                           .artwork_origin = spelled};
        row.body = row.call = litryn_authored_handle_null();
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        const litryn_publishing_node shown = {.id = "",
                                              .kind = LITRYN_PUBLISHING_NODE_INSTANCE,
                                              .owner = c->tree_owner,
                                              .parent = SIZE_MAX,
                                              .depth = 0,
                                              .object = m->placements.length,
                                              .leaves = 1,
                                              .on = on[k],
                                              .margin_text = true,
                                              .world = litryn_affine_identity(),
                                              .content = litryn_affine_identity(),
                                              .end = m->nodes.length + 1,
                                              .whole = spelled,
                                              .declaration = spelled};
        TRY(litryn_vector_append(&m->nodes, &shown, 1));
        TRY(litryn_vector_append(&m->placements, &row, 1));
    }
    return LITRYN_OK;
}

/* By where each text is written, which numbers them: a node's own number says when it was made. */
static int margin_text_order(const void *a, const void *b)
{
    const margin_text_use *x = a;
    const margin_text_use *y = b;
    if (x->written.source_entry != y->written.source_entry)
    {
        return x->written.source_entry < y->written.source_entry ? -1 : 1;
    }
    if (x->written.start != y->written.start)
    {
        return x->written.start < y->written.start ? -1 : 1;
    }
    if (x->value.index != y->value.index)
    {
        return x->value.index < y->value.index ? -1 : 1;
    }
    return x->placement < y->placement ? -1 : x->placement > y->placement;
}

static litryn_result margin_texts(collector *c, const margin_text_use *uses, size_t count)
{
    litryn_publishing *m = c->model;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    const char *id = "";
    size_t made[2] = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const bool footer = uses[i].footer;
        if (!i || !litryn_authored_handle_equal(uses[i].value, uses[i - 1].value))
        {
            /* Its id, which no source can spell, is its own among the document's artworks. */
            TRY(litryn_publish_held_numbered(m, footer ? "@footer" : "@header", ++made[footer],
                                             &id));
            static const litryn_publishing_story_look looks[] = {
                {"header", {17, 20}, LITRYN_TAB_LIST_EQUATION, true},
                {"footer", {17, 20}, LITRYN_TAB_LIST_EQUATION, true}};
            litryn_publishing_story story = repeated_story(m);
            story.look = &looks[footer ? 1 : 0];
            const char *parts[] = {"/", id, "/", id};
            TRY(litryn_publish_held_join(m, parts, 4, &story.id));
            TRY(litryn_authored_result_child(c->authored, uses[i].value, 0, &story.body));
            TRY(litryn_publish_whole(c, uses[i].value, &story.whole));
            story.declaration = story.whole;
            TRY(litryn_publish_text_wrapper(c, &story));
            TRY(litryn_vector_append(&m->stories, &story, 1));
            if (uses[i].placement == SIZE_MAX)
            {
                continue;
            }
            litryn_publishing_furniture item = {
                .id = id,
                .outline.shape_id = "",
                .lengths = {zero, zero, one, one}, /* Each page's own (litryn_publish_area_rows). */
                .insets = {zero, zero, zero, zero},
                .story = m->stories.length - 1,
                .margin_text =
                    footer ? LITRYN_PUBLISHING_FOOTER_TEXT : LITRYN_PUBLISHING_HEADER_TEXT,
                .area = footer ? LITRYN_PUBLISHING_AREA_FOOTER : LITRYN_PUBLISHING_AREA_HEADER,
                .vertical_align =
                    footer ? LITRYN_PUBLISHING_ALIGN_TOP : LITRYN_PUBLISHING_ALIGN_BOTTOM,
                .node = m->nodes.length};
            const litryn_publishing_owner owner = {.id = id,
                                                   .drawn = "",
                                                   .kind = LITRYN_PUBLISHING_OWNER_ARTWORK,
                                                   .sequence = SIZE_MAX,
                                                   .first = m->nodes.length,
                                                   .end = m->nodes.length + 1,
                                                   .whole = story.whole,
                                                   .declaration = story.whole,
                                                   .body = story.whole};
            const litryn_publishing_node text = {.id = item.id,
                                                 .kind = LITRYN_PUBLISHING_NODE_TEXT,
                                                 .owner = m->owners.length,
                                                 .parent = SIZE_MAX,
                                                 .object = m->furniture.length,
                                                 .leaves = 1,
                                                 .world = litryn_affine_identity(),
                                                 .content = litryn_affine_identity(),
                                                 .end = m->nodes.length + 1,
                                                 .whole = story.whole,
                                                 .declaration = story.whole,
                                                 .body = story.whole};
            TRY(litryn_vector_append(&m->owners, &owner, 1));
            TRY(litryn_vector_append(&m->furniture, &item, 1));
            TRY(litryn_vector_append(&m->nodes, &text, 1));
        }
        if (uses[i].placement != SIZE_MAX)
        {
            ((litryn_publishing_placement *)m->placements.data)[uses[i].placement].artwork =
                m->owners.length - 1;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_margin_texts(collector *c)
{
    litryn_vector uses;
    litryn_result r = litryn_publish_sorted(&c->model->margin_text_uses, margin_text_order, &uses);
    r = r == LITRYN_OK ? margin_texts(c, uses.data, uses.length) : r;
    litryn_vector_destroy(&uses);
    return r;
}

/* Registers one ordered body and collects it. Page ownership is containment: objects in
 * it take `id` (and a block's number), and there is no other way to name a page. */
litryn_result litryn_publish_tree_owner(collector *c, litryn_publishing_owner owner, const char *id,
                                        unsigned number, litryn_authored_handle body)
{
    litryn_publishing *m = c->model;
    TRY(held_copy(m, id, &owner.id));
    owner.first = owner.end = m->nodes.length;
    const size_t at = m->owners.length;
    TRY(litryn_vector_append(&m->owners, &owner, 1));
    c->tree_owner = at;
    c->tree_parent = SIZE_MAX;
    c->tree_depth = 0;
    c->tree_kind = owner.kind;
    c->tree_page = ((const litryn_publishing_owner *)m->owners.data)[at].id;
    c->tree_number = number;
    const litryn_authored_handle decorations = c->decorations;
    const litryn_authored_handle inherited = c->inherited_decorations;
    c->decorations = litryn_authored_handle_null();
    c->inherited_decorations = litryn_authored_handle_null();
    if (litryn_authored_handle_is_valid(decorations) || litryn_authored_handle_is_valid(inherited))
    {
        const litryn_result decorated = decorate(c, decorations, inherited);
        c->borrowed_decorations = false;
        TRY(decorated);
    }
    c->borrowed_decorations = false;
    for (unsigned footer = 0; footer < 2; ++footer)
    {
        litryn_authored_handle levels[LITRYN_MARGIN_TEXT_LEVELS];
        for (size_t level = 0; level < LITRYN_MARGIN_TEXT_LEVELS; ++level)
        {
            levels[level] = c->margin_texts[level][footer];
            c->margin_texts[level][footer] = litryn_authored_handle_null();
        }
        TRY(margin_text(c, levels, footer));
    }
    const size_t content = m->nodes.length;
    TRY(tree_children(c, body));
    /* A page's or artwork's children follow the declared layer order, content without `layer:`
     * counting as the default layer where it stands (LANGUAGE §7). */
    const litryn_publishing_node *rows = m->nodes.data;
    const size_t noted = c->builds->noted;
    size_t reached = 0;
    for (size_t top = content; m->document_layers.length && top < m->nodes.length;
         top = rows[top].end)
    {
        const size_t layer = layer_of(m, rows[top].layer);
        if (layer < reached)
        {
            TRY(litryn_publish_past(c, hinted(c, rows[top].whole, LITRYN_PUBLISHING_HINT_LAYERS)));
            continue;
        }
        reached = layer;
    }
    TRY(litryn_publish_settled(c, noted));
    if (c->spread_use.active && owner.kind == LITRYN_PUBLISHING_OWNER_PAGE)
    {
        /* The spread's own children over this page's, shifted to where the page stands: after
         * the page's own content of each layer they paint on (LANGUAGE §7). */
        litryn_publishing_placement row = {.artwork_id = "",
                                           .artwork = SIZE_MAX,
                                           .node = m->nodes.length,
                                           .use = true,
                                           .spread = true};
        row.body = litryn_authored_handle_null();
        row.call = litryn_authored_handle_null();
        row.artwork_id = c->spread_use.artwork;
        row.at[0] = c->spread_use.at[0];
        row.at[1] = c->spread_use.at[1];
        size_t node_at;
        const litryn_result placed =
            tree_node(c, c->spread_use.call, LITRYN_PUBLISHING_NODE_INSTANCE, m->placements.length,
                      "", "", &node_at);
        TRY(placed);
        litryn_publishing_effect effect = {.clip = SIZE_MAX,
                                           .clip_id = "",
                                           .mask = SIZE_MAX,
                                           .mask_id = "",
                                           .has_translate = true};
        effect.translate[0] = row.at[0];
        effect.translate[1] = row.at[1];
        TRY(effect_store(m, node_at, &effect));
        TRY(litryn_vector_append(&m->placements, &row, 1));
    }
    ((litryn_publishing_owner *)m->owners.data)[at].end = m->nodes.length;
    return LITRYN_OK;
}

litryn_result litryn_publish_frame_trivia(litryn_parser_cursor *cursor)
{
    cursor->code = true; /* In a list `--` opens a comment wherever it stands. */
    for (;;)
    {
        const int byte = litryn_parser_peek(cursor, 0);
        if (litryn_parser_comment_opens(*cursor))
        {
            litryn_parser_comment(cursor);
        }
        else if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n')
        {
            litryn_parser_advance(cursor, 1);
        }
        else
        {
            return LITRYN_OK;
        }
    }
}

/* The first row named the first `length` bytes of `spelled`, as find finds a name. */
size_t litryn_publish_find_prefix(const litryn_vector *v, const char *spelled, size_t length)
{
    for (size_t i = 0; length && i < v->length; ++i)
    {
        const char *id = row_id(v, i);
        if (!strncmp(id, spelled, length) && !id[length])
        {
            return i;
        }
    }
    return SIZE_MAX;
}

bool litryn_publish_furniture_geometry(const litryn_publishing_furniture *item)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    return litryn_publish_fits(item->lengths[2], item->insets[3], item->insets[1], zero, 1) &&
           litryn_publish_fits(item->lengths[3], item->insets[0], item->insets[2], zero, 1);
}

/* Whether a tree node paints on this resolved page: its own page's, its flow's on every occurrence,
 * or its occurrence block's on that one. */
/* Whether a decoration paints on this page: its classes (decorate) hold the page's, `first` on a
 * flow's first page and each page a `break-before` opens, else its side's. Every other node is on
 * each page of its owner. */
bool litryn_publish_decoration_on(const litryn_publishing_node *row,
                                  const litryn_publishing_page *page, unsigned occurrence)
{
    /* `first` is a paginate's first page and each page a `break-before` page break opens
     * (LANGUAGE §7). */
    const bool first = occurrence == 1 || page->opening == LITRYN_PUBLISHING_PAGE_OPENED;
    const unsigned class_bit = (first ? 0u : 3u) + page->side;
    return page->opening != LITRYN_PUBLISHING_PAGE_BLANK && ((row->on >> class_bit) & 1u);
}

/* `v` and the story in it that story `*story` of `v` is, where `v` stands for one of another graph:
 * NULL for none. `whole` is the caller's. */
static const litryn_publishing_view *standing(const litryn_publishing_view *v, size_t *story,
                                              litryn_publishing_view *whole)
{
    if (!v || *story >= v->story_count)
    {
        return NULL;
    }
    if (!v->order->stand)
    {
        return v;
    }
    *story = v->order->stand_story;
    return litryn_publishing_get(v->order->borrowed, whole) == LITRYN_OK ? whole : NULL;
}

bool litryn_publishing_story_fitted(const litryn_publishing_view *v, size_t story)
{
    litryn_publishing_view whole;
    v = standing(v, &story, &whole);
    if (!v || !v->grown_count)
    {
        return false;
    }
    const size_t frame = litryn_publishing_story_at(v->order, story).first_frame;
    const litryn_publishing_frame *f =
        frame == SIZE_MAX ? NULL : litryn_publishing_frame_at(v->order, frame).definition;
    return f && f->fit.wide;
}

litryn_publishing_side litryn_publishing_alignment_side(const litryn_publishing_view *v,
                                                        size_t story)
{
    litryn_publishing_view whole;
    v = standing(v, &story, &whole);
    if (!v)
    {
        return LITRYN_PUBLISHING_SIDE_NONE;
    }
    if (!v->page_count ||
        litryn_publishing_page_definition_at(v->order, 0)->side == LITRYN_PUBLISHING_SIDE_NONE)
    {
        return LITRYN_PUBLISHING_SIDE_RIGHT;
    }
    const litryn_publishing_story_view text = litryn_publishing_story_at(v->order, story);
    if (text.copy.text)
    {
        return (litryn_publishing_side)litryn_publishing_page_definition_at(v->order,
                                                                            text.copy.page)
            ->side;
    }
    /* A paginate can grow even when the graph so far has a single page. A story
     * confined to one frame cannot move to another page during composition. */
    const size_t frame = text.first_frame;
    if (!text.definition->paginated && frame < v->frame_count &&
        litryn_publishing_frame_at(v->order, frame).next == SIZE_MAX &&
        litryn_publishing_frame_at(v->order, frame).page < v->page_count)
    {
        return (litryn_publishing_side)litryn_publishing_page_at(
                   v->order, litryn_publishing_frame_at(v->order, frame).page)
            .definition->side;
    }
    return LITRYN_PUBLISHING_SIDE_NONE;
}

unsigned litryn_publishing_margin_shown(const litryn_publishing_view *v, size_t page,
                                        unsigned field)
{
    if (!v || page >= v->page_count || field > 1)
    {
        return 0;
    }
    const litryn_publishing_page_view position = litryn_publishing_page_at(v->order, page);
    const litryn_publishing_page *at = position.definition;
    if (at->opening == LITRYN_PUBLISHING_PAGE_BLANK || at->owner >= v->owner_count)
    {
        return 0;
    }
    /* Its class, as litryn_publish_decoration_on reads it. */
    const bool first = position.occurrence == 1 || at->opening == LITRYN_PUBLISHING_PAGE_OPENED;
    const unsigned class_bit = (first ? 0u : 3u) + at->side;
    return v->owners[at->owner].margin_shown[field][class_bit];
}

bool litryn_publishing_margin_text_written(const litryn_publishing_view *v, size_t story)
{
    const litryn_publishing_story_view text =
        litryn_publishing_story_at(v ? v->order : NULL, story);
    const litryn_publishing_story *s = text.definition;
    if (!text.copy.text || !text.copy.text->resolved.margin_text)
    {
        return false;
    }
    const size_t at = text.copy.page;
    const unsigned field =
        text.copy.text->resolved.margin_text == LITRYN_PUBLISHING_FOOTER_TEXT ? 1u : 0u;
    const unsigned shown = litryn_publishing_margin_shown(v, at, field);
    if (!shown)
    {
        return false;
    }
    /* The level writing it: the document, the paginate a page is written in, or the page's own
     * owner (its \page, or the paginate making it). */
    const unsigned level = (shown - 1u) / LITRYN_PUBLISHING_MARGIN_SLOTS;
    const unsigned slot = (shown - 1u) % LITRYN_PUBLISHING_MARGIN_SLOTS;
    const litryn_publishing_page *page = litryn_publishing_page_definition_at(v->order, at);
    const litryn_publishing_margin_written *w =
        level == 0 ? &v->document_margins[field]
        : level == 2 && page->sequence != SIZE_MAX
            ? &v->sequences[page->sequence].margin_written[field]
        : level == 2 ? &page->margin_written[field]
        : page->inserted && page->inserted <= v->sequence_count
            ? &v->sequences[page->inserted - 1].margin_written[field]
            : NULL;
    if (!w || w->kinds[slot] != LITRYN_PUBLISHING_MARGIN_TEXT)
    {
        return false;
    }
    const litryn_authored_origin own = w->texts[slot];
    return s->whole.source_entry == own.source_entry && s->whole.start <= own.start &&
           own.start - s->whole.start <= s->whole.length &&
           own.length <= s->whole.length - (own.start - s->whole.start);
}

bool litryn_publishing_node_on_page(const litryn_publishing *m, size_t node, size_t page)
{
    if (!m || node >= m->nodes.length || page >= m->page_count)
    {
        return false;
    }
    const litryn_publishing_node *row = (const litryn_publishing_node *)m->nodes.data + node;
    const litryn_publishing_page_view position = litryn_publishing_page_at(m, page);
    const litryn_publishing_page *p = position.definition;
    /* A blank page carries nothing, decorations included (LANGUAGE §4 rule 7). */
    return p->opening != LITRYN_PUBLISHING_PAGE_BLANK &&
           litryn_publish_decoration_on(row, p, position.occurrence) &&
           (row->owner == p->owner || (row->owner == p->decorated && !row->margin_text));
}
