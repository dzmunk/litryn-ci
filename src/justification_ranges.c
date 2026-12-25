#include "justification_internal.h"

bool litryn_justification_paragraph(const litryn_justification_result *r, size_t paragraph,
                                    size_t *ordinal, litryn_line_segment *out)
{
    if (!litryn_justification_keepable(r) || paragraph == SIZE_MAX || !r->directory.pieces.length)
    {
        return false;
    }
    const litryn_line_piece *pieces = r->directory.pieces.data;
    size_t lo = 0;
    size_t hi = r->directory.pieces.length;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_line_piece *p = &pieces[mid];
        const litryn_line_segment *rows = p->chunk->segments.data;
        if (rows[p->from].paragraph + p->paragraph <= paragraph)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_line_piece *p = &pieces[lo];
    const litryn_line_segment *rows = p->chunk->segments.data;
    const size_t offset = paragraph - (rows[p->from].paragraph + p->paragraph);
    if (offset >= p->count)
    {
        return false;
    }
    if (ordinal)
    {
        *ordinal = p->first + offset;
    }
    if (out)
    {
        *out = litryn_line_piece_read(p, p->first + offset);
    }
    return true;
}

/* A composition take proves correspondence, the patch proves the
 * movement of all its records. A piece has dense paragraphs and a
 * single set of flags. Clip to all three before taking it at once. */
size_t litryn_spacing_share_count(const litryn_justification_request *request,
                                  const litryn_line_compose_view *input, size_t pi, size_t run,
                                  size_t ordinal, const litryn_line_segment *g, size_t line,
                                  const litryn_line_compose_patch *patch, litryn_line_piece *piece)
{
    const litryn_justification_reuse *u = request->reuse;
    const litryn_line_piece *p = litryn_line_piece_at(&u->previous->directory, ordinal);
    *piece = *p;
    const size_t offset = ordinal - p->first;
    piece->from += offset;
    piece->count = 1;
    if (request->paragraph_count || !patch->from || patch->from != u->previous->stamp)
    {
        return 1;
    }
    const litryn_line_compose_take *take = &u->takes[run];
    const size_t first = take->paragraph + (g->paragraph - take->earlier);
    if (first != pi)
    {
        return 1;
    }
    size_t count = p->count - offset;
    if (count > take->count - (first - take->paragraph))
    {
        count = take->count - (first - take->paragraph);
    }
    if (count < 2 || count > input->paragraph_count - pi)
    {
        return 1;
    }
    const litryn_line_segment last = litryn_line_piece_read(p, ordinal + count - 1);
    const size_t length = last.first_line + last.line_count - g->first_line;
    if (length > input->line_count - line)
    {
        return 1;
    }
    const bool front = g->first_line == line && line + length <= patch->front_lines;
    const bool tail = line >= patch->tail_to && g->first_line >= patch->tail_from &&
                      line - patch->tail_to == g->first_line - patch->tail_from;
    if (!(front || tail))
    {
        return 1;
    }
    const litryn_lineflow_paragraph end = litryn_line_compose_paragraph_at(input, pi + count - 1);
    if (end.input_paragraph != pi + count - 1 || end.line_count != last.line_count ||
        end.first_line != line + length - last.line_count)
    {
        return 1;
    }
    if (!front)
    {
        piece->cluster += patch->clusters;
        piece->fragment += patch->fragments;
    }
    piece->count = count;
    return count;
}
