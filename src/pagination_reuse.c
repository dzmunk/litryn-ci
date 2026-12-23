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

/* Whether two flows' columns [from, count) are the same before placement: boxes, regions, areas,
 * the shaped frames' outlines, the wraps reaching them and the paths, and what placement reads of
 * their frames; all but the last one's reserve with `part`, which lines are placed in only so far
 * as both have room. */
static bool same_columns(const litryn_publishing_flow_result *a,
                         const litryn_publishing_flow_result *b, size_t from, size_t count,
                         bool part)
{
    if (count > a->columns.length || count > b->columns.length ||
        a->rings.length != b->rings.length || a->chords.length != b->chords.length ||
        a->wrap_outlines.length != b->wrap_outlines.length ||
        a->column_frames.length != a->columns.length ||
        b->column_frames.length != b->columns.length)
    {
        return false;
    }
    const litryn_publishing_flow_column *x = a->columns.data;
    const litryn_publishing_flow_column *y = b->columns.data;
    const column_frame *fx = a->column_frames.data;
    const column_frame *fy = b->column_frames.data;
    for (size_t k = from; k < count; ++k)
    {
        const litryn_publishing_path *px = &x[k].path;
        const litryn_publishing_path *py = &y[k].path;
        if (!same_box(&x[k].box, &y[k].box) || !same_region(&x[k].region, &y[k].region) ||
            (x[k].reserve != y[k].reserve && !(part && k + 1 == count)) ||
            x[k].area_of != y[k].area_of || x[k].outline_first != y[k].outline_first ||
            x[k].outline_count != y[k].outline_count || x[k].outline_inset != y[k].outline_inset ||
            x[k].wrap_first != y[k].wrap_first || x[k].wrap_count != y[k].wrap_count ||
            x[k].chord_first != y[k].chord_first || x[k].chord_count != y[k].chord_count ||
            px->start != py->start || px->end != py->end || px->length != py->length ||
            px->reversed != py->reversed || px->align != py->align || px->effect != py->effect ||
            px->centre[0] != py->centre[0] || px->centre[1] != py->centre[1] ||
            fx[k].first_baseline != fy[k].first_baseline || fx[k].columns != fy[k].columns ||
            fx[k].along != fy[k].along || fx[k].first_length != fy[k].first_length)
        {
            return false;
        }
    }
    const litryn_path_segment *sx = a->rings.data;
    const litryn_path_segment *sy = b->rings.data;
    for (size_t k = 0; k < a->rings.length; ++k)
    {
        if (sx[k].verb != sy[k].verb)
        {
            return false;
        }
        for (size_t d = 0; d < 3; ++d)
        {
            if (sx[k].x[d] != sy[k].x[d] || sx[k].y[d] != sy[k].y[d])
            {
                return false;
            }
        }
    }
    const litryn_path_chord *cx = a->chords.data;
    const litryn_path_chord *cy = b->chords.data;
    for (size_t k = 0; k < a->chords.length; ++k)
    {
        if (cx[k].x0 != cy[k].x0 || cx[k].y0 != cy[k].y0 || cx[k].x1 != cy[k].x1 ||
            cx[k].y1 != cy[k].y1 || cx[k].start != cy[k].start || cx[k].length != cy[k].length)
        {
            return false;
        }
    }
    const litryn_publishing_wrap_outline *wx = a->wrap_outlines.data;
    const litryn_publishing_wrap_outline *wy = b->wrap_outlines.data;
    for (size_t k = 0; k < a->wrap_outlines.length; ++k)
    {
        if (wx[k].first != wy[k].first || wx[k].count != wy[k].count || wx[k].keep != wy[k].keep ||
            wx[k].gap[0] != wy[k].gap[0] || wx[k].gap[1] != wy[k].gap[1] ||
            wx[k].gap[2] != wy[k].gap[2] || wx[k].gap[3] != wy[k].gap[3])
        {
            return false;
        }
    }
    return true;
}

/* A flow's columns in the thread, its note areas after them. */
static size_t thread_columns(const litryn_publishing_flow_result *r)
{
    return r->columns.length - r->inputs.area_count;
}

/* Placement advances through the thread from a column to the next, so what stands before a cursor
 * in it has read at most that column's and earlier ones'. The virtual suffix comes after them all.
 * A column's footnote area is in its reserve. */
bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t, size_t from,
                          const litryn_publishing_flow_carry *start)
{
    const litryn_publishing_flow_result *w = t->was;
    const placement_inputs *a = &r->inputs;
    const placement_inputs *b = &w->inputs;
    if (!w->follows || from > a->notes_from || from > b->notes_from ||
        a->g.increment != b->g.increment || a->g.start != b->g.start ||
        a->g.tolerance != b->g.tolerance || a->opens_page != b->opens_page || a->grid != b->grid ||
        a->wraps_ignored != b->wraps_ignored ||
        r->view.balance.first_column != w->view.balance.first_column ||
        r->view.balance.column_count != w->view.balance.column_count ||
        r->view.balance.extent != w->view.balance.extent)
    {
        return false;
    }
    const size_t thread = t->columns;
    if (start->column < thread)
    {
        /* The notes of the paragraphs the edit moved away leave more of this column to the text,
         * those it brings less. */
        const litryn_publishing_flow_column *c =
            &((const litryn_publishing_flow_column *)r->columns.data)[start->column];
        return start->column < thread_columns(w) &&
               start->from <= c->box.bottom - c->box.top - c->reserve &&
               same_columns(r, w, 0, start->column + 1, true);
    }
    return start->column == r->columns.length && thread == thread_columns(w) &&
           same_columns(r, w, 0, thread, false);
}

/* The columns before the one the range starts in as they ended, and that one as the range finds
 * it. */
litryn_result litryn_flow_take_prefix(litryn_publishing_flow_result *r, const flow_take *t,
                                      const litryn_publishing_flow_carry *start, size_t lines,
                                      flow_cursor *here)
{
    const litryn_publishing_flow_result *w = t->was;
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    const bool suffix = start->column >= t->columns;
    if (r->line_count || lines > w->text_lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < (suffix ? t->columns : start->column); ++k)
    {
        cs[k].first_line = ws[k].first_line;
        cs[k].line_count = ws[k].line_count;
        cs[k].used = ws[k].used;
    }
    if (!suffix)
    {
        const litryn_publishing_flow_column *was = &ws[start->column];
        const size_t first = was->first_line < lines ? was->first_line : lines;
        if (lines - first > was->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        cs[start->column].first_line = first;
        cs[start->column].line_count = lines - first;
        cs[start->column].used = start->from;
    }
    /* The text leaves the thread for the suffix past the areas. */
    for (size_t k = t->columns; suffix && k < r->columns.length; ++k)
    {
        cs[k].first_line = w->text_placed;
    }
    *here = (flow_cursor){.column = start->column, .virtual_used = suffix ? start->from : 0};
    r->line_count = lines;
    r->view.placed_lines = lines < w->text_placed ? lines : w->text_placed;
    return LITRYN_OK;
}

/* The last flow's number of the text line that is `line` here, both texts ending alike. */
static size_t line_was(const flow_take *t, size_t line, size_t text)
{
    return text - line <= t->was->text_lines ? t->was->text_lines - (text - line) : SIZE_MAX;
}

bool litryn_flow_converged(const litryn_publishing_flow_result *r, const flow_take *t,
                           const litryn_publishing_flow_carry *start, const flow_cursor *here,
                           size_t text)
{
    const litryn_publishing_flow_result *w = t->was;
    const size_t was = line_was(t, r->line_count, text);
    if (here->column != start->column || was == SIZE_MAX || t->columns != thread_columns(w))
    {
        return false;
    }
    if (here->column >= t->columns)
    {
        return here->virtual_used == start->from && was >= w->text_placed;
    }
    /* A column holding lines is no column's top. */
    const litryn_publishing_flow_column *c =
        &((const litryn_publishing_flow_column *)r->columns.data)[here->column];
    const litryn_publishing_flow_column *ws =
        &((const litryn_publishing_flow_column *)w->columns.data)[here->column];
    return c->used == start->from && was >= ws->first_line &&
           was - ws->first_line <= ws->line_count &&
           (c->line_count == 0) == (was == ws->first_line) &&
           same_columns(r, w, here->column, t->columns, false);
}

/* The thread's columns from the cursor's on, their lines moved by the lines before them. */
litryn_result litryn_flow_take_suffix(litryn_publishing_flow_result *r, const flow_take *t,
                                      size_t text, flow_cursor *here)
{
    const litryn_publishing_flow_result *w = t->was;
    const size_t line = r->line_count;
    const size_t was = line_was(t, line, text);
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    for (size_t k = here->column; k < t->columns; ++k)
    {
        if (k > here->column)
        {
            if (ws[k].first_line < was)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            cs[k].first_line = ws[k].first_line - was + line;
            cs[k].line_count = 0;
        }
        const size_t held = k > here->column ? 0 : was - ws[k].first_line;
        cs[k].line_count += ws[k].line_count - held;
        cs[k].used = ws[k].used;
    }
    const size_t placed = was < w->text_placed ? w->text_placed - was : 0;
    for (size_t k = t->columns;
         here->column < t->columns && w->text_end.column >= t->columns && k < r->columns.length;
         ++k)
    {
        cs[k].first_line = line + placed;
    }
    r->view.placed_lines += placed;
    r->line_count = text;
    *here =
        w->text_end.column >= t->columns
            ? (flow_cursor){.column = r->columns.length, .virtual_used = w->text_end.virtual_used}
            : w->text_end;
    return LITRYN_OK;
}

bool litryn_flow_take_notes(litryn_publishing_flow_result *r, const flow_take *t, size_t lines)
{
    const litryn_publishing_flow_result *w = t->was;
    const placement_inputs *a = &r->inputs;
    const placement_inputs *b = &w->inputs;
    if (r->text_placed == r->text_lines)
    {
        if (t->end > a->notes_from || w->text_placed != w->text_lines ||
            a->paragraphs - a->notes_from != b->paragraphs - b->notes_from ||
            lines - r->text_lines != w->line_count - w->text_lines ||
            a->note_count != b->note_count || a->note_gap != b->note_gap ||
            r->columns.length != w->columns.length || t->columns != thread_columns(w) ||
            !same_columns(r, w, t->columns, r->columns.length, false))
        {
            return false;
        }
        litryn_publishing_flow_column *cs = r->columns.data;
        const litryn_publishing_flow_column *ws = w->columns.data;
        for (size_t k = t->columns; k < r->columns.length; ++k)
        {
            cs[k].first_line = ws[k].first_line - w->text_lines + r->text_lines;
            cs[k].line_count = ws[k].line_count;
            cs[k].used = ws[k].used;
        }
        r->view.placed_lines += w->view.placed_lines - w->text_placed;
    }
    r->line_count = lines;
    return true;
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
        a->columns.length != b->columns.length || !same_columns(a, b, 0, a->columns.length, false))
    {
        return false;
    }
    const litryn_publishing_flow_column *cx = a->columns.data;
    const litryn_publishing_flow_column *cy = b->columns.data;
    for (size_t k = 0; k < a->columns.length; ++k)
    {
        if (cx[k].first_line != cy[k].first_line || cx[k].line_count != cy[k].line_count ||
            cx[k].used != cy[k].used)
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
