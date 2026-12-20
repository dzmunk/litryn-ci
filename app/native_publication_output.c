/* The publication's output: the retention kept between publications, the reuse of the last
 * output's source, snapshot, units and paint, the serialization and its cold check. */
#include "native_inspection_packet.h"
#include "native_publication_internal.h"
#include "native_timing.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void units_release(litryn_allocator a, litryn_section_unit **units, size_t count)
{
    for (size_t i = 0; units && i < count; ++i)
    {
        litryn_section_unit_drop(units[i]);
    }
    if (units)
    {
        litryn_deallocate(a, units, count * sizeof(*units), _Alignof(litryn_section_unit *));
    }
}

struct litryn_publication_retention
{
    litryn_allocator allocator;
    litryn_u64 resources;
    litryn_u64 publication; /* The publication whose pages these are; zero holds none. */
    size_t pages, reused_paint, reused_packet;
    /* One per page each: the paint, its key and its section's frame attributes (text_svg.h). */
    litryn_section_unit **paints, **keys, **frames;
    /* Every packet unit after the packet's head and components, in order: per page its head unit,
     * then its line units (OUTPUT, publication packet). Page i's are packets[packet_first[i]]
     * to packets[packet_first[i + 1]] (NULL where none is held); packet_first has pages + 1. */
    litryn_section_unit **packets;
    size_t *packet_first;
    size_t packet_count;
    /* Each page's bindings as its head unit holds them (litryn_packet_pages.bindings), and per
     * page their end: what a kept page whose head's bytes are released is compared by. */
    litryn_vector packet_bindings, packet_binding_ends;
    /* The outline definitions element and the glyph key it was drawn for (text_svg.h), apart
     * from pages: a keystroke rarely adds a glyph, and drawing every outline again cost more
     * than the page it changed. Empty after any failure. */
    litryn_vector definitions, glyphs;
    size_t definition_segments, definition_empty;
    int64_t definition_provider;
    bool reused_definitions;
    /* That publication's sections as segments, each held: a stretch of the next one's equal to
     * one of them is that segment (segments_make). Its page groups' segments, [first, end) per
     * group (size_t pairs), of segment_pages pages: body groups, then packet groups. */
    litryn_vector segments, segment_groups;
    size_t segment_pages;
    /* The pictures that publication defined, each its record (litryn_text_svg_image) and its
     * owner (litryn_raster_image *, held once each): a later publication with a pending page
     * defines the ones it no longer places, since that page's kept paint may place them. */
    litryn_vector images, image_owners;
    size_t html_length; /* The last publication's, the next one's expected size. */
    /* Under verify: a packet unit made again from records differed from its retained bytes
     * (litryn_native_publication_release_units); the next serialization refuses. */
    bool restore_differed;
    /* Its source, the chunks its sourceChunks cut it into (source_count + 1 offsets) and each
     * chunk's unit, so the next publication refers to the chunks the edit left alone. */
    litryn_vector source;
    size_t *source_cuts;
    litryn_section_unit **source_units;
    size_t source_count;
    /* What these pages were assembled from, to prove a page of the next publication the same
     * with several stories: each story's id and the publication its records were captured for,
     * and each page's lines as (story, paint position) in paint order, ends per page. */
    litryn_vector stories, owners, owner_ends;
    litryn_held_text story_names; /* The ids `stories` hold, while they hold them. */
    /* Per line of that publication: its story's index in `stories` << 32 | its own line. */
    litryn_vector locals;
    /* Per line of that publication, a byte: whether it stands in one run with the line before it
     * (line_joins), as its page's head unit states. */
    litryn_vector joins;
    /* Its pages' boxes and lines (litryn_inspection_view.page_boxes, .page_lines, their chunks
     * held; none when not framed): a page holding no records has the units of a page holding none
     * whose boxes, its lines' orders counted from its first, are these (bare_pages). */
    litryn_vector page_boxes, page_lines;
    /* Its pending pages' head units, copied, for the next publication to refer to where its own are
     * the same: the units' bytes are released once sent. Per page the end of its bytes in `heads`,
     * none for an exact page; empty after any failure, and each is then sent again. */
    litryn_vector heads, head_ends;
    /* Per line of that publication: where its glyph run records stand in its page's paint, for a
     * later publication's line moved from it (paint_line; length SIZE_MAX: none). */
    litryn_vector paint_lines;
    /* Its pages' paint as the sections cut it into units (litryn_native_html_parts.paint_cuts):
     * each line's [start, end) in its page's paint, and per page the end of its pairs. Known only
     * while paint_cut_ends has one per page: otherwise no paint unit of it is referred to. */
    litryn_vector paint_cuts, paint_cut_ends;
    /* Whether that publication left pages pending (PUBLISHING "Pending pages"), and while it and
     * every one since did: the last whole publication's pages, packet units, stories and lines
     * (no other part), held from before the first of them wrote over its own. A capture made
     * against that publication's records, as a completion's story takes its last whole capture,
     * proves its pages and lines the same from these. */
    bool stopped;
    litryn_publication_retention *whole;
};

typedef struct paint_line
{
    size_t page, offset, length;    /* Its records in the page's paint. */
    size_t key_offset, key_length;  /* Its part of the page's key. */
    size_t cut;                     /* Its place among its page's paint_cuts; SIZE_MAX: none. */
    litryn_text_svg_line_head head; /* Its draws as written (draws 0: unknown). */
} paint_line;

typedef struct retained_story
{
    const char *id; /* Held in the retention's story_names. */
    litryn_u64 captured;
} retained_story;

/* The SVG writer's call-boundary stages, into the request's serialization profile. */
static void svg_stage(void *user, unsigned stage)
{
    litryn_serialization_svg(user, stage);
}

static litryn_u64 be64_field(const unsigned char *p)
{
    litryn_u64 value = 0;
    for (size_t k = 0; k < 8; ++k)
    {
        value = (value << 8) | p[k];
    }
    return value;
}

/* Whether the retention holds every packet unit of a page: its first and how many. */
static bool retained_page(const litryn_publication_retention *r, size_t page, size_t *first,
                          size_t *count)
{
    if (!r->packets || !r->packet_first || page >= r->pages)
    {
        return false;
    }
    *first = r->packet_first[page];
    *count = r->packet_first[page + 1] - *first;
    for (size_t k = 0; k < *count; ++k)
    {
        if (!r->packets[*first + k])
        {
            return false;
        }
    }
    return *count > 0;
}

static void packet_first_free(litryn_allocator a, size_t *first, size_t pages)
{
    if (first)
    {
        litryn_deallocate(a, first, (pages + 1) * sizeof(size_t), _Alignof(size_t));
    }
}

/* Retained page lines (litryn_page_lines, each chunk held), released. */
static void page_lines_release(litryn_vector *lines)
{
    const litryn_page_lines *e = lines->data;
    for (size_t i = 0; i < lines->length; ++i)
    {
        litryn_page_line_boxes_drop(e[i].chunk);
    }
    litryn_vector_destroy(lines);
}

static bool allocator_is(litryn_allocator x, litryn_allocator y)
{
    return x.user == y.user && x.allocate == y.allocate && x.deallocate == y.deallocate;
}

/* Page lines kept in a's vector, each chunk held once more where its maker is `lasting` (a story
 * store's records, which outlive the retention) or `every` is set; any other chunk (a story not
 * retained, a cold display, a page of several stories' lines) is not kept, so its page is never
 * found bare. */
static bool page_lines_hold(litryn_allocator a, litryn_allocator lasting, bool every,
                            const litryn_page_lines *from, size_t count, litryn_vector *to)
{
    *to = (litryn_vector){0};
    if (litryn_vector_init(to, a, sizeof(litryn_page_lines), _Alignof(litryn_page_lines)) !=
            LITRYN_OK ||
        litryn_vector_reserve_exact(to, count ? count : 1) != LITRYN_OK)
    {
        litryn_vector_destroy(to);
        return false;
    }
    litryn_page_lines *e = to->data;
    for (size_t i = 0; i < count; ++i)
    {
        e[i] = from[i];
        if (from[i].chunk && !every &&
            (!litryn_allocator_is_valid(lasting) ||
             !allocator_is(litryn_page_line_boxes_allocator(from[i].chunk), lasting)))
        {
            e[i].chunk = NULL;
            e[i].boxes = NULL;
        }
        else if (from[i].chunk)
        {
            litryn_page_line_boxes_hold(from[i].chunk);
        }
    }
    to->length = count;
    return true;
}

static bool page_lines_copy(litryn_allocator a, const litryn_vector *from, litryn_vector *to)
{
    return !from->element_size
               ? (*to = (litryn_vector){0}, true)
               : page_lines_hold(a, (litryn_allocator){0}, true, from->data, from->length, to);
}

/* The lines of retained page lines. */
static size_t page_lines_count(const litryn_vector *lines)
{
    const litryn_page_lines *e = lines->data;
    return lines->length ? e[lines->length - 1].first_line + e[lines->length - 1].count : 0;
}

/* How many lines page p of a view has (none when not framed). */
static size_t page_line_count(const litryn_inspection_view *v, size_t p)
{
    return v->page_lines ? v->page_lines[p].count : 0;
}

litryn_result litryn_publication_retention_create(litryn_allocator a,
                                                  litryn_publication_retention **out)
{
    if (!out || !litryn_allocator_is_valid(a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publication_retention *r = NULL;
    TRY(litryn_allocate(a, sizeof(*r), _Alignof(litryn_publication_retention), (void **)&r));
    *r = (litryn_publication_retention){.allocator = a};
    litryn_held_text_init(&r->story_names, a);
    *out = r;
    return LITRYN_OK;
}

/* The retained stories and the ids they hold, none kept. */
static void retention_stories_destroy(litryn_publication_retention *r)
{
    litryn_vector_destroy(&r->stories);
    litryn_held_text_destroy(&r->story_names);
    litryn_held_text_init(&r->story_names, r->allocator);
}

/* The pictures kept for pending pages, released. */
static void retention_images_release(litryn_publication_retention *r)
{
#if LITRYN_NATIVE_RASTER
    litryn_raster_image *const *owners = r->image_owners.data;
    for (size_t i = 0; i < r->image_owners.length; ++i)
    {
        litryn_raster_image_destroy(owners[i]);
    }
#endif
    litryn_vector_destroy(&r->images);
    litryn_vector_destroy(&r->image_owners);
}

static void retention_contents_destroy(litryn_publication_retention *r)
{
    units_release(r->allocator, r->packets, r->packet_count);
    packet_first_free(r->allocator, r->packet_first, r->pages);
    units_release(r->allocator, r->paints, r->pages);
    units_release(r->allocator, r->keys, r->pages);
    units_release(r->allocator, r->frames, r->pages);
    r->packets = r->paints = r->keys = r->frames = NULL;
    r->packet_first = NULL;
    r->packet_count = 0;
    litryn_vector_destroy(&r->packet_bindings);
    litryn_vector_destroy(&r->packet_binding_ends);
    litryn_vector_destroy(&r->definitions);
    litryn_vector_destroy(&r->glyphs);
    retention_images_release(r);
    retention_stories_destroy(r);
    litryn_vector_destroy(&r->owners);
    litryn_vector_destroy(&r->owner_ends);
    litryn_vector_destroy(&r->locals);
    litryn_vector_destroy(&r->joins);
    litryn_vector_destroy(&r->page_boxes);
    page_lines_release(&r->page_lines);
    litryn_vector_destroy(&r->heads);
    litryn_vector_destroy(&r->head_ends);
    litryn_vector_destroy(&r->paint_lines);
    litryn_vector_destroy(&r->paint_cuts);
    litryn_vector_destroy(&r->paint_cut_ends);
    r->pages = 0;
    r->publication = 0;
}

/* A copy of units, each held once more; NULL for none, and on failure (*ok false). */
static litryn_section_unit **units_copy(litryn_allocator a, litryn_section_unit *const *units,
                                        size_t count, bool *ok)
{
    litryn_section_unit **copy = NULL;
    if (!*ok || !units || !count)
    {
        return NULL;
    }
    *ok = litryn_allocate(a, count * sizeof(*copy), _Alignof(litryn_section_unit *),
                          (void **)&copy) == LITRYN_OK;
    for (size_t i = 0; *ok && i < count; ++i)
    {
        copy[i] = units[i];
        if (copy[i])
        {
            ++copy[i]->references;
        }
    }
    return *ok ? copy : NULL;
}

litryn_result litryn_native_publication_vector_copy(litryn_vector *to, const litryn_vector *from,
                                                    litryn_allocator a)
{
    TRY(litryn_vector_init(to, a, from->element_size, from->alignment));
    const litryn_result r = litryn_vector_append(to, from->data, from->length);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(to);
    }
    return r;
}

/* A copy of a vector that may be empty and never made: then none. */
static bool held_copy(litryn_allocator a, const litryn_vector *from, litryn_vector *to)
{
    *to = (litryn_vector){0};
    return !from->element_size || litryn_native_publication_vector_copy(to, from, a) == LITRYN_OK;
}

/* What the whole retention keeps of r (litryn_publication_retention.whole): its pages, packet
 * units, stories and lines, the units shared. NULL when it cannot be made: later proofs then
 * simply find less. */
static litryn_publication_retention *retention_pages_copy(const litryn_publication_retention *r)
{
    litryn_publication_retention *c = NULL;
    if (litryn_publication_retention_create(r->allocator, &c) != LITRYN_OK)
    {
        return NULL;
    }
    c->resources = r->resources;
    c->publication = r->publication;
    bool ok = true;
    c->paints = units_copy(r->allocator, r->paints, r->pages, &ok);
    c->keys = units_copy(r->allocator, r->keys, r->pages, &ok);
    c->frames = units_copy(r->allocator, r->frames, r->pages, &ok);
    c->pages = ok ? r->pages : 0;
    c->packets = units_copy(r->allocator, r->packets, r->packet_count, &ok);
    c->packet_count = ok ? r->packet_count : 0;
    if (ok && r->packet_first)
    {
        ok = litryn_allocate(r->allocator, (r->pages + 1) * sizeof(size_t), _Alignof(size_t),
                             (void **)&c->packet_first) == LITRYN_OK;
        if (ok)
        {
            memcpy(c->packet_first, r->packet_first, (r->pages + 1) * sizeof(size_t));
        }
    }
    ok = ok && held_copy(r->allocator, &r->packet_bindings, &c->packet_bindings) &&
         held_copy(r->allocator, &r->packet_binding_ends, &c->packet_binding_ends) &&
         held_copy(r->allocator, &r->owners, &c->owners) &&
         held_copy(r->allocator, &r->owner_ends, &c->owner_ends) &&
         held_copy(r->allocator, &r->locals, &c->locals) &&
         held_copy(r->allocator, &r->joins, &c->joins) &&
         held_copy(r->allocator, &r->page_boxes, &c->page_boxes) &&
         page_lines_copy(r->allocator, &r->page_lines, &c->page_lines) &&
         held_copy(r->allocator, &r->paint_lines, &c->paint_lines) &&
         held_copy(r->allocator, &r->paint_cuts, &c->paint_cuts) &&
         held_copy(r->allocator, &r->paint_cut_ends, &c->paint_cut_ends) &&
         held_copy(r->allocator, &r->stories, &c->stories);
    retained_story *story = c->stories.data;
    for (size_t k = 0; ok && k < c->stories.length; ++k)
    {
        ok = litryn_held_text_copy(&c->story_names, story[k].id, &story[k].id) == LITRYN_OK;
    }
    if (!ok)
    {
        litryn_publication_retention_destroy(c);
        return NULL;
    }
    return c;
}

/* Keeps this publication's outline element and key; a failure keeps nothing. */
static void retention_definitions(litryn_publication_retention *r, const unsigned char *svg,
                                  const litryn_text_svg_paging *paging)
{
    litryn_vector_destroy(&r->definitions);
    litryn_vector_destroy(&r->glyphs);
    const size_t length = paging->definitions[1] - paging->definitions[0];
    if (litryn_vector_init(&r->definitions, r->allocator, 1, 1) != LITRYN_OK ||
        litryn_vector_init(&r->glyphs, r->allocator, 1, 1) != LITRYN_OK ||
        litryn_vector_append(&r->definitions, svg + paging->definitions[0], length) != LITRYN_OK ||
        litryn_vector_append(&r->glyphs, paging->glyphs->data, paging->glyphs->length) != LITRYN_OK)
    {
        litryn_vector_destroy(&r->definitions);
        litryn_vector_destroy(&r->glyphs);
        return;
    }
    r->definition_segments = paging->definition_segments;
    r->definition_empty = paging->definition_empty;
    r->definition_provider = paging->definition_provider;
}

/* Keeps the pictures this publication defined (image_units), each its record and its owner held:
 * the scene's, or the one kept before for a picture the scene no longer places. A failure keeps
 * none and drops the outline definitions too, so no later page is left pending on paint whose
 * pictures would go undefined (PUBLISHING "Pending pages"). */
static void retention_images(litryn_publication_retention *r, const litryn_native_scene *scene,
                             const litryn_vector *units)
{
    litryn_vector images = {0};
    litryn_vector owners = {0};
    bool ok = litryn_vector_init(&images, r->allocator, sizeof(litryn_text_svg_image),
                                 _Alignof(litryn_text_svg_image)) == LITRYN_OK &&
              litryn_vector_init(&owners, r->allocator, sizeof(litryn_raster_image *),
                                 _Alignof(litryn_raster_image *)) == LITRYN_OK &&
              litryn_vector_reserve_exact(&images, units->length) == LITRYN_OK &&
              litryn_vector_reserve_exact(&owners, units->length) == LITRYN_OK;
#if LITRYN_NATIVE_RASTER
    const litryn_text_svg_image_unit *u = units->data;
    const litryn_text_svg_image *was = r->images.data;
    litryn_raster_image *const *held = r->image_owners.data;
    for (size_t i = 0; ok && i < units->length; ++i)
    {
        litryn_raster_image *owner = litryn_native_scene_image(scene, u[i].digest);
        for (size_t k = 0; !owner && k < r->images.length; ++k)
        {
            owner = memcmp(was[k].digest, u[i].digest, 32) ? NULL : held[k];
        }
        ok = owner && litryn_raster_image_retain(owner) == LITRYN_OK;
        if (ok)
        {
            /* Decoded pixels are held only while read; the definition reads the file. */
            litryn_text_svg_image record = u[i].image;
            record.rgba = NULL;
            ok = litryn_vector_append(&images, &record, 1) == LITRYN_OK &&
                 litryn_vector_append(&owners, &owner, 1) == LITRYN_OK;
        }
    }
#else
    (void)scene;
    ok = ok && !units->length;
#endif
    retention_images_release(r);
    r->images = images;
    r->image_owners = owners;
    if (!ok)
    {
        retention_images_release(r);
        litryn_vector_destroy(&r->definitions);
        litryn_vector_destroy(&r->glyphs);
    }
}

/* Drops each segment a list holds and empties it. */
static void segments_drop(litryn_vector *list)
{
    litryn_section_segment **s = list->data;
    for (size_t i = 0; i < list->length; ++i)
    {
        litryn_section_segment_drop(s[i]);
    }
    list->length = 0;
}

static void source_state_release(litryn_publication_retention *r)
{
    units_release(r->allocator, r->source_units, r->source_count);
    if (r->source_cuts)
    {
        litryn_deallocate(r->allocator, r->source_cuts, (r->source_count + 1) * sizeof(size_t),
                          _Alignof(size_t));
    }
    r->source_units = NULL;
    r->source_cuts = NULL;
    r->source_count = 0;
    litryn_vector_destroy(&r->source);
}

void litryn_publication_retention_destroy(litryn_publication_retention *r)
{
    if (r)
    {
        litryn_publication_retention_destroy(r->whole);
        retention_contents_destroy(r);
        source_state_release(r);
        segments_drop(&r->segments);
        litryn_vector_destroy(&r->segments);
        litryn_vector_destroy(&r->segment_groups);
        litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_publication_retention));
    }
}

void litryn_publication_retention_reused(const litryn_publication_retention *r, size_t *paint,
                                         size_t *packet)
{
    *paint = r ? r->reused_paint : 0;
    *packet = r ? r->reused_packet : 0;
}

void litryn_native_publication_retain(litryn_native_publication *p, litryn_publication_retention *r,
                                      litryn_publication_reuse reuse)
{
    p->retention = reuse == LITRYN_PUBLICATION_REUSE_OFF ? NULL : r;
    p->reuse = reuse;
}

void litryn_native_publication_one_buffer(litryn_native_publication *p, bool one)
{
    if (p)
    {
        p->one_buffer = one;
    }
}

void litryn_native_publication_flat_snapshot(litryn_native_publication *p, bool flat)
{
    p->flat_snapshot = flat;
}

void litryn_native_publication_keep_retained(litryn_native_publication *p, bool keep)
{
    p->keep_retained = keep;
}

void litryn_native_publication_glyph_runs(litryn_native_publication *p, bool runs)
{
    p->glyph_runs = runs;
}

/* Replaces the retained pages with those of a complete sections artifact: its buffer, and the
 * pieces it refers to, each one of this retention's units (kept, never copied). A failure leaves
 * the owner empty: the next serialization is simply cold. */
/* The publication its records were captured for: a retained story's is an earlier one's. */
static litryn_u64 captured_for(const litryn_native_presentation *c)
{
    litryn_text_display_view d;
    return c && c->frame &&
                   litryn_text_display_get(litryn_render_frame_display(c->frame), &d) == LITRYN_OK
               ? d.publication
               : 0;
}

/* Each page's lines as (story, paint position) in paint order, into owners and owner_ends. */
static litryn_result page_owners(const litryn_native_scene_view *scene,
                                 const litryn_inspection_view *inspection, litryn_vector *owners,
                                 litryn_vector *ends)
{
    if (scene->line_count != inspection->lines || (inspection->lines && !inspection->page_lines))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_reserve_exact(owners, scene->line_count ? scene->line_count : 1));
    TRY(litryn_vector_reserve_exact(ends, inspection->pages ? inspection->pages : 1));
    litryn_u64 *owner = owners->data;
    size_t *end = ends->data;
    size_t line = 0;
    for (size_t p = 0; p < inspection->pages; ++p)
    {
        for (size_t k = page_line_count(inspection, p); k && line < scene->line_count; --k)
        {
            owner[line] =
                ((litryn_u64)scene->lines[line].owner.story << 32) | scene->lines[line].paint;
            ++line;
        }
        end[p] = line;
    }
    owners->length = line;
    ends->length = inspection->pages;
    return line == scene->line_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Whether line `l` stands in one run of its page's head unit with the line before it: the next in
 * the reading order on its page (OUTPUT, publication packet). */
static bool line_joins(const litryn_inspection_view *v, size_t l, size_t *hint, size_t *walked)
{
    if (!l)
    {
        return false;
    }
    const litryn_page_lines *e = litryn_page_lines_find(v->page_lines, v->pages, l, hint, walked);
    /* A page's first line follows another page's. */
    if (l == e->first_line)
    {
        return false;
    }
    const litryn_line_box was = litryn_page_lines_box(e, *hint, l - 1 - e->first_line);
    const litryn_line_box box = litryn_page_lines_box(e, *hint, l - e->first_line);
    return !v->framed || box.order == was.order + 1;
}

/* Whether the retained publication's page `page` split its lines into the runs lines [start, end)
 * of this one's make: pages of the same records have the same head unit only then. A run joins two
 * stories' lines where the first's order happens to end at the second's, which the exact lines'
 * ranks move as pages are left pending or completed. */
static bool same_runs(const litryn_publication_retention *r, const litryn_inspection_view *v,
                      size_t page, size_t start, size_t end, size_t *walked)
{
    const size_t *ends = r->owner_ends.data;
    const unsigned char *joins = r->joins.data;
    if (page >= r->owner_ends.length)
    {
        return false;
    }
    const size_t first = page ? ends[page - 1] : 0;
    if (ends[page] - first != end - start || ends[page] > r->joins.length)
    {
        return false;
    }
    size_t hint = page;
    for (size_t l = start; l < end; ++l)
    {
        if (line_joins(v, l, &hint, walked) != (joins[first + l - start] != 0))
        {
            return false;
        }
    }
    return true;
}

/* After an update: what this publication's pages were assembled from (retained_story, owners).
 * On failure none is kept, so no page is proved the same from them. */
static void retention_layout(litryn_publication_retention *r, const litryn_vector *children,
                             const litryn_native_scene_view *scene,
                             const litryn_inspection_view *inspection, litryn_allocator lasting,
                             size_t *walked)
{
    retention_stories_destroy(r);
    litryn_vector_destroy(&r->owners);
    litryn_vector_destroy(&r->owner_ends);
    litryn_vector_destroy(&r->locals);
    litryn_vector_destroy(&r->joins);
    litryn_vector_destroy(&r->page_boxes);
    page_lines_release(&r->page_lines);
    litryn_result s = litryn_vector_init(&r->stories, r->allocator, sizeof(retained_story),
                                         _Alignof(retained_story));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->locals, r->allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&r->locals, scene->line_count ? scene->line_count : 1);
    }
    for (size_t l = 0; s == LITRYN_OK && l < scene->line_count; ++l)
    {
        ((litryn_u64 *)r->locals.data)[l] =
            ((litryn_u64)scene->lines[l].owner.story << 32) | scene->lines[l].owner.local;
        s = scene->lines[l].owner.local < UINT32_MAX ? LITRYN_OK : LITRYN_ERROR_LIMIT;
        r->locals.length = s == LITRYN_OK ? l + 1 : r->locals.length;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->joins, r->allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve_exact(&r->joins, scene->line_count ? scene->line_count : 1);
    }
    size_t hint = 0;
    for (size_t l = 0; s == LITRYN_OK && l < scene->line_count; ++l)
    {
        ((unsigned char *)r->joins.data)[l] = line_joins(inspection, l, &hint, walked);
    }
    r->joins.length = s == LITRYN_OK ? scene->line_count : 0;
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->owners, r->allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&r->owner_ends, r->allocator, sizeof(size_t), _Alignof(size_t));
    }
    const publication_child *c = children->data;
    for (size_t i = 0; s == LITRYN_OK && i < children->length; ++i)
    {
        retained_story story = {.captured = captured_for(c[i].current)};
        s = litryn_held_text_copy(&r->story_names, c[i].id, &story.id);
        s = s == LITRYN_OK ? litryn_vector_append(&r->stories, &story, 1) : s;
    }
    if (s == LITRYN_OK)
    {
        s = page_owners(scene, inspection, &r->owners, &r->owner_ends);
    }
    /* The boxes, kept apart (the lines' lasting chunks held): without them a page is simply never
     * found bare. */
    if (s == LITRYN_OK && inspection->framed &&
        (litryn_vector_init(&r->page_boxes, r->allocator, sizeof(litryn_page_box),
                            _Alignof(litryn_page_box)) != LITRYN_OK ||
         litryn_vector_append(&r->page_boxes, inspection->page_boxes, inspection->pages) !=
             LITRYN_OK ||
         !page_lines_hold(r->allocator, lasting, false, inspection->page_lines, inspection->pages,
                          &r->page_lines)))
    {
        litryn_vector_destroy(&r->page_boxes);
        page_lines_release(&r->page_lines);
    }
    if (s != LITRYN_OK)
    {
        retention_stories_destroy(r);
        litryn_vector_destroy(&r->owners);
        litryn_vector_destroy(&r->owner_ends);
        litryn_vector_destroy(&r->locals);
        litryn_vector_destroy(&r->joins);
        litryn_vector_destroy(&r->page_boxes);
        page_lines_release(&r->page_lines);
    }
}

/* With several stories (or one whose index the scene does not borrow): page p is the retained
 * publication's page p when every story's records on it are that page's (a recaptured story's
 * record_pages, a retained story's whole capture unchanged) and its lines are the same stories'
 * in the same paint order. */
static litryn_result pages_same(const litryn_native_publication *p,
                                const litryn_publication_retention *retention,
                                const litryn_native_scene_view *scene,
                                const litryn_inspection_view *inspection, bool *same)
{
    const size_t pages = inspection->pages;
    for (size_t i = 0; i < pages; ++i)
    {
        same[i] = false;
    }
    const publication_child *c = p->children.data;
    const retained_story *was = retention->stories.data;
    if (retention->stories.length != p->children.length || retention->owner_ends.length != pages ||
        !retention->publication || !c || !was)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < pages; ++i)
    {
        same[i] = true;
    }
    for (size_t k = 0; k < p->children.length; ++k)
    {
        const litryn_native_presentation *now = c[k].current;
        if (strcmp(was[k].id, c[k].id) || !now)
        {
            memset(same, 0, pages * sizeof(bool));
            return LITRYN_OK;
        }
        if (c[k].retained)
        {
            /* Not captured again: the same records, if the ones the pages were made with. */
            if (captured_for(now) != was[k].captured || !was[k].captured)
            {
                memset(same, 0, pages * sizeof(bool));
                return LITRYN_OK;
            }
            continue;
        }
        /* Its record pages match its last capture's pages, which the retained pages were made
         * with when that capture is the one they were made with (a story retained in between
         * kept it). */
        if (!now->record_publication || now->record_publication != was[k].captured ||
            now->record_pages.length != pages)
        {
            memset(same, 0, pages * sizeof(bool));
            return LITRYN_OK;
        }
        /* A page where the story has no line holds none of its records; that it had none
         * before either, the lines' owners compared below prove. */
        litryn_text_display_view shown;
        if (!now->frame ||
            litryn_text_display_get(litryn_render_frame_display(now->frame), &shown) != LITRYN_OK ||
            shown.page_count != pages)
        {
            memset(same, 0, pages * sizeof(bool));
            return LITRYN_OK;
        }
        const size_t *from = now->record_pages.data;
        for (size_t i = 0; i < pages; ++i)
        {
            same[i] &= from[i] == i || !litryn_text_display_page_at(&shown, i).line_count;
        }
    }
    litryn_vector owners = {0};
    litryn_vector ends = {0};
    litryn_result s =
        litryn_vector_init(&owners, p->allocator, sizeof(litryn_u64), _Alignof(litryn_u64));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&ends, p->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = page_owners(scene, inspection, &owners, &ends);
    }
    if (s == LITRYN_OK)
    {
        const size_t *a = ends.data;
        const size_t *b = retention->owner_ends.data;
        const litryn_u64 *x = owners.data;
        const litryn_u64 *y = retention->owners.data;
        for (size_t i = 0; i < pages; ++i)
        {
            const size_t a0 = i ? a[i - 1] : 0;
            const size_t b0 = i ? b[i - 1] : 0;
            same[i] &= a[i] - a0 == b[i] - b0 &&
                       (a[i] == a0 || !memcmp(x + a0, y + b0, (a[i] - a0) * sizeof(litryn_u64)));
        }
    }
    else
    {
        memset(same, 0, pages * sizeof(bool));
    }
    litryn_vector_destroy(&owners);
    litryn_vector_destroy(&ends);
    return s == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : s;
}

/* Per page, whether it holds no records, as the page of the publication these units were retained
 * from held none, with the same page box and the same box chunk for its lines (the display's, their
 * reading orders counted from the page's): a page's units are then its page and line boxes alone (a
 * head of boxes and lines' units of nothing), so that page's units are its own, unread. A pending
 * page is such a page: a key far from it reads none of it. */
static litryn_result bare_pages(const litryn_publication_retention *records,
                                const litryn_native_scene_view *scene,
                                const litryn_inspection_view *inspection, bool *bare)
{
    const size_t pages = inspection->pages;
    memset(bare, 0, pages * sizeof(bool));
    const litryn_page_box *was_pages = records->page_boxes.data;
    const litryn_page_lines *was_lines = records->page_lines.data;
    const size_t *was_ends = records->owner_ends.data;
    if (!inspection->framed || !records->packets || records->page_boxes.length != records->pages ||
        records->owner_ends.length != records->pages ||
        records->page_lines.length != records->pages ||
        page_lines_count(&records->page_lines) != records->locals.length)
    {
        return LITRYN_OK;
    }
    /* Pages holding records: those of an inspection or editing segment. */
    for (size_t k = 0; k < inspection->segment_count; ++k)
    {
        litryn_inspection_segment g;
        TRY(litryn_native_inspection_segment(scene->inspection, k, &g));
        if (g.page < pages)
        {
            bare[g.page] = true;
        }
    }
    litryn_native_edit_view ev = {0};
    if (scene->interaction)
    {
        TRY(litryn_native_edit_get(scene->interaction, &ev));
    }
    for (size_t k = 0; k < ev.segment_count; ++k)
    {
        litryn_native_edit_segment e;
        TRY(litryn_native_edit_segment_get(scene->interaction, k, &e));
        if (e.page < pages)
        {
            bare[e.page] = true;
        }
    }
    for (size_t i = 0, line = 0; i < pages; ++i)
    {
        const size_t first = line;
        const litryn_page_lines *now = &inspection->page_lines[i];
        line += now->count;
        const bool records_here = bare[i];
        bare[i] = false;
        size_t unit;
        size_t count;
        if (records_here || i >= records->pages || !retained_page(records, i, &unit, &count) ||
            count != line - first + 1 ||
            !litryn_page_box_equal(was_pages[i], inspection->page_boxes[i]))
        {
            continue;
        }
        const size_t was_first = i ? was_ends[i - 1] : 0;
        const litryn_page_lines *was = &was_lines[i];
        if (was_ends[i] - was_first != line - first || was->count != now->count ||
            was->first_line != was_first || now->first_line != first)
        {
            continue;
        }
        bool same = true;
        for (size_t k = 1; same && k < count; ++k)
        {
            same = !records->packets[unit + k]->length;
        }
        /* The display shares a page's box chunk while its lines stand: one chunk is the same
         * boxes, their orders relative to the page's. */
        same = same && now->chunk == was->chunk && now->frame == was->frame;
        bare[i] = same;
    }
    return LITRYN_OK;
}

/* The pages left pending (PUBLISHING "Pending pages"): from `from` on, and those `holes` marks
 * before it (one story's set, litryn_text_display_view.pending), or none. */
typedef struct pending_set
{
    size_t from;
    const bool *holes;
} pending_set;

static bool pending_page(pending_set s, size_t page)
{
    return page >= s.from || (s.holes && s.holes[page]);
}

static void retention_update(litryn_publication_retention *r, litryn_u64 resources, size_t pages,
                             litryn_u64 publication, const litryn_vector *keys,
                             const size_t *key_ends, const litryn_vector *frames,
                             const size_t *frames_ends, const size_t *spans,
                             const unsigned char *svg, const bool *referred_pages,
                             litryn_section_unit **made_paint, const litryn_vector *segments,
                             litryn_section_unit **fresh, const size_t *kept_from, size_t **first,
                             litryn_vector *bindings, litryn_vector *binding_ends,
                             size_t packet_count, const litryn_publication_retention *records,
                             pending_set pending, const unsigned char *states)
{
    /* Units are shared: a unit the sections' segments hold is a kept or freshly made one, and only
     * the others are copied out of them, each into its own exactly sized unit. */
    litryn_vector_destroy(&r->definitions);
    litryn_vector_destroy(&r->glyphs);
    litryn_section_unit **old_packets = r->packets;
    litryn_section_unit **old_paints = r->paints;
    litryn_section_unit **old_keys = r->keys;
    litryn_section_unit **old_frames = r->frames;
    size_t *old_first = r->packet_first;
    const size_t old_pages = r->pages;
    const size_t old_count = r->packet_count;
    /* Kept units come from where they were proved (records_of): this retention, or the whole
     * one, except a pending page's paint, which is always this retention's. */
    const bool apart = records && records != r;
    litryn_section_unit *const *kept_packets = apart ? records->packets : old_packets;
    const size_t kept_count = apart ? records->packet_count : old_count;
    r->packets = r->paints = r->keys = r->frames = NULL;
    r->packet_first = NULL;
    r->pages = r->packet_count = 0;
    r->publication = 0;
    litryn_vector_destroy(&r->packet_bindings);
    litryn_vector_destroy(&r->packet_binding_ends);
    /* packets, paints, keys, frame attributes */
    litryn_section_unit **next[4] = {NULL, NULL, NULL, NULL};
    const size_t sizes[4] = {packet_count, pages, pages, frames_ends ? pages : 0};
    litryn_result s = *first ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    for (size_t k = 0; s == LITRYN_OK && k < 4; ++k)
    {
        if (!sizes[k])
        {
            continue;
        }
        s = litryn_allocate(r->allocator, sizes[k] * sizeof(*next[k]),
                            _Alignof(litryn_section_unit *), (void **)&next[k]);
        for (size_t i = 0; s == LITRYN_OK && i < sizes[k]; ++i)
        {
            next[k][i] = NULL;
        }
    }
    /* The packet units in the segments' order: the packet's head and components, then pages' heads
     * and lines (kind 2). */
    litryn_section_segment *const *list = segments ? segments->data : NULL;
    size_t packet_unit = 0;
    for (size_t j = 0; s == LITRYN_OK && list && j < segments->length; ++j)
    {
        for (size_t q = 0; s == LITRYN_OK && q < list[j]->count; ++q)
        {
            const litryn_section_entry *e = &list[j]->entries[q];
            if (e->kind != 2)
            {
                continue;
            }
            if (packet_unit >= 2 && packet_unit - 2 >= packet_count)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            if (packet_unit >= 2)
            {
                const size_t k = packet_unit - 2;
                const size_t was = kept_from ? kept_from[k] : 0;
                litryn_section_unit *kept = was && was <= kept_count ? kept_packets[was - 1] : NULL;
                if (e->unit && (e->offset || e->unit->length != e->length))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else if (e->unit && fresh && fresh[k] == e->unit)
                {
                    /* Made for this publication from its packet: the retention takes it over. */
                    next[0][k] = fresh[k];
                    fresh[k] = NULL;
                }
                else if (e->unit)
                {
                    /* A unit held before, kept. */
                    next[0][k] = e->unit;
                    ++next[0][k]->references;
                }
                else if (kept && kept->length == e->length && !(fresh && fresh[k]))
                {
                    /* Kept but written in place, as an empty unit is: the held unit, its bytes
                     * these, is taken by reference rather than copied again. */
                    next[0][k] = kept;
                    ++next[0][k]->references;
                }
                else
                {
                    s = litryn_section_unit_create(r->allocator,
                                                   litryn_section_entry_bytes(list[j], q),
                                                   e->length, &next[0][k]);
                }
            }
            ++packet_unit;
        }
    }
    if (s == LITRYN_OK && packet_unit != packet_count + 2)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    units_release(r->allocator, old_packets, old_count);
    packet_first_free(r->allocator, old_first, old_pages);
    /* Each page's paint and key: a page the output refers to left both out (text_svg.h, refer),
     * and its retained ones stand for them. */
    size_t key_start = 0;
    size_t frames_start = 0;
    for (size_t page = 0; s == LITRYN_OK && page < pages; ++page)
    {
        const bool elsewhere = apart && !pending_page(pending, page);
        litryn_section_unit *const *was_paints = elsewhere ? records->paints : old_paints;
        litryn_section_unit *const *was_keys = elsewhere ? records->keys : old_keys;
        litryn_section_unit *const *was_frames = elsewhere ? records->frames : old_frames;
        const size_t was_pages = elsewhere ? records->pages : old_pages;
        /* Its frame attributes: written afresh, or the retained ones it wrote again. */
        if (frames_ends && frames_ends[page] > frames_start)
        {
            s = litryn_section_unit_create(r->allocator,
                                           (const unsigned char *)frames->data + frames_start,
                                           frames_ends[page] - frames_start, &next[3][page]);
        }
        else if (frames_ends && referred_pages && referred_pages[page] && page < was_pages &&
                 was_frames && was_frames[page])
        {
            next[3][page] = was_frames[page];
            ++next[3][page]->references;
        }
        frames_start = frames_ends ? frames_ends[page] : 0;
        if (s != LITRYN_OK)
        {
            break;
        }
        if (states && (states[page] & 2u))
        {
            /* A blank page (litryn_text_svg_paging.blank_pages) keeps its paint and no key: the
             * one it referred to, or the one taken from the svg. */
            if (referred_pages && referred_pages[page])
            {
                if (page >= was_pages || !was_paints[page] || (was_keys && was_keys[page]) ||
                    spans[2 * page] != spans[2 * page + 1] || key_ends[page] != key_start)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                next[1][page] = was_paints[page];
                ++next[1][page]->references;
            }
            else if (made_paint && made_paint[page])
            {
                next[1][page] = made_paint[page];
                made_paint[page] = NULL;
            }
            else
            {
                s = litryn_section_unit_create(r->allocator, svg + spans[2 * page],
                                               spans[2 * page + 1] - spans[2 * page],
                                               &next[1][page]);
            }
            key_start = key_ends[page];
        }
        else if (referred_pages && referred_pages[page])
        {
            if (page >= was_pages || !was_paints[page] || !was_keys[page] ||
                spans[2 * page] != spans[2 * page + 1] || key_ends[page] != key_start)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            next[1][page] = was_paints[page];
            next[2][page] = was_keys[page];
            ++next[1][page]->references;
            ++next[2][page]->references;
        }
        else if (made_paint && made_paint[page])
        {
            /* Made from the svg for this publication: the retention takes it over. */
            next[1][page] = made_paint[page];
            made_paint[page] = NULL;
            s = litryn_section_unit_create(r->allocator,
                                           (const unsigned char *)keys->data + key_start,
                                           key_ends[page] - key_start, &next[2][page]);
            key_start = key_ends[page];
        }
        else
        {
            s = litryn_section_unit_create(r->allocator, svg + spans[2 * page],
                                           spans[2 * page + 1] - spans[2 * page], &next[1][page]);
            if (s == LITRYN_OK)
            {
                s = litryn_section_unit_create(r->allocator,
                                               (const unsigned char *)keys->data + key_start,
                                               key_ends[page] - key_start, &next[2][page]);
            }
            key_start = key_ends[page];
        }
        /* Released page by page, so the old and new units of moved pages are not all alive. */
        if (page < old_pages)
        {
            litryn_section_unit_drop(old_paints[page]);
            litryn_section_unit_drop(old_keys[page]);
            litryn_section_unit_drop(old_frames ? old_frames[page] : NULL);
            old_paints[page] = old_keys[page] = NULL;
            if (old_frames)
            {
                old_frames[page] = NULL;
            }
        }
    }
    units_release(r->allocator, old_paints, old_pages);
    units_release(r->allocator, old_keys, old_pages);
    units_release(r->allocator, old_frames, old_pages);
    if (s == LITRYN_OK)
    {
        r->packets = next[0];
        r->packet_first = *first;
        r->packet_count = packet_count;
        *first = NULL;
        if (binding_ends->length == pages)
        {
            /* Taken over: the caller's are left empty. */
            r->packet_bindings = *bindings;
            r->packet_binding_ends = *binding_ends;
            *bindings = *binding_ends = (litryn_vector){0};
        }
        r->paints = next[1];
        r->keys = next[2];
        r->frames = next[3];
        r->pages = pages;
        r->resources = resources;
        r->publication = publication;
    }
    else
    {
        for (size_t k = 0; k < 4; ++k)
        {
            units_release(r->allocator, next[k], sizes[k]);
        }
    }
}

void litryn_native_publication_pieces_release(litryn_vector *pieces, litryn_vector *units,
                                              litryn_vector *held)
{
    litryn_section_unit **kept = units ? units->data : NULL;
    for (size_t i = 0; kept && i < units->length; ++i)
    {
        litryn_section_unit_drop(kept[i]);
    }
    litryn_vector *buffers = held->data;
    for (size_t i = 0; i < held->length; ++i)
    {
        litryn_vector_destroy(&buffers[i]);
    }
    litryn_vector_destroy(held);
    if (units)
    {
        litryn_vector_destroy(units);
    }
    litryn_vector_destroy(pieces);
}

/* The length of the bytes a and b share at their start, of the first n. */
static size_t common_prefix(const unsigned char *a, const unsigned char *b, size_t n)
{
    size_t i = 0;
    while (n - i >= 4096 && !memcmp(a + i, b + i, 4096))
    {
        i += 4096;
    }
    while (i < n && a[i] == b[i])
    {
        ++i;
    }
    return i;
}

/* The length of the bytes the n bytes before a_end and before b_end share at their end. */
static size_t common_suffix(const unsigned char *a_end, const unsigned char *b_end, size_t n)
{
    size_t i = 0;
    while (n - i >= 4096 && !memcmp(a_end - i - 4096, b_end - i - 4096, 4096))
    {
        i += 4096;
    }
    while (i < n && a_end[-(ptrdiff_t)i - 1] == b_end[-(ptrdiff_t)i - 1])
    {
        ++i;
    }
    return i;
}

/* The snapshot's source chunks for this source (count + 1 cuts) and per chunk the retained unit
 * that is its bytes, or NULL. A retained chunk before the first byte that differs from the
 * retained source is the same chunk: a cut depends only on the bytes from its start
 * (litryn_source_chunk_end), the last one's also on the source ending there. From the first cut
 * past the difference that is a retained cut moved by the length difference, both the bytes and
 * the cuts are the retained ones. Only the chunks between are cut again; with nothing retained,
 * every one. */
static litryn_result source_reuse(const litryn_publication_retention *r,
                                  const unsigned char *source, size_t length,
                                  litryn_vector *cuts_out, litryn_vector *units_out)
{
    litryn_vector *cuts = cuts_out;
    litryn_vector *units = units_out;
    litryn_result status = LITRYN_OK;
    const size_t old_count = r && r->source_cuts ? r->source_count : 0;
    const unsigned char *old = old_count ? r->source.data : NULL;
    const size_t old_length = old_count ? r->source.length : 0;
    const size_t common = length < old_length ? length : old_length;
    const size_t prefix = old_count ? common_prefix(source, old, common) : 0;
    const size_t suffix =
        old_count ? common_suffix(source + length, old + old_length, common - prefix) : 0;
    size_t k = 0;
    for (; status == LITRYN_OK && k < old_count && r->source_cuts[k + 1] <= prefix &&
           (r->source_cuts[k + 1] < old_length || length == old_length);
         ++k)
    {
        status = litryn_vector_append(cuts, &r->source_cuts[k], 1);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(units, &r->source_units[k], 1);
        }
    }
    size_t at = k < old_count ? r->source_cuts[k] : old_count ? old_length : 0;
    size_t old_at = k; /* The first retained cut not before at less the difference. */
    while (status == LITRYN_OK && at < length)
    {
        /* Past the difference, at a retained cut moved: the rest are the retained chunks. */
        if (old_count && at >= length - suffix)
        {
            const size_t was = at - length + old_length;
            while (old_at < old_count && r->source_cuts[old_at] < was)
            {
                ++old_at;
            }
            if (old_at < old_count && r->source_cuts[old_at] == was)
            {
                for (size_t j = old_at; status == LITRYN_OK && j < old_count; ++j)
                {
                    const size_t moved = r->source_cuts[j] - old_length + length;
                    status = litryn_vector_append(cuts, &moved, 1);
                    if (status == LITRYN_OK)
                    {
                        status = litryn_vector_append(units, &r->source_units[j], 1);
                    }
                }
                at = length;
                break;
            }
        }
        const litryn_section_unit *none = NULL;
        status = litryn_vector_append(cuts, &at, 1);
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(units, &none, 1);
        }
        at = litryn_source_chunk_end(source, length, at);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_append(cuts, &length, 1);
    }
    return status;
}

/* Where the bytes of the output's logical range [start, start + length) stand: a piece standing
 * exactly there (*held its unit when it is a kind 3 one) or the buffer, when no piece lies inside
 * the range; NULL otherwise. Ranges are asked in ascending order with one cursor. */
typedef struct output_cursor
{
    size_t piece, outside;
} output_cursor;

static const unsigned char *output_at(const litryn_vector *html, const litryn_vector *pieces,
                                      output_cursor *c, size_t start, size_t length,
                                      litryn_section_unit **held)
{
    const litryn_section_piece *piece = pieces && pieces->length ? pieces->data : NULL;
    const size_t count = piece ? pieces->length : 0;
    *held = NULL;
    while (c->piece < count && piece[c->piece].at + piece[c->piece].length <= start &&
           !(piece[c->piece].at == start && length == 0))
    {
        c->outside += piece[c->piece].length;
        ++c->piece;
    }
    if (c->piece < count && piece[c->piece].at <= start)
    {
        const litryn_section_piece *q = &piece[c->piece];
        if (q->at != start || q->length != length || q->base64)
        {
            return NULL;
        }
        *held = q->kind == 3 ? q->held : NULL;
        return q->bytes;
    }
    if ((c->piece < count && piece[c->piece].at < start + length) || start < c->outside ||
        start - c->outside > html->length || length > html->length - (start - c->outside))
    {
        return NULL;
    }
    return (const unsigned char *)html->data + start - c->outside;
}

/* A unit made for output bytes at a logical offset, for the snapshot units of this publication. */
typedef litryn_snapshot_made made_unit;

static int made_order(const void *x, const void *y)
{
    const size_t a = ((const made_unit *)x)->at;
    const size_t b = ((const made_unit *)y)->at;
    return (a > b) - (a < b);
}

/* Keeps this publication's source, its chunks' cuts and their units for the next publication: a
 * chunk referred to keeps its unit, each one written is made a unit of its bytes as written (and
 * listed in made). On failure none is kept, so the next publication writes every chunk. */
static void source_keep(litryn_publication_retention *r, const unsigned char *source, size_t length,
                        const size_t *cuts, litryn_section_unit *const *kept, size_t count,
                        const litryn_vector *ranges, const litryn_vector *html,
                        const litryn_vector *pieces, litryn_vector *made)
{
    /* The new state is complete before the old is released: the kept units are the old state's,
     * which the output's pieces refer to. Failing, the old state stays, true of its source. */
    if (!cuts || ranges->length != 2 * count)
    {
        source_state_release(r);
        return;
    }
    litryn_section_unit **units = NULL;
    litryn_vector kept_source = {0};
    size_t *held_cuts = NULL;
    if (litryn_allocate(r->allocator, (count ? count : 1) * sizeof(*units),
                        _Alignof(litryn_section_unit *), (void **)&units) != LITRYN_OK)
    {
        return;
    }
    memset(units, 0, (count ? count : 1) * sizeof(*units));
    bool failed = litryn_allocate(r->allocator, (count + 1) * sizeof(size_t), _Alignof(size_t),
                                  (void **)&held_cuts) != LITRYN_OK ||
                  litryn_vector_init(&kept_source, r->allocator, 1, 1) != LITRYN_OK ||
                  litryn_vector_append(&kept_source, source, length) != LITRYN_OK;
    const size_t *range = ranges->data;
    output_cursor cursor = {0};
    for (size_t k = 0; !failed && k < count; ++k)
    {
        litryn_section_unit *held = NULL;
        const unsigned char *bytes =
            output_at(html, pieces, &cursor, range[2 * k], range[2 * k + 1] - range[2 * k], &held);
        if (kept[k])
        {
            failed = held != kept[k];
            units[k] = failed ? NULL : kept[k];
            if (!failed)
            {
                litryn_section_unit_hold(kept[k]);
            }
            continue;
        }
        const made_unit entry = {range[2 * k], NULL};
        failed = !bytes || held ||
                 litryn_section_unit_create(r->allocator, bytes, range[2 * k + 1] - range[2 * k],
                                            &units[k]) != LITRYN_OK;
        if (!failed && made)
        {
            failed = litryn_vector_append(made, &entry, 1) != LITRYN_OK;
            if (!failed)
            {
                ((made_unit *)made->data)[made->length - 1].unit = units[k];
            }
        }
    }
    if (failed)
    {
        units_release(r->allocator, units, count ? count : 1);
        if (held_cuts)
        {
            litryn_deallocate(r->allocator, held_cuts, (count + 1) * sizeof(size_t),
                              _Alignof(size_t));
        }
        litryn_vector_destroy(&kept_source);
        if (made)
        {
            made->length = 0;
        }
        return;
    }
    memcpy(held_cuts, cuts, (count + 1) * sizeof(size_t));
    if (!count)
    {
        litryn_deallocate(r->allocator, units, sizeof(*units), _Alignof(litryn_section_unit *));
        units = NULL;
    }
    source_state_release(r);
    r->source = kept_source;
    r->source_cuts = held_cuts;
    r->source_units = units;
    r->source_count = count;
}

/* The longest a segment is, in entries holding bytes of a unit. */
#define SEGMENT_MOST 256u

/* Where a segment ends: after an entry whose bytes are a unit's and whose kind, length and offset
 * there hash to one value in sixteen, so a stretch of the last sections' entries standing for the
 * same bytes of the same units ends where it ended there, in every process alike; and at the end
 * of each section. */
static bool segment_cut(const litryn_section_entry *e)
{
    const litryn_u64 h =
        ((litryn_u64)e->kind << 56 ^ (litryn_u64)e->length ^ (litryn_u64)e->offset << 28) *
        0x9E3779B97F4A7C15u;
    return e->unit && (h >> 60) == 0;
}

/* Whether a run of referred snapshot units may be taken as segment s: each entry a whole unit of
 * kind 3, no bytes of its own, and a cut after its last entry that any start makes. */
static bool run_whole(const litryn_section_segment *s)
{
    bool whole =
        s->count && !s->own && (segment_cut(&s->entries[s->count - 1]) || s->count >= SEGMENT_MOST);
    for (size_t k = 0; whole && k < s->count; ++k)
    {
        const litryn_section_entry *e = &s->entries[k];
        whole = e->kind == 3 && e->unit && !e->offset && e->length && e->length == e->unit->length;
    }
    return whole;
}

/* The last list's segments a run of referred snapshot units may be taken as
 * (litryn_section_runs, run_whole). *table (of runs->slots) is the caller's to free; none
 * qualifying leaves it NULL. */
static litryn_result runs_make(litryn_allocator a, const litryn_vector *last,
                               litryn_section_runs *runs, size_t **table)
{
    litryn_section_segment *const *list = last->data;
    size_t count = 0;
    for (size_t i = 0; i < last->length; ++i)
    {
        count += run_whole(list[i]);
    }
    *table = NULL;
    *runs = (litryn_section_runs){.segments = list};
    if (!count)
    {
        return LITRYN_OK;
    }
    size_t slots = 16;
    while (slots < 2 * count && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    litryn_result r = litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)table);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(*table, 0, slots * sizeof(size_t));
    for (size_t i = 0; i < last->length; ++i)
    {
        const litryn_section_segment *s = list[i];
        if (run_whole(s))
        {
            size_t at = litryn_section_run_slot(s->entries[0].unit, slots);
            while ((*table)[at])
            {
                at = (at + 1) & (slots - 1);
            }
            (*table)[at] = i + 1;
        }
    }
    runs->table = *table;
    runs->slots = slots;
    return LITRYN_OK;
}

/* Finds, among the last list (by hash, `table` of `slots` holding 1 + its index), a segment equal
 * to these entries and own bytes. */
static litryn_section_segment *segment_find(const litryn_vector *last, const size_t *table,
                                            size_t slots, litryn_u64 hash,
                                            const litryn_section_entry *entries, size_t count,
                                            const unsigned char *bytes, size_t own)
{
    litryn_section_segment *const *held = last->data;
    for (size_t at = (size_t)hash & (slots - 1); table && table[at]; at = (at + 1) & (slots - 1))
    {
        litryn_section_segment *s = held[table[at] - 1];
        if (s->hash != hash || s->count != count || s->own != own ||
            (own && memcmp(litryn_section_segment_bytes(s), bytes, own)))
        {
            continue;
        }
        size_t k = 0;
        while (k < count && s->entries[k].unit == entries[k].unit &&
               s->entries[k].offset == entries[k].offset &&
               s->entries[k].length == entries[k].length && s->entries[k].kind == entries[k].kind)
        {
            ++k;
        }
        if (k == count)
        {
            return s;
        }
    }
    return NULL;
}

/* A page group's place in the last list: per group, [first, end) of its segments there. */
typedef struct segment_groups
{
    const litryn_section_group *groups; /* This output's, body then packet. */
    size_t count, pages;                /* Groups, and pages (count is pages or twice it). */
    const size_t *last;                 /* The last list's, 2 per group, or NULL. */
    size_t last_count, last_pages;
    size_t *made; /* Out, 2 per group: the segments this list holds for it. */
} segment_groups;

/* The making of segments: the entries pending since the last cut, their own bytes and hash. */
typedef struct segment_maker
{
    litryn_allocator keep;
    const litryn_vector *last;
    const size_t *table;
    size_t slots;
    litryn_vector pending, own;
    size_t held_units;
    litryn_u64 hash;
    litryn_vector *out;
} segment_maker;

/* The pending entries made a segment, the last list's equal one where there is one. */
static litryn_result segment_close(segment_maker *m)
{
    if (!m->pending.length)
    {
        return LITRYN_OK;
    }
    const litryn_section_entry *list = m->pending.data;
    const litryn_u64 hash = litryn_section_hash_mix(m->hash, m->pending.length);
    litryn_section_segment *s = segment_find(m->last, m->table, m->slots, hash, list,
                                             m->pending.length, m->own.data, m->own.length);
    litryn_result r = LITRYN_OK;
    if (s)
    {
        litryn_section_segment_hold(s);
    }
    else
    {
        r = litryn_section_segment_create(m->keep, list, m->pending.length, m->own.data,
                                          m->own.length, &s);
    }
    r = r == LITRYN_OK ? litryn_vector_push(m->out, &s, sizeof(litryn_section_segment *)) : r;
    if (r != LITRYN_OK)
    {
        litryn_section_segment_drop(s);
    }
    m->pending.length = 0;
    m->own.length = 0;
    m->held_units = 0;
    m->hash = 0;
    return r;
}

/* The pieces before and at a logical offset: piece k the first ending after it (or a piece of no
 * bytes at it), `outside` the bytes of those before k. */
typedef struct piece_cursor
{
    const litryn_section_piece *piece;
    size_t count, k, outside;
} piece_cursor;

static void piece_seek(piece_cursor *c, size_t at)
{
    while (c->k < c->count && c->piece[c->k].at + c->piece[c->k].length <= at &&
           !(c->piece[c->k].at == at && !c->piece[c->k].length))
    {
        c->outside += c->piece[c->k].length;
        ++c->k;
    }
}

/* The last list's segments [first, end) for the same page's group as group g of `pages` pages,
 * and their bytes; false where it has none. */
static bool last_group(const size_t *last, size_t last_count, size_t last_pages, size_t list_length,
                       litryn_section_segment *const *list, size_t g, size_t pages, size_t *first,
                       size_t *end, size_t *length)
{
    const size_t page = g < pages ? g : g - pages;
    const size_t was = g < pages ? page : last_pages + page;
    if (!last || page >= last_pages || was >= last_count || last[2 * was] > last[2 * was + 1] ||
        last[2 * was + 1] > list_length)
    {
        return false;
    }
    *first = last[2 * was];
    *end = last[2 * was + 1];
    *length = 0;
    for (size_t j = *first; j < *end; ++j)
    {
        *length += list[j]->length;
    }
    return true;
}

/* This sections publication's directory as segments (litryn_section_segment), in order, into
 * `out` (empty, of segment pointers, each held): each entry's bytes are a piece's unit's, a unit
 * made of them (`made`, by offset), else copied as the segment's own. A segment equal to one of the
 * last list (`last`) is that segment. A unit of the publication's own allocator `a`, which lives
 * no longer than it, is copied instead when the segments are kept beyond it (`keep`). Each page's
 * groups (`groups`) are segments of their own; a group proved the last's (`held`) takes that one's
 * segments without its entries being read, and groups->made receives each group's segments. Failure
 * leaves `out` empty. */
static litryn_result segments_make(litryn_allocator a, litryn_allocator keep,
                                   const litryn_vector *html, const litryn_vector *pieces,
                                   const litryn_vector *piece_units, const litryn_vector *made,
                                   const litryn_vector *last, segment_groups *groups,
                                   litryn_vector *out)
{
    const unsigned char *bytes = html->data;
    if (html->length < 48 || memcmp(bytes, "LITRYNU3", 8))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t directory_bytes = (size_t)be64_field(bytes + 40);
    if (directory_bytes % 16 || directory_bytes > html->length - 48)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *directory = bytes + html->length - directory_bytes;
    const size_t entries = directory_bytes / 16;
    /* Section ends: body, snapshot and packet, then the page table. */
    size_t ends[3];
    size_t end = 48;
    for (size_t k = 0; k < 3; ++k)
    {
        end += (size_t)be64_field(bytes + 8 + 8 * k);
        ends[k] = end;
    }
    size_t slots = 16;
    while (slots < 2 * last->length && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    size_t *table = NULL;
    segment_maker m = {.keep = keep, .last = last, .slots = slots, .out = out};
    litryn_result r = litryn_vector_init(&m.pending, a, sizeof(litryn_section_entry),
                                         _Alignof(litryn_section_entry));
    r = r == LITRYN_OK ? litryn_vector_init(&m.own, a, 1, 1) : r;
    r = r == LITRYN_OK && last->length
            ? litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table)
            : r;
    if (r == LITRYN_OK && table)
    {
        memset(table, 0, slots * sizeof(size_t));
        litryn_section_segment *const *held = last->data;
        for (size_t i = 0; i < last->length; ++i)
        {
            size_t at = (size_t)held[i]->hash & (slots - 1);
            while (table[at])
            {
                at = (at + 1) & (slots - 1);
            }
            table[at] = i + 1;
        }
    }
    m.table = table;
    piece_cursor c = {pieces && pieces->length ? pieces->data : NULL, pieces ? pieces->length : 0,
                      0, 0};
    litryn_section_unit *const *unit_of =
        piece_units && piece_units->length ? piece_units->data : NULL;
    const made_unit *made_at = made && made->length ? made->data : NULL;
    const size_t made_count = made_at ? made->length : 0;
    size_t mu = 0; /* The made unit at or after the entry. */
    size_t g = 0;  /* The next page group. */
    const size_t group_count = groups ? groups->count : 0;
    size_t at = 48;
    for (size_t i = 0; r == LITRYN_OK && i <= entries; ++i)
    {
        /* A group starting here: a segment of its own, the last's where it is proved so. */
        while (r == LITRYN_OK && g < group_count && groups->groups[g].entry == i)
        {
            r = segment_close(&m);
            groups->made[2 * g] = out->length;
            size_t first;
            size_t until;
            const litryn_section_group *group = &groups->groups[g];
            size_t length = 0;
            if (r == LITRYN_OK && group->held)
            {
                /* Written as one piece of no bytes: the last list's segments for it. */
                piece_seek(&c, at);
                const litryn_section_piece *piece = c.k < c.count ? &c.piece[c.k] : NULL;
                if (group->at != at || group->entries ||
                    !last_group(groups->last, groups->last_count, groups->last_pages, last->length,
                                last->data, g, groups->pages, &first, &until, &length) ||
                    length != group->length ||
                    (length && (!piece || piece->at != at || piece->length != length ||
                                piece->kind != LITRYN_SECTION_GROUP_PIECE)))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                litryn_section_segment *const *list = last->data;
                for (size_t j = first; r == LITRYN_OK && j < until; ++j)
                {
                    r = litryn_vector_push(out, &list[j], sizeof(litryn_section_segment *));
                    if (r == LITRYN_OK)
                    {
                        litryn_section_segment_hold(list[j]);
                    }
                }
                at += group->length;
                piece_seek(&c, at);
                groups->made[2 * g + 1] = out->length;
                ++g;
                continue;
            }
            if (!group->entries)
            {
                groups->made[2 * g + 1] = out->length;
                ++g;
            }
            break;
        }
        if (r != LITRYN_OK || i == entries)
        {
            break;
        }
        /* A run written as one piece: its segment, where the last cut is here, else its entries,
         * which have no directory entries of their own. */
        piece_seek(&c, at);
        while (r == LITRYN_OK && c.k < c.count && c.piece[c.k].at == at &&
               c.piece[c.k].kind == LITRYN_SECTION_RUN_PIECE)
        {
            litryn_section_segment *s = c.piece[c.k].segment;
            if (!s || s->length != c.piece[c.k].length || s->own || !s->count ||
                s->length > ends[1] - at || at < ends[0])
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            const bool whole = !m.pending.length;
            if (whole)
            {
                r = litryn_vector_push(out, &s, sizeof(litryn_section_segment *));
                if (r == LITRYN_OK)
                {
                    litryn_section_segment_hold(s);
                }
            }
            for (size_t k = 0; !whole && r == LITRYN_OK && k < s->count; ++k)
            {
                const litryn_section_entry *e = &s->entries[k];
                m.held_units += e->unit != NULL;
                m.hash = litryn_section_entry_hash(m.hash, e, m.own.data);
                r = litryn_vector_push(&m.pending, e, sizeof(*e));
                if (r == LITRYN_OK && (segment_cut(e) || m.held_units >= SEGMENT_MOST))
                {
                    r = segment_close(&m);
                }
            }
            at += s->length;
            piece_seek(&c, at);
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        const unsigned kind = directory[i * 16 + 7];
        const size_t length = (size_t)be64_field(directory + i * 16 + 8);
        if (length > html->length + SIZE_MAX / 2 - at)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        piece_seek(&c, at);
        while (mu < made_count && made_at[mu].at < at)
        {
            ++mu;
        }
        const litryn_section_piece *piece = c.k < c.count ? &c.piece[c.k] : NULL;
        litryn_section_entry e = {.kind = kind, .length = length};
        if (length && piece && piece->at <= at)
        {
            /* Within a piece: its unit's bytes. */
            litryn_section_unit *u = unit_of && c.k < piece_units->length ? unit_of[c.k] : NULL;
            if (!u || at - piece->at > piece->length || length > piece->length - (at - piece->at))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            e.unit = u;
            e.offset = at - piece->at;
        }
        else if (length && mu < made_count && made_at[mu].at == at &&
                 made_at[mu].unit->length == length)
        {
            e.unit = made_at[mu].unit;
        }
        if (e.unit && e.unit->allocator.user == a.user &&
            e.unit->allocator.allocate == a.allocate &&
            (keep.user != a.user || keep.allocate != a.allocate))
        {
            /* A unit that cannot outlive this publication: its bytes, the segment's own. */
            const unsigned char *unit_bytes = litryn_section_unit_bytes(e.unit);
            if (!unit_bytes)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            const size_t offset = e.offset;
            e = (litryn_section_entry){.kind = kind, .length = length, .offset = m.own.length};
            r = litryn_vector_append(&m.own, unit_bytes + offset, length);
        }
        else if (!e.unit)
        {
            /* Its bytes, in the buffer between pieces. */
            if (length &&
                ((piece && piece->at < at + length) || at < c.outside ||
                 at - c.outside > html->length || length > html->length - (at - c.outside)))
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            e.offset = m.own.length;
            r = litryn_vector_append(&m.own, bytes + (at - c.outside), length);
        }
        m.held_units += e.unit != NULL;
        if (r == LITRYN_OK)
        {
            m.hash = litryn_section_entry_hash(m.hash, &e, m.own.data);
            r = litryn_vector_push(&m.pending, &e, sizeof(e));
        }
        at += length;
        /* The entry ends the group it opened (a group of no entries, held or not, is taken
         * where it starts). */
        const bool group_end = g < group_count && groups->groups[g].entries &&
                               groups->groups[g].entry + groups->groups[g].entries == i + 1;
        const bool section_end = at == ends[0] || at == ends[1] || at == ends[2] || kind == 4 ||
                                 i + 1 == entries || group_end;
        if (r == LITRYN_OK && (section_end || segment_cut(&e) || m.held_units >= SEGMENT_MOST))
        {
            r = segment_close(&m);
        }
        if (r == LITRYN_OK && group_end)
        {
            groups->made[2 * g + 1] = out->length;
            ++g;
        }
    }
    if (r == LITRYN_OK && (m.pending.length || g != group_count))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (table)
    {
        litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
    }
    litryn_vector_destroy(&m.pending);
    litryn_vector_destroy(&m.own);
    if (r != LITRYN_OK)
    {
        segments_drop(out);
    }
    return r;
}

/* Whether sections of the writer's header and these segments are exactly `cold`, a whole sections
 * output: its header, every entry's kind and length its directory's, and its bytes the output's. */
static bool segments_cold_equal(const litryn_vector *list, const unsigned char *header,
                                const litryn_vector *cold)
{
    const unsigned char *bytes = cold->data;
    const size_t length = cold->length;
    if (length < LITRYN_SECTIONS_HEADER || memcmp(bytes, header, LITRYN_SECTIONS_HEADER))
    {
        return false;
    }
    const size_t directory_bytes = (size_t)be64_field(bytes + 40);
    if (directory_bytes % LITRYN_SECTIONS_ENTRY ||
        directory_bytes > length - LITRYN_SECTIONS_HEADER)
    {
        return false;
    }
    const size_t content = length - directory_bytes;
    const unsigned char *directory = bytes + content;
    const size_t entries = directory_bytes / LITRYN_SECTIONS_ENTRY;
    litryn_section_segment *const *s = list->data;
    size_t at = LITRYN_SECTIONS_HEADER;
    size_t i = 0;
    for (size_t j = 0; j < list->length; ++j)
    {
        for (size_t k = 0; k < s[j]->count; ++k, ++i)
        {
            const litryn_section_entry *e = &s[j]->entries[k];
            const unsigned char *have = litryn_section_entry_bytes(s[j], k);
            if (i >= entries || directory[i * 16 + 7] != e->kind ||
                be64_field(directory + i * 16 + 8) != e->length || e->length > content - at ||
                (e->length && (!have || memcmp(bytes + at, have, e->length))))
            {
                return false;
            }
            at += e->length;
        }
    }
    return i == entries && at == content;
}

/* Sections paint placing file pictures by reference (text_svg.h), painted cold with paging that
 * keeps nothing, for `pages` pages: its picture definitions' [start, end) appended to `images`. */
static litryn_result cold_referring_svg(litryn_native_publication *p, litryn_text_svg_limits limits,
                                        size_t pages, const litryn_text_svg_paging *warm,
                                        litryn_vector *svg, litryn_text_svg_work *work,
                                        litryn_vector *images)
{
    litryn_vector spans = {0};
    litryn_vector ends = {0};
    litryn_vector keys = {0};
    litryn_vector units = {0};
    litryn_result r = pages > SIZE_MAX / 2 - 1 ? LITRYN_ERROR_LIMIT : LITRYN_OK;
    r = r == LITRYN_OK ? litryn_vector_init(&spans, p->allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&spans, 2 * pages + 2) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&ends, p->allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&ends, pages + 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&keys, p->allocator, 1, 1) : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&units, p->allocator, sizeof(litryn_text_svg_image_unit),
                                 _Alignof(litryn_text_svg_image_unit))
            : r;
    if (r == LITRYN_OK)
    {
        litryn_text_svg_paging paging = {.spans = spans.data,
                                         .keys = &keys,
                                         .key_ends = ends.data,
                                         .image_units = images ? &units : NULL};
        if (warm->pending_pages)
        {
            /* A pending page's last paint copied where the warm svg refers to it, under the
             * retained outlines it was drawn with (PUBLISHING "Pending pages"). */
            paging.retained = warm->retained;
            paging.retained_definitions = warm->retained_definitions;
            paging.retained_definitions_length = warm->retained_definitions_length;
            paging.retained_glyphs = warm->retained_glyphs;
            paging.retained_glyphs_length = warm->retained_glyphs_length;
            paging.retained_images = warm->retained_images;
            paging.retained_image_count = warm->retained_image_count;
        }
        r = litryn_native_scene_svg_paged(p->scene, p->allocator, limits, svg, work, &paging);
    }
    for (size_t i = 0; r == LITRYN_OK && images && i < units.length; ++i)
    {
        const litryn_text_svg_image_unit *u = &((const litryn_text_svg_image_unit *)units.data)[i];
        const size_t pair[2] = {u->start, u->end};
        r = litryn_vector_append(images, pair, 2);
    }
    litryn_vector_destroy(&spans);
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&keys);
    litryn_vector_destroy(&units);
    return r;
}

/* The cold oracle: the same scene painted and serialized from nothing, into `out`, which the
 * retained pages' sections must equal exactly; any difference refuses this publication. */
static litryn_result verify_cold(litryn_native_publication *p, litryn_evaluated_identity identity,
                                 const litryn_native_html_story *stories,
                                 const litryn_text_svg_paging *warm,
                                 const litryn_native_html_parts *reused,
                                 litryn_text_svg_limits limits, size_t cap, litryn_vector *out)
{
    litryn_vector svg = {0};
    litryn_vector cold = {0};
    litryn_vector images = {0};
    litryn_text_svg_work work;
    limits.copy_records = true; /* The reference paint, against the records referred to. */
    if (reused->image_span_count || warm->pending_pages)
    {
        TRY(litryn_vector_init(&images, p->allocator, sizeof(size_t), _Alignof(size_t)));
        const litryn_result painted =
            cold_referring_svg(p, limits, reused->page_span_count / 2, warm, &svg, &work,
                               reused->image_span_count ? &images : NULL);
        if (painted != LITRYN_OK)
        {
            litryn_vector_destroy(&images);
            litryn_vector_destroy(&svg);
            return painted;
        }
    }
    else
    {
        TRY(litryn_native_scene_svg(p->scene, p->allocator, limits, &svg, &work));
    }
    litryn_native_html_parts parts = *reused;
    parts.svg = svg.data;
    parts.svg_length = svg.length;
    parts.image_spans = images.data;
    parts.image_span_count = images.length;
    parts.external_paint = NULL;
    parts.external_paint_lengths = NULL;
    parts.packet_reuse = NULL;
    parts.groups = NULL;
    parts.held_groups = NULL;
    parts.runs = NULL;
    parts.pieces = NULL;
    /* The cold svg holds every page's paint: its spans count the paint the warm one left out. */
    size_t *spans = NULL;
    if (reused->external_paint && reused->page_span_count)
    {
        if (litryn_allocate(p->allocator, reused->page_span_count * sizeof(size_t),
                            _Alignof(size_t), (void **)&spans) != LITRYN_OK)
        {
            litryn_vector_destroy(&svg);
            litryn_vector_destroy(&images);
            return LITRYN_ERROR_OUT_OF_MEMORY;
        }
        size_t outside = 0;
        for (size_t i = 0; i + 1 < reused->page_span_count; i += 2)
        {
            spans[i] = reused->page_spans[i] + outside;
            if (reused->external_paint[i / 2])
            {
                outside += reused->external_paint_lengths[i / 2];
            }
            spans[i + 1] = reused->page_spans[i + 1] + outside;
        }
        parts.page_spans = spans;
    }
    /* Cold: every story's chunks written, none recorded. */
    litryn_native_html_story *fresh = NULL;
    const size_t count = p->children.length;
    litryn_result r = LITRYN_OK;
    if (count)
    {
        r = litryn_allocate(p->allocator, count * sizeof(*fresh),
                            _Alignof(litryn_native_html_story), (void **)&fresh);
        for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
        {
            fresh[i] = stories[i];
            fresh[i].chunk_units = NULL;
            fresh[i].chunk_count = 0;
            fresh[i].chunk_ranges = NULL;
            fresh[i].context_units = NULL;
            fresh[i].context_unit_count = 0;
            fresh[i].context_ranges = NULL;
            fresh[i].written = NULL;
            fresh[i].writing = NULL;
            fresh[i].made = NULL;
        }
    }
    parts.source_cuts = NULL;
    parts.source_units = NULL;
    parts.source_chunk_count = 0;
    parts.source_ranges = NULL;
    if (r == LITRYN_OK)
    {
        r = litryn_evaluated_publication_html(p->allocator, identity, count ? fresh : stories,
                                              count, p->source.data, p->source.length, &parts, cap,
                                              &cold);
    }
    if (fresh)
    {
        litryn_deallocate(p->allocator, fresh, count * sizeof(*fresh),
                          _Alignof(litryn_native_html_story));
    }
    if (r == LITRYN_OK)
    {
        *out = cold;
        cold = (litryn_vector){0};
    }
    litryn_vector_destroy(&cold);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&images);
    if (spans)
    {
        litryn_deallocate(p->allocator, spans, reused->page_span_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    return r;
}

/* Each packet unit after the packet's head and components that no retained unit stands for, made
 * from the packet now: the output refers to it instead of holding a copy, and the retention takes
 * it over. Retained units no unit was kept from are released at once (nothing reads them again).
 * Without verify, which encodes the whole packet cold, the packet then keeps only the units before
 * the pages. NULL, with the packet and retention unchanged, when a unit cannot be made: the output
 * then holds those units itself. */
/* Each page's paint as the svg writer finishes it, made a retained unit and taken out of the svg
 * (litryn_text_svg_paging.take), so the svg never holds every page's paint as well. A unit that
 * cannot be made leaves its paint in the svg. */
typedef struct paint_taker
{
    litryn_allocator allocator;
    litryn_section_unit **made;
    size_t pages;
} paint_taker;

static bool take_paint(void *user, size_t page, const unsigned char *bytes, size_t length)
{
    paint_taker *t = user;
    return page < t->pages && !t->made[page] &&
           litryn_section_unit_create(t->allocator, bytes, length, &t->made[page]) == LITRYN_OK;
}

/* An offset in the svg as if no paint were taken, in the svg as it is: less the paint taken from
 * pages ending at or before it. `spans` are the pages' as if nothing were taken. */
static size_t svg_offset(size_t at, const size_t *spans, litryn_section_unit *const *made,
                         size_t pages)
{
    size_t taken = 0;
    for (size_t i = 0; i < pages && spans[2 * i + 1] <= at; ++i)
    {
        taken += made[i] ? made[i]->length : 0;
    }
    return at - taken;
}

/* 1 + the index of the last publication's head unit of a page it left pending, when that unit was
 * these bytes; else 0. */
static size_t last_head(const litryn_publication_retention *last, size_t page,
                        const unsigned char *bytes, size_t length)
{
    const size_t *ends = last->head_ends.data;
    if (!last->packet_first || page >= last->pages || last->head_ends.length != last->pages)
    {
        return 0;
    }
    const size_t start = page ? ends[page - 1] : 0;
    return length && ends[page] - start == length &&
                   !memcmp((const unsigned char *)last->heads.data + start, bytes, length)
               ? last->packet_first[page] + 1
               : 0;
}

/* The pending pages' head units of this packet, copied (heads, head_ends); none on failure. A
 * head the packet leaves out is a unit of `last` (NULL: of another), whose copy there, where it
 * has one as long, is its bytes; else none, which no later head then equals. */
static void pending_heads(litryn_allocator a, const litryn_publication_retention *last,
                          pending_set pending, const unsigned char *packet, const size_t *unit_ends,
                          const litryn_native_html_kept_unit *kept_units, const size_t *first_unit,
                          size_t pages, litryn_vector *heads, litryn_vector *ends)
{
    const size_t *last_ends =
        last && last->head_ends.length == last->pages ? last->head_ends.data : NULL;
    litryn_result r = litryn_vector_init(heads, a, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(ends, a, sizeof(size_t), _Alignof(size_t)) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(ends, pages ? pages : 1) : r;
    size_t absent = 0; /* Bytes of units the packet leaves out, before the unit. */
    for (size_t i = 0; r == LITRYN_OK && i < pages; ++i)
    {
        for (size_t k = first_unit[i]; r == LITRYN_OK && k < first_unit[i + 1]; ++k)
        {
            const size_t length = unit_ends[k + 2] - unit_ends[k + 1];
            if (kept_units[k + 2].absent)
            {
                absent += length;
                const size_t from = last_ends && i < last->pages && i ? last_ends[i - 1] : 0;
                if (k == first_unit[i] && pending_page(pending, i) && last_ends &&
                    i < last->pages && last_ends[i] - from == length)
                {
                    r = litryn_vector_append(heads, (const unsigned char *)last->heads.data + from,
                                             length);
                }
            }
            else if (k == first_unit[i] && pending_page(pending, i))
            {
                r = litryn_vector_append(heads, packet + unit_ends[k + 1] - absent, length);
            }
        }
        r = r == LITRYN_OK ? litryn_vector_append(ends, &heads->length, 1) : r;
    }
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(heads);
        litryn_vector_destroy(ends);
    }
}

static litryn_section_unit **
fresh_units(litryn_allocator a, litryn_publication_retention *retention,
            const litryn_publication_retention *records, litryn_vector *packet,
            const size_t *unit_ends, litryn_native_html_kept_unit *kept_units,
            const size_t *kept_from, size_t count, bool keep_packet, bool bodies)
{
    litryn_section_unit **fresh = NULL;
    bool *used = NULL;
    if (!count || litryn_allocate(a, count * sizeof(*fresh), _Alignof(litryn_section_unit *),
                                  (void **)&fresh) != LITRYN_OK)
    {
        return NULL;
    }
    /* The retained units no unit is kept from go now (not the whole retention's, which a later
     * completion may read), so the old and new are not all alive at once. */
    if (records == retention && retention->packet_count &&
        litryn_allocate(a, retention->packet_count, _Alignof(bool), (void **)&used) != LITRYN_OK)
    {
        litryn_deallocate(a, fresh, count * sizeof(*fresh), _Alignof(litryn_section_unit *));
        return NULL;
    }
    const unsigned char *raw = packet->data;
    size_t absent = 0; /* Bytes of units the packet leaves out, before unit k's. */
    bool made = true;
    for (size_t k = 0; k < count; ++k)
    {
        fresh[k] = NULL;
        const size_t length = unit_ends[k + 2] - unit_ends[k + 1];
        /* Kept units' bytes may be released; without `bodies` new ones are made released. */
        if (made && !kept_units[k + 2].external)
        {
            made = (bodies ? litryn_section_unit_create(retention->allocator,
                                                        raw + unit_ends[k + 1] - absent, length,
                                                        &fresh[k])
                           : litryn_section_unit_create_released(retention->allocator, length,
                                                                 &fresh[k])) == LITRYN_OK;
        }
        absent += kept_units[k + 2].absent ? length : 0;
    }
    if (!made)
    {
        units_release(a, fresh, count);
        litryn_deallocate(a, used, used ? retention->packet_count : 0, _Alignof(bool));
        return NULL;
    }
    if (used)
    {
        memset(used, 0, retention->packet_count);
    }
    for (size_t k = 0; k < count; ++k)
    {
        if (fresh[k])
        {
            kept_units[k + 2] =
                (litryn_native_html_kept_unit){.bytes = litryn_section_unit_bytes(fresh[k]),
                                               .length = fresh[k]->length,
                                               .external = true};
        }
        else if (used && kept_from[k] && kept_from[k] <= retention->packet_count)
        {
            used[kept_from[k] - 1] = true;
        }
        kept_units[k + 2].absent = kept_units[k + 2].absent || !keep_packet;
    }
    for (size_t k = 0; used && k < retention->packet_count; ++k)
    {
        if (!used[k])
        {
            litryn_section_unit_drop(retention->packets[k]);
            retention->packets[k] = NULL;
        }
    }
    litryn_deallocate(a, used, used ? retention->packet_count : 0, _Alignof(bool));
    if (!keep_packet)
    {
        packet->length = unit_ends[1];
        (void)litryn_vector_shrink_exact(packet);
    }
    return fresh;
}

/* Per publication line: 1 + the line of the publication these units were retained from whose
 * records it has, by its story's proof, or 0. The proof is the story's capture (display false:
 * both its regions and its cells were taken from that line, record_lines) or its display (its
 * draws were, line_matches); a story not captured again has its own lines. Allocated here, or
 * left NULL when no line is proved. */
static litryn_result old_lines(const litryn_native_publication *p,
                               const litryn_publication_retention *retention,
                               const litryn_native_scene_view *scene, size_t lines, bool display,
                               size_t **out)
{
    const size_t count = retention->locals.length;
    const size_t stories = p->children.length;
    const size_t olds = retention->stories.length;
    const publication_child *c = p->children.data;
    const retained_story *was = retention->stories.data;
    const litryn_u64 *locals = retention->locals.data;
    size_t *old_of = NULL;        /* Per child: the old story of its id, SIZE_MAX: none. */
    size_t *start = NULL;         /* Per old story: its first slot in by_local. */
    size_t *by_local = NULL;      /* Per old story's line: the old publication line. */
    const size_t **record = NULL; /* Per child: its lines' old lines, NULL: none. */
    size_t *record_count = NULL;  /* Per child: how many lines record holds. */
    bool *own = NULL;             /* Per child: retained, its lines its own. */
    size_t *from = NULL;
    size_t proved = 0;
    litryn_result r = LITRYN_OK;
#define GET(ptr, n, T) \
    if (r == LITRYN_OK) \
    r = litryn_allocate(p->allocator, ((n) ? (n) : 1) * sizeof(T), _Alignof(T), (void **)&(ptr))
    GET(old_of, stories, size_t);
    GET(start, olds + 1, size_t);
    GET(by_local, count, size_t);
    GET(record, stories, const size_t *);
    GET(record_count, stories, size_t);
    GET(own, stories, bool);
    GET(from, lines, size_t);
#undef GET
    /* Each old story's lines in its own order: they are 0 to its count less one, once each. */
    for (size_t k = 0; r == LITRYN_OK && k <= olds; ++k)
    {
        start[k] = 0;
    }
    for (size_t l = 0; r == LITRYN_OK && l < count; ++l)
    {
        const size_t k = (size_t)(locals[l] >> 32);
        r = k < olds ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        if (r == LITRYN_OK)
        {
            ++start[k + 1];
        }
    }
    for (size_t k = 0; r == LITRYN_OK && k < olds; ++k)
    {
        start[k + 1] += start[k];
    }
    for (size_t l = 0; r == LITRYN_OK && l < count; ++l)
    {
        by_local[l] = SIZE_MAX;
    }
    for (size_t l = 0; r == LITRYN_OK && l < count; ++l)
    {
        const size_t k = (size_t)(locals[l] >> 32);
        const size_t j = (size_t)(locals[l] & UINT32_MAX);
        if (j >= start[k + 1] - start[k] || by_local[start[k] + j] != SIZE_MAX)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        by_local[start[k] + j] = l;
    }
    /* A child's lines are proved only when it is the same story, found by its id (stories come
     * and go with pages), captured from the very capture those units were made with (the
     * conditions pages_same requires of whole pages). Stories keep their order: the old story
     * after the last one found is tried first. */
    for (size_t i = 0, next = 0; r == LITRYN_OK && i < stories; ++i)
    {
        const litryn_native_presentation *now = c[i].current;
        record[i] = NULL;
        record_count[i] = 0;
        own[i] = false;
        size_t k = next < olds && !strcmp(was[next].id, c[i].id) ? next : 0;
        while (k < olds && strcmp(was[k].id, c[i].id))
        {
            ++k;
        }
        old_of[i] = k < olds ? k : SIZE_MAX;
        next = k < olds ? k + 1 : next;
        if (!now || k == olds || !was[k].captured)
        {
            continue;
        }
        if (c[i].retained)
        {
            own[i] = captured_for(now) == was[k].captured;
        }
        /* A continued layout's draws are those of the lines its records name. */
        else if (now->record_publication == was[k].captured &&
                 (display ? now->layout_continued : now->record_lines.length != 0))
        {
            record[i] = now->record_lines.data;
            record_count[i] = now->record_lines.length;
        }
        else if (now->record_publication == was[k].captured && display && now->frame)
        {
            litryn_text_display_view shown;
            if (litryn_text_display_get(litryn_render_frame_display(now->frame), &shown) ==
                    LITRYN_OK &&
                shown.line_matches)
            {
                record[i] = shown.line_matches;
                record_count[i] = shown.line_count;
            }
        }
    }
    for (size_t l = 0; r == LITRYN_OK && l < lines; ++l)
    {
        from[l] = 0;
        const size_t i = scene->lines[l].owner.story;
        const size_t k = scene->lines[l].owner.local;
        if (i >= stories)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        const size_t j = own[i] ? k : record[i] && k < record_count[i] ? record[i][k] : SIZE_MAX;
        const size_t o = old_of[i];
        if (o != SIZE_MAX && j < start[o + 1] - start[o])
        {
            from[l] = by_local[start[o] + j] + 1;
            ++proved;
        }
    }
    litryn_deallocate(p->allocator, start, (olds + 1) * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(p->allocator, old_of, (stories ? stories : 1) * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(p->allocator, by_local, (count ? count : 1) * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(p->allocator, (void *)record, (stories ? stories : 1) * sizeof(*record),
                      _Alignof(const size_t *));
    litryn_deallocate(p->allocator, record_count, (stories ? stories : 1) * sizeof(size_t),
                      _Alignof(size_t));
    litryn_deallocate(p->allocator, own, (stories ? stories : 1) * sizeof(bool), _Alignof(bool));
    if (r != LITRYN_OK || !proved)
    {
        litryn_deallocate(p->allocator, from, (lines ? lines : 1) * sizeof(size_t),
                          _Alignof(size_t));
        /* An inconsistent record proves nothing: every line is written afresh. */
        return r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_OK;
    }
    *out = from;
    return LITRYN_OK;
}

/* Per publication line: 1 + the retained packet unit its records were taken from (old_lines), or
 * 0; with lengths, that unit's length (SIZE_MAX: none). NULL both when no line is proved. */
static litryn_result moved_lines(const litryn_native_publication *p,
                                 const litryn_publication_retention *retention,
                                 const litryn_native_scene_view *scene, size_t lines, bool lengths,
                                 size_t **out_from, size_t **out_lengths)
{
    size_t *from = NULL;
    TRY(old_lines(p, retention, scene, lines, false, &from));
    if (!from)
    {
        return LITRYN_OK;
    }
    const size_t count = retention->locals.length;
    size_t *old_unit = NULL; /* Per old line: its unit. */
    size_t *length = NULL;
    litryn_result r = litryn_allocate(p->allocator, (count ? count : 1) * sizeof(size_t),
                                      _Alignof(size_t), (void **)&old_unit);
    if (r == LITRYN_OK && lengths)
    {
        r = litryn_allocate(p->allocator, lines * sizeof(size_t), _Alignof(size_t),
                            (void **)&length);
    }
    for (size_t i = 0, line = 0; r == LITRYN_OK && i < retention->pages; ++i)
    {
        for (size_t k = retention->packet_first[i] + 1;
             k < retention->packet_first[i + 1] && line < count; ++k)
        {
            old_unit[line++] = k;
        }
    }
    for (size_t l = 0; r == LITRYN_OK && l < lines; ++l)
    {
        const litryn_section_unit *u =
            from[l] && from[l] <= count ? retention->packets[old_unit[from[l] - 1]] : NULL;
        from[l] = u ? old_unit[from[l] - 1] + 1 : 0;
        if (length)
        {
            length[l] = u ? u->length : SIZE_MAX;
        }
    }
    litryn_deallocate(p->allocator, old_unit, (count ? count : 1) * sizeof(size_t),
                      _Alignof(size_t));
    if (r != LITRYN_OK)
    {
        litryn_deallocate(p->allocator, from, lines * sizeof(size_t), _Alignof(size_t));
        if (length)
        {
            litryn_deallocate(p->allocator, length, lines * sizeof(size_t), _Alignof(size_t));
        }
        return r;
    }
    *out_from = from;
    *out_lengths = length;
    return LITRYN_OK;
}

/* Per publication line: the glyph run text it had where it last stood (old_lines by its display),
 * in the retained page paint, or none. NULL when no line has one. With out_from, the lines it
 * stood at (old_lines' `from`, lines of them), which the caller then owns. */
static litryn_result paint_copies(const litryn_native_publication *p,
                                  const litryn_publication_retention *retention,
                                  const litryn_native_scene_view *scene, size_t lines,
                                  litryn_text_svg_line_text **out, size_t **out_from)
{
    size_t *from = NULL;
    TRY(old_lines(p, retention, scene, lines, true, &from));
    if (!from)
    {
        return LITRYN_OK;
    }
    litryn_text_svg_line_text *copies = NULL;
    const litryn_result r = litryn_allocate(p->allocator, lines * sizeof(*copies),
                                            _Alignof(litryn_text_svg_line_text), (void **)&copies);
    const paint_line *at = retention->paint_lines.data;
    for (size_t l = 0; r == LITRYN_OK && l < lines; ++l)
    {
        copies[l] = (litryn_text_svg_line_text){0};
        const size_t j = from[l] - 1;
        if (!from[l] || j >= retention->paint_lines.length)
        {
            continue;
        }
        const paint_line *pl = &at[j];
        const litryn_section_unit *u = pl->length != SIZE_MAX && pl->page < retention->pages
                                           ? retention->paints[pl->page]
                                           : NULL;
        const litryn_section_unit *k = u ? retention->keys[pl->page] : NULL;
        if (u && k && pl->offset <= u->length && pl->length <= u->length - pl->offset &&
            pl->key_offset <= k->length && pl->key_length <= k->length - pl->key_offset)
        {
            copies[l] = (litryn_text_svg_line_text){litryn_section_unit_bytes(u) + pl->offset,
                                                    litryn_section_unit_bytes(k) + pl->key_offset,
                                                    pl->length, pl->key_length, pl->head};
        }
    }
    if (r == LITRYN_OK && out_from)
    {
        *out_from = from;
        from = NULL;
    }
    if (from)
    {
        litryn_deallocate(p->allocator, from, lines * sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        *out = copies;
    }
    return r;
}

/* The retention whose units this publication's records were captured against: the last
 * publication's, or the last whole one's while pages are pending (litryn_publication_retention
 * .whole) when more of the stories' records were taken from its captures, as a completion's are. */
static const litryn_publication_retention *records_of(const litryn_native_publication *p,
                                                      const litryn_publication_retention *r)
{
    const litryn_publication_retention *w = r->whole;
    if (!w || w->resources != r->resources)
    {
        return r;
    }
    size_t votes[2] = {0, 0};
    const publication_child *c = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        const litryn_u64 made = c[i].retained  ? captured_for(c[i].current)
                                : c[i].current ? c[i].current->record_publication
                                               : 0;
        for (size_t side = 0; made && side < 2; ++side)
        {
            const litryn_publication_retention *t = side ? w : r;
            const retained_story *was = t->stories.data;
            for (size_t k = 0; k < t->stories.length; ++k)
            {
                votes[side] += was[k].captured == made && !strcmp(was[k].id, c[i].id);
            }
        }
    }
    return votes[1] > votes[0] ? w : r;
}

/* The pages left pending (PUBLISHING "Pending pages"): from the fewest exact pages of a story
 * that stopped (SIZE_MAX when none did), and a story's pending pages before its last exact one. */
static pending_set pending_from(const litryn_native_publication *p)
{
    size_t from = SIZE_MAX;
    const bool *holes = NULL;
    const publication_child *c = p->children.data;
    for (size_t i = 0; i < p->children.length; ++i)
    {
        litryn_text_display_view d;
        if (c[i].current && c[i].current->frame &&
            litryn_text_display_get(litryn_render_frame_display(c[i].current->frame), &d) ==
                LITRYN_OK &&
            (d.exact_pages < d.page_count || d.pending))
        {
            from = d.exact_pages < d.page_count && d.exact_pages < from ? d.exact_pages : from;
            holes = d.pending ? d.pending : holes;
        }
    }
    return (pending_set){from, holes};
}

/* This publication's paint_lines: each line's records where the paint wrote them (line_texts,
 * relative to its page's paint), or, on a page whose retained paint stands for it, that page's
 * line in the same place. A pending page (from `pending` on) keeps paint of other lines, so its
 * lines have none. On failure none, so no later line is copied from here. */
static void paint_lines_next(const litryn_publication_retention *retention,
                             const litryn_inspection_view *inspection, const size_t *spans,
                             const size_t *key_ends, const size_t *line_texts,
                             const size_t *line_keys, const litryn_text_svg_line_head *line_heads,
                             const size_t *line_cuts, const bool *referred, pending_set pending,
                             litryn_vector *out)
{
    *out = (litryn_vector){0};
    if (!line_texts || !line_keys || !inspection->framed ||
        litryn_vector_init(out, retention->allocator, sizeof(paint_line), _Alignof(paint_line)) !=
            LITRYN_OK ||
        litryn_vector_reserve_exact(out, inspection->lines ? inspection->lines : 1) != LITRYN_OK)
    {
        litryn_vector_destroy(out);
        return;
    }
    const paint_line *old = retention->paint_lines.data;
    const size_t old_count = retention->paint_lines.length;
    size_t first = 0;     /* This page's first line. */
    size_t old_first = 0; /* The old page's first line, its lines in page order. */
    size_t page = 0;
    size_t was_page = SIZE_MAX;
    for (size_t l = 0; l < inspection->lines; ++l)
    {
        while (l - inspection->page_lines[page].first_line >= page_line_count(inspection, page))
        {
            ++page;
        }
        if (page != was_page)
        {
            was_page = page;
            first = l;
            while (old_first < old_count && old[old_first].page < page)
            {
                ++old_first;
            }
        }
        paint_line pl = {page, 0, SIZE_MAX, 0, 0, SIZE_MAX, {0}};
        const size_t key_start = page ? key_ends[page - 1] : 0;
        if (line_texts[2 * l] != SIZE_MAX && line_texts[2 * l] >= spans[2 * page] &&
            line_keys[2 * l] != SIZE_MAX && line_keys[2 * l] >= key_start)
        {
            pl.offset = line_texts[2 * l] - spans[2 * page];
            pl.length = line_texts[2 * l + 1] - line_texts[2 * l];
            pl.key_offset = line_keys[2 * l] - key_start;
            pl.key_length = line_keys[2 * l + 1] - line_keys[2 * l];
            pl.cut = line_cuts ? line_cuts[l] : SIZE_MAX;
            pl.head = line_heads ? line_heads[l] : (litryn_text_svg_line_head){0};
        }
        else if (referred && referred[page] && !pending_page(pending, page) &&
                 old_first + (l - first) < old_count && old[old_first + (l - first)].page == page)
        {
            pl = old[old_first + (l - first)];
        }
        ((paint_line *)out->data)[l] = pl; /* Reserved. */
    }
    out->length = inspection->lines;
}

/* This publication's pages' paint cut at its lines (litryn_native_html_parts.paint_cuts): a page
 * this paint wrote, at the line_texts of its lines, relative to where the page's paint stood
 * (spans, as painted), in paint order; a page whose retained paint stands for it (referred), as
 * that paint was cut (`painted`: the records' retention before the first pending page, else the
 * last one). Per line, its place among its page's cuts (line_cuts, SIZE_MAX: none, or a retained
 * page's line) and per cut its line (cut_lines, SIZE_MAX: a retained page's). A page whose lines
 * overlap is one unit. False, with nothing made, when they cannot be made. */
typedef struct paint_cut_list
{
    litryn_vector cuts, ends, cut_lines, line_cuts;
} paint_cut_list;

static void paint_cut_list_destroy(paint_cut_list *c)
{
    litryn_vector_destroy(&c->cuts);
    litryn_vector_destroy(&c->ends);
    litryn_vector_destroy(&c->cut_lines);
    litryn_vector_destroy(&c->line_cuts);
}

/* Whether the retention's paint cuts are known: one end per page. */
static bool cuts_known(const litryn_publication_retention *r)
{
    return r && r->paint_cut_ends.length == r->pages && (!r->pages || r->paint_cut_ends.data);
}

/* Page i's cuts in r ([*first, *end) of its pairs), r's cuts being known. */
static void page_cuts(const litryn_publication_retention *r, size_t i, size_t *first, size_t *end)
{
    const size_t *ends = r->paint_cut_ends.data;
    *first = i ? ends[i - 1] : 0;
    *end = ends[i];
}

static bool paint_cuts_make(litryn_allocator a, const litryn_inspection_view *inspection,
                            const size_t *line_texts, const size_t *spans, const bool *referred,
                            const litryn_publication_retention *records,
                            const litryn_publication_retention *retention, pending_set pending,
                            paint_cut_list *out)
{
    *out = (paint_cut_list){0};
    const size_t pages = inspection->pages;
    const size_t lines = inspection->lines;
    bool ok =
        litryn_vector_init(&out->cuts, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK &&
        litryn_vector_init(&out->ends, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK &&
        litryn_vector_init(&out->cut_lines, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK &&
        litryn_vector_init(&out->line_cuts, a, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK &&
        litryn_vector_reserve_exact(&out->ends, pages ? pages : 1) == LITRYN_OK &&
        litryn_vector_reserve_exact(&out->line_cuts, lines ? lines : 1) == LITRYN_OK;
    for (size_t l = 0; ok && l < lines; ++l)
    {
        const size_t none = SIZE_MAX;
        (void)litryn_vector_append(&out->line_cuts, &none, 1); /* Reserved. */
    }
    size_t *line_cuts = out->line_cuts.data;
    size_t l = 0; /* The first line of page i: lines stand in page order. */
    for (size_t i = 0; ok && i < pages; ++i)
    {
        const size_t first_line = l;
        l += page_line_count(inspection, i);
        const size_t first = out->cuts.length / 2;
        const litryn_publication_retention *painted =
            !pending_page(pending, i) ? records : retention;
        if (referred && referred[i])
        {
            /* The retained paint's own cuts, when they are known. */
            size_t from = 0;
            size_t end = 0;
            if (cuts_known(painted) && i < painted->pages)
            {
                page_cuts(painted, i, &from, &end);
            }
            const size_t *pairs = painted ? painted->paint_cuts.data : NULL;
            for (size_t k = from; ok && k < end; ++k)
            {
                const size_t none = SIZE_MAX;
                ok = litryn_vector_append(&out->cuts, pairs + 2 * k, 2) == LITRYN_OK &&
                     litryn_vector_append(&out->cut_lines, &none, 1) == LITRYN_OK;
            }
        }
        else if (line_texts)
        {
            const size_t origin = spans[2 * i];
            const size_t length = spans[2 * i + 1] - origin;
            for (size_t k = first_line; ok && k < l; ++k)
            {
                const size_t start = line_texts[2 * k];
                const size_t end = line_texts[2 * k + 1];
                if (start == SIZE_MAX || start < origin || end <= start || end - origin > length)
                {
                    continue;
                }
                /* In paint order: placed among the page's cuts so far. */
                const size_t pair[2] = {start - origin, end - origin};
                ok = litryn_vector_append(&out->cuts, pair, 2) == LITRYN_OK &&
                     litryn_vector_append(&out->cut_lines, &k, 1) == LITRYN_OK;
                size_t *c = out->cuts.data;
                size_t *who = out->cut_lines.data;
                for (size_t j = out->cuts.length / 2 - 1;
                     ok && j > first && c[2 * j - 2] > c[2 * j]; --j)
                {
                    const size_t t[3] = {c[2 * j - 2], c[2 * j - 1], who[j - 1]};
                    c[2 * j - 2] = c[2 * j];
                    c[2 * j - 1] = c[2 * j + 1];
                    who[j - 1] = who[j];
                    c[2 * j] = t[0];
                    c[2 * j + 1] = t[1];
                    who[j] = t[2];
                }
            }
            /* Lines that overlap leave the page one unit. */
            const size_t *c = out->cuts.data;
            for (size_t j = first + 1; ok && j < out->cuts.length / 2; ++j)
            {
                if (c[2 * j] < c[2 * j - 1])
                {
                    out->cuts.length = 2 * first;
                    out->cut_lines.length = first;
                    break;
                }
            }
            const size_t *who = out->cut_lines.data;
            for (size_t j = first; ok && j < out->cut_lines.length; ++j)
            {
                line_cuts[who[j]] = j - first;
            }
        }
        const size_t end = out->cuts.length / 2;
        ok = ok && litryn_vector_append(&out->ends, &end, 1) == LITRYN_OK;
    }
    if (!ok || l != lines)
    {
        paint_cut_list_destroy(out);
        return false;
    }
    return true;
}

/* All temporary and final materialization shares the producer's live memory cap.
 * Previous HTML survives a failed reserialization. */
litryn_result litryn_native_publication_serialize(litryn_native_publication *p, bool sections,
                                                  size_t cap,
                                                  const litryn_authored_edit_post_selection *post,
                                                  size_t typed_page, litryn_native_report *report,
                                                  litryn_serialization_profile *profile)
{
    if (!p || !cap || !report)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_u64 began = litryn_native_cpu_now();
    p->limited = false;
    /* The page entries the retention's line box reads walk past (stage_work.h). */
    size_t *walked =
        p->request.work ? &p->request.work->stage[LITRYN_STAGE_SERIALIZATION].walked : NULL;
    litryn_native_scene_view scene;
    TRY(litryn_native_scene_get(p->scene, &scene));
    if (profile)
    {
        clock_t (*read_clock)(void) = profile->read_clock;
        *profile = (litryn_serialization_profile){.read_clock = read_clock,
                                                  .invoked = true,
                                                  .revision = scene.identity.revision,
                                                  .publication = scene.identity.frame,
                                                  .source_id = scene.identity.source,
                                                  .source_bytes = p->source.length,
                                                  .sections = sections};
    }
    litryn_inspection_view inspection;
    litryn_inspection_work inspection_work;
    TRY(litryn_native_inspection_get(scene.inspection, &inspection, &inspection_work));
    /* Under verify, retained bytes made again from records differed from those kept. */
    if ((inspection.pages && !inspection.page_boxes) ||
        (sections && p->retention && p->retention->restore_differed))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector svg = {0};
    litryn_vector packet = {0};
    litryn_vector packet_ends = {0};
    litryn_vector spans = {0};
    litryn_vector keys = {0};
    litryn_vector key_ends = {0};
    litryn_vector frames = {0};
    litryn_vector frames_ends = {0};
    litryn_vector html = {0};
    litryn_text_svg_work work;
    /* Bytes are retained only for sections, whose directory locates them. */
    litryn_publication_retention *retention = sections ? p->retention : NULL;
    /* A publication leaving pages pending after a whole one: that one's pages are held before
     * this one writes over them, for the completion that takes its records from there. */
    const pending_set pending = pending_from(p);
    if (retention && (pending.from < inspection.pages || pending.holes) && !retention->stopped &&
        retention->publication)
    {
        litryn_publication_retention_destroy(retention->whole);
        retention->whole = retention_pages_copy(retention);
    }
    /* Where this publication's pages and lines are proved the same from; pending pages keep the
     * last publication's paint whatever it is. */
    const litryn_publication_retention *records = retention ? records_of(p, retention) : NULL;
    /* Pages the retention has none for, after an edit that added some, are written afresh. */
    const bool usable = retention && retention->resources == scene.identity.resources;
    litryn_text_svg_page_retained *kept_pages = NULL;
    litryn_native_html_kept_unit *kept_units = NULL;
    if (retention)
    {
        retention->reused_paint = retention->reused_packet = 0;
    }
    /* No artificial ceiling (DEVELOPMENT "No artificial limits"): output, storage, outlines and
     * drawing work are bounded by memory, the fonts' own outlines and the representation. */
    const litryn_text_svg_limits limits = {SIZE_MAX,
                                           LITRYN_TEXT_SVG_SEGMENTS_UNBOUNDED,
                                           SIZE_MAX,
                                           SIZE_MAX,
                                           SIZE_MAX,
                                           SIZE_MAX,
                                           INT64_MAX,
                                           0,
                                           p->glyph_runs,
                                           NULL,
                                           0,
                                           false,
                                           0,
                                           NULL,
                                           0,
                                           false,
                                           false};
    report->phase = LITRYN_NATIVE_SERIALIZATION;
    /* A page whose regions and cells are copies of the same page of the publication these units
     * were retained from has that page's packet unit: the body is relative to its page, so it is
     * neither encoded again nor proved by unpacking. Only where the scene's index is its one
     * story's own. */
    bool *identical = NULL;
    const publication_child *only = p->children.length == 1 ? p->children.data : NULL;
    litryn_result r = LITRYN_OK;
    if (usable && only && !only->retained && litryn_native_scene_borrowed(p->scene) &&
        records->publication && only->current->record_publication == records->publication &&
        only->current->record_pages.length == inspection.pages && inspection.pages)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&identical);
        const size_t *from = only->current->record_pages.data;
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            size_t first;
            size_t count;
            identical[i] = from[i] == i && retained_page(records, i, &first, &count);
        }
    }
    else if (usable && records->publication && inspection.pages && p->children.length)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&identical);
        if (r == LITRYN_OK)
        {
            r = pages_same(p, records, &scene, &inspection, identical);
        }
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            size_t first;
            size_t count;
            identical[i] = identical[i] && retained_page(records, i, &first, &count);
        }
    }
    /* And its lines' reading order runs as it ran there, which the head unit states: a page of the
     * same records is another page's neighbour in it once a pending page's lines stand between. */
    for (size_t i = 0, line = 0; r == LITRYN_OK && identical && i < inspection.pages; ++i)
    {
        const size_t start = line;
        line += page_line_count(&inspection, i);
        identical[i] = identical[i] && same_runs(records, &inspection, i, start, line, walked);
    }
    /* And pages holding no records, as their retained pages held none, with the same boxes. */
    bool *bare = NULL;
    if (r == LITRYN_OK && usable && records->publication && inspection.framed && inspection.pages)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&bare);
        r = r == LITRYN_OK ? bare_pages(records, &scene, &inspection, bare) : r;
    }
    /* Pages whose units the packet leaves out: their retained units stand for them, a head and a
     * unit per line, so only where the page has as many lines as it had units less one. Under
     * verify every page is encoded, and a bare page whose units are not its retained ones
     * refuses the publication. */
    const bool verify = p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    for (size_t i = 0; r == LITRYN_OK && identical && bare && i < inspection.pages; ++i)
    {
        bare[i] = bare[i] || identical[i];
    }
    const bool *omitted = verify ? NULL : bare ? bare : identical;
    litryn_packet_kept *kept_arg = NULL;
    size_t *kept_lengths = NULL;
    const size_t old_units = records ? records->packet_count : 0;
    if (r == LITRYN_OK && omitted && inspection.framed && old_units)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(*kept_arg),
                            _Alignof(litryn_packet_kept), (void **)&kept_arg);
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, old_units * sizeof(size_t), _Alignof(size_t),
                                (void **)&kept_lengths);
        }
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            const size_t lines = page_line_count(&inspection, i);
            size_t first;
            size_t count;
            kept_arg[i] = (litryn_packet_kept){0};
            if (omitted[i] && retained_page(records, i, &first, &count) && count == lines + 1)
            {
                for (size_t k = 0; k < count; ++k)
                {
                    kept_lengths[first + k] = records->packets[first + k]->length;
                }
                kept_arg[i] = (litryn_packet_kept){.lengths = kept_lengths + first, .count = count};
                /* Its head counts its lines and runs, so the packet reads none of its lines, and
                 * gives the bytes a head made again keeps but for its bindings. */
                const litryn_section_unit *head = records->packets[first];
                kept_arg[i].head = litryn_section_unit_bytes(head);
                size_t head_lines;
                kept_arg[i].counted =
                    litryn_native_packet_head(litryn_section_unit_bytes(head), head->length,
                                              &head_lines, &kept_arg[i].runs) &&
                    head_lines == count - 1;
                /* Released, its bindings as kept stand for them, and give its runs. */
                const size_t *bound_ends = records->packet_binding_ends.data;
                if (!kept_arg[i].head && records->packet_binding_ends.length == records->pages)
                {
                    const size_t from = i ? bound_ends[i - 1] : 0;
                    const size_t length = bound_ends[i] - from;
                    if (from <= bound_ends[i] && bound_ends[i] <= records->packet_bindings.length &&
                        length >= LITRYN_NATIVE_PACKET_BINDINGS &&
                        (length - LITRYN_NATIVE_PACKET_BINDINGS) % LITRYN_NATIVE_PACKET_RUN == 0)
                    {
                        kept_arg[i].bindings =
                            (const unsigned char *)records->packet_bindings.data + from;
                        kept_arg[i].bindings_length = length;
                        kept_arg[i].runs =
                            (length - LITRYN_NATIVE_PACKET_BINDINGS) / LITRYN_NATIVE_PACKET_RUN;
                        kept_arg[i].counted = true;
                    }
                }
            }
        }
    }
    /* Lines whose regions and cells the capture took from a line of the publication these units
     * were retained from, each moved alike: that line's unit, relative to its line, is theirs by
     * the same proof as a page's (line_from: 1 + the retained unit's index, 0: none). A story's
     * line is the line its capture recorded (a retained story's, its own); the publication line
     * it was is found by its story and line there. Without verify their bytes are left out of the
     * packet too. */
    size_t *line_from = NULL;
    size_t *kept_lines = NULL;
    if (r == LITRYN_OK && usable && records->publication && records->packet_first &&
        records->packet_count > records->pages && inspection.lines &&
        scene.line_count == inspection.lines &&
        records->locals.length == records->packet_count - records->pages)
    {
        r = moved_lines(p, records, &scene, inspection.lines, omitted != NULL, &line_from,
                        &kept_lines);
    }
    litryn_serialization_begin(profile, 1);
    /* Each page's first unit (the retention's own: it takes this over with the units), and per
     * kept page whether its head is made again. */
    size_t *first_unit = NULL;
    bool *heads_made = NULL;
    /* Each page's bindings, which the retention keeps with the units (and takes over). */
    litryn_vector bindings = {0};
    litryn_vector binding_ends = {0};
    if (r == LITRYN_OK && retention)
    {
        r = litryn_allocate(retention->allocator, (inspection.pages + 1) * sizeof(size_t),
                            _Alignof(size_t), (void **)&first_unit);
        r = r == LITRYN_OK ? litryn_vector_init(&bindings, retention->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? litryn_vector_init(&binding_ends, retention->allocator, sizeof(size_t),
                                                _Alignof(size_t))
                           : r;
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&binding_ends, inspection.pages) : r;
    }
    if (r == LITRYN_OK && kept_arg)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&heads_made);
    }
    if (r == LITRYN_OK)
    {
        /* Verify encodes every page, so its cold serialization checks each unit taken here. */
        litryn_packet_pages placed = {
            first_unit, heads_made, retention ? &bindings : NULL,
            retention ? binding_ends.data : NULL,
            p->request.work ? &p->request.work->stage[LITRYN_STAGE_SERIALIZATION] : NULL};
        r = litryn_native_inspection_segments(p->allocator, scene.inspection, scene.interaction,
                                              kept_arg, kept_lines, SIZE_MAX, &packet, &packet_ends,
                                              &placed);
        binding_ends.length = r == LITRYN_OK && retention ? inspection.pages : 0;
    }
    /* Which retained unit each unit is (1 + its index, 0: none). */
    const size_t units = packet_ends.length >= 2 ? packet_ends.length - 2 : 0;
    size_t *kept_from = NULL;
    if (r == LITRYN_OK && first_unit && packet_ends.length >= 2)
    {
        if (first_unit[inspection.pages] != units)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, (units ? units : 1) * sizeof(size_t),
                                _Alignof(size_t), (void **)&kept_from);
        }
        if (r == LITRYN_OK)
        {
            memset(kept_from, 0, (units ? units : 1) * sizeof(size_t));
        }
    }
    /* The whole packet's length: identical pages' units are left out of its bytes. */
    const size_t packet_length = packet_ends.length
                                     ? ((const size_t *)packet_ends.data)[packet_ends.length - 1]
                                     : packet.length;
    litryn_serialization_end(profile, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&spans, p->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK && inspection.pages > SIZE_MAX / 2)
    {
        r = LITRYN_ERROR_LIMIT;
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&spans, inspection.pages ? inspection.pages * 2 : 2);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&keys, p->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&key_ends, p->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&key_ends, inspection.pages ? inspection.pages : 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&frames, p->allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&frames_ends, p->allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve(&frames_ends, inspection.pages ? inspection.pages : 1);
    }
    if (r == LITRYN_OK && usable)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(*kept_pages),
                            _Alignof(litryn_text_svg_page_retained), (void **)&kept_pages);
    }
    /* Units are kept or made for every page whenever the output is sections: new ones as well as
     * retained ones are referred to, never copied into it. */
    if (r == LITRYN_OK && kept_from)
    {
        r = litryn_allocate(p->allocator, packet_ends.length * sizeof(*kept_units),
                            _Alignof(litryn_native_html_kept_unit), (void **)&kept_units);
    }
    if (r == LITRYN_OK && kept_units)
    {
        memset(kept_units, 0, packet_ends.length * sizeof(*kept_units));
    }
    /* Per page, 1 + the last publication's unit its head is byte for byte, for a pending page:
     * its records are no capture's, so no proof names it, and the bytes kept of that unit do
     * (0: none). */
    size_t *last_heads = NULL;
    if (r == LITRYN_OK && usable && kept_units && inspection.pages)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(*last_heads), _Alignof(size_t),
                            (void **)&last_heads);
    }
    /* Per page group, body then packet: its entries are the last publication's same page's
     * (segments_make takes that group's segments unread). */
    bool *held_groups = NULL;
    if (r == LITRYN_OK && retention && inspection.pages)
    {
        r = litryn_allocate(p->allocator, 2 * inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&held_groups);
        if (r == LITRYN_OK)
        {
            memset(held_groups, 0, 2 * inspection.pages * sizeof(bool));
        }
    }
    if (r == LITRYN_OK && usable && kept_units)
    {
        const size_t *unit_ends = packet_ends.data;
        const unsigned char *raw = packet.data;
        size_t absent = 0; /* Identical pages' units, which the packet leaves out. */
        for (size_t i = 0; i < inspection.pages; ++i)
        {
            litryn_text_svg_page_retained *page = &kept_pages[i];
            *page = (litryn_text_svg_page_retained){0};
            /* A pending page's paint is the last publication's; another's, where its records'. */
            const litryn_publication_retention *painted =
                !pending_page(pending, i) ? records : retention;
            if (i < painted->pages && painted->paints[i])
            {
                page->paint = litryn_section_unit_bytes(painted->paints[i]);
                page->paint_length = painted->paints[i]->length;
                /* A blank page's has no key. */
                page->key = painted->keys[i] ? litryn_section_unit_bytes(painted->keys[i]) : NULL;
                page->key_length = painted->keys[i] ? painted->keys[i]->length : 0;
                if (painted->frames && painted->frames[i])
                {
                    page->frames = litryn_section_unit_bytes(painted->frames[i]);
                    page->frames_length = painted->frames[i]->length;
                }
            }
            /* A retained unit stands for a unit only by proof, never by comparing bytes, so a
             * worker that lets them go refers to the same units as one that keeps them: the
             * page's (its records the same, or none as before), a line's (its regions and cells
             * taken from a line of the last capture), or a pending page's head. */
            const size_t from = first_unit[i];
            const size_t count = first_unit[i + 1] - from;
            size_t old = 0;
            size_t old_count;
            const bool held = retained_page(records, i, &old, &old_count) && old_count == count;
            const bool *proof = bare ? bare : identical;
            const bool proved = held && proof && proof[i];
            const bool left_out = held && kept_arg && kept_arg[i].count;
            /* A page left out whose head the packet made again, its bindings having moved. */
            const bool head_made = left_out && heads_made && heads_made[i];
            if (last_heads)
            {
                const bool encoded = count && (!left_out || head_made) && pending_page(pending, i);
                last_heads[i] = encoded
                                    ? last_head(retention, i, raw + unit_ends[from + 1] - absent,
                                                unit_ends[from + 2] - unit_ends[from + 1])
                                    : 0;
            }
            size_t taken = 0;
            bool own = records == retention && held; /* Each unit the page's own there. */
            for (size_t k = 0; k < count; ++k)
            {
                const size_t u = from + k + 2;
                const size_t length = unit_ends[u] - unit_ends[u - 1];
                /* A line taken by proof (its bytes left out without verify), else the page's. */
                const size_t line = from - i + k - 1;
                const size_t moved = !proved && k && line_from ? line_from[line] : 0;
                /* The last publication's head of a pending page, where its units are the records.
                 */
                const size_t head = !k && records == retention && last_heads ? last_heads[i] : 0;
                const size_t kept = moved ? moved : head ? head : proved ? old + k + 1 : 0;
                const litryn_section_unit *was = kept ? records->packets[kept - 1] : NULL;
                const bool out_here = left_out && (k || !head_made);
                const bool absent_here =
                    out_here || (moved && kept_lines && kept_lines[line] != SIZE_MAX);
                const unsigned char *bytes = raw + unit_ends[u - 1] - absent;
                /* Under verify every unit is encoded and compared with the unit standing for it:
                 * a proved unit that is not its bytes refuses the publication. A proved page's
                 * head is its own only with the bindings it had, which the encoder otherwise
                 * makes again (head_made): one differing but for its bindings is written. */
                const bool equal = verify && was && was->bytes && was->length == length &&
                                   !memcmp(litryn_section_unit_bytes(was), bytes, length);
                const bool own_head = !k && proved && !head;
                const bool same =
                    was && (verify ? equal || !own_head : out_here || absent_here || head || moved);
                if (verify && was && was->bytes && !equal &&
                    (!own_head || !litryn_native_packet_heads_alike(litryn_section_unit_bytes(was),
                                                                    was->length, bytes, length)))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (same)
                {
                    kept_units[u] = (litryn_native_html_kept_unit){litryn_section_unit_bytes(was),
                                                                   length, true, absent_here};
                    kept_from[from + k] = kept;
                    ++taken;
                }
                own = own && same && kept == old + k + 1;
                absent += absent_here ? length : 0;
            }
            retention->reused_packet += taken == count;
            /* The page's packet group: its units, all the last publication's same page's. */
            if (held_groups && own && taken == count)
            {
                held_groups[inspection.pages + i] = true;
            }
        }
    }
    litryn_vector next_heads = {0};
    litryn_vector next_head_ends = {0};
    if (r == LITRYN_OK && kept_units && first_unit &&
        (pending.from < inspection.pages || pending.holes))
    {
        pending_heads(retention->allocator, records == retention ? retention : NULL, pending,
                      packet.data, packet_ends.data, kept_units, first_unit, inspection.pages,
                      &next_heads, &next_head_ends);
    }
    litryn_section_unit **fresh =
        r == LITRYN_OK && kept_units
            ? fresh_units(p->allocator, retention, records, &packet, packet_ends.data, kept_units,
                          kept_from, units, p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY,
                          p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY || p->keep_retained)
            : NULL;
    litryn_vector glyphs = {0};
    if (r == LITRYN_OK && retention)
    {
        r = litryn_vector_init(&glyphs, p->allocator, 1, 1);
    }
    /* Sections place each file's picture by a reference to its one definition (text_svg.h), so
     * an unchanged picture is a unit the wire refers to instead of a copy in every page. */
    litryn_vector image_units = {0};
    litryn_vector image_spans = {0};
    if (r == LITRYN_OK && sections)
    {
        r = litryn_vector_init(&image_units, p->allocator, sizeof(litryn_text_svg_image_unit),
                               _Alignof(litryn_text_svg_image_unit));
    }
    if (r == LITRYN_OK && sections)
    {
        r = litryn_vector_init(&image_spans, p->allocator, sizeof(size_t), _Alignof(size_t));
    }
    bool *reused_pages = NULL;
    if (r == LITRYN_OK && retention && inspection.pages)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                            (void **)&reused_pages);
        if (r == LITRYN_OK)
        {
            memset(reused_pages, 0, inspection.pages * sizeof(bool));
        }
    }
    /* A table's repeated rows (LANGUAGE §8) paint lines of other pages on a page: no page's
     * glyph records are then its own page's alone, so every page's key is computed afresh. Their
     * packet units, which hold no repeated row, were decided above. The paint's lines are then
     * more than the publication's, so no line's records are copied or kept for the next paint. */
    bool repeated_rows = false;
    for (size_t i = 0; i < p->children.length && !repeated_rows; ++i)
    {
        const publication_child *c = &((const publication_child *)p->children.data)[i];
        repeated_rows = c->current && c->current->table_repeats.length;
    }
    litryn_text_svg_paging paging = {.spans = spans.data,
                                     .keys = &keys,
                                     .key_ends = key_ends.data,
                                     .frames = &frames,
                                     .frames_ends = frames_ends.data,
                                     .retained = kept_pages,
                                     /* Its records copied from the retained page: so are its
                                      * glyphs (verify serializes every page cold besides). */
                                     .same = kept_pages && !repeated_rows ? identical : NULL,
                                     .reused = reused_pages,
                                     /* A reused page's retained paint is referred to. */
                                     .refer = reused_pages != NULL,
                                     .image_units = sections ? &image_units : NULL};
    /* Each page's state as the paint finds it: pending, blank. */
    litryn_vector page_states = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&page_states, p->allocator, 1, 1);
        r = r == LITRYN_OK ? litryn_vector_reserve(&page_states, inspection.pages) : r;
        if (r == LITRYN_OK && inspection.pages)
        {
            memset(page_states.data, 0, inspection.pages);
            page_states.length = inspection.pages;
            paging.states = page_states.data;
        }
    }
    if (retention)
    {
        paging.glyphs = &glyphs;
        paging.retained_images = retention->images.data;
        paging.retained_image_count = retention->images.length;
        if (retention->resources == scene.identity.resources && retention->definitions.length)
        {
            paging.retained_definitions = retention->definitions.data;
            paging.retained_definitions_length = retention->definitions.length;
            paging.retained_glyphs = retention->glyphs.data;
            paging.retained_glyphs_length = retention->glyphs.length;
            paging.retained_segments = retention->definition_segments;
            paging.retained_empty = retention->definition_empty;
            paging.retained_provider = retention->definition_provider;
        }
    }
    /* Moved lines' glyph run text, copied from where they last stood (verify formats them and
     * compares), and each line's text where this paint writes it, for the next publication. */
    litryn_text_svg_line_text *copies = NULL;
    size_t *line_texts = NULL;
    size_t *line_keys = NULL;
    litryn_text_svg_line_head *line_heads = NULL;
    /* Where each line last stood, when that is the last publication: its paint units are those
     * the wire refers to. */
    size_t *paint_from = NULL;
    if (r == LITRYN_OK && usable && !repeated_rows && records->paints && inspection.framed &&
        inspection.lines && scene.line_count == inspection.lines &&
        records->paint_lines.length == records->locals.length)
    {
        r = paint_copies(p, records, &scene, inspection.lines, &copies,
                         records == retention ? &paint_from : NULL);
    }
    /* Sections cut each page's paint at its lines whether or not they retain anything, so an
     * output's units are the same reused or cold. */
    if (r == LITRYN_OK && sections && !repeated_rows && inspection.framed && inspection.lines)
    {
        r = litryn_allocate(p->allocator, 2 * inspection.lines * sizeof(size_t), _Alignof(size_t),
                            (void **)&line_texts);
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, 2 * inspection.lines * sizeof(size_t),
                                _Alignof(size_t), (void **)&line_keys);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, inspection.lines * sizeof(*line_heads),
                                _Alignof(litryn_text_svg_line_head), (void **)&line_heads);
        }
        for (size_t l = 0; r == LITRYN_OK && l < inspection.lines; ++l)
        {
            line_heads[l] = (litryn_text_svg_line_head){0};
        }
        for (size_t l = 0; r == LITRYN_OK && l < 2 * inspection.lines; ++l)
        {
            line_texts[l] = line_keys[l] = SIZE_MAX;
        }
    }
    paging.copies = copies;
    paging.verify_copies = p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    paging.line_texts = line_texts;
    paging.line_keys = line_keys;
    paging.line_heads = line_heads;
    /* Each repainted page's paint, made its own retained unit as the writer finishes it and taken
     * out of the svg: the sections refer to it as to a reused page's, and the retention keeps it,
     * so the paint is held once rather than in the svg, the output and the retention. The svg keeps
     * the rest (the definitions, the pages' wrappers); paint_spans are where the pages stood. */
    paint_taker taker = {0};
    if (r == LITRYN_OK && retention && reused_pages && inspection.pages)
    {
        taker = (paint_taker){retention->allocator, NULL, inspection.pages};
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(*taker.made),
                            _Alignof(litryn_section_unit *), (void **)&taker.made);
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            taker.made[i] = NULL;
        }
        paging.take = r == LITRYN_OK ? take_paint : NULL;
        paging.take_user = &taker;
    }
    if (r == LITRYN_OK)
    {
        litryn_serialization_begin(profile, 2);
        spans.length = inspection.pages * 2;
        key_ends.length = inspection.pages;
        frames_ends.length = inspection.pages;
        if (profile)
        {
            paging.observe = svg_stage;
            paging.observer = profile;
        }
        r = litryn_native_scene_svg_paged(p->scene, p->allocator, limits, &svg, &work, &paging);
        litryn_serialization_svg(profile, 4);
        litryn_serialization_end(profile, 2);
    }
    if (retention)
    {
        retention->reused_paint = paging.reused_pages;
    }
    /* The offsets the writer reported as if no paint were taken, made the svg's: paint_spans keep
     * where the pages stood, and each page's span is where it stands now, its paint taken. */
    litryn_section_unit **made_paint = taker.made;
    size_t *paint_spans = NULL;
    if (r == LITRYN_OK && made_paint && spans.length == 2 * inspection.pages)
    {
        r = litryn_allocate(p->allocator, 2 * inspection.pages * sizeof(size_t), _Alignof(size_t),
                            (void **)&paint_spans);
        size_t *at = spans.data;
        size_t taken = 0;
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            paint_spans[2 * i] = at[2 * i];
            paint_spans[2 * i + 1] = at[2 * i + 1];
            at[2 * i] -= taken;
            taken += made_paint[i] ? made_paint[i]->length : 0;
            at[2 * i + 1] -= taken;
        }
        for (size_t k = 0; r == LITRYN_OK && k < 2; ++k)
        {
            paging.definitions[k] =
                svg_offset(paging.definitions[k], paint_spans, made_paint, inspection.pages);
        }
        (void)litryn_vector_shrink_exact(&svg); /* Kept as it is when that cannot be allocated. */
    }
    for (size_t i = 0; r == LITRYN_OK && i < image_units.length; ++i)
    {
        const litryn_text_svg_image_unit *u =
            &((const litryn_text_svg_image_unit *)image_units.data)[i];
        size_t pair[2] = {u->start, u->end};
        for (size_t k = 0; made_paint && paint_spans && k < 2; ++k)
        {
            pair[k] = svg_offset(pair[k], paint_spans, made_paint, inspection.pages);
        }
        r = litryn_vector_append(&image_spans, pair, 2);
    }
    /* The paint of each page the svg refers to, and the svg's whole length counting it. */
    const unsigned char **external_paint = NULL;
    size_t *external_lengths = NULL;
    size_t svg_bytes = svg.length;
    if (r == LITRYN_OK && paging.refer && (paging.reused_pages || made_paint) && inspection.pages)
    {
        r = litryn_allocate(p->allocator, inspection.pages * sizeof(*external_paint),
                            _Alignof(const unsigned char *), (void **)&external_paint);
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, inspection.pages * sizeof(*external_lengths),
                                _Alignof(size_t), (void **)&external_lengths);
        }
        for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
        {
            const bool referred = reused_pages[i] && kept_pages && kept_pages[i].paint;
            const litryn_section_unit *made = made_paint ? made_paint[i] : NULL;
            external_paint[i] = referred ? kept_pages[i].paint
                                : made   ? litryn_section_unit_bytes(made)
                                         : NULL;
            external_lengths[i] = referred ? kept_pages[i].paint_length : made ? made->length : 0;
            svg_bytes += external_lengths[i];
            if (reused_pages[i] && !referred)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    /* The pages' paint cut at their lines, so a line moved keeps its unit; the retention keeps
     * the cuts. */
    paint_cut_list cuts = {0};
    bool cut = false;
    if (r == LITRYN_OK && sections && spans.length == 2 * inspection.pages)
    {
        bool *kept_paint = NULL;
        if (inspection.pages && external_paint)
        {
            r = litryn_allocate(p->allocator, inspection.pages * sizeof(bool), _Alignof(bool),
                                (void **)&kept_paint);
            for (size_t i = 0; r == LITRYN_OK && i < inspection.pages; ++i)
            {
                kept_paint[i] = reused_pages[i] && kept_pages && kept_pages[i].paint;
            }
        }
        cut = r == LITRYN_OK &&
              paint_cuts_make(retention ? retention->allocator : p->allocator, &inspection,
                              line_texts, paint_spans ? paint_spans : spans.data, kept_paint,
                              records, retention, pending, &cuts);
        /* A page group in the body: the last publication's paint of the page with its cuts. */
        for (size_t i = 0; cut && kept_paint && held_groups && cuts_known(retention) &&
                           i < inspection.pages && i < retention->pages;
             ++i)
        {
            held_groups[i] = kept_paint[i] && (pending_page(pending, i) || records == retention);
        }
        if (kept_paint)
        {
            litryn_deallocate(p->allocator, kept_paint, inspection.pages * sizeof(bool),
                              _Alignof(bool));
        }
    }
    litryn_serialization_begin(profile, 3);
    litryn_native_html_parts parts = {
        .svg = svg.data,
        .svg_length = svg.length,
        .packet = packet.data,
        .packet_length = packet_length,
        .packet_ends = packet_ends.data,
        .packet_end_count = packet_ends.length,
        .packet_reuse = kept_units,
        .packet_page_first = first_unit,
        .flat_snapshot = p->flat_snapshot,
        .page_spans = spans.data,
        .page_span_count = spans.length,
        .pending_pages = paging.pending_pages,
        .blank_pages = paging.blank_pages,
        .page_states = page_states.data,
        .external_paint = external_paint,
        .external_paint_lengths = external_lengths,
        .paint_cuts = cut ? cuts.cuts.data : NULL,
        .paint_cut_ends = cut ? cuts.ends.data : NULL,
        .definitions = {paging.definitions[0], paging.definitions[1]},
        .image_spans = image_spans.data,
        .image_span_count = image_spans.length,
        .expected_length = retention ? retention->html_length : 0,
        .sections = sections,
        .resource_namespace = scene.identity.resources,
        .counted = p->request.work ? &p->request.work->stage[LITRYN_STAGE_HTML] : NULL};
    parts.publication_work[0] = packet_length;
    parts.publication_work[1] = packet_length;
    parts.paragraph_edits[19] = p->request.faces_kept;    /* The face selection taken. */
    parts.paragraph_edits[20] = p->request.graph_counted; /* No minimum graph built. */
    _Static_assert(LITRYN_NATIVE_STOP_CAUSES == 2, "pendingPages' counts");
    parts.stops[0] = p->request.stop_passes;
    parts.stops[1] = report->stops_refused[LITRYN_NATIVE_STOP_REPEATED_ROWS];
    parts.stops[2] = paging.blank_pages;
    litryn_vector groups = {0};
    if (r == LITRYN_OK && retention && spans.length == 2 * inspection.pages)
    {
        r = litryn_vector_init(&groups, p->allocator, sizeof(litryn_section_group),
                               _Alignof(litryn_section_group));
        parts.groups = r == LITRYN_OK ? &groups : NULL;
    }
    litryn_vector story_list = {0};
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&story_list, p->allocator, sizeof(litryn_native_html_story),
                               _Alignof(litryn_native_html_story));
    }
    /* A publication with no story still passes a list (NULL means a single view), so the list
     * holds room for one story at least: from here on its storage exists whenever r is OK. */
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&story_list, p->children.length ? p->children.length : 1);
    }
    if (r == LITRYN_OK)
    {
        story_list.length = p->children.length;
    }
    litryn_native_html_story *stories = story_list.data;
    const publication_child *children = p->children.data;
    size_t matches = 0;
    size_t typed = 0;          /* Of them, those on the page typed on. */
    size_t nearest = SIZE_MAX; /* The best rank of a caret's next stops. */
    /* Where each fresh story's chunks land, to keep them for its next capture. */
    litryn_vector *chunk_ranges = NULL;
    const size_t chunk_children = p->children.length;
    /* And where its context units land: first context, start and end per unit. */
    litryn_vector *contexts_ranges = NULL;
    if (r == LITRYN_OK && sections && chunk_children)
    {
        r = litryn_allocate(p->allocator, chunk_children * sizeof(*chunk_ranges),
                            _Alignof(litryn_vector), (void **)&chunk_ranges);
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&chunk_ranges[i], p->allocator, sizeof(size_t),
                                   _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, chunk_children * sizeof(*contexts_ranges),
                                _Alignof(litryn_vector), (void **)&contexts_ranges);
        }
        if (r == LITRYN_OK)
        {
            memset(contexts_ranges, 0, chunk_children * sizeof(*contexts_ranges));
        }
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&contexts_ranges[i], p->allocator, sizeof(size_t),
                                   _Alignof(size_t));
        }
    }
    /* And what each fresh story's write leaves, with the units it made of its bytes. */
    litryn_snapshot_written **writings = NULL;
    litryn_vector *made_lists = NULL;
    if (r == LITRYN_OK && sections && chunk_children)
    {
        r = litryn_allocate(p->allocator, chunk_children * sizeof(*writings),
                            _Alignof(litryn_snapshot_written *), (void **)&writings);
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            writings[i] = NULL;
        }
        if (r == LITRYN_OK)
        {
            r = litryn_allocate(p->allocator, chunk_children * sizeof(*made_lists),
                                _Alignof(litryn_vector), (void **)&made_lists);
        }
        if (r == LITRYN_OK)
        {
            memset(made_lists, 0, chunk_children * sizeof(*made_lists));
        }
        for (size_t i = 0; r == LITRYN_OK && i < chunk_children; ++i)
        {
            r = litryn_vector_init(&made_lists[i], p->allocator, sizeof(litryn_snapshot_made),
                                   _Alignof(litryn_snapshot_made));
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < p->children.length; ++i)
    {
        const litryn_native_presentation *child = children[i].current;
        stories[i] = (litryn_native_html_story){
            .id = children[i].id,
            .view = litryn_render_frame_semantics(child->frame),
            .edits = &child->edits,
            .overset = child->layout.overset,
            .retained = children[i].retained,
            .shift = children[i].shift,
            /* The writer checks each shifted chunk against its mapping bases. */
            .chunk_units = child->chunk_units.data,
            .chunk_count = child->chunk_units.length,
            .chunk_ranges = chunk_ranges && child->chunk_units.element_size && !children[i].retained
                                ? &chunk_ranges[i]
                                : NULL,
            .context_units = child->context_units.data,
            .context_firsts = child->context_firsts.data,
            .context_unit_count = child->context_units.length == child->context_firsts.length
                                      ? child->context_units.length
                                      : 0,
            .context_ranges =
                contexts_ranges && child->context_units.element_size && !children[i].retained
                    ? &contexts_ranges[i]
                    : NULL,
            .written = child->written,
            .writing = made_lists && child->chunk_units.element_size && !children[i].retained
                           ? &writings[i]
                           : NULL,
            .written_allocator = child->records,
            .made = made_lists ? &made_lists[i] : NULL};
        ++parts.story_reuse[children[i].retained ? 1 : 0];
        /* A retained story composed nothing for this publication. */
        if (!children[i].retained)
        {
            litryn_text_display_view shown;
            if (litryn_text_display_get(litryn_render_frame_display(child->frame), &shown) ==
                LITRYN_OK)
            {
                parts.page_reuse[0] += shown.page_count;
                parts.page_reuse[1] += shown.matched_pages;
                parts.page_reuse[2] += child->reused_records;
                parts.page_reuse[3] += shown.matched_lines;
                parts.page_reuse[4] += child->interaction.lines_passed;
                parts.page_reuse[6] += child->page_semantics.taken_pieces;
                parts.page_reuse[7] += child->layout_continued;
                parts.page_reuse[8] += shown.undecided_pages;
                parts.stops[3] += shown.unbuilt_lines;
                _Static_assert(LITRYN_PARAGRAPH_EDIT_OUTCOMES == 8, "paragraphEdits' counts");
                ++parts.paragraph_edits[child->paragraph_edit];
                if (child->layout.splice < 5)
                {
                    ++parts.paragraph_edits[8 + child->layout.splice];
                }
                _Static_assert(LITRYN_PARAGRAPH_STAGES == 6, "paragraphEdits' stage counts");
                for (size_t k = 0; k < LITRYN_PARAGRAPH_STAGES; ++k)
                {
                    parts.paragraph_edits[13 + k] += (child->taken >> k) & 1u;
                }
                parts.paragraph_edits[21] += child->semantic_paragraphs;
            }
            parts.plan_reuse[0] += child->layout.reuse_hits;
            parts.plan_reuse[1] += child->layout.reuse_misses;
            parts.plan_reuse[2] += child->layout.reuse_key_bytes;
            parts.plan_reuse[3] += child->layout.reuse_compare_bytes;
            parts.plan_reuse[4] += child->layout.reuse_probes;
            parts.plan_reuse[5] += child->layout.reuse_restacked;
            parts.shape_reuse[0] += child->layout.shaping.work.paragraphs;
            parts.shape_reuse[1] += child->layout.shaping.work.signed_paragraphs;
        }
        litryn_native_html_parts local = {0};
        /* Only a single-story blank publication can choose an initial marker.
         * A post-edit selection is instead proved across all distinct children. */
        /* A story retained from before the edit did not change, so no edit's selection landed
         * there. One retained from an earlier pass of this publication's page settling was
         * composed at the edit's revision, and holds the selection when the edit was in it. A
         * sole unmoved one can still choose a blank publication's initial marker. */
        bool settled = false;
        if (children[i].retained && post && post->source_id.value)
        {
            litryn_evaluated_snapshot composed;
            settled = litryn_evaluated_get(litryn_render_frame_semantics(child->frame),
                                           &composed) == LITRYN_OK &&
                      composed.identity.revision == post->revision &&
                      composed.identity.source_id.value == post->source_id.value;
        }
        r = children[i].retained && !settled && !(p->children.length == 1 && !children[i].shift)
                ? LITRYN_OK
                : litryn_native_presentation_relocation(child, post, p->children.length == 1,
                                                        p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY,
                                                        p->request.work, &local);
        if (r == LITRYN_OK && local.relocated)
        {
            size_t anchor;
            size_t focus;
            r = litryn_native_scene_locate_stop(p->scene, scene.identity,
                                                (litryn_native_scene_ref){i, local.relocation_stop},
                                                &anchor);
            if (r == LITRYN_OK)
            {
                r = litryn_native_scene_locate_stop(
                    p->scene, scene.identity,
                    (litryn_native_scene_ref){i, local.relocated_range ? local.relocation_focus
                                                                       : local.relocation_stop},
                    &focus);
            }
            /* The story's own index is released: its fresh endpoints must form one admitted
             * range in the publication's index, which holds the same cells. */
            bool range = true;
            if (r == LITRYN_OK && litryn_native_edit_queries_released(child->interaction.geometry))
            {
                size_t count;
                size_t visits;
                range = litryn_native_edit_range(scene.interaction, scene.identity, anchor, focus,
                                                 (litryn_inspection_scratch){0}, NULL, 0, &count,
                                                 &visits) == LITRYN_OK;
            }
            /* A caret with no stop at its place takes the next of all stories (EDITING "Enter"),
             * and a restored caret its first place with one (EDITING "Undo and Redo"): the best
             * rank, the first story's of equal ones; a stop at the position itself always
             * first. */
            const bool exact = !local.relocation_rank;
            /* Repeated text on several pages has the place on each: the page typed on keeps it
             * (EDITING "Headers and footers on the page"). */
            const bool here = typed_page != SIZE_MAX && children[i].page == typed_page;
            bool take = false;
            if (r == LITRYN_OK && range)
            {
                matches += exact;
                typed += exact && here;
                take = (exact && (here || !typed)) || (local.relocation_rank < nearest && !matches);
                nearest =
                    !exact && local.relocation_rank < nearest ? local.relocation_rank : nearest;
            }
            litryn_native_edit_stop stop;
            if (take)
            {
                r = litryn_native_edit_stop_get(scene.interaction, scene.identity, anchor, &stop);
            }
            if (r == LITRYN_OK && take)
            {
                parts.relocation_target = stop.target;
                parts.relocation_stop = anchor;
                parts.relocation_focus = focus;
                parts.relocated_range = local.relocated_range;
            }
        }
    }
    parts.relocated = matches == 1 || typed == 1 || (!matches && nearest != SIZE_MAX);
    parts.relocation_reveal =
        post && (post->kind == LITRYN_AUTHORED_EDIT_POST_RESTORED || post->selected);
    const litryn_evaluated_identity identity = {scene.identity.frame,
                                                scene.identity.evaluation,
                                                scene.identity.revision,
                                                {scene.identity.source},
                                                p->source.length};
    litryn_serialization_end(profile, 3);
    /* Retained units are referred to, not copied into the output: each piece holds a reference
     * on its unit, so it outlives this retention's next update. */
    litryn_vector pieces = {0};
    litryn_vector piece_units = {0};
    litryn_vector piece_layout = {0};
    /* A complete output refers to the svg and the packet, which it then holds, and is written in
     * buffers that are handed on as they fill: none of it is copied into one buffer. */
    litryn_vector held = {0};
    const bool by_reference = !sections && !p->one_buffer;
    if (r == LITRYN_OK && (kept_units || by_reference))
    {
        r = litryn_vector_init(&pieces, p->allocator, sizeof(litryn_section_piece),
                               _Alignof(litryn_section_piece));
        parts.pieces = &pieces;
    }
    if (r == LITRYN_OK && by_reference)
    {
        r = litryn_vector_init(&held, p->allocator, sizeof(litryn_vector), _Alignof(litryn_vector));
        parts.held = &held;
    }
    /* The source's chunks, each the retained one's unit where the edit left it alone. */
    litryn_vector cut_list = {0};
    litryn_vector source_list = {0};
    litryn_vector source_ranges = {0};
    litryn_vector made = {0};
    const size_t *source_cuts = NULL;
    litryn_section_unit *const *source_units = NULL;
    size_t source_count = 0;
    if (r == LITRYN_OK && retention && !p->flat_snapshot)
    {
        r = litryn_vector_init(&cut_list, p->allocator, sizeof(size_t), _Alignof(size_t));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&source_list, p->allocator, sizeof(litryn_section_unit *),
                                   _Alignof(litryn_section_unit *));
        }
        if (r == LITRYN_OK)
        {
            r = source_reuse(retention, p->source.data, p->source.length, &cut_list, &source_list);
        }
        if (r == LITRYN_OK)
        {
            source_cuts = cut_list.data;
            source_units = source_list.data;
            source_count = source_list.length;
        }
        /* Verify cuts the whole source as a cold write does. */
        for (size_t k = 0;
             r == LITRYN_OK && p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY && k < source_count; ++k)
        {
            if (litryn_source_chunk_end(p->source.data, p->source.length, source_cuts[k]) !=
                source_cuts[k + 1])
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&source_ranges, p->allocator, sizeof(size_t), _Alignof(size_t));
        }
        if (r == LITRYN_OK)
        {
            r = litryn_vector_init(&made, p->allocator, sizeof(made_unit), _Alignof(made_unit));
        }
        parts.source_cuts = source_cuts;
        parts.source_units = source_units;
        parts.source_chunk_count = source_count;
        parts.source_ranges = &source_ranges;
    }
    /* The groups the writer leaves to the last sections' segments: each proved one whose stretch
     * there is as long as its own, written as one piece. */
    if (r == LITRYN_OK && held_groups && parts.groups && parts.pieces)
    {
        bool any = false;
        const size_t pages = inspection.pages;
        for (size_t g = 0; g < 2 * pages; ++g)
        {
            const size_t on = g < pages ? g : g - pages;
            size_t first = 0;
            size_t end = 0;
            size_t length = 0;
            size_t now = SIZE_MAX;
            if (!held_groups[g] ||
                !last_group(retention->segment_groups.data, retention->segment_groups.length / 2,
                            retention->segment_pages, retention->segments.length,
                            retention->segments.data, g, pages, &first, &end, &length))
            {
                held_groups[g] = false;
                continue;
            }
            if (g < pages)
            {
                now = external_paint && external_paint[on] ? external_lengths[on] : SIZE_MAX;
            }
            else if (kept_units && first_unit)
            {
                now = 0;
                for (size_t u = first_unit[on] + 2; u < first_unit[on + 1] + 2; ++u)
                {
                    now = kept_units[u].external ? now + kept_units[u].length : SIZE_MAX;
                    if (now == SIZE_MAX)
                    {
                        break;
                    }
                }
            }
            held_groups[g] = now == length;
            any = any || held_groups[g];
        }
        parts.held_groups = any ? held_groups : NULL;
    }
    /* Runs of known snapshot units the writer takes as the last sections' segments. */
    litryn_section_runs runs = {0};
    size_t *runs_table = NULL;
    if (r == LITRYN_OK && sections && parts.pieces && retention && retention->segments.length)
    {
        r = runs_make(p->allocator, &retention->segments, &runs, &runs_table);
        parts.runs = runs_table ? &runs : NULL;
    }
    if (r == LITRYN_OK)
    {
        litryn_serialization_begin(profile, 4);
        r = litryn_evaluated_publication_html(p->allocator, identity, stories, p->children.length,
                                              p->source.data, p->source.length, &parts, cap, &html);
        litryn_serialization_end(profile, 4);
    }
    if (r == LITRYN_OK && source_cuts)
    {
        source_keep(retention, p->source.data, p->source.length, source_cuts, source_units,
                    source_count, &source_ranges, &html, &pieces, &made);
    }
    /* A fresh story keeps the chunks just written, whole, for its next capture: a chunk it
     * referred to keeps its unit, and each other is made a unit of its bytes in the buffer. A
     * range wholly in the buffer stands at its logical offset less the pieces before it. */
    const litryn_section_piece *placed = pieces.data;
    for (size_t i = 0; r == LITRYN_OK && chunk_ranges && i < chunk_children; ++i)
    {
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        const size_t *range = chunk_ranges[i].data;
        const size_t count = chunk_ranges[i].length / 2;
        litryn_section_unit **chunk = child->chunk_units.data;
        if (!stories[i].chunk_ranges)
        {
            continue;
        }
        if (!count || chunk_ranges[i].length % 2 ||
            (child->chunk_units.length && child->chunk_units.length != count))
        {
            for (size_t k = 0; k < child->chunk_units.length; ++k)
            {
                litryn_section_unit_drop(chunk[k]);
            }
            child->chunk_units.length = 0;
            continue;
        }
        if (!child->chunk_units.length)
        {
            r = litryn_vector_reserve_exact(&child->chunk_units, count);
            chunk = child->chunk_units.data;
            for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
            {
                chunk[k] = NULL;
            }
            child->chunk_units.length = r == LITRYN_OK ? count : 0;
        }
        size_t piece = 0;
        size_t outside = 0;
        const size_t made_before = made.length;
        for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
        {
            if (chunk[k])
            {
                continue;
            }
            while (piece < pieces.length && placed[piece].at < range[2 * k + 1])
            {
                outside += placed[piece++].length;
            }
            r = range[2 * k] <= range[2 * k + 1] && range[2 * k] >= outside &&
                        range[2 * k + 1] - outside <= html.length
                    ? litryn_section_unit_create(
                          child->records, (const unsigned char *)html.data + range[2 * k] - outside,
                          range[2 * k + 1] - range[2 * k], &chunk[k])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            const made_unit entry = {range[2 * k], chunk[k]};
            if (r == LITRYN_OK && made.element_size)
            {
                r = litryn_vector_append(&made, &entry, 1);
            }
        }
        if (r != LITRYN_OK)
        {
            made.length = made_before;
            /* A partial store would claim nothing it lacks, but keep it simple: none. */
            for (size_t k = 0; k < child->chunk_units.length; ++k)
            {
                litryn_section_unit_drop(chunk[k]);
            }
            child->chunk_units.length = 0;
            r = LITRYN_OK;
        }
    }
    /* And its context units as written, which its next capture keeps where they write the same:
     * one it referred to keeps its unit, and each other is made a unit of its bytes. */
    for (size_t i = 0; r == LITRYN_OK && contexts_ranges && i < chunk_children; ++i)
    {
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        if (!stories[i].context_ranges)
        {
            continue;
        }
        const size_t *range = contexts_ranges[i].data;
        const size_t count = contexts_ranges[i].length / 3;
        litryn_section_unit **unit = child->context_units.data;
        /* Units kept at capture stand for these very firsts; any others are dropped. */
        bool kept = child->context_units.length == count && child->context_firsts.length == count;
        for (size_t k = 0; kept && k < count; ++k)
        {
            kept = ((const size_t *)child->context_firsts.data)[k] == range[3 * k];
        }
        if (!kept)
        {
            for (size_t k = 0; k < child->context_units.length; ++k)
            {
                litryn_section_unit_drop(unit[k]);
            }
            child->context_units.length = 0;
            child->context_firsts.length = 0;
            r = litryn_vector_reserve_exact(&child->context_units, count);
            r = r == LITRYN_OK ? litryn_vector_reserve_exact(&child->context_firsts, count) : r;
            unit = child->context_units.data;
            for (size_t k = 0; r == LITRYN_OK && k < count; ++k)
            {
                unit[k] = NULL;
                ((size_t *)child->context_firsts.data)[k] = range[3 * k];
            }
            child->context_units.length = r == LITRYN_OK ? count : 0;
            child->context_firsts.length = r == LITRYN_OK ? count : 0;
        }
        size_t piece = 0;
        size_t outside = 0;
        const size_t made_before = made.length;
        for (size_t k = 0; r == LITRYN_OK && k < child->context_units.length; ++k)
        {
            if (unit[k])
            {
                continue;
            }
            while (piece < pieces.length && placed[piece].at < range[3 * k + 2])
            {
                outside += placed[piece++].length;
            }
            r = range[3 * k + 1] <= range[3 * k + 2] && range[3 * k + 1] >= outside &&
                        range[3 * k + 2] - outside <= html.length
                    ? litryn_section_unit_create(child->records,
                                                 (const unsigned char *)html.data +
                                                     range[3 * k + 1] - outside,
                                                 range[3 * k + 2] - range[3 * k + 1], &unit[k])
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            const made_unit entry = {range[3 * k + 1], unit[k]};
            if (r == LITRYN_OK && made.element_size)
            {
                r = litryn_vector_append(&made, &entry, 1);
            }
        }
        if (r != LITRYN_OK)
        {
            made.length = made_before;
            for (size_t k = 0; k < child->context_units.length; ++k)
            {
                litryn_section_unit_drop(unit[k]);
            }
            child->context_units.length = 0;
            child->context_firsts.length = 0;
            r = LITRYN_OK;
        }
    }
    /* What each fresh story's write left, for its next capture to carry, and the units it made,
     * listed for snapshot_reuse. */
    for (size_t i = 0; r == LITRYN_OK && writings && i < chunk_children; ++i)
    {
        if (!stories[i].writing)
        {
            continue;
        }
        litryn_native_presentation *child = (litryn_native_presentation *)children[i].current;
        litryn_snapshot_written_drop(child->written);
        child->written = writings[i];
        writings[i] = NULL;
        if (child->written && made.element_size &&
            litryn_vector_append(&made, made_lists[i].data, made_lists[i].length) != LITRYN_OK)
        {
            /* Not listed, they are copied as any other unit written: none is held twice. */
            litryn_snapshot_written_drop(child->written);
            child->written = NULL;
        }
    }
    /* Made units by output offset, as snapshot_reuse reads them: each story's chunks were
     * appended before every story's contexts. */
    if (made.length > 1)
    {
        qsort(made.data, made.length, sizeof(made_unit), made_order);
    }
    /* The complete output's svg and packet, which its pieces refer to. */
    if (r == LITRYN_OK && by_reference)
    {
        r = litryn_vector_append(&held, &svg, 1);
        if (r == LITRYN_OK)
        {
            svg = (litryn_vector){0};
            r = litryn_vector_append(&held, &packet, 1);
        }
        if (r == LITRYN_OK)
        {
            packet = (litryn_vector){0};
        }
    }
    /* Each piece a retained unit holds keeps a reference to it while the output lives (a page's
     * paint in the complete output too, a story's snapshot chunk); a piece the output's own
     * buffers hold has none. */
    if (r == LITRYN_OK && pieces.length)
    {
        r = litryn_vector_init(&piece_units, p->allocator, sizeof(litryn_section_unit *),
                               _Alignof(litryn_section_unit *));
        if (r == LITRYN_OK)
        {
            r = litryn_vector_reserve_exact(&piece_units, pieces.length);
        }
        const litryn_section_piece *piece = pieces.data;
        for (size_t k = 0; r == LITRYN_OK && k < pieces.length; ++k)
        {
            if (!piece[k].kind || piece[k].kind == LITRYN_SECTION_GROUP_PIECE ||
                piece[k].kind == LITRYN_SECTION_RUN_PIECE)
            {
                const litryn_section_unit *none = NULL;
                r = litryn_vector_append(&piece_units, &none, 1); /* Reserved. */
                continue;
            }
            const size_t at = piece[k].unit - 2; /* A packet piece's. */
            const size_t was = piece[k].unit >= 2 && at < units && kept_from ? kept_from[at] : 0;
            /* Only a page's paint names a page. */
            const litryn_publication_retention *painted =
                piece[k].kind != 1 || !pending_page(pending, piece[k].unit) ? records : retention;
            litryn_section_unit *u =
                piece[k].kind == 3 ? piece[k].held
                : piece[k].kind == 1
                    ? (made_paint && piece[k].unit < inspection.pages && made_paint[piece[k].unit]
                           ? made_paint[piece[k].unit]
                       : piece[k].unit < painted->pages ? painted->paints[piece[k].unit]
                                                        : NULL)
                : piece[k].unit < 2 || at >= units    ? NULL
                : fresh && fresh[at]                  ? fresh[at]
                : was && was <= records->packet_count ? records->packets[was - 1]
                                                      : NULL;
            if (!u || litryn_section_unit_bytes(u) != piece[k].bytes ||
                u->length != piece[k].length)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            ++u->references;
            r = litryn_vector_append(&piece_units, &u, 1);
            if (r != LITRYN_OK)
            {
                litryn_section_unit_drop(u);
            }
        }
    }
    /* The cold oracle's output, which the sections' segments must make exactly. */
    litryn_vector cold = {0};
    if (r == LITRYN_OK && kept_units && p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY)
    {
        r = verify_cold(p, identity, stories, &paging, &parts, limits, cap, &cold);
    }
    /* Sections as segments, each stretch equal to one of the last publication's that very
     * segment; under verify every entry's bytes are compared with the output's. Without a
     * retention none is kept beyond this output. */
    litryn_vector segments = {0};
    litryn_vector group_segments = {0};
    const litryn_vector no_segments = {0};
    const litryn_vector *last_segments = retention ? &retention->segments : &no_segments;
    const size_t group_count = groups.element_size ? groups.length : 0;
    if (r == LITRYN_OK && retention && group_count && group_count != inspection.pages &&
        group_count != 2 * inspection.pages)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r == LITRYN_OK && sections)
    {
        const litryn_allocator keep = retention ? retention->allocator : p->allocator;
        r = litryn_vector_init(&segments, keep, sizeof(litryn_section_segment *),
                               _Alignof(litryn_section_segment *));
        r = r == LITRYN_OK
                ? litryn_vector_init(&group_segments, keep, sizeof(size_t), _Alignof(size_t))
                : r;
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&group_segments, 2 * group_count) : r;
        segment_groups found = {.groups = groups.data,
                                .count = group_count,
                                .pages = inspection.pages,
                                .last = retention && retention->segment_groups.length
                                            ? retention->segment_groups.data
                                            : NULL,
                                .last_count = retention ? retention->segment_groups.length / 2 : 0,
                                .last_pages = retention ? retention->segment_pages : 0,
                                .made = group_segments.data};
        group_segments.length = r == LITRYN_OK ? 2 * group_count : 0;
        r = r == LITRYN_OK ? segments_make(p->allocator, keep, &html, &pieces, &piece_units, &made,
                                           last_segments, group_count ? &found : NULL, &segments)
                           : r;
    }
    /* The whole sections: the header with the directory the segments' entries make, a held
     * group's among them, which the writer did not write. */
    size_t sections_length = 0;
    if (r == LITRYN_OK && sections)
    {
        size_t entries = 0;
        sections_length = LITRYN_SECTIONS_HEADER;
        litryn_section_segment *const *list = segments.data;
        for (size_t j = 0; j < segments.length; ++j)
        {
            entries += list[j]->count;
            sections_length += list[j]->length;
        }
        sections_length += entries * LITRYN_SECTIONS_ENTRY;
        litryn_u64 value = (litryn_u64)entries * LITRYN_SECTIONS_ENTRY;
        for (size_t b = 48; b > 40; --b, value >>= 8)
        {
            ((unsigned char *)html.data)[b - 1] = (unsigned char)(value & 255u);
        }
    }
    /* Under verify the sections the segments make are the cold output exactly. */
    if (r == LITRYN_OK && cold.element_size && !segments_cold_equal(&segments, html.data, &cold))
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector_destroy(&cold);
    litryn_vector_destroy(&made);
    litryn_vector_destroy(&source_ranges);
    litryn_vector_destroy(&source_list);
    litryn_vector_destroy(&cut_list);
    litryn_vector_destroy(&groups);
    /* The output holds the packet now (its bytes, or referring to kept units) and verify has
     * encoded it cold: the packet goes before the retention copies new units out of the output. */
    const size_t packet_bytes = packet_length;
    litryn_vector_destroy(&packet);
    litryn_vector next_paint_lines = {0};
    if (r == LITRYN_OK && retention)
    {
        paint_lines_next(records, &inspection, paint_spans ? paint_spans : spans.data,
                         key_ends.data, line_texts, line_keys, line_heads,
                         cut ? cuts.line_cuts.data : NULL, paging.refer ? reused_pages : NULL,
                         pending, &next_paint_lines);
    }
    /* The output's packet layout, for its released units made again
     * (litryn_native_publication_restore_units): pages, units, each page's first unit and each
     * unit's length. */
    if (r == LITRYN_OK && retention && first_unit && units)
    {
        const size_t words = 2 + inspection.pages + 1 + units;
        const size_t *ends = packet_ends.data;
        r = litryn_vector_init(&piece_layout, p->allocator, sizeof(size_t), _Alignof(size_t));
        r = r == LITRYN_OK ? litryn_vector_reserve_exact(&piece_layout, words) : r;
        if (r == LITRYN_OK)
        {
            size_t *w = piece_layout.data;
            w[0] = inspection.pages;
            w[1] = units;
            memcpy(w + 2, first_unit, (inspection.pages + 1) * sizeof(size_t));
            for (size_t k = 0; k < units; ++k)
            {
                w[2 + inspection.pages + 1 + k] = ends[k + 2] - ends[k + 1];
            }
            piece_layout.length = words;
        }
    }
    if (r == LITRYN_OK && retention)
    {
        retention_update(
            retention, scene.identity.resources, inspection.pages, scene.identity.frame, &keys,
            key_ends.data, &frames, frames_ends.length ? frames_ends.data : NULL, spans.data,
            svg.data, paging.refer ? reused_pages : NULL, made_paint, &segments, fresh, kept_from,
            &first_unit, &bindings, &binding_ends, units, records, pending, page_states.data);
        retention->html_length = html.length;
        retention_layout(retention, &p->children, &scene, &inspection, p->lasting, walked);
        retention_definitions(retention, svg.data, &paging);
        retention_images(retention, p->scene, &image_units);
        retention->reused_definitions = paging.reused_definitions;
        litryn_vector_destroy(&retention->paint_lines);
        retention->paint_lines = next_paint_lines;
        next_paint_lines = (litryn_vector){0};
        litryn_vector_destroy(&retention->heads);
        litryn_vector_destroy(&retention->head_ends);
        retention->heads = next_heads;
        retention->head_ends = next_head_ends;
        next_heads = next_head_ends = (litryn_vector){0};
        /* Its pages' cuts, as the sections were cut; unknown without them. */
        litryn_vector_destroy(&retention->paint_cuts);
        litryn_vector_destroy(&retention->paint_cut_ends);
        if (cut && retention->pages == inspection.pages)
        {
            retention->paint_cuts = cuts.cuts;
            retention->paint_cut_ends = cuts.ends;
            cuts.cuts = cuts.ends = (litryn_vector){0};
        }
        /* Whole again, its pages are the last whole ones. */
        retention->stopped = paging.pending_pages != 0;
        if (!retention->stopped)
        {
            litryn_publication_retention_destroy(retention->whole);
            retention->whole = NULL;
        }
    }
    litryn_vector_destroy(&next_paint_lines);
    litryn_vector_destroy(&next_heads);
    litryn_vector_destroy(&next_head_ends);
    paint_cut_list_destroy(&cuts);
    if (paint_from)
    {
        litryn_deallocate(p->allocator, paint_from, inspection.lines * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (copies)
    {
        litryn_deallocate(p->allocator, copies, inspection.lines * sizeof(*copies),
                          _Alignof(litryn_text_svg_line_text));
    }
    if (line_texts)
    {
        litryn_deallocate(p->allocator, line_texts, 2 * inspection.lines * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (line_keys)
    {
        litryn_deallocate(p->allocator, line_keys, 2 * inspection.lines * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (line_heads)
    {
        litryn_deallocate(p->allocator, line_heads, inspection.lines * sizeof(*line_heads),
                          _Alignof(litryn_text_svg_line_head));
    }
    if (r != LITRYN_OK && retention)
    {
        litryn_vector_destroy(&retention->definitions);
        litryn_vector_destroy(&retention->glyphs);
    }
    report->packet_bytes = packet_bytes;
    report->svg_bytes = svg_bytes;
    report->kept_units = 0;
    for (size_t k = 0; r == LITRYN_OK && kept_from && k < units; ++k)
    {
        report->kept_units += kept_from[k] != 0;
    }
    report->regions = inspection.region_count;
    report->query_bytes = scene.storage_bytes;
    litryn_serialization_begin(profile, 5);
    litryn_vector_destroy(&story_list);
    litryn_vector_destroy(&svg);
    litryn_vector_destroy(&packet_ends);
    litryn_vector_destroy(&spans);
    litryn_vector_destroy(&keys);
    litryn_vector_destroy(&glyphs);
    litryn_vector_destroy(&image_units);
    litryn_vector_destroy(&image_spans);
    litryn_vector_destroy(&key_ends);
    litryn_vector_destroy(&page_states);
    litryn_vector_destroy(&frames);
    litryn_vector_destroy(&frames_ends);
    if (kept_pages)
    {
        litryn_deallocate(p->allocator, kept_pages, inspection.pages * sizeof(*kept_pages),
                          _Alignof(litryn_text_svg_page_retained));
    }
    if (reused_pages)
    {
        litryn_deallocate(p->allocator, reused_pages, inspection.pages * sizeof(bool),
                          _Alignof(bool));
    }
    litryn_deallocate(p->allocator, (void *)external_paint,
                      inspection.pages * sizeof(*external_paint), _Alignof(const unsigned char *));
    litryn_deallocate(p->allocator, external_lengths, inspection.pages * sizeof(*external_lengths),
                      _Alignof(size_t));
    if (identical)
    {
        litryn_deallocate(p->allocator, identical, inspection.pages * sizeof(bool), _Alignof(bool));
    }
    if (held_groups)
    {
        litryn_deallocate(p->allocator, held_groups, 2 * inspection.pages * sizeof(bool),
                          _Alignof(bool));
    }
    if (runs_table)
    {
        litryn_deallocate(p->allocator, runs_table, runs.slots * sizeof(size_t), _Alignof(size_t));
    }
    if (bare)
    {
        litryn_deallocate(p->allocator, bare, inspection.pages * sizeof(bool), _Alignof(bool));
    }
    for (size_t i = 0; chunk_ranges && i < chunk_children; ++i)
    {
        litryn_vector_destroy(&chunk_ranges[i]);
    }
    if (chunk_ranges)
    {
        litryn_deallocate(p->allocator, chunk_ranges, chunk_children * sizeof(*chunk_ranges),
                          _Alignof(litryn_vector));
    }
    for (size_t i = 0; contexts_ranges && i < chunk_children; ++i)
    {
        litryn_vector_destroy(&contexts_ranges[i]);
    }
    if (contexts_ranges)
    {
        litryn_deallocate(p->allocator, contexts_ranges, chunk_children * sizeof(*contexts_ranges),
                          _Alignof(litryn_vector));
    }
    for (size_t i = 0; made_lists && i < chunk_children; ++i)
    {
        litryn_snapshot_written_drop(writings[i]);
        litryn_vector_destroy(&made_lists[i]);
    }
    if (made_lists)
    {
        litryn_deallocate(p->allocator, made_lists, chunk_children * sizeof(*made_lists),
                          _Alignof(litryn_vector));
    }
    if (writings)
    {
        litryn_deallocate(p->allocator, writings, chunk_children * sizeof(*writings),
                          _Alignof(litryn_snapshot_written *));
    }
    /* Units the retention did not take over. */
    units_release(p->allocator, fresh, units);
    units_release(p->allocator, made_paint, made_paint ? inspection.pages : 0);
    if (paint_spans)
    {
        litryn_deallocate(p->allocator, paint_spans, 2 * inspection.pages * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (retention)
    {
        packet_first_free(retention->allocator, first_unit, inspection.pages);
    }
    litryn_vector_destroy(&bindings);
    litryn_vector_destroy(&binding_ends);
    if (kept_from)
    {
        litryn_deallocate(p->allocator, kept_from, (units ? units : 1) * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (kept_arg)
    {
        litryn_deallocate(p->allocator, kept_arg, inspection.pages * sizeof(*kept_arg),
                          _Alignof(litryn_packet_kept));
    }
    if (heads_made)
    {
        litryn_deallocate(p->allocator, heads_made, inspection.pages * sizeof(bool),
                          _Alignof(bool));
    }
    if (kept_lengths)
    {
        litryn_deallocate(p->allocator, kept_lengths, old_units * sizeof(size_t), _Alignof(size_t));
    }
    if (line_from)
    {
        litryn_deallocate(p->allocator, line_from, inspection.lines * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (last_heads)
    {
        litryn_deallocate(p->allocator, last_heads, inspection.pages * sizeof(*last_heads),
                          _Alignof(size_t));
    }
    if (kept_lines)
    {
        litryn_deallocate(p->allocator, kept_lines, inspection.lines * sizeof(size_t),
                          _Alignof(size_t));
    }
    if (kept_units)
    {
        litryn_deallocate(p->allocator, kept_units, (units + 2) * sizeof(*kept_units),
                          _Alignof(litryn_native_html_kept_unit));
    }
    /* What the output wrote: its buffer and the buffers it holds, but not retained units. */
    size_t written = html.length;
    for (size_t k = 0; !sections && k < pieces.length; ++k)
    {
        written += ((const litryn_section_piece *)pieces.data)[k].length;
    }
    if (r == LITRYN_OK)
    {
        litryn_native_publication_release_html(p);
        if (sections)
        {
            /* The segments stand for every byte after the header and hold every unit they
             * refer to: the buffer and its pieces go. */
            memcpy(p->sections_header, html.data, LITRYN_SECTIONS_HEADER);
            p->sections_length = sections_length;
            p->segments = segments;
            segments = (litryn_vector){0};
            p->piece_layout = piece_layout;
            piece_layout = (litryn_vector){0};
            /* The retention's own list, for the next publication; without it that one only
             * reuses less. */
            if (retention)
            {
                segments_drop(&retention->segments);
                litryn_vector_destroy(&retention->segment_groups);
                retention->segment_groups = (litryn_vector){0};
                retention->segment_pages = 0;
                if (!retention->segments.element_size)
                {
                    (void)litryn_vector_init(&retention->segments, retention->allocator,
                                             sizeof(litryn_section_segment *),
                                             _Alignof(litryn_section_segment *));
                }
                if (retention->segments.element_size &&
                    litryn_vector_append(&retention->segments, p->segments.data,
                                         p->segments.length) == LITRYN_OK)
                {
                    litryn_section_segment **kept = retention->segments.data;
                    for (size_t i = 0; i < retention->segments.length; ++i)
                    {
                        litryn_section_segment_hold(kept[i]);
                    }
                    retention->segment_groups = group_segments;
                    retention->segment_pages = inspection.pages;
                    group_segments = (litryn_vector){0};
                }
            }
        }
        else
        {
            p->html = html;
            p->pieces = pieces;
            p->piece_units = piece_units;
            p->held = held;
            html = pieces = piece_units = held = (litryn_vector){0};
        }
        report->phase = LITRYN_NATIVE_READY;
    }
    litryn_vector_destroy(&html);
    litryn_native_publication_pieces_release(&pieces, &piece_units, &held);
    litryn_vector_destroy(&piece_layout);
    if (segments.element_size)
    {
        segments_drop(&segments);
        litryn_vector_destroy(&segments);
    }
    litryn_vector_destroy(&group_segments);
    litryn_serialization_end(profile, 5);
    if (profile)
    {
        profile->result = r;
        profile->packet_bytes = report->packet_bytes;
        profile->svg_bytes = report->svg_bytes;
        profile->output_bytes = r == LITRYN_OK ? written : 0;
    }
    const litryn_u64 elapsed = litryn_native_cpu_elapsed(began, litryn_native_cpu_now());
    if (elapsed <= UINT64_MAX - report->cpu_us[9])
    {
        report->cpu_us[9] += elapsed;
    }
    return r == LITRYN_ERROR_OUT_OF_MEMORY && p->limited ? LITRYN_ERROR_LIMIT : r;
}

litryn_result litryn_native_publication_sections(const litryn_native_publication *p,
                                                 const unsigned char **header,
                                                 litryn_section_segment *const **segments,
                                                 size_t *count, size_t *length)
{
    if (!p || !header || !segments || !count || !length || !p->segments.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *header = p->sections_header;
    *segments = p->segments.data;
    *count = p->segments.length;
    *length = p->sections_length;
    return LITRYN_OK;
}

void litryn_native_publication_segments_release(litryn_vector *list)
{
    segments_drop(list);
    litryn_vector_destroy(list);
}

void litryn_native_publication_release_html(litryn_native_publication *p)
{
    if (p)
    {
        litryn_vector_destroy(&p->html);
        litryn_native_publication_pieces_release(&p->pieces, &p->piece_units, &p->held);
        litryn_native_publication_segments_release(&p->segments);
        memset(p->sections_header, 0, sizeof(p->sections_header));
        p->sections_length = 0;
        litryn_vector_destroy(&p->piece_layout);
        litryn_vector_destroy(&p->packet_units);
        p->window_from = p->window_end = p->window_pages = p->window_next = 0;
    }
}

/* A publication packet's units as made again: per page its first unit (pages + 1 of them), each
 * unit's length, and the retained unit standing for it (NULL: none). */
typedef struct packet_units
{
    size_t pages, count;
    const size_t *first, *lengths;
    litryn_section_unit *const *units;
} packet_units;

/* Pages at a time, so a whole output made again never holds a second copy of its packet. */
#define UNIT_WINDOW 16u

/* Whether page `page` holds a unit wanted: a released one, or with `check` any. */
static bool page_wanted(const packet_units *m, size_t page, bool check)
{
    for (size_t k = m->first[page]; k < m->first[page + 1]; ++k)
    {
        if (m->units[k] && (check || !m->units[k]->bytes))
        {
            return true;
        }
    }
    return false;
}

/* Restore just the pages wanted from this window. The ends still describe the
 * whole packet, but out starts at the first page wanted and holds only page units. */
static litryn_result packet_window(const litryn_native_publication *p,
                                   const litryn_native_scene_view *scene, const packet_units *m,
                                   size_t first, size_t end, const bool *wanted, litryn_vector *out,
                                   litryn_vector *ends)
{
    litryn_packet_kept *kept = NULL;
    litryn_result s = litryn_allocate(p->allocator, m->pages * sizeof(*kept),
                                      _Alignof(litryn_packet_kept), (void **)&kept);
    for (size_t i = 0; s == LITRYN_OK && i < m->pages; ++i)
    {
        const size_t from = m->first[i];
        const size_t count = m->first[i + 1] - from;
        kept[i] = i >= first && i < end && wanted[i - first]
                      ? (litryn_packet_kept){0}
                      : (litryn_packet_kept){.lengths = m->lengths + from, .count = count};
    }
    if (s == LITRYN_OK)
    {
        s = litryn_native_inspection_restore_units(p->allocator, scene->inspection,
                                                   scene->interaction, kept, m->pages,
                                                   (litryn_packet_kept){0}, SIZE_MAX, out, ends);
    }
    if (kept)
    {
        litryn_deallocate(p->allocator, kept, m->pages * sizeof(*kept),
                          _Alignof(litryn_packet_kept));
    }
    return s;
}

/* Each window's pages holding a unit wanted (page_wanted), their units made again: `check` compares
 * them with the held bytes, setting `differed` where they are not equal; else they are given back
 * to the released units. */
static litryn_result units_again(const litryn_native_publication *p,
                                 const litryn_native_scene_view *scene, const packet_units *m,
                                 bool check, bool *differed)
{
    if (m->first[0] || m->first[m->pages] != m->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result s = LITRYN_OK;
    for (size_t first = 0; s == LITRYN_OK && first < m->pages; first += UNIT_WINDOW)
    {
        const size_t end = m->pages - first < UNIT_WINDOW ? m->pages : first + UNIT_WINDOW;
        /* Its pages to make, decided before any unit is given its bytes: one may stand twice. */
        bool wanted[UNIT_WINDOW], any = false;
        for (size_t i = first; i < end; ++i)
        {
            wanted[i - first] = page_wanted(m, i, check);
            any |= wanted[i - first];
        }
        if (!any)
        {
            continue;
        }
        litryn_vector out = {0};
        litryn_vector ends = {0};
        s = litryn_vector_init(&out, p->allocator, 1, 1);
        s = s == LITRYN_OK
                ? litryn_vector_init(&ends, p->allocator, sizeof(size_t), _Alignof(size_t))
                : s;
        s = s == LITRYN_OK ? packet_window(p, scene, m, first, end, wanted, &out, &ends) : s;
        if (s == LITRYN_OK && ends.length != m->count + 2)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t *e = ends.data;
        size_t at = 0;
        for (size_t i = first; i < end; ++i)
        {
            /* A page none of whose units are wanted has no bytes in `out`. */
            const size_t last = wanted[i - first] ? m->first[i + 1] : m->first[i];
            for (size_t k = m->first[i]; s == LITRYN_OK && k < last; ++k)
            {
                const size_t length = e[k + 2] - e[k + 1];
                litryn_section_unit *u = m->units[k];
                if (at > out.length || length > out.length - at || (u && u->length != length))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                else if (u && check && u->bytes)
                {
                    *differed |=
                        memcmp(u->bytes, (const unsigned char *)out.data + at, length) != 0;
                }
                else if (u && !u->bytes)
                {
                    s = litryn_section_unit_restore(u, (const unsigned char *)out.data + at,
                                                    length);
                }
                at += length;
            }
        }
        if (s == LITRYN_OK && at != out.length)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_vector_destroy(&ends);
        litryn_vector_destroy(&out);
    }
    return s;
}

void litryn_native_publication_release_units(litryn_native_publication *p)
{
    litryn_publication_retention *r = p ? p->retention : NULL;
    litryn_native_scene_view scene;
    /* Only while the retention holds this publication's units, which its records make again. */
    if (!r || !r->packets || !r->packet_first || !r->pages || !p->scene ||
        litryn_native_scene_get(p->scene, &scene) != LITRYN_OK ||
        r->publication != scene.identity.frame)
    {
        return;
    }
    const bool verify = p->reuse == LITRYN_PUBLICATION_REUSE_VERIFY;
    size_t *lengths = NULL;
    if (verify && litryn_allocate(p->allocator, (r->packet_count + 1) * sizeof(size_t),
                                  _Alignof(size_t), (void **)&lengths) != LITRYN_OK)
    {
        r->restore_differed = true; /* The oracle could not run: refuse, never assume. */
        return;
    }
    for (size_t k = 0; lengths && k < r->packet_count; ++k)
    {
        lengths[k] = r->packets[k] ? r->packets[k]->length : 0;
    }
    const packet_units m = {r->pages, r->packet_count, r->packet_first, lengths, r->packets};
    bool differed = false;
    /* The oracle: what a release gives back equals the bytes retained at the time. */
    if (verify && units_again(p, &scene, &m, true, &differed) != LITRYN_OK)
    {
        differed = true;
    }
    for (size_t k = 0; k < r->packet_count; ++k)
    {
        litryn_section_unit_release(r->packets[k]);
    }
    /* Verify gives them back at once, made again, for the next publication's cold comparison and
     * the transport's byte checks, which read every unit. */
    if (verify && units_again(p, &scene, &m, false, &differed) != LITRYN_OK)
    {
        differed = true;
    }
    if (lengths)
    {
        litryn_deallocate(p->allocator, lengths, (r->packet_count + 1) * sizeof(size_t),
                          _Alignof(size_t));
    }
    r->restore_differed |= differed;
}

/* The sections' packet units by index, the packet's head and components first, as their entries
 * stand (NULL where an entry holds its bytes itself): found once, from the segments. */
static litryn_result packet_units_find(litryn_native_publication *p)
{
    const size_t *layout = p->piece_layout.data;
    if (p->piece_layout.length < 2 || p->piece_layout.length != 2 + layout[0] + 1 + layout[1])
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (p->packet_units.length == layout[1] + 2)
    {
        return LITRYN_OK;
    }
    litryn_vector_destroy(&p->packet_units);
    TRY(litryn_vector_init(&p->packet_units, p->allocator, sizeof(litryn_section_unit *),
                           _Alignof(litryn_section_unit *)));
    litryn_result s = litryn_vector_reserve_exact(&p->packet_units, layout[1] + 2);
    litryn_section_segment *const *list = p->segments.data;
    for (size_t j = 0; s == LITRYN_OK && j < p->segments.length; ++j)
    {
        for (size_t k = 0; s == LITRYN_OK && k < list[j]->count; ++k)
        {
            if (list[j]->entries[k].kind == 2)
            {
                s = litryn_vector_push(&p->packet_units, &list[j]->entries[k].unit,
                                       sizeof(litryn_section_unit *));
            }
        }
    }
    if (s == LITRYN_OK && p->packet_units.length != layout[1] + 2)
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&p->packet_units);
    }
    return s;
}

/* Gives the released packet units of the pages' units [from, end) their bytes, made from this
 * publication's records a window of pages at a time with the sections' own packet layout
 * (piece_layout: its pages, units, first units and lengths), independent of the retention, which
 * a failed update may have emptied since. */
static litryn_result restore_window(litryn_native_publication *p, size_t from, size_t end)
{
    litryn_native_scene_view scene;
    if (!p->scene || litryn_native_scene_get(p->scene, &scene) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(packet_units_find(p));
    const size_t *layout = p->piece_layout.data;
    const size_t pages = layout[0];
    const size_t count = layout[1];
    if (!pages || !count || end > count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_section_unit **units = NULL;
    TRY(litryn_allocate(p->allocator, count * sizeof(*units), _Alignof(litryn_section_unit *),
                        (void **)&units));
    memset(units, 0, count * sizeof(*units));
    litryn_section_unit *const *held = p->packet_units.data;
    for (size_t k = from; k < end; ++k)
    {
        units[k] = held[k + 2] && !held[k + 2]->bytes ? held[k + 2] : NULL;
    }
    const packet_units m = {pages, count, layout + 2, layout + 2 + pages + 1, units};
    bool differed = false;
    const litryn_result s = units_again(p, &scene, &m, false, &differed);
    litryn_deallocate(p->allocator, units, count * sizeof(*units), _Alignof(litryn_section_unit *));
    return s;
}

litryn_result litryn_native_publication_restore_units(litryn_native_publication *p)
{
    if (!p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!p->segments.length || !p->piece_layout.length)
    {
        return LITRYN_OK;
    }
    return restore_window(p, 0, ((const size_t *)p->piece_layout.data)[1]);
}

litryn_result litryn_native_publication_unit_bytes(litryn_native_publication *p,
                                                   const litryn_section_unit *unit)
{
    if (!p || !unit)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (unit->bytes || !unit->length)
    {
        return LITRYN_OK;
    }
    TRY(packet_units_find(p));
    const size_t *layout = p->piece_layout.data;
    const size_t pages = layout[0];
    const size_t count = layout[1];
    const size_t *first = layout + 2;
    litryn_section_unit *const *held = p->packet_units.data;
    /* Its index: a writer going in order asks for the one after the last window first. */
    size_t index = SIZE_MAX;
    const size_t start = p->window_end < count ? p->window_end : 0;
    for (size_t n = 0; n < count && index == SIZE_MAX; ++n)
    {
        const size_t k = (start + n) % count;
        index = held[k + 2] == unit ? k : SIZE_MAX;
    }
    if (index == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The last window's bytes go first, so one window is held at a time. */
    for (size_t k = p->window_from; k < p->window_end && k < count; ++k)
    {
        litryn_section_unit_release(held[k + 2]);
    }
    /* Its window: the page of its unit alone, as an edit changes a page or two; twice the last
     * window's pages where it follows that one, as a writer of the whole output reads on, up to
     * the next multiple of UNIT_WINDOW pages. */
    size_t low = 0;
    size_t high = pages; /* The page whose units hold it: first[page] <= index. */
    while (high - low > 1)
    {
        const size_t mid = low + (high - low) / 2;
        if (first[mid] <= index)
        {
            low = mid;
        }
        else
        {
            high = mid;
        }
    }
    const size_t most = UNIT_WINDOW - low % UNIT_WINDOW;
    size_t window = p->window_pages && low == p->window_next ? 2 * p->window_pages : 1;
    window = window < most ? window : most;
    const size_t last_unit = first[window < pages - low ? low + window : pages];
    p->window_from = index;
    p->window_end = last_unit;
    p->window_pages = window;
    p->window_next = low + window;
    return restore_window(p, index, last_unit);
}

litryn_result litryn_native_publication_pieces(const litryn_native_publication *p,
                                               const litryn_section_piece **pieces, size_t *count,
                                               size_t *length)
{
    if (!p || !pieces || !count || !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *pieces = p->pieces.data;
    *count = p->pieces.length;
    size_t total = p->html.length;
    for (size_t i = 0; i < p->pieces.length; ++i)
    {
        total += ((const litryn_section_piece *)p->pieces.data)[i].length;
    }
    *length = total;
    return LITRYN_OK;
}

litryn_result litryn_native_publication_html(const litryn_native_publication *p,
                                             const unsigned char **bytes, size_t *length)
{
    if (!p || !bytes || !length || !p->html.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *bytes = p->html.data;
    *length = p->html.length;
    return LITRYN_OK;
}
