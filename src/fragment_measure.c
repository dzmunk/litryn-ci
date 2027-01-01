#include "fragment_measure.h"

static litryn_result magnitude(const litryn_line_compose_run *r, int64_t sum,
                               litryn_layout_unit *out)
{
    litryn_layout_unit size;
    litryn_layout_unit value;
    litryn_result status = litryn_layout_from_length(r->key.size, &size);
    if (status == LITRYN_OK)
    {
        status = litryn_layout_scale_advance(sum, size, r->units_per_em, &value);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (value == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = value < 0 ? -value : value;
    return LITRYN_OK;
}

litryn_result litryn_fragment_scale(const litryn_line_compose_run *run, size_t count,
                                    size_t retained, litryn_fragment_measurement *out)
{
    if (!run || !out || retained > count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_fragment_measurement m = *out;
    if (run->tab)
    {
        /* Its line's stop sets a tab's advance, not its glyph (LANGUAGE §4); suppressed at a
         * line's end like a space, it takes none. */
        m.design_advance = m.retained_design_advance = 0;
        m.advance = run->tab_advance;
        m.retained_advance = retained == count ? run->tab_advance : 0;
        *out = m;
        return LITRYN_OK;
    }
    if (run->object)
    {
        /* An inline object's width, never its glyph's (LANGUAGE §5); never suppressed, it
         * keeps it at a line's end. */
        m.design_advance = m.retained_design_advance = 0;
        m.advance = count ? run->object_advance : 0;
        m.retained_advance = retained ? run->object_advance : 0;
        *out = m;
        return LITRYN_OK;
    }
    litryn_result status = magnitude(run, m.design_advance, &m.advance);
    if (status == LITRYN_OK)
    {
        /* Wholly retained, its retained advance is its advance. */
        m.retained_advance = m.advance;
        if (retained < count)
        {
            status = magnitude(run, m.retained_design_advance, &m.retained_advance);
        }
    }
    if (status == LITRYN_OK)
    {
        *out = m;
    }
    return status;
}

litryn_result litryn_fragment_measure(const litryn_line_compose_view *v,
                                      const litryn_line_compose_run *run, size_t first,
                                      size_t count, size_t retained,
                                      litryn_fragment_measurement *out)
{
    if (!v || !run || !out || first > v->cluster_count || count > v->cluster_count - first ||
        retained > count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_fragment_measurement m = {0};
    if (run->tab || run->object)
    {
        m.glyphs_inspected = count ? litryn_line_compose_cluster_at(v, first).glyph_count : 0;
    }
    else
    {
        litryn_line_compose_reader read = litryn_line_compose_read(v);
        for (size_t ci = 0; ci < count; ++ci)
        {
            const litryn_line_compose_cluster c =
                litryn_line_compose_read_cluster(&read, first + ci);
            if (!c.glyph_count)
            {
                continue;
            }
            const litryn_glyph_span glyphs = litryn_line_compose_read_cluster_glyphs(&read, &c);
            if (!glyphs.bytes)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            int64_t cluster_sum = 0;
            for (size_t g = 0; g < c.glyph_count; ++g)
            {
                int64_t a = litryn_glyph_span_at(&glyphs, g).x_advance;
                if ((a > 0 && cluster_sum > INT64_MAX - a) ||
                    (a < 0 && cluster_sum < INT64_MIN - a))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                cluster_sum += a;
                ++m.glyphs_inspected;
            }
            if ((cluster_sum > 0 && m.design_advance > INT64_MAX - cluster_sum) ||
                (cluster_sum < 0 && m.design_advance < INT64_MIN - cluster_sum))
            {
                return LITRYN_ERROR_LIMIT;
            }
            m.design_advance += cluster_sum;
            if (ci < retained)
            {
                m.retained_design_advance = m.design_advance;
            }
        }
    }
    litryn_result status = litryn_fragment_scale(run, count, retained, &m);
    if (status == LITRYN_OK)
    {
        *out = m;
    }
    return status;
}
