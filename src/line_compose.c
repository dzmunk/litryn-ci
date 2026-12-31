#include "line_compose_internal.h"

litryn_result litryn_line_compose_build(litryn_allocator allocator,
                                        const litryn_line_compose_request *request,
                                        litryn_line_compose_report *out)
{
    return litryn_compose_build_internal(allocator, request, NULL, out);
}

litryn_result litryn_line_compose_build_plan(litryn_allocator allocator,
                                             const litryn_line_compose_request *request,
                                             const litryn_line_plan *plan,
                                             litryn_line_compose_report *out)
{
    if (!plan)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_compose_build_internal(allocator, request, plan, out);
}

bool litryn_fixed_tracking_asked(const litryn_line_compose_run *run)
{
    return run->key.tracking.numerator != 0 && !run->tab && !run->object && !run->drop_cap;
}

/* Whether a cluster takes fixed letter spacing where its line goes on after it: not a word space,
 * a tab, an object or a drop cap, not ending inside a grapheme cluster (JOINED: spacing goes after
 * a typographic character unit's last cluster), and some glyph advance in its unit (it and the
 * JOINED clusters of its run before it), so a letter and its zero-advance mark take one amount. */
static bool tracked(const litryn_line_compose_view *v, size_t cluster)
{
    const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, cluster);
    const litryn_line_compose_run_ref r = litryn_line_compose_run_at(v, c.run);
    if (r.record->tab || r.record->object || r.record->drop_cap ||
        (c.flags & LITRYN_TYPESETTING_CLUSTER_JOINED) ||
        (c.display_length == 1 && *litryn_line_compose_text(v, c.display_start) == 0x20))
    {
        return false;
    }
    int64_t sum = 0;
    for (size_t k = cluster + 1; k-- > r.first_cluster;)
    {
        const litryn_line_compose_cluster u = litryn_line_compose_cluster_at(v, k);
        if (k < cluster && !(u.flags & LITRYN_TYPESETTING_CLUSTER_JOINED))
        {
            break;
        }
        const litryn_glyph_span glyphs = litryn_line_compose_glyphs(v, u.first_glyph);
        for (size_t g = 0; g < u.glyph_count; ++g)
        {
            /* 32-bit advances: a unit's few cannot overflow. */
            sum += litryn_glyph_span_at(&glyphs, g).x_advance;
        }
    }
    return sum != 0;
}

litryn_result litryn_fixed_tracking_line(const litryn_line_compose_view *v, size_t first_run,
                                         size_t run_count, litryn_layout_unit *total, size_t *last)
{
    if (!v || !total || !last || first_run > v->run_count || run_count > v->run_count - first_run)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *total = 0;
    *last = SIZE_MAX;
    bool asked = false;
    for (size_t ri = first_run; ri < first_run + run_count && !asked; ++ri)
    {
        asked = litryn_fixed_tracking_asked(litryn_line_compose_run_at(v, ri).record);
    }
    if (!asked)
    {
        return LITRYN_OK;
    }
    const litryn_line_compose_run_ref front = litryn_line_compose_run_at(v, first_run);
    const litryn_line_compose_run_ref back =
        litryn_line_compose_run_at(v, first_run + run_count - 1);
    const size_t first = front.first_cluster;
    const size_t end = back.first_cluster + back.record->cluster_count;
    if (first > end || end > v->cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t ci = end; ci > first && *last == SIZE_MAX;)
    {
        --ci;
        *last = tracked(v, ci) ? ci : SIZE_MAX;
    }
    litryn_layout_unit sum = 0;
    for (size_t ri = first_run; ri < first_run + run_count; ++ri)
    {
        const litryn_line_compose_run_ref r = litryn_line_compose_run_at(v, ri);
        if (!litryn_fixed_tracking_asked(r.record))
        {
            continue;
        }
        litryn_layout_unit amount;
        litryn_result status = litryn_fixed_tracking_amount(&r.record->key, &amount);
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t ci = r.first_cluster; ci < r.first_cluster + r.record->cluster_count; ++ci)
        {
            if (ci != *last && tracked(v, ci))
            {
                if ((amount > 0 && sum > INT64_MAX - amount) ||
                    (amount < 0 && sum < INT64_MIN - amount))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                sum += amount;
            }
        }
    }
    *total = sum;
    return LITRYN_OK;
}

litryn_result litryn_fixed_tracking_cluster(const litryn_line_compose_view *v, size_t cluster,
                                            size_t last, litryn_layout_unit *out)
{
    if (!v || !out || cluster >= v->cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_line_compose_run *r =
        litryn_line_compose_run_at(v, litryn_line_compose_cluster_at(v, cluster).run).record;
    *out = 0;
    if (cluster == last || !litryn_fixed_tracking_asked(r) || !tracked(v, cluster))
    {
        return LITRYN_OK;
    }
    return litryn_fixed_tracking_amount(&r->key, out);
}

#define TRY_STATUS(call) \
    do \
    { \
        const litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A cluster's design advance, its glyphs' x advances summed (32-bit advances: a cluster's few
 * cannot overflow). */
static int64_t cluster_design(const litryn_line_compose_view *v, size_t cluster)
{
    const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, cluster);
    const litryn_glyph_span glyphs = litryn_line_compose_glyphs(v, c.first_glyph);
    int64_t sum = 0;
    for (size_t g = 0; g < c.glyph_count; ++g)
    {
        sum += litryn_glyph_span_at(&glyphs, g).x_advance;
    }
    return sum;
}

/* Whether a space is all the cluster displays. */
static bool space_alone(const litryn_line_compose_view *v, const litryn_line_compose_cluster *c)
{
    const unsigned char *text =
        c->display_length == 1 ? litryn_line_compose_text(v, c->display_start) : NULL;
    return text && *text == 0x20;
}

static bool word_space(const litryn_line_compose_view *v, size_t cluster)
{
    const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, cluster);
    return !litryn_line_compose_run_at(v, c.run).record->tab && space_alone(v, &c);
}

/* Whether a cluster's displayed text all comes from the source as it is. */
static bool original(const litryn_line_compose_view *v, size_t cluster)
{
    const litryn_line_compose_cluster c = litryn_line_compose_cluster_at(v, cluster);
    bool any = false;
    for (size_t i = c.first_mapping; i < c.first_mapping + c.mapping_count; ++i)
    {
        const litryn_line_compose_mapping m = litryn_line_compose_mapping_at(v, i);
        if (m.display_length && m.display_start < c.display_start + c.display_length &&
            m.display_start + m.display_length > c.display_start)
        {
            if (m.origin != LITRYN_LINE_DISCRETIONARY_ORIGINAL)
            {
                return false;
            }
            any = true;
        }
    }
    return any;
}

static litryn_result letter_class(const litryn_line_compose_view *v, size_t cluster,
                                  litryn_desired_class *out)
{
    const litryn_line_compose_cluster cv = litryn_line_compose_cluster_at(v, cluster);
    const litryn_line_compose_cluster *c = &cv;
    const litryn_line_compose_run *r = litryn_line_compose_run_at(v, c->run).record;
    *out = (litryn_desired_class){0};
    if (!r->desired.letter)
    {
        return LITRYN_OK;
    }
    bool eligible = false;
    TRY_STATUS(
        litryn_desired_letter_eligible(&r->key, r->units_per_em, cluster_design(v, cluster),
                                       c->logical_length && c->display_length && !space_alone(v, c),
                                       original(v, cluster), &eligible));
    if (eligible)
    {
        *out = (litryn_desired_class){.face = r->face,
                                      .units_per_em = r->units_per_em,
                                      .size = r->key.size,
                                      .letter = r->desired.letter};
    }
    return LITRYN_OK;
}

litryn_result litryn_desired_cluster(const litryn_line_compose_view *v, size_t cluster,
                                     size_t line_end, bool suppressed, litryn_layout_unit *word,
                                     litryn_layout_unit *letter)
{
    if (!v || !word || !letter || cluster >= v->cluster_count || line_end > v->cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *word = *letter = 0;
    const litryn_line_compose_run *r =
        litryn_line_compose_run_at(v, litryn_line_compose_cluster_at(v, cluster).run).record;
    if (r->desired.word && !suppressed && word_space(v, cluster))
    {
        TRY_STATUS(litryn_desired_space_amount(cluster_design(v, cluster), &r->key, r->units_per_em,
                                               r->desired.word, word));
    }
    if (r->desired.letter && cluster + 1 < line_end)
    {
        litryn_desired_class a;
        TRY_STATUS(letter_class(v, cluster, &a));
        if (a.letter)
        {
            litryn_desired_class z;
            TRY_STATUS(letter_class(v, cluster + 1, &z));
            TRY_STATUS(litryn_desired_pair(&a, &z, letter));
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_desired_line(const litryn_line_compose_view *v, size_t first, size_t end,
                                  size_t suppressed, litryn_layout_unit *out)
{
    if (!v || !out || first > end || end > v->cluster_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = 0;
    int64_t sum = 0;
    for (size_t ci = first; ci < end; ++ci)
    {
        litryn_layout_unit word;
        litryn_layout_unit letter;
        TRY_STATUS(litryn_desired_cluster(v, ci, end, ci >= suppressed, &word, &letter));
        /* Each amount is a few percent of an em at a representable size: the sums stay far from
         * the 64-bit range, but are checked as every width is. */
        if ((word > 0 && sum > INT64_MAX - word) || (word < 0 && sum < INT64_MIN - word))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += word;
        if ((letter > 0 && sum > INT64_MAX - letter) || (letter < 0 && sum < INT64_MIN - letter))
        {
            return LITRYN_ERROR_LIMIT;
        }
        sum += letter;
    }
    *out = sum;
    return LITRYN_OK;
}
