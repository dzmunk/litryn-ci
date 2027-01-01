/* A built scene painted as SVG or PDF pages: which of its pages, what each one's paint is made of,
 * repeated rows and its images' pixels. */
#include "native_scene_internal.h"
#include "native_scene_structure.h"
#include <string.h>

typedef litryn_native_scene_pages page_window;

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
            const size_t anchor = litryn_native_scene_line_here(w, rows, page, shown);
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
 * structure renumbered to it. */
typedef struct repeat_paint
{
    litryn_allocator allocator;
    size_t count, lines, graphic_count;
    litryn_text_svg_line *order;
    litryn_text_svg_repeat *places;
    litryn_text_svg_graphic *graphics;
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

/* `structure` (a PDF's, else NULL) is the pages' lines', within `room`. */
static litryn_result repeat_build(litryn_allocator a, const painted_lists *from,
                                  litryn_native_scene_structure *structure, size_t room,
                                  repeat_paint *out)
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
    if (status == LITRYN_OK && structure)
    {
        status = litryn_native_scene_structure_renumber(structure, room, line_map, total);
    }
    REPEAT_RELEASE();
#undef REPEAT_RELEASE
    if (status != LITRYN_OK)
    {
        repeat_release(out);
    }
    return status;
}

/* PDF output reads each PNG's pixels (its samples and soft mask), which no owner keeps: each of a
 * window's PNG records is pointed at its file's pixels, decoded for the output and released after
 * it (pixels_release). An effect's raster is not decoded: PDF writes its paint as
 * one pixel and its PNG's own stream as the soft mask (litryn_effect_pixels_paint). */
typedef struct pixel_hold
{
    void *owner; /* The raster image the record acquired from, or NULL. */
} pixel_hold;

typedef struct pixel_graphics
{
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
    if (p->held)
    {
        litryn_deallocate(a, p->held, p->count * sizeof(*p->held), _Alignof(pixel_hold));
    }
    *p = (pixel_graphics){0};
}

static litryn_result pixels_acquire(const litryn_native_scene *s, litryn_allocator a,
                                    litryn_text_svg_graphic *graphics, size_t count,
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
    if (!*storage || count > (*storage - 1) / sizeof(*out->held))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *storage -= count * sizeof(*out->held);
    TRY(litryn_allocate(a, count * sizeof(*out->held), _Alignof(pixel_hold), (void **)&out->held));
    memset(out->held, 0, count * sizeof(*out->held));
    out->count = count;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_text_svg_image *im = &graphics[i].image;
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

/* The texts painted: which of them each story is (`part`, SIZE_MAX for one left out), and their
 * displays in the stories' order. */
typedef struct story_parts
{
    size_t stories, count;
    size_t *part;
    const litryn_text_display **texts;
} story_parts;

static void parts_release(litryn_allocator a, story_parts *p)
{
    litryn_deallocate(a, (void *)p->texts, p->texts ? p->stories * sizeof(*p->texts) : 0,
                      _Alignof(const litryn_text_display *));
    litryn_deallocate(a, p->part, p->part ? p->stories * sizeof(*p->part) : 0, _Alignof(size_t));
    *p = (story_parts){0};
}

/* Of the stories composed, those with a line on a page painted, or every one (NULL). */
static litryn_result parts_make(const litryn_native_scene *s, litryn_allocator a,
                                const litryn_page_rows *rows, const page_window *w, story_parts *p)
{
    const child *children = s->children.data;
    const litryn_native_scene_run *runs = s->runs.data;
    *p = (story_parts){.stories = s->children.length};
    if (!p->stories)
    {
        return LITRYN_OK;
    }
    litryn_result r =
        litryn_allocate(a, p->stories * sizeof(*p->part), _Alignof(size_t), (void **)&p->part);
    r = r == LITRYN_OK
            ? litryn_allocate(a, p->stories * sizeof(*p->texts),
                              _Alignof(const litryn_text_display *), (void **)(void *)&p->texts)
            : r;
    if (r != LITRYN_OK)
    {
        parts_release(a, p);
        return r;
    }
    for (size_t i = 0; i < p->stories; ++i)
    {
        p->part[i] = w ? SIZE_MAX : 0;
    }
    for (size_t k = 0; w && k < w->count; ++k)
    {
        const litryn_page_lines *on = &rows->pages[w->pages[k]];
        for (size_t h = 0; h < on->run_count; ++h)
        {
            p->part[runs[(size_t)(on->runs - rows->runs) + h].owner.story] = 0;
        }
    }
    for (size_t i = 0; i < p->stories; ++i)
    {
        const bool shown = !p->part[i] && children[i].owner->frame;
        p->part[i] = shown ? p->count : SIZE_MAX;
        if (shown)
        {
            p->texts[p->count++] = litryn_render_frame_display(children[i].owner->frame);
        }
    }
    return LITRYN_OK;
}

/* The lines of the pages painted, in paint order: each run of the scene's in one frame. */
static void order_make(const litryn_native_scene *s, const litryn_page_rows *rows,
                       const page_window *w, const size_t *part, litryn_text_svg_line *order)
{
    const litryn_native_scene_run *runs = s->runs.data;
    for (size_t k = 0; k < w->count; ++k)
    {
        const size_t page = w->pages[k];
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
            litryn_text_svg_line *at =
                order + litryn_native_scene_line_here(w, rows, page, run->first_line);
            for (size_t i = 0; i < run->count; ++i, ++line.line)
            {
                at[i] = line;
            }
        }
    }
}

/* What a PDF's pages say besides their paint: the structure, made for the same pages, and each
 * story's semantic lists. */
typedef struct page_reading
{
    litryn_native_scene_structure structure;
    const litryn_native_semantic_lists *semantic;
} page_reading;

/* The scene's paint records on the pages of the window, by its numbers. `reading` (a PDF's, else
 * NULL) says what element a figure is read in: of its own line, or by itself where that stands on
 * another page. The editor's pages say nothing of it. */
static litryn_result graphics_here(const litryn_native_scene *s, const litryn_page_rows *rows,
                                   const page_window *w, const story_parts *parts,
                                   const page_reading *reading, litryn_vector *out)
{
    const litryn_text_svg_graphic *graphics = s->graphics.data;
    size_t count = 0;
    for (size_t k = 0; k < w->count; ++k)
    {
        for (size_t g = graphics_from(s, w->pages[k]);
             g < s->graphics.length && graphics[g].page == w->pages[k]; ++g)
        {
            ++count;
        }
    }
    TRY(litryn_vector_reserve_exact(out, count));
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
            here.figure_line = SIZE_MAX;
            if (reading && here.figure && graphics[g].figure_line != SIZE_MAX)
            {
                /* Its line's page is known while that is not built. */
                REQUIRE(here.figure_text < s->children.length);
                const child *c = (const child *)s->children.data + here.figure_text;
                const size_t stands =
                    graphics[g].figure_line < c->placed_lines
                        ? litryn_native_line_page(&c->display, c->stand, graphics[g].figure_line)
                        : page;
                here.figure_elsewhere = (stands > page) - (stands < page);
                const size_t line =
                    here.figure_elsewhere || graphics[g].figure_line >= c->placed_lines
                        ? SIZE_MAX
                        : litryn_native_scene_shown_line(s, here.figure_text,
                                                         graphics[g].figure_line);
                here.figure_line = line == SIZE_MAX
                                       ? SIZE_MAX
                                       : litryn_native_scene_line_here(w, rows, page, line);
                here.figure_tag = litryn_native_scene_structure_figure(
                    &reading->structure, s, reading->semantic, parts->part, &graphics[g]);
            }
            if (reading && here.page_picture)
            {
                here.page_picture -= reading->structure.pictures_before;
            }
            TRY(litryn_vector_push(out, &here, sizeof(here)));
        }
    }
    return LITRYN_OK;
}

/* What the window's pages are painted from, each list the window's own. */
typedef struct window_paint
{
    litryn_page_box *boxes;
    litryn_text_svg_page_extent *bleed;
    litryn_text_svg_line *order;
    litryn_vector graphics, repeated;
    repeat_paint repeats;
    litryn_text_svg_graphic *painted; /* Those of the two lists the publication takes. */
} window_paint;

static size_t window_paint_bytes(const page_window *w, const window_paint *p)
{
    const repeat_paint *r = &p->repeats;
    return w->count * (sizeof(*p->boxes) + sizeof(*p->bleed)) + w->lines * sizeof(*p->order) +
           p->graphics.capacity * sizeof(litryn_text_svg_graphic) +
           p->repeated.capacity * sizeof(repeat_key) +
           (r->order ? (r->lines + r->count) * sizeof(*r->order) + r->count * sizeof(*r->places) +
                           r->graphic_count * sizeof(*r->graphics)
                     : 0);
}

static void window_paint_release(litryn_allocator a, const page_window *w, window_paint *p)
{
    repeat_release(&p->repeats);
    litryn_vector_destroy(&p->repeated);
    litryn_vector_destroy(&p->graphics);
    litryn_deallocate(a, p->order, p->order ? w->lines * sizeof(*p->order) : 0,
                      _Alignof(litryn_text_svg_line));
    litryn_deallocate(a, p->bleed, p->bleed ? w->count * sizeof(*p->bleed) : 0,
                      _Alignof(litryn_text_svg_page_extent));
    litryn_deallocate(a, p->boxes, p->boxes ? w->count * sizeof(*p->boxes) : 0,
                      _Alignof(litryn_page_box));
    *p = (window_paint){0};
}

/* The publication of the window's pages (one at least), with `reading` a PDF's, whose structure is
 * renumbered to its lines and grows within `room`. What it holds until released may be some of it
 * after a failure. */
static litryn_result window_paint_make(const litryn_native_scene *s, litryn_allocator a,
                                       const litryn_inspection_view *placed, const page_window *w,
                                       const story_parts *parts, page_reading *reading, size_t room,
                                       window_paint *p, litryn_text_svg_publication *out)
{
    TRY(litryn_allocate(a, w->count * sizeof(*p->boxes), _Alignof(litryn_page_box),
                        (void **)&p->boxes));
    TRY(litryn_allocate(a, w->count * sizeof(*p->bleed), _Alignof(litryn_text_svg_page_extent),
                        (void **)&p->bleed));
    const litryn_text_svg_page_extent *bleed = s->bleed.data;
    for (size_t k = 0; k < w->count; ++k)
    {
        p->boxes[k] = placed->page_boxes[w->pages[k]];
        p->bleed[k] =
            w->pages[k] < s->bleed.length ? bleed[w->pages[k]] : (litryn_text_svg_page_extent){0};
    }
    if (w->lines)
    {
        REQUIRE(parts->part); /* A line is some story's. */
        TRY(litryn_allocate(a, w->lines * sizeof(*p->order), _Alignof(litryn_text_svg_line),
                            (void **)&p->order));
        order_make(s, placed->rows, w, parts->part, p->order);
    }
    TRY(litryn_vector_init(&p->graphics, a, sizeof(litryn_text_svg_graphic),
                           _Alignof(litryn_text_svg_graphic)));
    TRY(graphics_here(s, placed->rows, w, parts, reading, &p->graphics));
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
    TRY(lists.repeat_count
            ? repeat_build(a, &lists, reading ? &reading->structure : NULL, room, &p->repeats)
            : LITRYN_OK);
    p->painted = lists.repeat_count ? p->repeats.graphics : p->graphics.data;
    *out =
        (litryn_text_svg_publication){.pages = p->boxes,
                                      .page_count = w->count,
                                      .texts = parts->texts,
                                      .text_count = parts->count,
                                      .lines = lists.repeat_count ? p->repeats.order : p->order,
                                      .line_count = w->lines + lists.repeat_count,
                                      .graphics = p->painted,
                                      .graphic_count = lists.graphic_count,
                                      .records = s->limits.records - w->lines - lists.repeat_count};
    return LITRYN_OK;
}

static litryn_text_svg_inks scene_inks(const litryn_native_scene *s,
                                       const litryn_text_svg_pdfx *pdfx)
{
    return (litryn_text_svg_inks){.spots = s->spots.data,
                                  .spot_count = s->spots.length,
                                  .cmyk_profile =
                                      s->cmyk_profile.length ? s->cmyk_profile.data : NULL,
                                  .cmyk_profile_length = s->cmyk_profile.length,
                                  .pdfx = pdfx};
}

/* Less room by what is held: LITRYN_ERROR_LIMIT when that leaves none. */
static litryn_result storage_less(litryn_text_svg_limits *limits, size_t held)
{
    if (held >= limits->storage_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    limits->storage_bytes -= held;
    return LITRYN_OK;
}

/* The window's pages added to a PDF, within the room `limits` leaves beside the structure's
 * document part; *peak is raised to what was held for it. */
static litryn_result pdf_pages_add(const litryn_native_scene *s, litryn_allocator a,
                                   const litryn_inspection_view *placed, const page_window *w,
                                   const story_parts *parts, page_reading *reading,
                                   const litryn_text_svg_inks *inks, litryn_text_svg_limits limits,
                                   litryn_text_svg_pdf *pdf, size_t *peak)
{
    TRY(litryn_native_scene_structure_pages(&reading->structure, s, limits.storage_bytes,
                                            reading->semantic, parts->part, placed->rows, w));
    window_paint p = {0};
    pixel_graphics pixels = {0};
    litryn_text_svg_publication publication = {0};
    litryn_result r =
        window_paint_make(s, a, placed, w, parts, reading, limits.storage_bytes, &p, &publication);
    const size_t held =
        litryn_native_scene_structure_bytes(&reading->structure) + window_paint_bytes(w, &p);
    r = r == LITRYN_OK ? storage_less(&limits, held) : r;
    const size_t room = limits.storage_bytes;
    r = r == LITRYN_OK ? pixels_acquire(s, a, p.painted, publication.graphic_count,
                                        &limits.storage_bytes, &pixels)
                       : r;
    if (r == LITRYN_OK)
    {
        publication.inks = inks;
        publication.bleed = p.bleed;
        limits.repeats = p.repeats.places;
        limits.repeat_count = p.repeats.count;
        r = litryn_text_svg_pdf_add(pdf, &publication, &reading->structure.structure, limits);
        const size_t most = held + (room - limits.storage_bytes);
        *peak = most > *peak ? most : *peak;
    }
    pixels_release(a, &pixels);
    window_paint_release(a, w, &p);
    return r;
}

struct litryn_native_scene_pdf_file
{
    litryn_allocator allocator;
    const litryn_native_scene *scene; /* The document's, some of its pages perhaps pending. */
    size_t page_count, added;         /* Its pages, and how many of them are added. */
    size_t lines;                     /* The stories' lines on those added. */
    litryn_text_svg_limits limits;    /* What each window may take, beside all that is held. */
    size_t *pages;                    /* Room for every page's number. */
    /* The texts' semantic lists, one for each: a story's from first to last, a copy's of a repeated
     * text while its page is added. */
    litryn_native_semantic_lists *lists;
    size_t held, peak; /* What is held from first to last, and for the dearest window. */
    page_reading reading;
    litryn_text_svg_pdfx pdfx;
    litryn_text_svg_inks inks;
    litryn_text_svg_pdf *pdf;
};

static void lists_release(litryn_native_semantic_lists *l)
{
    if (l->tags.element_size)
    {
        litryn_native_semantic_lists_destroy(l);
    }
    *l = (litryn_native_semantic_lists){0};
}

void litryn_native_scene_pdf_destroy(litryn_native_scene_pdf_file *f)
{
    if (!f)
    {
        return;
    }
    const litryn_allocator a = f->allocator;
    litryn_text_svg_pdf_destroy(f->pdf);
    litryn_native_scene_structure_release(&f->reading.structure);
    const size_t texts = f->lists ? f->scene->children.length : 0;
    for (size_t i = 0; i < texts; ++i)
    {
        lists_release(&f->lists[i]);
    }
    litryn_deallocate(a, f->lists, texts * sizeof(*f->lists),
                      _Alignof(litryn_native_semantic_lists));
    litryn_deallocate(a, f->pages, f->pages ? f->page_count * sizeof(*f->pages) : 0,
                      _Alignof(size_t));
    litryn_deallocate(a, f, sizeof(*f), _Alignof(litryn_native_scene_pdf_file));
}

/* The semantic lists of texts [first, end) of `s` that `part` does not leave out, read whole from
 * their chunks, and their bytes added to *held. */
static litryn_result lists_read(litryn_native_scene_pdf_file *f, const litryn_native_scene *s,
                                size_t first, size_t end, const size_t *part, size_t *held)
{
    const child *children = s->children.data;
    for (size_t i = first; i < end; ++i)
    {
        if (part && part[i] == SIZE_MAX)
        {
            continue;
        }
        litryn_native_semantic_lists *l = &f->lists[i];
        const litryn_result r = litryn_native_semantics_lists(f->allocator, children[i].owner, l);
        if (r != LITRYN_OK)
        {
            *l = (litryn_native_semantic_lists){0}; /* Nothing after a failure. */
            return r;
        }
        const litryn_vector *parts[] = {&l->tags,  &l->links, &l->spans,          &l->formulas,
                                        &l->notes, &l->bytes, &l->paragraph_tags, &l->line_tags};
        for (size_t k = 0; k < sizeof(parts) / sizeof(parts[0]); ++k)
        {
            *held += parts[k]->capacity * parts[k]->element_size; /* Each was allocated. */
        }
    }
    return LITRYN_OK;
}

static litryn_result pdf_open(litryn_native_scene_pdf_file *f, const litryn_publishing *graph,
                              const int64_t *pdfx_time)
{
    const litryn_native_scene *s = f->scene;
    const litryn_allocator a = f->allocator;
    /* The editor previews the paper's colour; output, PDF or standalone SVG, does not paint the
     * paper (LANGUAGE §5). */
    f->limits.paper_set = false;
    f->limits.publication = s->identity.frame;
    /* PDF/X-4 (a tool setting): when made, and the identity a blank publication has no
     * structure for. */
    f->pdfx.time = pdfx_time ? *pdfx_time : 0;
    for (size_t i = 0; i < 4; ++i)
    {
        f->pdfx.identity[i] = (const unsigned char *)s->document_identity.data + s->identity_at[i];
        f->pdfx.identity_length[i] = s->identity_length[i];
    }
    f->inks = scene_inks(s, pdfx_time ? &f->pdfx : NULL);
    const size_t texts = s->children.length;
    REQUIRE(texts <= SIZE_MAX / sizeof(*f->lists) && s->single_story_count <= texts);
    f->held = sizeof(*f) + texts * sizeof(*f->lists) + f->page_count * sizeof(size_t);
    if (texts)
    {
        TRY(litryn_allocate(a, texts * sizeof(*f->lists), _Alignof(litryn_native_semantic_lists),
                            (void **)&f->lists));
        memset(f->lists, 0, texts * sizeof(*f->lists));
    }
    TRY(lists_read(f, s, 0, s->single_story_count, NULL, &f->held));
    TRY(litryn_allocate(a, f->page_count * sizeof(*f->pages), _Alignof(size_t),
                        (void **)&f->pages));
    TRY(storage_less(&f->limits, f->held));
    f->reading.semantic = f->lists;
    TRY(litryn_native_scene_structure_make(s, graph, a, f->limits.storage_bytes, f->lists,
                                           &f->reading.structure));
    return litryn_text_svg_pdf_begin(a, f->page_count, &f->inks, f->limits, &f->pdf);
}

litryn_result litryn_native_scene_pdf_begin(const litryn_native_scene *s,
                                            const litryn_publishing *graph, litryn_allocator a,
                                            const int64_t *pdfx_time, litryn_text_svg_limits limits,
                                            litryn_native_scene_pdf_file **out)
{
    REQUIRE(s && out && litryn_allocator_is_valid(a));
    REQUIRE(graph || !litryn_native_scene_stopped(s));
    TRY(s->bleed_status);
    /* A PDF holds pages: a scene with none is refused, never written as anything else. */
    REQUIRE(s->bleed.length);
    litryn_native_scene_pdf_file *f = NULL;
    TRY(litryn_allocate(a, sizeof(*f), _Alignof(litryn_native_scene_pdf_file), (void **)&f));
    *f = (litryn_native_scene_pdf_file){
        .allocator = a, .scene = s, .page_count = s->bleed.length, .limits = limits};
    const litryn_result r = pdf_open(f, graph, pdfx_time);
    if (r != LITRYN_OK)
    {
        litryn_native_scene_pdf_destroy(f);
        return r;
    }
    *out = f;
    return LITRYN_OK;
}

litryn_result litryn_native_scene_pdf_add(litryn_native_scene_pdf_file *f,
                                          const litryn_native_scene *s, size_t count)
{
    REQUIRE(f && s && count && count <= f->page_count - f->added &&
            s->children.length == f->scene->children.length &&
            s->single_story_count == f->scene->single_story_count);
    const litryn_allocator a = f->allocator;
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    TRY(litryn_native_inspection_get(s->inspection, &placed, &placed_work));
    REQUIRE(placed.rows && placed.page_boxes && placed.rows->run_count == s->runs.length &&
            placed.pages == f->page_count && s->bleed.length == f->page_count);
    for (size_t k = 0; k < count; ++k)
    {
        f->pages[k] = f->added + k;
    }
    page_window w;
    TRY(window_open(s, a, placed.rows, f->pages, count, &w));
    size_t lines = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_page_lines *on = &placed.rows->pages[f->pages[k]];
        for (size_t h = 0; h < on->run_count; ++h)
        {
            const litryn_native_scene_run *run = (const litryn_native_scene_run *)s->runs.data +
                                                 (size_t)(on->runs - placed.rows->runs) + h;
            lines += run->owner.story < s->single_story_count ? on->runs[h].count : 0;
        }
    }
    story_parts parts = {0};
    litryn_result r = parts_make(s, a, placed.rows, &w, &parts);
    size_t held = (f->page_count + count) * sizeof(size_t) +
                  parts.stories * (sizeof(size_t) + sizeof(void *));
    const size_t copies = s->single_story_count;
    r = r == LITRYN_OK ? lists_read(f, s, copies, s->children.length, parts.part, &held) : r;
    for (size_t i = 0; r == LITRYN_OK && s != f->scene && i < copies; ++i)
    {
        r = parts.part[i] != SIZE_MAX
                ? litryn_native_semantics_boxes(((const child *)s->children.data)[i].owner,
                                                &f->lists[i])
                : LITRYN_OK;
    }
    litryn_text_svg_limits limits = f->limits;
    r = r == LITRYN_OK ? storage_less(&limits, held) : r;
    size_t peak = 0;
    r = r == LITRYN_OK
            ? pdf_pages_add(s, a, &placed, &w, &parts, &f->reading, &f->inks, limits, f->pdf, &peak)
            : r;
    f->peak = held + peak > f->peak ? held + peak : f->peak;
    f->added += r == LITRYN_OK ? count : 0;
    f->lines += r == LITRYN_OK ? lines : 0;
    for (size_t i = copies; i < s->children.length; ++i)
    {
        lists_release(&f->lists[i]);
    }
    parts_release(a, &parts);
    window_close(a, placed.rows, &w);
    return r;
}

litryn_result litryn_native_scene_pdf_end(litryn_native_scene_pdf_file *f, litryn_vector *out,
                                          litryn_text_svg_work *work)
{
    REQUIRE(f && out && work && f->added == f->page_count);
    /* Each line of each story stood on one of them. */
    size_t lines = 0;
    for (size_t i = 0; i < f->scene->single_story_count; ++i)
    {
        lines += ((const child *)f->scene->children.data)[i].placed_lines;
    }
    REQUIRE(f->lines == lines);
    litryn_text_svg_work observed;
    TRY(litryn_text_svg_pdf_end(f->pdf, &f->reading.structure.structure, out, &observed));
    observed.peak_bytes += f->held + f->peak;
    *work = observed;
    return LITRYN_OK;
}

size_t litryn_native_scene_pages_step(size_t pages, size_t taken)
{
    const size_t step = pages / 16 > 32 ? pages / 16 : 32;
    const size_t left = pages - taken;
    return left < step ? left : step;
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
    story_parts parts = {0};
    litryn_text_svg_publication publication = {0};
    litryn_result r = parts_make(s, a, placed.rows, &w, &parts);
    r = r == LITRYN_OK ? window_paint_make(s, a, &placed, &w, &parts, NULL, 0, &p, &publication)
                       : r;
    if (r == LITRYN_OK)
    {
        publication.inks = &inks;
        limits.repeats = p.repeats.places;
        limits.repeat_count = p.repeats.count;
        paging->numbers = pages;
        r = litryn_text_svg_publication_pages(a, &publication, limits, work, paging);
        paging->numbers = NULL;
    }
    window_paint_release(a, &w, &p);
    parts_release(a, &parts);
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
    REQUIRE(s && out && work && litryn_allocator_is_valid(a));
    TRY(s->bleed_status);
    litryn_inspection_view placed;
    litryn_inspection_work placed_work;
    TRY(litryn_native_inspection_get(s->inspection, &placed, &placed_work));
    REQUIRE(placed.rows && placed.page_boxes && placed.rows->run_count == s->runs.length);
    page_window w;
    TRY(window_open(s, a, placed.rows, &page, 1, &w));
    limits.paper_set = false;
    limits.publication = s->identity.frame;
    const litryn_text_svg_inks inks = scene_inks(s, NULL);
    window_paint p = {0};
    story_parts parts = {0};
    litryn_text_svg_publication publication = {0};
    litryn_text_svg_work observed;
    litryn_result r = parts_make(s, a, placed.rows, &w, &parts);
    r = r == LITRYN_OK ? window_paint_make(s, a, &placed, &w, &parts, NULL, 0, &p, &publication)
                       : r;
    const size_t held = s->children.length * (sizeof(size_t) + sizeof(void *)) +
                        (placed.pages + 1) * sizeof(size_t) + window_paint_bytes(&w, &p);
    r = r == LITRYN_OK ? storage_less(&limits, held) : r;
    if (r == LITRYN_OK)
    {
        publication.inks = &inks;
        publication.bleed = p.bleed;
        limits.repeats = p.repeats.places;
        limits.repeat_count = p.repeats.count;
        r = litryn_text_svg_publication_page(a, &publication, 0, limits, out, &observed);
    }
    if (r == LITRYN_OK)
    {
        observed.peak_bytes += held;
        *work = observed;
    }
    window_paint_release(a, &w, &p);
    parts_release(a, &parts);
    window_close(a, placed.rows, &w);
    return r;
}
