#include "native_table_grid.h"

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* A written column's own width when it is not an `fr` column: a length, or a share of the
 * table's. */
static litryn_result fixed_width(const litryn_native_table_grid *g, const litryn_table_column *w,
                                 litryn_layout_unit *out)
{
    return w->kind == 0
               ? litryn_layout_from_length(w->length, out)
               : litryn_layout_scale_ratio(g->width, w->share.numerator, w->share.denominator, out);
}

/* Edges 1 to `to` of written widths, from the table's left, each into edges[k] (NULL: none) and
 * the last into *out: the fixed columns before it summed and the `fr` columns' parts before it
 * scaled into the rest. */
litryn_result litryn_native_table_walk_edges(const litryn_native_table_grid *g, unsigned to,
                                             litryn_layout_unit *edges, litryn_layout_unit *out)
{
    litryn_layout_unit fixed = 0;
    litryn_u64 reached = 0;
    *out = 0;
    for (unsigned k = 0; k < to; ++k)
    {
        const litryn_table_column *w = &g->columns[k];
        if (w->kind == 2)
        {
            reached += w->share.numerator * (g->lcm / w->share.denominator);
        }
        else
        {
            litryn_layout_unit column;
            TRY(fixed_width(g, w, &column));
            if (column > INT64_MAX - fixed)
            {
                return LITRYN_ERROR_LIMIT;
            }
            fixed += column;
        }
        litryn_layout_unit fr = 0;
        if (reached)
        {
            TRY(litryn_layout_scale_ratio(g->rest, reached, g->parts, &fr));
        }
        if (fr > INT64_MAX - fixed)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = fixed + fr;
        if (g->natural > g->width)
        {
            TRY(litryn_layout_scale_ratio(*out, (litryn_u64)g->width, (litryn_u64)g->natural, out));
        }
        if (edges)
        {
            edges[k + 1] = *out;
        }
    }
    return LITRYN_OK;
}

/* Every edge of a grid's written widths, `columns` + 1 of them, held in `edges` for its reads. */
litryn_result litryn_native_table_edges(litryn_native_table_grid *g, litryn_layout_unit *edges)
{
    litryn_layout_unit last;
    edges[0] = 0;
    TRY(litryn_native_table_walk_edges(g, g->table->columns, edges, &last));
    g->edges = edges;
    return LITRYN_OK;
}

litryn_result litryn_native_table_columns(const litryn_table *t, const litryn_table_column *columns,
                                          litryn_layout_unit available, litryn_native_table_grid *g)
{
    *g = (litryn_native_table_grid){.table = t, .columns = columns, .lcm = 1};
    litryn_layout_unit indent[2] = {0, 0};
    for (size_t k = 0; k < 2; ++k)
    {
        if (t->indent[k].absolute.numerator)
        {
            TRY(litryn_layout_from_length(t->indent[k], &indent[k]));
        }
    }
    if (indent[0] < 0 || indent[1] < 0 || indent[0] > INT64_MAX - indent[1])
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (indent[0] + indent[1] >= available)
    {
        indent[0] = indent[1] = 0;
    }
    const litryn_layout_unit measure = available - indent[0] - indent[1];
    g->width = measure;
    if (t->width_kind == 1)
    {
        TRY(litryn_layout_from_length(t->width, &g->width));
    }
    else if (t->width_kind == 2)
    {
        TRY(litryn_layout_scale_ratio(measure, t->width_share.numerator, t->width_share.denominator,
                                      &g->width));
    }
    g->narrowed = available && g->width > measure;
    g->width = g->narrowed ? measure : g->width;
    litryn_layout_unit used = 0;
    unsigned fr = g->columns ? 0 : t->columns; /* How many take the rest. */
    for (unsigned k = 0; g->columns && k < t->columns; ++k)
    {
        const litryn_table_column *w = &g->columns[k];
        if (w->kind == 2)
        {
            ++fr;
            if (!w->share.denominator)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_u64 a = g->lcm;
            litryn_u64 b = w->share.denominator;
            while (b)
            {
                const litryn_u64 r = a % b;
                a = b;
                b = r;
            }
            if (g->lcm / a > UINT32_MAX / w->share.denominator)
            {
                return LITRYN_ERROR_LIMIT;
            }
            g->lcm = g->lcm / a * w->share.denominator;
            continue;
        }
        litryn_layout_unit column;
        TRY(fixed_width(g, w, &column));
        if (column > INT64_MAX - used)
        {
            return LITRYN_ERROR_LIMIT;
        }
        used += column;
    }
    const bool over = available && used > measure;
    if (over && fr)
    {
        TRY(litryn_layout_scale_ratio(measure, fr, t->columns, &g->rest));
    }
    else
    {
        g->rest = fr && g->width > used ? g->width - used : 0;
    }
    g->parts = g->columns ? 0 : t->columns;
    for (unsigned k = 0; g->columns && k < t->columns; ++k)
    {
        const litryn_table_column *w = &g->columns[k];
        if (w->kind == 2)
        {
            if (w->share.numerator > UINT32_MAX)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_u64 n = w->share.numerator * (g->lcm / w->share.denominator);
            if (n > UINT64_MAX - g->parts)
            {
                return LITRYN_ERROR_LIMIT;
            }
            g->parts += n;
        }
    }
    /* The `fr` columns take the rest exactly. */
    if (fr && used > INT64_MAX - g->rest)
    {
        return LITRYN_ERROR_LIMIT;
    }
    g->natural = used + g->rest;
    if (!available)
    {
        g->width = g->natural; /* No column to measure against: it is as written. */
        return LITRYN_OK;
    }
    g->width = over ? measure : g->width;
    g->narrowed = g->narrowed || over;
    const litryn_layout_unit total = over ? measure : g->natural;
    if (litryn_typography_align_by_page(t->align))
    {
        g->side_offset =
            t->align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE ? measure - total : total - measure;
    }
    const unsigned place = litryn_typography_align_by_page(t->align)
                               ? 0
                               : litryn_typography_align_place(t->align, false, false);
    g->left = indent[0] + (place == 1 ? (measure - total) / 2 : place == 2 ? measure - total : 0);
    return LITRYN_OK;
}
