/* A built scene painted as SVG or PDF pages: repeated rows and its images' pixels. */
#include "native_scene_internal.h"
#include "native_scene_structure.h"
#include <string.h>

/* Rows a table repeats after a break (LANGUAGE §8, litryn_native_table_repeat), placed among
 * a publication's lines: each just before its anchor (a header row's line, after the paint
 * records before the anchor) or just after it (a footer row's, before the records after it), in
 * its anchor's frame. The lines' order, their places, the scene's paint records and, for a PDF,
 * the reading order and tags renumbered to it. */
typedef struct repeat_paint
{
    litryn_allocator allocator;
    size_t count, lines, graphic_count;
    litryn_text_svg_line *order;
    litryn_text_svg_repeat *places;
    litryn_text_svg_graphic *graphics;
    size_t *logical, *line_tags; /* PDF only: lines + count each. */
} repeat_paint;

static void repeat_release(repeat_paint *r)
{
    const size_t total = r->lines + r->count;
    litryn_deallocate(r->allocator, r->order, total * sizeof(*r->order),
                      _Alignof(litryn_text_svg_line));
    litryn_deallocate(r->allocator, r->places, r->count * sizeof(*r->places),
                      _Alignof(litryn_text_svg_repeat));
    litryn_deallocate(r->allocator, r->graphics, r->graphic_count * sizeof(*r->graphics),
                      _Alignof(litryn_text_svg_graphic));
    if (r->logical)
    {
        litryn_deallocate(r->allocator, r->logical, total * sizeof(size_t), _Alignof(size_t));
        litryn_deallocate(r->allocator, r->line_tags, total * sizeof(size_t), _Alignof(size_t));
    }
    *r = (repeat_paint){0};
}

typedef struct repeat_key
{
    size_t key; /* Twice the line it stands before, plus one for a header row's line. */
    size_t story;
    const litryn_native_table_repeat *repeat;
} repeat_key;

/* `first` holds each story's first local line among all; `logical`, `line_tags`, `tags` and
 * `destinations` (a PDF's, else NULL) are in the publication's line numbers, the last two
 * renumbered in place. */
static litryn_result repeat_build(const litryn_native_scene *s, litryn_allocator a,
                                  const litryn_text_svg_line *order, const size_t *first,
                                  const size_t *logical, const size_t *line_tags,
                                  litryn_text_svg_tag *tags, size_t tag_count,
                                  litryn_text_svg_destination *destinations,
                                  size_t destination_count, size_t count, repeat_paint *out)
{
    const child *children = s->children.data;
    const litryn_native_scene_line *lines = s->lines.data;
    const size_t total_lines = s->lines.length;
    *out = (repeat_paint){.allocator = a, .lines = total_lines};
    size_t local_total = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        local_total += children[i].display.line_count;
    }
    /* Every repeated row names an original line and its anchor. */
    REQUIRE(total_lines && local_total == total_lines);
    size_t *global = NULL;
    size_t *line_map = NULL;
    size_t *graphic_map = NULL;
    repeat_key *keys = NULL;
    const size_t graphic_count = s->graphics.length;
#define REPEAT_RELEASE() \
    do \
    { \
        litryn_deallocate(a, global, total_lines * sizeof(size_t), _Alignof(size_t)); \
        litryn_deallocate(a, line_map, total_lines * sizeof(size_t), _Alignof(size_t)); \
        litryn_deallocate(a, graphic_map, (total_lines + 1) * sizeof(size_t), _Alignof(size_t)); \
        litryn_deallocate(a, keys, count * sizeof(repeat_key), _Alignof(repeat_key)); \
    } while (0)
    litryn_result status =
        litryn_allocate(a, total_lines * sizeof(size_t), _Alignof(size_t), (void **)&global);
    if (status == LITRYN_OK)
    {
        status =
            litryn_allocate(a, total_lines * sizeof(size_t), _Alignof(size_t), (void **)&line_map);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, (total_lines + 1) * sizeof(size_t), _Alignof(size_t),
                                 (void **)&graphic_map);
    }
    if (status == LITRYN_OK)
    {
        status =
            litryn_allocate(a, count * sizeof(repeat_key), _Alignof(repeat_key), (void **)&keys);
    }
    if (status != LITRYN_OK)
    {
        REPEAT_RELEASE();
        return status;
    }
    for (size_t i = 0; i < total_lines; ++i)
    {
        global[first[lines[i].owner.story] + lines[i].owner.local] = i;
    }
    /* Each repeat's place, in order: a stable insertion, each story's already near its order. */
    size_t n = 0;
    for (size_t story = 0; status == LITRYN_OK && story < s->children.length; ++story)
    {
        const litryn_native_presentation *owner = children[story].owner;
        const litryn_native_table_repeat *from = owner->table_repeats.data;
        for (size_t k = 0; k < owner->table_repeats.length; ++k)
        {
            if (from[k].line >= children[story].display.line_count ||
                from[k].anchor >= children[story].display.line_count || n == count)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            const size_t anchor = global[first[story] + from[k].anchor];
            const repeat_key key = {from[k].after ? 2 * (anchor + 1) : 2 * anchor + 1, story,
                                    &from[k]};
            size_t at = n++;
            while (at && keys[at - 1].key > key.key)
            {
                keys[at] = keys[at - 1];
                --at;
            }
            keys[at] = key;
        }
    }
    const size_t total = total_lines + count;
    if (status == LITRYN_OK && n != count)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK)
    {
        out->count = count;
        status = litryn_allocate(a, total * sizeof(*out->order), _Alignof(litryn_text_svg_line),
                                 (void **)&out->order);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, count * sizeof(*out->places), _Alignof(litryn_text_svg_repeat),
                                 (void **)&out->places);
    }
    if (status == LITRYN_OK && graphic_count)
    {
        out->graphic_count = graphic_count;
        status = litryn_allocate(a, graphic_count * sizeof(*out->graphics),
                                 _Alignof(litryn_text_svg_graphic), (void **)&out->graphics);
    }
    if (status == LITRYN_OK && logical)
    {
        status =
            litryn_allocate(a, total * sizeof(size_t), _Alignof(size_t), (void **)&out->logical);
        if (status == LITRYN_OK)
        {
            status = litryn_allocate(a, total * sizeof(size_t), _Alignof(size_t),
                                     (void **)&out->line_tags);
            if (status != LITRYN_OK)
            {
                litryn_deallocate(a, out->logical, total * sizeof(size_t), _Alignof(size_t));
                out->logical = NULL;
            }
        }
    }
    if (status != LITRYN_OK)
    {
        REPEAT_RELEASE();
        repeat_release(out);
        return status;
    }
    /* Footer rows' lines after the line before, then the records before this line, then header
     * rows' lines, then the line. */
    size_t e = 0;
    size_t j = 0;
    size_t placed = 0;
    for (size_t b = 0; b <= total_lines; ++b)
    {
        for (unsigned side = 0; side < 2; ++side)
        {
            if (side)
            {
                graphic_map[b] = e;
            }
            for (; j < count && keys[j].key == 2 * b + side; ++j)
            {
                const size_t anchor = side ? b : b - 1;
                const litryn_native_table_repeat *r = keys[j].repeat;
                out->order[e] = (litryn_text_svg_line){.display = keys[j].story,
                                                       .line = r->line,
                                                       .paint = order[anchor].paint,
                                                       .omitted = order[anchor].omitted,
                                                       .repeated = true};
                memcpy(out->order[e++].box, order[anchor].box, sizeof(order[anchor].box));
                out->places[placed++] =
                    (litryn_text_svg_repeat){r->page, r->inline_offset, r->block_offset};
            }
        }
        if (b < total_lines)
        {
            line_map[b] = e;
            out->order[e++] = order[b];
        }
    }
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    for (size_t i = 0; status == LITRYN_OK && i < graphic_count; ++i)
    {
        out->graphics[i] = graphics[i];
        if (graphics[i].before_line > total_lines)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        out->graphics[i].before_line = graphic_map[graphics[i].before_line];
        if (graphics[i].figure && graphics[i].figure_line < total_lines)
        {
            out->graphics[i].figure_line = line_map[graphics[i].figure_line];
        }
    }
    if (status == LITRYN_OK && (j != count || e != total))
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (status == LITRYN_OK && logical)
    {
        /* Reading order: every line in its place, then the repeated ones, untagged artifacts. */
        size_t k = 0;
        for (size_t i = 0; i < total_lines; ++i)
        {
            out->logical[k++] = line_map[logical[i]];
        }
        for (size_t i = 0; i < total; ++i)
        {
            out->line_tags[i] = SIZE_MAX;
            if (out->order[i].repeated)
            {
                out->logical[k++] = i;
            }
        }
        for (size_t i = 0; i < total_lines; ++i)
        {
            out->line_tags[line_map[i]] = line_tags[i];
        }
        for (size_t i = 0; i < tag_count; ++i)
        {
            if (tags[i].boxed && !tags[i].page_box)
            {
                tags[i].line = line_map[tags[i].line];
            }
        }
        for (size_t i = 0; i < destination_count; ++i)
        {
            destinations[i].line =
                destinations[i].line == SIZE_MAX ? SIZE_MAX : line_map[destinations[i].line];
        }
    }
    REPEAT_RELEASE();
#undef REPEAT_RELEASE
    if (status != LITRYN_OK)
    {
        repeat_release(out);
    }
    return status;
}

/* PDF output reads each PNG's pixels (its samples and soft mask), which no owner keeps: the
 * graphics copied, each PNG record pointing at its file's pixels, decoded for the output and
 * released after it (pixels_release). An effect's raster is not decoded: PDF writes its paint as
 * one pixel and its PNG's own stream as the soft mask (litryn_effect_pixels_paint). */
typedef struct pixel_hold
{
    void *owner; /* The raster image the record acquired from, or NULL. */
} pixel_hold;

typedef struct pixel_graphics
{
    litryn_text_svg_graphic *graphics;
    pixel_hold *held;
    size_t count;
} pixel_graphics;

static void pixels_release(litryn_allocator a, pixel_graphics *p)
{
    for (size_t i = 0; p->held && i < p->count; ++i)
    {
#if LITRYN_NATIVE_RASTER
        if (p->held[i].owner)
        {
            litryn_raster_image_pixels_release(p->held[i].owner, false);
        }
#endif
    }
    if (p->graphics)
    {
        litryn_deallocate(a, p->graphics, p->count * sizeof(*p->graphics),
                          _Alignof(litryn_text_svg_graphic));
        litryn_deallocate(a, p->held, p->count * sizeof(*p->held), _Alignof(pixel_hold));
    }
    *p = (pixel_graphics){0};
}

static litryn_result pixels_acquire(const litryn_native_scene *s, litryn_allocator a,
                                    const litryn_text_svg_graphic *graphics, size_t count,
                                    size_t *storage, pixel_graphics *out)
{
    *out = (pixel_graphics){0};
    size_t needed = 0;
    for (size_t i = 0; i < count; ++i)
    {
        needed += graphics[i].image.encoded && graphics[i].image.format == LITRYN_TEXT_SVG_PNG &&
                  !graphics[i].image.rgba && !graphics[i].image.interpolate &&
                  !litryn_text_svg_image_direct(&graphics[i].image);
    }
    if (!needed)
    {
        return LITRYN_OK;
    }
    if (!*storage || count > (*storage - 1) / (sizeof(*out->graphics) + sizeof(*out->held)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *storage -= count * (sizeof(*out->graphics) + sizeof(*out->held));
    TRY(litryn_allocate(a, count * sizeof(*out->graphics), _Alignof(litryn_text_svg_graphic),
                        (void **)&out->graphics));
    if (litryn_allocate(a, count * sizeof(*out->held), _Alignof(pixel_hold), (void **)&out->held) !=
        LITRYN_OK)
    {
        litryn_deallocate(a, out->graphics, count * sizeof(*out->graphics),
                          _Alignof(litryn_text_svg_graphic));
        *out = (pixel_graphics){0};
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    memcpy(out->graphics, graphics, count * sizeof(*graphics));
    memset(out->held, 0, count * sizeof(*out->held));
    out->count = count;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_text_svg_image *im = &out->graphics[i].image;
        if (!im->encoded || im->format != LITRYN_TEXT_SVG_PNG || im->rgba || im->interpolate ||
            litryn_text_svg_image_direct(im))
        {
            continue;
        }
        litryn_result r = LITRYN_ERROR_INVALID_ARGUMENT;
        const unsigned char *rgba = NULL;
#if LITRYN_NATIVE_RASTER
        {
            litryn_raster_image *const *images = s->images.data;
            litryn_raster_image *owner = NULL;
            for (size_t k = 0; k < s->images.length && !owner; ++k)
            {
                owner = !memcmp(litryn_raster_image_view(images[k]).digest, im->digest, 32)
                            ? images[k]
                            : NULL;
            }
            r = owner ? litryn_raster_image_pixels(owner, &rgba) : LITRYN_ERROR_INVALID_ARGUMENT;
            out->held[i].owner = r == LITRYN_OK ? owner : NULL;
        }
#else
        (void)s;
#endif
        if (r != LITRYN_OK)
        {
            pixels_release(a, out);
            return r;
        }
        im->rgba = rgba;
    }
    return LITRYN_OK;
}

static litryn_result scene_paint_lists(const litryn_native_scene *s, litryn_allocator allocator,
                                       litryn_text_svg_limits limits, litryn_vector *out,
                                       litryn_text_svg_work *work, bool pdf, size_t page,
                                       litryn_text_svg_paging *paging, const int64_t *pdfx_time,
                                       const litryn_native_semantic_lists *semantic)
{
    REQUIRE(s && out && work && litryn_allocator_is_valid(allocator));
    if ((pdf || page != SIZE_MAX) && litryn_native_scene_stopped(s))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((pdf || page != SIZE_MAX) && s->bleed_status != LITRYN_OK)
    {
        return s->bleed_status;
    }
    /* A PDF holds pages: a scene with none is refused, never written as anything else. */
    if (pdf && !s->bleed.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_svg_page_extent *bleed = s->bleed.data;
    /* The editor's fragment previews the paper's colour; output, PDF or standalone SVG, does not
     * paint the paper (LANGUAGE §5). */
    limits.paper_set = s->paper_set && !pdf && page == SIZE_MAX;
    limits.paper_rgb = s->paper_rgb;
    /* So does a spread's pages side by side; output writes every page alone. */
    if (!pdf && page == SIZE_MAX && s->spreads.length)
    {
        limits.spreads = s->spreads.data;
        limits.spread_count = s->spreads.length;
    }
    const size_t count = s->lines.length;
    if (count > limits.storage_bytes / sizeof(litryn_text_svg_line) || count >= s->limits.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t order_bytes = count * sizeof(litryn_text_svg_line);
    /* Each child's display and first global line: sized to the children (DEVELOPMENT "No
     * artificial limits"). */
    const size_t story_count = s->children.length;
    if (story_count > (limits.storage_bytes - order_bytes) /
                          (sizeof(const litryn_text_display *) + sizeof(size_t)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t story_bytes =
        (story_count ? story_count : 1) * (sizeof(const litryn_text_display *) + sizeof(size_t));
    if (order_bytes + story_bytes >= limits.storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_text_svg_line *order = NULL;
    void *per_story = NULL;
    litryn_result status = LITRYN_OK;
    if (count)
    {
        status = litryn_allocate(allocator, order_bytes, _Alignof(litryn_text_svg_line),
                                 (void **)&order);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(allocator, story_bytes, _Alignof(size_t), &per_story);
        if (status == LITRYN_OK)
        {
            memset(per_story, 0, story_bytes);
        }
    }
    /* A PDF also says how the lines read and where its links go: the scene's structure. */
    litryn_native_scene_structure tree = {0};
#define SCENE_RELEASE() \
    do \
    { \
        litryn_native_scene_structure_release(&tree); \
        litryn_deallocate(allocator, per_story, story_bytes, _Alignof(size_t)); \
        litryn_deallocate(allocator, order, order_bytes, _Alignof(litryn_text_svg_line)); \
    } while (0)
    if (status != LITRYN_OK)
    {
        SCENE_RELEASE();
        return status;
    }
    const litryn_native_scene_line *lines = s->lines.data;
    for (size_t i = 0; i < count; ++i)
    {
        order[i] = (litryn_text_svg_line){.display = lines[i].owner.story,
                                          .line = lines[i].owner.local,
                                          .paint = lines[i].paint,
                                          .omitted = lines[i].non_printing};
        memcpy(order[i].box, lines[i].box, sizeof(order[i].box));
    }
    size_t *first = per_story;
    const litryn_text_display **parts = (const litryn_text_display **)(void *)(first + story_count);
    const child *children = s->children.data;
    size_t local_lines = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        parts[i] = litryn_render_frame_display(children[i].owner->frame);
        first[i] = local_lines;
        local_lines += children[i].display.line_count;
    }
    if (pdf)
    {
        status = litryn_native_scene_structure_make(
            s, allocator, limits.storage_bytes - order_bytes - story_bytes, first, semantic, &tree);
        if (status != LITRYN_OK)
        {
            SCENE_RELEASE();
            return status;
        }
    }
    const size_t bytes = order_bytes + story_bytes + tree.bytes;
    litryn_text_svg_structure structure = tree.structure;
    /* PDF/X-4 (a tool setting): when made, and the identity a blank publication has no
     * structure for. */
    litryn_text_svg_pdfx pdfx = {.time = pdfx_time ? *pdfx_time : 0};
    for (size_t i = 0; i < 4; ++i)
    {
        pdfx.identity[i] = (const unsigned char *)s->document_identity.data + s->identity_at[i];
        pdfx.identity_length[i] = s->identity_length[i];
    }
    const litryn_text_svg_inks inks = {.spots = s->spots.data,
                                       .spot_count = s->spots.length,
                                       .cmyk_profile =
                                           s->cmyk_profile.length ? s->cmyk_profile.data : NULL,
                                       .cmyk_profile_length = s->cmyk_profile.length,
                                       .pdfx = pdf && pdfx_time ? &pdfx : NULL};
    limits.storage_bytes -= bytes + tree.mathml.capacity;
    limits.publication = s->identity.frame;
    litryn_text_svg_work observed;
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    status = litryn_native_inspection_get(s->inspection, &placed, &placed_work);
    if (status != LITRYN_OK)
    {
        SCENE_RELEASE();
        return status;
    }
    /* A table's rows repeated after its breaks (LANGUAGE §8) join the lines painted. */
    size_t repeat_count = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        repeat_count += children[i].owner->table_repeats.length;
    }
    repeat_paint repeats = {0};
    const litryn_text_svg_line *painted = order;
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t painted_count = count;
    if (repeat_count)
    {
        status = count + repeat_count >= s->limits.records ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        status = status == LITRYN_OK
                     ? repeat_build(s, allocator, order, first, tree.logical, tree.line_tags,
                                    tree.tags, structure.tag_count, tree.destinations,
                                    structure.destination_count, repeat_count, &repeats)
                     : status;
        if (status != LITRYN_OK)
        {
            SCENE_RELEASE();
            return status;
        }
        const size_t held_bytes = (count + repeat_count) * (sizeof(litryn_text_svg_line) +
                                                            (pdf ? 2 * sizeof(size_t) : 0)) +
                                  repeat_count * sizeof(litryn_text_svg_repeat) +
                                  s->graphics.length * sizeof(litryn_text_svg_graphic);
        if (held_bytes >= limits.storage_bytes)
        {
            repeat_release(&repeats);
            SCENE_RELEASE();
            return LITRYN_ERROR_LIMIT;
        }
        limits.storage_bytes -= held_bytes;
        painted = repeats.order;
        painted_count = count + repeat_count;
        graphics = repeats.graphics;
        structure.logical = repeats.logical;
        structure.line_tags = repeats.line_tags;
        limits.repeats = repeats.places;
        limits.repeat_count = repeat_count;
    }
    pixel_graphics pixels = {0};
    if (pdf)
    {
        status = pixels_acquire(s, allocator, s->children.length ? graphics : s->graphics.data,
                                s->graphics.length, &limits.storage_bytes, &pixels);
        if (status != LITRYN_OK)
        {
            repeat_release(&repeats);
            SCENE_RELEASE();
            return status;
        }
        graphics = pixels.graphics ? pixels.graphics : graphics;
    }
    status =
        !s->children.length
            ? litryn_text_svg_publication_blank(
                  allocator, placed.page_boxes, placed.pages,
                  pixels.graphics ? pixels.graphics : s->graphics.data, s->graphics.length,
                  pdf || page != SIZE_MAX ? bleed : NULL, page, pdf ? &structure : NULL, &inks,
                  s->limits.records, limits, out, &observed, paging)
        : pdf
            ? litryn_text_svg_publication_pdf(allocator, parts, s->children.length, painted,
                                              painted_count, graphics, s->graphics.length, bleed,
                                              &structure, &inks, s->limits.records - painted_count,
                                              limits, out, &observed)
        : page != SIZE_MAX
            ? litryn_text_svg_publication_page(allocator, parts, s->children.length, painted,
                                               painted_count, graphics, s->graphics.length, bleed,
                                               page, &inks, s->limits.records - painted_count,
                                               limits, out, &observed)
        : paging
            ? litryn_text_svg_publication_pages(allocator, parts, s->children.length, painted,
                                                painted_count, graphics, s->graphics.length, &inks,
                                                s->limits.records - painted_count, limits, out,
                                                &observed, paging)
            : litryn_text_svg_publication_fragment(allocator, parts, s->children.length, painted,
                                                   painted_count, graphics, s->graphics.length,
                                                   &inks, s->limits.records - painted_count, limits,
                                                   out, &observed);
    pixels_release(allocator, &pixels);
    repeat_release(&repeats);
    const size_t held_mathml = tree.mathml.capacity;
    SCENE_RELEASE();
#undef SCENE_RELEASE
    if (status == LITRYN_OK)
    {
        observed.peak_bytes += bytes + held_mathml;
        *work = observed;
    }
    return status;
}

/* scene_paint_lists, a PDF's with each story's semantic lists read whole from its chunks. */
static litryn_result scene_paint(const litryn_native_scene *s, litryn_allocator allocator,
                                 litryn_text_svg_limits limits, litryn_vector *out,
                                 litryn_text_svg_work *work, bool pdf, size_t page,
                                 litryn_text_svg_paging *paging, const int64_t *pdfx_time)
{
    REQUIRE(s && litryn_allocator_is_valid(allocator));
    const size_t count = pdf ? s->children.length : 0;
    REQUIRE(count <= SIZE_MAX / sizeof(litryn_native_semantic_lists));
    litryn_native_semantic_lists *lists = NULL;
    if (count)
    {
        TRY(litryn_allocate(allocator, count * sizeof(*lists),
                            _Alignof(litryn_native_semantic_lists), (void **)&lists));
    }
    const child *children = s->children.data;
    litryn_result status = LITRYN_OK;
    size_t made = 0;
    for (; status == LITRYN_OK && made < count; ++made)
    {
        status = litryn_native_semantics_lists(allocator, children[made].owner, &lists[made]);
    }
    made -= status != LITRYN_OK; /* A failed one leaves nothing. */
    /* They are held while it paints: within its budget, and in its peak. */
    size_t held = count * sizeof(*lists);
    for (size_t i = 0; i < made; ++i)
    {
        const litryn_vector *parts[] = {&lists[i].tags,           &lists[i].links,
                                        &lists[i].spans,          &lists[i].formulas,
                                        &lists[i].notes,          &lists[i].bytes,
                                        &lists[i].paragraph_tags, &lists[i].paragraph_labels,
                                        &lists[i].line_tags};
        for (size_t k = 0; k < sizeof(parts) / sizeof(parts[0]); ++k)
        {
            held += parts[k]->capacity * parts[k]->element_size; /* Each was allocated. */
        }
    }
    if (status == LITRYN_OK && held >= limits.storage_bytes)
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        limits.storage_bytes -= held;
        status =
            scene_paint_lists(s, allocator, limits, out, work, pdf, page, paging, pdfx_time, lists);
        work->peak_bytes += status == LITRYN_OK ? held : 0;
    }
    for (size_t i = 0; i < made; ++i)
    {
        litryn_native_semantic_lists_destroy(&lists[i]);
    }
    if (lists)
    {
        litryn_deallocate(allocator, lists, count * sizeof(*lists),
                          _Alignof(litryn_native_semantic_lists));
    }
    return status;
}

litryn_result litryn_native_scene_svg(const litryn_native_scene *s, litryn_allocator a,
                                      litryn_text_svg_limits limits, litryn_vector *out,
                                      litryn_text_svg_work *work)
{
    return scene_paint(s, a, limits, out, work, false, SIZE_MAX, NULL, NULL);
}

litryn_result litryn_native_scene_svg_paged(const litryn_native_scene *s, litryn_allocator a,
                                            litryn_text_svg_limits limits, litryn_vector *out,
                                            litryn_text_svg_work *work,
                                            litryn_text_svg_paging *paging)
{
    REQUIRE(paging);
    return scene_paint(s, a, limits, out, work, false, SIZE_MAX, paging, NULL);
}

litryn_raster_image *litryn_native_scene_image(const litryn_native_scene *s,
                                               const unsigned char digest[32])
{
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *const *images = s->images.data;
    for (size_t i = 0; i < s->images.length; ++i)
    {
        if (!memcmp(litryn_raster_image_view(images[i]).digest, digest, 32))
        {
            return images[i];
        }
    }
#else
    (void)s;
    (void)digest;
#endif
    return NULL;
}

litryn_result litryn_native_scene_pdf(const litryn_native_scene *s, litryn_allocator a,
                                      litryn_text_svg_limits limits, litryn_vector *out,
                                      litryn_text_svg_work *work)
{
    return scene_paint(s, a, limits, out, work, true, SIZE_MAX, NULL, NULL);
}

litryn_result litryn_native_scene_pdf_x4(const litryn_native_scene *s, litryn_allocator a,
                                         int64_t time, litryn_text_svg_limits limits,
                                         litryn_vector *out, litryn_text_svg_work *work)
{
    return scene_paint(s, a, limits, out, work, true, SIZE_MAX, NULL, &time);
}

litryn_result litryn_native_scene_svg_page(const litryn_native_scene *s, litryn_allocator a,
                                           size_t page, litryn_text_svg_limits limits,
                                           litryn_vector *out, litryn_text_svg_work *work)
{
    REQUIRE(page != SIZE_MAX);
    return scene_paint(s, a, limits, out, work, false, page, NULL, NULL);
}
