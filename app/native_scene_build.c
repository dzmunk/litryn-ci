/* A scene built from the graph page by page, with its indexes and links, and its lifetime. */
#include "glyph_geometry.h"
#include "library.h"
#include "native_scene_internal.h"
#include "native_semantics.h"
#include "page_geometry.h"
#include <string.h>

/* A turned cell taken into the scene and its bend. */
typedef struct scene_bent
{
    size_t cell;
    litryn_native_edit_bend bend;
} scene_bent;

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_native_scene *s = user;
    if (size > s->limits.storage_bytes - s->live)
    {
        s->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(s->caller, size, alignment, &p) != LITRYN_OK)
    {
        return NULL;
    }
    s->live += size;
    if (s->live > s->peak)
    {
        s->peak = s->live;
    }
    return p;
}

static void release(void *user, void *memory, size_t size, size_t alignment)
{
    litryn_native_scene *s = user;
    if (memory)
    {
        s->live -= size;
        litryn_deallocate(s->caller, memory, size, alignment);
    }
}

/* The box a gradient colour of a frame's text spans (LANGUAGE §12 "a gradient spans its object's
 * bounding box"; the text's object is the frame it stands in, as InDesign spans a text frame):
 * the frame's box materialized as its own paint's rectangle is, or a shaped frame's outline
 * bounds where they stand, so the frame's gradient fill and its text's share one span. */
static litryn_result frame_gradient_box(const litryn_publishing_frame *f, litryn_layout_unit out[4])
{
    litryn_publishing_graphic g = {
        .id = "", .page_id = "", .kind = LITRYN_PUBLISHING_RECTANGLE, .shape = SIZE_MAX};
    memcpy(g.lengths, f->lengths, 4 * sizeof(*g.lengths));
    if (f->shaped)
    {
        const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
        g.lengths[LITRYN_PUBLISHING_WIDTH] = g.lengths[LITRYN_PUBLISHING_HEIGHT] = one;
    }
    const litryn_publishing_corner square = {0};
    litryn_publishing_graphic_box box;
    if (litryn_publishing_graphic_materialize(&g, &square, &box) != LITRYN_OK)
    {
        /* No box of its own (none collapses for a frame that sets text): no span. */
        memset(out, 0, 4 * sizeof(*out));
        return LITRYN_OK;
    }
    out[0] = box.left;
    out[1] = box.top;
    out[2] = f->shaped ? box.left + f->shape_box[2] : box.right;
    out[3] = f->shaped ? box.top + f->shape_box[3] : box.bottom;
    if (f->shaped)
    {
        out[0] += f->shape_box[0];
        out[1] += f->shape_box[1];
    }
    return LITRYN_OK;
}

static bool line_less(const litryn_native_scene_line *a, const litryn_native_scene_line *b)
{
    if (a->page != b->page)
    {
        return a->page < b->page;
    }
    if (a->paint != b->paint)
    {
        return a->paint < b->paint;
    }
    return a->owner.local < b->owner.local;
}

static litryn_result sift(litryn_native_scene *s, size_t root, size_t count)
{
    litryn_native_scene_line *lines = s->lines.data;
    while (root < count / 2)
    {
        TRY(charge(s, 2));
        size_t at = 2 * root + 1;
        if (at + 1 < count && line_less(&lines[at], &lines[at + 1]))
        {
            ++at;
        }
        if (!line_less(&lines[root], &lines[at]))
        {
            break;
        }
        const litryn_native_scene_line swap = lines[root];
        lines[root] = lines[at];
        lines[at] = swap;
        root = at;
    }
    return LITRYN_OK;
}

/* Scene line i (story line `local` of c) takes c's inspection regions on that line, renumbered. */
static litryn_result take_regions(litryn_native_scene *s, child *c, size_t i, size_t local,
                                  size_t cluster, litryn_vector *regions,
                                  litryn_vector *contributors)
{
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(&c->display, local);
    while (c->region < c->inspection.region_count)
    {
        litryn_inspection_region r;
        TRY(litryn_native_inspection_region(c->owner->inspection, c->region, &r));
        if (r.line != local)
        {
            break;
        }
        ++c->region;
        TRY(charge(s, 1));
        if (i >= UINT32_MAX || contributors->length >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT; /* Past the regions' 32-bit width. */
        }
        r.line = (litryn_u32)i;
        if (r.cluster != SIZE_MAX)
        {
            REQUIRE(r.cluster >= line.first_cluster &&
                    r.cluster - line.first_cluster < line.cluster_count);
            r.cluster = cluster + r.cluster - line.first_cluster;
        }
        if (r.edit_state == LITRYN_INSPECTION_EDIT_TARGET)
        {
            r.edit_target += c->targets;
        }
        const size_t first = r.first_contributor;
        r.first_contributor = (litryn_u32)contributors->length;
        for (size_t k = 0; k < r.contributor_count; ++k)
        {
            TRY(charge(s, 1));
            size_t value;
            TRY(litryn_native_inspection_contributor(c->owner->inspection, first + k, &value));
            value += c->components;
            TRY(litryn_vector_append(contributors, &value, 1));
        }
        TRY(litryn_vector_append(regions, &r, 1));
    }
    return LITRYN_OK;
}

/* The bends of cells [first, end) the scene took (s->bent), a bend per cell, or NULL when none of
 * them is bent; freed by the caller, end - first entries. */
static litryn_result scene_bends(litryn_native_scene *s, size_t first, size_t end,
                                 litryn_native_edit_bend **out)
{
    *out = NULL;
    const scene_bent *bent = s->bent.data;
    size_t k = 0;
    while (k < s->bent.length && bent[k].cell < first)
    {
        ++k;
    }
    if (k == s->bent.length || bent[k].cell >= end)
    {
        return LITRYN_OK;
    }
    if (end - first > SIZE_MAX / sizeof(litryn_native_edit_bend))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_native_edit_bend *b = NULL;
    TRY(litryn_allocate(s->allocator, (end - first) * sizeof(*b), _Alignof(litryn_native_edit_bend),
                        (void **)&b));
    memset(b, 0, (end - first) * sizeof(*b));
    for (; k < s->bent.length && bent[k].cell < end; ++k)
    {
        b[bent[k].cell - first] = bent[k].bend;
    }
    *out = b;
    return LITRYN_OK;
}

/* Scene line i (story line `local` of c) takes c's editing cells on that line, renumbered. */
static litryn_result take_cells(litryn_native_scene *s, child *c, size_t story, size_t i,
                                size_t local, size_t cluster, litryn_vector *cells)
{
    const litryn_glyph_geometry_line line = litryn_text_display_line_at(&c->display, local);
    while (c->cell < c->edit.count)
    {
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read_cell(c->owner->interaction.geometry, c->cell, &cell));
        if (cell.line != local)
        {
            break;
        }
        TRY(charge(s, 1));
        if (cell.bent)
        {
            scene_bent bent = {.cell = cells->length};
            TRY(litryn_native_edit_bend_get(c->owner->interaction.geometry, c->cell, &bent.bend));
            TRY(litryn_vector_append(&s->bent, &bent, 1));
        }
        const litryn_native_scene_ref ref = {story, c->cell++};
        if (i >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT; /* Past the cells' 32-bit width. */
        }
        cell.line = (litryn_u32)i;
        cell.target += c->targets;
        REQUIRE(cell.navigation_group < c->owner->edits.authorities.length);
        cell.navigation_group += c->groups;
        if (cell.cluster != SIZE_MAX)
        {
            REQUIRE(cell.cluster >= line.first_cluster &&
                    cell.cluster - line.first_cluster < line.cluster_count);
            cell.cluster = cluster + cell.cluster - line.first_cluster;
        }
        TRY(litryn_vector_append(cells, &cell, 1));
        TRY(litryn_vector_append(&s->cells, &ref, 1));
    }
    return LITRYN_OK;
}

/* The editing index's page chunks, when its orders are implicit (PUBLISHING
 * "Proportionate updates"): each story whose lines on the page stay together and in order
 * contributes its own chunks, placed with the story's bases. Interleaved or reordered lines
 * are read and renumbered into new chunks. Inspection regions follow the same runs. Both
 * assemblies check the placements and seams. */
typedef struct page_parts
{
    litryn_vector segments, sources, from, built;
    litryn_vector regions, regions_built;      /* The inspection's segments and the chunks made. */
    litryn_vector region_sources, region_from; /* Per segment, its story's inspection, or NULL. */
    size_t region_count, contributor_count;
} page_parts;

static void page_parts_destroy(page_parts *q)
{
    const litryn_native_edit_chunk *const *made = q->built.data;
    for (size_t j = 0; j < q->built.length; ++j)
    {
        litryn_native_edit_chunk_release(made[j]);
    }
    const litryn_inspection_chunk *const *kept = q->regions_built.data;
    for (size_t j = 0; j < q->regions_built.length; ++j)
    {
        litryn_inspection_chunk_release(kept[j]);
    }
    litryn_vector_destroy(&q->regions_built);
    litryn_vector_destroy(&q->region_sources);
    litryn_vector_destroy(&q->region_from);
    litryn_vector_destroy(&q->regions);
    litryn_vector_destroy(&q->built);
    litryn_vector_destroy(&q->from);
    litryn_vector_destroy(&q->sources);
    litryn_vector_destroy(&q->segments);
}

static litryn_result add_segment(page_parts *q, litryn_native_edit_segment g,
                                 const litryn_native_edit *source, size_t from, size_t *at)
{
    g.first_cell = *at;
    *at += g.count;
    TRY(litryn_vector_append(&q->segments, &g, 1));
    TRY(litryn_vector_append(&q->sources, &source, 1));
    return litryn_vector_append(&q->from, &from, 1);
}

static litryn_result add_regions(page_parts *q, litryn_inspection_segment g,
                                 const litryn_native_inspection *source, size_t from)
{
    g.first_region = q->region_count;
    g.first_contributor = q->contributor_count;
    q->region_count += g.region_count;
    q->contributor_count += g.contributor_count;
    TRY(litryn_vector_append(&q->region_sources, &source, 1));
    TRY(litryn_vector_append(&q->region_from, &from, 1));
    return litryn_vector_append(&q->regions, &g, 1);
}

/* The story's inspection chunk for this page, when it has regions here and they are the next
 * ones it gives. */
static litryn_result story_regions(litryn_native_scene *s, child *c, size_t page,
                                   litryn_inspection_segment *g, bool *found)
{
    *found = false;
    if (!c->owner->inspection)
    {
        return LITRYN_OK;
    }
    litryn_inspection_view v;
    litryn_inspection_work w;
    TRY(litryn_native_inspection_get(c->owner->inspection, &v, &w));
    while (c->inspection_segment < v.segment_count)
    {
        TRY(charge(s, 1));
        TRY(litryn_native_inspection_segment(c->owner->inspection, c->inspection_segment, g));
        if (g->page >= page)
        {
            *found = g->page == page && g->first_region == c->region;
            return LITRYN_OK;
        }
        ++c->inspection_segment;
    }
    return LITRYN_OK;
}

static litryn_result by_page(litryn_native_scene *s, child *children,
                             litryn_native_scene_line *lines, size_t line_count,
                             litryn_vector *regions, litryn_vector *contributors,
                             litryn_vector *boxes, litryn_vector *cells, page_parts *q,
                             size_t *clusters, size_t *cell_total)
{
    size_t cluster = 0;
    size_t at = 0;
    for (size_t i = 0; i < line_count;)
    {
        const size_t story = lines[i].owner.story;
        child *c0 = &children[story];
        const size_t page = litryn_text_display_line_page(&c0->display, lines[i].owner.local);
        size_t end = i + 1;
        /* A chunk can cover any of this story's lines here. Take it only for the
         * whole story on this page, even if another story paints between two frames. */
        const litryn_glyph_geometry_page held = litryn_text_display_page_at(&c0->display, page);
        const litryn_glyph_geometry_page *part = &held;
        bool run = part->first_line == lines[i].owner.local;
        for (; end < line_count && lines[end].owner.story == story; ++end)
        {
            const size_t local = lines[end].owner.local;
            const litryn_glyph_geometry_line line =
                litryn_text_display_line_at(&c0->display, local);
            if (line.page != page)
            {
                break;
            }
            const size_t previous = lines[end - 1].owner.local;
            const litryn_glyph_geometry_line before =
                litryn_text_display_line_at(&c0->display, previous);
            run = run && local == previous + 1 &&
                  line.first_cluster == before.first_cluster + before.cluster_count;
        }
        run = run && part->line_count == end - i;
        bool single = run && c0->owner->interaction.geometry != NULL;
        /* The story's chunks for this page, when it has cells and regions here. */
        litryn_inspection_segment regions_of = {0};
        bool regions_found = false;
        if (run)
        {
            TRY(story_regions(s, c0, page, &regions_of, &regions_found));
        }
        litryn_native_edit_segment g = {0};
        bool found = false;
        if (single)
        {
            litryn_native_edit_view v;
            TRY(litryn_native_edit_get(c0->owner->interaction.geometry, &v));
            while (c0->segment < v.segment_count)
            {
                TRY(charge(s, 1));
                TRY(litryn_native_edit_segment_get(c0->owner->interaction.geometry, c0->segment,
                                                   &g));
                if (g.page >= page)
                {
                    found = g.page == page && g.first_cell == c0->cell;
                    break;
                }
                ++c0->segment;
            }
            single = found || c0->cell == c0->edit.count || c0->segment == v.segment_count ||
                     g.page != page;
        }
        const size_t first_line = i;
        const size_t first_cluster = cluster;
        const size_t first_cell = cells->length;
        const size_t first_region = regions->length;
        for (; i < end; ++i)
        {
            TRY(charge(s, 1));
            child *c = &children[lines[i].owner.story];
            const size_t local = lines[i].owner.local;
            const litryn_glyph_geometry_line line = litryn_text_display_line_at(&c->display, local);
            litryn_line_box box = litryn_text_display_line_box(&c->display, local);
            box.order += c->reading;
            TRY(litryn_vector_append(boxes, &box, 1));
            lines[i].first_cluster = cluster;
            if (!regions_found)
            {
                TRY(take_regions(s, c, i, local, cluster, regions, contributors));
            }
            if (!single)
            {
                TRY(take_cells(s, c, lines[i].owner.story, i, local, cluster, cells));
            }
            cluster += line.cluster_count;
        }
        /* The story's segments for this page, each placed: one, or several where lines moved
         * onto it. */
        while (regions_found)
        {
            const litryn_glyph_geometry_line top =
                litryn_text_display_line_at(&c0->display, lines[first_line].owner.local);
            litryn_inspection_segment placed = regions_of;
            /* Unsigned arithmetic: each placed base is a number the scene's regions hold. */
            placed.line = regions_of.line - lines[first_line].owner.local + first_line;
            placed.cluster = regions_of.cluster - top.first_cluster + first_cluster;
            placed.component = regions_of.component + c0->components;
            placed.target = regions_of.target + c0->targets;
            c0->region += regions_of.region_count;
            ++c0->inspection_segment;
            TRY(charge(s, 1));
            TRY(add_regions(q, placed, c0->owner->inspection, c0->inspection_segment - 1));
            TRY(story_regions(s, c0, page, &regions_of, &regions_found));
        }
        if (regions->length > first_region) /* Taken a line at a time: none was found. */
        {
            const litryn_inspection_region *taken =
                (const litryn_inspection_region *)regions->data + first_region;
            litryn_inspection_segment built;
            TRY(litryn_inspection_chunk_build(s->allocator, taken, regions->length - first_region,
                                              (const size_t *)contributors->data +
                                                  taken->first_contributor,
                                              taken->first_contributor, &built));
            const litryn_result r = litryn_vector_append(&q->regions_built, &built.chunk, 1);
            if (r != LITRYN_OK)
            {
                litryn_inspection_chunk_release(built.chunk);
                return r;
            }
            TRY(add_regions(q, built, NULL, SIZE_MAX));
        }
        /* The story's editing segments for this page, each placed: one, or several where lines
         * moved onto it. */
        const bool segmented = single && found;
        while (single && found)
        {
            const litryn_glyph_geometry_line top =
                litryn_text_display_line_at(&c0->display, lines[first_line].owner.local);
            litryn_native_edit_segment placed = g;
            /* Unsigned arithmetic: each placed base is a number the scene's cells hold. */
            placed.line = g.line - lines[first_line].owner.local + first_line;
            placed.cluster =
                g.extent.has_clusters ? g.cluster - top.first_cluster + first_cluster : 0;
            placed.target = g.target + c0->targets;
            placed.navigation_group = g.navigation_group + c0->groups;
            TRY(charge(s, 1));
            for (size_t k = 0; k < g.count; ++k)
            {
                const litryn_native_scene_ref ref = {story, c0->cell + k};
                TRY(litryn_vector_append(&s->cells, &ref, 1));
            }
            c0->cell += g.count;
            ++c0->segment;
            TRY(add_segment(q, placed, c0->owner->interaction.geometry, c0->segment - 1, &at));
            litryn_native_edit_view v;
            TRY(litryn_native_edit_get(c0->owner->interaction.geometry, &v));
            found = false;
            if (c0->segment < v.segment_count)
            {
                TRY(litryn_native_edit_segment_get(c0->owner->interaction.geometry, c0->segment,
                                                   &g));
                found = g.page == page && g.first_cell == c0->cell;
            }
        }
        if (!segmented && cells->length > first_cell)
        {
            litryn_native_edit_segment built;
            litryn_native_edit_bend *bends = NULL;
            TRY(scene_bends(s, first_cell, cells->length, &bends));
            const litryn_result made = litryn_native_edit_chunk_build(
                s->allocator, (const litryn_native_edit_cell *)cells->data + first_cell, bends,
                cells->length - first_cell, &built);
            if (bends)
            {
                litryn_deallocate(s->allocator, bends,
                                  (cells->length - first_cell) * sizeof(*bends),
                                  _Alignof(litryn_native_edit_bend));
            }
            TRY(made);
            const litryn_result r = litryn_vector_append(&q->built, &built.chunk, 1);
            if (r != LITRYN_OK)
            {
                litryn_native_edit_chunk_release(built.chunk);
                return r;
            }
            TRY(add_segment(q, built, NULL, SIZE_MAX, &at));
        }
    }
    *clusters = cluster;
    *cell_total = at;
    return LITRYN_OK;
}

/* Releases page lines' references and their vector. */
static void scene_page_lines_release(litryn_vector *pages)
{
    const litryn_page_lines *e = pages->data;
    for (size_t i = 0; i < pages->length; ++i)
    {
        litryn_page_line_boxes_drop(e[i].chunk);
    }
    litryn_vector_destroy(pages);
}

/* Whether the scene's lines [i, end) are one story's whole page, in its order, its boxes the
 * story display's page box chunk: then *e holds that chunk, its orders read after the story's. */
static bool story_page(const child *children, const litryn_native_scene_line *lines, size_t i,
                       size_t end, litryn_page_lines *e)
{
    const child *c = &children[lines[i].owner.story];
    const size_t local = lines[i].owner.local;
    const litryn_text_display_view *d = &c->display;
    if (d->ranked_orders || local >= d->exact_lines)
    {
        return false;
    }
    const litryn_text_display_page_lines *at =
        &d->page_lines[litryn_text_display_line_page(d, local)];
    const litryn_page_line_boxes *chunk = at->chunk ? at->chunk->box_chunk : NULL;
    if (!chunk || at->first_line != local || litryn_page_line_boxes_count(chunk) != end - i)
    {
        return false;
    }
    for (size_t k = i; k < end; ++k)
    {
        if (lines[k].owner.story != lines[i].owner.story || lines[k].owner.local != local + k - i)
        {
            return false;
        }
    }
    *e = (litryn_page_lines){.chunk = chunk,
                             .boxes = litryn_page_line_boxes_at(chunk),
                             .first_line = i,
                             .count = end - i,
                             .order = at->order + c->reading};
    litryn_page_line_boxes_hold(chunk);
    return true;
}

/* Each scene page's lines' boxes, one reference each in `out`: a page whose lines are one story's
 * page holds that story display's box chunk; any other page (several stories' lines) a chunk of
 * its boxes made here. */
static litryn_result scene_page_lines(litryn_native_scene *s, const child *children,
                                      const litryn_native_scene_line *lines, size_t line_count,
                                      const litryn_line_box *boxes, size_t page_count,
                                      litryn_vector *out)
{
    TRY(litryn_vector_init(out, s->allocator, sizeof(litryn_page_lines),
                           _Alignof(litryn_page_lines)));
    litryn_result r = litryn_vector_reserve_exact(out, page_count ? page_count : 1);
    litryn_page_lines *e = out->data;
    size_t i = 0;
    for (size_t p = 0; r == LITRYN_OK && p < page_count; ++p)
    {
        size_t end = i;
        while (end < line_count && boxes[end].page == p)
        {
            ++end;
        }
        e[p] = (litryn_page_lines){.first_line = i};
        out->length = p + 1;
        if (end != i && !story_page(children, lines, i, end, &e[p]))
        {
            r = litryn_page_line_boxes_make(s->allocator, boxes + i, end - i, &e[p]);
            e[p].first_line = i;
        }
        i = end;
    }
    if (r == LITRYN_OK && i != line_count)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r != LITRYN_OK)
    {
        scene_page_lines_release(out);
    }
    return r;
}

/* The scene's inspection and editing index from their descriptors; with parts, both are
 * assembled from page chunks (by_page). */
static litryn_result indexes(litryn_native_scene *s,
                             const litryn_inspection_descriptors *inspection,
                             const litryn_native_edit_descriptors *edit, const page_parts *parts)
{
    const size_t component_count = inspection->component_count;
    const size_t contributor_count = inspection->contributor_count;
    const size_t region_count = inspection->region_count;
    /* The inspection owner visits fewer than twice the regions for its tree. */
    TRY(charge(s, component_count));
    TRY(charge(s, contributor_count));
    TRY(charge(s, region_count));
    size_t leaves = 1;
    while (leaves < region_count)
    {
        if (leaves > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        leaves *= 2;
    }
    TRY(charge(s, leaves));
    if (parts)
    {
        TRY(litryn_native_inspection_assemble(
            s->allocator, inspection, parts->regions.data, parts->region_sources.data,
            parts->region_from.data, parts->regions.length, s->limits.inspection, &s->inspection));
    }
    else
    {
        TRY(litryn_native_inspection_create(s->allocator, inspection, s->limits.inspection,
                                            &s->inspection));
    }
    litryn_native_edit_limits limit = s->limits.edit;
    if (limit.construction_visits > s->limits.visits - s->visits)
    {
        limit.construction_visits = s->limits.visits - s->visits;
    }
    if (!limit.construction_visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (parts)
    {
        TRY(litryn_native_edit_assemble_pages(
            s->allocator, edit, parts->segments.data, parts->sources.data, parts->from.data,
            parts->segments.length, NULL, limit, &s->interaction));
    }
    else
    {
        TRY(litryn_native_edit_create(s->allocator, edit, limit, &s->interaction));
    }
    return LITRYN_OK;
}

/* Each page, frame, story and paginate a link of the text names (LANGUAGE §12), once: where
 * output leads it. A label a heading, figure, table or equation holds is one of theirs instead
 * (ids are one namespace), and an id nothing has stays a missing target. */
typedef struct link_placing
{
    litryn_native_scene *s;
    const litryn_publishing *publishing;
    const litryn_publishing_view *model;
} link_placing;

static litryn_result link_place(void *user, const char *label)
{
    const link_placing *at = user;
    litryn_native_scene *s = at->s;
    const scene_place *seen = s->places.data;
    bool known = !label[0];
    for (size_t j = 0; j < s->places.length && !known; ++j)
    {
        known = !strcmp(seen[j].label, label);
    }
    size_t row = 0;
    const litryn_publishing_element kind =
        known ? LITRYN_PUBLISHING_ELEMENT_NONE
              : litryn_publishing_element_find(at->publishing, label, &row);
    scene_place place = {.kind = kind, .row = row};
    if (kind == LITRYN_PUBLISHING_ELEMENT_FRAME)
    {
        if (row >= at->model->frame_count)
        {
            return LITRYN_OK;
        }
        const litryn_publishing_frame *frame = &at->model->frames[row];
        place.row = frame->page;
        TRY(litryn_native_scene_frame_unit(frame->lengths[LITRYN_PUBLISHING_X], &place.at[0]));
        TRY(litryn_native_scene_frame_unit(frame->lengths[LITRYN_PUBLISHING_Y], &place.at[1]));
    }
    if (kind != LITRYN_PUBLISHING_ELEMENT_NONE)
    {
        place.label = label;
        TRY(litryn_vector_append(&s->places, &place, 1));
    }
    return LITRYN_OK;
}

static litryn_result link_places(litryn_native_scene *s, const litryn_publishing *publishing,
                                 const litryn_publishing_view *model,
                                 const litryn_native_presentation *const *owners, size_t count)
{
    link_placing at = {s, publishing, model};
    for (size_t i = 0; i < count; ++i)
    {
        TRY(owners[i] ? litryn_native_semantics_link_labels(owners[i], link_place, &at)
                      : LITRYN_OK);
    }
    return LITRYN_OK;
}

static litryn_result assemble(litryn_native_scene *s, const litryn_source *source,
                              const litryn_authored_result *authored,
                              const litryn_publishing *publishing, litryn_u64 publication,
                              const litryn_native_presentation *const *owners, const bool *retained,
                              size_t count, litryn_raster_image *const *resources,
                              size_t resource_count, litryn_vector *components,
                              litryn_vector *regions, litryn_vector *contributors,
                              litryn_vector *boxes, litryn_vector *pages, litryn_vector *cells)
{
    litryn_publishing_view model;
    TRY(litryn_publishing_get(publishing, &model));
    REQUIRE(count == model.story_count);
    REQUIRE(!s->reading && count <= SIZE_MAX / (sizeof(size_t) + sizeof(bool)));
    TRY(link_places(s, publishing, &model, owners, count));
    if (count)
    {
        TRY(litryn_allocate(s->allocator, count * (sizeof(size_t) + sizeof(bool)), _Alignof(size_t),
                            (void **)&s->reading));
        s->reading_count = count;
        s->furniture = (bool *)(s->reading + count);
        memset(s->furniture, 0, count * sizeof(bool));
    }
    size_t component_count = 0;
    size_t target_count = 0;
    size_t group_count = 0;
    size_t line_count = 0;
    size_t cluster_count = 0;
    size_t cell_count = 0;
    size_t region_count = 0;
    size_t contributor_count = 0;
    size_t child_count = 0;
    size_t page_count = 0;
    TRY(records(s, count, &child_count));
    TRY(records(s, model.page_count, &page_count));
    TRY(litryn_vector_reserve(&s->children, count));
    for (size_t i = 0; i < count; ++i)
    {
        TRY(charge(s, 1));
        child c = {0};
        TRY(litryn_native_scene_child_check(source, authored, publishing, &model, i, publication,
                                            owners[i], retained && retained[i], &c));
        c.components = component_count;
        c.targets = target_count;
        c.groups = group_count;
        c.reading = line_count;
        if (i)
        {
            const child *first = s->children.data;
            REQUIRE(c.display.resources == first->display.resources &&
                    c.display.resource_namespace == first->display.resource_namespace &&
                    c.owner->fonts == first->owner->fonts);
        }
        TRY(records(s, c.inspection.component_count, &component_count));
        TRY(records(s, c.inspection.edit_target_count, &target_count));
        TRY(records(s, c.owner->edits.authorities.length, &group_count));
        TRY(records(s, c.display.line_count, &line_count));
        TRY(records(s, c.display.cluster_count, &cluster_count));
        TRY(records(s, c.edit.count, &cell_count));
        TRY(records(s, c.inspection.region_count, &region_count));
        TRY(records(s, c.inspection.contributor_count, &contributor_count));
        TRY(litryn_vector_append(&s->children, &c, 1));
    }
    REQUIRE(cell_count <= SIZE_MAX / 2);
    {
        const litryn_vector *semantic = &litryn_publishing_semantics(publishing)->stories;
        const litryn_semantic_story *declared = semantic->data;
        size_t used = 0;
        for (size_t i = 0; i < semantic->length; ++i)
        {
            REQUIRE(declared[i].story < count && used < count);
            s->reading[used++] = declared[i].story;
        }
        for (size_t i = 0; i < count; ++i)
        {
            s->furniture[i] = model.stories[i].instance != 0;
            if (model.stories[i].instance)
            {
                REQUIRE(used < count);
                s->reading[used++] = i;
            }
        }
        REQUIRE(used == count);
    }
    s->paper_set = model.paper_set;
    s->paper_rgb = model.paper_rgb;
    s->identity = (litryn_inspection_identity){
        publication,
        /* A publication with no story composed no text and holds no font resource. */
        count ? ((const child *)s->children.data)->display.resource_namespace : publication,
        publication, model.source_id.value, model.revision, litryn_source_length(source)};
    /* Every record below is written into storage reserved here, none appended one by one. */
    REQUIRE(!s->lines.length && !s->cells.length && !components->length && !pages->length);
    TRY(litryn_vector_reserve(&s->lines, line_count));
    TRY(litryn_vector_reserve(components, component_count));
    TRY(litryn_vector_reserve(pages, page_count));
    litryn_vector_clear(&s->bleed);
    s->bleed_status = LITRYN_OK;
    TRY(litryn_vector_reserve(&s->bleed, page_count));
    bool spread_pages = false;
    for (size_t p = 0; p < page_count; ++p)
    {
        TRY(charge(s, 1));
        litryn_page_box box;
        TRY(litryn_publishing_page_materialize(&model.pages[p], &box));
        litryn_text_svg_page_extent units = {{0}, {0}};
        for (size_t k = 0; k < 4 && s->bleed_status == LITRYN_OK; ++k)
        {
            litryn_layout_unit slug = 0;
            if (model.pages[p].paper->bleed[k].absolute.numerator)
            {
                s->bleed_status =
                    litryn_layout_from_length(model.pages[p].paper->bleed[k], &units.bleed[k]);
            }
            if (model.pages[p].paper->slug[k].absolute.numerator && s->bleed_status == LITRYN_OK)
            {
                s->bleed_status = litryn_layout_from_length(model.pages[p].paper->slug[k], &slug);
            }
            units.media[k] = slug > units.bleed[k] ? slug : units.bleed[k];
        }
        ((litryn_text_svg_page_extent *)s->bleed.data)[s->bleed.length++] = units;
        if (model.pages[p].in_spread)
        {
            spread_pages = true;
        }
        box.consumed_flow_extent = box.body_bottom - box.body_top;
        box.blank = true;
        ((litryn_page_box *)pages->data)[pages->length++] = box;
    }
    litryn_vector_clear(&s->spreads);
    if (spread_pages)
    {
        TRY(litryn_native_scene_spread_places(s, &model));
    }
    child *children = s->children.data;
    for (size_t i = 0; i < count; ++i)
    {
        const child *c = &children[i];
        for (size_t p = 0; p < page_count; ++p)
        {
            TRY(charge(s, 1));
            litryn_page_box *box = &((litryn_page_box *)pages->data)[p];
            REQUIRE(litryn_page_box_same_layout(*box, c->inspection.page_boxes[p]) &&
                    litryn_page_box_equal(c->inspection.page_boxes[p], c->edit.page_boxes[p]) &&
                    litryn_page_box_equal(c->inspection.page_boxes[p], c->display.page_boxes[p]));
            box->blank &= c->inspection.page_boxes[p].blank;
            box->overfull |= c->inspection.page_boxes[p].overfull;
        }
        for (size_t k = 0; k < c->inspection.component_count; ++k)
        {
            TRY(charge(s, 1));
            litryn_inspection_component entry = c->inspection.components[k];
            if (entry.parent != SIZE_MAX)
            {
                entry.parent += c->components;
            }
            entry.end += c->components;
            ((litryn_inspection_component *)components->data)[components->length++] = entry;
        }
        size_t boxed = SIZE_MAX;
        litryn_layout_unit box[4] = {0};
        litryn_text_display_reader lines_read = litryn_text_display_read(&c->display);
        /* The story's indexes hold the display's page box chunks: its boxes are read once. */
        for (size_t k = 0; k < c->display.line_count; ++k)
        {
            TRY(charge(s, 1));
            const litryn_line_box line_box = litryn_text_display_read_box(&lines_read, k, false);
            const size_t frame = line_box.frame;
            REQUIRE(frame < model.frame_count && model.frames[frame].story == i &&
                    model.frames[frame].page == line_box.page);
            if (frame != boxed)
            {
                TRY(frame_gradient_box(&model.frames[frame], box));
                boxed = frame;
            }
            litryn_native_scene_line entry = {.owner = {i, k},
                                              .page = model.frames[frame].page,
                                              .paint = model.frames[frame].paint,
                                              .non_printing = model.frames[frame].non_printing};
            memcpy(entry.box, box, sizeof(box));
            ((litryn_native_scene_line *)s->lines.data)[s->lines.length++] = entry;
        }
    }
    REQUIRE(s->lines.length == line_count && components->length == component_count);
    litryn_native_scene_line *lines = s->lines.data;
    /* Lines strictly in paint order already (one story, or stories each on pages of their own)
     * are what the sort would leave: its order is total on them. */
    bool sorted = true;
    for (size_t i = 1; sorted && i < line_count; ++i)
    {
        sorted = line_less(&lines[i - 1], &lines[i]);
    }
    for (size_t i = line_count / 2; !sorted && i; --i)
    {
        TRY(sift(s, i - 1, line_count));
    }
    for (size_t i = line_count; !sorted && i > 1; --i)
    {
        const litryn_native_scene_line swap = lines[0];
        lines[0] = lines[i - 1];
        lines[i - 1] = swap;
        TRY(sift(s, 0, i - 1));
    }
    /* One fresh story whose lines keep their own order, under the same identity and pages: every
     * base is zero and every renumbering the identity, so the descriptors built below would equal
     * the story's own, entry for entry. Its inspection and editing index then serve the scene as
     * they are, its cells the scene's by their own numbers (native_scene_internal.h `cells`);
     * building equal copies doubled both. */
    bool borrow = count == 1 && !children[0].retained && children[0].owner->inspection &&
                  children[0].owner->interaction.geometry &&
                  !litryn_native_edit_queries_released(children[0].owner->interaction.geometry) &&
                  identity(children[0].inspection.identity, s->identity) &&
                  identity(children[0].edit.identity, s->identity) &&
                  children[0].display.line_count == line_count &&
                  children[0].inspection.region_count == region_count &&
                  children[0].inspection.contributor_count == contributor_count &&
                  children[0].edit.count == cell_count &&
                  children[0].display.cluster_count == cluster_count;
    for (size_t p = 0; borrow && p < page_count; ++p)
    {
        borrow = litryn_page_box_equal(((const litryn_page_box *)pages->data)[p],
                                       children[0].inspection.page_boxes[p]);
    }
    for (size_t i = 0, first = 0; borrow && i < line_count; ++i)
    {
        const litryn_glyph_geometry_line line =
            litryn_text_display_line_at(&children[0].display, i);
        borrow = lines[i].owner.local == i && line.first_cluster == first;
        first += line.cluster_count;
    }
    for (size_t i = 0, first = 0; borrow && i < line_count; ++i)
    {
        TRY(charge(s, 1));
        lines[i].first_cluster = first;
        first += litryn_text_display_line_placed(&children[0].display, i)->cluster_count;
    }
    if (borrow)
    {
        s->inspection = children[0].owner->inspection;
        s->interaction = children[0].owner->interaction.geometry;
        s->borrowed = true;
        return litryn_native_scene_collect_graphics(s, publishing, &model, resources,
                                                    resource_count);
    }
    TRY(litryn_vector_reserve(&s->cells, cell_count));
    const bool paged = s->limits.edit.without_movement && s->limits.edit.without_points;
    /* Copied records: every one when flat. Paged, only lines no story chunk holds are copied
     * (mostly none), so they grow as taken rather than reserving the whole publication's. */
    TRY(litryn_vector_reserve(boxes, line_count));
    if (!paged)
    {
        TRY(litryn_vector_reserve(contributors, contributor_count));
        TRY(litryn_vector_reserve(regions, region_count));
        TRY(litryn_vector_reserve(cells, cell_count));
    }
    size_t cluster = 0;
    size_t cell_total = 0;
    page_parts parts = {0};
    if (paged)
    {
        litryn_result r =
            litryn_vector_init(&parts.segments, s->allocator, sizeof(litryn_native_edit_segment),
                               _Alignof(litryn_native_edit_segment));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.sources, s->allocator, sizeof(const litryn_native_edit *),
                                   _Alignof(const litryn_native_edit *));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.from, s->allocator, sizeof(size_t), _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.built, s->allocator,
                                   sizeof(const litryn_native_edit_chunk *),
                                   _Alignof(const litryn_native_edit_chunk *));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.regions, s->allocator, sizeof(litryn_inspection_segment),
                                   _Alignof(litryn_inspection_segment));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.regions_built, s->allocator,
                                   sizeof(const litryn_inspection_chunk *),
                                   _Alignof(const litryn_inspection_chunk *));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.region_sources, s->allocator,
                                   sizeof(const litryn_native_inspection *),
                                   _Alignof(const litryn_native_inspection *));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&parts.region_from, s->allocator, sizeof(size_t),
                                   _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = by_page(s, children, lines, line_count, regions, contributors, boxes, cells, &parts,
                        &cluster, &cell_total);
        }
        if (r != LITRYN_OK)
        {
            page_parts_destroy(&parts);
            return r;
        }
    }
    for (size_t i = 0; !paged && i < line_count; ++i)
    {
        TRY(charge(s, 1));
        child *c = &children[lines[i].owner.story];
        const size_t local = lines[i].owner.local;
        litryn_line_box box = litryn_text_display_line_box(&c->display, local);
        box.order += c->reading;
        TRY(litryn_vector_append(boxes, &box, 1));
        lines[i].first_cluster = cluster;
        TRY(take_regions(s, c, i, local, cluster, regions, contributors));
        TRY(take_cells(s, c, lines[i].owner.story, i, local, cluster, cells));
        cluster += litryn_text_display_line_placed(&c->display, local)->cluster_count;
    }
    if (!paged)
    {
        cell_total = cells->length;
        parts.region_count = regions->length;
        parts.contributor_count = contributors->length;
    }
    if (cluster != cluster_count || parts.region_count != region_count ||
        parts.contributor_count != contributor_count || cell_total != cell_count)
    {
        page_parts_destroy(&parts);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector page_lines = {0};
    {
        const litryn_result made =
            scene_page_lines(s, children, lines, line_count, boxes->data, page_count, &page_lines);
        if (made != LITRYN_OK)
        {
            page_parts_destroy(&parts);
            return made;
        }
    }
    const litryn_inspection_descriptors inspection = {.identity = s->identity,
                                                      .pages = page_count,
                                                      .lines = line_count,
                                                      .clusters = cluster_count,
                                                      .components = components->data,
                                                      .component_count = component_count,
                                                      .regions = paged ? NULL : regions->data,
                                                      .region_count = region_count,
                                                      .contributors =
                                                          paged ? NULL : contributors->data,
                                                      .contributor_count = contributor_count,
                                                      .edit_target_count = target_count,
                                                      .page_boxes = pages->data,
                                                      .framed = true,
                                                      .page_lines = page_lines.data};
    litryn_native_edit_bend *bends = NULL;
    if (!paged)
    {
        const litryn_result b = scene_bends(s, 0, cell_count, &bends);
        if (b != LITRYN_OK)
        {
            scene_page_lines_release(&page_lines);
            page_parts_destroy(&parts);
            return b;
        }
    }
    const litryn_native_edit_descriptors edit = {
        .identity = s->identity,
        .targets = target_count,
        .pages = page_count,
        .lines = line_count,
        .clusters = cluster_count,
        .cells = paged ? NULL : cells->data,
        .count = cell_count,
        .page_boxes = pages->data,
        .framed = true,
        .bends = bends,
        /* The inspection's chunks: one per page for both. */
        .page_lines = page_lines.data};
    const litryn_result r = indexes(s, &inspection, &edit, paged ? &parts : NULL);
    scene_page_lines_release(&page_lines);
    if (bends)
    {
        litryn_deallocate(s->allocator, bends, cell_count * sizeof(*bends),
                          _Alignof(litryn_native_edit_bend));
    }
    page_parts_destroy(&parts);
    TRY(r);
    TRY(charge(s, litryn_native_edit_construction(s->interaction)));
    return litryn_native_scene_collect_graphics(s, publishing, &model, resources, resource_count);
}

void litryn_native_scene_destroy(litryn_native_scene *s)
{
    if (!s)
    {
        return;
    }
    if (!s->borrowed)
    {
        litryn_native_edit_destroy(s->interaction);
        litryn_native_inspection_destroy(s->inspection);
    }
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *const *images = s->images.data;
    for (size_t i = 0; i < s->images.length; ++i)
    {
        litryn_raster_image_destroy(images[i]);
    }
#endif
    litryn_vector_destroy(&s->images);
    litryn_vector_destroy(&s->paths);
    if (s->faces)
    {
        litryn_text_svg_outlines_close(s->faces);
    }
    litryn_path_segment *const *blocks = s->windows.data;
    for (size_t i = 0; i < s->windows.length; ++i)
    {
        litryn_deallocate(s->allocator, blocks[i], sizeof(litryn_path_segment) * WINDOW_BLOCK * 5,
                          _Alignof(litryn_path_segment));
    }
    litryn_vector_destroy(&s->windows);
    litryn_vector *outlines = s->outlines.data;
    for (size_t i = 0; i < s->outlines.length; ++i)
    {
        litryn_vector_destroy(&outlines[i]);
    }
    litryn_vector_destroy(&s->outlines);
    litryn_vector *held = s->held.data;
    for (size_t i = 0; i < s->held.length; ++i)
    {
        litryn_vector_destroy(&held[i]);
    }
    litryn_vector_destroy(&s->held);
    effect_block *const *effects = s->effects.data;
    for (size_t i = 0; i < s->effects.length; ++i)
    {
        litryn_native_scene_block_release(effects[i]);
    }
    litryn_vector_destroy(&s->effects);
    litryn_vector_destroy(&s->bleed);
    litryn_vector_destroy(&s->spreads);
    litryn_vector_destroy(&s->document_identity);
    litryn_vector_destroy(&s->page_labels);
    litryn_vector_destroy(&s->page_pictures);
    litryn_held_text_destroy(&s->labels);
    litryn_vector_destroy(&s->places);
    litryn_vector_destroy(&s->text_places);
    litryn_vector_destroy(&s->anchor_wraps);
    litryn_vector_destroy(&s->spots);
    litryn_vector_destroy(&s->cmyk_profile);
    if (s->reading)
    {
        litryn_deallocate(s->allocator, s->reading,
                          s->reading_count * (sizeof(size_t) + sizeof(bool)), _Alignof(size_t));
    }
    litryn_vector_destroy(&s->graphics);
    litryn_vector_destroy(&s->bent);
    litryn_vector_destroy(&s->cells);
    litryn_vector_destroy(&s->lines);
    litryn_vector_destroy(&s->children);
    litryn_deallocate(s->caller, s, sizeof(*s), _Alignof(litryn_native_scene));
}

litryn_result litryn_native_scene_create_retained(
    litryn_allocator allocator, const litryn_source *source, const litryn_authored_result *authored,
    const litryn_publishing *publishing, litryn_u64 publication,
    const litryn_native_presentation *const *children, const bool *retained, size_t count,
    litryn_raster_image *const *resources, size_t resource_count, litryn_native_scene_limits limits,
    const litryn_native_scene_effects *effects, litryn_native_scene **out)
{
    REQUIRE(litryn_allocator_is_valid(allocator) && source && authored && publishing &&
            publication && (children || !count) && out && limits.records && limits.visits &&
            limits.storage_bytes && ((resources == NULL) == (resource_count == 0)));
    if (limits.storage_bytes < sizeof(litryn_native_scene))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_native_scene *s = NULL;
    TRY(litryn_allocate(allocator, sizeof(*s), _Alignof(litryn_native_scene), (void **)&s));
    *s = (litryn_native_scene){.caller = allocator,
                               .allocator = {s, allocate, release},
                               .limits = limits,
                               .live = sizeof(*s),
                               .peak = sizeof(*s),
                               .effect_cache = effects ? effects->cache : NULL,
                               .effect_verify = effects && effects->verify,
                               .refusal = effects ? effects->refusal : NULL,
                               .fonts = effects ? effects->fonts : NULL};
    litryn_held_text_init(&s->labels, s->allocator);
    litryn_native_scene_cache_begin(s->effect_cache);
    litryn_vector components = {0};
    litryn_vector regions = {0};
    litryn_vector contributors = {0};
    litryn_vector boxes = {0};
    litryn_vector pages = {0};
    litryn_vector cells = {0};
    litryn_result result = LITRYN_OK;
#define INIT(v, T) \
    if (result == LITRYN_OK) \
    { \
        result = litryn_vector_init(v, s->allocator, sizeof(T), _Alignof(T)); \
    }
    INIT(&s->graphics, litryn_text_svg_graphic);
    INIT(&s->paths, litryn_path_segment);
    INIT(&s->windows, litryn_path_segment *);
    INIT(&s->effects, effect_block *);
    INIT(&s->outlines, litryn_vector);
    INIT(&s->held, litryn_vector);
    INIT(&s->bleed, litryn_text_svg_page_extent);
    INIT(&s->spreads, litryn_text_svg_spread_page);
    INIT(&s->document_identity, unsigned char);
    INIT(&s->page_labels, litryn_text_svg_page_label);
    INIT(&s->page_pictures, litryn_text_svg_tag);
    INIT(&s->places, scene_place);
    INIT(&s->text_places, litryn_publishing_text_place);
    INIT(&s->anchor_wraps, litryn_publishing_anchor_wrap);
    INIT(&s->spots, litryn_spot_ink);
    INIT(&s->cmyk_profile, unsigned char);
    INIT(&s->images, litryn_raster_image *);
    INIT(&s->children, child);
    INIT(&s->lines, litryn_native_scene_line);
    INIT(&s->cells, litryn_native_scene_ref);
    INIT(&s->bent, scene_bent);
    INIT(&components, litryn_inspection_component);
    INIT(&regions, litryn_inspection_region);
    INIT(&contributors, size_t);
    INIT(&boxes, litryn_line_box);
    INIT(&pages, litryn_page_box);
    INIT(&cells, litryn_native_edit_cell);
#undef INIT
    if (result == LITRYN_OK)
    {
        litryn_publishing_view graph;
        result = litryn_publishing_get(publishing, &graph);
        /* A title and an author \\document leaves out are the text's first \\title and its
         * \\author ones (LANGUAGE "\\title, \\author"). */
        const litryn_semantic_index *read =
            result == LITRYN_OK ? litryn_publishing_semantics(publishing) : NULL;
        for (size_t i = 0; result == LITRYN_OK && i < 4; ++i)
        {
            const char *text = graph.identity[i];
            size_t length = graph.identity_length[i];
            if (!length && i < 2 && read)
            {
                text = i ? read->authors : read->title;
                length = strlen(text);
            }
            s->identity_at[i] = s->document_identity.length;
            s->identity_length[i] = length;
            result = length ? litryn_vector_append(&s->document_identity, text, length) : LITRYN_OK;
        }
        /* Each page's label, by its numbering's PDF style. */
        static const char styles[] = {'D', 'D', 'r', 'R', 'a', 'A', 'P', 0};
        for (size_t i = 0; result == LITRYN_OK && i < graph.page_count; ++i)
        {
            const litryn_publishing_page *page = graph.pages + i;
            litryn_text_svg_page_label label = {
                .style = page->label_style < sizeof(styles) ? styles[page->label_style] : 'D',
                .number = page->number,
                .length = strlen(page->label),
                .prefix_length = page->label_prefix};
            result = litryn_held_text_hold(&s->labels, page->label, label.length, &label.label);
            result =
                result == LITRYN_OK ? litryn_vector_append(&s->page_labels, &label, 1) : result;
        }
        if (result == LITRYN_OK && graph.spot_count)
        {
            result = litryn_vector_append(&s->spots, graph.spots, graph.spot_count);
        }
        litryn_library_asset profile;
        if (result == LITRYN_OK && graph.cmyk_profile[0])
        {
            /* The graph located it in this bank, which must still hold those bytes. */
            result = litryn_library_bank_asset(graph.libraries, graph.cmyk_profile, &profile) &&
                             !memcmp(profile.digest, graph.cmyk_profile_digest, 32)
                         ? litryn_vector_append(&s->cmyk_profile, profile.bytes, profile.length)
                         : LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (result == LITRYN_OK)
    {
        result = assemble(s, source, authored, publishing, publication, children, retained, count,
                          resources, resource_count, &components, &regions, &contributors, &boxes,
                          &pages, &cells);
    }
    litryn_vector_destroy(&cells);
    litryn_vector_destroy(&pages);
    litryn_vector_destroy(&boxes);
    litryn_vector_destroy(&contributors);
    litryn_vector_destroy(&regions);
    litryn_vector_destroy(&components);
    if (result != LITRYN_OK)
    {
        if (s->limited)
        {
            result = LITRYN_ERROR_LIMIT;
        }
        litryn_native_scene_destroy(s);
        return result;
    }
    litryn_native_scene_cache_sweep(s->effect_cache);
    s->effect_cache = NULL; /* Borrowed for the build only. */
    s->refusal = NULL;
    *out = s;
    return LITRYN_OK;
}
