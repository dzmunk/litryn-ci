#include "native_paragraph_edit.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* Whether display line `l`'s paragraph is in the edit's range: of the new paragraphs, or of the
 * last ones. */
static bool in_range(const litryn_native_paragraph_edit *edit, size_t paragraph, bool was)
{
    return paragraph >= edit->paragraph &&
           paragraph - edit->paragraph < (was ? edit->was_count : edit->count);
}

/* Whether two displays' lines stand in the same source order. */
static bool same_source_lines(const litryn_text_display_view *x, const litryn_text_display_view *y)
{
    if (x->flat_source_lines && y->flat_source_lines)
    {
        return !memcmp(x->flat_source_lines, y->flat_source_lines,
                       y->line_count * sizeof(*y->flat_source_lines));
    }
    for (size_t k = 0; (x->flat_source_lines || y->flat_source_lines) && k < y->line_count; ++k)
    {
        if (litryn_text_display_source_line(y, k) != litryn_text_display_source_line(x, k))
        {
            return false;
        }
    }
    return true;
}

/* The range's lines found over every line: the first, one past the run from it, and how many
 * more follow (none when its lines are consecutive). */
static void range_whole(const litryn_native_paragraph_edit *edit, const litryn_text_display_view *y,
                        size_t *first, size_t *end, size_t *count)
{
    litryn_text_display_reader read = litryn_text_display_read(y);
    size_t l = 0;
    while (l < y->line_count &&
           !in_range(edit, litryn_text_display_read_paragraph(&read, l), false))
    {
        ++l;
    }
    *first = l;
    while (l < y->line_count && in_range(edit, litryn_text_display_read_paragraph(&read, l), false))
    {
        ++l;
    }
    *end = l;
    *count = 0;
    for (; l < y->line_count; ++l)
    {
        *count += in_range(edit, litryn_text_display_read_paragraph(&read, l), false);
    }
}

/* A pending page has no paint match. The same line chunk at the same
 * index proves identical placement. The shared block proves every line is
 * signable and has the same inputs. Its paragraph bases must also move by
 * the edit's shift throughout the page. */
static bool kept_pending(const litryn_text_display_view *was, const litryn_text_display_view *now,
                         size_t p, const litryn_native_paragraph_edit *edit)
{
    if (litryn_text_display_page_exact(now, p) || !litryn_text_display_same_page_lines(was, now, p))
    {
        return false;
    }
    const size_t growth = edit->count - edit->was_count;
    size_t least;
    size_t most;
    litryn_text_display_page_paragraphs(was, p, &least, &most);
    const bool after = least >= edit->paragraph && least - edit->paragraph >= edit->was_count;
    if (growth && !after && most >= edit->paragraph)
    {
        return false;
    }
    return now->page_lines[p].paragraph == was->page_lines[p].paragraph + (after ? growth : 0);
}

litryn_result litryn_native_edit_lines(const litryn_native_presentation *was,
                                       const litryn_text_display *display, bool verify,
                                       litryn_native_paragraph_edit *edit)
{
    litryn_text_display_view x;
    litryn_text_display_view y;
    TRY(litryn_text_display_get(litryn_render_frame_display(was->frame), &x));
    TRY(litryn_text_display_get(display, &y));
    litryn_text_display_reader x_read = litryn_text_display_read(&x);
    litryn_text_display_reader y_read = litryn_text_display_read(&y);
    /* Only the range's records changed: a different line count is its lines'. */
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    if (x.line_count != y.line_count)
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    if (x.page_count != y.page_count || !y.matches || y.framed != x.framed || y.lanes != x.lanes)
    {
        return LITRYN_OK;
    }
    if (y.framed && !same_source_lines(&x, &y))
    {
        return LITRYN_OK;
    }
    /* The range's lines in paint order, which must be consecutive, read on the pages whose
     * paragraphs reach the range: [first, end), and `count` more after them. */
    size_t first = SIZE_MAX;
    size_t end = SIZE_MAX;
    size_t count = 0;
    for (size_t p = 0; p < y.page_count && !count; ++p)
    {
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&y, p);
        const size_t at = page.first_line;
        size_t least = 0;
        size_t most = 0;
        litryn_text_display_page_paragraphs(&y, p, &least, &most);
        if (!page.line_count)
        {
            continue;
        }
        if (most < edit->paragraph ||
            (least >= edit->paragraph && least - edit->paragraph >= edit->count))
        {
            end = first != SIZE_MAX && end == SIZE_MAX ? at : end;
            continue;
        }
        for (size_t l = at; l < at + page.line_count; ++l)
        {
            const bool in = in_range(edit, litryn_text_display_read_paragraph(&y_read, l), false);
            if (first == SIZE_MAX)
            {
                first = in ? l : first;
            }
            else if (end == SIZE_MAX)
            {
                end = in ? end : l;
            }
            else
            {
                count += in;
            }
        }
    }
    if (verify)
    {
        size_t whole[3];
        range_whole(edit, &y, &whole[0], &whole[1], &whole[2]);
        /* Found by page, a run counts no further than the first line after it in the range. */
        if (first == SIZE_MAX
                ? whole[0] != y.line_count
                : whole[0] != first || whole[1] != (end == SIZE_MAX ? y.line_count : end) ||
                      !whole[2] != !count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (first == SIZE_MAX || count)
    {
        return LITRYN_OK;
    }
    end = end == SIZE_MAX ? y.line_count : end;
    edit->outcome = LITRYN_PARAGRAPH_EDIT_LINES;
    for (size_t l = first; l < end; ++l)
    {
        const litryn_glyph_geometry_line n = litryn_text_display_read_line(&y_read, l);
        const litryn_glyph_geometry_line o = litryn_text_display_read_line(&x_read, l);
        if (!in_range(edit, o.paragraph, true) || n.page != o.page ||
            n.block_start != o.block_start || n.baseline != o.baseline ||
            n.block_end != o.block_end || n.inline_origin != o.inline_origin || n.turned ||
            n.nudge[0] || n.nudge[1] || o.turned ||
            (y.framed && (litryn_text_display_read_frame(&y_read, l) !=
                              litryn_text_display_read_frame(&x_read, l) ||
                          !litryn_line_box_equal(litryn_text_display_read_box(&y_read, l, false),
                                                 litryn_text_display_read_box(&x_read, l, false)) ||
                          !litryn_line_box_equal(litryn_text_display_read_box(&y_read, l, true),
                                                 litryn_text_display_read_box(&x_read, l, true)))))
        {
            return LITRYN_OK;
        }
    }
    if ((first && in_range(edit, litryn_text_display_read_paragraph(&x_read, first - 1), true)) ||
        (end < x.line_count &&
         in_range(edit, litryn_text_display_read_paragraph(&x_read, end), true)))
    {
        return LITRYN_OK;
    }
    edit->outcome = LITRYN_PARAGRAPH_EDIT_PLACEMENT;
    const size_t first_page = litryn_text_display_reader_page(&y_read, first);
    const size_t last_page = litryn_text_display_reader_page(&y_read, end - 1);
    /* Every other line on the range's pages, and on a page not taken whole at its index (one
     * holding footnote bodies, set after the text, of marks before the range: their logical
     * places moved and the text's did not), built as taking a last line would build it, or on a
     * page taken whole at its index (the range's bytes changed and its lines did not), or on a
     * pending page, which holds no records, with the signature and place of the last line at its
     * index: the records that line had. */
    if (!y.signatures || !x.signatures)
    {
        return LITRYN_OK;
    }
    const size_t growth = edit->count - edit->was_count; /* Modular: exact either way. */
    for (size_t i = 0; i < y.page_count; ++i)
    {
        const bool outside = i < first_page || i > last_page;
        if (outside && (y.matches[i] == i || (!verify && kept_pending(&x, &y, i, edit))))
        {
            continue;
        }
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&y, i);
        for (size_t l = page.first_line; l < page.first_line + page.line_count; ++l)
        {
            if (l >= first && l < end)
            {
                continue;
            }
            const litryn_glyph_geometry_line n = litryn_text_display_read_line(&y_read, l);
            const litryn_glyph_geometry_line o = litryn_text_display_read_line(&x_read, l);
            const bool built = y.line_matches && y.line_matches[l] != SIZE_MAX;
            const size_t paragraph = o.paragraph >= edit->paragraph + edit->was_count
                                         ? o.paragraph + growth
                                         : o.paragraph;
            if ((!built && y.matches[n.page] != n.page &&
                 litryn_text_display_page_exact(&y, n.page)) ||
                n.page != o.page || n.paragraph != paragraph || n.block_start != o.block_start ||
                n.baseline != o.baseline || n.block_end != o.block_end ||
                n.inline_origin != o.inline_origin || n.turned ||
                !litryn_text_display_same_signature(&y, l, &x, l))
            {
                return LITRYN_OK;
            }
        }
    }
    edit->first_line = first;
    edit->line_count = end - first;
    edit->outcome = LITRYN_PARAGRAPH_EDIT_TAKEN;
    return LITRYN_OK;
}
