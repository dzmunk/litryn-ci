/* Placement: text places, shapes, extents, arrangement and fitting, outlines, matrices, uses and
 * their inputs, decorated boxes and areas. */
#include "integer_ratio.h"
#include "layout_unit.h"
#include "library.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include "resource_digest.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static bool holds_text(const litryn_publishing *m, size_t artwork);

/* Whether placement `p` is a use of an artwork holding text written in text: the one use a `used`
 * owner holds (litryn_publish_text_uses). */
static bool text_placement(const litryn_publishing *m, size_t p)
{
    if (p >= m->placements.length)
    {
        return false;
    }
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)m->placements.data + p;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    return row->use && row->node < m->nodes.length && owners[nodes[row->node].owner].used &&
           row->artwork < m->owners.length && holds_text(m, row->artwork);
}

/* The uses of an artwork holding text written in text, counted, and the places composition found
 * for their copies (litryn_publishing_occurrences.places), each kept that names such a use, a page
 * and a frame of that page's own text (a source or a generated frame: repeated text holds no such
 * use, litryn_publish_text_uses), in the order given. */
litryn_result litryn_publish_text_places(collector *c)
{
    litryn_publishing *m = c->model;
    m->text_uses = 0;
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        m->text_uses += text_placement(m, p);
    }
    const litryn_publishing_occurrences *o = c->occurrences;
    for (size_t k = 0; o && o->places && !o->omit_furniture && k < o->place_count; ++k)
    {
        litryn_publishing_text_place at = o->places[k];
        if (!text_placement(m, at.placement) || at.frame >= litryn_publish_frame_count(m))
        {
            continue;
        }
        const size_t page = litryn_publishing_frame_at(m, at.frame).page;
        if (at.page != page && at.page != SIZE_MAX)
        {
            continue;
        }
        at.page = page;
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 1));
        TRY(litryn_vector_append(&m->places, &at, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_text_places_assumed(const litryn_publishing *m,
                                                    litryn_vector *places)
{
    for (size_t p = 0; litryn_publish_frame_count(m) && p < m->placements.length; ++p)
    {
        if (text_placement(m, p))
        {
            const litryn_publishing_text_place at = {
                .placement = p, .page = SIZE_MAX, .matrix = {.a = 1, .d = 1}};
            TRY(litryn_vector_append(places, &at, 1));
        }
    }
    return LITRYN_OK;
}

bool litryn_publishing_page_marks_equal(const litryn_publishing_page_mark *a, size_t a_count,
                                        const litryn_publishing_page_mark *b, size_t b_count)
{
    if (a_count != b_count || (a_count && (!a || !b)))
    {
        return false;
    }
    for (size_t i = 0; i < a_count; ++i)
    {
        if (a[i].sequence != b[i].sequence || a[i].occurrence != b[i].occurrence ||
            a[i].kind != b[i].kind)
        {
            return false;
        }
    }
    return true;
}

/* A sizing pass needs the actual counts for each entry it compares. */
static bool counts_equal(const unsigned *a, const unsigned *b, size_t count)
{
    return !count ||
           (a && b && count <= SIZE_MAX / sizeof(*a) && !memcmp(a, b, count * sizeof(*a)));
}

bool litryn_publishing_flows_equal(const litryn_publishing_occurrences *a,
                                   const litryn_publishing_occurrences *b)
{
    return a->count == b->count && a->after_count == b->after_count &&
           counts_equal(a->counts, b->counts, a->count) &&
           counts_equal(a->after, b->after, a->after_count) &&
           litryn_publishing_page_marks_equal(a->marks, a->mark_count, b->marks, b->mark_count);
}

bool litryn_publishing_text_places_equal(const litryn_publishing_text_place *a,
                                         const litryn_publishing_text_place *b, size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_affine *x = &a[k].matrix;
        const litryn_affine *y = &b[k].matrix;
        if (a[k].placement != b[k].placement || a[k].page != b[k].page ||
            a[k].frame != b[k].frame || x->a != y->a || x->b != y->b || x->c != y->c ||
            x->d != y->d || x->e != y->e || x->f != y->f)
        {
            return false;
        }
    }
    return true;
}

/* A source object's page: the declared page whose tree holds it, so always one (generated pages
 * hold none). */
litryn_result litryn_publish_page_reference(collector *c, const char *id, size_t *page,
                                            size_t *sequence)
{
    *page = litryn_publish_cfind(c, &c->model->pages, id);
    *sequence = SIZE_MAX;
    return *page == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

/* Whether a node belongs to an artwork's body. */
bool litryn_publish_in_artwork(const litryn_publishing *m, size_t row)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    return row < m->nodes.length &&
           owners[nodes[row].owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK;
}

size_t litryn_publish_shape_named(const litryn_publishing *m, const char *id)
{
    const litryn_publishing_shape *rows = m->shapes.data;
    for (size_t i = 0; i < m->shapes.length; ++i)
    {
        if (rows[i].id[0] && !strcmp(rows[i].id, id))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

size_t litryn_publish_artwork_named(const litryn_publishing *m, const char *id)
{
    const litryn_publishing_owner *rows = m->owners.data;
    for (size_t i = 0; i < m->owners.length; ++i)
    {
        if (rows[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK && !strcmp(rows[i].id, id))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

size_t litryn_publish_placed_artwork(const litryn_publishing *m,
                                     const litryn_publishing_placement *p)
{
    return p->artwork_id[0] ? litryn_publish_artwork_named(m, p->artwork_id) : p->artwork;
}

/* The declared artwork owner `owner` draws: itself, or the one an instance is of. */
size_t litryn_publish_declared_artwork(const litryn_publishing *m, size_t owner)
{
    const litryn_publishing_owner *rows = m->owners.data;
    return owner < m->owners.length && rows[owner].instance
               ? litryn_publish_artwork_named(m, rows[owner].id)
               : owner;
}

litryn_result litryn_publish_signed_units(litryn_quantity_length value, int64_t *out)
{
    if (value.em.numerator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity_length magnitude = value;
    magnitude.absolute.negative = false;
    int64_t units = 0;
    if (magnitude.absolute.numerator)
    {
        TRY(litryn_layout_from_length(magnitude, &units));
    }
    *out = value.absolute.negative ? -units : units;
    return LITRYN_OK;
}

/* tan = sine / cosine, Q31.32 from Q31.32, the nearest (half up in magnitude); cosine positive.
 * Past 2^40 is a limit. */
static litryn_result skew_tangent(int64_t sine, int64_t cosine, int64_t *out)
{
    if (cosine <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 magnitude = (litryn_u64)(sine < 0 ? -sine : sine);
    litryn_u64 quotient = 0;
    litryn_u64 rest = 0;
    TRY(litryn_integer_product_ratio(magnitude, (litryn_u64)LITRYN_AFFINE_ONE, (litryn_u64)cosine,
                                     &quotient, &rest));
    quotient += 2 * rest >= (litryn_u64)cosine;
    if (quotient >= (UINT64_C(1) << 40))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = sine < 0 ? -(int64_t)quotient : (int64_t)quotient;
    return LITRYN_OK;
}

/* A rational to Q31.32, ties-even. */
litryn_result litryn_publish_fixed_ratio(litryn_quantity_rational value, int64_t *out)
{
    litryn_layout_unit units;
    TRY(litryn_layout_scale_ratio(LITRYN_LAYOUT_ONE_INCH, value.numerator, value.denominator,
                                  &units));
    *out = value.negative ? -units : units;
    return LITRYN_OK;
}

/* An outline's x and y, a USE's or a boolean's: its resolved segments, [first, first + count),
 * appended again moved by them as whole units, so every point moves alike (exact under
 * translation). A point beyond plus or minus 4096in, the outline bound, refuses at the row. */
static litryn_result offset_shape(collector *c, size_t at, size_t first, size_t count)
{
    litryn_publishing *m = c->model;
    litryn_publishing_shape *rows = m->shapes.data;
    int64_t by[2];
    const int64_t bound = LITRYN_PATH_GRID_RANGE << (32u - LITRYN_PATH_GRID_SHIFT);
    for (size_t axis = 0; axis < 2; ++axis)
    {
        if (litryn_publish_signed_units(rows[at].lengths[axis], &by[axis]) != LITRYN_OK ||
            by[axis] > bound || by[axis] < -bound)
        {
            return hinted(c, rows[at].whole, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
        }
    }
    rows[at].segments = first;
    rows[at].segment_count = count;
    if (!by[0] && !by[1])
    {
        return LITRYN_OK;
    }
    const size_t moved = m->path_segments.length;
    TRY(litryn_vector_reserve(&m->path_segments, moved + count));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_path_segment segment =
            ((const litryn_path_segment *)m->path_segments.data)[first + i];
        /* The points a segment uses: one, a quadratic's two, a cubic's three; a close none. */
        const size_t points = segment.verb == LITRYN_PATH_CLOSE   ? 0
                              : segment.verb == LITRYN_PATH_QUAD  ? 2
                              : segment.verb == LITRYN_PATH_CUBIC ? 3
                                                                  : 1;
        for (size_t k = 0; k < points; ++k)
        {
            segment.x[k] += by[0];
            segment.y[k] += by[1];
            if (segment.x[k] > bound || segment.x[k] < -bound || segment.y[k] > bound ||
                segment.y[k] < -bound)
            {
                m->path_segments.length = moved;
                return hinted(c, rows[at].whole, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
            }
        }
        TRY(litryn_vector_append(&m->path_segments, &segment, 1));
    }
    rows[at].segments = moved;
    return LITRYN_OK;
}

/* Whether an outline's segments are made: being made, so that one reaching itself refuses; or out,
 * refused itself or made of one that is. */
typedef enum shape_state
{
    SHAPE_WAITING,
    SHAPE_ACTIVE,
    SHAPE_MADE,
    SHAPE_OUT
} shape_state;

static litryn_result resolve_shape(collector *c, size_t at, unsigned depth, unsigned char *states);

/* A path's own segments, or a library's, are its outline. */
static void shape_written(litryn_publishing_shape *s)
{
    s->segments = s->written;
    s->segment_count = s->written_count;
}

/* Makes outline `at`, whose state is active: depth first, a USE or COMBINE through its operands.
 * Segments go in the one table, which later appends may move, so nothing keeps a pointer into it
 * across a resolve. */
static litryn_result make_shape(collector *c, size_t at, unsigned depth, unsigned char *states)
{
    litryn_publishing *m = c->model;
    litryn_publishing_shape *rows = m->shapes.data;
    c->report.origin = rows[at].whole;
    if (depth >= LITRYN_PUBLISHING_SHAPE_DEPTH)
    {
        return hinted(c, rows[at].whole, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
    }
    switch (rows[at].kind)
    {
        case LITRYN_PUBLISHING_SHAPE_RECTANGLE:
        case LITRYN_PUBLISHING_SHAPE_ELLIPSE:
        {
            int64_t box[4];
            for (size_t i = 0; i < 2; ++i)
            {
                const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH,
                                               .as.length = rows[at].lengths[i]};
                const litryn_quantity size = {.kind = LITRYN_QUANTITY_LENGTH,
                                              .as.length = rows[at].lengths[i + 2]};
                litryn_quantity end;
                litryn_quantity_outcome outcome;
                TRY(litryn_quantity_binary(start, size, LITRYN_AUTHORED_OPERATOR_ADD, &outcome,
                                           &end));
                if (outcome != LITRYN_QUANTITY_EVALUATED ||
                    litryn_publish_signed_units(start.as.length, &box[i]) != LITRYN_OK ||
                    litryn_publish_signed_units(end.as.length, &box[i + 2]) != LITRYN_OK ||
                    box[i] >= box[i + 2])
                {
                    return inadmissible(c);
                }
            }
            const size_t first = m->path_segments.length;
            /* Rounded corners (LANGUAGE §5), each radius materialized once and limited to half
             * the shorter side; none left rounded is the plain rectangle. */
            int64_t radius[4] = {0, 0, 0, 0};
            bool rounded = false;
            for (size_t k = 0; rows[at].corner.form && k < 4; ++k)
            {
                if (litryn_publish_signed_units(rows[at].corner.radius[k], &radius[k]) != LITRYN_OK)
                {
                    return inadmissible(c);
                }
            }
            litryn_path_corners_clamp(box[2] - box[0], box[3] - box[1], radius);
            for (size_t k = 0; k < 4; ++k)
            {
                rounded = rounded || radius[k] > 0;
            }
            if (rounded && rows[at].kind == LITRYN_PUBLISHING_SHAPE_RECTANGLE)
            {
                litryn_path_segment outline[10];
                size_t count = 0;
                TRY(litryn_path_rounded_rectangle_segments(box[0], box[1], box[2], box[3], radius,
                                                           outline, &count));
                TRY(litryn_vector_append(&m->path_segments, outline, count));
            }
            else
            {
                TRY(rows[at].kind == LITRYN_PUBLISHING_SHAPE_ELLIPSE
                        ? litryn_path_ellipse(box[0], box[1], box[2], box[3], &m->path_segments)
                        : litryn_path_rectangle(box[0], box[1], box[2], box[3], &m->path_segments));
            }
            rows[at].segments = first;
            rows[at].segment_count = m->path_segments.length - first;
            break;
        }
        case LITRYN_PUBLISHING_SHAPE_PATH:
            shape_written(rows + at);
            break;
        case LITRYN_PUBLISHING_SHAPE_USE:
        {
            const size_t target = litryn_publish_shape_named(m, rows[at].use_id);
            if (target == SIZE_MAX)
            {
                c->report.origin = rows[at].use_origin;
                return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN);
            }
            rows[at].use = target;
            TRY(resolve_shape(c, target, depth + 1, states));
            if (states[target] == SHAPE_OUT)
            {
                states[at] = SHAPE_OUT;
                return LITRYN_OK;
            }
            rows = m->shapes.data;
            TRY(offset_shape(c, at, rows[target].segments, rows[target].segment_count));
            break;
        }
        case LITRYN_PUBLISHING_SHAPE_COMBINE:
        {
            size_t operands[LITRYN_PATH_MAX_OPERANDS];
            size_t count = 0;
            for (size_t i = at + 1; i < m->shapes.length; ++i)
            {
                if (rows[i].parent == at)
                {
                    operands[count++] = i;
                }
            }
            for (size_t i = 0; i < count; ++i)
            {
                TRY(resolve_shape(c, operands[i], depth + 1, states));
                if (states[operands[i]] == SHAPE_OUT)
                {
                    states[at] = SHAPE_OUT;
                    return LITRYN_OK;
                }
            }
            rows = m->shapes.data;
            litryn_path_operand inputs[LITRYN_PATH_MAX_OPERANDS];
            const litryn_path_segment *table = m->path_segments.data;
            for (size_t i = 0; i < count; ++i)
            {
                inputs[i] = (litryn_path_operand){table + rows[operands[i]].segments,
                                                  rows[operands[i]].segment_count};
            }
            litryn_vector result;
            TRY(litryn_vector_init(&result, m->allocator, sizeof(litryn_path_segment),
                                   _Alignof(litryn_path_segment)));
            litryn_path_limits limits = {.segments = LITRYN_PUBLISHING_SHAPE_SEGMENTS,
                                         .work = (size_t)c->shape_work};
            litryn_result status =
                litryn_path_combine(rows[at].combine, inputs, count, &limits, &result);
            const size_t first = m->path_segments.length;
            if (status == LITRYN_OK)
            {
                c->shape_work = limits.work;
                status = litryn_vector_append(&m->path_segments, result.data, result.length);
            }
            litryn_vector_destroy(&result);
            if (status == LITRYN_ERROR_LIMIT)
            {
                return hinted(c, rows[at].whole, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
            }
            TRY(status);
            TRY(offset_shape(c, at, first, m->path_segments.length - first));
            break;
        }
    }
    states[at] = SHAPE_MADE;
    return LITRYN_OK;
}

static litryn_result resolve_shape(collector *c, size_t at, unsigned depth, unsigned char *states)
{
    litryn_publishing_shape *rows = c->model->shapes.data;
    litryn_result r = LITRYN_OK;
    if (rows[at].imported)
    {
        shape_written(rows + at);
        states[at] = SHAPE_MADE;
    }
    else if (states[at] == SHAPE_ACTIVE)
    {
        c->report.origin = rows[at].whole;
        r = refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_SHAPE_CYCLE);
    }
    else if (states[at] == SHAPE_WAITING)
    {
        states[at] = SHAPE_ACTIVE;
        r = make_shape(c, at, depth, states);
    }
    TRY(litryn_publish_past(c, r));
    states[at] = r == LITRYN_OK ? states[at] : SHAPE_OUT;
    return LITRYN_OK;
}

/* Any number of shapes (DEVELOPMENT "No artificial limits"): states sized to them, and boolean work
 * bounded per shape rather than shared by the whole document. */
litryn_result litryn_publish_resolve_shapes(collector *c)
{
    litryn_publishing *m = c->model;
    const size_t count = m->shapes.length;
    if (!count)
    {
        return LITRYN_OK;
    }
    unsigned char *states = NULL;
    TRY(litryn_allocate(m->allocator, count, 1, (void **)&states));
    memset(states, SHAPE_WAITING, count);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const size_t parent = ((const litryn_publishing_shape *)m->shapes.data)[i].parent;
        if (parent < i && states[parent] == SHAPE_OUT)
        {
            states[i] = SHAPE_OUT; /* An operand goes with what it is combined in. */
            continue;
        }
        c->shape_work = LITRYN_PUBLISHING_SHAPE_WORK;
        r = resolve_shape(c, i, 0, states);
    }
    litryn_deallocate(m->allocator, states, count, 1);
    return r;
}

/* A path frame's reach: its path flattened open, one subpath, of
 * some length, its text from path-start (zero) to path-end (its length), the one after the other
 * within it. */
static litryn_result frame_path(collector *c, litryn_publishing_frame *f,
                                const litryn_publishing_shape *row)
{
    litryn_vector chords;
    TRY(litryn_vector_init(&chords, c->model->allocator, sizeof(litryn_path_chord),
                           _Alignof(litryn_path_chord)));
    int64_t length = 0;
    bool closed = false;
    litryn_result r = litryn_path_chords(
        (const litryn_path_segment *)c->model->path_segments.data + row->segments,
        row->segment_count, LITRYN_PUBLISHING_SHAPE_SEGMENTS, 0, 0, &chords, &length, &closed);
    litryn_vector_destroy(&chords);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT || (r == LITRYN_OK && length <= 0))
    {
        return hinted(c, f->shape_origin, LITRYN_PUBLISHING_HINT_FRAME_ALONG);
    }
    TRY(r);
    int64_t reach[2] = {0, length};
    for (size_t k = 0; k < 2; ++k)
    {
        /* Zero is the path's start (path-start's default written); the conversion measures only
         * a positive length. */
        if (f->path_set[k] && !f->path_lengths[k].absolute.numerator)
        {
            reach[k] = 0;
        }
        else if (f->path_set[k] &&
                 litryn_layout_from_length(f->path_lengths[k], &reach[k]) != LITRYN_OK)
        {
            return hinted(c, f->path_origins[k], LITRYN_PUBLISHING_HINT_FRAME_ALONG);
        }
    }
    if (reach[1] > length || reach[0] >= reach[1])
    {
        return hinted(c, f->path_origins[f->path_set[1] ? 1 : 0],
                      LITRYN_PUBLISHING_HINT_FRAME_ALONG);
    }
    f->along_start = reach[0];
    f->along_end = reach[1];
    f->along_length = length;
    return LITRYN_OK;
}

/* A shaped frame's size (LANGUAGE §5): its outline resolved, its box is the outline's bounds
 * where its origin stands, so its width and height are theirs, exactly, and shape_box keeps them
 * from the origin. Its paint draws that outline. */
static litryn_result frame_shape(collector *c, litryn_publishing_frame *f)
{
    litryn_publishing *m = c->model;
    c->report.origin = f->shape_origin;
    if (f->shape_id[0])
    {
        f->shape = litryn_publish_shape_named(m, f->shape_id);
        if (f->shape == SIZE_MAX)
        {
            return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_SHAPE_UNKNOWN);
        }
    }
    const litryn_publishing_shape *row = (const litryn_publishing_shape *)m->shapes.data + f->shape;
    int64_t box[4];
    if (!row->segment_count ||
        !litryn_path_bounds((const litryn_path_segment *)m->path_segments.data + row->segments,
                            row->segment_count, box) ||
        (!f->along && (box[2] <= box[0] || box[3] <= box[1])))
    {
        return hinted(c, f->shape_origin,
                      f->along ? LITRYN_PUBLISHING_HINT_FRAME_ALONG
                               : LITRYN_PUBLISHING_HINT_FRAME_SHAPE); /* Empty. */
    }
    if (f->along)
    {
        TRY(frame_path(c, f, row));
    }
    memcpy(f->shape_box, box, sizeof(box));
    for (size_t k = 0; k < 2; ++k)
    {
        /* Exactly the bounds' size in Q31.32 inches, in lowest terms. */
        litryn_u64 n = (litryn_u64)(box[k + 2] - box[k]);
        litryn_u64 d = (litryn_u64)LITRYN_LAYOUT_ONE_INCH;
        while (!(n & 1u) && d > 1)
        {
            n >>= 1;
            d >>= 1;
        }
        f->lengths[LITRYN_PUBLISHING_WIDTH + k] =
            (litryn_quantity_length){.absolute = {n, d, false}, .em = {0, 1, false}};
    }
    if (!f->along && !litryn_publish_geometry(f))
    {
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    if (f->paint_box)
    {
        ((litryn_publishing_graphic *)m->frame_paints.data)[f->paint_box - 1].shape = f->shape;
    }
    return LITRYN_OK;
}

static bool unclipped(const litryn_publishing_effect *e)
{
    return e->clip == SIZE_MAX && !e->clip_id[0] && e->mask == SIZE_MAX && !e->mask_inline &&
           !e->mask_id[0];
}

bool litryn_publishing_outline_followed(const litryn_publishing *m, size_t at)
{
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_graphic *graphics = m->graphics.data;
    const litryn_publishing_image *images = m->images.data;
    const litryn_publishing_resource *resources = m->resources.data;
    if (at >= m->nodes.length)
    {
        return false;
    }
    const litryn_publishing_node *n = &nodes[at];
    bool followed =
        n->owner < m->owners.length && owners[n->owner].kind == LITRYN_PUBLISHING_OWNER_PAGE &&
        (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC || n->kind == LITRYN_PUBLISHING_NODE_GROUP ||
         n->kind == LITRYN_PUBLISHING_NODE_IMAGE);
    for (size_t up = n->parent; followed && up < m->nodes.length; up = nodes[up].parent)
    {
        followed = unclipped(litryn_publish_effect_of(m, &nodes[up]));
    }
    for (size_t k = at; followed && k < n->end && k < m->nodes.length; ++k)
    {
        const litryn_publishing_node *d = &nodes[k];
        followed = (d->kind == LITRYN_PUBLISHING_NODE_GROUP &&
                    unclipped(litryn_publish_effect_of(m, d))) ||
                   (d->kind == LITRYN_PUBLISHING_NODE_GRAPHIC && d->object < m->graphics.length &&
                    graphics[d->object].kind != LITRYN_PUBLISHING_LINE) ||
                   /* A picture with pixels: its rectangle, or its alpha outline (a PDF's or an
                    * SVG's drawing is no outline yet). */
                   (d->kind == LITRYN_PUBLISHING_NODE_IMAGE && d->object < m->images.length &&
                    images[d->object].resource < m->resources.length &&
                    litryn_publish_resource_pixels(&resources[images[d->object].resource]));
    }
    return followed;
}

/* After uses and decorations have resolved, summarize the same wrap inputs
 * we validate, including images which hold their wrap directly. */
litryn_result litryn_publish_object_wraps(collector *c)
{
    litryn_publishing *m = c->model;
    m->object_wraps = (litryn_publishing_wrap_sources){0};
    const litryn_publishing_node *nodes = m->nodes.data;
    if (m->images.length && !m->images.data)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < m->nodes.length; ++i)
    {
        const litryn_publishing_wrap *wrap = litryn_publish_wrap_of(m, &nodes[i]);
        const bool outline = wrap->kind == LITRYN_PUBLISHING_WRAP_OUTLINE;
        m->object_wraps.blocks |= wrap->kind && !outline;
        m->object_wraps.outlines |= outline;
        if (outline && !litryn_publishing_outline_followed(m, i))
        {
            TRY(litryn_publish_past(c,
                                    hinted(c, wrap->value, LITRYN_PUBLISHING_HINT_WRAP_OUTLINE)));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_frame_shapes(collector *c)
{
    litryn_publishing *m = c->model;
    litryn_publishing_frame *frames = m->frames.data;
    for (size_t i = 0; i < m->frames.length; ++i)
    {
        if (frames[i].shaped)
        {
            TRY(litryn_publish_past(c, frame_shape(c, &frames[i])));
        }
    }
    /* An artwork frame's: once for the artwork, its width and height its bounds'; each
     * instance frame takes them (litryn_publish_instance_rows). */
    litryn_publishing_furniture *items = m->furniture.data;
    for (size_t i = 0; i < m->furniture.length; ++i)
    {
        litryn_publishing_furniture *item = &items[i];
        if (!item->outline.shaped)
        {
            continue;
        }
        litryn_publishing_frame f = {.own_id = "",
                                     .own_page_id = "",
                                     .story_id = "",
                                     .shape_id = "",
                                     .columns = 1,
                                     .paint_box = item->paint_box};
        for (size_t k = 0; k < 4; ++k)
        {
            f.lengths[k] = item->lengths[k];
        }
        for (size_t k = LITRYN_PUBLISHING_INSET_TOP; k < LITRYN_PUBLISHING_FRAME_LENGTHS; ++k)
        {
            f.lengths[k] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        }
        litryn_publish_outline_to(&item->outline, &f);
        TRY(litryn_publish_past(c, frame_shape(c, &f)));
        litryn_publish_outline_of(&f, &item->outline);
        item->lengths[LITRYN_PUBLISHING_WIDTH] = f.lengths[LITRYN_PUBLISHING_WIDTH];
        item->lengths[LITRYN_PUBLISHING_HEIGHT] = f.lengths[LITRYN_PUBLISHING_HEIGHT];
    }
    return LITRYN_OK;
}

/* A mask's artwork, and every artwork its groups mask with, may not reach itself. */
bool litryn_publish_artwork_reaches(const litryn_publishing *m, size_t from, size_t target,
                                    unsigned depth)
{
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_node *nodes = m->nodes.data;
    if (depth > LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        return true;
    }
    for (size_t i = owners[from].first; i < owners[from].end; ++i)
    {
        const size_t mask = litryn_publish_effect_of(m, &nodes[i])->mask;
        if (mask != SIZE_MAX &&
            (mask == target || litryn_publish_artwork_reaches(m, mask, target, depth + 1)))
        {
            return true;
        }
        if (nodes[i].kind == LITRYN_PUBLISHING_NODE_INSTANCE)
        {
            const size_t used =
                ((const litryn_publishing_placement *)m->placements.data)[nodes[i].object].artwork;
            if (used != SIZE_MAX &&
                (used == target || litryn_publish_artwork_reaches(m, used, target, depth + 1)))
            {
                return true;
            }
        }
    }
    return false;
}

/* A group's own map (LANGUAGE §5), from its authored values; the identity for anything else. */
static litryn_result own_matrix(collector *c, const litryn_publishing_node *n, litryn_affine *out)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(c->model, n);
    const litryn_quantity_rational *scale =
        litryn_publishing_node_scale(c->model->placements.data, n, e);
    litryn_affine local = litryn_affine_identity();
    if (e->has_matrix)
    {
        TRY(litryn_publish_fixed_ratio(e->linear[0], &local.a));
        TRY(litryn_publish_fixed_ratio(e->linear[1], &local.b));
        TRY(litryn_publish_fixed_ratio(e->linear[2], &local.c));
        TRY(litryn_publish_fixed_ratio(e->linear[3], &local.d));
        TRY(litryn_publish_signed_units(e->offset[0], &local.e));
        TRY(litryn_publish_signed_units(e->offset[1], &local.f));
        int64_t det = 0;
        const litryn_result status = litryn_affine_determinant(&local, &det);
        if (status != LITRYN_OK || !det)
        {
            return status != LITRYN_OK && status != LITRYN_ERROR_LIMIT
                       ? status
                       : refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
        }
    }
    else if (e->has_translate || e->has_rotate || e->has_scale || e->has_skew || e->has_origin)
    {
        litryn_affine_parts parts = {.cosine = LITRYN_AFFINE_ONE,
                                     .scale = {LITRYN_AFFINE_ONE, LITRYN_AFFINE_ONE}};
        for (size_t k = 0; e->has_skew && k < 2; ++k)
        {
            /* A counter-clockwise turn of the other axis on the y-down page: x gains -tan(x's)
             * y, y gains -tan(y's) x. */
            int64_t sine;
            int64_t cosine;
            TRY(litryn_affine_sincos(e->skew[k].numerator, e->skew[k].denominator,
                                     e->skew[k].negative, &sine, &cosine));
            if (cosine <= 0)
            {
                return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
            }
            TRY(skew_tangent(sine, cosine, &parts.skew[k]));
            parts.skew[k] = -parts.skew[k];
        }
        for (size_t k = 0; k < 2; ++k)
        {
            if (e->has_translate)
            {
                TRY(litryn_publish_signed_units(e->translate[k], &parts.translate[k]));
            }
            if (e->has_origin)
            {
                TRY(litryn_publish_signed_units(e->origin[k], &parts.origin[k]));
            }
            if (e->has_scale)
            {
                TRY(litryn_publish_fixed_ratio(scale[k], &parts.scale[k]));
            }
        }
        if (e->has_rotate)
        {
            TRY(litryn_affine_sincos(e->rotate.numerator, e->rotate.denominator, e->rotate.negative,
                                     &parts.sine, &parts.cosine));
        }
        const litryn_result status = litryn_affine_compose(&parts, &local);
        if (status != LITRYN_OK)
        {
            return status == LITRYN_ERROR_LIMIT
                       ? refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX)
                       : status;
        }
    }
    *out = local;
    return LITRYN_OK;
}

/* One exact step; a result a quantity cannot hold is LIMIT, which the fitted group refuses. */
litryn_result litryn_publish_exact_step(litryn_quantity a, litryn_quantity b,
                                        litryn_authored_operator op, litryn_quantity *out)
{
    litryn_quantity_outcome outcome;
    litryn_quantity result;
    TRY(litryn_quantity_binary(a, b, op, &outcome, &result));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_publish_exact_less(litryn_quantity a, litryn_quantity b, bool *out)
{
    litryn_quantity_order order;
    TRY(litryn_quantity_compare(a, b, &order));
    if (order.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = order.order < 0;
    return LITRYN_OK;
}

/* Q31.32 inches as the exact Length they are. */
litryn_result litryn_publish_units_length(int64_t units, litryn_quantity *out)
{
    const litryn_u64 magnitude = units < 0 ? (litryn_u64)0 - (litryn_u64)units : (litryn_u64)units;
    litryn_quantity_outcome outcome;
    litryn_quantity scalar;
    TRY(litryn_quantity_scalar(magnitude, (litryn_u64)LITRYN_LAYOUT_ONE_INCH, units < 0, &outcome,
                               &scalar));
    if (outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_publish_exact_step(
        scalar, as_length((litryn_quantity_length){{1, 1, false}, {0, 1, false}}),
        LITRYN_AUTHORED_OPERATOR_MULTIPLY, out);
}

static litryn_result box_join(exact_box *box, const litryn_quantity lo[2],
                              const litryn_quantity hi[2])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        bool lower = !box->any;
        bool higher = !box->any;
        if (box->any)
        {
            TRY(litryn_publish_exact_less(lo[axis], box->lo[axis], &lower));
            TRY(litryn_publish_exact_less(box->hi[axis], hi[axis], &higher));
        }
        box->lo[axis] = lower ? lo[axis] : box->lo[axis];
        box->hi[axis] = higher ? hi[axis] : box->hi[axis];
    }
    box->any = true;
    return LITRYN_OK;
}

/* The box in layout units: left, top, right, bottom. */
static litryn_result box_units(const exact_box *box, int64_t out[4])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        TRY(litryn_publish_signed_units(box->lo[axis].as.length, &out[axis]));
        TRY(litryn_publish_signed_units(box->hi[axis].as.length, &out[axis + 2]));
    }
    return LITRYN_OK;
}

/* From `start` by a signed `extent` on each axis, whichever way it runs. */
static litryn_result box_span(exact_box *box, const litryn_quantity_length start[2],
                              const litryn_quantity_length extent[2])
{
    litryn_quantity lo[2] = {0};
    litryn_quantity hi[2] = {0};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity end;
        TRY(litryn_publish_exact_step(as_length(start[axis]), as_length(extent[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &end));
        bool reversed = false;
        TRY(litryn_publish_exact_less(end, as_length(start[axis]), &reversed));
        lo[axis] = reversed ? end : as_length(start[axis]);
        hi[axis] = reversed ? as_length(start[axis]) : end;
    }
    return box_join(box, lo, hi);
}

static litryn_result group_fit(collector *c, litryn_publishing_node *nodes, size_t at,
                               const exact_box *content);

litryn_result litryn_publishing_drawn_key(litryn_allocator allocator,
                                          const litryn_authored_result *authored,
                                          const litryn_authored_origin *origin,
                                          litryn_source_id source_id, const litryn_source *source,
                                          litryn_spelling *out)
{
    if (!authored || !origin || !source || !out || !origin->length ||
        !litryn_authored_result_origin_fits(authored, origin))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    void *bytes = NULL;
    TRY(litryn_allocate(allocator, origin->length, 1, &bytes));
    unsigned char digest[32];
    litryn_result r =
        litryn_authored_result_copy_origin(authored, origin, source_id, source, bytes);
    if (r == LITRYN_OK)
    {
        r = litryn_resource_digest(bytes, origin->length, digest);
    }
    litryn_deallocate(allocator, bytes, origin->length, 1);
    TRY(r);
    static const char hex[] = "0123456789abcdef";
    char key[1 + 2 * 31];
    key[0] = '*';
    for (size_t i = 0; i < 31; ++i)
    {
        key[1 + 2 * i] = hex[digest[i] >> 4];
        key[2 + 2 * i] = hex[digest[i] & 15];
    }
    return litryn_spelling_append(out, key, sizeof(key));
}

bool litryn_publishing_artwork_is(const litryn_publishing_owner *owner, const char *name)
{
    return owner->kind == LITRYN_PUBLISHING_OWNER_ARTWORK && name[0] &&
           (!strcmp(owner->id, name) || !strcmp(owner->drawn, name));
}

bool litryn_publishing_artwork_size(const litryn_publishing_view *view,
                                    const litryn_publishing_owner *owner,
                                    litryn_quantity_length out[2])
{
    static const litryn_quantity_length inch = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    const bool unanswered = !owner->sized && owner->called && owner->first < owner->end &&
                            !view->nodes[owner->first].leaves;
    for (size_t k = 0; k < 2; ++k)
    {
        out[k] = unanswered ? inch : owner->natural[k];
    }
    return owner->sized || unanswered;
}

litryn_result litryn_publishing_image_size(const litryn_publishing_image *image,
                                           const litryn_publishing_resource *file,
                                           litryn_quantity_length out[2])
{
    if (!image || !file || !out ||
        image->specified ==
            (LITRYN_PUBLISHING_IMAGE_WIDTH_SET | LITRYN_PUBLISHING_IMAGE_HEIGHT_SET) ||
        image->specified > LITRYN_PUBLISHING_IMAGE_HEIGHT_SET)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!image->specified)
    {
        out[0] = file->natural[0];
        out[1] = file->natural[1];
        return LITRYN_OK;
    }
    /* The written axis, and the other times the natural aspect. */
    const size_t given = image->specified == LITRYN_PUBLISHING_IMAGE_WIDTH_SET ? 0 : 1;
    litryn_quantity ratio;
    litryn_quantity other;
    TRY(litryn_publish_exact_step(as_length(image->lengths[2 + given]),
                                  as_length(file->natural[given]), LITRYN_AUTHORED_OPERATOR_DIVIDE,
                                  &ratio));
    TRY(litryn_publish_exact_step(ratio, as_length(file->natural[1 - given]),
                                  LITRYN_AUTHORED_OPERATOR_MULTIPLY, &other));
    out[given] = image->lengths[2 + given];
    out[1 - given] = other.as.length;
    return LITRYN_OK;
}

/* What a drawn leaf occupies in its own coordinates, exactly: a rectangle's or an ellipse's box, a
 * line's two ends, a path's or a shape's ends and curves' extremes from its x and y, an image's
 * placed box. A path with no outline occupies nothing known (out->any stays false). */
static litryn_result drawn_box(const litryn_publishing *m, const litryn_publishing_node *n,
                               collector *c, exact_box *out)
{
    *out = (exact_box){0};
    if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
    {
        const litryn_publishing_graphic *g =
            (const litryn_publishing_graphic *)m->graphics.data + n->object;
        const bool path = g->kind == LITRYN_PUBLISHING_PATH || g->segment_count;
        if (g->shape == SIZE_MAX && !path)
        {
            /* A straight line's two ends, or a rectangle's or an ellipse's box. */
            return box_span(out, g->lengths, g->lengths + 2);
        }
        /* A path's or a shape's outline, its origin at the graphic's x and y: the box of its
         * ends and curves' extremes as materialized (litryn_path_bounds). */
        const litryn_publishing_shape *shape =
            path ? NULL : (const litryn_publishing_shape *)m->shapes.data + g->shape;
        const size_t first = path ? g->segments : shape->segments;
        const size_t segments = path ? g->segment_count : shape->segment_count;
        int64_t extent[4];
        if (!segments ||
            !litryn_path_bounds((const litryn_path_segment *)m->path_segments.data + first,
                                segments, extent))
        {
            return LITRYN_OK; /* No outline: nothing it occupies is known. */
        }
        litryn_quantity lo[2] = {0};
        litryn_quantity hi[2] = {0};
        for (size_t axis = 0; axis < 2; ++axis)
        {
            litryn_quantity low;
            litryn_quantity high;
            TRY(litryn_publish_units_length(extent[axis], &low));
            TRY(litryn_publish_units_length(extent[axis + 2], &high));
            TRY(litryn_publish_exact_step(as_length(g->lengths[axis]), low,
                                          LITRYN_AUTHORED_OPERATOR_ADD, &lo[axis]));
            TRY(litryn_publish_exact_step(as_length(g->lengths[axis]), high,
                                          LITRYN_AUTHORED_OPERATOR_ADD, &hi[axis]));
        }
        return box_join(out, lo, hi);
    }
    if (n->kind != LITRYN_PUBLISHING_NODE_IMAGE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its size is its file's, read when the graph located it. */
    const litryn_publishing_image *image =
        (const litryn_publishing_image *)m->images.data + n->object;
    litryn_quantity_length size[2];
    const litryn_result sized = litryn_publishing_image_size(
        image, (const litryn_publishing_resource *)m->resources.data + image->resource, size);
    if (c && sized == LITRYN_ERROR_LIMIT)
    {
        c->report.origin = n->whole;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    TRY(sized);
    return box_span(out, image->lengths, size);
}

litryn_result litryn_publish_leaf_extent(collector *c, const litryn_publishing_node *nodes,
                                         size_t k, exact_box *out)
{
    return drawn_box(c->model, nodes + k, c, out);
}

/* Freeze a pivot in the group's coordinates when the editor first turns or scales one
 * object. A fit or crop has its own box. Use the same exact geometry as placement,
 * without asking the preview for a rounded or already transformed rectangle. */
litryn_result litryn_publish_object_center(const litryn_publishing *m,
                                           const litryn_publishing_node *n,
                                           const litryn_publishing_effect *group,
                                           litryn_quantity_length center[2])
{
    exact_box box = {0};
    if (group->has_box)
    {
        const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
        for (size_t axis = 0; axis < 2; ++axis)
        {
            box.lo[axis] = as_length(zero);
            box.hi[axis] = as_length(group->box[axis]);
        }
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)m->frames.data + n->object;
        if (f->area || f->fit.grow || f->fit.wide || f->along)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(box_span(&box, f->lengths + LITRYN_PUBLISHING_X, f->lengths + LITRYN_PUBLISHING_WIDTH));
        if (f->shaped)
        {
            for (size_t axis = 0; axis < 2; ++axis)
            {
                litryn_quantity offset;
                TRY(litryn_publish_units_length(f->shape_box[axis], &offset));
                TRY(litryn_publish_exact_step(box.lo[axis], offset, LITRYN_AUTHORED_OPERATOR_ADD,
                                              &box.lo[axis]));
                TRY(litryn_publish_exact_step(box.hi[axis], offset, LITRYN_AUTHORED_OPERATOR_ADD,
                                              &box.hi[axis]));
            }
        }
    }
    else
    {
        if (n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC &&
            ((const litryn_publishing_graphic *)m->graphics.data)[n->object].area)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(drawn_box(m, n, NULL, &box));
        if (!box.any)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const litryn_quantity half = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = {1, 2, false}};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity sum;
        litryn_quantity middle;
        TRY(litryn_publish_exact_step(box.lo[axis], box.hi[axis], LITRYN_AUTHORED_OPERATOR_ADD,
                                      &sum));
        TRY(litryn_publish_exact_step(sum, half, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &middle));
        center[axis] = middle.as.length;
    }
    return LITRYN_OK;
}

static litryn_result group_arrange(collector *c, litryn_publishing_node *nodes, size_t at);
static litryn_result child_bounds(collector *c, litryn_publishing_node *nodes, size_t k,
                                  exact_box *out);
static litryn_result artwork_extent(collector *c, size_t owner, litryn_authored_origin at,
                                    exact_box *out);

/* A sized use (LANGUAGE §5 "Placed pictures size alike"): its artwork, whose natural size is the
 * far corner of `natural` from its origin, scaled in proportion about that origin so the written
 * length is that side's; the other side follows. An artwork with no exact size right of and below
 * its origin refuses at the length. */
static litryn_result use_scale(collector *c, size_t p, const exact_box *natural)
{
    litryn_publishing *m = c->model;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    if (row->scaled)
    {
        return LITRYN_OK;
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const litryn_quantity_length far = natural->hi[axis].as.length;
        if (!natural->any || far.absolute.negative || !far.absolute.numerator || far.em.numerator)
        {
            return hinted(c, row->size_value, LITRYN_PUBLISHING_HINT_PICTURE_SIZE);
        }
    }
    const size_t axis = row->sized == 1u ? 0 : 1;
    litryn_quantity ratio;
    litryn_quantity other;
    litryn_result r = litryn_publish_exact_step(as_length(row->size[axis]), natural->hi[axis],
                                                LITRYN_AUTHORED_OPERATOR_DIVIDE, &ratio);
    if (r == LITRYN_OK)
    {
        r = litryn_publish_exact_step(ratio, natural->hi[1 - axis],
                                      LITRYN_AUTHORED_OPERATOR_MULTIPLY, &other);
    }
    if (r == LITRYN_ERROR_LIMIT)
    {
        c->report.origin = row->size_value;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    TRY(r);
    row->size[1 - axis] = other.as.length;
    row->scale[0] = row->scale[1] = ratio.as.scalar;
    row->scaled = true;
    return LITRYN_OK;
}

/* Every sized use's scale (use_scale), before any map is made. */
litryn_result litryn_publish_use_scales(collector *c)
{
    for (size_t p = 0; p < c->model->placements.length; ++p)
    {
        const litryn_publishing_placement *row =
            (const litryn_publishing_placement *)c->model->placements.data + p;
        if (row->sized && !row->scaled)
        {
            exact_box natural;
            const litryn_result r = artwork_extent(c, row->artwork, row->size_value, &natural);
            TRY(litryn_publish_past(c, r == LITRYN_OK ? use_scale(c, p, &natural) : r));
        }
    }
    return LITRYN_OK;
}

/* Whether the line goes to or from an object. */
static bool line_tied(const litryn_publishing_line_ends *line)
{
    return line->end[0].object[0] || line->end[1].object[0];
}

/* What group or use `k` occupies, if it is measured already. */
static const exact_box *extent_kept(const collector *c, size_t k)
{
    const size_t *of = c->extent_of.data;
    return k < c->extent_of.length && of[k] ? (const exact_box *)c->extents.data + of[k] - 1 : NULL;
}

static litryn_result extent_keep(collector *c, size_t k, const exact_box *extent)
{
    const size_t had = c->extent_of.length;
    if (k >= had)
    {
        const size_t count = c->model->nodes.length;
        TRY(litryn_vector_reserve(&c->extent_of, count));
        memset((size_t *)c->extent_of.data + had, 0, (count - had) * sizeof(size_t));
        c->extent_of.length = count;
    }
    TRY(litryn_vector_append(&c->extents, extent, 1));
    ((size_t *)c->extent_of.data)[k] = c->extents.length;
    return LITRYN_OK;
}

static litryn_result held_extent(collector *c, litryn_publishing_node *nodes, size_t k,
                                 exact_box *out);

/* What one child of a fitted or arranged group occupies in its parent's coordinates (LANGUAGE
 * §5), before an arrangement moves it: its own geometry, never its ink, and a group's children
 * arranged, through its fit and its own map. An empty group adds nothing. A child whose size is
 * not stated exactly refuses at the child. A group or a use is measured once, whoever asks. */
static litryn_result child_extent(collector *c, litryn_publishing_node *nodes, size_t k,
                                  exact_box *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *n = nodes + k;
    *out = (exact_box){0};
    switch (n->kind)
    {
        case LITRYN_PUBLISHING_NODE_FRAME:
        {
            const litryn_publishing_frame *f =
                (const litryn_publishing_frame *)m->frames.data + n->object;
            if (f->area)
            {
                return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
            }
            return box_span(out, f->lengths + LITRYN_PUBLISHING_X,
                            f->lengths + LITRYN_PUBLISHING_WIDTH);
        }
        case LITRYN_PUBLISHING_NODE_GRAPHIC:
        {
            const litryn_publishing_graphic *g =
                (const litryn_publishing_graphic *)m->graphics.data + n->object;
            if (g->ends && !c->extent_shown &&
                line_tied((const litryn_publishing_line_ends *)m->line_ends.data + g->ends - 1))
            {
                return LITRYN_OK; /* It runs between what is placed, and takes no place itself. */
            }
            if (g->area)
            {
                return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
            }
            TRY(litryn_publish_leaf_extent(c, nodes, k, out));
            if (out->any && c->extent_shown && n->end > k + 1)
            {
                exact_box label;
                TRY(child_extent(c, nodes, k + 1, &label));
                TRY(label.any ? box_join(out, label.lo, label.hi) : LITRYN_OK);
            }
            return out->any ? LITRYN_OK : hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
        }
        case LITRYN_PUBLISHING_NODE_IMAGE:
            return litryn_publish_leaf_extent(c, nodes, k, out);
        case LITRYN_PUBLISHING_NODE_TEXT:
        {
            /* An artwork's text frame: its box, unless its page gives it one. */
            const litryn_publishing_furniture *f =
                (const litryn_publishing_furniture *)m->furniture.data + n->object;
            if (f->area)
            {
                return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
            }
            return box_span(out, f->lengths, f->lengths + 2);
        }
        case LITRYN_PUBLISHING_NODE_GROUP:
        case LITRYN_PUBLISHING_NODE_INSTANCE:
        {
            const exact_box *kept = extent_kept(c, k);
            if (kept)
            {
                *out = *kept;
                return LITRYN_OK;
            }
            TRY(held_extent(c, nodes, k, out));
            return extent_keep(c, k, out);
        }
        default:
            return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
    }
}

/* child_extent of a group or a use, from what it holds. */
static litryn_result held_extent(collector *c, litryn_publishing_node *nodes, size_t k,
                                 exact_box *out)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *n = nodes + k;
    exact_box inner = {0};
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        /* A use: what its artwork, drawn with its inputs, occupies from the use's x and y (its
         * natural size). A decoration has no place of its own here. */
        const litryn_publishing_placement *row =
            (const litryn_publishing_placement *)m->placements.data + n->object;
        if (!row->use || row->artwork == SIZE_MAX)
        {
            return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
        }
        TRY(artwork_extent(c, row->artwork, n->whole, &inner));
        if (row->sized)
        {
            TRY(use_scale(c, n->object,
                          &inner)); /* Nested uses in the order measuring meets them. */
        }
    }
    else
    {
        if (litryn_publish_effect_of(m, n)->arrange && !c->extent_shown)
        {
            TRY(group_arrange(c, nodes, k));
        }
        for (size_t j = k + 1; j < n->end; j = nodes[j].end)
        {
            exact_box child;
            TRY(child_bounds(c, nodes, j, &child));
            if (child.any)
            {
                TRY(box_join(&inner, child.lo, child.hi));
            }
        }
    }
    if (!inner.any)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_effect *e = litryn_publish_effect_of(m, n);
    /* A sized use (use_scale): its artwork scaled in proportion about its origin, exactly. */
    const bool sized = n->kind == LITRYN_PUBLISHING_NODE_INSTANCE && e->has_scale;
    for (size_t axis = 0; sized && axis < 2; ++axis)
    {
        const litryn_quantity scale = {.kind = LITRYN_QUANTITY_SCALAR,
                                       .as.scalar =
                                           *litryn_publishing_node_scale(m->placements.data, n, e)};
        TRY(litryn_publish_exact_step(inner.lo[axis], scale, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &inner.lo[axis]));
        TRY(litryn_publish_exact_step(inner.hi[axis], scale, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &inner.hi[axis]));
    }
    if (e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        /* Exactly where its fit puts its content: inside its box, or over it for cover. */
        const litryn_result fitted = c->extent_shown ? LITRYN_OK : group_fit(c, nodes, k, &inner);
        if (fitted == LITRYN_ERROR_LIMIT)
        {
            c->report.origin = n->whole;
            return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
        }
        TRY(fitted);
        for (size_t axis = 0; axis < 2; ++axis)
        {
            const litryn_quantity scale = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = e->fit_scale[axis]};
            litryn_quantity *ends[2] = {&inner.lo[axis], &inner.hi[axis]};
            for (size_t side = 0; side < 2; ++side)
            {
                TRY(litryn_publish_exact_step(*ends[side], scale, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                              ends[side]));
                TRY(litryn_publish_exact_step(*ends[side], as_length(e->fit_offset[axis]),
                                              LITRYN_AUTHORED_OPERATOR_ADD, ends[side]));
            }
        }
    }
    if (!sized && (e->has_matrix || e->has_rotate || e->has_scale || e->has_skew || e->has_origin))
    {
        /* Through its materialized map: the corners' bounds, as Q31.32 places them. */
        c->report.origin = n->whole;
        litryn_affine local;
        TRY(own_matrix(c, n, &local));
        int64_t corner[4][2];
        for (size_t q = 0; q < 4; ++q)
        {
            int64_t x;
            int64_t y;
            TRY(litryn_publish_signed_units((q & 1u ? inner.hi : inner.lo)[0].as.length, &x));
            TRY(litryn_publish_signed_units((q & 2u ? inner.hi : inner.lo)[1].as.length, &y));
            TRY(litryn_affine_apply(&local, x, y, &corner[q][0], &corner[q][1]));
        }
        litryn_quantity lo[2] = {0};
        litryn_quantity hi[2] = {0};
        for (size_t axis = 0; axis < 2; ++axis)
        {
            int64_t low = corner[0][axis];
            int64_t high = corner[0][axis];
            for (size_t q = 1; q < 4; ++q)
            {
                low = corner[q][axis] < low ? corner[q][axis] : low;
                high = corner[q][axis] > high ? corner[q][axis] : high;
            }
            TRY(litryn_publish_units_length(low, &lo[axis]));
            TRY(litryn_publish_units_length(high, &hi[axis]));
        }
        return box_join(out, lo, hi);
    }
    if (e->has_translate)
    {
        for (size_t axis = 0; axis < 2; ++axis)
        {
            TRY(litryn_publish_exact_step(inner.lo[axis], as_length(e->translate[axis]),
                                          LITRYN_AUTHORED_OPERATOR_ADD, &inner.lo[axis]));
            TRY(litryn_publish_exact_step(inner.hi[axis], as_length(e->translate[axis]),
                                          LITRYN_AUTHORED_OPERATOR_ADD, &inner.hi[axis]));
        }
    }
    return box_join(out, inner.lo, inner.hi);
}

/* A child's bounds where it stands: its extent, moved by its parent's arrangement. */
static litryn_result child_bounds(collector *c, litryn_publishing_node *nodes, size_t k,
                                  exact_box *out)
{
    TRY(child_extent(c, nodes, k, out));
    const litryn_publishing_effect *e = litryn_publish_effect_of(c->model, &nodes[k]);
    for (size_t axis = 0; out->any && e->arranged && axis < 2; ++axis)
    {
        TRY(litryn_publish_exact_step(out->lo[axis], as_length(e->arrange_shift[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &out->lo[axis]));
        TRY(litryn_publish_exact_step(out->hi[axis], as_length(e->arrange_shift[axis]),
                                      LITRYN_AUTHORED_OPERATOR_ADD, &out->hi[axis]));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_child_box(collector *c, litryn_publishing_node *nodes, size_t k,
                                       int64_t box[4], bool *any)
{
    exact_box bounds;
    TRY(child_bounds(c, nodes, k, &bounds));
    *any = bounds.any;
    return bounds.any ? box_units(&bounds, box) : LITRYN_OK;
}

/* What artwork `owner` occupies in its own coordinates: the union of its top-level nodes'
 * bounds, each exactly (child_bounds). An artwork using itself, directly or through others, is
 * refused at `at` once uses nest deeper than groups may. */
static litryn_result artwork_extent(collector *c, size_t owner, litryn_authored_origin at,
                                    exact_box *out)
{
    *out = (exact_box){0};
    if (c->extent_depth >= LITRYN_PUBLISHING_GROUP_DEPTH)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_GROUP_FIT);
    }
    const litryn_publishing_owner art =
        ((const litryn_publishing_owner *)c->model->owners.data)[owner];
    litryn_publishing_node *nodes = c->model->nodes.data;
    ++c->extent_depth;
    litryn_result r = LITRYN_OK;
    for (size_t k = art.first; r == LITRYN_OK && k < art.end; k = nodes[k].end)
    {
        exact_box child;
        r = child_bounds(c, nodes, k, &child);
        if (r == LITRYN_OK && child.any)
        {
            r = box_join(out, child.lo, child.hi);
        }
        if (r == LITRYN_OK && nodes[k].end <= k)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    --c->extent_depth;
    return r;
}

/* Every artwork's natural size (litryn_publishing_owner.sized), measured once the tree's maps
 * are known. One whose size is not known exactly refuses nothing here: only an object that
 * needs it (typography's) does, where it is written. */
litryn_result litryn_publish_artwork_naturals(collector *c)
{
    /* As they are shown, which is another measure than what an arrangement reads. */
    litryn_vector_clear(&c->extents);
    litryn_vector_clear(&c->extent_of);
    for (size_t i = 0; i < c->model->owners.length; ++i)
    {
        litryn_publishing_owner *art = (litryn_publishing_owner *)c->model->owners.data + i;
        art->sized = false;
        if (art->kind != LITRYN_PUBLISHING_OWNER_ARTWORK)
        {
            continue;
        }
        const litryn_publishing_report before = c->report;
        exact_box box;
        c->extent_shown = true;
        const litryn_result r = artwork_extent(c, i, art->whole, &box);
        c->extent_shown = false;
        art = (litryn_publishing_owner *)c->model->owners.data + i;
        if (r == LITRYN_ERROR_LIMIT ||
            (r == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome != before.outcome))
        {
            c->report = before; /* Unknown: refused only where a size is needed. */
            continue;
        }
        TRY(r);
        if (!box.any || box.hi[0].as.length.absolute.negative ||
            box.hi[1].as.length.absolute.negative ||
            (!box.hi[0].as.length.absolute.numerator && !box.lo[0].as.length.absolute.negative) ||
            (!box.hi[1].as.length.absolute.numerator && !box.lo[1].as.length.absolute.negative) ||
            box.hi[0].as.length.em.numerator || box.hi[1].as.length.em.numerator)
        {
            continue;
        }
        for (size_t axis = 0; axis < 2; ++axis)
        {
            /* What it draws above or left of its origin takes room there. */
            litryn_quantity corner =
                as_length((litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
            litryn_quantity whole = box.hi[axis];
            if (box.lo[axis].as.length.absolute.negative)
            {
                TRY(litryn_publish_exact_step(corner, box.lo[axis],
                                              LITRYN_AUTHORED_OPERATOR_SUBTRACT, &corner));
                TRY(litryn_publish_exact_step(whole, corner, LITRYN_AUTHORED_OPERATOR_ADD, &whole));
            }
            art->natural[axis] = whole.as.length;
            art->before[axis] = corner.as.length;
        }
        art->sized = true;
    }
    return LITRYN_OK;
}

/* A cell's child and what it occupies. */
typedef struct arranged_cell
{
    size_t node;
    exact_box box;
} arranged_cell;

/* What child `j` of arranged group `at` needs a cell for: its extent, and in a grid an empty
 * group's nothing, which keeps its cell empty. */
static litryn_result cell_extent(collector *c, litryn_publishing_node *nodes, size_t at, size_t j,
                                 exact_box *out)
{
    TRY(child_extent(c, nodes, j, out));
    if (!out->any && nodes[j].kind == LITRYN_PUBLISHING_NODE_GROUP && nodes[j].end == j + 1 &&
        litryn_publish_effect_of(c->model, &nodes[at])->arrange == LITRYN_PUBLISHING_ARRANGE_GRID)
    {
        const litryn_quantity zero =
            as_length((litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
        *out = (exact_box){.lo = {zero, zero}, .hi = {zero, zero}, .any = true};
    }
    return LITRYN_OK;
}

/* Arrange (LANGUAGE §5), first in processing order: each direct child of group `at` that
 * occupies anything takes the next cell, row by row, of a grid running from (0, 0) in the
 * group's coordinates: one row for `row`, one column for `column`, `columns` wide (or as many
 * columns as `rows` needs) for `grid`. A column is as wide as its widest child and a row as tall
 * as its tallest, with `gap` between them; a child stands in its cell by content-align, and its
 * own x and y only say where its extent starts, which the move cancels. All exact. */
static litryn_result group_arrange(collector *c, litryn_publishing_node *nodes, size_t at)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(c->model, &nodes[at]);
    litryn_vector cells;
    TRY(litryn_vector_init(&cells, c->model->allocator, sizeof(arranged_cell),
                           _Alignof(arranged_cell)));
    litryn_vector sizes;
    litryn_result r = litryn_vector_init(&sizes, c->model->allocator, sizeof(litryn_quantity),
                                         _Alignof(litryn_quantity));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&cells);
        return r;
    }
    size_t count = 0;
    for (size_t j = at + 1; r == LITRYN_OK && j < nodes[at].end; j = nodes[j].end)
    {
        litryn_publishing_effect *child = litryn_publish_effect_mut(c->model, j);
        if (child)
        {
            child->arranged = false; /* The neutral effect is not arranged. */
        }
        arranged_cell cell = {.node = j};
        r = cell_extent(c, nodes, at, j, &cell.box);
        if (r == LITRYN_OK && cell.box.any)
        {
            r = litryn_vector_append(&cells, &cell, 1);
            ++count;
        }
    }
    const size_t columns =
        !count                                        ? 1
        : e->arrange == LITRYN_PUBLISHING_ARRANGE_ROW ? count
        : e->arrange == LITRYN_PUBLISHING_ARRANGE_COLUMN
            ? 1
            : (e->arrange_rows ? 1 + (count - 1) / e->arrange_count : e->arrange_count);
    const size_t rows = count ? 1 + (count - 1) / columns : 1;
    const litryn_quantity zero =
        as_length((litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}});
    /* Each column's width and start, then each row's height and start. */
    if (r == LITRYN_OK)
    {
        r = columns > SIZE_MAX / 2 || rows > SIZE_MAX / 2 - columns
                ? LITRYN_ERROR_OVERFLOW
                : litryn_vector_reserve(&sizes, 2 * (columns + rows));
    }
    for (size_t k = 0; r == LITRYN_OK && k < 2 * (columns + rows); ++k)
    {
        r = litryn_vector_append(&sizes, &zero, 1);
    }
    /* Both dimensions are positive. Even an empty grid needs one row and one column. */
    if (r == LITRYN_OK && !sizes.data)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_quantity *width = r == LITRYN_OK ? sizes.data : NULL;
    litryn_quantity *across = width ? width + columns : NULL;
    litryn_quantity *height = width ? across + columns : NULL;
    litryn_quantity *down = width ? height + rows : NULL;
    const arranged_cell *taken = cells.data;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        litryn_quantity *span[2] = {&width[k % columns], &height[k / columns]};
        for (size_t axis = 0; r == LITRYN_OK && axis < 2; ++axis)
        {
            litryn_quantity extent;
            bool wider = false;
            r = litryn_publish_exact_step(taken[k].box.hi[axis], taken[k].box.lo[axis],
                                          LITRYN_AUTHORED_OPERATOR_SUBTRACT, &extent);
            r = r == LITRYN_OK ? litryn_publish_exact_less(*span[axis], extent, &wider) : r;
            *span[axis] = r == LITRYN_OK && wider ? extent : *span[axis];
        }
    }
    const litryn_quantity gap = as_length(e->gap);
    for (size_t k = 1; r == LITRYN_OK && k < columns + rows; ++k)
    {
        /* Starts: the one before, its extent and a gap; rows start again at zero. */
        if (k == columns)
        {
            continue;
        }
        const bool row = k > columns;
        litryn_quantity *start = row ? &down[k - columns] : &across[k];
        r = litryn_publish_exact_step(row ? down[k - columns - 1] : across[k - 1],
                                      row ? height[k - columns - 1] : width[k - 1],
                                      LITRYN_AUTHORED_OPERATOR_ADD, start);
        r = r == LITRYN_OK
                ? litryn_publish_exact_step(*start, gap, LITRYN_AUTHORED_OPERATOR_ADD, start)
                : r;
    }
    static const litryn_quantity_rational shares[3] = {{0, 1, false}, {1, 2, false}, {1, 1, false}};
    const unsigned position[2] = {e->content_align % 3u, e->content_align / 3u};
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        const exact_box own = taken[k].box;
        const size_t cell[2] = {k % columns, k / columns};
        const litryn_quantity starts[2] = {across[cell[0]], down[cell[1]]};
        const litryn_quantity spans[2] = {width[cell[0]], height[cell[1]]};
        litryn_quantity_length moved[2];
        for (size_t axis = 0; r == LITRYN_OK && axis < 2; ++axis)
        {
            /* start + (cell - extent) * share - own start. */
            const litryn_quantity share = {.kind = LITRYN_QUANTITY_SCALAR,
                                           .as.scalar = shares[position[axis]]};
            litryn_quantity extent;
            litryn_quantity shift;
            r = litryn_publish_exact_step(own.hi[axis], own.lo[axis],
                                          LITRYN_AUTHORED_OPERATOR_SUBTRACT, &extent);
            r = r == LITRYN_OK ? litryn_publish_exact_step(
                                     spans[axis], extent, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &shift)
                               : r;
            r = r == LITRYN_OK ? litryn_publish_exact_step(
                                     shift, share, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &shift)
                               : r;
            r = r == LITRYN_OK ? litryn_publish_exact_step(shift, starts[axis],
                                                           LITRYN_AUTHORED_OPERATOR_ADD, &shift)
                               : r;
            r = r == LITRYN_OK ? litryn_publish_exact_step(
                                     shift, own.lo[axis], LITRYN_AUTHORED_OPERATOR_SUBTRACT, &shift)
                               : r;
            if (r == LITRYN_OK)
            {
                moved[axis] = shift.as.length;
            }
        }
        litryn_publishing_effect *child = NULL;
        r = r == LITRYN_OK ? litryn_publish_effect_own(c->model, taken[k].node, &child)
                           : r; /* Its own from the start. */
        if (r == LITRYN_OK)
        {
            child->arrange_shift[0] = moved[0];
            child->arrange_shift[1] = moved[1];
            child->arranged = true;
        }
    }
    litryn_vector_destroy(&sizes);
    litryn_vector_destroy(&cells);
    if (r == LITRYN_ERROR_LIMIT)
    {
        c->report.origin = nodes[at].whole;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    return r;
}

/* The fit of LANGUAGE §5, exactly: children = T(align share of the free space - scale *
 * content start) * S(scale) * child, then materialized once, as a scale is. */
static litryn_result group_fit(collector *c, litryn_publishing_node *nodes, size_t at,
                               const exact_box *content)
{
    litryn_publishing_effect *e;
    TRY(litryn_publish_effect_own(c->model, at, &e)); /* Its own already: it has a fit. */
    litryn_quantity size[2];
    litryn_quantity scale[2];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        TRY(litryn_publish_exact_step(content->hi[axis], content->lo[axis],
                                      LITRYN_AUTHORED_OPERATOR_SUBTRACT, &size[axis]));
        if (!size[axis].as.length.absolute.numerator)
        {
            /* No area to scale: a line alone, or nothing. */
            return hinted(c, nodes[at].whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
        }
        TRY(litryn_publish_exact_step(as_length(e->box[axis]), size[axis],
                                      LITRYN_AUTHORED_OPERATOR_DIVIDE, &scale[axis]));
    }
    if (e->fit != LITRYN_PUBLISHING_FIT_STRETCH)
    {
        bool narrower = false;
        TRY(litryn_publish_exact_less(scale[0], scale[1], &narrower));
        const bool first = e->fit == LITRYN_PUBLISHING_FIT_CONTAIN ? narrower : !narrower;
        scale[first ? 1 : 0] = scale[first ? 0 : 1];
    }
    static const litryn_quantity_rational shares[3] = {{0, 1, false}, {1, 2, false}, {1, 1, false}};
    const unsigned position[2] = {e->content_align % 3u, e->content_align / 3u};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity scaled;
        litryn_quantity free_space;
        litryn_quantity offset;
        litryn_quantity start;
        const litryn_quantity share = {.kind = LITRYN_QUANTITY_SCALAR,
                                       .as.scalar = shares[position[axis]]};
        TRY(litryn_publish_exact_step(scale[axis], size[axis], LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &scaled));
        TRY(litryn_publish_exact_step(as_length(e->box[axis]), scaled,
                                      LITRYN_AUTHORED_OPERATOR_SUBTRACT, &free_space));
        TRY(litryn_publish_exact_step(free_space, share, LITRYN_AUTHORED_OPERATOR_MULTIPLY,
                                      &offset));
        TRY(litryn_publish_exact_step(scale[axis], content->lo[axis],
                                      LITRYN_AUTHORED_OPERATOR_MULTIPLY, &start));
        TRY(litryn_publish_exact_step(offset, start, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &offset));
        e->fit_scale[axis] = scale[axis].as.scalar;
        e->fit_offset[axis] = offset.as.length;
    }
    litryn_affine fit = litryn_affine_identity();
    TRY(litryn_publish_fixed_ratio(e->fit_scale[0], &fit.a));
    TRY(litryn_publish_fixed_ratio(e->fit_scale[1], &fit.d));
    TRY(litryn_publish_signed_units(e->fit_offset[0], &fit.e));
    TRY(litryn_publish_signed_units(e->fit_offset[1], &fit.f));
    if (!fit.a || !fit.d)
    {
        return LITRYN_ERROR_LIMIT; /* Too small to keep: singular once materialized. */
    }
    e->fit_matrix = fit;
    return LITRYN_OK;
}

/* A fitted group's map for its children, from their bounds. Arithmetic beyond what a quantity or
 * Q31.32 holds refuses at the group. */
static litryn_result node_fit(collector *c, litryn_publishing_node *nodes, size_t i)
{
    exact_box content = {0};
    litryn_result r = LITRYN_OK;
    for (size_t j = i + 1; r == LITRYN_OK && j < nodes[i].end; j = nodes[j].end)
    {
        exact_box child;
        r = child_bounds(c, nodes, j, &child);
        if (r == LITRYN_OK && child.any)
        {
            r = box_join(&content, child.lo, child.hi);
        }
    }
    if (r == LITRYN_OK && !content.any)
    {
        return hinted(c, nodes[i].whole, LITRYN_PUBLISHING_HINT_GROUP_FIT);
    }
    r = r == LITRYN_OK ? group_fit(c, nodes, i, &content) : r;
    if (r == LITRYN_ERROR_LIMIT)
    {
        c->report.origin = nodes[i].whole;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    return r;
}

/* Points per verb: MOVE and LINE one, QUAD two, CUBIC three, CLOSE none. */
static size_t verb_points(litryn_path_verb verb)
{
    return verb == LITRYN_PATH_CUBIC   ? 3u
           : verb == LITRYN_PATH_QUAD  ? 2u
           : verb == LITRYN_PATH_CLOSE ? 0u
                                       : 1u;
}

/* Append `count` segments, each point moved by (dx, dy) then mapped, as one operand. */
static litryn_result outline_run(const litryn_path_segment *from, size_t count, int64_t dx,
                                 int64_t dy, const litryn_affine *map, litryn_vector *points,
                                 litryn_vector *runs)
{
    const size_t run[2] = {points->length, count};
    for (size_t s = 0; s < count; ++s)
    {
        litryn_path_segment seg = from[s];
        for (size_t p = 0; p < verb_points(seg.verb); ++p)
        {
            if ((dx > 0 && seg.x[p] > INT64_MAX - dx) || (dx < 0 && seg.x[p] < INT64_MIN - dx) ||
                (dy > 0 && seg.y[p] > INT64_MAX - dy) || (dy < 0 && seg.y[p] < INT64_MIN - dy))
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_affine_apply(map, seg.x[p] + dx, seg.y[p] + dy, &seg.x[p], &seg.y[p]));
        }
        TRY(litryn_vector_append(points, &seg, 1));
    }
    return count ? litryn_vector_append(runs, run, 1) : LITRYN_OK;
}

/* A box from its start and size on each axis, as paint materializes it: the far edge the exact
 * sum, each edge rounded once. */
static litryn_result outline_extent(const litryn_quantity_length *at,
                                    const litryn_quantity_length *size, int64_t box[4])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const litryn_quantity start = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = at[axis]};
        const litryn_quantity extent = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = size[axis]};
        litryn_quantity end;
        litryn_quantity_outcome outcome;
        TRY(litryn_quantity_binary(start, extent, LITRYN_AUTHORED_OPERATOR_ADD, &outcome, &end));
        if (outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_publish_signed_units(at[axis], &box[axis]));
        TRY(litryn_publish_signed_units(end.as.length, &box[axis + 2]));
        if (box[axis] >= box[axis + 2])
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    return LITRYN_OK;
}

/* How far a line reaches past the outline it is drawn on. */
static litryn_result line_outside(const litryn_line_value *line, litryn_quantity_length width,
                                  int64_t *out)
{
    TRY(litryn_publish_signed_units(width, out));
    *out = line->align == LITRYN_LINE_ALIGN_INSIDE    ? 0
           : line->align == LITRYN_LINE_ALIGN_OUTSIDE ? *out
                                                      : *out / 2;
    return LITRYN_OK;
}

/* How far a shape's stroke reaches past its outline: at a box's top, right, bottom and left. */
static litryn_result stroke_outside(const litryn_publishing *m, const litryn_publishing_graphic *g,
                                    int64_t out[4])
{
    const litryn_line_value *line = &parts_of(m, g).line->line;
    const litryn_publishing_stroke_edges *edges =
        g->edges ? (const litryn_publishing_stroke_edges *)m->box_edges.data + g->edges - 1 : NULL;
    for (size_t k = 0; k < 4; ++k)
    {
        out[k] = 0;
        if (edges && (edges->written & 1u << k) && edges->edge[k].line.painted)
        {
            TRY(line_outside(&edges->edge[k].line, edges->edge[k].line.width, &out[k]));
        }
        else if (!edges && (g->paints & LITRYN_PUBLISHING_STROKED))
        {
            TRY(line_outside(line, g->lengths[4], &out[k]));
        }
    }
    return LITRYN_OK;
}

/* A box's outline as a rectangle's, with the corners of its paint, NULL for one that paints
 * nothing, and, `stroked`, as far out as the paint's stroke goes. */
static litryn_result outline_box(const litryn_publishing *m, const litryn_quantity_length *at,
                                 const litryn_quantity_length *size,
                                 const litryn_publishing_graphic *paint, bool stroked,
                                 const litryn_affine *map, litryn_vector *points,
                                 litryn_vector *runs)
{
    int64_t box[4] = {0};
    TRY(outline_extent(at, size, box));
    int64_t radius[4] = {0, 0, 0, 0};
    const litryn_publishing_corner *corner = paint ? &parts_of(m, paint).corner->corner : NULL;
    for (size_t q = 0; corner && corner->form && q < 4; ++q)
    {
        TRY(litryn_publish_signed_units(corner->radius[q], &radius[q]));
    }
    litryn_path_corners_clamp(box[2] - box[0], box[3] - box[1], radius);
    if (paint && stroked)
    {
        int64_t out[4];
        TRY(stroke_outside(m, paint, out));
        for (size_t q = 0; q < 4; ++q)
        {
            /* Corner q is between edges q - 1 and q, top-left between the left and the top. */
            const int64_t wider = out[q] > out[(q + 3) % 4] ? out[q] : out[(q + 3) % 4];
            radius[q] += radius[q] ? wider : 0;
        }
        box[0] -= out[3];
        box[1] -= out[0];
        box[2] += out[1];
        box[3] += out[2];
    }
    litryn_path_segment ring[10];
    size_t count = 0;
    TRY(litryn_path_rounded_rectangle_segments(box[0], box[1], box[2], box[3], radius, ring,
                                               &count));
    return outline_run(ring, count, 0, 0, map, points, runs);
}

/* A placed object's outline, its area as it is drawn, through `map` from its own coordinates; a
 * line has none. `margin`, where it isn't NULL, takes in how far its stroke reaches past it: a
 * box's in the outline, another's in *margin. */
static litryn_result outline_leaf(const litryn_publishing *m, const litryn_publishing_node *n,
                                  const litryn_affine *map, int64_t *margin, litryn_vector *points,
                                  litryn_vector *runs)
{
    const litryn_publishing_graphic *paints = m->frame_paints.data;
    const litryn_quantity_length *at;
    const litryn_quantity_length *size;
    const litryn_publishing_graphic *paint = NULL;
    litryn_quantity_length measured[2];
    size_t shape = SIZE_MAX;
    if (n->kind == LITRYN_PUBLISHING_NODE_FRAME)
    {
        const litryn_publishing_frame *f =
            (const litryn_publishing_frame *)m->frames.data + n->object;
        at = f->lengths + LITRYN_PUBLISHING_X;
        size = f->lengths + LITRYN_PUBLISHING_WIDTH;
        paint = f->paint_box ? paints + f->paint_box - 1 : NULL;
        shape = f->shaped && !f->along ? f->shape : SIZE_MAX;
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_TEXT)
    {
        const litryn_publishing_furniture *f =
            (const litryn_publishing_furniture *)m->furniture.data + n->object;
        at = f->lengths;
        size = f->lengths + 2;
        paint = f->paint_box ? paints + f->paint_box - 1 : NULL;
        shape = f->outline.shaped && !f->outline.along ? f->outline.shape : SIZE_MAX;
    }
    else if (n->kind == LITRYN_PUBLISHING_NODE_IMAGE)
    {
        const litryn_publishing_image *image =
            (const litryn_publishing_image *)m->images.data + n->object;
        TRY(litryn_publishing_image_size(
            image, (const litryn_publishing_resource *)m->resources.data + image->resource,
            measured));
        at = image->lengths;
        size = measured;
    }
    else
    {
        const litryn_publishing_graphic *g =
            (const litryn_publishing_graphic *)m->graphics.data + n->object;
        if (g->kind == LITRYN_PUBLISHING_LINE)
        {
            return LITRYN_OK;
        }
        at = g->lengths;
        size = g->lengths + 2;
        paint = g;
        shape = g->shape;
    }
    const bool path = paint && paint->kind == LITRYN_PUBLISHING_PATH;
    const bool ellipse = paint && paint->kind == LITRYN_PUBLISHING_ELLIPSE;
    if (!path && !ellipse && shape == SIZE_MAX)
    {
        return outline_box(m, at, size, paint, margin != NULL, map, points, runs);
    }
    if (margin && paint)
    {
        int64_t out[4];
        TRY(stroke_outside(m, paint, out));
        *margin = out[0];
    }
    if (ellipse)
    {
        int64_t box[4];
        litryn_path_segment ring[6];
        TRY(outline_extent(at, size, box));
        TRY(litryn_path_ellipse_segments(box[0], box[1], box[2], box[3], ring));
        return outline_run(ring, 6, 0, 0, map, points, runs);
    }
    /* A path's or a shape's segments, its origin at x and y. */
    int64_t origin[2];
    TRY(litryn_publish_signed_units(at[0], &origin[0]));
    TRY(litryn_publish_signed_units(at[1], &origin[1]));
    const litryn_publishing_shape *row =
        path ? NULL : (const litryn_publishing_shape *)m->shapes.data + shape;
    const size_t first = path ? paint->segments : row->segments;
    return outline_run((const litryn_path_segment *)m->path_segments.data + first,
                       path ? paint->segment_count : row->segment_count, origin[0], origin[1], map,
                       points, runs);
}

/* Node k's outline as `clip: outline` takes it (never its stroke or ink), through `map` from its
 * parent's children's coordinates to the clip's. A group's is its children's. */
static litryn_result outline_node(collector *c, const litryn_publishing_node *nodes, size_t k,
                                  const litryn_affine *map, litryn_vector *points,
                                  litryn_vector *runs)
{
    const litryn_publishing_node *n = nodes + k;
    const litryn_publishing_effect *e = litryn_publish_effect_of(c->model, n);
    litryn_affine here;
    TRY(litryn_affine_multiply(map, &e->matrix, &here));
    if (n->kind == LITRYN_PUBLISHING_NODE_INSTANCE || n->kind == LITRYN_PUBLISHING_NODE_TEXT)
    {
        /* A use of an artwork, or text: its outline is its artwork's, per use. */
        return hinted(c, n->whole, LITRYN_PUBLISHING_HINT_CLIP_OUTLINE);
    }
    if (n->kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        return outline_leaf(c->model, n, &here, NULL, points, runs);
    }
    if (e->clip != SIZE_MAX || e->clip_id[0])
    {
        /* A clip inside would cut what shows of its children: not combined here. */
        return hinted(c, e->clip_origin, LITRYN_PUBLISHING_HINT_CLIP_OUTLINE);
    }
    litryn_affine inner = here;
    if (e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        TRY(litryn_affine_multiply(&here, &e->fit_matrix, &inner));
    }
    for (size_t j = k + 1; j < n->end; j = nodes[j].end)
    {
        TRY(outline_node(c, nodes, j, &inner, points, runs));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_object_outline(collector *c, litryn_publishing_node *nodes, size_t k,
                                            int64_t *margin, litryn_vector *points,
                                            litryn_vector *runs, litryn_affine *map)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_node *n = nodes + k;
    const litryn_affine same = litryn_affine_identity();
    const litryn_quantity_length zero[2] = {{.absolute = {0, 1, false}, .em = {0, 1, false}},
                                            {.absolute = {0, 1, false}, .em = {0, 1, false}}};
    const bool use = n->kind == LITRYN_PUBLISHING_NODE_INSTANCE;
    *map = n->world;
    if (!use && n->kind != LITRYN_PUBLISHING_NODE_GROUP)
    {
        return outline_leaf(m, n, &same, margin, points, runs);
    }
    const litryn_publishing_effect *e = litryn_publish_effect_of(m, n);
    if (!use && e->has_box)
    {
        return outline_box(m, zero, e->box, NULL, false, &same, points, runs);
    }
    *map = n->content;
    exact_box held = {0};
    if (use)
    {
        const size_t artwork =
            ((const litryn_publishing_placement *)m->placements.data)[n->object].artwork;
        TRY(artwork == SIZE_MAX ? LITRYN_OK : artwork_extent(c, artwork, n->whole, &held));
    }
    for (size_t j = k + 1; !use && j < n->end; j = nodes[j].end)
    {
        exact_box child;
        TRY(child_bounds(c, nodes, j, &child));
        TRY(child.any ? box_join(&held, child.lo, child.hi) : LITRYN_OK);
    }
    if (!held.any)
    {
        return LITRYN_OK;
    }
    int64_t box[4];
    TRY(box_units(&held, box));
    litryn_path_segment ring[5];
    TRY(litryn_path_rectangle_segments(box[0], box[1], box[2], box[3], ring));
    return outline_run(ring, 5, 0, 0, &same, points, runs);
}

/* `clip: outline` (LANGUAGE §5): group i's children's outlines in its clip's coordinates (its
 * box's, after its fit, before its transform), as one path row: one child's exactly as drawn, more
 * their union as the booleans make it, integer arithmetic on the boolean grid. */
litryn_result litryn_publish_group_outline(collector *c, litryn_publishing_node *nodes, size_t i)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_effect *e = litryn_publish_effect_of(m, &nodes[i]);
    c->shape_work = LITRYN_PUBLISHING_SHAPE_WORK; /* Each outline its own budget, as a shape. */
    litryn_vector points;
    litryn_vector runs;
    litryn_vector result;
    TRY(litryn_vector_init(&points, m->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&runs, m->allocator, 2 * sizeof(size_t), _Alignof(size_t));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&points);
        return r;
    }
    r = litryn_vector_init(&result, m->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&runs);
        litryn_vector_destroy(&points);
        return r;
    }
    const litryn_affine map =
        e->fit != LITRYN_PUBLISHING_FIT_NONE ? e->fit_matrix : litryn_affine_identity();
    for (size_t j = i + 1; r == LITRYN_OK && j < nodes[i].end; j = nodes[j].end)
    {
        r = outline_node(c, nodes, j, &map, &points, &runs);
    }
    const size_t (*run)[2] = runs.data;
    if (r == LITRYN_OK && !runs.length)
    {
        r = hinted(c, e->clip_origin, LITRYN_PUBLISHING_HINT_CLIP_OUTLINE);
    }
    else if (r == LITRYN_OK && runs.length == 1)
    {
        r = litryn_vector_append(&result, (const litryn_path_segment *)points.data + run[0][0],
                                 run[0][1]);
    }
    /* The union in batches the boolean takes: the result so far, then the next operands. */
    for (size_t next = 0; r == LITRYN_OK && runs.length > 1 && next < runs.length;)
    {
        litryn_path_operand inputs[LITRYN_PATH_MAX_OPERANDS];
        size_t count = 0;
        litryn_vector done;
        r = litryn_vector_init(&done, m->allocator, sizeof(litryn_path_segment),
                               _Alignof(litryn_path_segment));
        if (r != LITRYN_OK)
        {
            break;
        }
        if (next)
        {
            inputs[count++] = (litryn_path_operand){result.data, result.length};
        }
        while (count < LITRYN_PATH_MAX_OPERANDS && next < runs.length)
        {
            inputs[count++] = (litryn_path_operand){
                (const litryn_path_segment *)points.data + run[next][0], run[next][1]};
            ++next;
        }
        litryn_path_limits limits = {.segments = LITRYN_PUBLISHING_SHAPE_SEGMENTS,
                                     .work = (size_t)c->shape_work};
        r = litryn_path_combine(LITRYN_PATH_UNION, inputs, count, &limits, &done);
        if (r == LITRYN_OK)
        {
            c->shape_work = limits.work;
            litryn_vector swap = result;
            result = done;
            done = swap;
        }
        litryn_vector_destroy(&done);
    }
    if (r == LITRYN_OK && (!result.length || result.length > LITRYN_PUBLISHING_SHAPE_SEGMENTS))
    {
        r = LITRYN_ERROR_LIMIT;
    }
    const size_t first = m->path_segments.length;
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&m->path_segments, result.data, result.length);
    }
    litryn_vector_destroy(&result);
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&points);
    if (r == LITRYN_ERROR_LIMIT)
    {
        return hinted(c, e->clip_origin, LITRYN_PUBLISHING_HINT_CLIP_OUTLINE);
    }
    TRY(r);
    litryn_publishing_shape *row = (litryn_publishing_shape *)m->shapes.data + e->clip;
    row->segments = first;
    row->segment_count = m->path_segments.length - first;
    return LITRYN_OK;
}

/* Local map and accumulated maps of one tree row, once its parent's are known. */
litryn_result litryn_publish_node_matrix(collector *c, litryn_publishing_node *nodes, size_t i)
{
    litryn_publishing *m = c->model;
    const litryn_affine parent =
        nodes[i].parent == SIZE_MAX ? litryn_affine_identity() : nodes[nodes[i].parent].content;
    litryn_affine local;
    TRY(own_matrix(c, &nodes[i], &local));
    litryn_publishing_effect *e = litryn_publish_effect_mut(m, i);
    if (e && e->arranged)
    {
        /* Where its parent's arrangement puts it, outside its own map (LANGUAGE §5). */
        litryn_affine shift = litryn_affine_identity();
        TRY(litryn_publish_signed_units(e->arrange_shift[0], &shift.e));
        TRY(litryn_publish_signed_units(e->arrange_shift[1], &shift.f));
        const litryn_affine own = local;
        const litryn_result moved = litryn_affine_multiply(&shift, &own, &local);
        if (moved != LITRYN_OK)
        {
            c->report.origin = nodes[i].whole;
            return moved == LITRYN_ERROR_LIMIT
                       ? refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX)
                       : moved;
        }
    }
    /* The neutral effect holds the identity map, the only one a node without its own has. */
    if (e || memcmp(&local, &neutral_effect.matrix, sizeof(local)))
    {
        TRY(litryn_publish_effect_own(m, i, &e));
        e->matrix = local;
    }
    if (e && e->arrange && !extent_kept(c, i))
    {
        /* Its children's places, before its fit reads their bounds, unless it was measured. */
        TRY(group_arrange(c, nodes, i));
    }
    if (e && e->has_opacity)
    {
        TRY(litryn_publish_fixed_ratio(e->opacity, &e->opacity_fixed));
    }
    litryn_result composed = litryn_affine_multiply(&parent, &local, &nodes[i].world);
    nodes[i].content = nodes[i].world;
    if (composed == LITRYN_OK && e && e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        TRY(node_fit(c, nodes, i));
        c->report.origin = nodes[i].whole;
        composed = litryn_affine_multiply(&nodes[i].world,
                                          &litryn_publish_effect_of(m, &nodes[i])->fit_matrix,
                                          &nodes[i].content);
    }
    if (composed != LITRYN_OK)
    {
        return composed == LITRYN_ERROR_LIMIT
                   ? refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX)
                   : composed;
    }
    return LITRYN_OK;
}

static int handle_order(const void *a, const void *b)
{
    const litryn_u32 x = ((const litryn_authored_handle *)a)->index;
    const litryn_u32 y = ((const litryn_authored_handle *)b)->index;
    return (x > y) - (x < y);
}

/* A shape written in text or as a figure's picture (LANGUAGE §5, §8) is drawn as an unnamed
 * \\artwork holding it alone, keyed by its spelling (litryn_publishing_drawn_key): one owner for
 * shapes spelled alike, which typography places as an artwork's use and measures by its bounds.
 * Its `anchor`, `align` and `span` are typography's; everything else is read as the same shape in
 * an artwork is, so the two are one drawing by construction. A visual command's call there is
 * drawn alike, as the group holding its Lua's visual that a tree draws (tree_visual): a call's
 * answer is keyed by its command and the exact values bound (litryn_publish_lua_lookup), and
 * declarations are one per document, so calls spelled alike draw one visual and share its owner
 * too. */
/* Draws `site` as an unnamed artwork keyed by its spelling, unless one spelled alike is drawn
 * already; *at is its new owner, or SIZE_MAX. `in_text` when it stands in text itself. */
litryn_result litryn_publish_draw_site(collector *c, litryn_authored_handle site, bool called,
                                       bool in_text, size_t *at)
{
    litryn_publishing *m = c->model;
    *at = SIZE_MAX;
    litryn_publishing_owner owner = {.drawn = "",
                                     .kind = LITRYN_PUBLISHING_OWNER_ARTWORK,
                                     .id = "",
                                     .sequence = SIZE_MAX,
                                     .called = called};
    TRY(litryn_publish_whole(c, site, &owner.whole));
    owner.declaration = owner.whole;
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_BYTES, owner.whole.length));
    litryn_spelling key;
    litryn_spelling_init(&key, m->allocator);
    litryn_result keyed = litryn_publishing_drawn_key(m->allocator, c->authored, &owner.whole,
                                                      m->id, m->source, &key);
    if (keyed == LITRYN_OK)
    {
        keyed = held_name(m, key.bytes, key.length, &owner.drawn);
    }
    litryn_spelling_destroy(&key);
    TRY(keyed);
    const litryn_publishing_owner *owners = m->owners.data;
    size_t alike = 0;
    while (alike < m->owners.length && strcmp(owners[alike].drawn, owner.drawn))
    {
        ++alike;
    }
    if (alike < m->owners.length)
    {
        bool stands = true;
        TRY(litryn_publish_stands_for(c, owner.drawn, owners[alike].whole, &stands));
        if (stands)
        {
            return LITRYN_OK;
        }
        c->builds->apart = true;
    }
    owner.first = owner.end = m->nodes.length;
    const size_t index = m->owners.length;
    TRY(litryn_vector_append(&m->owners, &owner, 1));
    c->tree_owner = index;
    c->tree_parent = SIZE_MAX;
    c->tree_depth = 0;
    c->tree_kind = owner.kind;
    c->tree_page = ((const litryn_publishing_owner *)m->owners.data)[index].id;
    c->tree_number = 0;
    c->drawn_text = in_text;
    c->drawn_picture = true;
    const litryn_result drawn = litryn_publish_tree_child(c, site);
    c->drawn_text = c->drawn_picture = false;
    TRY(drawn);
    ((litryn_publishing_owner *)m->owners.data)[index].end = m->nodes.length;
    *at = index;
    return LITRYN_OK;
}

bool litryn_publishing_composing_option(const char *option, bool group)
{
    static const char *const grouped[] = {"arrange", "columns", "rows",   "gap",    "rotation",
                                          "scale",   "skew",    "origin", "matrix", "mask",
                                          "opacity", "blend",   "shadow", "glow",   "feather"};
    static const char *const imaged[] = {"pdf-page", "pdf-box"};
    const char *const *names = group ? grouped : imaged;
    const size_t count =
        group ? sizeof(grouped) / sizeof(*grouped) : sizeof(imaged) / sizeof(*imaged);
    for (size_t k = 0; k < count; ++k)
    {
        if (!strcmp(option, names[k]))
        {
            return true;
        }
    }
    return false;
}

/* Whether artwork `artwork` holds a frame with its own text (LANGUAGE §3). */
static bool holds_text(const litryn_publishing *m, size_t artwork)
{
    const litryn_publishing_owner *art = (const litryn_publishing_owner *)m->owners.data + artwork;
    const litryn_publishing_node *nodes = m->nodes.data;
    for (size_t at = art->first; artwork < m->owners.length && at < art->end; ++at)
    {
        if (nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT)
        {
            return true;
        }
    }
    return false;
}

/* The name a call `h` written in text uses, as the document names it: its own, the library's in
 * a library's artwork (`\\dot` there is `\\house.dot`), or a qualified one, `\\house.dot`;
 * `*named` false for any other spelling. */
static litryn_result call_name(collector *c, litryn_authored_handle h, const char **command,
                               bool *named)
{
    bool simple = false;
    TRY(litryn_publish_simple_name(c, h, command, &simple));
    if (simple)
    {
        *named = true;
        return built_in_command(*command) ? LITRYN_OK
                                          : litryn_publish_library_declared(c, h, command);
    }
    return litryn_publish_qualified_call(c, h, command, named);
}

/* Whether entry `e` of a use of declared artwork `artwork` gives one of its inputs or, with
 * `sizes`, its size, `width:` or `height:` (LANGUAGE §5 "Placed pictures size alike"): either draws
 * the artwork as that use makes it. */
static litryn_result entry_input(collector *c, litryn_authored_entry e, size_t artwork, bool sizes,
                                 bool *out)
{
    *out = false;
    litryn_authored_node_info binding;
    TRY(node(c, e.target, &binding));
    if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
    {
        return LITRYN_OK;
    }
    const char *key = "";
    const litryn_publishing_report before = c->report;
    const litryn_result named = litryn_publish_name(c, e.target, &key);
    if (named == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        c->report = before; /* No name an input has. */
        return LITRYN_OK;
    }
    TRY(named);
    const litryn_publishing_input *inputs = c->model->inputs.data;
    *out = sizes && (!strcmp(key, "width") || !strcmp(key, "height"));
    for (size_t k = 0; k < c->model->inputs.length && !*out; ++k)
    {
        *out = inputs[k].owner == artwork && !strcmp(inputs[k].id, key);
    }
    return LITRYN_OK;
}

/* Whether call `h` of declared artwork `artwork` gives an input or a size (entry_input). */
static litryn_result gives_input(collector *c, litryn_authored_handle h, size_t artwork, bool *out)
{
    *out = false;
    litryn_authored_node_info call;
    TRY(node(c, h, &call));
    for (size_t i = 0; i < call.entry_count && !*out; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (!omitted(c, e.target)) /* Left out: as if not written. */
        {
            TRY(entry_input(c, e, artwork, true, out));
        }
    }
    return LITRYN_OK;
}

/* What a picture's group holds, through its paragraphs: how many things, and the last. */
static litryn_result group_holds(collector *c, litryn_authored_handle content, size_t depth,
                                 size_t *count, litryn_authored_handle *last)
{
    litryn_authored_node_info n;
    TRY(node(c, content, &n));
    for (size_t i = 0; i < n.child_count && *count < 2; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(c->authored, content, i, &child));
        if (omitted(c, child))
        {
            continue; /* Left out: as if not written. */
        }
        TRY(node(c, child, &info));
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH && depth == 0)
        {
            TRY(group_holds(c, child, depth + 1, count, last));
        }
        else if (info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            *last = child;
            ++*count;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_group_picture(collector *c, litryn_authored_handle h,
                                           litryn_publish_placed_picture *out)
{
    const litryn_authored_handle none = litryn_authored_handle_null();
    litryn_authored_handle body;
    litryn_authored_handle only = none;
    size_t count = 0;
    *out = (litryn_publish_placed_picture){.image = none, .use = none};
    TRY(litryn_publish_declaration_body(c, h, &body));
    if (litryn_authored_handle_is_valid(body))
    {
        TRY(group_holds(c, body, 0, &count, &only));
    }
    out->placed = !count;
    litryn_authored_node_info info = {0};
    if (count == 1)
    {
        TRY(node(c, only, &info));
    }
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    const char *command = "";
    bool named = false;
    TRY(litryn_authored_result_construct(c->authored, only, &construct));
    TRY(litryn_publish_simple_name(c, only, &command, &named));
    if (named && !strcmp(command, "image"))
    {
        out->image = only;
        out->placed = true;
        return LITRYN_OK;
    }
    if (construct.core_form != LITRYN_AUTHORED_CORE_NONE)
    {
        return LITRYN_OK;
    }
    TRY(call_name(c, only, &command, &named));
    bool visual = false;
    litryn_command_manifest_entry entry;
    if (named)
    {
        TRY(litryn_publish_visual_entry(c, command, &entry, &visual));
    }
    if (!named || visual)
    {
        return LITRYN_OK;
    }
    const size_t artwork = litryn_publish_artwork_named(c->model, command);
    const bool text = artwork != SIZE_MAX && holds_text(c->model, artwork);
    out->placed = true;
    for (size_t i = 0; i < info.entry_count && out->placed; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, only, i, &e));
        out->placed = omitted(c, e.target);
        if (text && !out->placed)
        {
            TRY(entry_input(c, e, artwork, false, &out->placed));
        }
    }
    out->use = text && out->placed ? only : none;
    return LITRYN_OK;
}

/* Whether group or image `h`, in text or as a figure's picture, is drawn as an unnamed artwork
 * holding it (litryn_publish_draw_site): one that writes an option that composes it
 * (litryn_publishing_composing_option), and every group but one that only places a picture in its
 * box (litryn_publish_group_picture), which a use's box doesn't fit (LANGUAGE "Figures"). */
litryn_result litryn_publish_composed_picture(collector *c, litryn_authored_handle h, bool group,
                                              bool *out)
{
    *out = false;
    bool fitted = false;
    litryn_authored_node_info info;
    TRY(node(c, h, &info));
    for (size_t i = 0; i < info.entry_count && !*out; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info binding;
        TRY(node(c, e.target, &binding));
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || binding.kind != LITRYN_AUTHORED_BINDING)
        {
            continue;
        }
        const char *key = "";
        TRY(litryn_publish_name(c, e.target, &key));
        *out = litryn_publishing_composing_option(key, group);
        fitted |=
            group && (!strcmp(key, "fit") || !strcmp(key, "content-align") || !strcmp(key, "clip"));
    }
    if (group && !*out)
    {
        litryn_publish_placed_picture held;
        TRY(litryn_publish_group_picture(c, h, &held));
        *out = !held.placed || (fitted && !litryn_authored_handle_is_valid(held.image));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_still_picture(collector *c, litryn_authored_handle h, bool used,
                                           bool *out)
{
    if (used)
    {
        bool text;
        return litryn_publish_text_input_use(c, h, out, &text);
    }
    const char *command = "";
    bool simple = false;
    TRY(litryn_publish_simple_name(c, h, &command, &simple));
    const bool group = simple && !strcmp(command, "group");
    *out = true;
    return group || (simple && !strcmp(command, "image"))
               ? litryn_publish_composed_picture(c, h, group, out)
               : LITRYN_OK;
}

litryn_result litryn_publish_behind(collector *c, size_t noted, size_t i, size_t *out)
{
    const litryn_publishing_node *n = (const litryn_publishing_node *)c->model->nodes.data + i;
    const litryn_publishing_owner *owner =
        (const litryn_publishing_owner *)c->model->owners.data + n->owner;
    bool composed = true;
    if (c->builds->noted != noted && owner->drawn[0] && n->parent == SIZE_MAX && !n->generated &&
        n->kind == LITRYN_PUBLISHING_NODE_GROUP)
    {
        TRY(litryn_publish_composed_picture(c, n->call, true, &composed));
    }
    *out = composed ? i + 1 : n->end;
    return LITRYN_OK;
}

/* A drawn group holding text is placed by a use of it, as an artwork holding text is
 * (litryn_publish_text_uses): each copy layout places shows the text again, so that one in
 * repeated text is refused as such a use is. `at` is its owner, which the use's owner takes the key
 * of. */
static litryn_result drawn_text_use(collector *c, size_t at)
{
    litryn_publishing *m = c->model;
    litryn_publishing_owner *drawing = (litryn_publishing_owner *)m->owners.data + at;
    litryn_publishing_owner use = {.id = "",
                                   .drawn = drawing->drawn,
                                   .kind = LITRYN_PUBLISHING_OWNER_ARTWORK,
                                   .sequence = SIZE_MAX,
                                   .used = true,
                                   .first = m->nodes.length,
                                   .end = m->nodes.length + 1,
                                   .whole = drawing->whole,
                                   .declaration = drawing->declaration};
    const char *const id = drawing->id;
    drawing->drawn = "";
    litryn_publishing_placement row = {.artwork_id = id,
                                       .artwork = SIZE_MAX,
                                       .node = m->nodes.length,
                                       .use = true,
                                       .artwork_origin = use.whole};
    row.body = row.call = litryn_authored_handle_null();
    const litryn_publishing_node shown = {.id = "",
                                          .kind = LITRYN_PUBLISHING_NODE_INSTANCE,
                                          .owner = m->owners.length,
                                          .parent = SIZE_MAX,
                                          .object = m->placements.length,
                                          .leaves = 1,
                                          .world = litryn_affine_identity(),
                                          .content = litryn_affine_identity(),
                                          .end = m->nodes.length + 1,
                                          .whole = use.whole,
                                          .declaration = use.declaration};
    TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 2));
    TRY(litryn_vector_append(&m->owners, &use, 1));
    TRY(litryn_vector_append(&m->nodes, &shown, 1));
    return litryn_vector_append(&m->placements, &row, 1);
}

static bool in_body(litryn_authored_origin at, litryn_authored_origin body)
{
    return at.source_entry == body.source_entry && at.start >= body.start &&
           at.start - body.start < body.length;
}

/* Check the written text, even when no page selects it. A use's argument
 * can supply text at \\body from a different source file. */
bool litryn_publish_in_repeated(const collector *c, litryn_authored_origin at)
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_story *stories = m->stories.data;
    for (size_t i = m->single_story_count; i < m->stories.length; ++i)
    {
        if (in_body(at, stories[i].text))
        {
            return true;
        }
    }
    const litryn_authored_origin *arguments = c->use_bodies.data;
    for (size_t i = 0; i < c->use_bodies.length; ++i)
    {
        if (in_body(at, arguments[i]))
        {
            return true;
        }
    }
    return false;
}

/* Draws the picture `h` stands for in text or a figure. */
static litryn_result drawn_picture(collector *c, litryn_authored_handle h, size_t site)
{
    (void)site;
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    bool still = true;
    TRY(litryn_publish_still_picture(c, h, false, &still));
    if (!still)
    {
        /* What composed it is out since it was found: what it now holds is drawn in its place. */
        const size_t from = c->drawn_sites.length;
        TRY(litryn_publish_figure_site(c, h));
        for (size_t s = from; s < c->drawn_sites.length; ++s)
        {
            TRY(litryn_publish_node_unit(
                c, drawn_picture, ((const litryn_authored_handle *)c->drawn_sites.data)[s], s));
        }
        c->drawn_sites.length = from;
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(c->authored, h, &construct));
    /* Only a shape standing in text itself is placed there; one in a figure or a group is
     * placed by that, and a call's options are its command's arguments. */
    size_t at;
    TRY(litryn_publish_draw_site(c, h, construct.core_form == LITRYN_AUTHORED_CORE_NONE,
                                 construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED, &at));
    if (at == SIZE_MAX || !holds_text(c->model, at))
    {
        return LITRYN_OK;
    }
    litryn_authored_origin whole;
    TRY(litryn_publish_whole(c, h, &whole));
    return litryn_publish_in_repeated(c, whole)
               ? hinted(c, whole, LITRYN_PUBLISHING_HINT_NESTED_TEXT)
               : drawn_text_use(c, at);
}

/* Whether a page's, group's or artwork's tree or a decorations list read call `h`. */
static bool tree_read(const litryn_vector *read, litryn_authored_handle h)
{
    return read->length && bsearch(&h, read->data, read->length, sizeof(h), handle_order) != NULL;
}

static litryn_result drawn_pictures(collector *c, const litryn_vector *read)
{
    for (size_t s = 0; s < c->drawn_sites.length; ++s)
    {
        const litryn_authored_handle h = ((const litryn_authored_handle *)c->drawn_sites.data)[s];
        litryn_authored_construct_info construct;
        TRY(litryn_authored_result_construct(c->authored, h, &construct));
        if (construct.core_form == LITRYN_AUTHORED_CORE_NONE && tree_read(read, h))
        {
            continue; /* A tree's child, drawn there. */
        }
        TRY(litryn_publish_node_unit(c, drawn_picture, h, s));
    }
    return LITRYN_OK;
}

/* `walk` with the calls that trees have read so far, in order. */
static litryn_result past_trees(collector *c,
                                litryn_result (*walk)(collector *, const litryn_vector *))
{
    litryn_vector read;
    litryn_result r = litryn_publish_sorted(&c->model->tree_calls, handle_order, &read);
    r = r == LITRYN_OK ? walk(c, &read) : r;
    litryn_vector_destroy(&read);
    return r;
}

litryn_result litryn_publish_drawn_pictures(collector *c)
{
    return past_trees(c, drawn_pictures);
}

/* Whether `h` is a use of a declared artwork, by its simple name, that gives it inputs or a size,
 * whose artwork requires an input, or whose artwork holds text, which each copy of it shows
 * (litryn_publish_text_uses); *text when it holds text. */
litryn_result litryn_publish_text_input_use(collector *c, litryn_authored_handle h, bool *out,
                                            bool *text)
{
    *out = *text = false;
    const char *command = "";
    bool named = false;
    TRY(call_name(c, h, &command, &named));
    const size_t artwork = named ? litryn_publish_artwork_named(c->model, command) : SIZE_MAX;
    if (artwork == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(gives_input(c, h, artwork, out));
    const litryn_publishing_input *inputs = c->model->inputs.data;
    for (size_t k = 0; k < c->model->inputs.length && !*out; ++k)
    {
        *out = inputs[k].owner == artwork && inputs[k].required;
    }
    *text = holds_text(c->model, artwork);
    *out = *out || *text;
    return LITRYN_OK;
}

/* Draws use `h` as an unnamed artwork holding it alone (litryn_publish_draw_site), marked `used`.
 */
litryn_result litryn_publish_draw_use(collector *c, litryn_authored_handle h, bool in_text)
{
    size_t at;
    TRY(litryn_publish_draw_site(c, h, false, in_text, &at));
    if (at != SIZE_MAX)
    {
        ((litryn_publishing_owner *)c->model->owners.data)[at].used = true;
    }
    return LITRYN_OK;
}

/* A use of a declared artwork written in text (LANGUAGE §3, §5) that gives its artwork inputs,
 * whose artwork requires one, or whose artwork holds text, is drawn as an unnamed artwork holding
 * that use alone, keyed by its spelling as a shape there is (litryn_publish_draw_site): it draws
 * its artwork's instance with those inputs, as a use on a page does, and its natural size is that
 * instance's (litryn_publish_artwork_naturals); with text, each copy layout places shows that text
 * as the use's repeated text there (litryn_publish_text_places). Its `anchor`, `align`, `span`,
 * `alt` and nudge are typography's. Any other use is placed as its artwork itself. One holding text
 * written in repeated text (an artwork's frame, a use's or a decoration's body) is refused, as
 * a use with text inside an artwork is: its text would repeat inside repeated text. */
static litryn_result text_use(collector *c, litryn_authored_handle h, size_t site)
{
    (void)site;
    if (omitted(c, h))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    bool used = false, text = false;
    TRY(litryn_publish_text_input_use(c, h, &used, &text));
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    if (text && litryn_publish_in_repeated(c, at))
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_NESTED_TEXT);
    }
    return used ? litryn_publish_draw_use(c, h, true) : LITRYN_OK;
}

static litryn_result text_uses(collector *c, const litryn_vector *read)
{
    for (size_t s = 0; s < c->use_sites.length; ++s)
    {
        const use_site site = ((const use_site *)c->use_sites.data)[s];
        const litryn_authored_handle h = site.node;
        if (!c->libraries && litryn_publish_artwork_named(c->model, site.name) == SIZE_MAX)
        {
            continue; /* No artwork's: in a library's, a name there may be the library's. */
        }
        if (tree_read(read, h))
        {
            continue; /* A tree's or a decorations list's. */
        }
        TRY(litryn_publish_node_unit(c, text_use, h, s));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_text_uses(collector *c)
{
    return past_trees(c, text_uses);
}

/* A one-off mask is an unnamed \\artwork owned by its use, node `i`. */
static litryn_result inline_mask(collector *c, litryn_authored_handle body, size_t i)
{
    const litryn_publishing_effect *e = litryn_publish_effect_of(
        c->model, (const litryn_publishing_node *)c->model->nodes.data + i);
    litryn_publishing_owner owner = {.id = "",
                                     .drawn = "",
                                     .kind = LITRYN_PUBLISHING_OWNER_ARTWORK,
                                     .sequence = SIZE_MAX,
                                     .whole = e->mask_binding,
                                     .declaration = e->mask_binding};
    TRY(litryn_publish_whole(c, body, &owner.body));
    const size_t at = c->model->owners.length;
    TRY(litryn_publish_tree_owner(c, owner, "", 0, body));
    litryn_publishing_effect *own;
    TRY(litryn_publish_effect_own(c->model, i, &own)); /* Its own already: it has a mask. */
    own->mask = at;
    return LITRYN_OK;
}

/* Reading a mask may append rows, including further inline masks, which this same walk then
 * reaches. */
litryn_result litryn_publish_inline_masks(collector *c)
{
    for (size_t i = 0; i < c->model->nodes.length; ++i)
    {
        const litryn_publishing_effect *e = litryn_publish_effect_of(
            c->model, (const litryn_publishing_node *)c->model->nodes.data + i);
        if (e->mask_inline)
        {
            TRY(litryn_publish_unit(c, e->mask_binding, inline_mask, e->mask_body, i));
        }
    }
    return LITRYN_OK;
}

/* The instance whose input names a node of owner `owner` reads: its artwork's, else none. */
size_t litryn_publish_owner_scope(const collector *c, size_t owner)
{
    const artwork_instance *rows = c->model->artwork_instances.data;
    for (size_t i = 0; i < c->model->artwork_instances.length; ++i)
    {
        if (rows[i].owner == owner)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* Use `p`'s own options, and what it binds its artwork's inputs to, appended to `bound` in the
 * artwork's order (LANGUAGE §12 "Inputs"): each value it gives read where it is written, in the
 * calling document and the instance its use stands in, as a `\\let` value is, and of the input's
 * kind (one of its entries for a choice), else refused there (3049); else the default, and a
 * required input it does not give is refused at the use (3196). The use inspector keeps each
 * value as written. A use that now reads cleanly clears the refusal its collection held back. */
/* A use's `width:` or `height:` (LANGUAGE §5 "Placed pictures size alike"): an exact positive
 * absolute length that scales its artwork in proportion once its natural size is known (use_scale).
 * Both written refuse at the second: a box to fit it to is a group's. */
static litryn_result use_size(collector *c, litryn_publishing_placement *row,
                              const litryn_authored_handle given[2])
{
    static const char *const sides[] = {"width", "height"};
    litryn_authored_origin bindings[2] = {{0}, {0}};
    row->sized = 0;
    row->scaled = false;
    for (size_t k = 0; k < 2; ++k)
    {
        if (!litryn_authored_handle_is_valid(given[k]))
        {
            continue;
        }
        litryn_authored_origin value;
        TRY(litryn_publish_field_binding(c, row->call, sides[k], &value, &bindings[k]));
        if (row->sized)
        {
            return hinted(c, bindings[k].start > bindings[0].start ? bindings[k] : bindings[0],
                          LITRYN_PUBLISHING_HINT_PICTURE_SCALE);
        }
        TRY(litryn_publish_whole(c, given[k], &c->report.origin));
        TRY(litryn_publish_length(c, given[k], &row->size[k]));
        if (!row->size[k].absolute.numerator)
        {
            return inadmissible(c);
        }
        row->sized = (unsigned char)(1u << k);
        TRY(litryn_publish_whole(c, given[k], &row->size_value));
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_use_inputs(collector *c, size_t p)
{
    litryn_publishing *m = c->model;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    const litryn_publishing_input *inputs = m->inputs.data;
    /* The artwork's own instance holds its inputs' defaults; an artwork no declaration made (a
     * spread's own children) has none. */
    const size_t own_instance = litryn_publish_owner_scope(c, row->artwork);
    const artwork_instance *declared = c->model->artwork_instances.data;
    const size_t count = own_instance == SIZE_MAX ? 0 : declared[own_instance].count;
    const size_t first =
        count ? ((const bound_input *)c->bound.data)[declared[own_instance].first].input : 0;
    /* A use's own options (its wrap read with it, tree_use), then its artwork's inputs. In text
     * (litryn_publish_text_uses), where it stands is typography's: its anchor, align, span and alt
     * are read there, and its position and wrap, read here, are not the graph's. */
    const litryn_publishing_node *placed = m->nodes.data;
    const bool in_text =
        row->use && row->node < m->nodes.length &&
        ((const litryn_publishing_owner *)m->owners.data)[placed[row->node].owner].used;
    const size_t own = in_text ? 15 : 11;
    const char *names[15 + 128] = {"x",        "y",         "body",  "layer", "wrap",
                                   "wrap-gap", "wrap-side", "style", "width", "height",
                                   "id",       "anchor",    "align", "span",  "alt"};
    litryn_authored_handle values[15 + 128];
    for (size_t k = 0; k < count; ++k)
    {
        names[own + k] = inputs[first + k].id;
    }
    TRY(litryn_publish_fields(c, row->call, names, own + count, 0, values));
    for (size_t i = 0; in_text && i < 7; ++i)
    {
        values[i] = i == 2 ? values[i] : litryn_authored_handle_null();
    }
    litryn_u64 styled = 0;
    size_t objects[8];
    c->use_in_text = in_text;
    litryn_publish_object_stack stack;
    const litryn_result read = litryn_publish_object_style(
        c, row->call, row->artwork_id, names, 8, 7, values, &styled, NULL, objects, &stack);
    c->use_in_text = false;
    TRY(read);
    if (row->use)
    {
        /* Its wrap again, now that its artwork is known: tree_use kept a refusal back. */
        const litryn_publishing_node *nodes = m->nodes.data;
        const litryn_publishing_owner *owners = m->owners.data;
        litryn_publishing_wrap again;
        TRY(litryn_publish_styled_wrap_options(
            c, row->call, values[4], values[5], values[6], objects + 4,
            row->node < m->nodes.length &&
                (owners[nodes[row->node].owner].kind == LITRYN_PUBLISHING_OWNER_PAGE ||
                 owners[nodes[row->node].owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK),
            &stack, 5, &again));
    }
    /* A decoration stands where its artwork's leaves do: it takes no x or y, nor a size. Its wrap
     * (LANGUAGE §12 "Decorations' wraps apply to their pages") is read here, its call's only
     * reading, around what its artwork shows on each page it decorates. */
    for (size_t i = 0; !row->use && i < 11; i = i == 1 ? 8 : i + 1)
    {
        if (litryn_authored_handle_is_valid(values[i]))
        {
            TRY(litryn_publish_whole(c, values[i], &c->report.origin));
            return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION);
        }
    }
    if (row->use)
    {
        TRY(use_size(c, row, values + 8));
    }
    if (!row->use && litryn_authored_handle_is_valid(row->call) && row->node < m->nodes.length)
    {
        litryn_publishing_wrap wrapped;
        TRY(litryn_publish_styled_wrap_options(c, row->call, values[4], values[5], values[6],
                                               objects + 4, true, &stack, 5, &wrapped));
        TRY(litryn_publish_wrap_store(m, row->node, &wrapped));
    }
    row->options_read = true;
    if (row->use)
    {
        /* Where the use inspector writes an input it does not give yet. */
        litryn_authored_origin spelled;
        TRY(litryn_publish_declaration_origins(c, row->call, &row->options, &spelled));
    }
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_authored_handle given = values[own + k];
        const litryn_publishing_input *input =
            (const litryn_publishing_input *)m->inputs.data + first + k;
        bound_input bound = {.input = first + k};
        if (!litryn_authored_handle_is_valid(given))
        {
            if (input->required)
            {
                return hinted(c, row->artwork_origin, LITRYN_PUBLISHING_HINT_INPUT_REQUIRED);
            }
            const artwork_instance *defaults =
                (const artwork_instance *)c->model->artwork_instances.data + own_instance;
            bound = ((const bound_input *)c->bound.data)[defaults->first + k];
            TRY(litryn_vector_append(&c->bound, &bound, 1));
            continue;
        }
        TRY(litryn_publish_whole(c, given, &bound.given));
        if (row->use)
        {
            litryn_publishing_use_argument argument = {
                .placement = p, .input = first + k, .value = bound.given};
            if (argument.value.length < sizeof(argument.text))
            {
                TRY(litryn_authored_result_copy_origin(c->authored, &argument.value, m->id,
                                                       m->source, argument.text));
            }
            TRY(litryn_vector_append(&m->use_arguments, &argument, 1));
        }
        TRY(litryn_publish_bind_value(c, given, &bound.as));
        unsigned char kind;
        bool whole_number;
        input = (const litryn_publishing_input *)m->inputs.data + first + k;
        TRY(litryn_publish_bound_kind(c, bound.as, bound.given,
                                      input->kind == LITRYN_PUBLISHING_INPUT_CHOICE, &kind,
                                      &whole_number));
        input = (const litryn_publishing_input *)m->inputs.data + first + k;
        bool held = litryn_publish_input_takes(input->kind, kind, whole_number) ||
                    (input->kind == LITRYN_PUBLISHING_INPUT_CHOICE &&
                     kind == LITRYN_PUBLISHING_INPUT_BOOLEAN);
        bool chosen = false;
        const litryn_publishing_choice *entries = m->choices.data;
        for (size_t e = 0; e < m->choices.length; ++e)
        {
            if (entries[e].input != first + k)
            {
                continue;
            }
            if (!chosen)
            {
                held = false;
            }
            chosen = true;
            bool same = false;
            TRY(litryn_publish_bound_equal(c, entries[e].as, bound.as, &same));
            held = held || same;
            entries = m->choices.data;
        }
        if (!held)
        {
            return hinted(c, bound.given, LITRYN_PUBLISHING_HINT_INPUT_FORM);
        }
        if (kind == LITRYN_PUBLISHING_INPUT_STRING)
        {
            /* Shown where its artwork's frames write its name (litryn_publishing_text_input). */
            litryn_publishing_input_string shown = {.placement = p, .input = first + k};
            TRY(litryn_publish_bound_string(c, bound.as, &shown.string));
            TRY(litryn_vector_append(&m->input_strings, &shown, 1));
        }
        TRY(litryn_vector_append(&c->bound, &bound, 1));
    }
    return LITRYN_OK;
}

/* An instance of declared artwork `artwork` drawn with the bindings `bound[from, from + count)`
 * (LANGUAGE §12 "Inputs"): its nodes read again with each input's name reading as its binding,
 * under an owner of their own, marked `instance`. A refusal at an input's name stands at the value
 * the use gave it. */
static litryn_result instance_owner(collector *c, size_t artwork, size_t from, size_t count,
                                    size_t *out)
{
    litryn_publishing *m = c->model;
    const artwork_instance *rows = c->model->artwork_instances.data;
    size_t own = 0;
    while (rows[own].owner != artwork)
    {
        ++own;
    }
    const litryn_publishing_owner declared =
        ((const litryn_publishing_owner *)m->owners.data)[artwork];
    artwork_instance instance = {.artwork = artwork,
                                 .owner = m->owners.length,
                                 .first = from,
                                 .count = count,
                                 .body = rows[own].body,
                                 .unnamed_frames = rows[own].unnamed_frames};
    TRY(litryn_vector_append(&c->model->artwork_instances, &instance, 1));
    litryn_publishing_owner owner = {.id = "",
                                     .drawn = "",
                                     .kind = LITRYN_PUBLISHING_OWNER_ARTWORK,
                                     .sequence = SIZE_MAX,
                                     .whole = declared.whole,
                                     .declaration = declared.declaration,
                                     .body = declared.body,
                                     .id_origin = declared.id_origin,
                                     .instance = true};
    /* Read as its declaration was: in no page's box, with no decorations or spread. */
    const size_t scope = c->scope;
    const size_t frames = c->unnamed_frames;
    const size_t tree_owner_at = c->tree_owner;
    const size_t tree_parent = c->tree_parent;
    const unsigned tree_depth = c->tree_depth;
    const unsigned tree_number = c->tree_number;
    const litryn_publishing_owner_kind tree_kind = c->tree_kind;
    const char *tree_page = c->tree_page;
    const bool box = c->box.valid;
    const bool spread = c->spread_use.active;
    c->scope = c->model->artwork_instances.length - 1;
    c->unnamed_frames = instance.unnamed_frames;
    c->box.valid = false;
    c->spread_use.active = false;
    c->given_reads.length = 0;
    const litryn_result read = litryn_publish_tree_owner(c, owner, declared.id, 0, instance.body);
    c->scope = scope;
    c->unnamed_frames = frames;
    c->tree_owner = tree_owner_at;
    c->tree_parent = tree_parent;
    c->tree_depth = tree_depth;
    c->tree_number = tree_number;
    c->tree_kind = tree_kind;
    c->tree_page = tree_page;
    c->box.valid = box;
    c->spread_use.active = spread;
    /* The last value the use gave read within what is refused. */
    const given_read *reads = c->given_reads.data;
    const litryn_authored_origin refused = c->report.origin;
    for (size_t k = c->given_reads.length; read == LITRYN_ERROR_INVALID_ARGUMENT && k-- > 0;)
    {
        if (reads[k].at.source_entry == refused.source_entry &&
            reads[k].at.start >= refused.start &&
            reads[k].at.start - refused.start <= refused.length)
        {
            c->report.origin = ((const bound_input *)c->bound.data)[reads[k].bound].given;
            break;
        }
    }
    TRY(read);
    *out = instance.owner;
    return LITRYN_OK;
}

/* Use `p`'s artwork drawn with what it binds (`bound[from, …)`, litryn_publish_use_inputs): the
 * instance with the same bindings, the artwork's own among them, else a new one (instance_owner).
 * Bindings and hidden values a found instance makes unneeded are dropped. */
litryn_result litryn_publish_use_instance(collector *c, size_t p, size_t from, size_t values_from)
{
    litryn_publishing *m = c->model;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    const size_t artwork = row->artwork;
    const size_t count = c->bound.length - from;
    for (size_t i = 0; i < c->model->artwork_instances.length; ++i)
    {
        const artwork_instance *in = (const artwork_instance *)c->model->artwork_instances.data + i;
        if (in->artwork != artwork || in->count != count)
        {
            continue;
        }
        bool same = true;
        for (size_t k = 0; same && k < count; ++k)
        {
            const bound_input *b = c->bound.data;
            /* Held names: they stay where they are while litryn_publish_bound_equal grows the rows.
             */
            const char *left = b[in->first + k].as;
            const char *right = b[from + k].as;
            TRY(litryn_publish_bound_equal(c, left, right, &same));
            in = (const artwork_instance *)c->model->artwork_instances.data + i;
        }
        if (!same)
        {
            continue;
        }
        row->artwork = in->owner;
        c->bound.length = from;
        /* The hidden values it made, when nothing else was added after them. */
        const litryn_publishing_value *values = m->values.data;
        bool hidden = true;
        for (size_t v = values_from; hidden && v < m->values.length; ++v)
        {
            hidden = values[v].id[0] == '#' && values[v].kind != LITRYN_PUBLISHING_VALUE_OUTLINE;
        }
        if (hidden)
        {
            m->field_count -= m->values.length - values_from;
            litryn_publish_drop_rows(c, &m->values, values_from);
        }
        return LITRYN_OK;
    }
    size_t owner;
    TRY(instance_owner(c, artwork, from, count, &owner));
    ((litryn_publishing_placement *)m->placements.data)[p].artwork = owner;
    return LITRYN_OK;
}

/* A use a Lua visual's spelling placed (`doc.place{'dot', tint = 'rust'}`): its inputs bound as
 * litryn_publish_use_inputs binds a written use's, in that spelling, with its artwork known; what
 * that adds is located at the call, read-only, as litryn_publish_generated_rows makes every row of
 * the visual. Its arguments give the use inspector nothing to write and its values no binding the
 * editor could relate. */
litryn_result litryn_publish_generated_use_inputs(collector *c, size_t p, generated_use use)
{
    const size_t bound_from = c->bound.length;
    litryn_publishing *m = c->model;
    const litryn_library_fragment *fragment =
        (const litryn_library_fragment *)c->fragments.data + use.fragment;
    const litryn_authored_origin call =
        ((const litryn_publishing_placement *)m->placements.data)[p].artwork_origin;
    const size_t arguments = m->use_arguments.length;
    const generated_marks from = litryn_publish_generated_mark(m);
    const litryn_authored_result *authored = c->authored;
    const litryn_source *source = m->source;
    const litryn_authored_result *association = m->authored;
    const litryn_source_id id = m->id;
    const litryn_u64 revision = m->revision;
    c->home_authored = authored;
    c->home_source = source;
    c->home_id = id;
    c->authored = m->authored = fragment->authored;
    m->source = fragment->source;
    m->id = use.id;
    m->revision = litryn_source_revision(fragment->source);
    ((litryn_publishing_placement *)m->placements.data)[p].call = use.call;
    const litryn_result read = litryn_publish_use_inputs(c, p);
    c->home_authored = NULL;
    c->home_source = NULL;
    c->authored = authored;
    m->authored = association;
    m->source = source;
    m->id = id;
    m->revision = revision;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    row->call = litryn_authored_handle_null();
    row->options = (litryn_authored_origin){0};
    m->use_arguments.length = arguments;
    m->value_bindings.length = from.value_bindings;
    bound_input *bound = c->bound.data;
    for (size_t i = bound_from; i < c->bound.length; ++i)
    {
        bound[i].given = bound[i].given.length ? call : bound[i].given;
    }
    litryn_publishing_warning *warnings = m->warnings.data;
    for (size_t i = from.warnings; i < m->warnings.length; ++i)
    {
        warnings[i].origin = call;
    }
    if (read == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        c->report.origin = call; /* Refused at the call, with the reader's reason. */
    }
    return read;
}

/* The box `kind` of what a decoration is on, owner `on`, on a page of side `side`: a page, or every
 * page of a paginate. With a binding inside and outside edges decide it by side (LANGUAGE §7).
 */
static litryn_result decorated_box(collector *c, size_t on, unsigned char kind,
                                   litryn_authored_origin spelled, unsigned side,
                                   litryn_quantity_length out[4])
{
    const litryn_publishing *m = c->model;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_sequence *flows = m->sequences.data;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    /* The paper of what the decoration is on: a page, or every page of a paginate. */
    litryn_quantity_length width;
    litryn_quantity_length height;
    litryn_quantity_length bleed[4];
    litryn_quantity_length margins[4];
    if (owners[on].kind == LITRYN_PUBLISHING_OWNER_FLOW)
    {
        const litryn_publishing_sequence *t = flows + owners[on].sequence;
        width = t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
        height = t->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
        const litryn_publishing_edges *margin[] = {&m->document_margin, &t->margin_edges};
        const litryn_publishing_edges *bleeds[] = {&m->document_bleed, &t->bleed_edges};
        litryn_publish_margins_for(margin, 2, side, width, height, margins);
        litryn_publish_edges_for(bleeds, 2, side, zero, bleed);
    }
    else
    {
        const litryn_publishing_page *pages = m->pages.data;
        size_t page = 0;
        while (page < m->pages.length && pages[page].owner != on)
        {
            ++page;
        }
        if (page == m->pages.length)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
        }
        const litryn_publishing_page *row = pages + page;
        width = row->paper->width;
        height = row->paper->height;
        const litryn_publishing_sequence *flow = row->inserted ? flows + row->inserted - 1 : NULL;
        const litryn_publishing_edges *margin[] = {
            &m->document_margin, flow ? &flow->margin_edges : NULL, &row->paper->margin_edges};
        const litryn_publishing_edges *bleeds[] = {
            &m->document_bleed, flow ? &flow->bleed_edges : NULL, &row->paper->bleed_edges};
        litryn_publish_margins_for(margin, 3, side, width, height, margins);
        litryn_publish_edges_for(bleeds, 3, side, zero, bleed);
        litryn_publish_spine_bleed(row->spine, bleed);
    }
    if (!litryn_publish_area_rect(kind, width, height, bleed, margins, out))
    {
        c->report.origin = spelled;
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    return LITRYN_OK;
}

/* The box `kind` of what a decoration is on, on either side: `*sided` when they differ. Without a
 * binding pages have no side. */
static litryn_result decorated_sides(collector *c, size_t on, unsigned char kind,
                                     litryn_authored_origin spelled,
                                     litryn_quantity_length right[4],
                                     litryn_quantity_length left[4], bool *sided)
{
    const bool bound = c->model->binding != 0;
    TRY(decorated_box(c, on, kind, spelled,
                      bound ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE, right));
    *sided = false;
    if (!bound)
    {
        memcpy(left, right, 4 * sizeof(*left));
        return LITRYN_OK;
    }
    TRY(decorated_box(c, on, kind, spelled, LITRYN_PUBLISHING_SIDE_LEFT, left));
    for (size_t k = 0; k < 4; ++k)
    {
        *sided |= !same_length(left[k], right[k]);
    }
    return LITRYN_OK;
}

/* An artwork's groups with `area:` take that box of the pages the artwork decorates, before any
 * matrix is made: one box for the group, so every page it decorates must give the same one (a
 * group has one transform; its leaves' per-page rows are litryn_publish_area_rows'). A use places
 * the artwork anywhere, so its groups take no `area:`, and an artwork decorating nothing keeps a
 * unit box. */
static litryn_result group_area(collector *c, litryn_publishing_effect *e, size_t g)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_placement *placements = m->placements.data;
    bool placed = false;
    for (size_t p = 0; p < m->placements.length; ++p)
    {
        const litryn_publishing_placement *row = placements + p;
        if (litryn_publish_placed_artwork(m, row) != nodes[g].owner)
        {
            continue;
        }
        if (row->use)
        {
            return hinted(c, e->area_origin, LITRYN_PUBLISHING_HINT_AREA);
        }
        /* One transform for the group: its box may not depend on the page's side. */
        litryn_quantity_length rect[4];
        litryn_quantity_length left[4];
        bool sided = false;
        TRY(decorated_sides(c, nodes[row->node].owner, e->area, e->area_origin, rect, left,
                            &sided));
        if (sided ||
            (placed &&
             (!same_length(rect[0], e->translate[0]) || !same_length(rect[1], e->translate[1]) ||
              !same_length(rect[2], e->box[0]) || !same_length(rect[3], e->box[1]))))
        {
            return hinted(c, e->area_origin, LITRYN_PUBLISHING_HINT_AREA);
        }
        e->translate[0] = rect[0];
        e->translate[1] = rect[1];
        e->box[0] = rect[2];
        e->box[1] = rect[3];
        placed = true;
        if (e->clip_bounds)
        {
            /* `clip: bounds` is that box's rectangle, read before its outline is made. */
            litryn_publishing_shape *box = (litryn_publishing_shape *)m->shapes.data + e->clip;
            box->lengths[2] = rect[2];
            box->lengths[3] = rect[3];
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_group_areas(collector *c)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    for (size_t g = 0; g < m->nodes.length; ++g)
    {
        litryn_publishing_effect *e =
            litryn_publish_effect_mut(m, g); /* The neutral effect has no area. */
        if (nodes[g].kind == LITRYN_PUBLISHING_NODE_GROUP && e && e->area &&
            owners[nodes[g].owner].kind == LITRYN_PUBLISHING_OWNER_ARTWORK)
        {
            TRY(litryn_publish_past(c, group_area(c, e, g)));
        }
    }
    return LITRYN_OK;
}

/* A decoration's `area:` leaves take their box from the page or paginate the decoration is on, as
 * this placement's own rows (a decoration stands in page coordinates). A use stands wherever it
 * is placed, so its artwork's leaves take no `area:`. */
litryn_result litryn_publish_area_rows(collector *c, size_t p)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_placement *row =
        (const litryn_publishing_placement *)m->placements.data + p;
    if (row->artwork == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *owners = m->owners.data;
    const litryn_publishing_owner *art = owners + row->artwork;
    const size_t on = nodes[row->node].owner;
    for (size_t at = art->first; at < art->end; ++at)
    {
        unsigned char kind = LITRYN_PUBLISHING_AREA_NONE;
        litryn_authored_origin spelled = {0};
        if (nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT)
        {
            const litryn_publishing_furniture *f =
                (const litryn_publishing_furniture *)m->furniture.data + nodes[at].object;
            kind = f->area;
            spelled = nodes[at].whole;
        }
        else if (nodes[at].kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            const litryn_publishing_graphic *g =
                (const litryn_publishing_graphic *)m->graphics.data + nodes[at].object;
            kind = g->area;
            spelled = g->whole;
        }
        if (kind == LITRYN_PUBLISHING_AREA_NONE)
        {
            continue;
        }
        if (row->use)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
        }
        /* By side when the box depends on it: a row for the right pages and one for the left
         * (LANGUAGE §7). */
        litryn_publishing_placement_override o = {.target = at, .placement = p, .specified = 0xfu};
        litryn_publishing_placement_override left = o;
        bool sided = false;
        TRY(decorated_sides(c, on, kind, spelled, o.lengths, left.lengths, &sided));
        o.whole = o.declaration = left.whole = left.declaration = spelled;
        if (sided)
        {
            o.side = LITRYN_PUBLISHING_SIDE_RIGHT;
            left.side = LITRYN_PUBLISHING_SIDE_LEFT;
        }
        litryn_publishing_placement *mutable =
            (litryn_publishing_placement *)m->placements.data + p;
        if (!mutable->override_count)
        {
            mutable->first_override = m->placement_overrides.length;
        }
        TRY(litryn_vector_append(&m->placement_overrides, &o, 1));
        if (sided)
        {
            TRY(litryn_vector_append(&m->placement_overrides, &left, 1));
        }
        mutable = (litryn_publishing_placement *)m->placements.data + p;
        mutable->override_count += sided ? 2 : 1;
        row = mutable;
    }
    return LITRYN_OK;
}

/* The document layers a decoration, or a spread's own children over a page, paints on: those of
 * its artwork's top-level children (LANGUAGE §7), each painted in its own layer, lowest first. A
 * use paints whole in its own `layer:`. */
litryn_result litryn_publish_decoration_layer(collector *c, size_t p)
{
    litryn_publishing *m = c->model;
    litryn_publishing_placement *row = (litryn_publishing_placement *)m->placements.data + p;
    row->first_layer = m->placement_layers.length;
    row->layer_count = 0;
    if ((row->use && !row->spread) || row->artwork == SIZE_MAX || !m->document_layers.length)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_node *nodes = m->nodes.data;
    const litryn_publishing_owner *art =
        (const litryn_publishing_owner *)m->owners.data + row->artwork;
    /* An artwork's top-level children follow the layer order, so a layer is most often its last
     * one again or one above; any other is set in its place. */
    for (size_t at = art->first; at < art->end; at = nodes[at].end)
    {
        const unsigned layer = (unsigned)layer_of(m, nodes[at].layer);
        const unsigned *held = m->placement_layers.data;
        size_t place = m->placement_layers.length;
        while (place > row->first_layer && held[place - 1] > layer)
        {
            --place;
        }
        if (place > row->first_layer && held[place - 1] == layer)
        {
            continue;
        }
        TRY(litryn_vector_append(&m->placement_layers, &layer, 1));
        unsigned *rows = m->placement_layers.data;
        memmove(rows + place + 1, rows + place,
                (m->placement_layers.length - 1 - place) * sizeof(*rows));
        rows[place] = layer;
        row = (litryn_publishing_placement *)m->placements.data + p;
    }
    row->layer_count = m->placement_layers.length - row->first_layer;
    return LITRYN_OK;
}
