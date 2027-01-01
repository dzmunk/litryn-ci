#include "glyph_origins.h"

/* Whether line y comes after line x in one making, or is the rest of it past a break. */
static bool goes_on(litryn_line_origin x, litryn_line_origin y)
{
    return x.making == y.making && x.lines == y.lines &&
           (y.index == x.index || y.index == x.index + 1);
}

litryn_u64 litryn_glyph_run_of(const litryn_line_compose_view *c, size_t placed, size_t line,
                               size_t *first, size_t *count)
{
    litryn_line_compose_line_reader read = litryn_line_compose_lines_read(c);
    litryn_line_origin head = litryn_line_compose_read_line(&read, line).origin;
    const litryn_u64 id = litryn_line_origin_run_id(head);
    if (!id)
    {
        return 0;
    }
    litryn_u32 start;
    litryn_u32 end;
    litryn_line_origin_run(head.lines, head.index, &start, &end);
    litryn_line_origin tail = head;
    size_t from = line;
    for (; from; --from)
    {
        const litryn_line_origin was = litryn_line_compose_read_line(&read, from - 1).origin;
        if (was.index < start || !goes_on(was, head))
        {
            break;
        }
        head = was;
    }
    size_t past = line + 1;
    for (; past < c->line_count; ++past)
    {
        const litryn_line_origin next = litryn_line_compose_read_line(&read, past).origin;
        if (next.index >= end || !goes_on(tail, next))
        {
            break;
        }
        tail = next;
    }
    *first = from;
    *count = past - from;
    return head.index == start && tail.index + 1 == end && (from >= placed || past <= placed) ? id
                                                                                              : 0;
}
