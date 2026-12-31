/* A story's text in the columns of its frame thread: which lines each holds, and each line where
 * composition set it, in page coordinates. */
#include "pagination.h"
#include <litryn/vector.h>

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

/* A column's lines from its line `line` on, up to the next move, stand `down` below where they were
 * set. */
typedef struct line_move
{
    size_t line;
    litryn_layout_unit down;
} line_move;

struct litryn_publishing_flow_result
{
    litryn_allocator allocator;
    litryn_publishing_flow_view view;
    litryn_vector columns; /* litryn_publishing_flow_column: `thread` of them, then the areas. */
    size_t thread;
    litryn_vector chords;
    litryn_vector moves; /* line_move, by column (litryn_publishing_flow_column.move_first). */
    /* The view's line_changes, and the lines of the last flow and of this one up to which they are
     * told. */
    litryn_edit_list changes;
    size_t told[2];
    litryn_publishing_flow_position (*position_at)(const void *user, size_t line);
    const void *user;
};

/* What a flow is made from: its plan, and the last flow with the runs of lines that may stand
 * elsewhere (line_runs; `was` NULL: none). */
typedef struct flow_input
{
    const litryn_publishing_view *model;
    const litryn_publishing_flow_plan *plan;
    const litryn_publishing_flow_result *was;
    litryn_edit_list runs;
    litryn_edit_index changed;
    litryn_vector blocks; /* edge_block: those of the column whose lines are being moved. */
} flow_input;

/* A column's lines [first, past) of one edge (litryn_publishing_flow_plan.edge_at): where in it
 * composition set them, how high, and what they take there with the space below them. */
typedef struct edge_block
{
    size_t first, past;
    bool foot;
    litryn_layout_unit top, height, takes;
} edge_block;

/* a + b, at the end of what a coordinate holds where it passes that: a quarter-turned table cell's
 * lines stack without bound. */
static litryn_layout_unit sum(litryn_layout_unit a, litryn_layout_unit b)
{
    return b > 0 && a > INT64_MAX - b ? INT64_MAX : a + b;
}

static litryn_publishing_flow_column *columns_of(const litryn_publishing_flow_result *r)
{
    return r->columns.data;
}

static litryn_publishing_frame_view first_frame(const litryn_publishing_flow_result *r,
                                                const flow_input *in, size_t *frame)
{
    *frame = litryn_publishing_story_at(in->model->order, r->view.story).first_frame;
    return litryn_publishing_frame_at(in->model->order, *frame);
}

/* Every column of the thread's frames. */
static litryn_result frame_columns(litryn_publishing_flow_result *r, const flow_input *in)
{
    size_t frame;
    size_t visited = 0;
    for (litryn_publishing_frame_view at = first_frame(r, in, &frame); frame != SIZE_MAX;
         frame = at.next, at = litryn_publishing_frame_at(in->model->order, frame))
    {
        if (!at.definition || ++visited > in->model->frame_count ||
            at.definition->story != r->view.story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_flow_column column = {.chord_first = r->chords.length,
                                                .vertical_align = at.definition->vertical_align};
        if (at.definition->along)
        {
            TRY(litryn_publishing_frame_path(r->view.publishing, frame, &r->chords, &column.path));
            column.chord_count = r->chords.length - column.chord_first;
        }
        for (size_t i = 0; i < at.definition->columns; ++i)
        {
            TRY(litryn_publishing_column_materialize(r->view.publishing, frame, i, &column.box));
            TRY(litryn_vector_append(&r->columns, &column, 1));
        }
    }
    return LITRYN_OK;
}

/* With spans, the regions composition made of the thread's frames. */
static litryn_result band_columns(litryn_publishing_flow_result *r, const flow_input *in)
{
    size_t frame;
    litryn_publishing_frame_view at = first_frame(r, in, &frame);
    for (size_t i = 0; i < in->plan->region_count; ++i)
    {
        const litryn_publishing_flow_region *region = &in->plan->regions[i];
        while (at.definition && frame != region->frame)
        {
            frame = at.next;
            at = litryn_publishing_frame_at(in->model->order, frame);
        }
        if (!at.definition || at.definition->story != r->view.story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_flow_column column = {.region = *region,
                                                .vertical_align = at.definition->vertical_align};
        TRY(litryn_publishing_region_materialize(
            r->view.publishing, frame, region->first_column, region->columns, region->measure,
            region->from_right, region->top, region->extent, &column.box));
        TRY(litryn_vector_append(&r->columns, &column, 1));
    }
    return LITRYN_OK;
}

/* Each footnote area, a column at its column's foot, which a balanced one's extent ends: the whole
 * column where its notes are higher. */
static litryn_result note_areas(litryn_publishing_flow_result *r, const flow_input *in)
{
    const litryn_publishing_flow_plan *plan = in->plan;
    for (size_t k = 0; k < plan->area_count; ++k)
    {
        const litryn_publishing_flow_area *area = &plan->areas[k];
        if (area->column >= r->thread || (k && area->column <= plan->areas[k - 1].column))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_publishing_flow_column *holder = &columns_of(r)[area->column];
        litryn_publishing_flow_column column = {.box = holder->box, .area_of = area->column + 1};
        const litryn_layout_unit extent =
            area->column - plan->balance.first_column < plan->balance.column_count
                ? plan->balance.extent
                : holder->box.bottom - holder->box.top;
        if (plan->note_gap < 0 || area->height < 0 || extent < 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        holder->reserve = plan->note_gap < extent && area->height < extent - plan->note_gap
                              ? area->height + plan->note_gap
                              : extent;
        column.box.bottom = column.box.top + extent;
        column.box.top = column.box.bottom - holder->reserve;
        column.box.right = column.box.left + plan->note_measure;
        TRY(litryn_vector_append(&r->columns, &column, 1));
    }
    return LITRYN_OK;
}

/* The runs of changed lines, each from the list markers before it on: a marker stands with the line
 * it marks. */
static litryn_result line_runs(litryn_publishing_flow_result *r, flow_input *in,
                               const litryn_edit_index *changed)
{
    size_t past = 0;
    TRY(litryn_edit_list_init(&in->runs, r->allocator));
    for (size_t k = 0; k < changed->count; ++k)
    {
        litryn_edit_range run = changed->range[k];
        size_t now = run.start + changed->moved[k];
        while (run.start > past && now - 1 < in->plan->line_count &&
               in->plan->position_at(in->plan->user, now - 1).marks)
        {
            --run.start;
            --now;
            ++run.length;
        }
        past = run.end;
        TRY(litryn_vector_append(&in->runs.ranges, &run, 1));
    }
    return litryn_edit_list_settle(&in->runs, in->was->view.line_count, in->plan->line_count,
                                   &in->changed);
}

/* The first of the text's lines [low, high) that stands in column `column` or past it, `high` where
 * none does: the lines before `low` stand before it. Sought outward from `guess`. */
static size_t first_from(const litryn_publishing_flow_plan *plan, size_t column, size_t low,
                         size_t high, size_t guess)
{
    bool rose = false;
    bool fell = false;
    for (size_t step = 1; low < high; step *= 2)
    {
        const size_t at = guess < low ? low : guess < high ? guess : high - 1;
        if (plan->position_at(plan->user, at).column < column)
        {
            low = at + 1;
            rose = true;
        }
        else
        {
            high = at;
            fell = true;
        }
        const size_t room = high - low;
        guess = rose && fell ? low + room / 2
                : rose       ? low + (step < room ? step - 1 : room / 2)
                             : high - (step < room ? step : room);
    }
    return low;
}

/* Where the last flow's line `line`, the first of its column or past, may stand now: every line
 * that a run of changed ones, or several with none between, that ends or begins there or holds it
 * made; *low is *high where none does and the line stands. */
static void line_room(const litryn_edit_index *changed, size_t line, size_t *low, size_t *high)
{
    const litryn_edit_range *run = changed->range;
    size_t end = litryn_edit_index_begun(changed, line);
    size_t first = end;
    size_t from = line;
    size_t to = line;
    for (; first && run[first - 1].end >= from; --first)
    {
        from = run[first - 1].start;
        to = run[first - 1].end > to ? run[first - 1].end : to;
    }
    for (; first < end && end < changed->count && run[end].start == to; ++end)
    {
        to = run[end].end;
    }
    *low = from + litryn_edit_index_moved(changed, first);
    *high = to + litryn_edit_index_moved(changed, end);
}

/* The lines each column holds: the text's, whose columns do not descend, and where each of those
 * has one the footnotes', by the plan's areas. */
static litryn_result find_lines(litryn_publishing_flow_result *r, const flow_input *in)
{
    const litryn_publishing_flow_plan *plan = in->plan;
    litryn_publishing_flow_column *columns = columns_of(r);
    const litryn_publishing_flow_result *was = in->was;
    size_t first = 0;
    for (size_t k = 0; k < r->thread; ++k)
    {
        /* Where the next column's lines begin; past the last one's, the lines no column holds. */
        size_t low = first;
        size_t high = plan->text_lines;
        size_t guess = first + (k ? columns[k - 1].line_count : 0);
        if (was && k < was->thread)
        {
            const litryn_publishing_flow_column *held = &columns_of(was)[k];
            size_t from;
            size_t to;
            line_room(&in->changed, held->first_line + held->line_count, &from, &to);
            low = from > low ? from : low;
            high = to < high ? to : high;
            guess = first + held->line_count;
        }
        if (low > plan->text_lines)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        r->view.sought += low < high;
        const size_t next = low < high ? first_from(plan, k + 1, low, high, guess) : low;
        columns[k].first_line = first;
        columns[k].line_count = next - first;
        first = next;
    }
    const bool whole = first == plan->text_lines;
    for (size_t k = 0; k < plan->area_count; ++k)
    {
        const litryn_publishing_flow_area *area = &plan->areas[k];
        litryn_publishing_flow_column *column = &columns[r->thread + k];
        if (whole && (area->first_line != first || area->line_count > plan->line_count - first))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        column->first_line = first;
        column->line_count = whole ? area->line_count : 0;
        first += column->line_count;
    }
    r->view.placed_lines = first;
    r->view.overset = first < plan->line_count;
    return LITRYN_OK;
}

static bool same_box(const litryn_publishing_column_box *a, const litryn_publishing_column_box *b)
{
    return a->frame == b->frame && a->page == b->page && a->column == b->column &&
           a->left == b->left && a->top == b->top && a->right == b->right &&
           a->bottom == b->bottom && a->side == b->side;
}

/* Whether column `x` holds the lines column `y` of the last flow held, each as it was set. */
static bool same_lines(const flow_input *in, const litryn_publishing_flow_column *x,
                       const litryn_publishing_flow_column *y)
{
    return x->line_count == y->line_count &&
           (!x->line_count ||
            (!litryn_edit_index_meets(&in->changed, x->first_line, x->first_line + x->line_count) &&
             litryn_edit_index_last(&in->changed, x->first_line, NULL) == y->first_line));
}

/* How far down a column's line `line` stands below where it was set. */
static litryn_layout_unit moved_down(const litryn_publishing_flow_result *r,
                                     const litryn_publishing_flow_column *c, size_t line)
{
    const line_move *moves = (const line_move *)r->moves.data + c->move_first;
    size_t low = 0;
    size_t high = c->move_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (moves[middle].line <= line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low ? moves[low - 1].down : 0;
}

/* The lowest end of column `column`'s lines and of what ends below them, its top without any. With
 * `steps`, where its lines start a step (align_columns) past the first, each a move of nothing yet.
 */
static litryn_result column_lowest(litryn_publishing_flow_result *r,
                                   litryn_publishing_flow_lines *lines, size_t column, bool steps,
                                   litryn_layout_unit *out)
{
    const litryn_publishing_flow_column *c = &columns_of(r)[column];
    litryn_layout_unit lowest = sum(c->box.top, c->ends);
    litryn_layout_unit previous = 0;
    for (size_t i = 0; i < c->line_count; ++i)
    {
        litryn_publishing_flow_line line;
        TRY(litryn_publishing_flow_line_at(lines, c->first_line + i, &line));
        if (steps && i && line.block_start >= previous)
        {
            const line_move step = {.line = i};
            TRY(litryn_vector_append(&r->moves, &step, 1));
        }
        previous = line.block_end;
        lowest = line.block_end > lowest ? line.block_end : lowest;
    }
    *out = lowest;
    return LITRYN_OK;
}

/* Column `c`'s blocks, and what those at its top and those at its foot take. A line that no column
 * holds stands alone in its own, from its top: that column has none. */
static litryn_result edge_blocks(litryn_publishing_flow_lines *lines, flow_input *in,
                                 const litryn_publishing_flow_column *c, litryn_layout_unit extent,
                                 litryn_layout_unit takes[2])
{
    const litryn_publishing_flow_plan *plan = in->plan;
    if (in->model->grown_count)
    {
        const litryn_publishing_frame *frame =
            litryn_publishing_frame_at(in->model->order, c->box.frame).definition;
        extent = litryn_publishing_edge_capacity(frame, extent);
    }
    edge_block block = {0};
    litryn_publishing_flow_edge open = {0}; /* Its last line's so far. */
    takes[0] = takes[1] = 0;
    in->blocks.length = 0;
    for (size_t i = 0; i <= c->line_count; ++i)
    {
        const size_t line = c->first_line + i;
        const bool past = i == c->line_count;
        const litryn_publishing_flow_edge at =
            past ? (litryn_publishing_flow_edge){0} : plan->edge_at(plan->user, line);
        if (!open.edge && !at.edge)
        {
            continue;
        }
        const litryn_layout_unit top =
            past ? extent : plan->position_at(plan->user, line).block_start;
        if (open.edge && at.edge != open.edge)
        {
            if (block.height > extent - block.top)
            {
                takes[0] = takes[1] = 0;
                in->blocks.length = 0;
                return LITRYN_OK;
            }
            litryn_layout_unit below = top - block.top - block.height;
            below = below < 0 ? 0 : below;
            block.past = i;
            block.takes = block.height + (open.after < below ? open.after : below);
            takes[block.foot] += block.takes;
            TRY(litryn_vector_append(&in->blocks, &block, 1));
        }
        if (at.edge)
        {
            litryn_line_geometry_line set;
            TRY(litryn_line_geometry_line_at(&lines->read, line, &set));
            if (at.edge != open.edge)
            {
                block = (edge_block){
                    .first = i, .foot = at.edge == LITRYN_PUBLISHING_FLOW_EDGE_FOOT, .top = top};
            }
            block.height = top - block.top + (set.above_baseline + set.below_baseline) + at.rest;
        }
        open = at;
    }
    return LITRYN_OK;
}

/* Column `c`'s lines from its line `line` on stand `down` below where they were set: a move where
 * those before them do not. */
static litryn_result move_from(litryn_publishing_flow_result *r, litryn_publishing_flow_column *c,
                               size_t line, litryn_layout_unit down)
{
    const line_move move = {.line = line, .down = down};
    if (down == (c->move_count ? ((line_move *)r->moves.data)[r->moves.length - 1].down : 0))
    {
        return LITRYN_OK;
    }
    ++c->move_count;
    return litryn_vector_append(&r->moves, &move, 1);
}

/* The objects at a column's top and foot, and its other lines past them
 * (litryn_publishing_flow_plan.edge_at). */
static litryn_result edge_moves(litryn_publishing_flow_result *r,
                                litryn_publishing_flow_lines *lines, flow_input *in,
                                litryn_publishing_flow_column *c)
{
    const litryn_layout_unit extent = c->box.bottom - c->box.top - c->reserve;
    litryn_layout_unit takes[2];
    TRY(edge_blocks(lines, in, c, extent, takes));
    const edge_block *blocks = in->blocks.data;
    const size_t count = in->blocks.length;
    litryn_layout_unit before[2] = {0, 0}; /* What the blocks passed take. */
    size_t line = 0;
    c->move_first = r->moves.length;
    for (size_t k = 0; k <= count; ++k)
    {
        TRY(line < (k < count ? blocks[k].first : c->line_count)
                ? move_from(r, c, line, takes[0] - before[0] - before[1])
                : LITRYN_OK);
        if (k < count)
        {
            const edge_block *b = &blocks[k];
            const litryn_layout_unit to =
                b->foot ? extent - (takes[1] - before[1] - b->takes) - b->height : before[0];
            TRY(move_from(r, c, b->first, to - b->top));
            before[b->foot] += b->takes;
            line = b->past;
        }
    }
    return LITRYN_OK;
}

/* The first line of the object that moves a column's line `line` by `down`: its own, the next one
 * at the top where it goes down, else the last one at the foot before it. */
static litryn_result moved_by(litryn_publishing_flow_lines *lines, flow_input *in,
                              const litryn_publishing_flow_column *c, size_t line,
                              litryn_layout_unit down, size_t *cause)
{
    litryn_layout_unit takes[2];
    TRY(edge_blocks(lines, in, c, c->box.bottom - c->box.top - c->reserve, takes));
    const edge_block *blocks = in->blocks.data;
    bool found = false;
    for (size_t k = 0; !found && k < in->blocks.length; ++k)
    {
        const edge_block *b = &blocks[k];
        const bool own = line >= b->first && line < b->past;
        const bool next = down > 0 && !b->foot && b->first > line;
        if (own || next || (down < 0 && b->foot && b->past <= line))
        {
            *cause = c->first_line + b->first;
            found = own || next;
        }
    }
    return LITRYN_OK;
}

/* Whether each line that column `k`'s objects at its edges move may be moved
 * (litryn_publishing_flow_plan.clear_at); else the view's `barred`. */
static litryn_result edges_clear(litryn_publishing_flow_result *r,
                                 litryn_publishing_flow_lines *lines, flow_input *in, size_t k)
{
    const litryn_publishing_flow_plan *plan = in->plan;
    const litryn_publishing_flow_column *c = &columns_of(r)[k];
    bool clear = true;
    TRY(plan->clear_at(plan->mover, k, 0, c->box.bottom - c->box.top - c->reserve, &clear));
    for (size_t i = 0; !clear && r->view.barred == SIZE_MAX && i < c->line_count; ++i)
    {
        const size_t line = c->first_line + i;
        const litryn_publishing_flow_position at = plan->position_at(plan->user, line);
        /* A marker stands beside the line it marks, and moves with it. */
        const litryn_layout_unit down = at.marks ? 0 : moved_down(r, c, i);
        if (!down)
        {
            continue;
        }
        litryn_line_geometry_line set;
        TRY(litryn_line_geometry_line_at(&lines->read, line, &set));
        const litryn_layout_unit height = set.above_baseline + set.below_baseline;
        const litryn_layout_unit to = at.block_start + down;
        bool moves = true;
        if (plan->edge_at(plan->user, line).edge)
        {
            TRY(plan->clear_at(plan->mover, k, at.block_start, height, &moves));
            TRY(moves ? plan->clear_at(plan->mover, k, to, height, &moves) : LITRYN_OK);
        }
        else
        {
            TRY(plan->clear_at(plan->mover, k, down < 0 ? to : at.block_start,
                               height + (down < 0 ? -down : down), &moves));
        }
        TRY(moves ? LITRYN_OK : moved_by(lines, in, c, i, down, &r->view.barred));
    }
    return LITRYN_OK;
}

/* What a column leaves below `lowest`, above its footnote area; none below zero. */
static litryn_layout_unit room_below(const litryn_publishing_flow_column *c,
                                     litryn_layout_unit lowest)
{
    const litryn_layout_unit foot = c->box.bottom - c->reserve;
    return foot > lowest ? foot - lowest : 0;
}

/* `vertical-align` (LANGUAGE §5) of one frame's columns [from, end). Centered or at the bottom, the
 * lines of all of them move down by half, rounded down, or all of the least room that one of them
 * holding lines leaves, so they keep one top. Justified, each spreads its own room between its
 * lines' steps: a line starting at or below the end of the line before it starts one (a list's
 * marker shares its item's), and step k of n moves down floor(room * k / (n - 1)), the last one's
 * end at the foot; one step stays at the top. */
static litryn_result align_columns(litryn_publishing_flow_result *r,
                                   litryn_publishing_flow_lines *lines, size_t from, size_t end)
{
    litryn_publishing_flow_column *columns = columns_of(r);
    const unsigned align = columns[from].vertical_align;
    litryn_layout_unit least = INT64_MAX;
    for (size_t k = from; k < end; ++k)
    {
        if (!columns[k].line_count)
        {
            continue;
        }
        const size_t first = r->moves.length;
        litryn_layout_unit lowest;
        TRY(column_lowest(r, lines, k, align == LITRYN_PUBLISHING_ALIGN_JUSTIFY, &lowest));
        const litryn_layout_unit room = room_below(&columns[k], lowest);
        least = room < least ? room : least;
        const size_t steps = r->moves.length - first;
        if (steps >= UINT32_C(1) << 31)
        {
            return LITRYN_ERROR_LIMIT;
        }
        for (size_t i = 0; i < steps; ++i)
        {
            /* Its whole parts and the rest's apart: no wide product. */
            const litryn_layout_unit over = (litryn_layout_unit)steps;
            const litryn_layout_unit step = (litryn_layout_unit)i + 1;
            ((line_move *)r->moves.data)[first + i].down =
                room / over * step + room % over * step / over;
        }
        columns[k].move_first = first;
        columns[k].move_count = steps;
    }
    const line_move move = {.down = align == LITRYN_PUBLISHING_ALIGN_CENTER ? least / 2 : least};
    for (size_t k = from; align != LITRYN_PUBLISHING_ALIGN_JUSTIFY && k < end; ++k)
    {
        if (columns[k].line_count && move.down)
        {
            columns[k].move_first = r->moves.length;
            columns[k].move_count = 1;
            TRY(litryn_vector_append(&r->moves, &move, 1));
        }
    }
    return LITRYN_OK;
}

/* The last flow's column `k` where it had the box, the foot and the lines, each as it was set, that
 * column `k` has; else NULL. */
static const litryn_publishing_flow_column *stood(const litryn_publishing_flow_result *r,
                                                  const flow_input *in, size_t k)
{
    const litryn_publishing_flow_column *x = &columns_of(r)[k];
    const litryn_publishing_flow_column *y =
        in->was && k < in->was->thread ? &columns_of(in->was)[k] : NULL;
    return y && same_box(&x->box, &y->box) && x->reserve == y->reserve && same_lines(in, x, y)
               ? y
               : NULL;
}

/* Whether the columns [from, end) leave the room they left the last flow, so its moves stand. */
static bool moves_stand(const litryn_publishing_flow_result *r, const flow_input *in, size_t from,
                        size_t end)
{
    for (size_t k = from; k < end; ++k)
    {
        const litryn_publishing_flow_column *x = &columns_of(r)[k];
        const litryn_publishing_flow_column *y = stood(r, in, k);
        if (!y || x->vertical_align != y->vertical_align || x->ends != y->ends)
        {
            return false;
        }
    }
    return true;
}

static litryn_result keep_moves(litryn_publishing_flow_result *r, const flow_input *in, size_t from,
                                size_t end)
{
    for (size_t k = from; k < end; ++k)
    {
        const litryn_publishing_flow_column *was = &columns_of(in->was)[k];
        columns_of(r)[k].move_first = r->moves.length;
        columns_of(r)[k].move_count = was->move_count;
        TRY(was->move_count
                ? litryn_vector_append(&r->moves,
                                       (const line_move *)in->was->moves.data + was->move_first,
                                       was->move_count)
                : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* Whether one of the story's written frames grows with its text; a body frame's height is fixed. */
static bool story_grows(const litryn_publishing_flow_result *r, const flow_input *in)
{
    size_t frame;
    size_t visited = 0;
    litryn_publishing_frame_view at = first_frame(r, in, &frame);
    while (at.definition && !at.definition->generated && !at.definition->grow &&
           ++visited < in->model->frame_count)
    {
        at = litryn_publishing_frame_at(in->model->order, at.next);
    }
    return at.definition && !at.definition->generated && at.definition->grow;
}

/* Column `k`'s objects at its edges. One that stands as it did keeps its moves: alignment's, if it
 * had those, none, since no frame with such an object is aligned. */
static litryn_result move_edges(litryn_publishing_flow_result *r,
                                litryn_publishing_flow_lines *lines, flow_input *in, size_t k)
{
    const litryn_publishing_flow_column *was = stood(r, in, k);
    return !was                   ? edge_moves(r, lines, in, &columns_of(r)[k])
           : !was->vertical_align ? keep_moves(r, in, k, k + 1)
                                  : LITRYN_OK;
}

/* Where the objects at its columns' edges go, what the story's auto-size frame's text takes, then
 * where its aligned frames' lines go, as if composition had set them there: what each column holds
 * is what it holds at the top. */
static litryn_result move_lines(litryn_publishing_flow_result *r, flow_input *in)
{
    litryn_publishing_flow_column *columns = columns_of(r);
    litryn_publishing_flow_lines lines;
    TRY(litryn_publishing_flow_read(r, &lines));
    const bool grows = story_grows(r, in);
    r->view.grown = grows ? 0 : -1;
    for (size_t from = 0, end; from < r->thread; from = end)
    {
        const size_t frame = columns[from].box.frame;
        const bool aligned = columns[from].vertical_align != LITRYN_PUBLISHING_ALIGN_TOP;
        const bool grown =
            grows && litryn_publishing_frame_at(in->model->order, frame).definition->grow;
        bool held = false;
        for (end = from; end < r->thread && columns[end].box.frame == frame; ++end)
        {
            litryn_publishing_flow_column *c = &columns[end];
            held |= c->line_count != 0;
            TRY(c->line_count && in->plan->edge_at ? move_edges(r, &lines, in, end) : LITRYN_OK);
            TRY(c->move_count && in->plan->clear_at ? edges_clear(r, &lines, in, end) : LITRYN_OK);
            if ((!aligned && !grown) || !c->line_count)
            {
                continue;
            }
            c->ends = in->plan->ends_at
                          ? in->plan->ends_at(in->plan->user, c->first_line + c->line_count - 1)
                          : 0;
            litryn_layout_unit lowest = c->box.top;
            TRY(grown ? column_lowest(r, &lines, end, false, &lowest) : LITRYN_OK);
            const litryn_layout_unit extent = sum(sum(lowest, -c->box.top), c->reserve);
            r->view.grown = grown && extent > r->view.grown ? extent : r->view.grown;
        }
        bool moves = aligned && held;
        if (moves && in->plan->may_move)
        {
            TRY(in->plan->may_move(in->plan->mover, columns, from, end, &moves));
            r->view.unmoved |= !moves;
            for (size_t k = from; !moves && k < end; ++k)
            {
                columns[k].vertical_align = LITRYN_PUBLISHING_ALIGN_TOP;
            }
        }
        if (moves)
        {
            r->view.realigned = true;
            TRY(moves_stand(r, in, from, end) ? keep_moves(r, in, from, end)
                                              : align_columns(r, &lines, from, end));
        }
    }
    return LITRYN_OK;
}

static bool same_moves(const litryn_publishing_flow_result *a,
                       const litryn_publishing_flow_column *x,
                       const litryn_publishing_flow_result *b,
                       const litryn_publishing_flow_column *y)
{
    const line_move *p = (const line_move *)a->moves.data + x->move_first;
    const line_move *q = (const line_move *)b->moves.data + y->move_first;
    if (x->move_count != y->move_count)
    {
        return false;
    }
    for (size_t k = 0; k < x->move_count; ++k)
    {
        if (p[k].line != q[k].line || p[k].down != q[k].down)
        {
            return false;
        }
    }
    return true;
}

static bool same_path(const litryn_publishing_flow_result *a,
                      const litryn_publishing_flow_column *x,
                      const litryn_publishing_flow_result *b,
                      const litryn_publishing_flow_column *y)
{
    if (!x->chord_count && !y->chord_count)
    {
        return true;
    }
    const litryn_publishing_path *p = &x->path;
    const litryn_publishing_path *q = &y->path;
    if (x->chord_count != y->chord_count || p->start != q->start || p->end != q->end ||
        p->length != q->length || p->reversed != q->reversed || p->align != q->align ||
        p->effect != q->effect || p->centre[0] != q->centre[0] || p->centre[1] != q->centre[1])
    {
        return false;
    }
    const litryn_path_chord *m = (const litryn_path_chord *)a->chords.data + x->chord_first;
    const litryn_path_chord *n = (const litryn_path_chord *)b->chords.data + y->chord_first;
    for (size_t k = 0; k < x->chord_count; ++k)
    {
        if (m[k].x0 != n[k].x0 || m[k].y0 != n[k].y0 || m[k].x1 != n[k].x1 || m[k].y1 != n[k].y1 ||
            m[k].start != n[k].start || m[k].length != n[k].length)
        {
            return false;
        }
    }
    return true;
}

/* Whether a line set alike in columns `x` and `y` stands at one place. */
static bool same_place(const litryn_publishing_flow_result *a,
                       const litryn_publishing_flow_column *x,
                       const litryn_publishing_flow_result *b,
                       const litryn_publishing_flow_column *y)
{
    return same_box(&x->box, &y->box) && same_path(a, x, b, y) && same_moves(a, x, b, y);
}

/* The lines [now, now + count) stand where the last flow's from `was` on did; those between them
 * and the ones told before are a run. */
static litryn_result lines_stand(litryn_publishing_flow_result *r, size_t was, size_t now,
                                 size_t count)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    if (was < r->told[0] || now < r->told[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_edit_range run = {.start = r->told[0], .end = was, .length = now - r->told[1]};
    TRY(run.end > run.start || run.length ? litryn_vector_append(&r->changes.ranges, &run, 1)
                                          : LITRYN_OK);
    r->told[0] = was + count;
    r->told[1] = now + count;
    return LITRYN_OK;
}

/* Of the lines [at, end), those no run of changed ones made that were among the last flow's lines
 * from `first` on, `count` of them: each stands, with `growth` only where its number grew by that.
 * *run is the first run not passed. */
static litryn_result unchanged_stand(litryn_publishing_flow_result *r,
                                     const litryn_edit_index *changed, size_t *run, size_t at,
                                     size_t end, size_t first, size_t count, const size_t *growth)
{
    while (at < end)
    {
        const litryn_edit_range *next = *run < changed->count ? &changed->range[*run] : NULL;
        const size_t moved = litryn_edit_index_moved(changed, *run);
        const size_t start = next ? next->start + moved : end;
        if (next && start + next->length <= at)
        {
            ++*run;
            continue;
        }
        if (next && start <= at)
        {
            at = start + next->length;
            continue;
        }
        const size_t stop = start < end ? start : end;
        size_t from = at - moved;
        size_t past = stop - moved;
        from = from < first ? first : from;
        past = past > first + count ? first + count : past;
        TRY(from < past && (!growth || moved == *growth)
                ? lines_stand(r, from, from + moved, past - from)
                : LITRYN_OK);
        at = stop;
    }
    return LITRYN_OK;
}

/* Whether not all of a column's lines are moved alike: each then by its number in it. */
static bool moved_apart(const litryn_publishing_flow_result *r,
                        const litryn_publishing_flow_column *c)
{
    return c->move_count > 1 ||
           (c->move_count && ((const line_move *)r->moves.data)[c->move_first].line);
}

/* The lines that stand where the last flow's did, and with them the view's line_changes. */
static litryn_result tell_changes(litryn_publishing_flow_result *r, const flow_input *in)
{
    const litryn_publishing_flow_result *was = in->was;
    const litryn_publishing_flow_column *columns = columns_of(r);
    if (was)
    {
        const litryn_publishing_flow_column *held = columns_of(was);
        size_t run = 0;
        for (size_t k = 0; k < r->thread && k < was->thread; ++k)
        {
            const size_t growth = columns[k].first_line - held[k].first_line;
            if (same_place(r, &columns[k], was, &held[k]))
            {
                TRY(unchanged_stand(r, &in->changed, &run, columns[k].first_line,
                                    columns[k].first_line + columns[k].line_count,
                                    held[k].first_line, held[k].line_count,
                                    moved_apart(r, &columns[k]) ? &growth : NULL));
            }
        }
        /* A note's place is in its area, below the lines before it there. */
        size_t j = was->thread;
        for (size_t k = r->thread; k < r->columns.length; ++k)
        {
            while (j < was->columns.length && held[j].area_of < columns[k].area_of)
            {
                ++j;
            }
            if (j < was->columns.length && same_place(r, &columns[k], was, &held[j]) &&
                same_lines(in, &columns[k], &held[j]))
            {
                TRY(lines_stand(r, held[j].first_line, columns[k].first_line,
                                columns[k].line_count));
            }
        }
        /* The lines that have no place had none. */
        run = 0;
        TRY(unchanged_stand(r, &in->changed, &run, r->view.placed_lines, r->view.line_count,
                            was->view.placed_lines, was->view.line_count - was->view.placed_lines,
                            NULL));
    }
    const size_t before = was ? was->view.line_count : 0;
    if (before < r->told[0] || r->view.line_count < r->told[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_edit_range last = {
        .start = r->told[0], .end = before, .length = r->view.line_count - r->told[1]};
    TRY(last.end > last.start || last.length ? litryn_vector_append(&r->changes.ranges, &last, 1)
                                             : LITRYN_OK);
    return litryn_edit_list_settle(&r->changes, before, r->view.line_count, &r->view.line_changes);
}

static litryn_result make(litryn_publishing_flow_result *r, flow_input *in,
                          const litryn_edit_index *changed)
{
    const litryn_allocator a = r->allocator;
    TRY(litryn_vector_init(&r->columns, a, sizeof(litryn_publishing_flow_column),
                           _Alignof(litryn_publishing_flow_column)));
    TRY(litryn_vector_init(&r->chords, a, sizeof(litryn_path_chord), _Alignof(litryn_path_chord)));
    TRY(litryn_vector_init(&r->moves, a, sizeof(line_move), _Alignof(line_move)));
    TRY(litryn_edit_list_init(&r->changes, a));
    TRY(litryn_vector_init(&in->blocks, a, sizeof(edge_block), _Alignof(edge_block)));
    TRY(in->was ? line_runs(r, in, changed) : LITRYN_OK);
    TRY(in->plan->region_count ? band_columns(r, in) : frame_columns(r, in));
    r->thread = r->columns.length;
    TRY(note_areas(r, in));
    TRY(find_lines(r, in));
    TRY(move_lines(r, in));
    TRY(tell_changes(r, in));
    r->view.columns = r->columns.data;
    r->view.column_count = r->columns.length;
    r->view.chords = r->chords.data;
    r->view.chord_count = r->chords.length;
    return LITRYN_OK;
}

litryn_result litryn_publishing_flow_build(litryn_allocator allocator,
                                           const litryn_publishing_flow_request *q,
                                           litryn_publishing_flow_result **out)
{
    if (!litryn_allocator_is_valid(allocator) || !q || !q->publishing || !q->geometry || !q->plan ||
        !out || (q->previous && !q->changed))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_publishing_flow_plan *plan = q->plan;
    litryn_publishing_view model;
    litryn_line_geometry_reader read;
    TRY(litryn_publishing_get(q->publishing, &model));
    TRY(litryn_line_geometry_read(q->geometry, &read));
    if (q->story >= model.story_count || plan->line_count != read.composed.line_count ||
        plan->text_lines > plan->line_count || (plan->line_count && !plan->position_at) ||
        (plan->region_count && !plan->regions) || (plan->area_count && !plan->areas))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_flow_result *r = NULL;
    TRY(litryn_allocate(allocator, sizeof(*r), _Alignof(litryn_publishing_flow_result),
                        (void **)&r));
    *r = (litryn_publishing_flow_result){.allocator = allocator,
                                         .view = {.publishing = q->publishing,
                                                  .geometry = q->geometry,
                                                  .story = q->story,
                                                  .line_count = plan->line_count,
                                                  .followed = q->previous != NULL,
                                                  .realigned = plan->edge_at != NULL,
                                                  .barred = SIZE_MAX,
                                                  .lanes = plan->lanes},
                                         .position_at = plan->position_at,
                                         .user = plan->user};
    flow_input in = {.model = &model, .plan = plan, .was = q->previous};
    const litryn_result status = make(r, &in, q->changed);
    litryn_edit_list_destroy(&in.runs);
    litryn_vector_destroy(&in.blocks);
    if (status != LITRYN_OK)
    {
        litryn_publishing_flow_destroy(r);
        return status;
    }
    *out = r;
    return LITRYN_OK;
}

void litryn_publishing_flow_destroy(litryn_publishing_flow_result *r)
{
    if (r)
    {
        litryn_vector_destroy(&r->columns);
        litryn_vector_destroy(&r->chords);
        litryn_vector_destroy(&r->moves);
        litryn_edit_list_destroy(&r->changes);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publishing_flow_result));
    }
}

bool litryn_publishing_flow_equal(const litryn_publishing_flow_result *a,
                                  const litryn_publishing_flow_result *b)
{
    const litryn_publishing_flow_view *x = &a->view;
    const litryn_publishing_flow_view *y = &b->view;
    if (x->story != y->story || x->line_count != y->line_count ||
        x->placed_lines != y->placed_lines || x->overset != y->overset || x->grown != y->grown ||
        x->lanes != y->lanes || x->realigned != y->realigned || x->barred != y->barred ||
        a->thread != b->thread || a->columns.length != b->columns.length)
    {
        return false;
    }
    for (size_t k = 0; k < a->columns.length; ++k)
    {
        const litryn_publishing_flow_column *p = &columns_of(a)[k];
        const litryn_publishing_flow_column *q = &columns_of(b)[k];
        if (!same_place(a, p, b, q) || p->first_line != q->first_line ||
            p->line_count != q->line_count || p->reserve != q->reserve ||
            p->area_of != q->area_of || p->vertical_align != q->vertical_align)
        {
            return false;
        }
    }
    return true;
}

void litryn_publishing_flow_rebind(litryn_publishing_flow_result *r,
                                   const litryn_publishing *publishing, const void *user)
{
    if (r && publishing)
    {
        r->view.publishing = publishing;
    }
    if (r && user)
    {
        r->user = user;
    }
}

litryn_result litryn_publishing_flow_get(const litryn_publishing_flow_result *r,
                                         litryn_publishing_flow_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->view;
    return LITRYN_OK;
}

litryn_result litryn_publishing_flow_read(const litryn_publishing_flow_result *r,
                                          litryn_publishing_flow_lines *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_publishing_flow_lines){.flow = r};
    return litryn_line_geometry_read(r->view.geometry, &out->read);
}

size_t litryn_publishing_flow_column_of(const litryn_publishing_flow_result *r, size_t i)
{
    const size_t column = r->position_at(r->user, i).column;
    return column < r->columns.length ? column : SIZE_MAX;
}

litryn_result litryn_publishing_flow_line_at(litryn_publishing_flow_lines *lines, size_t i,
                                             litryn_publishing_flow_line *out)
{
    const litryn_publishing_flow_result *r = lines->flow;
    *out = (litryn_publishing_flow_line){.input_line = i, .column = SIZE_MAX};
    const litryn_publishing_flow_position at = r->position_at(r->user, i);
    if (at.column >= r->columns.length)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_flow_column *c = &columns_of(r)[at.column];
    litryn_line_geometry_line input;
    TRY(litryn_line_geometry_line_at(&lines->read, i, &input));
    /* From its column's top, on the page, moved as the line it marks is, or as it is itself. */
    const litryn_layout_unit top =
        c->box.top + (c->move_count ? moved_down(r, c, i + at.marks - c->first_line) : 0);
    out->column = at.column;
    out->block_start = sum(top, at.block_start);
    litryn_layout_unit foot = sum(out->block_start, input.above_baseline + input.below_baseline);
    if (at.marks)
    {
        litryn_line_geometry_line marked;
        TRY(litryn_line_geometry_line_at(&lines->read, i + at.marks, &marked));
        foot = sum(out->block_start, marked.above_baseline + marked.below_baseline);
        out->block_start = sum(out->block_start, marked.above_baseline - input.above_baseline);
    }
    out->baseline = sum(out->block_start, input.above_baseline);
    out->block_end = sum(out->block_start, input.above_baseline + input.below_baseline);
    const bool stretch = at.left != at.right;
    out->left = stretch ? c->box.left + at.left : c->box.left;
    out->right = stretch ? c->box.left + at.right : c->box.right;
    out->top = at.lane ? top + at.top : c->box.top;
    out->bottom = at.lane ? top + at.bottom : c->box.bottom;
    out->bottom = foot > out->bottom ? foot : out->bottom;
    out->lane = at.lane;
    return LITRYN_OK;
}
