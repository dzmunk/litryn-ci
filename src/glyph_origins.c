#include "glyph_origins.h"

static bool same_origin(litryn_line_origin x, litryn_line_origin y)
{
    return x.making == y.making && x.index == y.index && x.lines == y.lines;
}

static litryn_line_origin origin(const litryn_line_compose_view *c, size_t line)
{
    return litryn_line_compose_line_at(c, line).origin;
}

/* Whether a composition line stands turned: only a line placed on a path or in a turned cell. */
static bool turned(const litryn_glyph_geometry_view *v, size_t line)
{
    const size_t li = v->turned ? litryn_glyph_geometry_composed_line(v, line) : SIZE_MAX;
    return li != SIZE_MAX && v->lines[li].turned;
}

static litryn_u64 run_start(const litryn_line_compose_view *c, size_t line, litryn_line_origin o,
                            litryn_u32 *end)
{
    const litryn_u64 id = litryn_line_origin_run_id(o);
    if (!id)
    {
        return 0;
    }
    litryn_u32 first;
    litryn_line_origin_run(o.lines, o.index, &first, end);
    return o.index == first && !(line && same_origin(origin(c, line - 1), o)) ? id : 0;
}

litryn_u64 litryn_glyph_run_start(const litryn_line_compose_view *c, size_t line)
{
    litryn_u32 end;
    return run_start(c, line, origin(c, line), &end);
}

litryn_u64 litryn_glyph_whole_run(const litryn_line_compose_view *c,
                                  const litryn_glyph_geometry_view *v, size_t line, size_t *count)
{
    litryn_line_origin tail = origin(c, line);
    litryn_u32 end;
    const litryn_u64 id = run_start(c, line, tail, &end);
    if (!id || turned(v, line))
    {
        return 0;
    }
    /* A line continued across a break keeps the plan line's origin: its parts are one after
     * another in the composition. */
    size_t k = 1;
    for (; line + k < c->line_count; ++k)
    {
        const litryn_line_origin x = origin(c, line + k);
        if (!same_origin(x, tail) && (tail.index + 1 == end || x.making != tail.making ||
                                      x.lines != tail.lines || x.index != tail.index + 1))
        {
            break;
        }
        if (turned(v, line + k))
        {
            return 0;
        }
        tail = x;
    }
    if (tail.index + 1 != end || (line < v->line_count && line + k > v->line_count))
    {
        return 0;
    }
    *count = k;
    return id;
}

litryn_u64 litryn_glyph_chunk_at(const litryn_line_compose_view *c,
                                 const litryn_glyph_geometry_view *v, size_t line, size_t *count)
{
    const litryn_u64 id = litryn_glyph_whole_run(c, v, line, count);
    if (id)
    {
        return id;
    }
    const size_t paragraph = litryn_line_compose_line_at(c, line).paragraph;
    size_t n = 1;
    size_t ignored;
    while (line + n < c->line_count && n < LITRYN_GLYPH_RUN_LINES && line + n != v->line_count &&
           litryn_line_compose_line_at(c, line + n).paragraph == paragraph &&
           !litryn_glyph_whole_run(c, v, line + n, &ignored))
    {
        ++n;
    }
    *count = n;
    return 0;
}
