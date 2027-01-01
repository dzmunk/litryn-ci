/* A built scene painted as SVG or PDF pages: which of its pages, what each one's paint is made of,
 * repeated rows and its images' pixels. */
#include "native_scene_internal.h"
#include "native_scene_structure.h"
#include <string.h>

/* Some of the scene's pages painted on their own (litryn_native_scene_svg_pages), numbered from
 * zero as they are listed, their lines too. Without one (NULL) every page is painted, by the
 * scene's numbers. */
typedef struct page_window
{
    const size_t *pages;
    size_t count, lines;
    size_t *slot;  /* Per page of the scene, 1 + its number here; zero for one left out. */
    size_t *first; /* Per page here, its first line here. */
} page_window;

static void window_close(litryn_allocator a, const litryn_page_rows *rows, page_window *w)
{
    litryn_deallocate(a, w->slot, w->slot ? rows->page_count * sizeof(size_t) : 0,
                      _Alignof(size_t));
    litryn_deallocate(a, w->first, w->first ? w->count * sizeof(size_t) : 0, _Alignof(size_t));
    *w = (page_window){0};
}

/* `pages` ascend, and none is pending: such a page has no paint of this scene's. */
static litryn_result window_open(const litryn_native_scene *s, litryn_allocator a,
                                 const litryn_page_rows *rows, const size_t *pages, size_t count,
                                 page_window *w)
{
    *w = (page_window){.pages = pages, .count = count};
    if (!count)
    {
        return LITRYN_OK;
    }
    REQUIRE(pages && rows->page_count);
    litryn_result r =
        litryn_allocate(a, rows->page_count * sizeof(size_t), _Alignof(size_t), (void **)&w->slot);
    r = r == LITRYN_OK
            ? litryn_allocate(a, count * sizeof(size_t), _Alignof(size_t), (void **)&w->first)
            : r;
    for (size_t p = 0; r == LITRYN_OK && p < rows->page_count; ++p)
    {
        w->slot[p] = 0;
    }
    const bool *pending = s->pending.length ? s->pending.data : NULL;
    for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
    {
        if (pages[k] >= rows->page_count || (k && pages[k] <= pages[k - 1]) ||
            (pending && pending[pages[k]]))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        w->slot[pages[k]] = k + 1;
        w->first[k] = w->lines;
        w->lines += rows->pages[pages[k]].count;
    }
    if (r != LITRYN_OK)
    {
        window_close(a, rows, w);
    }
    return r;
}

/* Where line `line` of the scene, or the end of its page's, is among those painted; SIZE_MAX for
 * a page left out. */
static size_t line_here(const page_window *w, const litryn_page_rows *rows, size_t page,
                        size_t line)
{
    if (!w)
    {
        return line;
    }
    const size_t slot = page < rows->page_count ? w->slot[page] : 0;
    return slot ? w->first[slot - 1] + (line - rows->pages[page].first_line) : SIZE_MAX;
}

/* The first of the scene's paint records on page `page` or a later one. */
static size_t graphics_from(const litryn_native_scene *s, size_t page)
{
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t low = 0;
    size_t high = s->graphics.length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (graphics[middle].page < page)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* A line of a row repeated on a page painted: twice the line it stands before, plus one for a
 * header row's (litryn_native_table_repeat). */
typedef struct repeat_key
{
    size_t key, story, page;
    const litryn_native_table_repeat *repeat;
} repeat_key;

/* The lines repeated on the pages painted, in their order, appended to `out` (of repeat_key): a
 * stable insertion, each story's already near its order. */
static litryn_result repeats_placed(const litryn_native_scene *s, const litryn_page_rows *rows,
                                    const page_window *w, litryn_vector *out)
{
    const child *children = s->children.data;
    for (size_t story = 0; story < s->children.length; ++story)
    {
        const litryn_native_presentation *owner = children[story].owner;
        const litryn_native_table_repeat *from = owner->table_repeats.data;
        for (size_t k = 0; k < owner->table_repeats.length; ++k)
        {
            const size_t page = litryn_text_stand_page(children[story].stand, from[k].page);
            if (w && (page >= rows->page_count || !w->slot[page]))
            {
                continue;
            }
            REQUIRE(from[k].line < children[story].display.line_count &&
                    from[k].anchor < children[story].display.line_count);
            const size_t shown = litryn_native_scene_shown_line(s, story, from[k].anchor);
            REQUIRE(shown != SIZE_MAX);
            const size_t anchor = line_here(w, rows, page, shown);
            const repeat_key key = {from[k].after ? 2 * (anchor + 1) : 2 * anchor + 1, story, page,
                                    &from[k]};
            TRY(litryn_vector_push(out, &key, sizeof(key)));
            repeat_key *keys = out->data;
            size_t at = out->length - 1;
            while (at && keys[at - 1].key > key.key)
            {
                keys[at] = keys[at - 1];
                --at;
            }
            keys[at] = key;
        }
    }
    return LITRYN_OK;
}

/* Rows a table repeats after a break (LANGUAGE §8, litryn_native_table_repeat), placed among
 * a publication's lines: each just before its anchor (a header row's line, after the paint
 * records before the anchor) or just after it (a footer row's, before the records after it), in
 * its anchor's frame. The lines' order, their places, the paint records and, for a PDF, the
 * reading order and tags renumbered to it. */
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

/* What is painted, in one numbering: its lines in order and its paint records, and the lines
 * repeated among them (repeats_placed). */
typedef struct painted_lists
{
    const litryn_text_svg_line *order;
    size_t lines;
    const litryn_text_svg_graphic *graphics;
    size_t graphic_count;
    const repeat_key *repeats;
    size_t repeat_count;
    const page_window *window;
} painted_lists;

/* `logical`, `line_tags`, `tags` and `destinations` (a PDF's, else NULL) are in the publication's
 * line numbers, the last two renumbered in place. */
static litryn_result repeat_build(litryn_allocator a, const painted_lists *from,
                                  const size_t *logical, const size_t *line_tags,
                                  litryn_text_svg_tag *tags, size_t tag_count,
                                  litryn_text_svg_destination *destinations,
                                  size_t destination_count, repeat_paint *out)
{
    const litryn_text_svg_line *order = from->order;
    const repeat_key *keys = from->repeats;
    const size_t count = from->repeat_count;
    const size_t total_lines = from->lines;
    *out = (repeat_paint){.allocator = a, .lines = total_lines};
    /* Every repeated row names an original line and its anchor. */
    REQUIRE(total_lines);
    size_t *line_map = NULL;
    size_t *graphic_map = NULL;
    const size_t graphic_count = from->graphic_count;
#define REPEAT_RELEASE() \
    do \
    { \
        litryn_deallocate(a, line_map, total_lines * sizeof(size_t), _Alignof(size_t)); \
        litryn_deallocate(a, graphic_map, (total_lines + 1) * sizeof(size_t), _Alignof(size_t)); \
    } while (0)
    litryn_result status =
        litryn_allocate(a, total_lines * sizeof(size_t), _Alignof(size_t), (void **)&line_map);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(a, (total_lines + 1) * sizeof(size_t), _Alignof(size_t),
                                 (void **)&graphic_map);
    }
    const size_t total = total_lines + count;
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
                out->order[e] = (litryn_text_svg_line){
                    .display = order[anchor].display,
                    .line = r->line,
                    .page = from->window ? from->window->slot[keys[j].page] - 1 : keys[j].page,
                    .paint = order[anchor].paint,
                    .flow = order[anchor].flow,
                    .omitted = order[anchor].omitted,
                    .repeated = true};
                memcpy(out->order[e++].box, order[anchor].box, sizeof(order[anchor].box));
                out->places[placed++] = (litryn_text_svg_repeat){r->inline_offset, r->block_offset};
            }
        }
        if (b < total_lines)
        {
            line_map[b] = e;
            out->order[e++] = order[b];
        }
    }
    const litryn_text_svg_graphic *graphics = from->graphics;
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

/* Which part of the paint each story is (`part`, SIZE_MAX for one left out), and the displays of
 * these in the stories' order; returns how many: of the stories composed, those with a line on a
 * page painted, or every one where all pages are. */
static size_t parts_make(const litryn_native_scene *s, const litryn_page_rows *rows,
                         const page_window *w, size_t *part, const litryn_text_display **parts)
{
    const child *children = s->children.data;
    const litryn_native_scene_run *runs = s->runs.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        part[i] = w ? SIZE_MAX : 0;
    }
    for (size_t k = 0; w && k < w->count; ++k)
    {
        const litryn_page_lines *on = &rows->pages[w->pages[k]];
        for (size_t h = 0; h < on->run_count; ++h)
        {
            part[runs[(size_t)(on->runs - rows->runs) + h].owner.story] = 0;
        }
    }
    size_t count = 0;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const bool shown = !part[i] && children[i].owner->frame;
        part[i] = shown ? count : SIZE_MAX;
        if (shown)
        {
            parts[count++] = litryn_render_frame_display(children[i].owner->frame);
        }
    }
    return count;
}

/* The lines of the pages painted, in paint order: each run of the scene's in one frame. */
static void order_make(const litryn_native_scene *s, const litryn_page_rows *rows,
                       const page_window *w, const size_t *part, litryn_text_svg_line *order)
{
    const litryn_native_scene_run *runs = s->runs.data;
    const size_t pages = w ? w->count : rows->page_count;
    for (size_t k = 0; k < pages; ++k)
    {
        const size_t page = w ? w->pages[k] : k;
        const litryn_page_lines *on = &rows->pages[page];
        for (size_t h = 0; h < on->run_count; ++h)
        {
            const litryn_native_scene_run *run = &runs[(size_t)(on->runs - rows->runs) + h];
            litryn_text_svg_line line = {.display = part[run->owner.story],
                                         .line = run->owner.local,
                                         .page = k,
                                         .paint = run->paint,
                                         .flow = (unsigned)on->runs[h].flow,
                                         .omitted = run->non_printing};
            memcpy(line.box, run->box, sizeof(line.box));
            litryn_text_svg_line *at = order + line_here(w, rows, page, run->first_line);
            for (size_t i = 0; i < run->count; ++i, ++line.line)
            {
                at[i] = line;
            }
        }
    }
}

/* The scene's output: a PDF, or page `page` alone as a standalone SVG. */
static litryn_result scene_paint_lists(const litryn_native_scene *s, litryn_allocator allocator,
                                       litryn_text_svg_limits limits, litryn_vector *out,
                                       litryn_text_svg_work *work, bool pdf, size_t page,
                                       const int64_t *pdfx_time,
                                       const litryn_native_semantic_lists *semantic)
{
    REQUIRE(s && out && work && litryn_allocator_is_valid(allocator));
    REQUIRE(!litryn_native_scene_stopped(s));
    TRY(s->bleed_status);
    /* A PDF holds pages: a scene with none is refused, never written as anything else. */
    REQUIRE(!pdf || s->bleed.length);
    /* The editor previews the paper's colour; output, PDF or standalone SVG, does not paint the
     * paper (LANGUAGE §5). */
    limits.paper_set = false;
    const size_t count = s->line_count;
    if (count > limits.storage_bytes / sizeof(litryn_text_svg_line) || count >= s->limits.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t order_bytes = count * sizeof(litryn_text_svg_line);
    /* Each child's first line and which part of the paint it is, then the parts, the displays of
     * those composed: sized to the children (DEVELOPMENT "No artificial limits"). */
    const size_t story_count = s->children.length;
    const size_t story_width = sizeof(const litryn_text_display *) + 2 * sizeof(size_t);
    if (story_count > (limits.storage_bytes - order_bytes) / story_width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t story_bytes = (story_count ? story_count : 1) * story_width;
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
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    status = litryn_native_inspection_get(s->inspection, &placed, &placed_work);
    if (status != LITRYN_OK)
    {
        SCENE_RELEASE();
        return status;
    }
    size_t *first = per_story;
    size_t *part = first + story_count;
    const litryn_text_display **parts = (const litryn_text_display **)(void *)(part + story_count);
    const child *children = s->children.data;
    size_t local_lines = 0;
    for (size_t i = 0; i < story_count; ++i)
    {
        first[i] = local_lines;
        local_lines += children[i].display.line_count;
    }
    const size_t part_count = parts_make(s, placed.rows, NULL, part, parts);
    order_make(s, placed.rows, NULL, part, order);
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
    /* A table's rows repeated after its breaks (LANGUAGE §8) join the lines painted. */
    litryn_vector repeated;
    status = litryn_vector_init(&repeated, allocator, sizeof(repeat_key), _Alignof(repeat_key));
    status = status == LITRYN_OK ? repeats_placed(s, placed.rows, NULL, &repeated) : status;
    if (status != LITRYN_OK)
    {
        litryn_vector_destroy(&repeated);
        SCENE_RELEASE();
        return status;
    }
    const size_t repeat_count = repeated.length;
    repeat_paint repeats = {0};
    const litryn_text_svg_line *painted = order;
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t painted_count = count;
    if (repeat_count)
    {
        const painted_lists lists = {.order = order,
                                     .lines = count,
                                     .graphics = graphics,
                                     .graphic_count = s->graphics.length,
                                     .repeats = repeated.data,
                                     .repeat_count = repeat_count};
        status = count + repeat_count >= s->limits.records ? LITRYN_ERROR_LIMIT : LITRYN_OK;
        status = status == LITRYN_OK
                     ? repeat_build(allocator, &lists, tree.logical, tree.line_tags, tree.tags,
                                    structure.tag_count, tree.destinations,
                                    structure.destination_count, &repeats)
                     : status;
        litryn_vector_destroy(&repeated);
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
        status = pixels_acquire(s, allocator, graphics, s->graphics.length, &limits.storage_bytes,
                                &pixels);
        if (status != LITRYN_OK)
        {
            repeat_release(&repeats);
            SCENE_RELEASE();
            return status;
        }
        graphics = pixels.graphics ? pixels.graphics : graphics;
    }
    const litryn_text_svg_publication publication = {.pages = placed.page_boxes,
                                                     .page_count = placed.pages,
                                                     .texts = parts,
                                                     .text_count = part_count,
                                                     .lines = painted,
                                                     .line_count = painted_count,
                                                     .graphics = graphics,
                                                     .graphic_count = s->graphics.length,
                                                     .inks = &inks,
                                                     .bleed = s->bleed.data,
                                                     .records = s->limits.records - painted_count};
    status = pdf ? litryn_text_svg_publication_pdf(allocator, &publication, &structure, limits, out,
                                                   &observed)
                 : litryn_text_svg_publication_page(allocator, &publication, page, limits, out,
                                                    &observed);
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
                                 const int64_t *pdfx_time)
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
        const litryn_vector *parts[] = {
            &lists[i].tags,  &lists[i].links, &lists[i].spans,          &lists[i].formulas,
            &lists[i].notes, &lists[i].bytes, &lists[i].paragraph_tags, &lists[i].line_tags};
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
        status = scene_paint_lists(s, allocator, limits, out, work, pdf, page, pdfx_time, lists);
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

/* The scene's paint records on the pages of the window, by its numbers. */
static litryn_result graphics_here(const litryn_native_scene *s, const litryn_page_rows *rows,
                                   const page_window *w, litryn_vector *out)
{
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    for (size_t k = 0; k < w->count; ++k)
    {
        const size_t page = w->pages[k];
        const size_t first = rows->pages[page].first_line;
        const size_t lines = rows->pages[page].count;
        for (size_t g = graphics_from(s, page); g < s->graphics.length && graphics[g].page == page;
             ++g)
        {
            litryn_text_svg_graphic here = graphics[g];
            REQUIRE(here.before_line >= first && here.before_line - first <= lines);
            here.page = k;
            here.before_line = w->first[k] + (here.before_line - first);
            /* The editor's pages say nothing of the element a figure is read in. */
            here.figure_line = SIZE_MAX;
            TRY(litryn_vector_push(out, &here, sizeof(here)));
        }
    }
    return LITRYN_OK;
}

/* What the window's pages are painted from, each list the window's own. */
typedef struct window_paint
{
    litryn_page_box *boxes;
    size_t *part;
    const litryn_text_display **parts;
    litryn_text_svg_line *order;
    litryn_vector graphics, repeated;
    repeat_paint repeats;
} window_paint;

static litryn_result window_paint_make(const litryn_native_scene *s, litryn_allocator a,
                                       const litryn_inspection_view *placed, const page_window *w,
                                       window_paint *p, litryn_text_svg_publication *out)
{
    const size_t stories = s->children.length;
    TRY(litryn_allocate(a, w->count * sizeof(*p->boxes), _Alignof(litryn_page_box),
                        (void **)&p->boxes));
    for (size_t k = 0; k < w->count; ++k)
    {
        p->boxes[k] = placed->page_boxes[w->pages[k]];
    }
    if (stories)
    {
        TRY(litryn_allocate(a, stories * sizeof(*p->part), _Alignof(size_t), (void **)&p->part));
        TRY(litryn_allocate(a, stories * sizeof(*p->parts), _Alignof(const litryn_text_display *),
                            (void **)(void *)&p->parts));
    }
    if (w->lines)
    {
        TRY(litryn_allocate(a, w->lines * sizeof(*p->order), _Alignof(litryn_text_svg_line),
                            (void **)&p->order));
    }
    const size_t parts = parts_make(s, placed->rows, w, p->part, p->parts);
    order_make(s, placed->rows, w, p->part, p->order);
    TRY(litryn_vector_init(&p->graphics, a, sizeof(litryn_text_svg_graphic),
                           _Alignof(litryn_text_svg_graphic)));
    TRY(graphics_here(s, placed->rows, w, &p->graphics));
    TRY(litryn_vector_init(&p->repeated, a, sizeof(repeat_key), _Alignof(repeat_key)));
    TRY(repeats_placed(s, placed->rows, w, &p->repeated));
    if (w->lines + p->repeated.length >= s->limits.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const painted_lists lists = {.order = p->order,
                                 .lines = w->lines,
                                 .graphics = p->graphics.data,
                                 .graphic_count = p->graphics.length,
                                 .repeats = p->repeated.data,
                                 .repeat_count = p->repeated.length,
                                 .window = w};
    TRY(lists.repeat_count ? repeat_build(a, &lists, NULL, NULL, NULL, 0, NULL, 0, &p->repeats)
                           : LITRYN_OK);
    *out = (litryn_text_svg_publication){
        .pages = p->boxes,
        .page_count = w->count,
        .texts = p->parts,
        .text_count = parts,
        .lines = lists.repeat_count ? p->repeats.order : p->order,
        .line_count = w->lines + lists.repeat_count,
        .graphics = lists.repeat_count ? p->repeats.graphics : lists.graphics,
        .graphic_count = lists.graphic_count,
        .records = s->limits.records - w->lines - lists.repeat_count};
    return LITRYN_OK;
}

litryn_result litryn_native_scene_svg_pages(const litryn_native_scene *s, litryn_allocator a,
                                            litryn_text_svg_limits limits, const size_t *pages,
                                            size_t count, litryn_text_svg_work *work,
                                            litryn_text_svg_paging *paging)
{
    REQUIRE(s && work && paging && litryn_allocator_is_valid(a));
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    TRY(litryn_native_inspection_get(s->inspection, &placed, &placed_work));
    REQUIRE(placed.rows && placed.page_boxes && placed.rows->run_count == s->runs.length);
    page_window w;
    TRY(window_open(s, a, placed.rows, pages, count, &w));
    limits.paper_set = s->paper_set;
    limits.paper_rgb = s->paper_rgb;
    limits.publication = s->identity.frame;
    const litryn_text_svg_inks inks = {.spots = s->spots.data, .spot_count = s->spots.length};
    window_paint p = {0};
    litryn_text_svg_publication publication = {0};
    litryn_result r = window_paint_make(s, a, &placed, &w, &p, &publication);
    if (r == LITRYN_OK)
    {
        publication.inks = &inks;
        limits.repeats = p.repeats.places;
        limits.repeat_count = p.repeats.count;
        paging->numbers = pages;
        r = litryn_text_svg_publication_pages(a, &publication, limits, work, paging);
        paging->numbers = NULL;
    }
    repeat_release(&p.repeats);
    litryn_vector_destroy(&p.repeated);
    litryn_vector_destroy(&p.graphics);
    litryn_deallocate(a, p.order, p.order ? w.lines * sizeof(*p.order) : 0,
                      _Alignof(litryn_text_svg_line));
    litryn_deallocate(a, (void *)p.parts, p.parts ? s->children.length * sizeof(*p.parts) : 0,
                      _Alignof(const litryn_text_display *));
    litryn_deallocate(a, p.part, p.part ? s->children.length * sizeof(*p.part) : 0,
                      _Alignof(size_t));
    litryn_deallocate(a, p.boxes, p.boxes ? count * sizeof(*p.boxes) : 0,
                      _Alignof(litryn_page_box));
    window_close(a, placed.rows, &w);
    return r;
}

static litryn_result words(litryn_vector *out, const litryn_u64 *values, size_t count)
{
    return litryn_vector_append(out, values, count * sizeof(*values));
}

#define WORDS(...) \
    TRY(words(out, (const litryn_u64[]){__VA_ARGS__}, \
              sizeof((const litryn_u64[]){__VA_ARGS__}) / sizeof(litryn_u64)))

/* The line chunk holding line `line` of a story's display, on its own page `page`, and which of
 * its lines that is; false where the chunk has no id. */
static bool line_named(const litryn_text_display_view *d, size_t page, size_t line, litryn_u64 *id,
                       litryn_u64 *place)
{
    const litryn_text_display_page_lines *on = page < d->page_count ? &d->page_lines[page] : NULL;
    *id = on && on->chunk && line >= on->first_line ? on->chunk->id : 0;
    *place = *id ? line - on->first_line : 0;
    return *id != 0;
}

/* Whether lines [first, first + count) of a display have a gradient their page's paint defines, by
 * the page's number: an underline's or a strike's, and a glyph's drawn alone. */
static bool lines_define(const litryn_text_display_view *d, size_t first, size_t count,
                         bool glyph_runs)
{
    if (!d->gradient_count || !glyph_runs)
    {
        return d->gradient_count != 0;
    }
    bool defines = false;
    for (size_t at = litryn_text_display_rules_from(d, first); !defines && at < d->rule_count; ++at)
    {
        const litryn_text_rule rule = litryn_text_display_rule_at(d, at);
        if (rule.line - first >= count)
        {
            break;
        }
        defines = rule.gradient != 0;
    }
    return defines;
}

/* What page `page` paints, appended to `out`; *named false where some of it has no name. Its
 * lines' chunk holds, relative to the page, all that is painted of them (their glyphs, colours
 * and rules), its id the same only for the same lines (litryn_text_display_line_chunk). */
static litryn_result page_name(const litryn_native_scene *s, const litryn_inspection_view *placed,
                               size_t page, bool glyph_runs, const repeat_key *repeats,
                               size_t repeat_count, litryn_vector *out, bool *named)
{
    const child *children = s->children.data;
    const litryn_native_scene_run *runs = s->runs.data;
    const litryn_page_lines *on = &placed->rows->pages[page];
    const litryn_spot_ink *spots = s->spots.data;
    litryn_u64 id;
    litryn_u64 place;
    bool defines = false;
    WORDS(on->run_count, repeat_count, s->spots.length);
    for (size_t i = 0; i < s->spots.length; ++i)
    {
        /* An ink is written by its place in the list. */
        WORDS(spots[i].digest);
    }
    for (size_t h = 0; h < on->run_count; ++h)
    {
        const litryn_native_scene_run *run = &runs[(size_t)(on->runs - placed->rows->runs) + h];
        const child *c = &children[run->owner.story];
        const size_t own = litryn_text_stand_own(c->stand, page).own;
        *named = *named && line_named(&c->display, own, run->owner.local, &id, &place);
        if (!*named)
        {
            return LITRYN_OK;
        }
        WORDS(id, place, run->count, run->paint);
        if (c->display.gradient_count)
        {
            /* A gradient colour of its text spans the frame. */
            WORDS((litryn_u64)run->box[0], (litryn_u64)run->box[1], (litryn_u64)run->box[2],
                  (litryn_u64)run->box[3]);
        }
        defines = defines || lines_define(&c->display, run->owner.local, run->count, glyph_runs);
    }
    for (size_t k = 0; k < repeat_count; ++k)
    {
        const litryn_native_table_repeat *r = repeats[k].repeat;
        const litryn_text_display_view *d = &children[repeats[k].story].display;
        /* By its own name and place, so that nothing else on the page it stands on tells here. */
        const size_t from = litryn_text_display_line_page(d, r->line);
        const litryn_glyph_geometry_line *l = litryn_text_display_page_placed(d, from, r->line);
        id = litryn_text_display_line_name(d, from, r->line);
        place = SIZE_MAX;
        *named = *named && (id || line_named(d, from, r->line, &id, &place));
        if (!*named)
        {
            return LITRYN_OK;
        }
        WORDS(id, place, repeats[k].key - 2 * on->first_line,
              (litryn_u64)l->inline_origin + (litryn_u64)r->inline_offset,
              (litryn_u64)l->block_start + (litryn_u64)r->block_offset,
              (litryn_u64)l->baseline + (litryn_u64)r->block_offset,
              (litryn_u64)l->block_end + (litryn_u64)r->block_offset);
        defines = defines || lines_define(d, r->line, 1, glyph_runs);
    }
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    const size_t first = graphics_from(s, page);
    size_t end = first;
    while (end < s->graphics.length && graphics[end].page == page)
    {
        ++end;
    }
    bool drawn_so = false;
    TRY(litryn_text_svg_graphics_key(graphics + first, end - first, on->first_line, out,
                                     &drawn_so));
    if (defines || drawn_so)
    {
        WORDS(page);
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_page_names(const litryn_native_scene *s, litryn_allocator a,
                                             bool glyph_runs, litryn_vector *names, size_t *ends)
{
    REQUIRE(s && names && names->element_size == 1);
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    TRY(litryn_native_inspection_get(s->inspection, &placed, &placed_work));
    REQUIRE(!placed.pages ||
            (ends && placed.rows && placed.page_boxes && placed.rows->run_count == s->runs.length));
    litryn_vector repeated;
    TRY(litryn_vector_init(&repeated, a, sizeof(repeat_key), _Alignof(repeat_key)));
    litryn_result r = placed.pages ? repeats_placed(s, placed.rows, NULL, &repeated) : LITRYN_OK;
    const repeat_key *repeats = repeated.data;
    const bool *pending = s->pending.length ? s->pending.data : NULL;
    size_t at = 0;
    for (size_t page = 0; r == LITRYN_OK && page < placed.pages; ++page)
    {
        /* Those on it: they are in the scene's order, a page's lines together. */
        size_t until = at;
        while (until < repeated.length && repeats[until].page == page)
        {
            ++until;
        }
        const size_t start = names->length;
        const bool awaits = pending && pending[page];
        const litryn_page_box *box = &placed.page_boxes[page];
        const litryn_u64 paper[] = {awaits, (litryn_u64)box->paper_width,
                                    (litryn_u64)box->paper_height, box->source_page != 0,
                                    s->paper_set ? 1 + (litryn_u64)s->paper_rgb : 0};
        bool named = true;
        r = words(names, paper, sizeof(paper) / sizeof(*paper));
        r = r == LITRYN_OK && !awaits
                ? page_name(s, &placed, page, glyph_runs, repeats + at, until - at, names, &named)
                : r;
        names->length = named ? names->length : start;
        ends[page] = names->length;
        at = until;
    }
    r = r == LITRYN_OK && at != repeated.length ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    litryn_vector_destroy(&repeated);
    return r;
}

#undef WORDS

litryn_result litryn_native_scene_pdf(const litryn_native_scene *s, litryn_allocator a,
                                      litryn_text_svg_limits limits, litryn_vector *out,
                                      litryn_text_svg_work *work)
{
    return scene_paint(s, a, limits, out, work, true, SIZE_MAX, NULL);
}

litryn_result litryn_native_scene_pdf_x4(const litryn_native_scene *s, litryn_allocator a,
                                         int64_t time, litryn_text_svg_limits limits,
                                         litryn_vector *out, litryn_text_svg_work *work)
{
    return scene_paint(s, a, limits, out, work, true, SIZE_MAX, &time);
}

litryn_result litryn_native_scene_sheets_get(const litryn_native_scene *s,
                                             litryn_native_scene_sheets *out)
{
    REQUIRE(s && out);
    litryn_inspection_view placed;
    litryn_inspection_work work;
    TRY(litryn_native_inspection_get(s->inspection, &placed, &work));
    REQUIRE((!s->pending.length || s->pending.length == placed.pages) &&
            (!s->spreads.length || s->spreads.length == placed.pages));
    *out = (litryn_native_scene_sheets){.count = placed.pages,
                                        .boxes = placed.page_boxes,
                                        .spreads = s->spreads.length ? s->spreads.data : NULL,
                                        .pending = s->pending.length ? s->pending.data : NULL,
                                        .resources = s->identity.resources};
    const child *children = s->children.data;
    for (size_t i = 0; !out->fonts && i < s->children.length; ++i)
    {
        out->fonts = children[i].display.resources;
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_svg_page(const litryn_native_scene *s, litryn_allocator a,
                                           size_t page, litryn_text_svg_limits limits,
                                           litryn_vector *out, litryn_text_svg_work *work)
{
    REQUIRE(page != SIZE_MAX);
    return scene_paint(s, a, limits, out, work, false, page, NULL);
}
