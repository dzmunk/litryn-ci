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

/* Whether two flows' first count columns are the same before placement: boxes, regions, areas, the
 * shaped frames' outlines, the wraps reaching them and the paths, and what placement reads of their
 * frames. */
static bool same_columns(const litryn_publishing_flow_result *a,
                         const litryn_publishing_flow_result *b, size_t count)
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
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_publishing_path *px = &x[k].path;
        const litryn_publishing_path *py = &y[k].path;
        if (!same_box(&x[k].box, &y[k].box) || !same_region(&x[k].region, &y[k].region) ||
            x[k].reserve != y[k].reserve || x[k].area_of != y[k].area_of ||
            x[k].outline_first != y[k].outline_first || x[k].outline_count != y[k].outline_count ||
            x[k].outline_inset != y[k].outline_inset || x[k].wrap_first != y[k].wrap_first ||
            x[k].wrap_count != y[k].wrap_count || x[k].chord_first != y[k].chord_first ||
            x[k].chord_count != y[k].chord_count || px->start != py->start || px->end != py->end ||
            px->length != py->length || px->reversed != py->reversed || px->align != py->align ||
            px->effect != py->effect || px->centre[0] != py->centre[0] ||
            px->centre[1] != py->centre[1] || fx[k].first_baseline != fy[k].first_baseline ||
            fx[k].columns != fy[k].columns || fx[k].along != fy[k].along ||
            fx[k].first_length != fy[k].first_length)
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

/* Whether this flow, its columns made and its placement's inputs read (r->inputs), may take from
 * the last one: the plan's values and the columns are its, the range lies within both flows'
 * paragraphs, the note bodies start at the same paragraph moved, no pass moved its lines after it
 * placed them, and it carried nothing open into the range. */
bool litryn_flow_can_take(const litryn_publishing_flow_result *r, const flow_take *t)
{
    const litryn_publishing_flow_result *w = t->was;
    const placement_inputs *a = &r->inputs;
    const placement_inputs *b = &w->inputs;
    const size_t now = a->paragraphs;
    if (t->changed > now || t->count > now - t->changed || t->changed > b->paragraphs ||
        t->count_was > b->paragraphs - t->changed ||
        b->paragraphs - t->changed - t->count_was != now - t->changed - t->count ||
        w->cursors.length != b->paragraphs || t->changed >= b->paragraphs || w->view.realigned ||
        a->g.increment != b->g.increment || a->g.start != b->g.start ||
        a->g.tolerance != b->g.tolerance || a->opens_page != b->opens_page || a->grid != b->grid ||
        a->wraps_ignored != b->wraps_ignored || a->note_gap != b->note_gap ||
        a->area_count != b->area_count || a->note_count != b->note_count ||
        r->view.balance.first_column != w->view.balance.first_column ||
        r->view.balance.column_count != w->view.balance.column_count ||
        r->view.balance.extent != w->view.balance.extent)
    {
        return false;
    }
    /* The bodies' first paragraph, moved as the range moves what follows it. */
    const bool notes = b->notes_from < t->changed
                           ? a->notes_from == b->notes_from
                           : b->notes_from >= t->changed + t->count_was &&
                                 a->notes_from == b->notes_from - t->count_was + t->count;
    const flow_cursor *at = (const flow_cursor *)w->cursors.data + t->changed;
    if (!notes || at->open || r->narrowest != w->narrowest)
    {
        return false;
    }
    const size_t count = r->columns.length;
    if (count == w->columns.length)
    {
        return same_columns(r, w, count);
    }
    /* Placement advances monotonically through the thread until the note areas.
     * With no areas, a cursor still in a column in both flows has read at most
     * that column and its predecessors. The virtual suffix has no such proof.
     * A change in the thread rules out taking any suffix (converged). */
    return !a->area_count && !a->note_count && at->column < count &&
           at->column < w->columns.length && same_columns(r, w, at->column + 1);
}

/* The last placement of the paragraphs before the range: their lines, their cursors, the columns
 * before the one the range starts in as they ended, and that one as the range found it. */
litryn_result litryn_flow_take_prefix(litryn_publishing_flow_result *r, const flow_take *t)
{
    const litryn_publishing_flow_result *w = t->was;
    const flow_cursor *at = (const flow_cursor *)w->cursors.data + t->changed;
    if (at->line > w->lines.length || at->column > r->columns.length || r->lines.length ||
        r->cursors.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(&r->cursors, w->cursors.data, t->changed));
    TRY(litryn_vector_append(&r->lines, w->lines.data, at->line));
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    for (size_t k = 0; k < at->column; ++k)
    {
        cs[k].first_line = ws[k].first_line;
        cs[k].line_count = ws[k].line_count;
        cs[k].used = ws[k].used;
    }
    if (at->column < r->columns.length)
    {
        cs[at->column].first_line = at->column_first;
        cs[at->column].line_count = at->column_lines;
        cs[at->column].used = at->used;
    }
    r->view.placed_lines = at->placed;
    return LITRYN_OK;
}

/* Whether placing carries into paragraph `pi`, after the range, what the last placement carried
 * into the paragraph it was: then it places it and every later one as that one did. */
bool litryn_flow_converged(const litryn_publishing_flow_result *r, const flow_take *t, size_t pi,
                           const flow_cursor *here)
{
    const flow_cursor *was =
        (const flow_cursor *)t->was->cursors.data + (pi - t->count + t->count_was);
    return r->columns.length == t->was->columns.length && !here->open && !was->open &&
           here->column == was->column && here->text_columns == was->text_columns &&
           here->virtual_used == was->virtual_used &&
           (here->column == r->columns.length ||
            (here->used == was->used && !here->column_lines == !was->column_lines));
}

/* The rest of the last placement from paragraph `pi` on, whose cursor `here` has just been
 * appended: its lines, cursors and columns, each line moved by the lines before it. */
litryn_result litryn_flow_take_suffix(litryn_publishing_flow_result *r, const flow_take *t,
                                      size_t pi, const flow_cursor *here)
{
    const litryn_publishing_flow_result *w = t->was;
    const size_t j = pi - t->count + t->count_was;
    const flow_cursor *cursors = w->cursors.data;
    const flow_cursor *was = &cursors[j];
    if (was->line > w->lines.length || was->placed > w->view.placed_lines ||
        here->line != r->lines.length || r->cursors.length != pi + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve(&r->cursors, r->cursors.length + (w->cursors.length - j - 1)));
    const size_t from = r->lines.length;
    TRY(litryn_vector_append(&r->lines,
                             (const litryn_publishing_flow_line *)w->lines.data + was->line,
                             w->lines.length - was->line));
    for (size_t k = j + 1; k < w->cursors.length; ++k)
    {
        flow_cursor c = cursors[k];
        c.line = c.line - was->line + here->line;
        c.placed = c.placed - was->placed + here->placed;
        if (c.column == was->column)
        {
            c.column_first = here->column_first;
            c.column_lines = c.column_lines - was->column_lines + here->column_lines;
        }
        else if (c.column < w->columns.length)
        {
            c.column_first = c.column_first - was->line + here->line;
        }
        (void)litryn_vector_append(&r->cursors, &c, 1); /* Reserved above. */
    }
    litryn_publishing_flow_line *lines = r->lines.data;
    for (size_t i = from; here->line != was->line && i < r->lines.length; ++i)
    {
        lines[i].input_line = lines[i].input_line - was->line + here->line;
    }
    litryn_publishing_flow_column *cs = r->columns.data;
    const litryn_publishing_flow_column *ws = w->columns.data;
    for (size_t k = here->column; k < r->columns.length; ++k)
    {
        if (k == here->column)
        {
            cs[k].line_count = ws[k].line_count - was->column_lines + here->column_lines;
        }
        else
        {
            /* Entered after the paragraph, or by no line: where the last placement's lines moved
             * stand; else as this placement left it. */
            cs[k].first_line = ws[k].first_line >= was->line
                                   ? ws[k].first_line - was->line + here->line
                                   : cs[k].first_line;
            cs[k].line_count = ws[k].line_count;
        }
        cs[k].used = ws[k].used;
    }
    r->view.placed_lines = here->placed + (w->view.placed_lines - was->placed);
    r->text_columns = w->text_columns;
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

static bool same_cursor(const flow_cursor *a, const flow_cursor *b)
{
    return a->column == b->column && a->line == b->line && a->placed == b->placed &&
           a->column_first == b->column_first && a->column_lines == b->column_lines &&
           a->text_columns == b->text_columns && a->used == b->used &&
           a->virtual_used == b->virtual_used && a->open == b->open;
}

bool litryn_publishing_flow_equal(const litryn_publishing_flow_result *a,
                                  const litryn_publishing_flow_result *b)
{
    const litryn_publishing_flow_view *x = &a->view;
    const litryn_publishing_flow_view *y = &b->view;
    if (x->story != y->story || a->lines.length != b->lines.length ||
        x->placed_lines != y->placed_lines || x->first_width_mismatch != y->first_width_mismatch ||
        x->mismatch_column != y->mismatch_column || x->overset != y->overset ||
        x->grown != y->grown || a->cursors.length != b->cursors.length ||
        a->view.realigned != b->view.realigned || a->text_columns != b->text_columns ||
        a->narrowest != b->narrowest || a->columns.length != b->columns.length ||
        !same_columns(a, b, a->columns.length))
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
    const litryn_publishing_flow_line *lx = a->lines.data;
    const litryn_publishing_flow_line *ly = b->lines.data;
    for (size_t i = 0; i < a->lines.length; ++i)
    {
        if (!same_line(&lx[i], &ly[i]))
        {
            return false;
        }
    }
    const flow_cursor *px = a->cursors.data;
    const flow_cursor *py = b->cursors.data;
    for (size_t i = 0; i < a->cursors.length; ++i)
    {
        if (!same_cursor(&px[i], &py[i]))
        {
            return false;
        }
    }
    return true;
}
