/* Lines between objects, lines with right angles and labels on lines (LANGUAGE, under those
 * headings): where a tied line starts and ends, from where the objects it names stand, where one
 * with right angles turns on its way, and where a line's label stands. */
#include "layout_unit.h"
#include "line_route.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdlib.h>
#include <string.h>

/* Two places as near as this, in Q31.32 inches, are level: each was rounded on its own. */
#define LEVEL 16

/* Pieces of a line whose lengths differ by no more are equally long: an end at an object's edge is
 * found to 1/65536 inch, and a hair is no reason for a label to stand elsewhere. */
#define ALIKE (LITRYN_LAYOUT_ONE_INCH / 1024)

/* The point of an object that is its middle, as a line's end names it. */
#define MIDDLE 5

/* How far outside what it goes round a line with right angles runs: 5 mm. */
#define ROUND (LITRYN_LAYOUT_ONE_INCH * 25 / 127)

/* A tied end as one line reads it. */
typedef struct tied_end
{
    litryn_affine map, back; /* The line's coordinates from the object's, and back. */
    int64_t aim[2];          /* What it aims at, in the line's coordinates. */
    int64_t middle[2];       /* The object's middle, in its own. */
    int64_t across;          /* The diagonal of its box, in the line's. */
    int64_t margin;          /* How far its stroke reaches past `edges`. */
    int64_t reach;           /* How far its head's tip is past the line's end. */
    int64_t box[4];          /* The box round what its object shows, in the line's coordinates. */
    int64_t own[4];          /* And its own box there, whose edges a head ends outside of. */
    size_t node;             /* That object. */
    bool tied, edge;         /* It names an object; it stops at that object's edge. */
    bool inner;              /* It goes to the object's middle. */
    litryn_vector edges;     /* The object's outline, of litryn_path_edge, for an `edge`. */
} tied_end;

/* The edges of what the outline's `count` segments draw: a path that isn't filled draws each of its
 * pieces from its start to its end, and anything else its outlines, closed. */
static litryn_result outline_edges(const litryn_path_segment *s, size_t count, bool open,
                                   litryn_vector *edges)
{
    if (!open)
    {
        return litryn_path_flatten(s, count, LITRYN_PUBLISHING_SHAPE_SEGMENTS, edges);
    }
    for (size_t first = 0; first < count;)
    {
        size_t end = first + 1;
        while (end < count && s[end].verb != LITRYN_PATH_MOVE)
        {
            ++end;
        }
        bool closed = false;
        TRY(litryn_path_flatten_open(s + first, end - first, LITRYN_PUBLISHING_SHAPE_SEGMENTS,
                                     edges, &closed));
        first = end;
    }
    return LITRYN_OK;
}

/* The outline of the object at `node`, its box, and as `rim` the box its stroke reaches: beside a
 * head, which ends outside that, the outline is the stroke's own outside (`margin`). An object that
 * shows nothing is LITRYN_ERROR_LIMIT. */
static litryn_result outline_and_boxes(collector *c, size_t node, tied_end *e,
                                       litryn_vector *points, litryn_vector *runs,
                                       litryn_affine *map, int64_t box[4], int64_t rim[4])
{
    for (size_t k = 0; k < (e->reach ? 2u : 1u); ++k)
    {
        litryn_vector_clear(points);
        litryn_vector_clear(runs);
        TRY(litryn_publish_object_outline(c, c->model->nodes.data, node, k ? &e->margin : NULL,
                                          points, runs, map));
        if (!litryn_path_bounds(points->data, points->length, k ? rim : box))
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    if (!e->reach)
    {
        memcpy(rim, box, 4 * sizeof(*rim));
    }
    for (size_t k = 0; k < 4; ++k)
    {
        rim[k] += k < 2 ? -e->margin : e->margin;
    }
    return LITRYN_OK;
}

/* The middle of an object's own box, whatever each of its edges is drawn with, and the place of it
 * the line aims at: the middle, or point `point` of `rim`, whose own middle is the box's. */
static void place_on(unsigned point, const int64_t box[4], const int64_t rim[4], tied_end *e,
                     int64_t place[2])
{
    for (size_t axis = 0; axis < 2; ++axis)
    {
        const unsigned third = !point ? 1u : axis ? (point - 1u) / 3u : (point - 1u) % 3u;
        e->middle[axis] = box[axis] + (box[axis + 2] - box[axis]) / 2;
        place[axis] = third == 1 ? e->middle[axis] : rim[axis + third];
    }
}

/* The box round `box` as `map` turns it. */
static litryn_result turned_box(const litryn_affine *map, const int64_t box[4], int64_t out[4])
{
    for (size_t k = 0; k < 4; ++k)
    {
        int64_t at[2];
        TRY(litryn_affine_apply(map, box[k & 1u ? 2 : 0], box[k & 2u ? 3 : 1], &at[0], &at[1]));
        for (size_t axis = 0; axis < 2; ++axis)
        {
            out[axis] = !k || at[axis] < out[axis] ? at[axis] : out[axis];
            out[axis + 2] = !k || at[axis] > out[axis + 2] ? at[axis] : out[axis + 2];
        }
    }
    return LITRYN_OK;
}

/* Reads what a line aims at where it is tied to `point` of the object at `node`, in the coordinates
 * `from_page` leads to. An object that shows nothing is LITRYN_ERROR_LIMIT. */
static litryn_result read_object(collector *c, size_t node, unsigned point,
                                 const litryn_affine *from_page, tied_end *out)
{
    litryn_publishing *m = c->model;
    const litryn_publishing_node *n = (const litryn_publishing_node *)m->nodes.data + node;
    out->node = node;
    litryn_vector points;
    litryn_vector runs;
    TRY(litryn_vector_init(&points, m->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&runs, m->allocator, 2 * sizeof(size_t), _Alignof(size_t));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&points);
        return r;
    }
    litryn_affine map;
    int64_t box[4] = {0};
    int64_t rim[4] = {0};
    const litryn_publishing_report before = c->report;
    r = outline_and_boxes(c, node, out, &points, &runs, &map, box, rim);
    if (r == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome != before.outcome)
    {
        c->report = before;
        r = LITRYN_ERROR_LIMIT;
    }
    r = r == LITRYN_OK ? litryn_affine_multiply(from_page, &map, &out->map) : r;
    r = r == LITRYN_OK ? litryn_affine_invert(&out->map, &out->back) : r;
    int64_t place[2] = {0};
    int64_t corner[2][2] = {{0}};
    out->edge = !point;
    out->inner = point == MIDDLE;
    place_on(point, box, rim, out, place);
    r = r == LITRYN_OK
            ? litryn_affine_apply(&out->map, place[0], place[1], &out->aim[0], &out->aim[1])
            : r;
    r = r == LITRYN_OK ? turned_box(&out->map, rim, out->box) : r;
    r = r == LITRYN_OK ? turned_box(&out->map, box, out->own) : r;
    for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
    {
        r = litryn_affine_apply(&out->map, box[2 * k], box[2 * k + 1], &corner[k][0],
                                &corner[k][1]);
    }
    r = r == LITRYN_OK ? litryn_path_length(corner[1][0] - corner[0][0],
                                            corner[1][1] - corner[0][1], &out->across)
                       : r;
    if (r == LITRYN_OK && out->edge)
    {
        const litryn_publishing_graphic *g =
            n->kind == LITRYN_PUBLISHING_NODE_GRAPHIC
                ? (const litryn_publishing_graphic *)m->graphics.data + n->object
                : NULL;
        r = outline_edges(points.data, points.length,
                          g && g->kind == LITRYN_PUBLISHING_PATH &&
                              !(g->paints & LITRYN_PUBLISHING_FILLED),
                          &out->edges);
    }
    litryn_vector_destroy(&runs);
    litryn_vector_destroy(&points);
    return r;
}

/* Reads one end of the line at node `line`: the object it names, among the `count` named ones, that
 * stands with the line and shows something, and what the line aims at there. */
static litryn_result read_end(collector *c, const litryn_publishing_line_end *written, size_t line,
                              const object_name *named, size_t count,
                              const litryn_affine *from_page, tied_end *out)
{
    const litryn_publishing_node *nodes = c->model->nodes.data;
    const size_t row = litryn_publish_object_named(
        named, count, litryn_publish_name_space(c->model, line), written->object);
    const bool stands = row != SIZE_MAX && nodes[named[row].node].owner == nodes[line].owner;
    const litryn_result r = stands ? read_object(c, named[row].node, written->point, from_page, out)
                                   : LITRYN_ERROR_LIMIT;
    return r == LITRYN_ERROR_LIMIT ? hinted(c, written->value, LITRYN_PUBLISHING_HINT_LINE_OBJECT)
                                   : r;
}

/* Where the way from `other` to what `e` aims at first meets its object, in *out, and whether it
 * does before it is there. */
static litryn_result meet_edge(const tied_end *e, const int64_t other[2], int64_t out[2], bool *met)
{
    int64_t from[2];
    int64_t at = 0;
    int64_t whole = 1;
    TRY(litryn_affine_apply(&e->back, other[0], other[1], &from[0], &from[1]));
    TRY(litryn_path_meets(e->edges.data, e->edges.length, from, e->middle, e->margin, &at, &whole));
    *met = at < whole;
    return litryn_path_between(other, e->aim, at, whole, out);
}

/* Moves both ends of the line back by their heads' reach, or by as much of it as leaves the line an
 * eighth of its length. */
static litryn_result make_room(const tied_end end[2], int64_t at[2][2])
{
    int64_t length = 0;
    int64_t back[2] = {end[0].tied ? end[0].reach : 0, end[1].tied ? end[1].reach : 0};
    TRY(litryn_path_length(at[1][0] - at[0][0], at[1][1] - at[0][1], &length));
    const int64_t room = length - length / 8;
    if (back[0] > room - back[1])
    {
        const int64_t both = back[0] / 2 + back[1] / 2 + 1; /* Halves, which a sum can't leave. */
        int64_t none[2] = {0, 0};
        const int64_t all[2] = {room, 0};
        int64_t part[2];
        TRY(litryn_path_between(none, all, back[0] / 2, both, part));
        back[0] = part[0];
        back[1] = room - part[0] < back[1] ? room - part[0] : back[1];
    }
    const int64_t start[2] = {at[0][0], at[0][1]};
    const int64_t stop[2] = {at[1][0], at[1][1]};
    TRY(litryn_path_between(start, stop, back[0], length, at[0]));
    return litryn_path_between(stop, start, back[1], length, at[1]);
}

/* What the children of one arranged group occupy, in its coordinates. */
typedef struct arranged_cells
{
    size_t group;
    litryn_vector boxes; /* arranged_cell, those that occupy anything, in order. */
} arranged_cells;

typedef struct arranged_cell
{
    size_t node;
    int64_t box[4];
} arranged_cell;

static litryn_result read_cells(collector *c, size_t group, arranged_cells *cells)
{
    litryn_publishing_node *nodes = c->model->nodes.data;
    if (cells->group == group)
    {
        return LITRYN_OK; /* Lines of one drawing mostly go between cells of one group. */
    }
    cells->group = SIZE_MAX;
    litryn_vector_clear(&cells->boxes);
    for (size_t j = group + 1; j < nodes[group].end; j = nodes[j].end)
    {
        arranged_cell cell = {.node = j};
        bool any = false;
        TRY(litryn_publish_child_box(c, nodes, j, cell.box, &any));
        TRY(any ? litryn_vector_append(&cells->boxes, &cell, 1) : LITRYN_OK);
    }
    cells->group = group;
    return LITRYN_OK;
}

/* The way nearest to that of (x, y) as `map` turns it, and whether it is level or upright. */
static unsigned turned_way(const litryn_affine *map, int64_t x, int64_t y, bool *straight)
{
    const int64_t to[2] = {x * map->a + y * map->c, x * map->b + y * map->d};
    const unsigned axis = llabs(to[1]) > llabs(to[0]) ? 1 : 0;
    *straight = llabs(to[1 - axis]) <= llabs(to[axis]) >> 20;
    return axis + (to[axis] < 0 ? 2u : 0u);
}

/* Where the nearest arranged group holding both objects says a line between them goes: out of its
 * start by the side way[0] and to its end by way[1], turning in the middle of the first gap on its
 * way, and round the outside of the group's cells. Between two that are no neighbours it goes round
 * those between them, on the right in a column and below in a row. Both are LITRYN_ROUTE_WAYS where
 * no row or column has them in cells apart. */
static litryn_result ask_arrangement(collector *c, const size_t object[2],
                                     const litryn_affine *from_page, arranged_cells *cells,
                                     litryn_route_request *q, unsigned way[2])
{
    const litryn_publishing_node *nodes = c->model->nodes.data;
    way[0] = way[1] = LITRYN_ROUTE_WAYS;
    size_t group = nodes[object[0]].parent;
    while (group != SIZE_MAX && (object[1] <= group || object[1] >= nodes[group].end ||
                                 !litryn_publish_effect_of(c->model, &nodes[group])->arrange))
    {
        group = nodes[group].parent;
    }
    if (group == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_arrange arrange =
        litryn_publish_effect_of(c->model, &nodes[group])->arrange;
    const bool row = arrange == LITRYN_PUBLISHING_ARRANGE_ROW;
    TRY(read_cells(c, group, cells));
    const arranged_cell *cell = cells->boxes.data;
    size_t at[2] = {SIZE_MAX, SIZE_MAX};
    for (size_t i = 0; i < cells->boxes.length; ++i)
    {
        for (size_t k = 0; k < 2; ++k)
        {
            at[k] = object[k] >= cell[i].node && object[k] < nodes[cell[i].node].end ? i : at[k];
        }
    }
    litryn_affine map;
    TRY(litryn_affine_multiply(from_page, &nodes[group].content, &map));
    bool straight = false;
    const unsigned on = turned_way(&map, row, !row, &straight);
    if (!cell || arrange == LITRYN_PUBLISHING_ARRANGE_GRID || at[0] == at[1] || at[0] == SIZE_MAX ||
        at[1] == SIZE_MAX || !straight)
    {
        return LITRYN_OK;
    }
    const bool forward = at[1] > at[0];
    const size_t axis = row ? 0 : 1;
    const int64_t *before = cell[forward ? at[0] : at[0] - 1].box;
    const int64_t *after = cell[forward ? at[0] + 1 : at[0]].box;
    int64_t gap[2] = {0, 0};
    gap[axis] = before[axis + 2] + (after[axis] - before[axis + 2]) / 2;
    TRY(litryn_affine_apply(&map, gap[0], gap[1], &gap[0], &gap[1]));
    q->crosses[on & 1u] = true;
    q->cross[on & 1u] = gap[on & 1u];
    int64_t all[4];
    memcpy(all, cell[0].box, sizeof(all));
    for (size_t i = 1; i < cells->boxes.length; ++i)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            const bool further = k < 2 ? cell[i].box[k] < all[k] : cell[i].box[k] > all[k];
            all[k] = further ? cell[i].box[k] : all[k];
        }
    }
    if (forward ? at[1] - at[0] > 1 : at[0] - at[1] > 1)
    {
        way[0] = way[1] = turned_way(&map, !row, row, &straight);
    }
    else
    {
        way[0] = forward ? on : (on + 2) % LITRYN_ROUTE_WAYS;
        way[1] = (way[0] + 2) % LITRYN_ROUTE_WAYS;
    }
    return turned_box(&map, all, q->round);
}

/* The sides an end can leave its object by, and where it stands on each: on the side it names, and
 * with a name alone where the way in to the object's middle meets its edge. */
static litryn_result route_end(const tied_end *e, unsigned point, unsigned way,
                               litryn_route_end *out)
{
    const unsigned column = point ? (point - 1u) % 3u : 1u;
    const unsigned row = point ? (point - 1u) / 3u : 1u;
    out->object = e->tied && point != MIDDLE;
    memcpy(out->box, e->box, sizeof(out->box));
    out->sides = way < LITRYN_ROUTE_WAYS ? 1u << way : (1u << LITRYN_ROUTE_WAYS) - 1u;
    if (e->tied && (column != 1 || row != 1))
    {
        /* Out of the side it names; from a corner out of either side that meets there. */
        bool straight = false;
        out->sides = 0;
        out->sides |=
            column != 1 ? 1u << turned_way(&e->map, (int64_t)column - 1, 0, &straight) : 0u;
        out->sides |= row != 1 ? 1u << turned_way(&e->map, 0, (int64_t)row - 1, &straight) : 0u;
    }
    for (unsigned k = 0; k < LITRYN_ROUTE_WAYS; ++k)
    {
        memcpy(out->at[k], e->aim, sizeof(out->at[k]));
        if (e->tied && e->edge && ((out->sides >> k) & 1u))
        {
            const size_t axis = k & 1u;
            int64_t outside[2] = {e->aim[0], e->aim[1]};
            outside[axis] = k < LITRYN_ROUTE_LEFT ? e->box[axis + 2] + LITRYN_LAYOUT_ONE_INCH
                                                  : e->box[axis] - LITRYN_LAYOUT_ONE_INCH;
            bool met = false;
            TRY(meet_edge(e, outside, out->at[k], &met));
            out->at[k][1 - axis] = e->aim[1 - axis];
        }
    }
    return LITRYN_OK;
}

/* The way of a line with right angles between its ends, *count places in `at`. A piece of it on a
 * side of the box `round` goes round what is inside. */
static litryn_result right_angles(collector *c, const litryn_publishing_line_ends *row,
                                  const litryn_affine *from_page, tied_end end[2],
                                  const int64_t run[2], arranged_cells *cells,
                                  int64_t at[LITRYN_ROUTE_POINTS][2], size_t *count,
                                  int64_t round[4])
{
    litryn_route_request q = {.runs = !end[1].tied, .turns = row->turned};
    unsigned way[2] = {LITRYN_ROUTE_WAYS, LITRYN_ROUTE_WAYS};
    TRY(row->turned ? litryn_publish_signed_units(row->turn_at, &q.turn) : LITRYN_OK);
    for (size_t k = 0; k < 2; ++k)
    {
        for (size_t axis = 0; !end[k].tied && axis < 2; ++axis)
        {
            end[k].aim[axis] = k ? end[0].aim[axis] + run[axis] : end[k].aim[axis];
            end[k].box[axis] = end[k].box[axis + 2] = end[k].aim[axis];
            end[k].own[axis] = end[k].own[axis + 2] = end[k].aim[axis];
            q.run[axis] = run[axis];
        }
    }
    if (cells && end[0].tied && end[1].tied)
    {
        const size_t object[2] = {end[0].node, end[1].node};
        TRY(ask_arrangement(c, object, from_page, cells, &q, way));
    }
    const int64_t *a = end[0].box;
    const int64_t *b = end[1].box;
    for (size_t axis = 0; axis < 2; ++axis)
    {
        /* Halfway between their own edges where they stand apart. */
        const bool ahead = b[axis] >= a[axis + 2];
        if (!q.crosses[axis] && (ahead || a[axis] >= b[axis + 2]))
        {
            const int64_t from = end[ahead ? 0 : 1].own[axis + 2];
            q.crosses[axis] = true;
            q.cross[axis] = from + (end[ahead ? 1 : 0].own[axis] - from) / 2;
        }
        if (way[0] == LITRYN_ROUTE_WAYS)
        {
            q.round[axis] = a[axis] < b[axis] ? a[axis] : b[axis];
            q.round[axis + 2] = a[axis + 2] > b[axis + 2] ? a[axis + 2] : b[axis + 2];
        }
        q.round[axis] -= ROUND;
        q.round[axis + 2] += ROUND;
    }
    const bool named[2] = {end[0].tied && !row->end[0].point, end[1].tied && !row->end[1].point};
    if (named[0] && named[1] && way[0] == LITRYN_ROUTE_WAYS)
    {
        const size_t axis = a[1] < b[3] && b[1] < a[3] ? 0 : 1;
        way[0] = (unsigned)axis + (end[1].aim[axis] < end[0].aim[axis] ? 2u : 0u);
        way[1] = (way[0] + 2) % LITRYN_ROUTE_WAYS;
    }
    const bool both = named[0] && named[1];
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(route_end(&end[k], row->end[k].point, both ? way[k] : LITRYN_ROUTE_WAYS, &q.end[k]));
    }
    memcpy(round, q.round, sizeof(q.round));
    return litryn_line_route(&q, at, count);
}

/* Moves the ends of a line that turns back by their heads' reach, or by as much of it as leaves
 * the pieces they are on an eighth of their length. */
static void make_room_on(const tied_end end[2], int64_t (*at)[2], size_t count)
{
    for (size_t k = 0; k < 2; ++k)
    {
        int64_t *own = at[k ? count - 1 : 0];
        const int64_t *next = at[k ? count - 2 : 1];
        const size_t axis = own[0] == next[0] ? 1 : 0;
        const int64_t length = llabs(next[axis] - own[axis]);
        const int64_t reach = end[k].tied ? end[k].reach : 0;
        const int64_t back = reach < length - length / 8 ? reach : length - length / 8;
        own[axis] += next[axis] > own[axis] ? back : -back;
    }
}

/* How far from `at` the way from a to b still goes on `axis` before it has gone `half` on the other
 * axis, towards the lesser places or not: to its end where it goes no further there. */
static litryn_result rises(const int64_t a[2], const int64_t b[2], const int64_t at[2], size_t axis,
                           int64_t half, bool lesser, int64_t *out)
{
    const int64_t end =
        lesser ? (a[axis] < b[axis] ? a[axis] : b[axis]) : (a[axis] > b[axis] ? a[axis] : b[axis]);
    const int64_t along = llabs(b[1 - axis] - a[1 - axis]);
    *out = llabs(at[axis] - end);
    if (along && half < along)
    {
        const int64_t none[2] = {0, 0};
        const int64_t run[2] = {along, llabs(b[axis] - a[axis])};
        int64_t went[2];
        TRY(litryn_path_between(none, run, half, along, went));
        *out = went[1] < *out ? went[1] : *out;
    }
    return LITRYN_OK;
}

/* How far the piece of the line from `at` to `next` stays off the own edge of the object it ends
 * at, half its stroke beside a head: no reason to call it shorter than another. */
static int64_t off_edge(const tied_end *e, const int64_t at[2], const int64_t next[2])
{
    const size_t axis = at[0] == next[0] ? 1 : 0;
    const size_t side = next[axis] > at[axis] ? axis + 2 : axis;
    return e->tied && !e->inner ? llabs(e->box[side] - e->own[side]) : 0;
}

/* The piece of the line that its label stands at, from at[*piece], and the place on it. */
static litryn_result label_anchor(const litryn_publishing_label_place *label, const tied_end end[2],
                                  const int64_t (*at)[2], size_t count, size_t *piece,
                                  int64_t out[2])
{
    int64_t length[LITRYN_ROUTE_POINTS] = {0};
    int64_t whole = 0;
    for (size_t i = 0; i + 1 < count; ++i)
    {
        TRY(litryn_path_length(at[i + 1][0] - at[i][0], at[i + 1][1] - at[i][1], &length[i]));
        whole += length[i];
    }
    *piece = 0;
    if (!label->written)
    {
        /* Its longest piece up to the objects' own edges, of pieces as long the last. */
        int64_t longest = 0;
        for (size_t i = 0; i + 1 < count; ++i)
        {
            length[i] += i ? 0 : off_edge(&end[0], at[0], at[1]);
            length[i] += i + 2 < count ? 0 : off_edge(&end[1], at[i + 1], at[i]);
            longest = length[i] > longest ? length[i] : longest;
        }
        for (size_t i = 0; i + 1 < count; ++i)
        {
            *piece = length[i] + ALIKE >= longest ? i : *piece;
        }
        return litryn_path_between(at[*piece], at[*piece + 1], 1, 2, out);
    }
    int64_t along = 0;
    if (label->shared)
    {
        const int64_t none[2] = {0, 0};
        const int64_t all[2] = {whole, 0};
        int64_t share = 0;
        int64_t went[2];
        TRY(litryn_publish_fixed_ratio(label->share, &share));
        TRY(litryn_path_between(none, all, share, LITRYN_LAYOUT_ONE_INCH, went));
        along = went[0];
    }
    else
    {
        TRY(litryn_publish_signed_units(label->at, &along));
    }
    while (*piece + 2 < count && along > length[*piece])
    {
        along -= length[(*piece)++];
    }
    const int64_t own = length[*piece] ? length[*piece] : 1;
    return litryn_path_between(at[*piece], at[*piece + 1], along < own ? along : own, own, out);
}

/* The side of the piece of a line from `a` to `b` that its label stands on where none is written:
 * above a level one and on the right of an upright one, but outside what it goes round (`round`,
 * NULL for a line that goes round nothing). */
static unsigned label_side(const int64_t a[2], const int64_t b[2], const int64_t *round)
{
    const bool upright = llabs(b[1] - a[1]) > llabs(b[0] - a[0]);
    if (upright)
    {
        return round && a[0] == b[0] && a[0] == round[0] ? LITRYN_PUBLISHING_LABEL_LEFT
                                                         : LITRYN_PUBLISHING_LABEL_RIGHT;
    }
    return round && a[1] == b[1] && a[1] == round[3] ? LITRYN_PUBLISHING_LABEL_BOTTOM
                                                     : LITRYN_PUBLISHING_LABEL_TOP;
}

/* Stands the line's label beside the line through the `count` places of `at`, `width` wide, a
 * quarter of its text's size off it; or on it, where the line stops at the box `gap`. */
static litryn_result stand_label(collector *c, const litryn_publishing_line_ends *row,
                                 const tied_end end[2], const int64_t (*at)[2], size_t count,
                                 const int64_t *round, int64_t width, bool *on, int64_t gap[4])
{
    litryn_publishing *m = c->model;
    const litryn_publishing_graphic *g =
        (const litryn_publishing_graphic *)m->graphics.data + row->graphic;
    const litryn_publishing_node *n = (const litryn_publishing_node *)m->nodes.data + g->node + 1;
    const bool own = n->kind == LITRYN_PUBLISHING_NODE_FRAME;
    litryn_publishing_frame *frame =
        own ? (litryn_publishing_frame *)m->frames.data + n->object : NULL;
    litryn_publishing_furniture *item =
        own ? NULL : (litryn_publishing_furniture *)m->furniture.data + n->object;
    litryn_quantity_length *lengths = own ? frame->lengths + LITRYN_PUBLISHING_X : item->lengths;
    litryn_publishing_frame_fit *fit = own ? &frame->fit : &item->fit;
    int64_t size[2];
    int64_t anchor[2];
    size_t piece = 0;
    TRY(litryn_publish_signed_units(lengths[2], &size[0]));
    TRY(litryn_publish_signed_units(lengths[3], &size[1]));
    TRY(label_anchor(&row->label, end, at, count, &piece, anchor));
    const int64_t *a = at[piece];
    const int64_t *b = at[piece + 1];
    const unsigned side = row->label.side ? row->label.side : label_side(a, b, round);
    const int64_t off = fit->text_size / 4;
    int64_t place[2] = {anchor[0] - size[0] / 2, anchor[1] - size[1] / 2};
    *on = side == LITRYN_PUBLISHING_LABEL_CENTER;
    if (!*on)
    {
        const size_t axis =
            side == LITRYN_PUBLISHING_LABEL_TOP || side == LITRYN_PUBLISHING_LABEL_BOTTOM ? 1 : 0;
        const bool lesser =
            side == LITRYN_PUBLISHING_LABEL_TOP || side == LITRYN_PUBLISHING_LABEL_LEFT;
        int64_t past = 0;
        TRY(rises(a, b, anchor, axis, size[1 - axis] / 2, lesser, &past));
        past += off + width / 2;
        place[axis] = lesser ? anchor[axis] - past - size[axis] : anchor[axis] + past;
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity stands;
        TRY(litryn_publish_units_length(place[axis], &stands));
        lengths[axis] = stands.as.length;
        gap[axis] = place[axis] - off;
        gap[axis + 2] = place[axis] + size[axis] + off;
    }
    fit->written_y = lengths[1];
    return LITRYN_OK;
}

/* Gives a line its turns, and where it stops for its label (`gap`, NULL where it doesn't): the
 * outline it is drawn along. A label larger than its line stops none of it. */
static litryn_result take_turns(collector *c, const litryn_publishing_line_ends *row,
                                const int64_t (*at)[2], size_t count, const int64_t *gap)
{
    litryn_path_segment drawn[4 * LITRYN_ROUTE_POINTS];
    size_t made = 0;
    int64_t radius = 0;
    TRY(litryn_publish_signed_units(row->corner, &radius));
    TRY(gap ? litryn_path_beside_box(at, count, radius, gap, drawn, &made) : LITRYN_OK);
    TRY(made ? LITRYN_OK : litryn_path_right_angles(at, count, radius, drawn, &made));
    litryn_publishing_graphic *g =
        (litryn_publishing_graphic *)c->model->graphics.data + row->graphic;
    g->segments = c->model->path_segments.length;
    g->segment_count = made;
    return litryn_vector_append(&c->model->path_segments, drawn, made);
}

/* Sets where one line goes. */
static litryn_result tie_line(collector *c, const litryn_publishing_line_ends *row,
                              const object_name *named, size_t count, arranged_cells *cells,
                              tied_end end[2])
{
    litryn_publishing *m = c->model;
    litryn_publishing_graphic *g = (litryn_publishing_graphic *)m->graphics.data + row->graphic;
    const litryn_publishing_node *nodes = m->nodes.data;
    const size_t parent = nodes[g->node].parent;
    litryn_affine from_page = litryn_affine_identity();
    if (parent != SIZE_MAX)
    {
        const litryn_result turned = litryn_affine_invert(&nodes[parent].content, &from_page);
        if (turned != LITRYN_OK)
        {
            return hinted(c, g->whole, LITRYN_PUBLISHING_HINT_LINE_ENDS);
        }
    }
    const litryn_line_value *line = &parts_of(m, g).line->line;
    int64_t width = 0;
    int64_t run[2];
    TRY(litryn_publish_signed_units(g->lengths[4], &width));
    for (size_t k = 0; k < 2; ++k)
    {
        TRY(litryn_publish_signed_units(g->lengths[k], &end[0].aim[k]));
        TRY(litryn_publish_signed_units(g->lengths[2 + k], &run[k]));
    }
    for (size_t k = 0; k < 2; ++k)
    {
        end[k].tied = row->end[k].object[0] != 0;
        if (end[k].tied)
        {
            end[k].reach = litryn_path_head_reach(k ? line->end : line->start, width);
            TRY(read_end(c, &row->end[k], g->node, named, count, &from_page, &end[k]));
        }
    }
    g = (litryn_publishing_graphic *)m->graphics.data + row->graphic;
    for (size_t axis = 0; end[1].tied && axis < 2; ++axis)
    {
        const int64_t apart = end[1].aim[axis] - end[0].aim[axis];
        end[1].aim[axis] = apart > -LEVEL && apart < LEVEL ? end[0].aim[axis] : end[1].aim[axis];
    }
    int64_t at[LITRYN_ROUTE_POINTS][2] = {{end[0].aim[0], end[0].aim[1]},
                                          {end[1].aim[0], end[1].aim[1]}};
    size_t places = 2;
    int64_t round[4];
    bool met[2] = {false, false};
    const bool placed = !row->elbow && !end[0].tied && !end[1].tied;
    if (placed)
    {
        at[1][0] = at[0][0] + run[0];
        at[1][1] = at[0][1] + run[1];
    }
    else if (row->elbow)
    {
        const litryn_result found =
            right_angles(c, row, &from_page, end, run, cells, at, &places, round);
        if (found == LITRYN_ERROR_INVALID_ARGUMENT)
        {
            return hinted(c, g->whole, LITRYN_PUBLISHING_HINT_LINE_ENDS);
        }
        TRY(found);
        g = (litryn_publishing_graphic *)m->graphics.data + row->graphic;
    }
    else if (!end[1].tied)
    {
        /* `to:` is measured from where the line leaves its object, on the way it goes. */
        int64_t length = 0;
        TRY(litryn_path_length(run[0], run[1], &length));
        if (!length)
        {
            return hinted(c, g->whole, LITRYN_PUBLISHING_HINT_LINE_ENDS);
        }
        const int64_t zero[2] = {0, 0};
        int64_t past[2];
        TRY(litryn_path_between(zero, run, end[0].across, length, past));
        const int64_t far[2] = {at[0][0] + run[0] + past[0], at[0][1] + run[1] + past[1]};
        TRY(end[0].edge ? meet_edge(&end[0], far, at[0], &met[0]) : LITRYN_OK);
        at[1][0] = at[0][0] + run[0];
        at[1][1] = at[0][1] + run[1];
    }
    else
    {
        for (size_t k = 0; k < 2; ++k)
        {
            TRY(end[k].tied && end[k].edge ? meet_edge(&end[k], end[1 - k].aim, at[k], &met[k])
                                           : LITRYN_OK);
        }
        /* Objects over one another leave no way between their edges: it goes to their middles. */
        const size_t axis =
            llabs(end[1].aim[0] - end[0].aim[0]) > llabs(end[1].aim[1] - end[0].aim[1]) ? 0 : 1;
        const bool forward = end[1].aim[axis] > end[0].aim[axis];
        if ((met[0] || met[1]) &&
            (forward ? at[1][axis] <= at[0][axis] : at[1][axis] >= at[0][axis]))
        {
            for (size_t k = 0; k < 4; ++k)
            {
                at[k / 2][k % 2] = end[k / 2].aim[k % 2];
            }
        }
    }
    if (at[0][0] == at[1][0] && at[0][1] == at[1][1])
    {
        return hinted(c, g->whole, LITRYN_PUBLISHING_HINT_LINE_ENDS);
    }
    int64_t gap[4];
    bool stops = false;
    TRY(row->labelled ? stand_label(c, row, end, (const int64_t (*)[2])at, places,
                                    row->elbow ? round : NULL, width, &stops, gap)
                      : LITRYN_OK);
    if (places > 2)
    {
        make_room_on(end, at, places);
    }
    else if (!placed)
    {
        TRY(make_room(end, at));
    }
    if (places > 2 || stops)
    {
        TRY(take_turns(c, row, (const int64_t (*)[2])at, places, stops ? gap : NULL));
    }
    if (placed)
    {
        return LITRYN_OK; /* Where its own lengths say. */
    }
    const int64_t *stop = at[places - 1];
    for (size_t axis = 0; axis < 2; ++axis)
    {
        litryn_quantity start;
        litryn_quantity way;
        TRY(litryn_publish_units_length(at[0][axis], &start));
        TRY(litryn_publish_units_length(stop[axis] - at[0][axis], &way));
        g->lengths[axis] = start.as.length;
        g->lengths[2 + axis] = way.as.length;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_line_ends(collector *c)
{
    litryn_publishing *m = c->model;
    if (!m->line_ends.length)
    {
        return LITRYN_OK;
    }
    litryn_vector named;
    tied_end end[2] = {{.tied = false}, {.tied = false}};
    TRY(litryn_vector_init(&named, m->allocator, sizeof(object_name), _Alignof(object_name)));
    litryn_result r = litryn_vector_init(&end[0].edges, m->allocator, sizeof(litryn_path_edge),
                                         _Alignof(litryn_path_edge));
    const litryn_result second = litryn_vector_init(
        &end[1].edges, m->allocator, sizeof(litryn_path_edge), _Alignof(litryn_path_edge));
    r = r == LITRYN_OK ? second : r;
    arranged_cells cells = {.group = SIZE_MAX};
    const litryn_result third = litryn_vector_init(&cells.boxes, m->allocator,
                                                   sizeof(arranged_cell), _Alignof(arranged_cell));
    r = r == LITRYN_OK ? third : r;
    r = r == LITRYN_OK ? litryn_publish_object_names(m, &named) : r;
    for (size_t i = 0; r == LITRYN_OK && i < m->line_ends.length; ++i)
    {
        const litryn_publishing_line_ends row =
            ((const litryn_publishing_line_ends *)m->line_ends.data)[i];
        const litryn_vector edges[2] = {end[0].edges, end[1].edges};
        for (size_t k = 0; k < 2; ++k)
        {
            end[k] = (tied_end){.edges = edges[k]};
            litryn_vector_clear(&end[k].edges);
        }
        if (row.graphic < m->graphics.length &&
            ((const litryn_publishing_graphic *)m->graphics.data)[row.graphic].ends == i + 1)
        {
            const litryn_result tied = tie_line(c, &row, named.data, named.length, &cells, end);
            r = litryn_publish_past(
                c,
                tied == LITRYN_ERROR_LIMIT
                    ? hinted(
                          c,
                          ((const litryn_publishing_graphic *)m->graphics.data)[row.graphic].whole,
                          LITRYN_PUBLISHING_HINT_LINE_ENDS)
                    : tied);
        }
    }
    litryn_vector_destroy(&cells.boxes);
    litryn_vector_destroy(&end[1].edges);
    litryn_vector_destroy(&end[0].edges);
    litryn_vector_destroy(&named);
    return r;
}

litryn_result litryn_publish_line_run(const litryn_publishing *m, size_t object,
                                      const litryn_publishing_line_ends *line, size_t space,
                                      const int64_t place[2], int64_t run[2])
{
    /* Only read. */
    collector c = {.model = (litryn_publishing *)m};
    const litryn_publishing_node *nodes = m->nodes.data;
    litryn_affine from_page = litryn_affine_identity();
    TRY(space == SIZE_MAX ? LITRYN_OK : litryn_affine_invert(&nodes[space].content, &from_page));
    tied_end end[2] = {{.tied = true}, {.tied = false}};
    TRY(litryn_vector_init(&end[0].edges, m->allocator, sizeof(litryn_path_edge),
                           _Alignof(litryn_path_edge)));
    litryn_result r = read_object(&c, object, line->end[0].point, &from_page, &end[0]);
    int64_t from[2] = {end[0].aim[0], end[0].aim[1]};
    bool met = false;
    if (r == LITRYN_OK && !line->elbow && end[0].edge)
    {
        r = meet_edge(&end[0], place, from, &met);
    }
    /* With right angles the side it leaves by is the one its run asks for, which is measured from
     * that side: the first answer settles which. */
    for (size_t k = 0; r == LITRYN_OK && line->elbow && k < 2; ++k)
    {
        int64_t at[LITRYN_ROUTE_POINTS][2] = {{0}};
        size_t count = 0;
        const int64_t asked[2] = {place[0] - from[0], place[1] - from[1]};
        int64_t round[4];
        r = right_angles(&c, line, &from_page, end, asked, NULL, at, &count, round);
        memcpy(from, r == LITRYN_OK ? at[0] : from, sizeof(from));
    }
    for (size_t axis = 0; axis < 2; ++axis)
    {
        run[axis] = place[axis] - from[axis];
    }
    litryn_vector_destroy(&end[0].edges);
    return r;
}
