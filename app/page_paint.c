#include "page_paint.h"
#include "hash_slot.h"
#include <string.h>

#define TRY(x) \
    do \
    { \
        const litryn_result status_ = (x); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)
#define REQUIRE(x) \
    do \
    { \
        if (!(x)) \
        { \
            return LITRYN_ERROR_INVALID_ARGUMENT; \
        } \
    } while (0)

/* A page that places pictures (litryn_page_part.flags). */
#define PAGE_PICTURES 2u
/* How many names of lines are one key of the pages that draw them. */
#define LINE_NAMES 64u

/* The definition of a picture's file, one however many pages place it. */
typedef struct page_picture
{
    litryn_allocator allocator;
    size_t references;
    unsigned char digest[32];
    litryn_section_segment *definition;
} page_picture;

/* What a page paints. Its segment is its `<svg class="page">` element, one unit cut at its lines:
 * its lead and what is round a line are of kind 1, a line's records of kind 5. */
typedef struct page_paint
{
    litryn_page_part part;
    size_t bytes; /* Of this, and what it points into. */
    /* Its lines with glyphs that have a name, in paint order. */
    litryn_text_svg_painted_line *lines;
    size_t line_count;
    litryn_text_svg_glyph *glyphs; /* What it draws, each once, ascending. */
    size_t glyph_count;
    page_picture **pictures; /* What it places, each once, held. */
    size_t picture_count;
    unsigned char *frames; /* What its section says of its frames. */
    size_t frames_length;
} page_paint;

/* How many pages draw a glyph. */
typedef struct glyph_use
{
    litryn_text_svg_glyph glyph;
    size_t pages;
} glyph_use;

/* The opening of a page's section, after the end of the one before, and what it follows from
 * beside its number. */
typedef struct page_tag
{
    litryn_section_segment *segment;
    const page_paint *paint; /* The page's, held by its row. */
    litryn_text_svg_spread_page spread;
    bool overfull; /* The page before. */
} page_tag;

/* Pictures in the order they were put in, found by their files: `table` holds one past a
 * picture's place in `list` at its slot. */
typedef struct picture_set
{
    litryn_vector list;  /* page_picture *, borrowed. */
    litryn_vector table; /* size_t, a power of two of them. */
} picture_set;

static void picture_drop(page_picture *x)
{
    if (x && !--x->references)
    {
        litryn_section_segment_drop(x->definition);
        litryn_deallocate(x->allocator, x, sizeof(*x), _Alignof(page_picture));
    }
}

static litryn_u64 picture_key(const unsigned char digest[32])
{
    litryn_u64 key;
    memcpy(&key, digest, sizeof(key));
    return key;
}

/* What a page is found by for a line drawn again: the stretch of names that the line's is in. Lines
 * made together have names one after another, so a page has few of these. */
static litryn_u64 line_key(litryn_u64 name)
{
    return litryn_section_hash_mix(0, name / LINE_NAMES);
}

static litryn_result pictures_init(picture_set *set, litryn_allocator a)
{
    TRY(litryn_vector_init(&set->list, a, sizeof(page_picture *), _Alignof(page_picture *)));
    return litryn_vector_init(&set->table, a, sizeof(size_t), _Alignof(size_t));
}

static void pictures_destroy(picture_set *set)
{
    litryn_vector_destroy(&set->list);
    litryn_vector_destroy(&set->table);
}

/* The slot of the picture of this file: its own, or the free one it would take. */
static size_t picture_slot(const picture_set *set, const unsigned char digest[32])
{
    page_picture *const *list = set->list.data;
    const size_t *table = set->table.data;
    const size_t mask = set->table.length - 1;
    size_t at = litryn_hash_slot(picture_key(digest), mask);
    while (table[at] && memcmp(list[table[at] - 1]->digest, digest, sizeof(list[0]->digest)))
    {
        at = (at + 1) & mask;
    }
    return at;
}

static page_picture *picture_in(const picture_set *set, const unsigned char digest[32])
{
    const size_t *table = set->table.data;
    const size_t place = set->table.length ? table[picture_slot(set, digest)] : 0;
    return place ? ((page_picture *const *)set->list.data)[place - 1] : NULL;
}

/* A picture that is not in the set yet. */
static litryn_result picture_add(picture_set *set, page_picture *x)
{
    if (2 * (set->list.length + 1) > set->table.length)
    {
        const size_t slots = set->table.length ? 2 * set->table.length : 16;
        TRY(litryn_vector_reserve(&set->table, slots));
        memset(set->table.data, 0, slots * sizeof(size_t));
        set->table.length = slots;
        page_picture *const *list = set->list.data;
        for (size_t i = 0; i < set->list.length; ++i)
        {
            ((size_t *)set->table.data)[picture_slot(set, list[i]->digest)] = i + 1;
        }
    }
    const size_t at = picture_slot(set, x->digest);
    TRY(litryn_vector_append(&set->list, &x, 1));
    ((size_t *)set->table.data)[at] = set->list.length;
    return LITRYN_OK;
}

/* A segment of `count` entries of one unit holding `bytes`. */
static litryn_result unit_segment(litryn_allocator a, const unsigned char *bytes, size_t length,
                                  litryn_section_entry *entries, size_t count,
                                  litryn_section_segment **out)
{
    litryn_section_unit *unit = NULL;
    TRY(litryn_section_unit_create(a, bytes, length, &unit));
    for (size_t k = 0; k < count; ++k)
    {
        entries[k].unit = unit;
    }
    const litryn_result s = litryn_section_segment_create(a, entries, count, NULL, 0, out);
    litryn_section_unit_drop(unit);
    return s;
}

static litryn_result definition_segment(litryn_allocator a, const litryn_vector *bytes,
                                        litryn_section_segment **out)
{
    litryn_section_entry all = {.length = bytes->length, .kind = 1};
    return unit_segment(a, bytes->data, bytes->length, &all, 1, out);
}

/* A segment of kind 0: what stands between units. */
static litryn_result plain_segment(litryn_allocator a, const litryn_vector *bytes,
                                   litryn_section_segment **out)
{
    const litryn_section_entry all = {.length = bytes->length};
    return litryn_section_segment_create(a, &all, 1, bytes->data, bytes->length, out);
}

/* The pages being painted. */
typedef struct painting
{
    const litryn_page_body_request *request; /* Its last bodies painted as this one is. */
    const litryn_native_scene_sheets *sheets;
    litryn_page_part *const *near;
    litryn_page_part **out;
    litryn_vector exact, places; /* The pages handed to the painter, and their places in `out`. */
    size_t done;                 /* How many it has given. */
    size_t line; /* Of what stood in the page's place, the line after the last one found there. */
    picture_set pictures; /* What these pages place, a reference each. */
    /* Of the page given: its segment's entries, the keys of its lines, each once, and the
     * pictures it places. */
    litryn_vector entries, keys, placed;
    litryn_vector bytes;
    litryn_page_body_work *work;
} painting;

static const unsigned char *paint_bytes(const page_paint *p)
{
    return litryn_section_entry_bytes(p->part.segment, 0);
}

/* The line of this name in a paint, looked for from line `from` on. */
static bool line_in(const page_paint *p, litryn_u64 name, size_t from,
                    litryn_text_svg_line_text *out, size_t *next)
{
    for (size_t n = 0; n < p->line_count; ++n)
    {
        const size_t k = from < p->line_count - n ? from + n : from + n - p->line_count;
        const litryn_text_svg_painted_line *line = &p->lines[k];
        if (line->name == name)
        {
            *out = (litryn_text_svg_line_text){.bytes = paint_bytes(p) + line->start,
                                               .length = line->end - line->start,
                                               .head = line->head};
            *next = k + 1;
            return true;
        }
    }
    return false;
}

typedef struct line_search
{
    litryn_u64 name;
    litryn_text_svg_line_text *out;
} line_search;

static bool line_accept(void *user, size_t page, const void *record)
{
    (void)page;
    const line_search *s = user;
    size_t next;
    return line_in(record, s->name, 0, s->out, &next);
}

static bool line_before(void *user, litryn_u64 name, litryn_text_svg_line_text *out)
{
    painting *p = user;
    const size_t *places = p->places.data;
    const page_paint *near =
        p->done < p->places.length ? (const page_paint *)p->near[places[p->done]] : NULL;
    if (near && near->line_count &&
        line_in(near, name, p->line < near->line_count ? p->line : 0, out, &p->line))
    {
        return true;
    }
    line_search s = {name, out};
    const litryn_page_body *last = p->request->last;
    return last && litryn_driver_sequence_lookup(last->pages.sequence, line_key(name), 0,
                                                 line_accept, &s) != SIZE_MAX;
}

typedef struct picture_search
{
    const unsigned char *digest;
    page_picture *found;
} picture_search;

static bool picture_accept(void *user, size_t page, const void *record)
{
    (void)page;
    picture_search *s = user;
    const page_paint *p = record;
    for (size_t k = 0; !s->found && k < p->picture_count; ++k)
    {
        s->found = memcmp(p->pictures[k]->digest, s->digest, sizeof(p->pictures[k]->digest))
                       ? NULL
                       : p->pictures[k];
    }
    return s->found != NULL;
}

/* The picture of an image's file, defined now where none of the pages before places it. */
static litryn_result picture_of(painting *p, const litryn_text_svg_image *image, page_picture **out)
{
    *out = picture_in(&p->pictures, image->digest);
    if (*out)
    {
        return LITRYN_OK;
    }
    const litryn_page_body *last = p->request->last;
    picture_search search = {.digest = image->digest};
    if (last && !p->request->verify)
    {
        (void)litryn_driver_sequence_lookup(last->pages.sequence, picture_key(image->digest), 0,
                                            picture_accept, &search);
    }
    page_picture *x = search.found;
    if (x)
    {
        ++x->references;
    }
    else
    {
        const litryn_allocator a = p->request->store;
        TRY(litryn_allocate(a, sizeof(*x), _Alignof(page_picture), (void **)&x));
        *x = (page_picture){.allocator = a, .references = 1};
        memcpy(x->digest, image->digest, sizeof(x->digest));
        litryn_vector_clear(&p->bytes);
        litryn_result s = litryn_text_svg_image_definition(&p->bytes, image);
        s = s == LITRYN_OK ? definition_segment(a, &p->bytes, &x->definition) : s;
        if (s != LITRYN_OK)
        {
            picture_drop(x);
            return s;
        }
    }
    const litryn_result s = picture_add(&p->pictures, x);
    if (s != LITRYN_OK)
    {
        picture_drop(x);
        return s;
    }
    *out = x;
    return LITRYN_OK;
}

static void paint_release(litryn_page_part *part)
{
    page_paint *p = (page_paint *)part;
    for (size_t k = 0; k < p->picture_count; ++k)
    {
        picture_drop(p->pictures[k]);
    }
    litryn_deallocate(part->allocator, p, p->bytes, _Alignof(page_paint));
}

/* A paint with room for so much, one reference, and nothing in it. */
static litryn_result paint_create(litryn_allocator a, size_t lines, size_t keys, size_t glyphs,
                                  size_t pictures, size_t frames, page_paint **out)
{
    /* In order of their alignment, none greater than the one before. */
    const size_t counts[] = {lines, keys, glyphs, pictures, frames};
    const size_t sizes[] = {sizeof(litryn_text_svg_painted_line), sizeof(litryn_u64),
                            sizeof(litryn_text_svg_glyph), sizeof(page_picture *), 1};
    size_t at[sizeof(counts) / sizeof(*counts)];
    size_t bytes = sizeof(page_paint);
    for (size_t k = 0; k < sizeof(counts) / sizeof(*counts); ++k)
    {
        at[k] = bytes;
        if (counts[k] > (SIZE_MAX - bytes) / sizes[k])
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes += counts[k] * sizes[k];
    }
    unsigned char *base = NULL;
    TRY(litryn_allocate(a, bytes, _Alignof(page_paint), (void **)&base));
    memset(base, 0, bytes);
    page_paint *p = (page_paint *)(void *)base;
    p->part = (litryn_page_part){.allocator = a,
                                 .references = 1,
                                 .release = paint_release,
                                 .keys = (const litryn_u64 *)(const void *)(base + at[1])};
    p->bytes = bytes;
    p->lines = (litryn_text_svg_painted_line *)(void *)(base + at[0]);
    p->glyphs = (litryn_text_svg_glyph *)(void *)(base + at[2]);
    p->pictures = (page_picture **)(void *)(base + at[3]);
    p->frames = base + at[4];
    *out = p;
    return LITRYN_OK;
}

/* The entries of a page's unit, and what its lines are found by. */
static litryn_result lines_read(painting *p, const litryn_text_svg_painted_page *painted)
{
    litryn_vector_clear(&p->entries);
    litryn_vector_clear(&p->keys);
    size_t at = 0;
    for (size_t k = 0; k <= painted->line_count; ++k)
    {
        const litryn_text_svg_painted_line *line =
            k < painted->line_count ? &painted->lines[k] : NULL;
        const size_t start = line ? line->start : painted->paint_length;
        REQUIRE(start >= at && start <= painted->paint_length);
        const litryn_section_entry round = {.offset = at, .length = start - at, .kind = 1};
        TRY(round.length ? litryn_vector_push(&p->entries, &round, sizeof(round)) : LITRYN_OK);
        if (!line)
        {
            break;
        }
        REQUIRE(line->end > start && line->end <= painted->paint_length);
        const litryn_section_entry own = {.offset = start, .length = line->end - start, .kind = 5};
        TRY(litryn_vector_push(&p->entries, &own, sizeof(own)));
        at = line->end;
        const litryn_u64 key = line_key(line->name);
        const litryn_u64 *keys = p->keys.data;
        /* Lines of one chunk mostly follow one another. */
        size_t of = p->keys.length;
        while (of && keys[of - 1] != key)
        {
            --of;
        }
        TRY(line->name && !of ? litryn_vector_push(&p->keys, &key, sizeof(key)) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The pictures a page places, each once. */
static litryn_result pictures_read(painting *p, const litryn_text_svg_painted_page *painted)
{
    litryn_vector_clear(&p->placed);
    for (size_t k = 0; k < painted->graphic_count; ++k)
    {
        const litryn_text_svg_image *image = &painted->graphics[k].image;
        if (!litryn_text_svg_image_defined(image))
        {
            continue;
        }
        page_picture *x = NULL;
        TRY(picture_of(p, image, &x));
        page_picture *const *placed = p->placed.data;
        size_t of = p->placed.length;
        while (of && placed[of - 1] != x)
        {
            --of;
        }
        TRY(of ? LITRYN_OK : litryn_vector_push(&p->placed, &x, sizeof(page_picture *)));
    }
    return LITRYN_OK;
}

/* Whether a paint is these bytes, cut so. */
static bool paint_is(const page_paint *p, const litryn_text_svg_painted_page *painted,
                     const litryn_vector *cut)
{
    const litryn_section_segment *s = p->part.segment;
    const litryn_section_entry *entries = cut->data;
    bool is = s->length == painted->paint_length && s->count == cut->length &&
              !memcmp(paint_bytes(p), painted->paint, painted->paint_length);
    for (size_t k = 0; is && k < s->count; ++k)
    {
        is = s->entries[k].kind == entries[k].kind && s->entries[k].length == entries[k].length;
    }
    return is;
}

/* What the page given paints, in x. Painted as what stood in its place was, it is that. */
static litryn_result paint_fill(painting *p, const litryn_text_svg_painted_page *painted,
                                const page_paint *near, page_paint *x)
{
    litryn_u64 *keys = (litryn_u64 *)(uintptr_t)x->part.keys;
    x->part.key_count = p->keys.length;
    if (x->part.key_count)
    {
        memcpy(keys, p->keys.data, x->part.key_count * sizeof(*keys));
    }
    page_picture *const *placed = p->placed.data;
    for (; x->picture_count < p->placed.length; ++x->picture_count)
    {
        x->pictures[x->picture_count] = placed[x->picture_count];
        ++placed[x->picture_count]->references;
        keys[x->part.key_count++] = picture_key(placed[x->picture_count]->digest);
    }
    x->part.flags = x->picture_count ? PAGE_PICTURES : 0;
    for (size_t k = 0; k < painted->line_count; ++k)
    {
        if (painted->lines[k].name)
        {
            x->lines[x->line_count++] = painted->lines[k];
        }
    }
    x->glyph_count = painted->glyph_count;
    if (x->glyph_count)
    {
        memcpy(x->glyphs, painted->glyphs, x->glyph_count * sizeof(*x->glyphs));
    }
    x->frames_length = painted->frames_length;
    if (x->frames_length)
    {
        memcpy(x->frames, painted->frames, x->frames_length);
    }
    if (near && paint_is(near, painted, &p->entries))
    {
        x->part.segment = near->part.segment;
        litryn_section_segment_hold(x->part.segment);
        return LITRYN_OK;
    }
    return unit_segment(p->request->store, painted->paint, painted->paint_length, p->entries.data,
                        p->entries.length, &x->part.segment);
}

static litryn_result page_given(void *user, const litryn_text_svg_painted_page *painted)
{
    painting *p = user;
    REQUIRE(painted->page == p->done && p->done < p->places.length);
    const size_t at = ((const size_t *)p->places.data)[p->done++];
    p->line = 0;
    TRY(lines_read(p, painted));
    TRY(pictures_read(p, painted));
    page_paint *x = NULL;
    TRY(paint_create(p->request->store, painted->line_count, p->keys.length + p->placed.length,
                     painted->glyph_count, p->placed.length, painted->frames_length, &x));
    const litryn_result s = paint_fill(p, painted, (const page_paint *)p->near[at], x);
    if (s != LITRYN_OK)
    {
        litryn_page_part_drop(&x->part);
        return s;
    }
    p->out[at] = &x->part;
    return LITRYN_OK;
}

/* What a page shows on which nothing has been set yet. */
static litryn_result blank_make(painting *p, size_t page, litryn_page_part **out)
{
    page_paint *x = NULL;
    TRY(paint_create(p->request->store, 0, 0, 0, 0, 0, &x));
    x->part.flags = LITRYN_PAGE_BLANK;
    litryn_vector_clear(&p->bytes);
    litryn_result s = litryn_text_svg_page_blank(&p->bytes, &p->sheets->boxes[page]);
    s = s == LITRYN_OK ? definition_segment(p->request->store, &p->bytes, &x->part.segment) : s;
    if (s != LITRYN_OK)
    {
        litryn_page_part_drop(&x->part);
        return s;
    }
    *out = &x->part;
    return LITRYN_OK;
}

static bool frames_same(const page_paint *a, const page_paint *b)
{
    return a == b || (a->frames_length == b->frames_length &&
                      (!a->frames_length || !memcmp(a->frames, b->frames, a->frames_length)));
}

static bool paint_same(const litryn_page_part *a, const litryn_page_part *b)
{
    const page_paint *x = (const page_paint *)a;
    const page_paint *y = (const page_paint *)b;
    bool same = a->flags == b->flags && litryn_section_segment_same(a->segment, b->segment) &&
                frames_same(x, y) && x->glyph_count == y->glyph_count &&
                x->picture_count == y->picture_count;
    for (size_t k = 0; same && k < x->glyph_count; ++k)
    {
        same = x->glyphs[k].face == y->glyphs[k].face && x->glyphs[k].glyph == y->glyphs[k].glyph;
    }
    for (size_t k = 0; same && k < x->picture_count; ++k)
    {
        same = !memcmp(x->pictures[k]->digest, y->pictures[k]->digest,
                       sizeof(x->pictures[k]->digest)) &&
               litryn_section_segment_same(x->pictures[k]->definition, y->pictures[k]->definition);
    }
    return same;
}

/* The exact pages painted, each in its place of 'out'. The reference paint takes no
 * line from a previous paint. */
static litryn_result pages_drawn(painting *p, bool reference, litryn_page_part **out)
{
    const litryn_page_body_request *r = p->request;
    litryn_text_svg_paging paging = {.page = page_given,
                                     .line = reference ? NULL : line_before,
                                     .user = p,
                                     .verify_copies = r->verify,
                                     .observe = reference ? NULL : r->observe,
                                     .observer = r->observer};
    litryn_text_svg_work svg = {0};
    p->out = out;
    p->done = 0;
    p->line = 0;
    TRY(litryn_native_scene_svg_pages(r->scene, r->scratch, r->limits, p->exact.data,
                                      p->exact.length, &svg, &paging));
    REQUIRE(p->done == p->exact.length);
    if (!reference)
    {
        *p->work = (litryn_page_body_work){.painted = p->done,
                                           .drawn_lines = paging.drawn_lines,
                                           .copied_lines = paging.copied_lines,
                                           .svg = svg};
    }
    return LITRYN_OK;
}

/* Each page painted is what the reference paints of it. */
static litryn_result pages_checked(painting *p, litryn_page_part *const *made, size_t count)
{
    const litryn_allocator a = p->request->scratch;
    litryn_page_part **again = NULL;
    const size_t bytes = count * sizeof(*again);
    TRY(litryn_allocate(a, bytes, _Alignof(litryn_page_part *), (void **)(void *)&again));
    memset((void *)again, 0, bytes);
    litryn_result s = pages_drawn(p, true, again);
    for (size_t k = 0; k < count; ++k)
    {
        s = s == LITRYN_OK && again[k] && !paint_same(made[k], again[k])
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : s;
        litryn_page_part_drop(again[k]);
    }
    litryn_deallocate(a, (void *)again, bytes, _Alignof(litryn_page_part *));
    return s;
}

static litryn_result paints_make(void *user, const size_t *pages, litryn_page_part *const *near,
                                 size_t count, litryn_page_part **out)
{
    painting *p = user;
    p->near = near;
    for (size_t k = 0; k < count; ++k)
    {
        if (p->sheets->pending && p->sheets->pending[pages[k]])
        {
            TRY(blank_make(p, pages[k], &out[k]));
            continue;
        }
        TRY(litryn_vector_push(&p->exact, &pages[k], sizeof(pages[k])));
        TRY(litryn_vector_push(&p->places, &k, sizeof(k)));
    }
    TRY(pages_drawn(p, false, out));
    return p->request->verify ? pages_checked(p, out, count) : LITRYN_OK;
}

/* A body whose pages are there being given the rest. */
typedef struct filling
{
    const litryn_page_body_request *request;
    const litryn_native_scene_sheets *sheets;
    litryn_page_body *body;
    /* The body that what stands is taken from, NULL to make it all, and which of its pages others
     * stand for now. */
    const litryn_page_body *last;
    const litryn_vector *changes;
    const litryn_vector *fonts; /* Those of a body before, for what pages keep; NULL for none. */
    litryn_vector bytes;
    litryn_text_svg_work *work;
} filling;

static const page_paint *paint_at(const litryn_page_body *b, litryn_driver_reader *reader,
                                  size_t page)
{
    return (const page_paint *)litryn_pages_part(&b->pages, reader, page);
}

static bool glyph_before(litryn_text_svg_glyph a, litryn_text_svg_glyph b)
{
    return a.face < b.face || (a.face == b.face && a.glyph < b.glyph);
}

/* What a page draws counted among the glyphs drawn, or no more. */
static litryn_result glyphs_count(litryn_vector *uses, const page_paint *p, bool draws)
{
    REQUIRE(p);
    glyph_use *use = uses->data;
    size_t fresh = 0; /* How many of them no page before draws. */
    for (size_t k = 0, at = 0; k < p->glyph_count; ++k)
    {
        while (at < uses->length && glyph_before(use[at].glyph, p->glyphs[k]))
        {
            ++at;
        }
        if (at < uses->length && !glyph_before(p->glyphs[k], use[at].glyph))
        {
            REQUIRE(draws || use[at].pages);
            use[at].pages += draws ? 1 : SIZE_MAX;
        }
        else
        {
            ++fresh;
        }
    }
    REQUIRE(draws || !fresh);
    TRY(litryn_vector_reserve(uses, uses->length + fresh));
    use = uses->data;
    /* Those are put in from the last on: every other moves once, to its place. */
    size_t from = uses->length;
    uses->length += fresh;
    for (size_t k = p->glyph_count, to = uses->length; to > from; --k)
    {
        const litryn_text_svg_glyph glyph = p->glyphs[k - 1];
        while (from && glyph_before(glyph, use[from - 1].glyph))
        {
            use[--to] = use[--from];
        }
        if (!from || glyph_before(use[from - 1].glyph, glyph))
        {
            use[--to] = (glyph_use){.glyph = glyph, .pages = 1};
        }
    }
    return LITRYN_OK;
}

static litryn_result glyphs_fill(filling *f)
{
    litryn_vector *uses = &f->body->glyphs;
    litryn_driver_reader was = {0};
    litryn_driver_reader now = {0};
    TRY(f->last ? litryn_vector_append(uses, f->last->glyphs.data, f->last->glyphs.length)
                : LITRYN_OK);
    for (size_t page = 0; !f->last && page < f->sheets->count; ++page)
    {
        TRY(glyphs_count(uses, paint_at(f->body, &now, page), true));
    }
    const litryn_edit_range *r = f->changes->data;
    size_t moved = 0;
    for (size_t k = 0; f->last && k < f->changes->length; ++k)
    {
        for (size_t page = r[k].start; page < r[k].end; ++page)
        {
            TRY(glyphs_count(uses, paint_at(f->last, &was, page), false));
        }
        for (size_t n = 0; n < r[k].length; ++n)
        {
            TRY(glyphs_count(uses, paint_at(f->body, &now, r[k].start + moved + n), true));
        }
        moved += r[k].length - (r[k].end - r[k].start);
    }
    glyph_use *use = uses->data;
    size_t kept = 0;
    for (size_t i = 0; i < uses->length; ++i)
    {
        if (use[i].pages)
        {
            use[kept++] = use[i];
        }
    }
    uses->length = kept;
    return LITRYN_OK;
}

static bool glyphs_same(const litryn_vector *a, const litryn_vector *b)
{
    const glyph_use *x = a->data;
    const glyph_use *y = b->data;
    bool same = a->length == b->length;
    for (size_t i = 0; same && i < a->length; ++i)
    {
        same = x[i].glyph.face == y[i].glyph.face && x[i].glyph.glyph == y[i].glyph.glyph;
    }
    return same;
}

static litryn_result fonts_add(litryn_vector *fonts, const litryn_font_resources *x)
{
    TRY(litryn_vector_reserve(fonts, fonts->length + 1));
    TRY(litryn_font_resources_retain(x));
    return litryn_vector_append(fonts, &x, 1);
}

/* The first of these fonts with a face of this number, NULL for none. */
static const litryn_font_resources *fonts_with(const litryn_vector *fonts, litryn_u32 number)
{
    const litryn_font_resources *const *list = fonts->data;
    size_t i = 0;
    while (i < fonts->length && !litryn_font_resources_find(list[i], number))
    {
        ++i;
    }
    return i < fonts->length ? list[i] : NULL;
}

/* The fonts of the glyphs drawn: this scene's, and of `f->fonts` those that have what it has not.
 */
static litryn_result fonts_fill(filling *f)
{
    litryn_vector *fonts = &f->body->fonts;
    TRY(f->sheets->fonts ? fonts_add(fonts, f->sheets->fonts) : LITRYN_OK);
    const glyph_use *use = f->body->glyphs.data;
    litryn_u32 before = 0;
    for (size_t i = 0; i < f->body->glyphs.length; ++i)
    {
        const litryn_u32 number = (litryn_u32)litryn_font_face_id(use[i].glyph.face);
        if (number != before && !fonts_with(fonts, number))
        {
            const litryn_font_resources *x = f->fonts ? fonts_with(f->fonts, number) : NULL;
            REQUIRE(x);
            TRY(fonts_add(fonts, x));
        }
        before = number;
    }
    return LITRYN_OK;
}

static litryn_result definitions_fill(filling *f)
{
    litryn_page_body *b = f->body;
    if (f->last && glyphs_same(&f->last->glyphs, &b->glyphs))
    {
        b->definitions = f->last->definitions;
        litryn_section_segment_hold(b->definitions);
        return LITRYN_OK;
    }
    litryn_vector glyphs;
    TRY(litryn_vector_init(&glyphs, f->request->scratch, sizeof(litryn_text_svg_glyph),
                           _Alignof(litryn_text_svg_glyph)));
    litryn_result s = litryn_vector_reserve_exact(&glyphs, b->glyphs.length);
    const glyph_use *use = b->glyphs.data;
    for (size_t i = 0; s == LITRYN_OK && i < b->glyphs.length; ++i)
    {
        s = litryn_vector_push(&glyphs, &use[i].glyph, sizeof(use[i].glyph));
    }
    litryn_vector_clear(&f->bytes);
    litryn_text_svg_work work = {0};
    s = s == LITRYN_OK
            ? litryn_text_svg_outline_definitions(&f->bytes, b->fonts.data, b->fonts.length,
                                                  glyphs.data, glyphs.length, f->request->limits,
                                                  &work)
            : s;
    litryn_vector_destroy(&glyphs);
    TRY(s);
    f->work->outlines += work.outlines;
    f->work->empty_outlines += work.empty_outlines;
    f->work->segments += work.segments;
    f->work->bytes += work.bytes;
    return definition_segment(b->allocator, &f->bytes, &b->definitions);
}

/* Whether a page that changed places a picture, or did. */
static bool pictures_changed(const filling *f)
{
    const litryn_edit_range *r = f->changes->data;
    size_t moved = 0;
    bool changed = false;
    for (size_t k = 0; !changed && k < f->changes->length; ++k)
    {
        const size_t now = r[k].start + moved;
        changed = litryn_driver_sequence_find_flagged(f->last->pages.sequence, r[k].start,
                                                      PAGE_PICTURES) < r[k].end ||
                  litryn_driver_sequence_find_flagged(f->body->pages.sequence, now, PAGE_PICTURES) <
                      now + r[k].length;
        moved += r[k].length - (r[k].end - r[k].start);
    }
    return changed;
}

static litryn_result pictures_fill(filling *f)
{
    litryn_page_body *b = f->body;
    if (f->last && !pictures_changed(f))
    {
        return litryn_vector_append(&b->pictures, f->last->pictures.data, f->last->pictures.length);
    }
    picture_set set = {0};
    litryn_result s = pictures_init(&set, f->request->scratch);
    litryn_driver_reader reader = {0};
    size_t page = 0;
    while (s == LITRYN_OK && (page = litryn_driver_sequence_find_flagged(
                                  b->pages.sequence, page, PAGE_PICTURES)) < f->sheets->count)
    {
        const page_paint *p = paint_at(b, &reader, page++);
        for (size_t k = 0; s == LITRYN_OK && k < p->picture_count; ++k)
        {
            s = picture_in(&set, p->pictures[k]->digest) ? LITRYN_OK
                                                         : picture_add(&set, p->pictures[k]);
        }
    }
    s = s == LITRYN_OK ? litryn_vector_append(&b->pictures, set.list.data, set.list.length) : s;
    pictures_destroy(&set);
    return s;
}

static bool spread_same(const litryn_text_svg_spread_page *a, const litryn_text_svg_spread_page *b)
{
    return a->kind == b->kind && a->left == b->left && a->half == b->half && a->rise == b->rise &&
           a->tail == b->tail;
}

/* The end of a page's section before the next one's opening, or after the last page. */
static litryn_result tags_fill(filling *f)
{
    litryn_page_body *b = f->body;
    const litryn_native_scene_sheets *sheets = f->sheets;
    const litryn_page_body *last = f->last && f->last->resources == b->resources ? f->last : NULL;
    const page_tag *before = last ? last->tags.data : NULL;
    TRY(litryn_vector_reserve_exact(&b->tags, sheets->count));
    litryn_driver_cursor cursor;
    TRY(litryn_driver_cursor_begin(b->pages.sequence, 0, &cursor));
    for (size_t page = 0; page < sheets->count; ++page, litryn_driver_cursor_next(&cursor))
    {
        const page_paint *p = litryn_driver_cursor_record(&cursor);
        REQUIRE(p);
        page_tag tag = {.paint = p, .overfull = page && sheets->boxes[page - 1].overfull};
        tag.spread = sheets->spreads ? sheets->spreads[page] : tag.spread;
        const page_tag *was = last && page < last->tags.length ? &before[page] : NULL;
        if (was && was->overfull == tag.overfull && spread_same(&was->spread, &tag.spread) &&
            frames_same(was->paint, p))
        {
            tag.segment = was->segment;
            litryn_section_segment_hold(tag.segment);
        }
        else
        {
            litryn_vector_clear(&f->bytes);
            TRY(page ? litryn_text_svg_page_close(&f->bytes, tag.overfull) : LITRYN_OK);
            TRY(litryn_text_svg_page_open(&f->bytes, page, b->resources, &tag.spread, p->frames,
                                          p->frames_length));
            TRY(plain_segment(b->allocator, &f->bytes, &tag.segment));
        }
        /* Room was made for it: it is the body's from here on. */
        ((page_tag *)b->tags.data)[b->tags.length++] = tag;
    }
    litryn_vector_clear(&f->bytes);
    static const char none[] = "<p>No laid-out content</p>";
    TRY(sheets->count
            ? litryn_text_svg_page_close(&f->bytes, sheets->boxes[sheets->count - 1].overfull)
            : litryn_vector_append(&f->bytes, none, sizeof(none) - 1));
    return plain_segment(b->allocator, &f->bytes, &b->end);
}

static litryn_result segment_list(litryn_page_body *b, litryn_section_segment *s)
{
    b->length += s->length;
    return litryn_vector_push(&b->segments, &s, sizeof(litryn_section_segment *));
}

/* All of it in order, and what state each page is in. */
static litryn_result segments_fill(filling *f)
{
    litryn_page_body *b = f->body;
    const size_t pages = f->sheets->count;
    TRY(litryn_vector_reserve_exact(&b->segments, 2 + b->pictures.length + 2 * pages));
    TRY(litryn_vector_reserve_exact(&b->states, pages));
    TRY(segment_list(b, b->definitions));
    page_picture *const *pictures = b->pictures.data;
    for (size_t i = 0; i < b->pictures.length; ++i)
    {
        TRY(segment_list(b, pictures[i]->definition));
    }
    const page_tag *tags = b->tags.data;
    for (size_t page = 0; page < pages; ++page)
    {
        const litryn_page_part *p = &tags[page].paint->part;
        const bool pending = f->sheets->pending && f->sheets->pending[page];
        const bool blank = pending && (p->flags & LITRYN_PAGE_BLANK);
        const unsigned char state = (unsigned char)((pending ? 1u : 0u) | (blank ? 2u : 0u));
        TRY(litryn_vector_push(&b->states, &state, sizeof(state)));
        b->blank += blank;
        TRY(segment_list(b, tags[page].segment));
        TRY(segment_list(b, p->segment));
    }
    return segment_list(b, b->end);
}

static litryn_result fill(filling *f)
{
    TRY(litryn_vector_init(&f->bytes, f->request->scratch, 1, 1));
    litryn_result s = glyphs_fill(f);
    s = s == LITRYN_OK ? fonts_fill(f) : s;
    s = s == LITRYN_OK ? definitions_fill(f) : s;
    s = s == LITRYN_OK ? pictures_fill(f) : s;
    s = s == LITRYN_OK ? tags_fill(f) : s;
    s = s == LITRYN_OK ? segments_fill(f) : s;
    litryn_vector_destroy(&f->bytes);
    return s;
}

litryn_page_body *litryn_page_body_hold(litryn_page_body *b)
{
    ++b->references;
    return b;
}

void litryn_page_body_drop(litryn_page_body *b)
{
    if (b && !--b->references)
    {
        litryn_section_segment_drop(b->definitions);
        litryn_section_segment_drop(b->end);
        const page_tag *tags = b->tags.data;
        for (size_t i = 0; i < b->tags.length; ++i)
        {
            litryn_section_segment_drop(tags[i].segment);
        }
        const litryn_font_resources *const *fonts = b->fonts.data;
        for (size_t i = 0; i < b->fonts.length; ++i)
        {
            litryn_font_resources_destroy(fonts[i]);
        }
        litryn_vector_destroy(&b->fonts);
        litryn_vector_destroy(&b->glyphs);
        litryn_vector_destroy(&b->pictures);
        litryn_vector_destroy(&b->tags);
        litryn_vector_destroy(&b->segments);
        litryn_vector_destroy(&b->states);
        litryn_driver_sequence_drop(b->pages.sequence);
        litryn_deallocate(b->allocator, b, sizeof(*b), _Alignof(litryn_page_body));
    }
}

/* A body of these sheets with nothing in it. */
static litryn_result body_create(const litryn_page_body_request *r,
                                 const litryn_native_scene_sheets *sheets, litryn_page_body **out)
{
    const litryn_allocator a = r->store;
    litryn_page_body *b = NULL;
    TRY(litryn_allocate(a, sizeof(*b), _Alignof(litryn_page_body), (void **)&b));
    *b = (litryn_page_body){.allocator = a,
                            .references = 1,
                            .resources = sheets->resources,
                            .glyph_runs = r->limits.glyph_runs};
    litryn_result s = litryn_vector_init(&b->glyphs, a, sizeof(glyph_use), _Alignof(glyph_use));
    s = s == LITRYN_OK
            ? litryn_vector_init(&b->pictures, a, sizeof(page_picture *), _Alignof(page_picture *))
            : s;
    s = s == LITRYN_OK ? litryn_vector_init(&b->fonts, a, sizeof(const litryn_font_resources *),
                                            _Alignof(const litryn_font_resources *))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&b->tags, a, sizeof(page_tag), _Alignof(page_tag)) : s;
    s = s == LITRYN_OK ? litryn_vector_init(&b->segments, a, sizeof(litryn_section_segment *),
                                            _Alignof(litryn_section_segment *))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&b->states, a, 1, 1) : s;
    if (s != LITRYN_OK)
    {
        litryn_page_body_drop(b);
        return s;
    }
    *out = b;
    return LITRYN_OK;
}

/* The pages of body b, in `changes` those that changed since the last. */
static litryn_result pages_paint(const litryn_page_body_request *r,
                                 const litryn_native_scene_sheets *sheets,
                                 const litryn_page_body *last, litryn_page_body_work *work,
                                 litryn_vector *changes, litryn_page_body *b)
{
    litryn_vector names;
    litryn_vector ends;
    TRY(litryn_vector_init(&names, r->scratch, 1, 1));
    litryn_result s = litryn_vector_init(&ends, r->scratch, sizeof(size_t), _Alignof(size_t));
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&ends, sheets->count) : s;
    s = s == LITRYN_OK ? litryn_native_scene_page_names(r->scene, r->scratch, r->limits.glyph_runs,
                                                        &names, ends.data)
                       : s;
    litryn_page_body_request from = *r;
    from.last = last;
    painting p = {.request = &from, .sheets = sheets, .work = work};
    litryn_vector *const lists[] = {&p.exact, &p.places};
    for (size_t k = 0; s == LITRYN_OK && k < sizeof(lists) / sizeof(*lists); ++k)
    {
        s = litryn_vector_init(lists[k], r->scratch, sizeof(size_t), _Alignof(size_t));
    }
    s = s == LITRYN_OK ? litryn_vector_init(&p.entries, r->scratch, sizeof(litryn_section_entry),
                                            _Alignof(litryn_section_entry))
                       : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&p.keys, r->scratch, sizeof(litryn_u64), _Alignof(litryn_u64))
            : s;
    s = s == LITRYN_OK ? litryn_vector_init(&p.placed, r->scratch, sizeof(page_picture *),
                                            _Alignof(page_picture *))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&p.bytes, r->scratch, 1, 1) : s;
    s = s == LITRYN_OK ? pictures_init(&p.pictures, r->scratch) : s;
    size_t made = 0;
    const litryn_pages_request pages = {.scratch = r->scratch,
                                        .store = r->store,
                                        .count = sheets->count,
                                        .names = names.data,
                                        .ends = ends.data,
                                        .pending = sheets->pending,
                                        .last = last ? &last->pages : NULL,
                                        .make = paints_make,
                                        .same = paint_same,
                                        .user = &p,
                                        .verify = r->verify};
    s = s == LITRYN_OK ? litryn_pages_build(&pages, changes, &made, &b->pages) : s;
    page_picture *const *placed = p.pictures.list.data;
    for (size_t i = 0; i < p.pictures.list.length; ++i)
    {
        picture_drop(placed[i]);
    }
    pictures_destroy(&p.pictures);
    litryn_vector_destroy(&p.bytes);
    litryn_vector_destroy(&p.placed);
    litryn_vector_destroy(&p.keys);
    litryn_vector_destroy(&p.entries);
    litryn_vector_destroy(&p.places);
    litryn_vector_destroy(&p.exact);
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&names);
    return s;
}

/* Body b is what its pages make without the last one. */
static litryn_result body_check(const filling *f)
{
    const litryn_page_body *b = f->body;
    filling whole = {
        .request = f->request, .sheets = f->sheets, .changes = f->changes, .fonts = &b->fonts};
    litryn_text_svg_work work = {0};
    whole.work = &work;
    TRY(body_create(f->request, f->sheets, &whole.body));
    whole.body->pages = b->pages;
    litryn_driver_sequence_hold(b->pages.sequence);
    litryn_result s = fill(&whole);
    litryn_section_segment *const *x = b->segments.data;
    litryn_section_segment *const *y = whole.body->segments.data;
    bool same = b->segments.length == whole.body->segments.length;
    for (size_t i = 0; s == LITRYN_OK && same && i < b->segments.length; ++i)
    {
        same = litryn_section_segment_same(x[i], y[i]);
    }
    litryn_page_body_drop(whole.body);
    return s == LITRYN_OK && !same ? LITRYN_ERROR_INVALID_ARGUMENT : s;
}

litryn_result litryn_page_body_make(const litryn_page_body_request *r, litryn_page_body_work *work,
                                    litryn_page_body **out)
{
    REQUIRE(r && r->scene && work && out);
    *work = (litryn_page_body_work){0};
    litryn_native_scene_sheets sheets;
    TRY(litryn_native_scene_sheets_get(r->scene, &sheets));
    litryn_page_body *b = NULL;
    TRY(body_create(r, &sheets, &b));
    /* One that writes a glyph in the same form. */
    const litryn_page_body *last = r->last && r->last->glyph_runs == b->glyph_runs ? r->last : NULL;
    litryn_vector changes = {0};
    litryn_result s = litryn_vector_init(&changes, r->scratch, sizeof(litryn_edit_range),
                                         _Alignof(litryn_edit_range));
    s = s == LITRYN_OK ? pages_paint(r, &sheets, last, work, &changes, b) : s;
    filling f = {.request = r,
                 .sheets = &sheets,
                 .body = b,
                 .last = last && last->tags.length ? last : NULL,
                 .changes = &changes,
                 .fonts = last ? &last->fonts : NULL,
                 .work = &work->svg};
    s = s == LITRYN_OK ? fill(&f) : s;
    s = s == LITRYN_OK && r->verify && f.last ? body_check(&f) : s;
    litryn_vector_destroy(&changes);
    if (s != LITRYN_OK)
    {
        litryn_page_body_drop(b);
        return s;
    }
    *out = b;
    return LITRYN_OK;
}
