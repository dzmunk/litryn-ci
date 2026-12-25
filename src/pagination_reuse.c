/* Frame flow placement reuse and comparison with independent whole placement. */
#include "pagination_internal.h"

static bool same_box(const litryn_publishing_column_box *a, const litryn_publishing_column_box *b)
{
    return a->frame == b->frame && a->page == b->page && a->column == b->column &&
           a->left == b->left && a->top == b->top && a->right == b->right &&
           a->bottom == b->bottom && a->side == b->side;
}

static bool same_region(const litryn_publishing_flow_region *a,
                        const litryn_publishing_flow_region *b)
{
    return a->frame == b->frame && a->first_column == b->first_column && a->columns == b->columns &&
           a->from_right == b->from_right && a->measure == b->measure && a->top == b->top &&
           a->extent == b->extent;
}

static bool same_segments(const litryn_path_segment *x, const litryn_path_segment *y, size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (x[k].verb != y[k].verb)
        {
            return false;
        }
        for (size_t d = 0; d < 3; ++d)
        {
            if (x[k].x[d] != y[k].x[d] || x[k].y[d] != y[k].y[d])
            {
                return false;
            }
        }
    }
    return true;
}

/* Whether column `x` of flow `a` and `y` of `b` are shaped alike: their frame's outline, the
 * outline wraps reaching them and their path, wherever each flow's lists hold them. */
static bool same_shape(const litryn_publishing_flow_result *a,
                       const litryn_publishing_flow_column *x,
                       const litryn_publishing_flow_result *b,
                       const litryn_publishing_flow_column *y)
{
    if (x->outline_count != y->outline_count || x->outline_inset != y->outline_inset ||
        x->wrap_count != y->wrap_count || x->chord_count != y->chord_count)
    {
        return false;
    }
    const litryn_path_segment *sx = a->rings.data;
    const litryn_path_segment *sy = b->rings.data;
    if (x->outline_count &&
        !same_segments(sx + x->outline_first, sy + y->outline_first, x->outline_count))
    {
        return false;
    }
    for (size_t k = 0; k < x->wrap_count; ++k)
    {
        const litryn_publishing_wrap_outline *wx =
            (const litryn_publishing_wrap_outline *)a->wrap_outlines.data + x->wrap_first + k;
        const litryn_publishing_wrap_outline *wy =
            (const litryn_publishing_wrap_outline *)b->wrap_outlines.data + y->wrap_first + k;
        if (wx->count != wy->count || wx->keep != wy->keep || wx->gap[0] != wy->gap[0] ||
            wx->gap[1] != wy->gap[1] || wx->gap[2] != wy->gap[2] || wx->gap[3] != wy->gap[3] ||
            (wx->count && !same_segments(sx + wx->first, sy + wy->first, wx->count)))
        {
            return false;
        }
    }
    for (size_t k = 0; k < x->chord_count; ++k)
    {
        const litryn_path_chord *cx =
            (const litryn_path_chord *)a->chords.data + x->chord_first + k;
        const litryn_path_chord *cy =
            (const litryn_path_chord *)b->chords.data + y->chord_first + k;
        if (cx->x0 != cy->x0 || cx->y0 != cy->y0 || cx->x1 != cy->x1 || cx->y1 != cy->y1 ||
            cx->start != cy->start || cx->length != cy->length)
        {
            return false;
        }
    }
    return true;
}

/* Whether column `i` of flow `a` and `k` of `b` are the same before placement: box, region, area,
 * shape (same_shape), and what placement reads of their frames. With `part`, only as far as text
 * goes that ends at `part` in them: their reserve may be another, both having the room, and their
 * shape too where the text ends at their top. */
static bool same_column(const litryn_publishing_flow_result *a, size_t i,
                        const litryn_publishing_flow_result *b, size_t k,
                        const litryn_publishing_flow_carry *part)
{
    const litryn_publishing_flow_column *x =
        (const litryn_publishing_flow_column *)a->columns.data + i;
    const litryn_publishing_flow_column *y =
        (const litryn_publishing_flow_column *)b->columns.data + k;
    const column_frame *fx = (const column_frame *)a->column_frames.data + i;
    const column_frame *fy = (const column_frame *)b->column_frames.data + k;
    const litryn_publishing_path *px = &x->path;
    const litryn_publishing_path *py = &y->path;
    return same_box(&x->box, &y->box) && same_region(&x->region, &y->region) &&
           (part || x->reserve == y->reserve) && x->area_of == y->area_of &&
           ((part && !part->from) || same_shape(a, x, b, y)) && px->start == py->start &&
           px->end == py->end && px->length == py->length && px->reversed == py->reversed &&
           px->align == py->align && px->effect == py->effect && px->centre[0] == py->centre[0] &&
           px->centre[1] == py->centre[1] && fx->first_baseline == fy->first_baseline &&
           fx->columns == fy->columns && fx->along == fy->along &&
           fx->first_length == fy->first_length;
}

/* A flow's columns in the thread, its note areas after them. */
static size_t thread_columns(const litryn_publishing_flow_result *r)
{
    return r->columns.length - r->inputs.area_count;
}

static bool same_block(const litryn_publishing_flow_block *a, const litryn_publishing_flow_block *b)
{
    return a->column == b->column && a->block.top == b->block.top &&
           a->block.bottom == b->block.bottom && a->block.left == b->block.left &&
           a->block.right == b->block.right && a->block.column == b->block.column;
}

/* The first of a flow's blocks from `at` on that column `k`'s text from `from` to `to` can meet,
 * NULL for none. A jump-column block leaves nothing of its column below it. */
static const litryn_publishing_flow_block *next_block(const litryn_vector *blocks, size_t *at,
                                                      size_t k, litryn_layout_unit from,
                                                      litryn_layout_unit to)
{
    const litryn_publishing_flow_block *all = blocks->data;
    for (; *at < blocks->length && all[*at].column == k; ++*at)
    {
        const litryn_publishing_wrap_block *b = &all[*at].block;
        if (to && b->top <= to && (b->column || b->bottom > from))
        {
            return &all[(*at)++];
        }
    }
    return NULL;
}

/* A flow's first block in column `k` or a later one. */
static size_t blocks_from(const litryn_vector *blocks, size_t k)
{
    size_t low = 0;
    size_t high = blocks->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (((const litryn_publishing_flow_block *)blocks->data)[middle].column < k)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* Whether the wraps' blocks that column `k`'s text from `from` to `to` can meet are those it met.
 */
static bool same_blocks(const litryn_publishing_flow_result *r,
                        const litryn_publishing_flow_result *w, size_t k, litryn_layout_unit from,
                        litryn_layout_unit to)
{
    size_t i = blocks_from(&r->blocks, k);
    size_t j = blocks_from(&w->blocks, k);
    for (;;)
    {
        const litryn_publishing_flow_block *x = next_block(&r->blocks, &i, k, from, to);
        const litryn_publishing_flow_block *y = next_block(&w->blocks, &j, k, from, to);
        if (!x || !y)
        {
            return x == y;
        }
        if (!same_block(x, y))
        {
            return false;
        }
    }
}

/* Whether the thread's column `k` is the last flow's for text that starts `from` below its top and
 * ends at `past` in it, or at its end (NULL). A column's footnote area is in its reserve. */
static bool column_stands(const litryn_publishing_flow_result *r, const flow_take *t, size_t k,
                          litryn_layout_unit from, const litryn_publishing_flow_carry *past)
{
    const litryn_publishing_flow_result *w = t->was;
    return k < t->thread && k < thread_columns(w) && same_column(r, k, w, k, past) &&
           (!past || past->from <= capacity(r, k)) &&
           same_blocks(r, w, k, from, past ? past->from : INT64_MAX);
}

/* The first of the thread's columns [start->column, end) that is not the last flow's to its end,
 * the first of them from `start` on; `end` when each is. */
static size_t alike_to(const litryn_publishing_flow_result *r, flow_take *t,
                       const litryn_publishing_flow_carry *start, size_t end)
{
    size_t k = start->column;
    if (k < end && !column_stands(r, t, k, start->from, NULL))
    {
        return k;
    }
    for (++k; k < end; ++k)
    {
        if (k >= t->alike[0] && k < t->alike[1])
        {
            k = t->alike[1] - 1;
            continue;
        }
        if (!column_stands(r, t, k, 0, NULL))
        {
            return k;
        }
        t->alike[0] = k == t->alike[1] ? t->alike[0] : k;
        t->alike[1] = k + 1;
    }
    return end;
}

bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t,
                          const litryn_block_layout_reader *blocks)
{
    const litryn_publishing_flow_result *w = t->was;
    const placement_inputs *a = &r->inputs;
    const placement_inputs *b = &w->inputs;
    const litryn_edit_index *paragraphs = &t->stretches->paragraphs;
    const litryn_edit_index *lines = &t->stretches->lines;
    return r->follows && w->follows && t->plan->carried_at && a->g.increment == b->g.increment &&
           a->g.start == b->g.start && a->g.tolerance == b->g.tolerance &&
           a->opens_page == b->opens_page && a->grid == b->grid &&
           a->wraps_ignored == b->wraps_ignored &&
           r->view.balance.first_column == w->view.balance.first_column &&
           r->view.balance.column_count == w->view.balance.column_count &&
           r->view.balance.extent == w->view.balance.extent && paragraphs->count == lines->count &&
           a->paragraphs - b->paragraphs ==
               litryn_edit_index_moved(paragraphs, paragraphs->count) &&
           blocks->line_count - w->line_count == litryn_edit_index_moved(lines, lines->count);
}

/* The last flow's lines set in a stretch of the columns [from, to), but those of the first before
 * its line `held` and those of the last from its line `end` on, taken for this flow's columns: the
 * first one's lines number `shift` more here. */
static litryn_result take_beside(litryn_publishing_flow_result *r,
                                 const litryn_publishing_flow_result *w, size_t from, size_t to,
                                 size_t held, size_t shift, size_t end)
{
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    const line_stretch *all = w->beside.data;
    if (!w->beside.length)
    {
        return LITRYN_OK;
    }
    for (size_t k = from; k < to; ++k)
    {
        size_t first = ws[k].beside_first;
        size_t past = first + ws[k].beside_count;
        while (k == from && first < past && all[first].line < held)
        {
            ++first;
        }
        while (k + 1 == to && first < past && all[past - 1].line >= end)
        {
            --past;
        }
        if (first == past)
        {
            continue;
        }
        const size_t at = r->beside.length;
        TRY(litryn_vector_append(&r->beside, &all[first], past - first));
        for (size_t i = at; k == from && i < r->beside.length; ++i)
        {
            line_stretch *line = (line_stretch *)r->beside.data + i;
            line->line = line->line - held + shift;
        }
        cs[k].beside_first = cs[k].beside_count ? cs[k].beside_first : at;
        cs[k].beside_count += past - first;
        r->view.lanes = true;
    }
    return LITRYN_OK;
}

/* The next `lines` lines are the last flow's from its line `was` on, where it placed them. */
static litryn_result lines_stand(litryn_publishing_flow_result *r, size_t was, size_t lines)
{
    if (!lines)
    {
        return LITRYN_OK;
    }
    if (was < r->told[0] || r->line_count < r->told[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_edit_range run = {
        .start = r->told[0], .end = was, .length = r->line_count - r->told[1]};
    TRY(run.end > run.start || run.length ? litryn_vector_append(&r->line_list.ranges, &run, 1)
                                          : LITRYN_OK);
    r->told[0] = was + lines;
    r->told[1] = r->line_count + lines;
    return LITRYN_OK;
}

litryn_result litryn_flow_changes_settle(litryn_publishing_flow_result *r,
                                         const litryn_publishing_flow_result *was)
{
    const size_t before = was ? was->line_count : 0;
    if (before < r->told[0] || r->line_count < r->told[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_edit_range run = {
        .start = r->told[0], .end = before, .length = r->line_count - r->told[1]};
    TRY(run.end > run.start || run.length ? litryn_vector_append(&r->line_list.ranges, &run, 1)
                                          : LITRYN_OK);
    return litryn_edit_list_settle(&r->line_list, before, r->line_count, &r->view.line_changes);
}

/* A part of the text as the last flow placed it: where composition starts it and where it leaves
 * the text after it, and its lines, as that flow numbers them. */
typedef struct taken_part
{
    litryn_publishing_flow_carry start, past;
    size_t first, end;
    bool suffix; /* It ends in the virtual suffix. */
} taken_part;

/* Whether the last flow placed the part's first line where placing stands. Placement goes through
 * the thread from a column to the next, so all before a place in it is in that column and earlier
 * ones; the virtual suffix comes after them all. A column holding lines is no column's top. */
static bool part_starts(const litryn_publishing_flow_result *r, const flow_take *t,
                        const flow_cursor *here, const taken_part *p)
{
    const litryn_publishing_flow_result *w = t->was;
    const size_t k = p->start.column;
    if (k != here->column)
    {
        return false;
    }
    if (k >= t->thread)
    {
        return k == r->columns.length && here->virtual_used == p->start.from &&
               p->first >= w->text_placed;
    }
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[k];
    const litryn_publishing_flow_column *ws =
        &((const litryn_publishing_flow_column *)w->columns.data)[k];
    return k < thread_columns(w) && c->used == p->start.from && p->first >= ws->first_line &&
           p->first - ws->first_line <= ws->line_count &&
           (c->line_count == 0) == (p->first == ws->first_line);
}

/* The part ends before paragraph `to`, or at the text's end with `last`, as the last flow's text
 * ended there: whether that flow had it end so. */
static bool part_ends(const litryn_publishing_flow_result *r, const flow_take *t,
                      litryn_block_layout_reader *blocks, size_t to, bool last, taken_part *p)
{
    const litryn_publishing_flow_result *w = t->was;
    const litryn_publishing_flow_column *ws = w->columns.data;
    p->end = lines_to(blocks, to) - litryn_edit_index_moved(&t->stretches->lines, t->stretch);
    if (last)
    {
        const flow_cursor *e = &w->text_end;
        const bool suffix = e->column >= thread_columns(w);
        p->past =
            (litryn_publishing_flow_carry){.end = to,
                                           .column = suffix ? r->columns.length : e->column,
                                           .from = suffix ? e->virtual_used : ws[e->column].used};
        if (to - litryn_edit_index_moved(&t->stretches->paragraphs, t->stretch) !=
                w->inputs.notes_from ||
            p->end != w->text_lines)
        {
            return false;
        }
    }
    else
    {
        p->past = t->plan->carried_at(t->plan->position_user, to, to);
    }
    p->suffix = p->past.column == r->columns.length;
    if (p->suffix)
    {
        return p->end >= w->text_placed && p->end <= w->text_lines;
    }
    return p->past.column >= p->start.column && p->past.column < t->thread &&
           p->past.column < thread_columns(w) && p->end >= p->first &&
           p->end >= ws[p->past.column].first_line &&
           p->end - ws[p->past.column].first_line <= ws[p->past.column].line_count;
}

/* The last of the paragraphs [first, end) that composition starts in column `column` or an earlier
 * one, as `first` does, with the markers that stand with it. */
static size_t started_in(const flow_take *t, size_t first, size_t end, size_t column)
{
    const litryn_publishing_flow_plan *plan = t->plan;
    size_t low = first;
    size_t high = end;
    while (high - low > 1)
    {
        const size_t middle = low + (high - low) / 2;
        if (plan->carried_at(plan->position_user, middle, middle).column <= column)
        {
            low = middle;
        }
        else
        {
            high = middle;
        }
    }
    while (low > first && plan_hanging(plan, low - 1))
    {
        --low;
    }
    return low;
}

/* Whether the part, which ends before paragraph `*to`, stands with its columns; else, with `*to`
 * the last paragraph up to which they do, the part up to it. A column that is other than it was, by
 * its area as when a note in it grew a line, parts text that stands on both sides of it. */
static bool part_stands(const litryn_publishing_flow_result *r, flow_take *t,
                        litryn_block_layout_reader *blocks, bool last, taken_part *p, size_t *to)
{
    const litryn_publishing_flow_carry *start = &p->start;
    if (start->column >= t->thread)
    {
        return p->suffix; /* It holds no column. */
    }
    /* The text's end leaves its column whole to the last flow: what is used of it is that flow's.
     */
    const size_t whole = p->suffix ? t->thread : p->past.column + last;
    size_t other = alike_to(r, t, start, whole);
    if (other == whole)
    {
        if (p->suffix ? t->thread == thread_columns(t->was)
                      : last || column_stands(r, t, other, other == start->column ? start->from : 0,
                                              &p->past))
        {
            return true;
        }
        if (p->suffix)
        {
            return false;
        }
    }
    const size_t from = start->end;
    const size_t end = *to;
    *to = started_in(t, from, end, other);
    if (*to > from && part_ends(r, t, blocks, *to, false, p) &&
        (p->past.column < other ||
         column_stands(r, t, other, other == start->column ? start->from : 0, &p->past)))
    {
        return true;
    }
    if (other == start->column)
    {
        return false;
    }
    *to = started_in(t, from, end, other - 1);
    return *to > from && part_ends(r, t, blocks, *to, false, p);
}

/* The part's lines as the last flow placed them: in the thread its first column's go on below what
 * it holds, the others are the last flow's, and its last holds them down to where it ends. */
static litryn_result take_part(litryn_publishing_flow_result *r, const flow_take *t,
                               const taken_part *p, flow_cursor *here)
{
    const litryn_publishing_flow_result *w = t->was;
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    const size_t line = r->line_count;
    const size_t from = p->start.column;
    if (from < t->thread)
    {
        const size_t to = p->suffix ? t->thread : p->past.column + 1;
        TRY(take_beside(r, w, from, to, p->first - ws[from].first_line, cs[from].line_count,
                        p->suffix ? SIZE_MAX : p->end - ws[to - 1].first_line));
        for (size_t k = from; k < to; ++k)
        {
            const size_t past = ws[k].first_line + ws[k].line_count;
            const size_t first = k == from ? p->first : ws[k].first_line;
            const size_t end = past < p->end ? past : p->end;
            if (first < p->first || end < first)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (k > from)
            {
                cs[k].first_line = first - p->first + line;
                cs[k].line_count = 0;
            }
            cs[k].line_count += end - first;
            cs[k].used = ws[k].used;
        }
        if (!p->suffix)
        {
            cs[to - 1].used = p->past.from;
        }
        /* The text leaves the thread for the suffix past the areas. */
        for (size_t k = t->thread; p->suffix && k < r->columns.length; ++k)
        {
            cs[k].first_line = w->text_placed - p->first + line;
        }
    }
    const size_t placed = p->end < w->text_placed ? p->end : w->text_placed;
    r->view.placed_lines += placed > p->first ? placed - p->first : 0;
    TRY(lines_stand(r, p->first, p->end - p->first));
    r->line_count += p->end - p->first;
    *here = (flow_cursor){.column = p->past.column, .virtual_used = p->suffix ? p->past.from : 0};
    return LITRYN_OK;
}

litryn_result litryn_flow_take_text(litryn_publishing_flow_result *r, flow_take *t,
                                    litryn_block_layout_reader *blocks, size_t pi,
                                    flow_cursor *here, size_t *end, size_t *limit)
{
    const litryn_publishing_flow_plan *plan = t->plan;
    const litryn_edit_index *runs = &t->stretches->paragraphs;
    const size_t notes_from = r->inputs.notes_from;
    *end = pi;
    size_t next = blocks->paragraph_count;
    for (; t->stretch < runs->count; ++t->stretch)
    {
        next = runs->range[t->stretch].start + runs->moved[t->stretch];
        const size_t past = next + runs->range[t->stretch].length;
        if (pi < next)
        {
            break;
        }
        if (pi < past)
        {
            *limit = past < notes_from ? past : notes_from;
            return LITRYN_OK;
        }
        next = blocks->paragraph_count;
    }
    /* The markers before a stretch stand with its first line. */
    const bool last = next >= notes_from;
    size_t to = last ? notes_from : next;
    while (!last && to > pi && plan_hanging(plan, to - 1))
    {
        --to;
    }
    *limit = to;
    if (to <= pi)
    {
        return LITRYN_OK;
    }
    taken_part p = {.start = plan->carried_at(plan->position_user, pi, pi),
                    .first =
                        r->line_count - litryn_edit_index_moved(&t->stretches->lines, t->stretch)};
    p.start.end = pi;
    if (part_starts(r, t, here, &p) && part_ends(r, t, blocks, to, last, &p) &&
        part_stands(r, t, blocks, last, &p, &to))
    {
        TRY(take_part(r, t, &p, here));
        *end = to;
    }
    return LITRYN_OK;
}

void litryn_flow_columns_changed(litryn_publishing_flow_result *r, size_t from, size_t end)
{
    unsigned char *changed = r->changed.data;
    for (size_t k = from; k < end && k < r->changed.length; ++k)
    {
        changed[k] = 1;
    }
}

void litryn_flow_room_changed(litryn_publishing_flow_result *r, const flow_take *t, size_t end)
{
    const litryn_publishing_flow_result *w = t->was;
    for (size_t k = end + (end < t->thread); k < t->thread; ++k)
    {
        /* Where the last flow's text went on, it left less. */
        if (k <= w->text_end.column || k >= thread_columns(w) || !same_column(r, k, w, k, NULL))
        {
            litryn_flow_columns_changed(r, k, k + 1);
        }
    }
}

bool litryn_flow_can_take_notes(const litryn_publishing_flow_result *r, const flow_take *t)
{
    const litryn_publishing_flow_result *w = t->was;
    return r->text_placed == r->text_lines && w->text_placed == w->text_lines &&
           r->inputs.note_gap == w->inputs.note_gap;
}

/* The thread's column of the area before column `column`'s, zero for the first. */
static size_t area_before(const litryn_publishing_flow_result *r, const flow_take *t, size_t column)
{
    return column > t->thread
               ? ((const litryn_publishing_flow_column *)r->columns.data)[column - 1].area_of - 1
               : 0;
}

/* The last flow's areas at the foot of the columns before `column` are gone: a line it held may
 * have room there, or in the area before. */
static void areas_gone(litryn_publishing_flow_result *r, flow_take *t, size_t before, size_t column)
{
    const litryn_publishing_flow_column *ws = t->was->columns.data;
    for (; t->area < t->was->columns.length && ws[t->area].area_of <= column; ++t->area)
    {
        litryn_flow_columns_changed(r, before, ws[t->area].area_of);
    }
}

/* An area that is other, or holds other lines, tells what its column's notes and the lines left
 * out of the area before it are: its lines are those that one left. */
bool litryn_flow_area_stands(litryn_publishing_flow_result *r, flow_take *t, size_t column,
                             const litryn_publishing_flow_area *area)
{
    const litryn_publishing_flow_result *w = t->was;
    const litryn_publishing_flow_column *ws = w->columns.data;
    const litryn_edit_index *lines = &t->stretches->lines;
    const size_t before = area_before(r, t, column);
    areas_gone(r, t, before, area->column);
    const bool had = t->area < w->columns.length && ws[t->area].area_of == area->column + 1;
    const size_t j = t->area;
    t->area += had;
    if (had && area->line_count && ws[j].line_count == area->line_count &&
        same_column(r, column, w, j, NULL) &&
        !litryn_edit_index_meets(lines, area->first_line, area->first_line + area->line_count) &&
        litryn_edit_index_last(lines, area->first_line, NULL) == ws[j].first_line)
    {
        return true;
    }
    litryn_flow_columns_changed(r, before, area->column + 1);
    return false;
}

litryn_result litryn_flow_take_area(litryn_publishing_flow_result *r, const flow_take *t,
                                    size_t column)
{
    const litryn_publishing_flow_column *was =
        &((const litryn_publishing_flow_column *)t->was->columns.data)[t->area - 1];
    litryn_publishing_flow_column *c = &((litryn_publishing_flow_column *)r->columns.data)[column];
    c->first_line = r->line_count;
    c->line_count = was->line_count;
    c->used = was->used;
    TRY(lines_stand(r, was->first_line, was->line_count));
    r->line_count += was->line_count;
    r->view.placed_lines += was->line_count;
    return LITRYN_OK;
}

litryn_result litryn_flow_take_rest(litryn_publishing_flow_result *r, flow_take *t, size_t lines,
                                    bool *taken)
{
    const litryn_publishing_flow_result *w = t->was;
    const litryn_edit_index *changed = &t->stretches->lines;
    const size_t at = r->line_count;
    const size_t was = w->view.placed_lines;
    const size_t before = area_before(r, t, r->columns.length);
    areas_gone(r, t, before, SIZE_MAX);
    *taken = at == lines ||
             (lines - at == w->line_count - was && !litryn_edit_index_meets(changed, at, lines) &&
              litryn_edit_index_last(changed, at, NULL) == was);
    if (!*taken)
    {
        litryn_flow_columns_changed(r, before, t->thread);
        return LITRYN_OK;
    }
    TRY(lines_stand(r, was, lines - at));
    r->line_count = lines;
    return LITRYN_OK;
}

static bool same_line(const litryn_publishing_flow_line *a, const litryn_publishing_flow_line *b)
{
    return a->input_line == b->input_line && a->column == b->column &&
           a->block_start == b->block_start && a->baseline == b->baseline &&
           a->block_end == b->block_end && a->required_measure == b->required_measure &&
           a->left == b->left && a->top == b->top && a->right == b->right &&
           a->bottom == b->bottom && a->lane == b->lane && a->wrapped == b->wrapped;
}

bool litryn_publishing_flow_equal(const litryn_publishing_flow_result *a,
                                  const litryn_publishing_flow_result *b)
{
    const litryn_publishing_flow_view *x = &a->view;
    const litryn_publishing_flow_view *y = &b->view;
    if (x->story != y->story || x->line_count != y->line_count ||
        x->placed_lines != y->placed_lines || x->first_width_mismatch != y->first_width_mismatch ||
        x->mismatch_column != y->mismatch_column || x->overset != y->overset ||
        x->grown != y->grown || x->lanes != y->lanes || x->realigned != y->realigned ||
        a->text_end.column != b->text_end.column ||
        a->text_end.virtual_used != b->text_end.virtual_used || a->text_lines != b->text_lines ||
        a->text_placed != b->text_placed || a->narrowest != b->narrowest ||
        a->columns.length != b->columns.length)
    {
        return false;
    }
    const litryn_publishing_flow_column *cx = a->columns.data;
    const litryn_publishing_flow_column *cy = b->columns.data;
    for (size_t k = 0; k < a->columns.length; ++k)
    {
        if (!same_column(a, k, b, k, NULL) || cx[k].first_line != cy[k].first_line ||
            cx[k].line_count != cy[k].line_count || cx[k].used != cy[k].used)
        {
            return false;
        }
    }
    litryn_publishing_flow_lines lx;
    litryn_publishing_flow_lines ly;
    if (litryn_publishing_flow_read(a, &lx) != LITRYN_OK ||
        litryn_publishing_flow_read(b, &ly) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < x->line_count; ++i)
    {
        const litryn_publishing_flow_line p = litryn_publishing_flow_line_at(&lx, i);
        const litryn_publishing_flow_line q = litryn_publishing_flow_line_at(&ly, i);
        if (!same_line(&p, &q))
        {
            return false;
        }
    }
    return true;
}
