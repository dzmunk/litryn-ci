#ifndef LITRYN_TEST_CHANGED_GLYPHS_H
#define LITRYN_TEST_CHANGED_GLYPHS_H
#include "line_compose.h"

/* Records of a small composition that a test changes, which no shaping holds. */
typedef struct changed_glyphs
{
    litryn_typesetting_packed packed;
    litryn_typesetting_cluster clusters[64];
    litryn_typesetting_glyph glyphs[64];
} changed_glyphs;

/* Has the runs that read their records from shaping read copies of them in `out`, which lives as
 * long as the composition is read. False when they do not fit. */
static inline bool change_glyphs(const litryn_line_compose_view *v, changed_glyphs *out)
{
    memcpy(out->packed.columns, litryn_typesetting_array_columns, sizeof(out->packed.columns));
    for (unsigned f = LITRYN_GLYPH_ID; f < LITRYN_TYPESETTING_FIELDS; ++f)
    {
        out->packed.columns[f].at +=
            (litryn_u32)(f < LITRYN_CLUSTER_RUN ? offsetof(changed_glyphs, glyphs)
                                                : offsetof(changed_glyphs, clusters));
    }
    size_t cluster = 0;
    size_t glyph = 0;
    for (size_t i = 0; i < v->run_count; ++i)
    {
        litryn_line_compose_run *run =
            (litryn_line_compose_run *)litryn_line_compose_run_at(v, i).record;
        if (!run->shape)
        {
            continue;
        }
        if (run->cluster_count > 64 - cluster || run->glyph_count > 64 - glyph)
        {
            return false;
        }
        const litryn_glyph_span glyphs = litryn_line_compose_shape_glyphs(run, 0);
        for (size_t k = 0; k < run->cluster_count; ++k)
        {
            out->clusters[cluster + k] = litryn_line_compose_shape_cluster(run, k);
        }
        for (size_t k = 0; k < run->glyph_count; ++k)
        {
            out->glyphs[glyph + k] = litryn_glyph_span_at(&glyphs, k);
        }
        run->shape = &out->packed;
        run->shape_cluster = (litryn_u32)cluster;
        run->shape_glyph = (litryn_u32)glyph;
        cluster += run->cluster_count;
        glyph += run->glyph_count;
    }
    return true;
}

/* Glyph i of such a composition. */
static inline litryn_typesetting_glyph *changed_glyph(const litryn_line_compose_view *v, size_t i)
{
    const litryn_glyph_span g = litryn_line_compose_glyphs(v, i);
    return (litryn_typesetting_glyph *)(void *)(g.bytes + g.columns[LITRYN_GLYPH_ID].at) + g.first;
}
#endif
