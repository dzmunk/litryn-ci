#include "glyph_origins.h"

static bool same_origin(litryn_line_origin x, litryn_line_origin y)
{
    return x.making == y.making && x.index == y.index && x.lines == y.lines;
}

static litryn_line_origin origin(const litryn_line_compose_view *c,
                                 const litryn_glyph_geometry_view *v, size_t li)
{
    return litryn_line_compose_line_at(c, v->lines[li].composition_line).origin;
}

static litryn_u64 run_start(const litryn_line_compose_view *c, const litryn_glyph_geometry_view *v,
                            size_t li, litryn_line_origin o, litryn_u32 *end)
{
    const litryn_u64 id = litryn_line_origin_run_id(o);
    if (!id)
    {
        return 0;
    }
    litryn_u32 first;
    litryn_line_origin_run(o.lines, o.index, &first, end);
    return o.index == first && !(li && same_origin(origin(c, v, li - 1), o)) ? id : 0;
}

litryn_u64 litryn_glyph_run_start(const litryn_line_compose_view *c,
                                  const litryn_glyph_geometry_view *v, size_t li)
{
    litryn_u32 end;
    return run_start(c, v, li, origin(c, v, li), &end);
}

litryn_u64 litryn_glyph_whole_run(const litryn_line_compose_view *c,
                                  const litryn_glyph_geometry_view *v, size_t li, size_t *count)
{
    litryn_line_origin tail = origin(c, v, li);
    litryn_u32 end;
    const litryn_u64 id = run_start(c, v, li, tail, &end);
    if (!id || v->lines[li].turned)
    {
        return 0;
    }
    /* A line continued across a break keeps the plan line's origin. In
     * page order its neighbour need not be its neighbour in composition. */
    const size_t first = v->lines[li].composition_line;
    if (first && (!li || v->lines[li - 1].composition_line != first - 1) &&
        same_origin(litryn_line_compose_line_at(c, first - 1).origin, tail))
    {
        return 0;
    }
    size_t k = 1;
    for (; li + k < v->line_count; ++k)
    {
        const litryn_line_origin x = origin(c, v, li + k);
        if (!same_origin(x, tail) && (tail.index + 1 == end || x.making != tail.making ||
                                      x.lines != tail.lines || x.index != tail.index + 1))
        {
            break;
        }
        if (v->lines[li + k].turned || v->lines[li + k].composition_line != first + k)
        {
            return 0;
        }
        tail = x;
    }
    if (tail.index + 1 != end ||
        (first + k < c->line_count &&
         (li + k == v->line_count || v->lines[li + k].composition_line != first + k) &&
         same_origin(litryn_line_compose_line_at(c, first + k).origin, tail)))
    {
        return 0;
    }
    *count = k;
    return id;
}

litryn_u64 litryn_glyph_chunk_at(const litryn_line_compose_view *c,
                                 const litryn_glyph_geometry_view *v, size_t li, size_t *count)
{
    const litryn_u64 id = litryn_glyph_whole_run(c, v, li, count);
    if (id)
    {
        return id;
    }
    size_t n = 1;
    size_t ignored;
    while (li + n < v->line_count && n < LITRYN_GLYPH_RUN_LINES &&
           v->lines[li + n].paragraph == v->lines[li].paragraph &&
           !litryn_glyph_whole_run(c, v, li + n, &ignored))
    {
        ++n;
    }
    *count = n;
    return 0;
}
