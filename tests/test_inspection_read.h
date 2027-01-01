#ifndef LITRYN_TEST_INSPECTION_READ_H
#define LITRYN_TEST_INSPECTION_READ_H
#include "native_edit.h"
#include "native_edit_capture.h"
#include "native_inspection.h"
#include "text_display.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/* Region i of an inspection, by value; kind 0 (no kind) when i is not one. */
static inline litryn_inspection_region test_region(const litryn_native_inspection *v, size_t i)
{
    litryn_inspection_region r = {0};
    if (litryn_native_inspection_region(v, i, &r) != LITRYN_OK)
    {
        r = (litryn_inspection_region){0};
    }
    return r;
}

/* How many regions say a character stands in there (litryn_inspection_region.stands_in). */
static inline size_t test_stand_ins(const litryn_native_inspection *v)
{
    litryn_inspection_view view;
    litryn_inspection_work work;
    size_t said = 0;
    if (litryn_native_inspection_get(v, &view, &work) == LITRYN_OK)
    {
        for (size_t i = 0; i < view.region_count; ++i)
        {
            said += test_region(v, i).stands_in;
        }
    }
    return said;
}

/* Cell i of an editing index, by value; navigation group SIZE_MAX when i is not one. */
static inline litryn_native_edit_cell test_cell(const litryn_native_edit *v, size_t i)
{
    litryn_native_edit_cell c = {0};
    if (litryn_native_edit_read_cell(v, i, &c) != LITRYN_OK)
    {
        c = (litryn_native_edit_cell){.navigation_group = SIZE_MAX};
    }
    return c;
}

/* Stop i's source in an editing capture, by value; position SIZE_MAX when i is not one. */
static inline litryn_native_edit_source test_stop_source(const litryn_native_edit_capture *c,
                                                         size_t i)
{
    litryn_native_edit_source_reader r = {.capture = c};
    litryn_native_edit_source s = {SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    if (litryn_native_edit_source_read(&r, i, &s) != LITRYN_OK)
    {
        s = (litryn_native_edit_source){SIZE_MAX, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    }
    return s;
}

/* Whether two captures' first `count` stop sources are equal, stop by stop, each holding at least
 * that many. */
static inline bool test_sources_equal(const litryn_native_edit_capture *a,
                                      const litryn_native_edit_capture *b, size_t count)
{
    if (a->stop_count < count || b->stop_count < count)
    {
        return false;
    }
    litryn_native_edit_source_reader x = {.capture = a};
    litryn_native_edit_source_reader y = {.capture = b};
    for (size_t i = 0; i < count; ++i)
    {
        litryn_native_edit_source p;
        litryn_native_edit_source q;
        if (litryn_native_edit_source_read(&x, i, &p) != LITRYN_OK ||
            litryn_native_edit_source_read(&y, i, &q) != LITRYN_OK || p.position != q.position ||
            p.affinity != q.affinity)
        {
            return false;
        }
    }
    return true;
}

/* All cells of an editing index as one array, for oracles that walk them flat; free() it. */
static inline litryn_native_edit_cell *test_cells_copy(const litryn_native_edit *v, size_t count)
{
    litryn_native_edit_cell *c = count ? malloc(count * sizeof(*c)) : NULL;
    for (size_t i = 0; c && i < count; ++i)
    {
        c[i] = test_cell(v, i);
    }
    return c;
}

/* Contributor i of an inspection; SIZE_MAX when i is not one. */
static inline size_t test_contributor(const litryn_native_inspection *v, size_t i)
{
    size_t c = SIZE_MAX;
    if (litryn_native_inspection_contributor(v, i, &c) != LITRYN_OK)
    {
        c = SIZE_MAX;
    }
    return c;
}

/* Whether two inspections hold equal regions, read through each one's segments. */
static inline bool test_regions_equal(const litryn_native_inspection *a,
                                      const litryn_native_inspection *b, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_inspection_region x = test_region(a, i);
        const litryn_inspection_region y = test_region(b, i);
        if (!x.kind || x.left != y.left || x.top != y.top || x.right != y.right ||
            x.bottom != y.bottom || x.cluster != y.cluster || x.page != y.page ||
            x.line != y.line || x.first_contributor != y.first_contributor ||
            x.contributor_count != y.contributor_count || x.kind != y.kind ||
            x.ordinary != y.ordinary || x.layout_generated != y.layout_generated ||
            x.direct_source != y.direct_source || x.stands_in != y.stands_in ||
            x.edit_state != y.edit_state || x.edit_target != y.edit_target)
        {
            return false;
        }
    }
    return true;
}

/* Line `line`'s reading order in a framed inspection; SIZE_MAX when it has none. */
static inline size_t test_inspection_order(const litryn_native_inspection *v, size_t line)
{
    size_t page = 0;
    litryn_line_box box;
    return litryn_native_inspection_line_box(v, line, &page, &box) == LITRYN_OK ? box.order
                                                                                : SIZE_MAX;
}

/* An inspection's descriptors with no regions or contributors, to create one without them. */
static inline litryn_inspection_descriptors
test_descriptors_without_records(const litryn_inspection_view *v)
{
    return (litryn_inspection_descriptors){.identity = v->identity,
                                           .pages = v->pages,
                                           .lines = v->lines,
                                           .clusters = v->clusters,
                                           .component_count = v->component_count,
                                           .edit_target_count = v->edit_target_count,
                                           .page_boxes = v->page_boxes,
                                           .framed = v->framed,
                                           .rows = v->rows};
}

/* Two display records equal field by field (a struct's padding is no part of its value). */
static inline bool test_glyphs_equal(const litryn_glyph_geometry_glyph *a,
                                     const litryn_glyph_geometry_glyph *b)
{
    return a->face.value == b->face.value && a->inline_origin == b->inline_origin &&
           a->block_origin == b->block_origin && a->inline_advance == b->inline_advance &&
           a->block_advance == b->block_advance &&
           a->horizontal_scale_numerator == b->horizontal_scale_numerator &&
           a->horizontal_scale_denominator == b->horizontal_scale_denominator &&
           a->source_glyph == b->source_glyph && a->source_cluster == b->source_cluster &&
           a->page == b->page && a->line == b->line && a->cluster == b->cluster &&
           a->glyph == b->glyph;
}

static inline bool test_draws_equal(const litryn_text_draw *a, const litryn_text_draw *b)
{
    return a->style == b->style && test_glyphs_equal(&a->geometry, &b->geometry);
}

static inline bool test_clusters_equal(const litryn_text_display_cluster *a,
                                       const litryn_text_display_cluster *b)
{
    const litryn_glyph_geometry_cluster *x = &a->geometry;
    const litryn_glyph_geometry_cluster *y = &b->geometry;
    return x->inline_start == y->inline_start && x->shape_advance == y->shape_advance &&
           x->word_space_delta == y->word_space_delta && x->tracking_delta == y->tracking_delta &&
           x->fixed_tracking == y->fixed_tracking && x->inline_end == y->inline_end &&
           x->source_cluster == y->source_cluster && x->page == y->page && x->line == y->line &&
           x->visual_ordinal == y->visual_ordinal && x->first_glyph == y->first_glyph &&
           x->glyph_count == y->glyph_count && x->suppressed == y->suppressed &&
           x->display_empty == y->display_empty && a->logical_start == b->logical_start &&
           a->text_start == b->text_start && a->logical_length == b->logical_length &&
           a->first_mapping == b->first_mapping && a->mapping_count == b->mapping_count &&
           a->text_length == b->text_length && a->level == b->level && a->direction == b->direction;
}
#endif
