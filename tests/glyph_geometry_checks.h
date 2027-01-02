#ifndef LITRYN_TEST_GLYPH_GEOMETRY_CHECKS_H
#define LITRYN_TEST_GLYPH_GEOMETRY_CHECKS_H
#include "glyph_geometry.h"

/* Independent small-number oracle: fixtures keep all products within int64.
 * It deliberately does not call either production layout scaling helper. */
/* Record number k of a view whose pages are built, whole: found in the line holding it. */
static size_t geometry_holder(const litryn_glyph_geometry_view *v, size_t k, bool glyphs)
{
    size_t low = 0;
    size_t high = v->line_count;
    while (high - low > 1)
    {
        const size_t mid = low + (high - low) / 2;
        const size_t first = glyphs ? v->lines[mid].first_glyph : v->lines[mid].first_cluster;
        if (first <= k)
        {
            low = mid;
        }
        else
        {
            high = mid;
        }
    }
    while (low && (glyphs ? v->lines[low].glyph_count : v->lines[low].cluster_count) == 0)
    {
        --low; /* An empty line numbered at the record's holder. */
    }
    return low;
}

static litryn_glyph_geometry_cluster geometry_cluster(const litryn_glyph_geometry_view *v, size_t k)
{
    return litryn_glyph_geometry_cluster_at(v, geometry_holder(v, k, false), k);
}

static litryn_glyph_geometry_glyph geometry_glyph(const litryn_glyph_geometry_view *v, size_t k)
{
    return litryn_glyph_geometry_glyph_at(v, geometry_holder(v, k, true), k);
}

static int64_t geometry_round(int64_t value, uint64_t n, uint64_t d)
{
    bool negative = value < 0;
    uint64_t a = (uint64_t)(negative ? -value : value) * n;
    uint64_t q = a / d;
    uint64_t r = a % d;
    if (r > d - r || (r == d - r && (q & 1)))
        ++q;
    return negative ? -(int64_t)q : (int64_t)q;
}

static int64_t geometry_transform(int64_t d, int64_t size, uint32_t upem, int orientation,
                                  uint64_t n, uint64_t den)
{
    return geometry_round(orientation * geometry_round(d, (uint64_t)size, upem), n, den);
}

/* Whether a composed cluster takes fixed letter spacing where its line goes on: not a word space,
 * a tab or a drop cap, and some glyph advance. */
static bool geometry_tracked(const litryn_line_compose_view *cv, size_t ci)
{
    const litryn_line_compose_cluster c_value = litryn_line_compose_cluster_at(cv, ci),
                                      *c = &c_value;
    const litryn_line_compose_run *r = &cv->runs[c->run];
    if (r->tab || r->drop_cap ||
        (c->display_length == 1 && cv->display_utf8[c->display_start] == ' '))
        return false;
    int64_t sum = 0;
    for (size_t g = 0; g < c->glyph_count; ++g)
        sum += litryn_line_compose_glyph_at(cv, c->first_glyph + g).x_advance;
    return sum != 0;
}

/* A cluster's fixed letter spacing, from its run's em and size: none for its line's last tracked
 * cluster. */
static int64_t geometry_fixed(const litryn_line_compose_view *cv, size_t ci)
{
    const litryn_line_compose_cluster c_value = litryn_line_compose_cluster_at(cv, ci),
                                      *c = &c_value;
    const litryn_line_compose_run *r = &cv->runs[c->run];
    if (!r->key.tracking.numerator || !geometry_tracked(cv, ci))
        return 0;
    bool later = false;
    for (size_t k = ci + 1; k < cv->cluster_count && !later; ++k)
        later = cv->runs[litryn_line_compose_cluster_at(cv, k).run].line == r->line &&
                geometry_tracked(cv, k);
    if (!later)
        return 0;
    int64_t size = geometry_round((int64_t)r->key.size.absolute.numerator, UINT64_C(4294967296),
                                  r->key.size.absolute.denominator);
    int64_t amount = geometry_round(size, r->key.tracking.numerator, r->key.tracking.denominator);
    return r->key.tracking.negative ? -amount : amount;
}

static bool geometry_oracle(const litryn_glyph_geometry_view *v, const litryn_line_compose_view *cv,
                            const litryn_justification_view *j, const litryn_font_expansion_view *e,
                            const litryn_tracking_view *t, size_t position_scales)
{
    litryn_tracking_reader tracked = {.view = t};
    CHECK(v->line_count == cv->line_count && v->cluster_count == cv->cluster_count);
    size_t cluster_count = 0;
    size_t glyph_count = 0;
    size_t scales = 0;
    for (size_t li = 0; li < v->line_count; ++li)
    {
        const litryn_glyph_geometry_line *line = &v->lines[li];
        const litryn_line_compose_line lower_at =
            litryn_line_compose_line_at(cv, line->composition_line);
        const litryn_line_compose_line *lower = &lower_at;
        CHECK(line->first_cluster == cluster_count && line->first_glyph == glyph_count);
        int64_t pen = 0;
        for (size_t vi = 0; vi < line->cluster_count; ++vi)
        {
            size_t ci = litryn_line_compose_visual_at(cv, lower->first_visual_cluster + vi);
            const litryn_line_compose_cluster cl_value = litryn_line_compose_cluster_at(cv, ci),
                                              *cl = &cl_value;
            const litryn_line_compose_run *run = &cv->runs[cl->run];
            const litryn_glyph_geometry_cluster *out =
                &(litryn_glyph_geometry_cluster[1]){geometry_cluster(v, cluster_count)}[0];
            bool suppressed = false;
            int64_t word = 0;
            int64_t track_delta = 0;
            for (size_t a = 0; a < j->adjustment_count; ++a)
            {
                const litryn_spacing_adjustment *adj = &j->adjustments[a];
                if (adj->line != li || ci < adj->cluster || ci - adj->cluster >= adj->cluster_count)
                    continue;
                if (adj->kind == LITRYN_SPACING_LINE_END_SUPPRESSION)
                    suppressed = true;
                else
                    word = adj->advance_delta;
            }
            for (size_t a = 0; a < t->adjustment_count; ++a)
                if (t->adjustments[a].line == li && t->adjustments[a].left_cluster == ci)
                    track_delta = t->adjustments[a].advance_delta;
            uint64_t num = 1;
            uint64_t den = 1;
            for (size_t a = 0; a < e->adjustment_count; ++a)
                if (e->adjustments[a].line == li &&
                    e->adjustments[a].measurement_fragment == run->measurement_fragment)
                {
                    num = e->adjustments[a].scale_numerator;
                    den = e->adjustments[a].scale_denominator;
                }
            int64_t sum = 0;
            int64_t prefix = 0;
            int64_t yprefix = 0;
            /* Reconstruct this fragment independently by scanning logical clusters. */
            for (size_t k = 0; k < cv->cluster_count; ++k)
            {
                const litryn_line_compose_cluster other_value =
                                                      litryn_line_compose_cluster_at(cv, k),
                                                  *other = &other_value;
                const litryn_line_compose_run *rr = &cv->runs[other->run];
                if (rr->line != li || rr->measurement_fragment != run->measurement_fragment)
                    continue;
                bool skip = false;
                for (size_t a = 0; a < j->adjustment_count; ++a)
                {
                    const litryn_spacing_adjustment *adj = &j->adjustments[a];
                    if (adj->line == li && adj->kind == LITRYN_SPACING_LINE_END_SUPPRESSION &&
                        k >= adj->cluster && k - adj->cluster < adj->cluster_count)
                        skip = true;
                }
                if (skip)
                    continue;
                for (size_t g = 0; g < other->glyph_count; ++g)
                {
                    size_t gi = other->first_glyph + g;
                    sum += litryn_line_compose_glyph_at(cv, gi).x_advance;
                    if (k < ci)
                        prefix += litryn_line_compose_glyph_at(cv, gi).x_advance;
                    /* The shaper sets a right-to-left fragment from its last cluster. */
                    if (run->shaping_direction == LITRYN_TYPESETTING_RTL ? k > ci : k < ci)
                        yprefix += litryn_line_compose_glyph_at(cv, gi).y_advance;
                }
            }
            /* Fixture lengths are exact nonnegative rationals with zero em. */
            int64_t size = geometry_round((int64_t)run->key.size.absolute.numerator,
                                          UINT64_C(4294967296), run->key.size.absolute.denominator);
            int orientation = geometry_round(sum, (uint64_t)size, run->units_per_em) < 0 ? -1 : 1;
            int64_t before =
                geometry_transform(prefix, size, run->units_per_em, orientation, num, den);
            int64_t shape = 0;
            const int64_t fixed = geometry_fixed(cv, ci);
            CHECK(out->source_cluster == ci && out->line == li && out->visual_ordinal == vi &&
                  out->inline_start == pen && out->suppressed == suppressed &&
                  out->fixed_tracking == fixed);
            /* A right-to-left cluster's spacing stands before its glyphs. */
            const int64_t glyph_pen = pen + ((run->level & 1u) ? fixed : 0);
            CHECK(out->first_glyph == glyph_count);
            if (!suppressed && cl->display_length)
            {
                /* The fragment supplied the inline boundary. The block pen starts at zero. */
                scales += yprefix != 0;
                for (size_t g = 0; g < cl->glyph_count; ++g)
                {
                    size_t gi = cl->first_glyph + g;
                    const litryn_typesetting_glyph in_value = litryn_line_compose_glyph_at(cv, gi),
                                                   *in = &in_value;
                    const litryn_glyph_geometry_glyph *glyph =
                        &(litryn_glyph_geometry_glyph[1]){geometry_glyph(v, glyph_count++)}[0];
                    scales += in->x_offset != 0;
                    scales += in->y_offset != 0;
                    scales += in->x_advance != 0;
                    scales += in->y_advance != 0;
                    int64_t xorigin = geometry_transform(prefix + in->x_offset, size,
                                                         run->units_per_em, orientation, num, den) -
                                      before + glyph_pen;
                    int64_t yorigin =
                        line->baseline -
                        geometry_round(yprefix + in->y_offset, (uint64_t)size, run->units_per_em);
                    int64_t xadvance =
                        geometry_transform(prefix + in->x_advance, size, run->units_per_em,
                                           orientation, num, den) -
                        geometry_transform(prefix, size, run->units_per_em, orientation, num, den);
                    int64_t yadvance =
                        geometry_round(yprefix, (uint64_t)size, run->units_per_em) -
                        geometry_round(yprefix + in->y_advance, (uint64_t)size, run->units_per_em);
                    CHECK(glyph->source_glyph == gi && glyph->source_cluster == ci &&
                          glyph->glyph == in->glyph && glyph->face.value == run->face.value);
                    CHECK(glyph->cluster == cluster_count && glyph->page == line->page &&
                          glyph->line == li);
                    CHECK(glyph->inline_origin == xorigin && glyph->block_origin == yorigin &&
                          glyph->inline_advance == xadvance && glyph->block_advance == yadvance);
                    CHECK(glyph->horizontal_scale_numerator == num &&
                          glyph->horizontal_scale_denominator == den);
                    prefix += in->x_advance;
                    yprefix += in->y_advance;
                    shape += xadvance;
                }
                CHECK(out->glyph_count == cl->glyph_count);
            }
            else
                CHECK(!out->glyph_count);
            CHECK(out->shape_advance == shape && out->word_space_delta == word &&
                  out->tracking_delta == track_delta);
            pen += shape + word + track_delta + fixed;
            CHECK(out->inline_end == pen);
            ++cluster_count;
        }
        CHECK(pen == litryn_tracking_line_at(&tracked, li).final_advance &&
              pen == line->logical_inline_advance);
    }
    CHECK(cluster_count == v->cluster_count && glyph_count == v->glyph_count);
    CHECK(scales == position_scales);
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &v->pages[p];
        CHECK(page->input_page == p && page->blank == !page->line_count);
        if (page->blank)
            CHECK(!page->glyph_count && !page->cluster_count);
    }
    return true;
}

static uint64_t geometry_fingerprint(const litryn_glyph_geometry_view *v,
                                     const litryn_glyph_geometry_work *w)
{
    uint64_t h = UINT64_C(14695981039346656037);
#define V(x) h = hash(h, (uint64_t)(x))
#define F(x) V(r->x)
    V(v->page_count);
    V(v->line_count);
    V(v->cluster_count);
    V(v->glyph_count);
    for (size_t i = 0; i < v->page_count; ++i)
    {
        const litryn_glyph_geometry_page *r = &v->pages[i];
        F(input_page);
        F(first_line);
        F(line_count);
        F(first_cluster);
        F(cluster_count);
        F(first_glyph);
        F(glyph_count);
        F(block_extent);
        F(blank);
        F(overfull);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_glyph_geometry_line *r = &v->lines[i];
        F(input_line);
        F(composition_line);
        F(page);
        F(paragraph);
        F(baseline);
        F(logical_inline_advance);
        F(optical_inline_advance);
        F(left_protrusion);
        F(right_protrusion);
        F(first_cluster);
        F(cluster_count);
        F(first_glyph);
        F(glyph_count);
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_glyph_geometry_cluster *r =
            &(litryn_glyph_geometry_cluster[1]){geometry_cluster(v, i)}[0];
        F(source_cluster);
        F(page);
        F(line);
        F(visual_ordinal);
        F(inline_start);
        F(shape_advance);
        F(word_space_delta);
        F(tracking_delta);
        if (r->fixed_tracking)
        {
            /* Fixed letter spacing; untracked fixtures keep their earlier fingerprints. */
            F(fixed_tracking);
        }
        F(inline_end);
        F(suppressed);
        F(display_empty);
        F(first_glyph);
        F(glyph_count);
    }
    for (size_t i = 0; i < v->glyph_count; ++i)
    {
        const litryn_glyph_geometry_glyph *r =
            &(litryn_glyph_geometry_glyph[1]){geometry_glyph(v, i)}[0];
        F(source_glyph);
        F(source_cluster);
        F(page);
        F(line);
        F(cluster);
        F(glyph);
        F(face.value);
        F(inline_origin);
        F(block_origin);
        F(inline_advance);
        F(block_advance);
        F(horizontal_scale_numerator);
        F(horizontal_scale_denominator);
    }
#undef F
#define W(x) V(w->x)
    W(pages);
    W(lines);
    W(visual_clusters);
    W(effective_clusters);
    W(suppressed_clusters);
    W(empty_display_clusters);
    W(measurement_fragments);
    W(expanded_fragments);
    W(glyphs);
    W(suppressed_glyphs);
    W(spacing_adjustments);
    W(expansion_adjustments);
    W(tracking_adjustments);
    W(backtracking_clusters);
    W(peak_clusters_per_line);
    W(peak_glyphs_per_line);
#undef W
#undef V
    return h;
}
#endif
