#include "native_table_grid.h"

#define TRY(x) \
    do \
    { \
        litryn_result try_status_ = (x); \
        if (try_status_ != LITRYN_OK) \
            return try_status_; \
    } while (0)

/* Written lengths and shares side by side, added exactly and rounded once: columns which fill a
 * measure come to it, however many they are. Where the exact sum leaves its range it is rounded,
 * into `before`, and one begins again. */
typedef struct width_sum
{
    litryn_quantity exact;
    litryn_layout_unit before;
} width_sum;

static width_sum no_width(void)
{
    return (width_sum){
        .exact = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = litryn_layout_length(0)}};
}

static litryn_result sum_rounded(const width_sum *s, litryn_layout_unit *out)
{
    litryn_layout_unit last;
    TRY(litryn_layout_coordinate(s->exact, &last));
    if (last > INT64_MAX - s->before)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = s->before + last;
    return LITRYN_OK;
}

/* Adds a written column's own width, one that is no `fr` column: a length, or a share of the
 * table's. */
static litryn_result sum_add(const litryn_native_table_grid *g, const litryn_table_column *w,
                             width_sum *s)
{
    litryn_quantity width = {.kind = LITRYN_QUANTITY_LENGTH,
                             .as.length = w->kind ? litryn_layout_length(g->width) : w->length};
    litryn_result r = LITRYN_OK;
    if (w->kind)
    {
        const litryn_quantity share = {.kind = LITRYN_QUANTITY_RATIO, .as.ratio = w->share};
        r = litryn_layout_exact(width, share, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &width);
    }
    litryn_quantity sum;
    r = r == LITRYN_OK ? litryn_layout_exact(s->exact, width, LITRYN_AUTHORED_OPERATOR_ADD, &sum)
                       : r;
    if (r == LITRYN_OK)
    {
        s->exact = sum;
    }
    if (r != LITRYN_ERROR_LIMIT)
    {
        return r;
    }
    litryn_layout_unit own;
    TRY(w->kind
            ? litryn_layout_scale_ratio(g->width, w->share.numerator, w->share.denominator, &own)
            : litryn_layout_from_length(w->length, &own));
    TRY(sum_rounded(s, &s->before));
    s->exact = no_width().exact;
    if (own > INT64_MAX - s->before)
    {
        return LITRYN_ERROR_LIMIT;
    }
    s->before += own;
    return LITRYN_OK;
}

/* Edges 1 to `to` of written widths, from the table's left, each into edges[k] (NULL: none) and
 * the last into *out: the fixed columns before it summed and the `fr` columns' parts before it
 * scaled into the rest, and both into the table's room where they are wider than it. */
litryn_result litryn_native_table_walk_edges(const litryn_native_table_grid *g, unsigned to,
                                             litryn_layout_unit *edges, litryn_layout_unit *out)
{
    width_sum sum = no_width();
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
            TRY(sum_add(g, w, &sum));
            TRY(sum_rounded(&sum, &fixed));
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
        if (g->natural > g->room)
        {
            TRY(litryn_layout_scale_ratio(*out, (litryn_u64)g->room, (litryn_u64)g->natural, out));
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
    litryn_layout_unit indent = 0; /* The start one; both are added exactly. */
    litryn_layout_unit indents = 0;
    litryn_quantity both[2];
    for (size_t k = 0; k < 2; ++k)
    {
        both[k] = (litryn_quantity){
            .kind = LITRYN_QUANTITY_LENGTH,
            .as.length = t->indent[k].absolute.numerator ? t->indent[k] : litryn_layout_length(0)};
    }
    TRY(litryn_layout_exact(both[0], both[1], LITRYN_AUTHORED_OPERATOR_ADD, &both[1]));
    TRY(litryn_layout_coordinate(both[0], &indent));
    TRY(litryn_layout_coordinate(both[1], &indents));
    if (indent < 0 || indents < indent)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (indents >= available)
    {
        indent = indents = 0;
    }
    const litryn_layout_unit measure = available - indents;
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
    /* A measure is what lies between two edges, each rounded once: it may be one unit less than its
     * own length, and what comes to that length fills it. */
    const litryn_layout_unit most = available ? measure + 1 : INT64_MAX;
    g->narrowed = g->width > most;
    g->width = available && g->width > measure ? measure : g->width;
    width_sum sum = no_width();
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
        TRY(sum_add(g, w, &sum));
    }
    litryn_layout_unit used;
    TRY(sum_rounded(&sum, &used));
    g->rest = fr && g->width > used ? g->width - used : 0;
    if (fr && !g->rest)
    {
        TRY(litryn_layout_scale_ratio(g->width, fr, t->columns, &g->rest));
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
    g->room = available ? measure : g->natural; /* No column to measure against: as written. */
    if (!available)
    {
        return LITRYN_OK;
    }
    g->narrowed = g->narrowed || g->natural > most;
    const litryn_layout_unit total = g->natural > measure ? measure : g->natural;
    if (litryn_typography_align_by_page(t->align))
    {
        g->side_offset =
            t->align == LITRYN_TYPOGRAPHY_ALIGN_OUTSIDE ? measure - total : total - measure;
    }
    const unsigned place = litryn_typography_align_by_page(t->align)
                               ? 0
                               : litryn_typography_align_place(t->align, false, false);
    g->left = indent + (place == 1 ? (measure - total) / 2 : place == 2 ? measure - total : 0);
    return LITRYN_OK;
}
