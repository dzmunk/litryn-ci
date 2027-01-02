/* The sizes a frame omits (LANGUAGE "Auto-size frames"): its height, as tall as its text, and its
 * width, as wide as its text's widest line, each from the extent sizing measured
 * (litryn_publishing_occurrences.grown), and the room a line has before one is. */
#include "authored_origin.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <string.h>

static litryn_result add(litryn_quantity *to, litryn_quantity_length by)
{
    return litryn_publish_exact_step(*to, as_length(by), LITRYN_AUTHORED_OPERATOR_ADD, to);
}

static litryn_result take(litryn_quantity *from, litryn_quantity_length by)
{
    return litryn_publish_exact_step(*from, as_length(by), LITRYN_AUTHORED_OPERATOR_SUBTRACT, from);
}

/* An auto-size frame's box for a text area `extent` layout units high (one at least): with
 * `grow: down` its inner top stays where `y` and its inset put it and its height reaches the
 * extent below; with `up` its inner bottom stays and y becomes its top. Each derived length is
 * exact, so the column box materializes (litryn_publishing_column_materialize) with its moving
 * edge exactly `extent` from its fixed one. Its top may stand above its page, as any frame's may.
 */
static litryn_result grown_box(litryn_publishing_frame *f, int64_t extent)
{
    extent = extent < 1 ? 1 : extent;
    const bool up = f->fit.grow == LITRYN_PUBLISHING_GROW_UP;
    const litryn_quantity top_inset = as_length(f->lengths[LITRYN_PUBLISHING_INSET_TOP]);
    const litryn_quantity foot_inset = as_length(f->lengths[LITRYN_PUBLISHING_INSET_BOTTOM]);
    const litryn_quantity y = as_length(f->fit.written_y);
    litryn_quantity edge;
    TRY(litryn_publish_exact_step(
        y, up ? foot_inset : top_inset,
        up ? LITRYN_AUTHORED_OPERATOR_SUBTRACT : LITRYN_AUTHORED_OPERATOR_ADD, &edge));
    int64_t fixed;
    TRY(litryn_publish_signed_units(edge.as.length, &fixed));
    if ((!up && fixed > INT64_MAX - extent) || (up && fixed < INT64_MIN + extent))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_quantity moving;
    litryn_quantity height;
    litryn_quantity top;
    TRY(litryn_publish_units_length(up ? fixed - extent : fixed + extent, &moving));
    if (up)
    {
        /* Its top: the inner top less the inset; its height reaches y. */
        TRY(litryn_publish_exact_step(moving, top_inset, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &top));
        TRY(litryn_publish_exact_step(y, top, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &height));
        f->lengths[LITRYN_PUBLISHING_Y] = top.as.length;
    }
    else
    {
        TRY(litryn_publish_exact_step(moving, y, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &height));
        TRY(litryn_publish_exact_step(height, foot_inset, LITRYN_AUTHORED_OPERATOR_ADD, &height));
    }
    f->lengths[LITRYN_PUBLISHING_HEIGHT] = height.as.length;
    return LITRYN_OK;
}

static bool positive(litryn_quantity q)
{
    return q.as.length.absolute.numerator && !q.as.length.absolute.negative;
}

/* The width of the column that text at `at` stands in: a paginate's, or a frame's holding its own.
 * *out is no length where it stands in neither. */
static litryn_result column_at(collector *c, litryn_authored_origin at, litryn_quantity *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_story *stories = m->stories.data;
    const litryn_publishing_sequence *sequences = m->sequences.data;
    const litryn_publishing_frame *frames = m->frames.data;
    *out = (litryn_quantity){0};
    size_t s = 0;
    while (s < m->stories.length && !litryn_authored_origin_holds(stories[s].text, at))
    {
        ++s;
    }
    if (s == m->stories.length)
    {
        return LITRYN_OK;
    }
    for (size_t t = 0; t < m->sequences.length; ++t)
    {
        if (!strcmp(sequences[t].story_id, stories[s].id))
        {
            litryn_quantity_length lengths[LITRYN_PUBLISHING_FRAME_LENGTHS];
            for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
            {
                lengths[i] = (litryn_quantity_length){{0, 1, false}, {0, 1, false}};
            }
            litryn_quantity_length height;
            lengths[LITRYN_PUBLISHING_GUTTER] =
                sequences[t].lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER];
            return litryn_publish_sequence_body(&sequences[t], &lengths[LITRYN_PUBLISHING_WIDTH],
                                                &height)
                       ? litryn_publish_lengths_column(lengths, sequences[t].columns, out)
                       : LITRYN_OK;
        }
    }
    for (size_t f = 0; f < m->frames.length; ++f)
    {
        if (frames[f].story == s || !strcmp(frames[f].story_id, stories[s].id))
        {
            return litryn_publish_lengths_column(frames[f].lengths, frames[f].columns, out);
        }
    }
    return LITRYN_OK;
}

/* The room from frame `f`'s left edge to the edge of the nearest group round it that has a width,
 * else of its page; in a group drawn in text of the column it stands in, and in a declared artwork
 * of the document's page. A frame past that edge has the whole width. */
static litryn_result room(collector *c, const litryn_publishing_frame *f, litryn_quantity *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)m->owners.data + c->tree_owner;
    litryn_quantity whole = as_length(c->box.valid ? c->box.width : m->document_width);
    if (owner->drawn[0])
    {
        litryn_quantity column;
        TRY(column_at(c, owner->whole, &column));
        whole = positive(column) ? column : whole;
    }
    litryn_quantity left = as_length(f->lengths[LITRYN_PUBLISHING_X]);
    for (size_t p = c->tree_parent; p != SIZE_MAX; p = nodes[p].parent)
    {
        const litryn_publishing_effect *e = litryn_publish_effect_of(m, &nodes[p]);
        if (e->has_box && positive(as_length(e->box[0])))
        {
            whole = as_length(e->box[0]);
            break;
        }
        if (e->has_translate)
        {
            TRY(add(&left, e->translate[0]));
        }
    }
    *out = whole;
    TRY(take(out, left.as.length));
    if (!positive(*out))
    {
        *out = whole;
    }
    return LITRYN_OK;
}

/* A frame's box for lines `extent` layout units wide (one at least): exactly that between its
 * insets, so the line that wide fits. */
static litryn_result wide_box(litryn_publishing_frame *f, int64_t extent)
{
    litryn_quantity width;
    TRY(litryn_publish_units_length(extent < 1 ? 1 : extent, &width));
    TRY(add(&width, f->lengths[LITRYN_PUBLISHING_INSET_LEFT]));
    TRY(add(&width, f->lengths[LITRYN_PUBLISHING_INSET_RIGHT]));
    f->lengths[LITRYN_PUBLISHING_WIDTH] = width.as.length;
    return LITRYN_OK;
}

/* The next size's ordinal, and what sizing gives for it: below zero none measured yet. */
static litryn_result measured(collector *c, size_t *ordinal, int64_t *extent)
{
    const litryn_publishing_occurrences *o = c->occurrences;
    *ordinal = c->model->grown_count++;
    *extent = o && o->grown && *ordinal < o->grown_count ? o->grown[*ordinal]
                                                         : -LITRYN_PUBLISHING_GROW_PROVISIONAL;
    return *extent == INT64_MIN ? LITRYN_ERROR_LIMIT : LITRYN_OK;
}

litryn_result litryn_publish_fit_frame(collector *c, litryn_publishing_frame *f)
{
    int64_t extent;
    if (f->fit.wide)
    {
        TRY(measured(c, &f->fit.widened, &extent));
        f->fit.width_measured = extent >= 0;
        if (extent >= 0)
        {
            TRY(wide_box(f, extent));
        }
        else
        {
            litryn_quantity width;
            TRY(room(c, f, &width));
            f->lengths[LITRYN_PUBLISHING_WIDTH] = width.as.length;
        }
    }
    if (f->fit.spaced)
    {
        TRY(measured(c, &f->fit.size, &extent));
        f->fit.text_size = extent > 0 ? extent : 0;
    }
    if (f->fit.grow)
    {
        f->fit.written_y = f->lengths[LITRYN_PUBLISHING_Y];
        TRY(measured(c, &f->fit.grown, &extent));
        f->fit.grow_measured = extent >= 0;
        const litryn_result sized = grown_box(f, extent < 0 ? -extent : extent);
        if (sized == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
        }
        TRY(sized);
    }
    return LITRYN_OK;
}
